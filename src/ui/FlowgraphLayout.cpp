#include "FlowgraphLayout.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <ranges>
#include <tuple>
#include <utility>

namespace gr::od::flowgraph_layout {
namespace {

using Indices = std::vector<std::size_t>;

// moves blocks towards their target positions, keeping their order and minimum spacing; a heavier block moves less
void compactLayer(const Indices& layer, const std::vector<float>& layerOffsetsY, const std::vector<float>& desiredY, const std::vector<float>& weights, std::vector<Position>& positions) {
    struct Run {
        std::size_t begin;
        std::size_t end;
        float       sum;
        float       weight;

        [[nodiscard]] float mean() const { return sum / weight; }
    };

    std::vector<Run> runs;
    runs.reserve(layer.size());
    for (std::size_t i = 0UZ; i < layer.size(); i++) {
        const auto node = layer[i];
        runs.push_back({i, i + 1UZ, weights[node] * (desiredY[node] - layerOffsetsY[node]), weights[node]});
        while (runs.size() > 1UZ && runs[runs.size() - 2UZ].mean() > runs.back().mean()) {
            const auto last = runs.back();
            runs.pop_back();
            runs.back().end = last.end;
            runs.back().sum += last.sum;
            runs.back().weight += last.weight;
        }
    }
    for (const auto& run : runs) {
        for (auto i = run.begin; i < run.end; i++) {
            const auto node   = layer[i];
            positions[node].y = layerOffsetsY[node] + run.mean();
        }
    }
}

struct Layered {
    std::vector<Position> positions;
    std::vector<bool>     mirrored; // inputs on the right, outputs on the left: a block in a feedback path, drawn right to left
};

// a simplified Sugiyama-style layered layout, after Sugiyama, Tagawa and Toda (1981): https://doi.org/10.1109/TSMC.1981.4308636;
// see also GR4's layoutSugiyama() in algorithm/include/gnuradio-4.0/algorithm/ImGraph.hpp
Layered layered(const std::vector<Size>& nodeSizes, const std::vector<Edge>& graphEdges, const Options& options, std::span<const float> previousY) {
    const std::size_t nBlocks = nodeSizes.size();
    if (nBlocks == 0UZ) {
        return {};
    }
    std::vector<bool> mirrored(nBlocks, false);

    std::vector<Indices> blockOutgoing(nBlocks);
    for (std::size_t i = 0UZ; i < graphEdges.size(); i++) {
        const auto& edge = graphEdges[i];
        if (edge.source < nBlocks && edge.target < nBlocks && edge.source != edge.target) {
            blockOutgoing[edge.source].push_back(i);
        }
    }

    // depth-first feedback-edge detection: connections back to a block on the current path
    enum class Visit { Unseen, Active, Finished };
    struct DfsEntry {
        std::size_t node;
        std::size_t nextEdge = 0UZ;
    };
    struct Loop {
        std::size_t returnEdge;
        Indices     path; // from the block the loop returns to, to the block it returns from
    };
    std::vector<Visit>    visited(nBlocks, Visit::Unseen);
    std::vector<bool>     feedbackGraphEdges(graphEdges.size(), false);
    std::vector<Loop>     loops;
    std::vector<DfsEntry> dfsStack;
    Indices               finishOrder;
    for (std::size_t root = 0UZ; root < nBlocks; root++) {
        if (visited[root] != Visit::Unseen) {
            continue;
        }
        visited[root] = Visit::Active;
        dfsStack.push_back({root});
        while (!dfsStack.empty()) {
            auto& frame = dfsStack.back();
            if (frame.nextEdge == blockOutgoing[frame.node].size()) {
                visited[frame.node] = Visit::Finished;
                finishOrder.push_back(frame.node);
                dfsStack.pop_back();
                continue;
            }
            const auto edgeIndex = blockOutgoing[frame.node][frame.nextEdge++];
            const auto target    = graphEdges[edgeIndex].target;
            if (visited[target] == Visit::Active) {
                feedbackGraphEdges[edgeIndex] = true;
                auto& loop                    = loops.emplace_back(Loop{.returnEdge = edgeIndex, .path = {}});
                for (auto it = std::ranges::find(dfsStack, target, &DfsEntry::node); it != dfsStack.end(); ++it) {
                    loop.path.push_back(it->node);
                }
            } else if (visited[target] == Visit::Unseen) {
                visited[target] = Visit::Active;
                dfsStack.push_back({target});
            }
        }
    }

    // control-engineering form: a loop's feedback blocks, each with one input, run right to left below the forward path
    std::vector<Indices> blockIncoming(nBlocks);
    for (std::size_t node = 0UZ; node < nBlocks; node++) {
        for (const auto edgeIndex : blockOutgoing[node]) {
            if (!feedbackGraphEdges[edgeIndex]) {
                blockIncoming[graphEdges[edgeIndex].target].push_back(edgeIndex);
            }
        }
    }
    const auto reaches = [&](std::size_t from, std::size_t to) {
        std::vector<bool> seen(nBlocks, false);
        Indices           pending{from};
        while (!pending.empty()) {
            const auto node = pending.back();
            pending.pop_back();
            if (node == to) {
                return true;
            }
            if (!seen[node]) {
                seen[node] = true;
                for (const auto edgeIndex : blockOutgoing[node]) {
                    pending.push_back(graphEdges[edgeIndex].target);
                }
            }
        }
        return false;
    };
    const auto isSink = [&](std::size_t node) { return blockOutgoing[node].empty(); };
    struct FeedbackPath {
        std::size_t junction;
        std::size_t takeOff;
        Indices     blocks; // from the take-off to the return
        bool        ring;   // a single block returning into a side port of its take-off: directly below it
    };
    std::vector<bool>         inBand(nBlocks, false);
    std::vector<bool>         onLoopRow(nBlocks, false); // a loop's forward path: lowest in its level, right above its band
    std::vector<std::size_t>  bandLevel(nBlocks, 0UZ);
    std::vector<FeedbackPath> feedbackPaths;
    for (const auto& loop : loops) {
        const auto& path = loop.path;
        const auto  last = path.back();
        if (path.size() < 2UZ || inBand[last] || blockIncoming[last].size() != 1UZ) {
            continue;
        }
        const bool feedsOnlySinksAndOwnLoops = std::ranges::all_of(blockOutgoing[last], [&](std::size_t edgeIndex) {
            const auto target = graphEdges[edgeIndex].target;
            return feedbackGraphEdges[edgeIndex] || isSink(target) || reaches(target, last);
        });
        if (!feedsOnlySinksAndOwnLoops) {
            continue;
        }
        std::size_t first = path.size() - 1UZ;
        while (first > 1UZ && !inBand[path[first - 1UZ]] && blockIncoming[path[first - 1UZ]].size() == 1UZ && blockOutgoing[path[first - 1UZ]].size() == 1UZ) {
            first--;
        }
        const auto junction = path.front();
        const auto takeOff  = path[first - 1UZ];
        for (std::size_t i = 0UZ; i < first; ++i) {
            onLoopRow[path[i]] = true;
        }
        auto& feedback = feedbackPaths.emplace_back(FeedbackPath{.junction = junction, .takeOff = takeOff, .blocks = Indices(path.begin() + static_cast<std::ptrdiff_t>(first), path.end()), .ring = takeOff == junction && first + 1UZ == path.size() && graphEdges[loop.returnEdge].targetDirectionY == 0.f});
        for (const auto node : feedback.blocks) {
            inBand[node]    = true;
            mirrored[node]  = !mirrored[junction];
            bandLevel[node] = bandLevel[junction] + 1UZ;
            for (const auto edgeIndex : blockOutgoing[node]) {
                if (const auto target = graphEdges[edgeIndex].target; !feedbackGraphEdges[edgeIndex] && isSink(target) && !inBand[target]) {
                    inBand[target]    = true;
                    mirrored[target]  = mirrored[node];
                    bandLevel[target] = bandLevel[node] + 1UZ; // below the return connection
                }
            }
        }
        feedbackGraphEdges[loop.returnEdge] = false;
    }

    // longest-path ranking without feedback edges and band; a feedback path keeps one column per block
    std::vector<std::vector<std::pair<std::size_t, std::size_t>>> minimumColumns(nBlocks);
    for (const auto& feedback : feedbackPaths) {
        if (inBand[feedback.junction] || feedback.ring) {
            continue;
        }
        if (feedback.takeOff != feedback.junction) {
            minimumColumns[feedback.junction].emplace_back(feedback.takeOff, feedback.blocks.size());
            continue;
        }
        for (const auto edgeIndex : blockOutgoing[feedback.junction]) {
            if (const auto target = graphEdges[edgeIndex].target; !feedbackGraphEdges[edgeIndex] && !inBand[target]) {
                minimumColumns[feedback.junction].emplace_back(target, feedback.blocks.size() + 1UZ);
            }
        }
    }
    const auto               forward = [&](std::size_t edgeIndex) { return !feedbackGraphEdges[edgeIndex] && !inBand[graphEdges[edgeIndex].source] && !inBand[graphEdges[edgeIndex].target]; };
    std::vector<std::size_t> rank(nBlocks, 0UZ);
    std::vector<bool>        hasPredecessor(nBlocks, false);
    for (const auto node : finishOrder | std::views::reverse) {
        for (const auto edgeIndex : blockOutgoing[node]) {
            if (forward(edgeIndex)) {
                const auto target      = graphEdges[edgeIndex].target;
                rank[target]           = std::max(rank[target], rank[node] + 1UZ);
                hasPredecessor[target] = true;
            }
        }
        for (const auto& [target, columns] : minimumColumns[node]) {
            rank[target] = std::max(rank[target], rank[node] + columns);
        }
    }
    // sources one column before their nearest target, instead of all in the first column
    for (std::size_t node = 0UZ; node < nBlocks; node++) {
        if (hasPredecessor[node] || inBand[node]) {
            continue;
        }
        std::size_t nearestTargetRank = std::numeric_limits<std::size_t>::max();
        for (const auto edgeIndex : blockOutgoing[node]) {
            if (forward(edgeIndex)) {
                nearestTargetRank = std::min(nearestTargetRank, rank[graphEdges[edgeIndex].target]);
            }
        }
        if (nearestTargetRank != std::numeric_limits<std::size_t>::max()) {
            rank[node] = nearestTargetRank - 1UZ;
        }
    }
    // feedback blocks right to left from the take-off, their sinks one column further on
    std::vector<std::ptrdiff_t> signedRank(rank.begin(), rank.end());
    for (const auto& feedback : feedbackPaths) {
        const std::ptrdiff_t direction = mirrored[feedback.junction] ? -1 : 1;
        const auto           count     = static_cast<std::ptrdiff_t>(feedback.blocks.size());
        const std::ptrdiff_t first     = feedback.takeOff == feedback.junction && !feedback.ring ? signedRank[feedback.junction] + direction * count : signedRank[feedback.takeOff];
        for (std::ptrdiff_t i = 0; i < count; i++) {
            const auto node  = feedback.blocks[static_cast<std::size_t>(i)];
            signedRank[node] = first - direction * i;
            for (const auto edgeIndex : blockOutgoing[node]) {
                if (const auto target = graphEdges[edgeIndex].target; !feedbackGraphEdges[edgeIndex] && isSink(target) && inBand[target]) {
                    signedRank[target] = signedRank[node] - direction;
                }
            }
        }
    }
    const std::ptrdiff_t lowestRank = std::ranges::fold_left(signedRank, std::numeric_limits<std::ptrdiff_t>::max(), [](std::ptrdiff_t a, std::ptrdiff_t b) { return std::min(a, b); });
    for (std::size_t node = 0UZ; node < nBlocks; node++) {
        rank[node] = static_cast<std::size_t>(signedRank[node] - lowestRank);
    }
    // the columns of a feedback block's loop: it keeps below the forward path there
    std::vector<std::optional<std::pair<std::size_t, std::size_t>>> loopColumns(nBlocks);
    std::vector<std::optional<std::size_t>>                         ringAbove(nBlocks);
    for (const auto& feedback : feedbackPaths) {
        if (feedback.ring) {
            ringAbove[feedback.blocks.front()] = feedback.takeOff;
        }
        Indices members = feedback.blocks;
        members.push_back(feedback.junction);
        members.push_back(feedback.takeOff);
        const auto [first, last] = std::ranges::minmax(members | std::views::transform([&](std::size_t node) { return rank[node]; }));
        for (const auto node : feedback.blocks) {
            loopColumns[node] = std::pair{first, last};
            for (const auto edgeIndex : blockOutgoing[node]) {
                if (const auto target = graphEdges[edgeIndex].target; inBand[target] && isSink(target)) {
                    loopColumns[target] = loopColumns[node];
                }
            }
        }
    }

    // connections spanning columns are split by channel nodes, one per column passed, so blocks keep clear of them
    struct Target {
        float y;          // of the block, so its port meets the neighbour's
        bool  onMainPath; // through a side port, to a block that carries the path on
    };
    struct Connection {
        std::size_t source;
        std::size_t target;
        float       sourcePortY;
        float       targetPortY;
        float       sourceDirectionY;
        float       targetDirectionY;
        float       sourceDirectionX = 1.f;  // 0 for a top or bottom port
        float       targetDirectionX = -1.f; // 0 for a top or bottom port
    };
    const auto                                       sideOf = [&](std::size_t node, float directionY, bool output) { return directionY != 0.f ? 0.f : (output != mirrored[node] ? 1.f : -1.f); };
    std::vector<Size>                                sizes  = nodeSizes;
    std::vector<Edge>                                edges;
    std::vector<bool>                                feedbackEdges;
    std::vector<Connection>                          longEdges;
    std::vector<Connection>                          connections;          // between blocks, as drawn, feedback excluded
    std::vector<std::size_t>                         nodeLevel(bandLevel); // per node: 0 on the forward path, deeper in a feedback band
    std::vector<std::pair<std::size_t, std::size_t>> sideConnections;
    std::vector<std::size_t>                         channelOf; // per channel node
    for (std::size_t i = 0UZ; i < graphEdges.size(); i++) {
        const auto& drawn = graphEdges[i];
        if (drawn.source >= nBlocks || drawn.target >= nBlocks || drawn.source == drawn.target) {
            continue;
        }
        Edge edge = drawn;
        if (!feedbackGraphEdges[i]) {
            const Connection connection{drawn.source, drawn.target, drawn.sourcePortY, drawn.targetPortY, drawn.sourceDirectionY, drawn.targetDirectionY, sideOf(drawn.source, drawn.sourceDirectionY, true), sideOf(drawn.target, drawn.targetDirectionY, false)};
            connections.push_back(connection);
            // laid out from left to right: a connection into a mirrored block runs from its input to the source's output
            const bool forwards  = connection.sourceDirectionX >= 0.f && connection.targetDirectionX <= 0.f && rank[drawn.target] > rank[drawn.source];
            const bool backwards = connection.sourceDirectionX <= 0.f && connection.targetDirectionX >= 0.f && rank[drawn.source] > rank[drawn.target];
            if (backwards) {
                edge = {.source = drawn.target, .target = drawn.source, .sourcePortY = drawn.targetPortY, .targetPortY = drawn.sourcePortY, .sourceDirectionY = drawn.targetDirectionY, .targetDirectionY = drawn.sourceDirectionY, .curved = drawn.curved};
            } else if (!forwards) {
                sideConnections.emplace_back(drawn.source, drawn.target); // beside its blocks: neither a column nor an order of its own
                continue;
            }
        }
        if (feedbackGraphEdges[i] || rank[edge.target] <= rank[edge.source] + 1UZ) {
            edges.push_back(edge);
            feedbackEdges.push_back(feedbackGraphEdges[i]);
            continue;
        }
        const float channelMiddle = options.longEdgeChannelHeight * 0.5f;
        Edge        segment       = edge;
        for (std::size_t column = rank[edge.source] + 1UZ; column < rank[edge.target]; column++) {
            const std::size_t channel = sizes.size();
            sizes.push_back({.width = 0.f, .height = options.longEdgeChannelHeight});
            rank.push_back(column);
            nodeLevel.push_back(std::max(nodeLevel[edge.source], nodeLevel[edge.target]));
            onLoopRow.push_back(onLoopRow[edge.source] && onLoopRow[edge.target]);
            channelOf.push_back(longEdges.size());
            segment.target           = channel;
            segment.targetPortY      = channelMiddle;
            segment.targetDirectionY = 0.f;
            edges.push_back(segment);
            feedbackEdges.push_back(false);
            segment = {.source = channel, .target = edge.target, .sourcePortY = channelMiddle, .targetPortY = edge.targetPortY, .sourceDirectionY = 0.f, .targetDirectionY = edge.targetDirectionY, .curved = edge.curved};
        }
        edges.push_back(segment);
        feedbackEdges.push_back(false);
        longEdges.push_back({edge.source, edge.target, edge.sourcePortY, edge.targetPortY, edge.sourceDirectionY, edge.targetDirectionY, edge.sourceDirectionY != 0.f ? 0.f : 1.f, edge.targetDirectionY != 0.f ? 0.f : -1.f});
    }

    const std::size_t     nNodes = sizes.size();
    std::vector<Position> positions(nNodes);
    std::vector<Indices>  incoming(nNodes);
    std::vector<Indices>  outgoing(nNodes);
    std::vector<float>    clearanceAbove(nNodes, 0.f);
    std::vector<float>    clearanceBelow(nNodes, 0.f);
    std::vector<float>    gapAbove(nNodes, 0.f);         // room for the connections beside a block
    constexpr float       kStackedClearanceShare = 0.5f; // of a top or bottom port's clearance: the last pass widens the gaps where connections need more
    for (std::size_t i = 0UZ; i < edges.size(); i++) {
        const auto& edge = edges[i];
        outgoing[edge.source].push_back(i);
        incoming[edge.target].push_back(i);
        for (const auto& [node, directionY] : {std::pair{edge.source, edge.sourceDirectionY}, std::pair{edge.target, edge.targetDirectionY}}) {
            if (directionY != 0.f) {
                auto& clearance = directionY < 0.f ? clearanceAbove[node] : clearanceBelow[node];
                clearance       = options.verticalPortClearance * kStackedClearanceShare;
            }
        }
    }
    const auto isChannel = [nBlocks](std::size_t node) { return node >= nBlocks; };
    // in the last pass a channel stays on its connection and the blocks of its column give way
    constexpr float    kChannelWeight = 1000.f;
    std::vector<float> layerWeights(nNodes, 1.f);
    // the target port lies this far below the source port when a connection leaves or enters a top or bottom port
    const auto portRise = [&options](const auto& edge) { return options.verticalPortClearance * (edge.sourceDirectionY - edge.targetDirectionY); };

    // connected groups, so separate flowgraphs are placed independently
    std::vector<Indices> components;
    std::vector<bool>    assigned(nNodes, false);
    for (std::size_t root = 0UZ; root < nBlocks; root++) {
        if (assigned[root]) {
            continue;
        }
        auto& component = components.emplace_back();
        component.push_back(root);
        assigned[root] = true;
        auto append    = [&](std::size_t node) {
            if (!assigned[node]) {
                assigned[node] = true;
                component.push_back(node);
            }
        };
        for (std::size_t i = 0UZ; i < component.size(); i++) {
            const auto node = component[i];
            for (const auto edgeIndex : incoming[node]) {
                append(edges[edgeIndex].source);
            }
            for (const auto edgeIndex : outgoing[node]) {
                append(edges[edgeIndex].target);
            }
            for (const auto& [source, target] : sideConnections) {
                if (source == node || target == node) {
                    append(source == node ? target : source);
                }
            }
        }
        std::ranges::sort(component);
    }

    std::vector<std::size_t> order(nNodes, 0UZ);
    std::vector<float>       scores(nNodes);
    std::vector<float>       layerOffsetsY(nNodes);
    std::vector<float>       desiredY(nNodes);
    std::vector<Target>      neighbourTargets;
    std::vector<Size>        componentSizes;
    for (const auto& component : components) {
        // barycentre ordering: each column reordered to reduce connection crossings
        const auto           maxRank = std::ranges::max(component | std::views::transform([&](auto node) { return rank[node]; }));
        std::vector<Indices> layers(maxRank + 1UZ);
        std::vector<Indices> outgoingByLayer(maxRank + 1UZ);
        for (const auto node : component) {
            layers[rank[node]].push_back(node);
            for (const auto edgeIndex : outgoing[node]) {
                if (!feedbackEdges[edgeIndex]) {
                    outgoingByLayer[rank[node]].push_back(edgeIndex);
                }
            }
        }
        for (auto& layer : layers) {
            std::ranges::stable_sort(layer, {}, [&](std::size_t node) { return std::pair{nodeLevel[node], onLoopRow[node]}; });
        }
        if (!previousY.empty()) {
            // a new block or channel starts at the mean earlier height of its laid-out neighbours
            std::vector<float> startY(nNodes, std::numeric_limits<float>::quiet_NaN());
            for (const auto node : component) {
                if (node < previousY.size()) {
                    startY[node] = previousY[node];
                }
            }
            for (const auto& layer : layers) {
                for (const auto node : layer) {
                    if (!std::isnan(startY[node])) {
                        continue;
                    }
                    float       sum   = 0.f;
                    std::size_t count = 0UZ;
                    for (const Indices* edgeIndices : {&incoming[node], &outgoing[node]}) {
                        for (const auto edgeIndex : *edgeIndices) {
                            const auto neighbour = edges[edgeIndex].source == node ? edges[edgeIndex].target : edges[edgeIndex].source;
                            if (!std::isnan(startY[neighbour])) {
                                sum += startY[neighbour];
                                count++;
                            }
                        }
                    }
                    startY[node] = count == 0UZ ? std::numeric_limits<float>::max() : sum / static_cast<float>(count);
                }
            }
            for (auto& layer : layers) {
                std::ranges::stable_sort(layer, {}, [&](std::size_t node) { return std::tuple{nodeLevel[node], onLoopRow[node], startY[node]}; });
            }
        }
        for (const auto& layer : layers) {
            for (std::size_t i = 0UZ; i < layer.size(); i++) {
                order[layer[i]] = i;
            }
        }

        auto portOrder      = [&](std::size_t node, float portY) { return static_cast<float>(order[node]) + portY / std::max(sizes[node].height, 1.f); };
        auto countCrossings = [&] {
            std::size_t count = 0UZ;
            for (const auto& edgeGroup : outgoingByLayer) {
                for (std::size_t i = 0UZ; i < edgeGroup.size(); i++) {
                    const auto& first = edges[edgeGroup[i]];
                    for (std::size_t j = i + 1UZ; j < edgeGroup.size(); j++) {
                        const auto& second = edges[edgeGroup[j]];
                        if (rank[first.target] != rank[second.target]) {
                            continue;
                        }
                        const float sourceDifference = portOrder(first.source, first.sourcePortY) - portOrder(second.source, second.sourcePortY);
                        const float targetDifference = portOrder(first.target, first.targetPortY) - portOrder(second.target, second.targetPortY);
                        count += sourceDifference * targetDifference < 0.f;
                    }
                }
            }
            return count;
        };

        // visit(neighbour, own port y, neighbour port y, how far the own port lies below the neighbour's)
        auto visitNeighbours = [&](std::size_t node, bool predecessors, auto&& visit) {
            for (const auto edgeIndex : predecessors ? incoming[node] : outgoing[node]) {
                if (feedbackEdges[edgeIndex]) {
                    continue;
                }
                const auto& edge = edges[edgeIndex];
                visit(predecessors ? edge.source : edge.target, predecessors ? edge.targetPortY : edge.sourcePortY, predecessors ? edge.sourcePortY : edge.targetPortY, predecessors ? portRise(edge) : -portRise(edge));
            }
        };
        auto sweepLayers = [&](bool predecessors, auto&& update) {
            for (std::size_t i = 1UZ; i < layers.size(); i++) {
                update(layers[predecessors ? i : layers.size() - 1UZ - i]);
            }
        };

        // the best order is kept, as later passes can increase crossings
        auto bestLayers    = layers;
        auto bestCrossings = countCrossings();
        for (std::size_t sweep = 0UZ; sweep < options.crossingMinimizationSweeps && bestCrossings > 0UZ; sweep++) {
            for (const bool predecessors : {true, false}) {
                sweepLayers(predecessors, [&](Indices& layer) {
                    // each block scored by the average vertical order of its neighbours' ports
                    for (const auto node : layer) {
                        float       sum   = 0.f;
                        std::size_t count = 0UZ;
                        visitNeighbours(node, predecessors, [&](std::size_t neighbour, float, float portY, float) {
                            sum += portOrder(neighbour, portY) - 0.5f;
                            count++;
                        });
                        scores[node] = count == 0UZ ? static_cast<float>(order[node]) : sum / static_cast<float>(count);
                    }
                    std::ranges::stable_sort(layer, {}, [&](auto node) { return std::tuple{nodeLevel[node], onLoopRow[node], scores[node]}; });
                    for (std::size_t i = 0UZ; i < layer.size(); i++) {
                        order[layer[i]] = i;
                    }
                });
                if (const auto crossings = countCrossings(); crossings < bestCrossings) {
                    bestCrossings = crossings;
                    bestLayers    = layers;
                }
                if (bestCrossings == 0UZ) {
                    break;
                }
            }
        }
        layers = std::move(bestLayers);

        // columns left to right, each as wide as its widest block; a gap grows with the steepest connection leaving it
        std::vector<float> layerLeftX(layers.size(), 0.f);
        std::vector<float> layerWidths(layers.size(), 0.f);
        Size               componentSize;
        const auto         placeColumns = [&](bool widenForSlopes) {
            componentSize.width = 0.f;
            float gap           = 0.f;
            for (std::size_t i = 0UZ; i < layers.size(); i++) {
                float width = 0.f;
                gap         = options.horizontalNodeSpacing;
                for (const auto node : layers[i]) {
                    width = std::max(width, sizes[node].width);
                    for (const auto edgeIndex : outgoing[node]) {
                        const auto& edge = edges[edgeIndex];
                        if (edge.curved && !feedbackEdges[edgeIndex]) {
                            const auto  columns = static_cast<float>(std::max(rank[edge.target] - rank[node], 1UZ));
                            const float rise    = widenForSlopes ? std::abs(positions[edge.target].y + edge.targetPortY - positions[node].y - edge.sourcePortY) / columns : 0.f;
                            gap                 = std::max(gap, options.curvedConnectionSpacing + options.columnGapPerUnitEdgeSlope * rise);
                        }
                    }
                }
                layerLeftX[i]  = componentSize.width;
                layerWidths[i] = width;
                for (const auto node : layers[i]) {
                    positions[node].x = componentSize.width;
                }
                componentSize.width += width + gap;
            }
            componentSize.width -= gap;
        };
        // channels keep blocks off their connections, not each other: one may overlap the channels beside it
        const auto stackLayer = [&](const Indices& layer) {
            float belowBlocks = 0.f;
            float below       = 0.f;
            for (const auto node : layer) {
                if (isChannel(node)) {
                    layerOffsetsY[node] = belowBlocks;
                    below               = std::max(below, belowBlocks + sizes[node].height + options.verticalNodeSpacing);
                    continue;
                }
                layerOffsetsY[node] = below + clearanceAbove[node] + gapAbove[node];
                belowBlocks         = layerOffsetsY[node] + sizes[node].height + clearanceBelow[node] + options.verticalNodeSpacing;
                below               = belowBlocks;
            }
            return below - options.verticalNodeSpacing;
        };

        placeColumns(false);
        std::vector<float> layerHeights;
        for (const auto& layer : layers) {
            layerHeights.push_back(stackLayer(layer));
            componentSize.height = std::max(componentSize.height, layerHeights.back());
        }
        for (const auto& [layer, height] : std::views::zip(layers, layerHeights)) {
            for (const auto node : layer) {
                positions[node].y = layerOffsetsY[node] + (componentSize.height - height) * 0.5f;
            }
        }

        // y-range over [left, right] of the Bézier the editor draws
        const auto curveYRange = [&](const Connection& connection, float left, float right) -> std::optional<std::pair<float, float>> {
            const auto portPoint = [&](std::size_t node, float portY, float directionX) {
                const float x = positions[node].x + (directionX == 0.f ? sizes[node].width * 0.5f : (directionX > 0.f ? sizes[node].width : 0.f));
                return std::pair{x, positions[node].y + portY};
            };
            const auto [x0, y0]            = portPoint(connection.source, connection.sourcePortY, connection.sourceDirectionX);
            const auto [x3, y3]            = portPoint(connection.target, connection.targetPortY, connection.targetDirectionX);
            const float           strength = options.verticalPortClearance;
            const float           x1       = x0 + connection.sourceDirectionX * strength;
            const float           y1       = y0 + connection.sourceDirectionY * strength;
            const float           x2       = x3 + connection.targetDirectionX * strength;
            const float           y2       = y3 + connection.targetDirectionY * strength;
            float                 minY     = std::numeric_limits<float>::max();
            float                 maxY     = std::numeric_limits<float>::lowest();
            constexpr std::size_t kSamples = 64UZ;
            for (std::size_t i = 0UZ; i <= kSamples; i++) {
                const float t = static_cast<float>(i) / static_cast<float>(kSamples);
                const float u = 1.f - t;
                const float x = u * u * u * x0 + 3.f * u * u * t * x1 + 3.f * u * t * t * x2 + t * t * t * x3;
                if (x < left || x > right) {
                    continue;
                }
                const float y = u * u * u * y0 + 3.f * u * u * t * y1 + 3.f * u * t * t * y2 + t * t * t * y3;
                minY          = std::min(minY, y);
                maxY          = std::max(maxY, y);
            }
            if (minY > maxY) {
                return std::nullopt;
            }
            return std::pair{minY, maxY};
        };
        // a channel spans the drawn connection across its column
        const auto fitChannel = [&](std::size_t channel) {
            const Connection& edge   = longEdges[channelOf[channel - nBlocks]];
            const float       left   = layerLeftX[rank[channel]] - options.verticalNodeSpacing * 0.5f;
            const float       right  = layerLeftX[rank[channel]] + layerWidths[rank[channel]] + options.verticalNodeSpacing * 0.5f;
            const float       middle = 0.5f * (positions[edge.source].y + edge.sourcePortY + positions[edge.target].y + edge.targetPortY);
            const auto [minY, maxY]  = curveYRange(edge, left, right).value_or(std::pair{middle, middle});
            sizes[channel].height    = maxY - minY + options.longEdgeChannelHeight;
            return minY - options.longEdgeChannelHeight * 0.5f;
        };
        // a connection of one of two neighbours in a column keeps clear of the other over its width, unless no gap could make it
        const auto gapForConnectionsBeside = [&](std::size_t upper, std::size_t lower) {
            const float margin     = options.longEdgeChannelHeight * 0.5f;
            const float largestGap = 2.f * options.verticalPortClearance;
            float       gap        = 0.f;
            for (const auto& connection : connections) {
                const bool touchesUpper = connection.source == upper || connection.target == upper;
                const bool touchesLower = connection.source == lower || connection.target == lower;
                if (touchesUpper == touchesLower) {
                    continue;
                }
                const std::size_t other = touchesUpper ? lower : upper;
                if (const auto range = curveYRange(connection, positions[other].x, positions[other].x + sizes[other].width)) {
                    const float missing = touchesUpper ? range->second + margin - positions[lower].y : positions[upper].y + sizes[upper].height + margin - range->first;
                    if (missing <= largestGap) {
                        gap = std::max(gap, missing);
                    }
                }
            }
            return gap;
        };

        // of two middle targets the nearer: a block lines up with a neighbour, never between two (Brandes and Köpf, 2001)
        const auto median = [](std::vector<Target>& targets, float current) {
            const auto onMainPath = std::ranges::partition(targets, &Target::onMainPath);
            auto       candidates = std::ranges::subrange(targets.begin(), onMainPath.begin());
            if (candidates.empty()) {
                candidates = std::ranges::subrange(targets.begin(), targets.end());
            }
            std::ranges::sort(candidates, {}, &Target::y);
            const auto  middle = std::ranges::ssize(candidates) / 2;
            const float lower  = candidates[middle].y;
            if (std::ranges::ssize(candidates) % 2 == 1) {
                return lower;
            }
            const float upper = candidates[middle - 1].y;
            return std::abs(upper - current) <= std::abs(lower - current) ? upper : lower;
        };
        // room below the forward path for the connections returning beneath it
        const auto belowForwardPath = [&](std::size_t node) {
            float bottom = std::numeric_limits<float>::lowest();
            if (node < nBlocks && loopColumns[node]) {
                for (std::size_t column = loopColumns[node]->first; column <= loopColumns[node]->second && column < layers.size(); column++) {
                    for (const auto other : layers[column]) {
                        if (nodeLevel[other] == 0UZ) {
                            bottom = std::max(bottom, positions[other].y + sizes[other].height + clearanceBelow[other] + options.verticalNodeSpacing + options.longEdgeChannelHeight);
                        }
                    }
                }
            }
            return bottom;
        };
        // beside a feedback band the forward path keeps its place and the band gives way; elsewhere a channel weighs `channelWeight`
        const auto weighLayer = [&](const Indices& layer, float channelWeight) -> const std::vector<float>& {
            const bool banded = std::ranges::any_of(layer, [&](std::size_t node) { return nodeLevel[node] > 0UZ; });
            for (const auto node : layer) {
                layerWeights[node] = nodeLevel[node] > 0UZ ? 1.f : (banded ? kChannelWeight : (isChannel(node) ? channelWeight : 1.f));
            }
            return layerWeights;
        };
        const auto alignLayers = [&](std::size_t sweeps) {
            for (std::size_t sweep = 0UZ; sweep < sweeps; sweep++) {
                for (const bool predecessors : {true, false}) {
                    sweepLayers(predecessors, [&](const Indices& layer) {
                        for (const auto node : layer) {
                            if (isChannel(node)) {
                                desiredY[node] = fitChannel(node);
                                continue;
                            }
                            neighbourTargets.clear();
                            // the forward path places its feedback band, not the other way round
                            visitNeighbours(node, predecessors, [&](std::size_t neighbour, float ownPortY, float neighbourPortY, float rise) {
                                if (!isChannel(neighbour) && nodeLevel[neighbour] <= nodeLevel[node]) {
                                    const bool continues = predecessors || std::ranges::any_of(outgoing[neighbour], [&](std::size_t e) { return !feedbackEdges[e]; });
                                    neighbourTargets.push_back({.y = positions[neighbour].y + neighbourPortY + rise - ownPortY, .onMainPath = rise == 0.f && continues});
                                }
                            });
                            for (const auto& edge : longEdges) {
                                if ((predecessors ? edge.target == node : edge.source == node) && nodeLevel[predecessors ? edge.source : edge.target] <= nodeLevel[node]) {
                                    const float rise = portRise(edge);
                                    neighbourTargets.push_back({.y = predecessors ? positions[edge.source].y + edge.sourcePortY + rise - edge.targetPortY : positions[edge.target].y + edge.targetPortY - rise - edge.sourcePortY, .onMainPath = false});
                                }
                            }
                            if (node < nBlocks && ringAbove[node]) {
                                const auto above = *ringAbove[node];
                                neighbourTargets.assign(1UZ, Target{.y = positions[above].y + sizes[above].height + clearanceBelow[above] + options.verticalNodeSpacing, .onMainPath = true});
                            }
                            desiredY[node] = std::max(neighbourTargets.empty() ? positions[node].y : median(neighbourTargets, positions[node].y), belowForwardPath(node));
                        }
                        stackLayer(layer);
                        compactLayer(layer, layerOffsetsY, desiredY, weighLayer(layer, 1.f), positions);
                    });
                }
            }
        };
        alignLayers(options.coordinateAssignmentSweeps);
        placeColumns(true);
        alignLayers(2UZ);
        placeColumns(true);
        for (auto& layer : layers) {
            const bool hasChannels = std::ranges::any_of(layer, isChannel);
            for (const auto node : layer) {
                desiredY[node] = isChannel(node) ? fitChannel(node) : positions[node].y;
            }
            // a block between two channels without room for it moves past one of them; blocks keep their order, as do channels
            const auto centreOf = [&](std::size_t node) { return desiredY[node] + sizes[node].height * 0.5f; };
            Indices    blocks   = layer | std::views::filter([&](std::size_t node) { return !isChannel(node); }) | std::ranges::to<Indices>();
            Indices    channels = layer | std::views::filter(isChannel) | std::ranges::to<Indices>();
            layer.clear();
            for (auto block = blocks.begin(), channel = channels.begin(); block != blocks.end() || channel != channels.end();) {
                const bool takeChannel = channel != channels.end() && (block == blocks.end() || centreOf(*channel) < centreOf(*block));
                layer.push_back(takeChannel ? *channel++ : *block++);
            }
            const auto& weights = weighLayer(layer, kChannelWeight);
            if (hasChannels) {
                stackLayer(layer);
                compactLayer(layer, layerOffsetsY, desiredY, weights, positions);
                // a channel pushed off its connection by a block trades places with that block, while this brings the channels closer
                const auto channelsOff = [&] {
                    float off = 0.f;
                    for (const auto node : layer | std::views::filter(isChannel)) {
                        off += std::abs(positions[node].y - desiredY[node]);
                    }
                    return off;
                };
                for (std::size_t swap = 0UZ; swap < layer.size(); swap++) {
                    const auto pushed = std::ranges::find_if(layer, [&](std::size_t node) { return isChannel(node) && std::abs(positions[node].y - desiredY[node]) > sizes[node].height * 0.5f; });
                    if (pushed == layer.end()) {
                        break;
                    }
                    const auto i    = static_cast<std::size_t>(std::distance(layer.begin(), pushed));
                    const bool down = positions[*pushed].y > desiredY[*pushed];
                    const auto j    = down ? i - 1UZ : i + 1UZ;
                    if ((down && i == 0UZ) || j >= layer.size() || isChannel(layer[j])) {
                        break;
                    }
                    const float before = channelsOff();
                    const auto  saved  = layer | std::views::transform([&](std::size_t node) { return positions[node].y; }) | std::ranges::to<std::vector>();
                    std::swap(layer[i], layer[j]);
                    stackLayer(layer);
                    compactLayer(layer, layerOffsetsY, desiredY, weights, positions);
                    if (channelsOff() >= before) {
                        std::swap(layer[i], layer[j]);
                        for (const auto& [node, y] : std::views::zip(layer, saved)) {
                            positions[node].y = y;
                        }
                        break;
                    }
                }
            }
            constexpr std::size_t kWideningRounds = 4UZ;
            for (std::size_t round = 0UZ; round < kWideningRounds; round++) {
                bool widened = false;
                for (std::size_t i = 1UZ; i < layer.size(); i++) {
                    const std::size_t upper = layer[i - 1UZ];
                    const std::size_t lower = layer[i];
                    if (isChannel(upper) || isChannel(lower)) {
                        continue;
                    }
                    if (const float missing = gapForConnectionsBeside(upper, lower); missing > 0.5f) {
                        const float tightest = sizes[upper].height + clearanceBelow[upper] + options.verticalNodeSpacing + clearanceAbove[lower];
                        gapAbove[lower]      = std::max(0.f, positions[lower].y - positions[upper].y + 2.f * missing - tightest);
                        widened              = true;
                    }
                }
                if (!widened) {
                    break;
                }
                for (const auto node : layer) {
                    desiredY[node] = positions[node].y;
                }
                stackLayer(layer);
                compactLayer(layer, layerOffsetsY, desiredY, weights, positions);
            }
        }

        const auto minY      = std::ranges::min(component | std::views::transform([&](auto node) { return positions[node].y - clearanceAbove[node]; }));
        componentSize.height = 0.f;
        for (const auto node : component) {
            positions[node].y -= minY;
            componentSize.height = std::max(componentSize.height, positions[node].y + sizes[node].height + clearanceBelow[node]);
        }
        componentSizes.push_back(componentSize);
    }

    const float gap                                 = options.verticalComponentSpacing;
    const auto  packComponentsTowardsWidthPerHeight = [&] {
        const auto pack   = [&](float rowWidth) { return computeFixedBlockWrappingWithGap(componentSizes, rowWidth + 2.f * gap, gap, 1UZ); };
        const auto misfit = [&](const WrappedRows& rows) { return std::abs(std::log(rows.containerSize.width / rows.containerSize.height / options.packedWidthPerHeight)); };
        auto       placed = pack(std::ranges::fold_left(componentSizes | std::views::transform(&Size::width), 0.f, [](float a, float b) { return std::max(a, b); }));
        if (options.packedWidthPerHeight <= 0.f) {
            return placed;
        }
        float rowWidth = -gap;
        for (const Size& size : componentSizes) {
            rowWidth += size.width + gap;
            if (auto candidate = pack(rowWidth); misfit(candidate) < misfit(placed)) {
                placed = std::move(candidate);
            }
        }
        return placed;
    };
    const WrappedRows placed = packComponentsTowardsWidthPerHeight();
    for (const auto& [component, offset] : std::views::zip(components, placed.offsets)) {
        for (const auto node : component) {
            positions[node].x += offset.x - gap + options.padding;
            positions[node].y += offset.y - gap + options.padding;
        }
    }
    positions.resize(nBlocks);
    return {.positions = std::move(positions), .mirrored = std::move(mirrored)};
}

// a tapped delay line in textbook form: delays stacked, each gain below its delay, adder columns summing up into the head's row
struct Ladder {
    Indices                  members;
    std::vector<Position>    offsets; // per member, from the ladder's top left
    std::vector<Orientation> orientations;
    Size                     size;
};

[[nodiscard]] std::vector<Ladder> findLadders(const std::vector<Size>& sizes, const std::vector<Edge>& edges, std::span<const Frame> frames, const Options& options) {
    const std::size_t    n = sizes.size();
    std::vector<Indices> outgoing(n);
    std::vector<Indices> incoming(n);
    for (std::size_t i = 0UZ; i < edges.size(); i++) {
        if (const auto& edge = edges[i]; edge.source < n && edge.target < n && edge.source != edge.target) {
            outgoing[edge.source].push_back(i);
            incoming[edge.target].push_back(i);
        }
    }
    const auto frameOf       = [&](std::size_t node) { return node < frames.size() ? frames[node] : Frame::fixed; };
    const auto oneOutputPort = [&](std::size_t node) { return !outgoing[node].empty() && std::ranges::all_of(outgoing[node], [&](std::size_t e) { return edges[e].sourcePortY == edges[outgoing[node].front()].sourcePortY && edges[e].sourceDirectionY == edges[outgoing[node].front()].sourceDirectionY; }); };
    const auto isAdder       = [&](std::size_t node) { return frameOf(node) == Frame::round && incoming[node].size() >= 2UZ && oneOutputPort(node); };
    const auto isRung        = [&](std::size_t node) { return frameOf(node) != Frame::round && incoming[node].size() == 1UZ && outgoing[node].size() == 1UZ && isAdder(edges[outgoing[node].front()].target); };
    const auto isDelay       = [&](std::size_t node) { return frameOf(node) == Frame::rectangle && incoming[node].size() == 1UZ && oneOutputPort(node) && !isRung(node); };
    const auto sourceOf      = [&](std::size_t node) { return edges[incoming[node].front()].source; };
    const auto next          = [&](std::size_t node) -> std::optional<std::size_t> {
        std::optional<std::size_t> found;
        for (const auto e : outgoing[node]) {
            if (const auto target = edges[e].target; isDelay(target)) {
                if (found) {
                    return std::nullopt;
                }
                found = target;
            }
        }
        return found;
    };

    struct Spine {
        std::size_t head;
        Indices     delays;
    };
    std::vector<Spine> spines;
    std::vector<bool>  inSpine(n, false);
    for (std::size_t first = 0UZ; first < n; first++) {
        if (!isDelay(first) || inSpine[first] || (isDelay(sourceOf(first)) && next(sourceOf(first)) == first)) {
            continue;
        }
        Spine spine{.head = sourceOf(first), .delays = {}};
        for (std::optional<std::size_t> delay = first; delay && !inSpine[*delay]; delay = next(*delay)) {
            inSpine[*delay] = true;
            spine.delays.push_back(*delay);
        }
        const bool tapped = std::ranges::all_of(spine.delays, [&](std::size_t delay) {
            const auto following = next(delay);
            const auto taps      = std::ranges::count_if(outgoing[delay], [&](std::size_t e) { return isRung(edges[e].target); });
            return taps >= 1 && std::ranges::all_of(outgoing[delay], [&](std::size_t e) { return edges[e].target == following || isRung(edges[e].target); });
        });
        if (spine.delays.size() >= 2UZ && tapped && !inSpine[spine.head]) {
            spines.push_back(std::move(spine));
        }
    }

    std::vector<Ladder> ladders;
    std::vector<bool>   claimed(n, false);
    for (std::size_t seed = 0UZ; seed < spines.size(); seed++) {
        std::vector<std::size_t>    row(n, 0UZ);
        std::vector<std::ptrdiff_t> spineOf(n, -1); // of a delay, a head and a rung
        Indices                     spineIds{seed};
        Indices                     rungs;
        Indices                     adders;
        std::vector<bool>           isMember(n, false);
        const auto                  addAdder = [&](std::size_t adder) {
            if (!isMember[adder]) {
                isMember[adder] = true;
                adders.push_back(adder);
            }
        };
        for (std::size_t s = 0UZ; s < spineIds.size(); s++) {
            const Spine& spine  = spines[spineIds[s]];
            spineOf[spine.head] = static_cast<std::ptrdiff_t>(spineIds[s]);
            Indices tapped{spine.head};
            for (std::size_t i = 0UZ; i < spine.delays.size(); i++) {
                const auto delay = spine.delays[i];
                isMember[delay]  = true;
                row[delay]       = i + 1UZ;
                spineOf[delay]   = static_cast<std::ptrdiff_t>(spineIds[s]);
                tapped.push_back(delay);
            }
            for (const auto source : tapped) {
                for (const auto e : outgoing[source]) {
                    if (const auto rung = edges[e].target; isRung(rung) && !isMember[rung]) {
                        isMember[rung] = true;
                        row[rung]      = row[source];
                        spineOf[rung]  = static_cast<std::ptrdiff_t>(spineIds[s]);
                        rungs.push_back(rung);
                        addAdder(edges[outgoing[rung].front()].target);
                    }
                }
            }
            for (std::size_t a = 0UZ; a < adders.size(); a++) {
                const auto adder = adders[a];
                if (outgoing[adder].size() == 1UZ && isAdder(edges[outgoing[adder].front()].target)) {
                    addAdder(edges[outgoing[adder].front()].target);
                }
                for (std::size_t other = 0UZ; other < spines.size(); other++) {
                    if (spines[other].head == adder && !std::ranges::contains(spineIds, other)) {
                        spineIds.push_back(other);
                    }
                }
            }
        }
        const auto memberOfOther = [&](std::size_t node) { return claimed[node]; };
        if (std::ranges::any_of(spineIds, [&](std::size_t s) { return s < seed; }) || std::ranges::any_of(adders, memberOfOther) || std::ranges::any_of(rungs, memberOfOther)) {
            continue;
        }

        // adder chains: each adder feeds the bottom or top of the next one up, the last one leaves the ladder or heads a delay line
        std::vector<std::optional<std::size_t>> chainNext(n);
        std::vector<std::size_t>                predecessors(n, 0UZ);
        for (const auto adder : adders) {
            if (outgoing[adder].size() == 1UZ && edges[outgoing[adder].front()].targetDirectionY != 0.f && isMember[edges[outgoing[adder].front()].target] && isAdder(edges[outgoing[adder].front()].target)) {
                chainNext[adder] = edges[outgoing[adder].front()].target;
                predecessors[*chainNext[adder]]++;
            }
        }
        std::vector<Indices>        chains; // from the last adder down
        std::vector<std::ptrdiff_t> chainOf(n, -1);
        bool                        valid = std::ranges::all_of(adders, [&](std::size_t adder) { return predecessors[adder] <= 1UZ; });
        for (const auto adder : adders) {
            if (!valid || chainNext[adder]) {
                continue;
            }
            Indices chain{adder};
            for (bool extended = true; extended;) {
                extended = false;
                for (const auto other : adders) {
                    if (chainNext[other] == chain.back()) {
                        chain.push_back(other);
                        extended = true;
                        break;
                    }
                }
            }
            for (const auto member : chain) {
                chainOf[member] = static_cast<std::ptrdiff_t>(chains.size());
            }
            chains.push_back(std::move(chain));
        }
        valid = valid && std::ranges::all_of(adders, [&](std::size_t adder) { return chainOf[adder] >= 0; });
        for (const auto adder : adders) {
            for (const auto e : incoming[adder]) {
                const auto source = edges[e].source;
                const bool inside = (isMember[source] && spineOf[source] >= 0 && std::ranges::contains(rungs, source)) || chainNext[source] == adder;
                valid             = valid && (inside || !chainNext[adder]);
            }
        }
        // rows: a line's head on row 0, a delay's taps on its row, an adder on the row of its highest rung, strictly above the adder below
        for (const auto& chain : chains) {
            for (const auto adder : chain) {
                const bool heads = spineOf[adder] >= 0 && spines[static_cast<std::size_t>(spineOf[adder])].head == adder;
                row[adder]       = std::numeric_limits<std::size_t>::max();
                if (heads) {
                    row[adder] = 0UZ;
                }
                for (const auto e : incoming[adder]) {
                    if (const auto source = edges[e].source; std::ranges::contains(rungs, source)) {
                        row[adder] = std::min(row[adder], row[source]);
                    }
                }
                if (row[adder] == std::numeric_limits<std::size_t>::max()) {
                    row[adder] = chainNext[adder] ? row[*chainNext[adder]] + 1UZ : 0UZ;
                }
                valid = valid && (!chainNext[adder] || row[adder] > row[*chainNext[adder]]);
            }
        }
        if (!valid) {
            continue;
        }

        // columns: the delay lines and the adder chains ordered left to right, each rung between its line and its chain
        const std::size_t                                nUnits      = spineIds.size() + chains.size();
        const auto                                       unitOfChain = [&](std::size_t adder) { return spineIds.size() + static_cast<std::size_t>(chainOf[adder]); };
        const auto                                       unitOfSpine = [&](std::ptrdiff_t spine) { return static_cast<std::size_t>(std::ranges::find(spineIds, static_cast<std::size_t>(spine)) - spineIds.begin()); };
        std::vector<std::pair<std::size_t, std::size_t>> leftOf;                     // (left unit, right unit)
        std::vector<std::ptrdiff_t>                      rungSide(chains.size(), 0); // -1: rungs from the left, +1: from the right
        std::vector<bool>                                mirroredRung(n, false);
        for (std::size_t u = 0UZ; u < spineIds.size(); u++) {
            const auto head = spines[spineIds[u]].head;
            if (isMember[head] && chainOf[head] >= 0) {
                leftOf.emplace_back(unitOfChain(head), u);
            }
        }
        for (const auto rung : rungs) {
            const auto adder     = edges[outgoing[rung].front()].target;
            const auto spineUnit = unitOfSpine(spineOf[rung]);
            const auto head      = spines[spineIds[spineUnit]].head;
            const bool feedback  = isMember[head] && chainOf[head] == chainOf[adder];
            leftOf.emplace_back(feedback ? unitOfChain(adder) : spineUnit, feedback ? spineUnit : unitOfChain(adder));
            mirroredRung[rung]         = feedback;
            auto&                side  = rungSide[static_cast<std::size_t>(chainOf[adder])];
            const std::ptrdiff_t comes = feedback ? 1 : -1;
            valid                      = valid && (side == 0 || side == comes);
            side                       = comes;
        }
        for (const auto& chain : chains) {
            const auto last = chain.front();
            for (const auto e : outgoing[last]) {
                if (const auto target = edges[e].target; isMember[target] && chainOf[target] >= 0 && chainOf[target] != chainOf[last]) {
                    leftOf.emplace_back(unitOfChain(last), unitOfChain(target));
                }
            }
        }
        std::vector<std::size_t> pending(nUnits, 0UZ);
        for (const auto& [left, right] : leftOf) {
            pending[right]++;
        }
        Indices order;
        for (std::vector<bool> placed(nUnits, false); order.size() < nUnits;) {
            const auto ready = std::ranges::find_if(std::views::iota(0UZ, nUnits), [&](std::size_t u) { return !placed[u] && pending[u] == 0UZ; });
            if (ready == std::views::iota(0UZ, nUnits).end()) {
                break;
            }
            placed[*ready] = true;
            order.push_back(*ready);
            for (const auto& [left, right] : leftOf) {
                if (left == *ready) {
                    pending[right]--;
                }
            }
        }
        if (!valid || order.size() != nUnits) {
            continue;
        }
        std::vector<std::size_t> columnOfUnit(nUnits, 0UZ);
        for (std::size_t i = 0UZ; i < order.size(); i++) {
            columnOfUnit[order[i]] = 2UZ * i;
        }
        Ladder                   ladder;
        std::vector<std::size_t> column(n, 0UZ);
        for (std::size_t u = 0UZ; u < spineIds.size(); u++) {
            for (const auto delay : spines[spineIds[u]].delays) {
                ladder.members.push_back(delay);
                ladder.orientations.push_back(Orientation::topToBottom);
                column[delay] = columnOfUnit[u];
            }
        }
        for (const auto rung : rungs) {
            const auto spineColumn = columnOfUnit[unitOfSpine(spineOf[rung])];
            const auto chainColumn = columnOfUnit[unitOfChain(edges[outgoing[rung].front()].target)];
            valid                  = valid && (std::max(spineColumn, chainColumn) - std::min(spineColumn, chainColumn) == 2UZ);
            ladder.members.push_back(rung);
            ladder.orientations.push_back(mirroredRung[rung] ? Orientation::rightToLeft : Orientation::leftToRight);
            column[rung] = (spineColumn + chainColumn) / 2UZ;
        }
        for (const auto adder : adders) {
            const auto side = rungSide[static_cast<std::size_t>(chainOf[adder])];
            valid           = valid && (chainNext[adder] || std::ranges::none_of(incoming[adder], [&](std::size_t e) { return mirroredRung[edges[e].source]; }));
            ladder.members.push_back(adder);
            ladder.orientations.push_back(!chainNext[adder] ? Orientation::leftToRight : (side > 0 ? Orientation::upwardMirrored : Orientation::upward));
            column[adder] = columnOfUnit[unitOfChain(adder)];
        }
        // links from and to outside: an input on the left, top or bottom, an output on the right, top or bottom
        for (std::size_t m = 0UZ; m < ladder.members.size() && valid; m++) {
            const auto node = ladder.members[m];
            for (const auto e : outgoing[node]) {
                valid = valid && (isMember[edges[e].target] || orientedPort(sizes[node], ladder.orientations[m], edges[e].sourcePortY, edges[e].sourceDirectionY, true).direction.x >= 0.f);
            }
            for (const auto e : incoming[node]) {
                valid = valid && (isMember[edges[e].source] || orientedPort(sizes[node], ladder.orientations[m], edges[e].targetPortY, edges[e].targetDirectionY, false).direction.x <= 0.f);
            }
        }
        if (!valid) {
            continue;
        }

        // geometry: a row line per row, the delays between their row lines, every other member centred on its row line
        const std::size_t  rows    = std::ranges::max(ladder.members | std::views::transform([&](std::size_t node) { return row[node]; })) + 1UZ;
        const std::size_t  columns = 2UZ * nUnits - 1UZ;
        std::vector<float> rowHeight(rows, 0.f);
        std::vector<float> delayHeight(rows, 0.f);
        std::vector<float> columnWidth(columns, 0.f);
        for (std::size_t m = 0UZ; m < ladder.members.size(); m++) {
            const auto node           = ladder.members[m];
            auto&      height         = ladder.orientations[m] == Orientation::topToBottom ? delayHeight[row[node]] : rowHeight[row[node]];
            height                    = std::max(height, sizes[node].height);
            columnWidth[column[node]] = std::max(columnWidth[column[node]], sizes[node].width);
        }
        std::vector<float> rowLine(rows, 0.f);
        for (std::size_t r = 1UZ; r < rows; r++) {
            rowLine[r] = rowLine[r - 1UZ] + std::max(delayHeight[r] + options.verticalPortClearance, (rowHeight[r - 1UZ] + rowHeight[r]) / 2.f + options.verticalNodeSpacing);
        }
        std::vector<float> columnLeft(columns, 0.f);
        for (std::size_t c = 1UZ; c < columns; c++) {
            columnLeft[c] = columnLeft[c - 1UZ] + columnWidth[c - 1UZ] + options.horizontalNodeSpacing / 2.f;
        }
        Position topLeft{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        for (std::size_t m = 0UZ; m < ladder.members.size(); m++) {
            const auto  node   = ladder.members[m];
            const float middle = ladder.orientations[m] == Orientation::topToBottom ? (rowLine[row[node] - 1UZ] + rowLine[row[node]]) / 2.f : rowLine[row[node]];
            ladder.offsets.push_back({columnLeft[column[node]] + (columnWidth[column[node]] - sizes[node].width) / 2.f, middle - sizes[node].height / 2.f});
            topLeft = {std::min(topLeft.x, ladder.offsets.back().x), std::min(topLeft.y, ladder.offsets.back().y)};
        }
        for (std::size_t m = 0UZ; m < ladder.members.size(); m++) {
            auto& offset               = ladder.offsets[m];
            offset                     = {offset.x - topLeft.x, offset.y - topLeft.y};
            ladder.size                = {std::max(ladder.size.width, offset.x + sizes[ladder.members[m]].width), std::max(ladder.size.height, offset.y + sizes[ladder.members[m]].height)};
            claimed[ladder.members[m]] = true;
        }
        ladders.push_back(std::move(ladder));
    }
    return ladders;
}

} // namespace

PortPoint turnedPort(PortPoint declared, Size declaredSize, Size drawnSize, Orientation orientation) {
    const auto      shareOf = [](float at, float length) { return length > 0.f ? at / length : .5f; };
    const PortPoint turned{{shareOf(declared.at.y, declaredSize.height) * drawnSize.width, shareOf(declared.at.x, declaredSize.width) * drawnSize.height}, {declared.direction.y, declared.direction.x}};
    return orientation == Orientation::bottomToTop ? PortPoint{{turned.at.x, drawnSize.height - turned.at.y}, {turned.direction.x, -turned.direction.y}} : turned;
}

PortPoint orientedPort(Size size, Orientation orientation, float portY, float directionY, bool output) {
    const PortPoint top{{size.width / 2.f, 0.f}, {0.f, -1.f}};
    const PortPoint vertical{{size.width / 2.f, portY}, {0.f, directionY}};
    const auto      side = [&](bool right) { return PortPoint{{right ? size.width : 0.f, portY}, {right ? 1.f : -1.f, 0.f}}; };
    switch (orientation) {
    case Orientation::leftToRight: return directionY != 0.f ? vertical : side(output);
    case Orientation::rightToLeft: return directionY != 0.f ? vertical : side(!output);
    case Orientation::topToBottom:
    case Orientation::bottomToTop: return turnedPort(orientedPort(size, Orientation::leftToRight, portY, directionY, output), size, size, orientation);
    case Orientation::upward: return output ? top : (directionY != 0.f ? vertical : side(false));
    case Orientation::upwardMirrored: return output ? top : (directionY != 0.f ? vertical : side(true));
    }
    std::unreachable();
}

Layout compute(const std::vector<Size>& nodeSizes, const std::vector<Edge>& edges, const Options& options, std::span<const float> previousAcross, std::span<const Frame> frames) {
    const std::size_t nBlocks = nodeSizes.size();
    Layout            layout{.positions = {}, .orientations = std::vector(nBlocks, Orientation::leftToRight), .links = {}};
    if (nBlocks == 0UZ) {
        return layout;
    }
    if (options.flow == Flow::topToBottom) { // the layout left to right of the graph mirrored at the diagonal, without ladders
        std::vector<Size> drawnSizes;
        std::vector<Size> transposedSizes;
        for (std::size_t node = 0UZ; node < nBlocks; node++) {
            const Frame frame         = node < frames.size() ? frames[node] : Frame::rectangle;
            layout.orientations[node] = frame == Frame::fixed ? Orientation::leftToRight : Orientation::topToBottom;
            drawnSizes.push_back(frame == Frame::fixed ? nodeSizes[node] : turnedSize(nodeSizes[node], frame));
            transposedSizes.push_back({.width = drawnSizes.back().height, .height = drawnSizes.back().width});
        }
        const auto drawnPort = [&](std::size_t node, float portY, float directionY, bool output) {
            const PortPoint declared = orientedPort(nodeSizes[node], Orientation::leftToRight, portY, directionY, output);
            return isTurned(layout.orientations[node]) ? turnedPort(declared, nodeSizes[node], drawnSizes[node], layout.orientations[node]) : declared;
        };
        std::vector<Edge> transposedEdges;
        for (const auto& edge : edges | std::views::filter([nBlocks](const Edge& candidate) { return candidate.source < nBlocks && candidate.target < nBlocks; })) {
            const PortPoint source = drawnPort(edge.source, edge.sourcePortY, edge.sourceDirectionY, true);
            const PortPoint target = drawnPort(edge.target, edge.targetPortY, edge.targetDirectionY, false);
            transposedEdges.push_back({.source = edge.source, .target = edge.target, .sourcePortY = source.at.x, .targetPortY = target.at.x, .sourceDirectionY = source.direction.x, .targetDirectionY = target.direction.x, .curved = edge.curved});
        }
        Options leftToRight              = options;
        leftToRight.flow                 = Flow::leftToRight;
        leftToRight.packedWidthPerHeight = options.packedWidthPerHeight > 0.f ? 1.f / options.packedWidthPerHeight : 0.f;
        const Layout transposed          = compute(transposedSizes, transposedEdges, leftToRight, previousAcross);
        for (std::size_t node = 0UZ; node < nBlocks; node++) {
            layout.positions.push_back({transposed.positions[node].y, transposed.positions[node].x});
            if (transposed.orientations[node] == Orientation::rightToLeft && isTurned(layout.orientations[node])) {
                layout.orientations[node] = Orientation::bottomToTop;
            }
        }
        for (const auto& edge : edges) {
            const auto pointOf = [&](std::size_t node, float portY, float directionY, bool output) {
                if (node >= nBlocks) {
                    return PortPoint{};
                }
                PortPoint port = drawnPort(node, portY, directionY, output);
                port.at        = {layout.positions[node].x + port.at.x, layout.positions[node].y + port.at.y};
                return port;
            };
            layout.links.push_back({pointOf(edge.source, edge.sourcePortY, edge.sourceDirectionY, true), pointOf(edge.target, edge.targetPortY, edge.targetDirectionY, false)});
        }
        return layout;
    }
    // a ladder is laid out as one block of its size, its members at their offsets in it
    const auto               ladders = findLadders(nodeSizes, edges, frames, options);
    std::vector<std::size_t> reducedOf(nBlocks);
    std::vector<Size>        reducedSizes;
    std::vector<float>       reducedPreviousY;
    std::vector<Position>    offsetOf(nBlocks);
    std::vector<bool>        inLadder(nBlocks, false);
    for (std::size_t node = 0UZ; node < nBlocks; node++) {
        if (std::ranges::none_of(ladders, [node](const Ladder& ladder) { return std::ranges::contains(ladder.members, node); })) {
            reducedOf[node] = reducedSizes.size();
            reducedSizes.push_back(nodeSizes[node]);
            if (!previousAcross.empty()) {
                reducedPreviousY.push_back(node < previousAcross.size() ? previousAcross[node] : std::numeric_limits<float>::quiet_NaN());
            }
        }
    }
    for (const auto& ladder : ladders) {
        float earlier = std::numeric_limits<float>::quiet_NaN();
        for (std::size_t m = 0UZ; m < ladder.members.size(); m++) {
            const auto node           = ladder.members[m];
            reducedOf[node]           = reducedSizes.size();
            offsetOf[node]            = ladder.offsets[m];
            inLadder[node]            = true;
            layout.orientations[node] = ladder.orientations[m];
            if (std::isnan(earlier) && node < previousAcross.size() && !std::isnan(previousAcross[node])) {
                earlier = previousAcross[node] - ladder.offsets[m].y;
            }
        }
        reducedSizes.push_back(ladder.size);
        if (!previousAcross.empty()) {
            reducedPreviousY.push_back(earlier);
        }
    }
    const auto portOf = [&](std::size_t node, float portY, float directionY, bool output) {
        const PortPoint port = orientedPort(nodeSizes[node], layout.orientations[node], portY, directionY, output);
        return std::pair{offsetOf[node].y + port.at.y, port.direction.y};
    };
    std::vector<Edge> reducedEdges;
    for (const auto& edge : edges) {
        if (edge.source >= nBlocks || edge.target >= nBlocks || reducedOf[edge.source] == reducedOf[edge.target]) {
            continue;
        }
        const auto [sourcePortY, sourceDirectionY] = inLadder[edge.source] ? portOf(edge.source, edge.sourcePortY, edge.sourceDirectionY, true) : std::pair{edge.sourcePortY, edge.sourceDirectionY};
        const auto [targetPortY, targetDirectionY] = inLadder[edge.target] ? portOf(edge.target, edge.targetPortY, edge.targetDirectionY, false) : std::pair{edge.targetPortY, edge.targetDirectionY};
        reducedEdges.push_back({.source = reducedOf[edge.source], .target = reducedOf[edge.target], .sourcePortY = sourcePortY, .targetPortY = targetPortY, .sourceDirectionY = sourceDirectionY, .targetDirectionY = targetDirectionY, .curved = edge.curved});
    }
    const Layered placed = layered(reducedSizes, reducedEdges, options, reducedPreviousY);
    layout.positions.resize(nBlocks);
    for (std::size_t node = 0UZ; node < nBlocks; node++) {
        const Position& at     = placed.positions[reducedOf[node]];
        layout.positions[node] = {at.x + offsetOf[node].x, at.y + offsetOf[node].y};
        if (!inLadder[node] && placed.mirrored[reducedOf[node]]) {
            layout.orientations[node] = Orientation::rightToLeft;
        }
    }
    layout.links.reserve(edges.size());
    for (const auto& edge : edges) {
        const auto pointOf = [&](std::size_t node, float portY, float directionY, bool output) {
            if (node >= nBlocks) {
                return PortPoint{};
            }
            PortPoint port = orientedPort(nodeSizes[node], layout.orientations[node], portY, directionY, output);
            port.at        = {layout.positions[node].x + port.at.x, layout.positions[node].y + port.at.y};
            return port;
        };
        layout.links.push_back({pointOf(edge.source, edge.sourcePortY, edge.sourceDirectionY, true), pointOf(edge.target, edge.targetPortY, edge.targetDirectionY, false)});
    }
    return layout;
}

Flow placedFlow(std::span<const Position> positions, std::span<const Size> sizes, std::span<const Edge> edges) {
    std::ptrdiff_t belowMinusRight = 0;
    for (const Edge& edge : edges | std::views::filter([&](const Edge& candidate) { return candidate.source < positions.size() && candidate.target < positions.size() && candidate.source < sizes.size(); })) {
        const Position& source = positions[edge.source];
        const Position& target = positions[edge.target];
        belowMinusRight += (target.y >= source.y + sizes[edge.source].height ? 1 : 0) - (target.x >= source.x + sizes[edge.source].width ? 1 : 0);
    }
    return belowMinusRight > 0 ? Flow::topToBottom : Flow::leftToRight;
}

std::vector<std::size_t> interchangeableInputOrder(std::span<const Position> anchors, std::span<const std::optional<float>> sourceY) {
    const std::size_t count    = std::min(anchors.size(), sourceY.size());
    auto              byHeight = std::views::iota(0UZ, count) | std::ranges::to<std::vector>();
    std::ranges::stable_sort(byHeight, {}, [&anchors](std::size_t anchor) { return std::pair{anchors[anchor].y, anchors[anchor].x}; });
    auto connected = std::views::iota(0UZ, count) | std::views::filter([&sourceY](std::size_t input) { return sourceY[input].has_value(); }) | std::ranges::to<std::vector>();
    std::ranges::stable_sort(connected, {}, [&sourceY](std::size_t input) { return *sourceY[input]; });

    std::vector<std::size_t> inputAtAnchor(count, count);
    for (const auto& [anchor, input] : std::views::zip(byHeight, connected)) {
        inputAtAnchor[anchor] = input;
    }
    auto unconnected = std::views::iota(0UZ, count) | std::views::filter([&sourceY](std::size_t input) { return !sourceY[input].has_value(); });
    auto next        = unconnected.begin();
    for (auto& input : inputAtAnchor) {
        if (input == count) {
            input = *next++;
        }
    }
    return inputAtAnchor;
}

WrappedRows computeFixedBlockWrappingWithGap(std::span<const Size> nodeSizes, float minimumContainerWidth, float gap, std::size_t minimumNodesOnFirstRow) {
    WrappedRows result;
    if (nodeSizes.empty()) {
        return result;
    }
    result.offsets.reserve(nodeSizes.size());

    float       x          = gap;
    float       y          = gap;
    float       rowHeight  = 0.f;
    float       widestRow  = 0.f;
    std::size_t nodesInRow = 0UZ;
    for (std::size_t i = 0UZ; i < nodeSizes.size(); i++) {
        const Size& node = nodeSizes[i];
        if (nodesInRow > 0UZ && i >= minimumNodesOnFirstRow && x + node.width + gap > minimumContainerWidth) {
            x = gap;
            y += rowHeight + gap;
            rowHeight  = 0.f;
            nodesInRow = 0UZ;
        }
        result.offsets.push_back({x, y});
        x += node.width + gap;
        rowHeight = std::max(rowHeight, node.height);
        widestRow = std::max(widestRow, x);
        nodesInRow++;
    }

    result.containerSize = {.width = std::max(minimumContainerWidth, widestRow), .height = y + rowHeight + gap};
    return result;
}

std::vector<Box> withRoomFor(std::vector<Box> boxes, std::span<const Opening> openings, std::span<const std::pair<std::size_t, std::size_t>> links, Position gap) {
    const auto isLinked = [links](std::size_t one, std::size_t other) { return std::ranges::any_of(links, [&](const auto& link) { return link == std::pair{one, other} || link == std::pair{other, one}; }); };
    const auto grow     = [&](std::size_t opened, float growth, float Position::*along, float Position::*across) {
        const auto start  = [&boxes, along](std::size_t index) { return boxes[index].min.*along; };
        const auto end    = [&boxes, along](std::size_t index) { return boxes[index].max.*along; };
        auto       beyond = std::views::iota(0UZ, boxes.size()) | std::views::filter([&, edge = end(opened)](std::size_t index) { return index != opened && start(index) >= edge; }) | std::ranges::to<Indices>();
        std::ranges::sort(beyond, {}, start);

        boxes[opened].max.*along += growth;
        std::vector<std::pair<std::size_t, float>> moved{{opened, growth}};
        for (const std::size_t index : beyond) {
            float shift = 0.f;
            for (const auto& [other, otherShift] : moved) {
                const bool isInLane   = boxes[other].min.*across < boxes[index].max.*across + gap.*across && boxes[index].min.*across < boxes[other].max.*across + gap.*across;
                const bool keepsOrder = along == &Position::x && end(other) - otherShift <= start(index) && isLinked(other, index);
                if (isInLane || keepsOrder) {
                    shift = std::max(shift, std::min(otherShift, end(other) + gap.*along - start(index)));
                }
            }
            if (shift > 0.f) {
                boxes[index].min.*along += shift;
                boxes[index].max.*along += shift;
                moved.emplace_back(index, shift);
            }
        }
    };
    for (const Opening& opening : openings) {
        grow(opening.box, opening.growth.width, &Position::x, &Position::y);
        grow(opening.box, opening.growth.height, &Position::y, &Position::x);
    }
    return boxes;
}

Fit fitInto(Position contentMin, Size contentSize, Size areaSize, float padding) {
    const float widthScale  = contentSize.width > 0.f ? (areaSize.width - 2.f * padding) / contentSize.width : 1.f;
    const float heightScale = contentSize.height > 0.f ? (areaSize.height - 2.f * padding) / contentSize.height : 1.f;
    const float scale       = std::max(0.f, std::min({1.f, widthScale, heightScale}));
    return {.scale = scale, .offset = {.x = .5f * (areaSize.width - scale * contentSize.width) - scale * contentMin.x, .y = .5f * (areaSize.height - scale * contentSize.height) - scale * contentMin.y}};
}

} // namespace gr::od::flowgraph_layout
