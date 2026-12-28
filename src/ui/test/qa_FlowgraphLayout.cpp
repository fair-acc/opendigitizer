#include "FlowgraphLayout.hpp"

#include <boost/ut.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using namespace gr::od;

using namespace boost::ut;
using namespace flowgraph_layout;

namespace {

void expectValidLayout(const std::vector<Size>& sizes, const std::vector<Position>& positions) {
    expect(eq(positions.size(), sizes.size())) << fatal;
    for (const auto& position : positions) {
        expect(std::isfinite(position.x) && std::isfinite(position.y)) << "Block coordinates are finite";
    }
    for (std::size_t i = 0UZ; i < sizes.size(); i++) {
        for (std::size_t j = i + 1UZ; j < sizes.size(); j++) {
            const auto& first     = positions[i];
            const auto& second    = positions[j];
            const bool  separated = first.x + sizes[i].width <= second.x || second.x + sizes[j].width <= first.x || first.y + sizes[i].height <= second.y || second.y + sizes[j].height <= first.y;
            expect(separated) << "Blocks " << i << " and " << j << " overlap";
        }
    }
}

// the drawn connection: a cubic Bézier leaving and entering along the port directions, with the node editor's link strength
[[nodiscard]] bool connectionEntersBlock(const Link& link, std::size_t block, const std::vector<Size>& sizes, const Layout& layout, float strength) {
    const auto [p0, d0] = link.source;
    const auto [p3, d3] = link.target;
    const Position  p1{p0.x + d0.x * strength, p0.y + d0.y * strength};
    const Position  p2{p3.x + d3.x * strength, p3.y + d3.y * strength};
    const Position& position = layout.positions[block];
    for (int i = 0; i <= 100; i++) {
        const float t = static_cast<float>(i) / 100.f;
        const float u = 1.f - t;
        const float x = u * u * u * p0.x + 3.f * u * u * t * p1.x + 3.f * u * t * t * p2.x + t * t * t * p3.x;
        const float y = u * u * u * p0.y + 3.f * u * u * t * p1.y + 3.f * u * t * t * p2.y + t * t * t * p3.y;
        if (x > position.x && x < position.x + sizes[block].width && y > position.y && y < position.y + sizes[block].height) {
            return true;
        }
    }
    return false;
}

constexpr Size kBlock{100.f, 60.f};
constexpr Size kJunction{40.f, 40.f}; // a circle: first input on the left, the next at the bottom, then on top
constexpr Size kDelay{60.f, 40.f};
constexpr Size kGain{50.f, 40.f};

enum class Side { Left, Bottom, Top };

[[nodiscard]] Edge connect(const std::vector<Size>& sizes, std::size_t source, std::size_t target, Side side = Side::Left) {
    const float sourcePortY = sizes[source].height / 2.f;
    switch (side) {
    case Side::Left: return {.source = source, .target = target, .sourcePortY = sourcePortY, .targetPortY = sizes[target].height / 2.f};
    case Side::Bottom: return {.source = source, .target = target, .sourcePortY = sourcePortY, .targetPortY = sizes[target].height, .targetDirectionY = 1.f};
    case Side::Top: return {.source = source, .target = target, .sourcePortY = sourcePortY, .targetPortY = 0.f, .targetDirectionY = -1.f};
    }
    std::unreachable();
}

struct Topology {
    std::string_view                                 name;
    std::vector<Size>                                sizes;
    std::vector<Edge>                                edges;
    std::vector<std::pair<std::size_t, std::size_t>> returns; // the connections closing a loop
};

[[nodiscard]] std::vector<Frame> framesOf(const Topology& topology) {
    return topology.sizes | std::views::transform([](Size size) {
        const auto is = [size](Size other) { return size.width == other.width && size.height == other.height; };
        return is(kDelay) ? Frame::rectangle : (is(kJunction) ? Frame::round : Frame::fixed);
    }) | std::ranges::to<std::vector>();
}

[[nodiscard]] Layout layOut(const Topology& topology, float strength) { return compute(topology.sizes, topology.edges, {.verticalPortClearance = strength}, {}, framesOf(topology)); }

[[nodiscard]] bool closesLoop(const Topology& topology, const Edge& edge) { return std::ranges::contains(topology.returns, std::pair{edge.source, edge.target}); }

// GR4 qa_ImGraph example_cyclic_A
[[nodiscard]] Topology controlLoop() {
    enum : std::size_t { SRC, SUM, D, G, M, SNK };
    Topology    loop{.name = "control loop", .sizes = {kBlock, kJunction, kBlock, kBlock, kBlock, kBlock}, .edges = {}, .returns = {}};
    const auto& s = loop.sizes;
    loop.edges    = {connect(s, SRC, SUM), connect(s, SUM, D), connect(s, D, G), connect(s, G, SNK), connect(s, G, M), connect(s, M, SUM, Side::Bottom)};
    loop.returns  = {{M, SUM}};
    return loop;
}

// GR4 qa_ImGraph example_large: the control loop with a short loop M(s) <-> M2(s), a second subgraph and a second sink of M(s)
[[nodiscard]] Topology controlLoopLarge() {
    enum : std::size_t { SRC, SUM, D, G, SNK, M, M2, SRC2, SNK2, SNK3, M3 };
    Topology    loop{.name = "control loop with a short loop", .sizes = {kBlock, kJunction, kBlock, kBlock, kBlock, {100.f, 80.f}, kBlock, kBlock, kBlock, kBlock, kBlock}, .edges = {}, .returns = {}};
    const auto& s = loop.sizes;
    loop.edges    = {connect(s, SRC, SUM), connect(s, SUM, D), connect(s, D, G), connect(s, G, SNK), {.source = G, .target = M, .sourcePortY = 30.f, .targetPortY = 27.f},                                                                                //
           {.source = M, .target = SUM, .sourcePortY = 27.f, .targetPortY = 40.f, .targetDirectionY = 1.f}, {.source = M, .target = M2, .sourcePortY = 53.f, .targetPortY = 30.f}, {.source = M2, .target = M, .sourcePortY = 30.f, .targetPortY = 53.f}, //
           connect(s, SRC2, M3), connect(s, M3, SNK2), {.source = M, .target = SNK3, .sourcePortY = 27.f, .targetPortY = 30.f}};
    loop.returns  = {{M, SUM}, {M2, M}};
    return loop;
}

// GR4 qa_Scheduler getMultipleNestedFeedbackLoops: two adders, each with a gain fed back into its second input
[[nodiscard]] Topology loopsInSeries() {
    enum : std::size_t { SRC, S1, SUM1, S2, S3, SUM2, S4, SNK };
    Topology    loops{.name = "two loops in series", .sizes = {kBlock, kGain, kJunction, kGain, kGain, kJunction, kGain, kBlock}, .edges = {}, .returns = {}};
    const auto& s = loops.sizes;
    loops.edges   = {connect(s, SRC, S1), connect(s, S1, SUM1), connect(s, SUM1, S3), connect(s, S3, SUM2), connect(s, SUM2, SNK), connect(s, SUM1, S2), connect(s, S2, SUM1, Side::Bottom), connect(s, SUM2, S4), connect(s, S4, SUM2, Side::Bottom)};
    loops.returns = {{S2, SUM1}, {S4, SUM2}};
    return loops;
}

// GR4 qa_Scheduler getIIRFormII: third order, delays d1..d3, feedback gains a1..a3, feed-forward gains b0..b3
[[nodiscard]] Topology iirDirectForm2() {
    enum : std::size_t { SRC, SNK, D1, D2, D3, B0, B1, B2, B3, A1, A2, A3, FB_SUM0, FB_SUM1, FB_SUM2, FF_SUM0, FF_SUM1, FF_SUM2 };
    Topology    filter{.name = "IIR direct form II", .sizes = {kBlock, kBlock, kDelay, kDelay, kDelay, kGain, kGain, kGain, kGain, kGain, kGain, kGain, kJunction, kJunction, kJunction, kJunction, kJunction, kJunction}, .edges = {}, .returns = {}};
    const auto& s  = filter.sizes;
    filter.edges   = {connect(s, SRC, FB_SUM0), connect(s, FB_SUM0, B0), connect(s, B0, FF_SUM0), connect(s, FF_SUM0, SNK), connect(s, FB_SUM0, D1), connect(s, D1, D2), connect(s, D2, D3),                                                           //
          connect(s, D1, A1), connect(s, D2, A2), connect(s, D3, A3), connect(s, A2, FB_SUM2), connect(s, A3, FB_SUM2, Side::Bottom), connect(s, A1, FB_SUM1), connect(s, FB_SUM2, FB_SUM1, Side::Bottom), connect(s, FB_SUM1, FB_SUM0, Side::Bottom), //
          connect(s, D1, B1), connect(s, D2, B2), connect(s, D3, B3), connect(s, B2, FF_SUM1), connect(s, B3, FF_SUM1, Side::Bottom), connect(s, B1, FF_SUM2), connect(s, FF_SUM1, FF_SUM2, Side::Bottom), connect(s, FF_SUM2, FF_SUM0, Side::Bottom)};
    filter.returns = {{FB_SUM1, FB_SUM0}};
    return filter;
}

// textbook second-order IIR direct form I: one adder column per delay line, the input's feeding the output's
[[nodiscard]] Topology iirDirectForm1() {
    enum : std::size_t { X, ZX1, ZX2, B0, B1, B2, SB0, SB1, SA0, SA1, ZY1, ZY2, A1, A2, Y };
    Topology    filter{.name = "IIR direct form I", .sizes = {kBlock, kDelay, kDelay, kGain, kGain, kGain, kJunction, kJunction, kJunction, kJunction, kDelay, kDelay, kGain, kGain, kBlock}, .edges = {}, .returns = {}};
    const auto& s  = filter.sizes;
    filter.edges   = {connect(s, X, ZX1), connect(s, ZX1, ZX2), connect(s, X, B0), connect(s, ZX1, B1), connect(s, ZX2, B2), connect(s, B1, SB1), connect(s, B2, SB1, Side::Bottom), connect(s, B0, SB0), connect(s, SB1, SB0, Side::Bottom), //
          connect(s, SB0, SA0), connect(s, SA1, SA0, Side::Bottom), connect(s, SA0, Y), connect(s, SA0, ZY1), connect(s, ZY1, ZY2), connect(s, ZY1, A1), connect(s, ZY2, A2), connect(s, A1, SA1), connect(s, A2, SA1, Side::Bottom)};
    filter.returns = {{SA1, SA0}};
    return filter;
}

// textbook third-order FIR, direct form: a tapped delay line, each tap scaled and summed by a chain of adders
[[nodiscard]] Topology firDirectForm() {
    enum : std::size_t { X, Z1, Z2, Z3, B0, B1, B2, B3, S1, S2, S3, Y };
    Topology    filter{.name = "FIR direct form", .sizes = {kBlock, kDelay, kDelay, kDelay, kGain, kGain, kGain, kGain, kJunction, kJunction, kJunction, kBlock}, .edges = {}, .returns = {}};
    const auto& s = filter.sizes;
    filter.edges  = {connect(s, X, Z1), connect(s, Z1, Z2), connect(s, Z2, Z3), connect(s, X, B0), connect(s, Z1, B1), connect(s, Z2, B2), connect(s, Z3, B3), //
         connect(s, B0, S1), connect(s, B1, S1, Side::Top), connect(s, S1, S2), connect(s, B2, S2, Side::Top), connect(s, S2, S3), connect(s, B3, S3, Side::Top), connect(s, S3, Y)};
    return filter;
}

// textbook third-order FIR, transposed form: the input scaled by every gain, the products summed through a chain of delays
[[nodiscard]] Topology firTransposedForm() {
    enum : std::size_t { X, B0, B1, B2, B3, Z1, Z2, Z3, S0, S1, S2, Y };
    Topology    filter{.name = "FIR transposed form", .sizes = {kBlock, kGain, kGain, kGain, kGain, kDelay, kDelay, kDelay, kJunction, kJunction, kJunction, kBlock}, .edges = {}, .returns = {}};
    const auto& s = filter.sizes;
    filter.edges  = {connect(s, X, B0), connect(s, X, B1), connect(s, X, B2), connect(s, X, B3), connect(s, B3, Z3), connect(s, Z3, S2), connect(s, B2, S2, Side::Bottom), connect(s, S2, Z2), //
         connect(s, Z2, S1), connect(s, B1, S1, Side::Bottom), connect(s, S1, Z1), connect(s, Z1, S0), connect(s, B0, S0, Side::Bottom), connect(s, S0, Y)};
    return filter;
}

struct LoopConvention {
    std::vector<std::size_t> forwardPath;    // from the source to the sink, through the junction
    std::vector<std::size_t> feedbackBlocks; // drawn right to left below the forward path
    std::size_t              junction;       // where the loop returns
    float                    rightBound;     // the feedback blocks lie left of it
};

// as drawn in control engineering: the forward path on one row, the feedback path below it right to left, the return entering the junction from below
void expectLoopConvention(const Topology& topology, const Layout& layout, const LoopConvention& loop, float strength) {
    const auto& sizes     = topology.sizes;
    const auto& positions = layout.positions;
    const auto  edgeOf    = [&](std::size_t source, std::size_t target) { return std::ranges::find_if(topology.edges, [&](const Edge& edge) { return edge.source == source && edge.target == target; }); };
    float       rowBottom = 0.f;
    for (std::size_t i = 0UZ; i < loop.forwardPath.size(); i++) {
        const auto node = loop.forwardPath[i];
        rowBottom       = std::max(rowBottom, positions[node].y + sizes[node].height);
        expect(layout.orientations[node] == Orientation::leftToRight) << topology.name << ": the forward block " << node << " is drawn left to right";
        if (i == 0UZ) {
            continue;
        }
        const auto edge = edgeOf(loop.forwardPath[i - 1UZ], node);
        expect(edge != topology.edges.end()) << fatal;
        expect(approx(positions[edge->source].y + edge->sourcePortY, positions[node].y + edge->targetPortY, 1.f)) << topology.name << ": the connection " << edge->source << " -> " << node << " is straight";
    }
    const float junctionRight = positions[loop.junction].x + sizes[loop.junction].width;
    for (const auto node : loop.feedbackBlocks) {
        expect(layout.orientations[node] == Orientation::rightToLeft) << topology.name << ": the feedback block " << node << " is drawn right to left";
        expect(ge(positions[node].y, rowBottom)) << topology.name << ": the feedback block " << node << " lies below the forward path";
        expect(ge(positions[node].x, junctionRight) && le(positions[node].x + sizes[node].width, loop.rightBound)) << topology.name << ": the feedback block " << node << " lies between the junction and the take-off";
    }
    for (const auto& [edge, link] : std::views::zip(topology.edges, layout.links)) {
        if (edge.target == loop.junction && std::ranges::contains(loop.feedbackBlocks, edge.source)) {
            expect(edge.targetDirectionY > 0.f && gt(positions[edge.source].y + edge.sourcePortY, positions[edge.target].y + edge.targetPortY)) << topology.name << ": the return enters the junction from below";
        }
        for (std::size_t block = 0UZ; block < sizes.size(); block++) {
            if (block != edge.source && block != edge.target) {
                expect(!connectionEntersBlock(link, block, sizes, layout, strength)) << topology.name << ": the connection " << edge.source << " -> " << edge.target << " enters block " << block;
            }
        }
    }
}

struct LadderShape {
    std::vector<std::vector<std::size_t>>            columns; // left to right, each from top to bottom
    std::vector<std::vector<std::size_t>>            rows;    // top to bottom, each sharing its middle
    std::vector<std::pair<std::size_t, std::size_t>> delays;  // a delay and the row it lies above
    std::vector<std::pair<std::size_t, Orientation>> orientations;
};

// as textbook filters are drawn: each delay line, gain and adder chain in a column, each tap's gain and adder on one row, every connection clear of the blocks
void expectLadder(const Topology& topology, const Layout& layout, const LadderShape& ladder, float strength) {
    const auto& sizes   = topology.sizes;
    const auto  middleX = [&](std::size_t node) { return layout.positions[node].x + sizes[node].width / 2.f; };
    const auto  middleY = [&](std::size_t node) { return layout.positions[node].y + sizes[node].height / 2.f; };
    for (std::size_t c = 0UZ; c < ladder.columns.size(); c++) {
        const auto& column = ladder.columns[c];
        for (std::size_t i = 1UZ; i < column.size(); i++) {
            expect(approx(middleX(column[i]), middleX(column[0]), 1.f)) << topology.name << ": block " << column[i] << " lies in the column of block " << column[0];
            expect(lt(middleY(column[i - 1UZ]), middleY(column[i]))) << topology.name << ": block " << column[i] << " lies below block " << column[i - 1UZ];
        }
        if (c > 0UZ) {
            const auto right = std::ranges::max(ladder.columns[c - 1UZ] | std::views::transform([&](std::size_t node) { return layout.positions[node].x + sizes[node].width; }));
            const auto left  = std::ranges::min(column | std::views::transform([&](std::size_t node) { return layout.positions[node].x; }));
            expect(lt(right, left)) << topology.name << ": column " << c << " lies right of column " << c - 1UZ;
        }
    }
    for (std::size_t r = 0UZ; r < ladder.rows.size(); r++) {
        const auto& row = ladder.rows[r];
        for (const auto node : row) {
            expect(approx(middleY(node), middleY(row[0]), 1.f)) << topology.name << ": block " << node << " lies on the row of block " << row[0];
        }
        if (r > 0UZ) {
            expect(lt(middleY(ladder.rows[r - 1UZ][0]), middleY(row[0]))) << topology.name << ": row " << r << " lies below row " << r - 1UZ;
        }
    }
    for (const auto& [delay, below] : ladder.delays) {
        expect(gt(layout.positions[delay].y, middleY(ladder.rows[below - 1UZ][0])) && lt(layout.positions[delay].y + sizes[delay].height, middleY(ladder.rows[below][0]))) << topology.name << ": delay " << delay << " lies between rows " << below - 1UZ << " and " << below;
    }
    for (const auto& [node, orientation] : ladder.orientations) {
        expect(layout.orientations[node] == orientation) << topology.name << ": block " << node << " is turned as drawn in the textbook";
    }
    for (const auto& [edge, link] : std::views::zip(topology.edges, layout.links)) {
        for (std::size_t block = 0UZ; block < sizes.size(); block++) {
            if (block != edge.source && block != edge.target) {
                expect(!connectionEntersBlock(link, block, sizes, layout, strength)) << topology.name << ": the connection " << edge.source << " -> " << edge.target << " enters block " << block;
            }
        }
    }
}
} // namespace

const boost::ut::suite<"FlowgraphLayout"> layoutTests = [] {
    "branching graph"_test = [] {
        enum : std::size_t { Source, A, B, C, D };
        const std::vector<Size> sizes = {{120.f, 80.f}, {160.f, 100.f}, {90.f, 60.f}, {130.f, 120.f}, {100.f, 70.f}};
        // the initial order A/B and C/D crosses A -> D with B -> C
        const std::vector<Edge> edges = {{Source, A, 30.f, 30.f}, {Source, B, 30.f, 30.f}, {A, D, 30.f, 30.f}, {B, C, 30.f, 30.f}};

        const auto positions = compute(sizes, edges).positions;
        expectValidLayout(sizes, positions);

        for (const auto& edge : edges) {
            expect(lt(positions[edge.source].x + sizes[edge.source].width, positions[edge.target].x)) << "Connections flow left to right";
        }

        const float branchOrder      = positions[A].y - positions[B].y;
        const float destinationOrder = positions[D].y - positions[C].y;
        expect(gt(branchOrder * destinationOrder, 0.f)) << "Connected branches keep the same vertical order";
    };

    "feedback loop"_test = [] {
        enum : std::size_t { A, B, C };
        const std::vector<Size> sizes(3UZ, {100.f, 60.f});
        const std::vector<Edge> edges = {{A, B, 30.f, 30.f}, {B, C, 30.f, 30.f}, {C, A, 30.f, 30.f}};

        expectValidLayout(sizes, compute(sizes, edges).positions);
    };

    "disconnected graphs"_test = [] {
        enum : std::size_t { A, B, C, D };
        const std::vector<Size> sizes = {{100.f, 60.f}, {140.f, 100.f}, {120.f, 80.f}, {100.f, 60.f}};
        const std::vector<Edge> edges = {{A, B, 30.f, 30.f}, {C, D, 30.f, 30.f}};

        const auto positions = compute(sizes, edges).positions;
        expectValidLayout(sizes, positions);

        for (const auto& edge : edges) {
            expect(lt(positions[edge.source].x + sizes[edge.source].width, positions[edge.target].x)) << "Connections flow left to right";
        }

        const float firstTop     = std::min(positions[A].y, positions[B].y);
        const float firstBottom  = std::max(positions[A].y + sizes[A].height, positions[B].y + sizes[B].height);
        const float secondTop    = std::min(positions[C].y, positions[D].y);
        const float secondBottom = std::max(positions[C].y + sizes[C].height, positions[D].y + sizes[D].height);
        expect(firstBottom < secondTop || secondBottom < firstTop) << "Disconnected graphs are separated vertically";
    };

    "disconnected graphs are packed side by side in a wide area"_test = [] {
        enum : std::size_t { A, B, C, D };
        const std::vector<Size> sizes(4UZ, {100.f, 60.f});
        const std::vector<Edge> edges = {{A, B, 30.f, 30.f}, {C, D, 30.f, 30.f}};

        const auto positions = compute(sizes, edges, {.packedWidthPerHeight = 4.f}).positions;
        expectValidLayout(sizes, positions);
        expect(eq(positions[A].y, positions[C].y)) << "both graphs on one row";
        expect(gt(positions[C].x, positions[B].x + sizes[B].width)) << "the second graph right of the first";
    };

    "a curved connection sets its columns further apart, the more the steeper it is; an angled one, however steep, does not"_test = [] {
        enum : std::size_t { Source, Near, Far, Tall };
        const std::vector<Size> sizes  = {{100.f, 60.f}, {100.f, 60.f}, {100.f, 60.f}, {100.f, 400.f}};
        const auto              gapFor = [&sizes](bool curved, float gapPerSlope) {
            const std::vector<Edge> edges     = {{Source, Near, 30.f, 30.f}, {.source = Source, .target = Far, .sourcePortY = 30.f, .targetPortY = 30.f, .curved = curved}, {Tall, Far, 370.f, 30.f}};
            const auto              positions = compute(sizes, edges, {.columnGapPerUnitEdgeSlope = gapPerSlope}).positions;
            expectValidLayout(sizes, positions);
            return positions[Far].x - positions[Tall].x - sizes[Tall].width;
        };
        expect(eq(gapFor(false, 1.f), Options{}.horizontalNodeSpacing)) << "angled";
        expect(eq(gapFor(true, 0.f), Options{}.curvedConnectionSpacing)) << "curved, its rise ignored";
        expect(gt(gapFor(true, 1.f), Options{}.curvedConnectionSpacing)) << "curved";
    };

    "a source sits one column before its nearest target"_test = [] {
        enum : std::size_t { First, A, B, C, Late };
        const std::vector<Size> sizes(5UZ, {100.f, 60.f});
        const std::vector<Edge> edges = {{First, A, 30.f, 30.f}, {A, B, 30.f, 30.f}, {B, C, 30.f, 30.f}, {Late, C, 30.f, 30.f}};

        const auto positions = compute(sizes, edges).positions;
        expectValidLayout(sizes, positions);
        expect(eq(positions[Late].x, positions[B].x)) << "the late source shares the column before its target";
    };

    "a long connection keeps clear of the blocks it passes"_test = [] {
        enum : std::size_t { A, B, C, D };
        const std::vector<Size> sizes     = {{100.f, 60.f}, {100.f, 200.f}, {100.f, 200.f}, {100.f, 60.f}};
        const std::vector<Edge> edges     = {{A, B, 30.f, 100.f}, {B, C, 100.f, 100.f}, {C, D, 100.f, 30.f}, {A, D, 30.f, 30.f}};
        constexpr float         kStrength = 60.f;

        const auto positions = compute(sizes, edges, {.verticalPortClearance = kStrength}).positions;
        expectValidLayout(sizes, positions);
        const float x0 = positions[A].x + sizes[A].width;
        const float y0 = positions[A].y + 30.f;
        const float x3 = positions[D].x;
        const float y3 = positions[D].y + 30.f;
        for (int i = 0; i <= 100; i++) {
            const float t = static_cast<float>(i) / 100.f;
            const float u = 1.f - t;
            const float x = u * u * u * x0 + 3.f * u * u * t * (x0 + kStrength) + 3.f * u * t * t * (x3 - kStrength) + t * t * t * x3;
            const float y = u * u * u * y0 + 3.f * u * u * t * y0 + 3.f * u * t * t * y3 + t * t * t * y3;
            for (const auto block : {B, C}) {
                const bool inside = x > positions[block].x && x < positions[block].x + sizes[block].width && y > positions[block].y && y < positions[block].y + sizes[block].height;
                expect(!inside) << "the drawn connection A -> D enters block " << block << " at t = " << t;
            }
        }
    };

    "a bottom input is fed from below, a top input from above"_test = [] {
        enum : std::size_t { Below, Above, Circle };
        const std::vector<Size> sizes = {{100.f, 60.f}, {100.f, 60.f}, {40.f, 40.f}};
        const std::vector<Edge> edges = {{Below, Circle, 30.f, 40.f, 0.f, 1.f}, {Above, Circle, 30.f, 0.f, 0.f, -1.f}};

        const auto positions = compute(sizes, edges).positions;
        expectValidLayout(sizes, positions);
        expect(gt(positions[Below].y + 30.f, positions[Circle].y + 40.f)) << "the source of the bottom input lies below it";
        expect(lt(positions[Above].y + 30.f, positions[Circle].y)) << "the source of the top input lies above it";
    };

    "a block feeding sinks and one block that carries the path on lines up with that block, not between two"_test = [] {
        enum : std::size_t { Source, SinkA, SinkB, SinkC, Path, Next };
        const std::vector<Size> sizes = {kBlock, kBlock, kBlock, kBlock, kBlock, kBlock};
        const std::vector<Edge> edges = {connect(sizes, Source, SinkA), connect(sizes, Source, SinkB), connect(sizes, Source, Path), connect(sizes, Source, SinkC), connect(sizes, Path, Next)};

        const auto positions = compute(sizes, edges).positions;
        expectValidLayout(sizes, positions);
        for (std::size_t i = 0; i < positions.size(); ++i) {
        }
        expect(approx(positions[Source].y, positions[Path].y, 0.5f)) << "the source's port is level with the port of the block on the path";
    };

    "interchangeable inputs take the anchor nearest their source"_test = [] {
        // a circle's anchors: left, top, bottom
        const std::vector<Position>             anchors = {{0.f, 20.f}, {20.f, 0.f}, {20.f, 40.f}};
        const std::vector<std::optional<float>> sources = {300.f, std::nullopt, -100.f};

        const auto order = interchangeableInputOrder(anchors, sources);
        expect(eq(order.size(), 3UZ)) << fatal;
        expect(eq(order[1], 2UZ)) << "the highest source feeds the top anchor";
        expect(eq(order[0], 0UZ)) << "the next one the left anchor";
        expect(eq(order[2], 1UZ)) << "the unconnected input takes the remaining anchor";
    };

    "a connection from a narrow block keeps clear of the wider block beside it in its column"_test = [] {
        enum : std::size_t { In, Split, Tone, Discard, Merge, Out };
        const std::vector<Size> sizes     = {{60.f, 40.f}, {40.f, 40.f}, {150.f, 180.f}, {60.f, 40.f}, {40.f, 80.f}, {60.f, 40.f}};
        const std::vector<Edge> edges     = {{In, Split, 20.f, 20.f}, {Split, Discard, 10.f, 20.f}, {Split, Merge, 30.f, 70.f}, {Tone, Merge, 90.f, 10.f}, {Merge, Out, 40.f, 20.f}};
        constexpr float         kStrength = 60.f;

        const auto  layout    = compute(sizes, edges, {.verticalPortClearance = kStrength});
        const auto& positions = layout.positions;
        expectValidLayout(sizes, positions);
        expect(eq(positions[Tone].x, positions[Split].x)) << fatal << "the source sits in the column of the split, before their common target";
        for (const auto& [edge, link] : std::views::zip(edges, layout.links)) {
            for (std::size_t block = 0UZ; block < sizes.size(); block++) {
                if (block != edge.source && block != edge.target) {
                    expect(!connectionEntersBlock(link, block, sizes, layout, kStrength)) << "the connection " << edge.source << " -> " << edge.target << " enters block " << block;
                }
            }
        }
    };

    for (const Topology& topology : {controlLoop(), controlLoopLarge(), loopsInSeries(), iirDirectForm2(), iirDirectForm1(), firDirectForm(), firTransposedForm()}) {
        test(std::string(topology.name) + ": no block overlaps another, a connection other than a loop's return runs left to right and clear of every block") = [topology] {
            constexpr float kStrength = 60.f;
            const auto&     sizes     = topology.sizes;
            const auto      layout    = layOut(topology, kStrength);
            const auto&     positions = layout.positions;
            expectValidLayout(sizes, positions);
            for (const auto& [edge, link] : std::views::zip(topology.edges, layout.links)) {
                if (closesLoop(topology, edge)) {
                    continue;
                }
                const bool turned = layout.orientations[edge.source] != Orientation::leftToRight || layout.orientations[edge.target] != Orientation::leftToRight;
                expect(turned || lt(positions[edge.source].x + sizes[edge.source].width, positions[edge.target].x + (edge.targetDirectionY != 0.f ? sizes[edge.target].width / 2.f : 0.f))) << "the connection " << edge.source << " -> " << edge.target << " runs left to right";
                for (std::size_t block = 0UZ; block < sizes.size(); block++) {
                    if (block != edge.source && block != edge.target) {
                        expect(!connectionEntersBlock(link, block, sizes, layout, kStrength)) << "the connection " << edge.source << " -> " << edge.target << " enters block " << block;
                    }
                }
            }
        };
    }

    "a control loop: the forward path on one row, its feedback block below it drawn right to left, the return entering the junction from below"_test = [] {
        enum : std::size_t { SRC, SUM, D, G, M, SNK };
        constexpr float kStrength = 60.f;
        const Topology  loop      = controlLoop();
        const Layout    layout    = compute(loop.sizes, loop.edges, {.verticalPortClearance = kStrength});
        expectValidLayout(loop.sizes, layout.positions);
        expectLoopConvention(loop, layout, {.forwardPath = {SRC, SUM, D, G, SNK}, .feedbackBlocks = {M}, .junction = SUM, .rightBound = layout.positions[G].x + loop.sizes[G].width}, kStrength);
    };

    "a control loop with a short loop inside its feedback path: the short loop below the feedback block, drawn the other way round"_test = [] {
        enum : std::size_t { SRC, SUM, D, G, SNK, M, M2, SRC2, SNK2, SNK3, M3 };
        constexpr float kStrength = 60.f;
        const Topology  loop      = controlLoopLarge();
        const Layout    layout    = compute(loop.sizes, loop.edges, {.verticalPortClearance = kStrength});
        expectValidLayout(loop.sizes, layout.positions);
        expectLoopConvention(loop, layout, {.forwardPath = {SRC, SUM, D, G, SNK}, .feedbackBlocks = {M}, .junction = SUM, .rightBound = layout.positions[G].x + loop.sizes[G].width}, kStrength);
        expect(layout.orientations[M2] == Orientation::leftToRight) << "the short loop's feedback block runs against the mirrored M(s): left to right";
        expect(ge(layout.positions[M2].y, layout.positions[M].y + loop.sizes[M].height)) << "the short loop lies below M(s)";
        expect(layout.orientations[SNK3] == Orientation::rightToLeft) << "the sink of a mirrored block is mirrored with it";
    };

    "two loops in series: each adder's feedback gain below the path, between the adder and the next block"_test = [] {
        enum : std::size_t { SRC, S1, SUM1, S2, S3, SUM2, S4, SNK };
        constexpr float kStrength = 60.f;
        const Topology  loops     = loopsInSeries();
        const Layout    layout    = compute(loops.sizes, loops.edges, {.verticalPortClearance = kStrength});
        expectValidLayout(loops.sizes, layout.positions);
        expectLoopConvention(loops, layout, {.forwardPath = {SRC, S1, SUM1, S3, SUM2, SNK}, .feedbackBlocks = {S2}, .junction = SUM1, .rightBound = layout.positions[S3].x}, kStrength);
        expectLoopConvention(loops, layout, {.forwardPath = {SRC, S1, SUM1, S3, SUM2, SNK}, .feedbackBlocks = {S4}, .junction = SUM2, .rightBound = layout.positions[SNK].x}, kStrength);
    };

    "IIR direct form II (GR4 qa_Scheduler): the delay line down the middle, the feedback adders summing upwards on its left, the feed-forward adders on its right"_test = [] {
        enum : std::size_t { SRC, SNK, D1, D2, D3, B0, B1, B2, B3, A1, A2, A3, FB_SUM0, FB_SUM1, FB_SUM2, FF_SUM0, FF_SUM1, FF_SUM2 };
        constexpr float kStrength = 60.f;
        const Topology  filter    = iirDirectForm2();
        const Layout    layout    = layOut(filter, kStrength);
        expectValidLayout(filter.sizes, layout.positions);
        using enum Orientation;
        expectLadder(filter, layout, {.columns = {{FB_SUM0, FB_SUM1, FB_SUM2}, {A1, A2, A3}, {D1, D2, D3}, {B0, B1, B2, B3}, {FF_SUM0, FF_SUM2, FF_SUM1}}, .rows = {{FB_SUM0, B0, FF_SUM0}, {FB_SUM1, A1, B1, FF_SUM2}, {FB_SUM2, A2, B2, FF_SUM1}, {A3, B3}}, .delays = {{D1, 1UZ}, {D2, 2UZ}, {D3, 3UZ}}, .orientations = {{D1, topToBottom}, {D2, topToBottom}, {D3, topToBottom}, {A1, rightToLeft}, {A3, rightToLeft}, {B0, leftToRight}, {B3, leftToRight}, {FB_SUM0, leftToRight}, {FB_SUM1, upwardMirrored}, {FB_SUM2, upwardMirrored}, {FF_SUM0, leftToRight}, {FF_SUM2, upward}, {FF_SUM1, upward}}}, kStrength);
        expect(lt(layout.positions[SRC].x + filter.sizes[SRC].width, layout.positions[FB_SUM0].x)) << "the input enters the feedback adders from the left";
        expect(gt(layout.positions[SNK].x, layout.positions[FF_SUM0].x + filter.sizes[FF_SUM0].width)) << "the output leaves the feed-forward adders to the right";
    };

    "IIR direct form I: the input's delay line and adders, then the output's adders and delay line, all on the rows of their taps"_test = [] {
        enum : std::size_t { X, ZX1, ZX2, B0, B1, B2, SB0, SB1, SA0, SA1, ZY1, ZY2, A1, A2, Y };
        constexpr float kStrength = 60.f;
        const Topology  filter    = iirDirectForm1();
        const Layout    layout    = layOut(filter, kStrength);
        expectValidLayout(filter.sizes, layout.positions);
        using enum Orientation;
        expectLadder(filter, layout, {.columns = {{ZX1, ZX2}, {B0, B1, B2}, {SB0, SB1}, {SA0, SA1}, {A1, A2}, {ZY1, ZY2}}, .rows = {{B0, SB0, SA0}, {B1, SB1, SA1, A1}, {B2, A2}}, .delays = {{ZX1, 1UZ}, {ZX2, 2UZ}, {ZY1, 1UZ}, {ZY2, 2UZ}}, .orientations = {{ZX1, topToBottom}, {ZY2, topToBottom}, {B1, leftToRight}, {A1, rightToLeft}, {A2, rightToLeft}, {SB0, leftToRight}, {SB1, upward}, {SA0, leftToRight}, {SA1, upwardMirrored}}}, kStrength);
    };

    "a source drawn with its name and fed by a clock is no delay: the input's delay line of IIR direct form I still turns top to bottom"_test = [] {
        enum : std::size_t { X, ZX1, ZX2, B0, B1, B2, SB0, SB1, SA0, SA1, ZY1, ZY2, A1, A2, Y, CLOCK };
        Topology filter = iirDirectForm1();
        filter.sizes.push_back(kBlock);
        filter.edges.push_back(connect(filter.sizes, CLOCK, X));
        std::vector<Frame> frames = framesOf(filter);
        frames.at(X)              = Frame::named;
        const Layout layout       = compute(filter.sizes, filter.edges, {.verticalPortClearance = 60.f}, {}, frames);
        using enum Orientation;
        expect(layout.orientations[X] == leftToRight) << "the source";
        expect(layout.orientations[ZX1] == topToBottom && layout.orientations[ZX2] == topToBottom) << "the input's delays";
    };

    "FIR direct and transposed forms keep their left-to-right layout"_test = [] {
        for (const Topology& filter : {firDirectForm(), firTransposedForm()}) {
            const Layout layout = layOut(filter, 60.f);
            expect(std::ranges::all_of(layout.orientations, [](Orientation orientation) { return orientation == Orientation::leftToRight; })) << filter.name << ": no block is turned";
        }
    };

    "an earlier layout keeps its vertical order where crossings allow, a new block joins it"_test = [] {
        enum : std::size_t { Source, A, B, C, Added };
        const std::vector<Size> sizes = {{100.f, 60.f}, {100.f, 60.f}, {100.f, 60.f}, {100.f, 60.f}, {100.f, 60.f}};
        const std::vector<Edge> edges = {{.source = Source, .target = A}, {.source = Source, .target = B}, {.source = Source, .target = C}, {.source = Source, .target = Added}};
        const float             nan   = std::numeric_limits<float>::quiet_NaN();

        const std::vector<float> previousY = {200.f, 400.f, 200.f, 0.f, nan};
        const auto               positions = compute(sizes, edges, {}, previousY).positions;
        expectValidLayout(sizes, positions);
        expect(positions[C].y < positions[B].y && positions[B].y < positions[A].y) << "the targets keep their earlier order, C above B above A";
        expect(positions[Added].y > positions[C].y) << "the new block starts at its source's height, below the earlier block above it";
    };
};

const boost::ut::suite<"FlowgraphLayout top to bottom"> topToBottomTests = [] { // NOSONAR test lambda length
    "a turned block's side port keeps its share of the side it moves to, and upside down it swaps top and bottom"_test = [] {
        constexpr Size kBox{100.f, 40.f};
        struct Row {
            Orientation orientation;
            float       portY;
            float       directionY;
            bool        output;
            PortPoint   expected;
        };
        for (const Row& row : {Row{Orientation::topToBottom, 10.f, 0.f, false, {{25.f, 0.f}, {0.f, -1.f}}}, Row{Orientation::topToBottom, 30.f, 0.f, true, {{75.f, 40.f}, {0.f, 1.f}}}, Row{Orientation::topToBottom, 40.f, 1.f, false, {{100.f, 20.f}, {1.f, 0.f}}}, //
                 Row{Orientation::bottomToTop, 10.f, 0.f, false, {{25.f, 40.f}, {0.f, 1.f}}}, Row{Orientation::bottomToTop, 30.f, 0.f, true, {{75.f, 0.f}, {0.f, -1.f}}}}) {
            const PortPoint port = orientedPort(kBox, row.orientation, row.portY, row.directionY, row.output);
            expect(eq(port.at.x, row.expected.at.x) && eq(port.at.y, row.expected.at.y)) << "port at " << row.portY << (row.output ? " output" : " input");
            expect(eq(port.direction.x, row.expected.direction.x) && eq(port.direction.y, row.expected.direction.y)) << "direction of port at " << row.portY;
        }
    };

    "a turned port is mirrored at the diagonal and keeps its share of the drawn box, and bottom to top it is upside down"_test = [] {
        struct Row {
            std::string_view name;
            PortPoint        declared;
            Size             declaredSize;
            Size             drawnSize;
            Orientation      orientation;
            PortPoint        expected;
        };
        constexpr Size kDeclared{80.f, 40.f};
        constexpr Size kSwapped{40.f, 80.f};
        for (const Row& row : {Row{"an output mid-right leaves mid-bottom", {{80.f, 20.f}, {1.f, 0.f}}, kDeclared, kSwapped, Orientation::topToBottom, {{20.f, 80.f}, {0.f, 1.f}}},             //
                 Row{"upside down it leaves mid-top", {{80.f, 20.f}, {1.f, 0.f}}, kDeclared, kSwapped, Orientation::bottomToTop, {{20.f, 0.f}, {0.f, -1.f}}},                                   //
                 Row{"an input a quarter down the left enters a quarter along the top", {{0.f, 10.f}, {-1.f, 0.f}}, kDeclared, kSwapped, Orientation::topToBottom, {{10.f, 0.f}, {0.f, -1.f}}}, //
                 Row{"upside down it enters at the bottom", {{0.f, 10.f}, {-1.f, 0.f}}, kDeclared, kSwapped, Orientation::bottomToTop, {{10.f, 80.f}, {0.f, 1.f}}},                             //
                 Row{"a port mid-top moves mid-left", {{40.f, 0.f}, {0.f, -1.f}}, kDeclared, kSwapped, Orientation::topToBottom, {{0.f, 40.f}, {-1.f, 0.f}}},                                   //
                 Row{"a box drawn larger scales the port's place", {{80.f, 20.f}, {1.f, 0.f}}, kDeclared, Size{100.f, 200.f}, Orientation::topToBottom, {{50.f, 200.f}, {0.f, 1.f}}},           //
                 Row{"a box declared without size puts the port at the centre", {{0.f, 0.f}, {1.f, 0.f}}, Size{0.f, 0.f}, kSwapped, Orientation::topToBottom, {{20.f, 40.f}, {0.f, 1.f}}}}) {
            const PortPoint port = turnedPort(row.declared, row.declaredSize, row.drawnSize, row.orientation);
            expect(eq(port.at.x, row.expected.at.x) && eq(port.at.y, row.expected.at.y)) << row.name;
            expect(eq(port.direction.x, row.expected.direction.x) && eq(port.direction.y, row.expected.direction.y)) << "direction: " << row.name;
        }
    };

    "only top to bottom and bottom to top are turned"_test = [] {
        using enum Orientation;
        expect(isTurned(topToBottom) && isTurned(bottomToTop));
        expect(!isTurned(leftToRight) && !isTurned(rightToLeft) && !isTurned(upward) && !isTurned(upwardMirrored));
    };

    "a chain top to bottom stacks its blocks on one centre line, one spacing apart"_test = [] {
        const std::vector<Size> sizes = {{100.f, 40.f}, {60.f, 40.f}, {140.f, 40.f}};
        const std::vector<Edge> edges = {{.source = 0UZ, .target = 1UZ, .sourcePortY = 20.f, .targetPortY = 20.f}, {.source = 1UZ, .target = 2UZ, .sourcePortY = 20.f, .targetPortY = 20.f}};
        const Options           options{.flow = Flow::topToBottom};

        const Layout layout = compute(sizes, edges, options);
        expectValidLayout(sizes, layout.positions);
        for (std::size_t i = 1UZ; i < sizes.size(); ++i) {
            expect(approx(layout.positions[i].x + sizes[i].width / 2.f, layout.positions[0].x + sizes[0].width / 2.f, 1e-3f)) << "block " << i << " on the first block's centre line";
            expect(approx(layout.positions[i].y, layout.positions[i - 1UZ].y + sizes[i - 1UZ].height + options.horizontalNodeSpacing, 1e-3f)) << "block " << i << " one spacing below the one before";
            expect(layout.orientations[i] == Orientation::topToBottom) << "block " << i << " has its input on top";
        }
        expect(gt(layout.links[0].target.at.y, layout.links[0].source.at.y)) << "the link runs down";
        expect(eq(layout.links[0].source.direction.y, 1.f) && eq(layout.links[0].target.direction.y, -1.f)) << "it leaves at the bottom and enters at the top";
    };

    "top to bottom, an outline turns whole and swaps its box, a rectangle keeps its box for its name, a region's frame never turns"_test = [] {
        const std::vector<Size>  sizes  = {{80.f, 40.f}, {80.f, 40.f}, {80.f, 40.f}, {80.f, 40.f}};
        const std::vector<Edge>  edges  = {{.source = 0UZ, .target = 1UZ, .sourcePortY = 20.f, .targetPortY = 20.f}, {.source = 1UZ, .target = 2UZ, .sourcePortY = 20.f, .targetPortY = 20.f}, {.source = 2UZ, .target = 3UZ, .sourcePortY = 20.f, .targetPortY = 20.f}};
        const std::vector<Frame> frames = {Frame::rectangle, Frame::outline, Frame::rectangle, Frame::fixed};

        const Layout layout = compute(sizes, edges, {.flow = Flow::topToBottom}, {}, frames);
        expect(std::ranges::all_of(std::span(layout.orientations).first(3UZ), [](Orientation orientation) { return orientation == Orientation::topToBottom; })) << "the rectangles and the outline turn";
        expect(layout.orientations[3] == Orientation::leftToRight) << "the region's frame keeps its sides";
        expect(eq(turnedSize(sizes[1], Frame::outline).width, 40.f) && eq(turnedSize(sizes[1], Frame::outline).height, 80.f)) << "the outline's box swaps";
        expect(eq(turnedSize(sizes[0], Frame::rectangle).width, 80.f)) << "the rectangle's box stays";
        expect(approx(layout.positions[2].y, layout.positions[1].y + 80.f + Options{}.horizontalNodeSpacing, 1e-3f)) << "the block below the outline clears its swapped height";
        expect(eq(layout.links[1].source.at.y, layout.positions[1].y + 80.f)) << "the outline's output lies at the bottom of its swapped box";
    };

    "a control loop top to bottom runs its forward path down one line and its feedback block upside down beside it"_test = [] {
        enum : std::size_t { SRC, SUM, D, G, M, SNK };
        const Topology loop   = controlLoop();
        const Layout   layout = compute(loop.sizes, loop.edges, {.flow = Flow::topToBottom});
        expectValidLayout(loop.sizes, layout.positions);
        for (const std::size_t block : {SUM, D, G, SNK}) {
            expect(gt(layout.positions[block].y, layout.positions[SRC].y)) << "block " << block << " below the source";
        }
        expect(layout.orientations[M] == Orientation::bottomToTop) << "the feedback block runs bottom to top";
        expect(ge(layout.positions[M].x, layout.positions[G].x + loop.sizes[G].width) || ge(layout.positions[G].x, layout.positions[M].x + loop.sizes[M].width)) << "beside the forward path";
    };

    "packed into a tall area, a wide graph wraps across; into a wide one it stays a single column"_test = [] {
        std::vector<Size> sizes(12UZ, Size{80.f, 40.f});
        std::vector<Edge> edges;
        for (std::size_t i = 0UZ; i + 1UZ < sizes.size(); i += 2UZ) {
            edges.push_back({.source = i, .target = i + 1UZ, .sourcePortY = 20.f, .targetPortY = 20.f});
        }
        const auto spanOf = [&](const Layout& layout) {
            const auto [left, right] = std::ranges::minmax(layout.positions | std::views::transform(&Position::x));
            const auto [top, bottom] = std::ranges::minmax(layout.positions | std::views::transform(&Position::y));
            return Size{right - left, bottom - top};
        };
        const Size tall = spanOf(compute(sizes, edges, {.flow = Flow::topToBottom, .packedWidthPerHeight = .45f}));
        const Size wide = spanOf(compute(sizes, edges, {.flow = Flow::topToBottom, .packedWidthPerHeight = 4.f}));
        expect(lt(tall.width / std::max(1.f, tall.height), wide.width / std::max(1.f, wide.height))) << "the tall area gets the narrower packing";
    };

    using Row = std::tuple<std::string_view, std::vector<Position>, Flow>;
    for (const auto& [name, positions, expected] : {Row{"a chain to the right", {{0.f, 0.f}, {200.f, 0.f}, {400.f, 0.f}}, Flow::leftToRight}, Row{"a chain downwards", {{0.f, 0.f}, {0.f, 100.f}, {0.f, 200.f}}, Flow::topToBottom}, //
             Row{"a staircase down to the right", {{0.f, 0.f}, {200.f, 100.f}, {400.f, 200.f}}, Flow::leftToRight}, Row{"overlapping blocks", {{0.f, 0.f}, {10.f, 10.f}, {20.f, 20.f}}, Flow::leftToRight}}) {
        test(std::string("placed as ") + std::string(name) + ", a graph reads as its flow") = [&] {
            const std::vector<Size> sizes(3UZ, Size{100.f, 60.f});
            const std::vector<Edge> edges = {{.source = 0UZ, .target = 1UZ}, {.source = 1UZ, .target = 2UZ}};
            expect(placedFlow(positions, sizes, edges) == expected);
        };
    }

    for (const Topology& topology : {controlLoop(), loopsInSeries(), iirDirectForm2(), firDirectForm()}) {
        for (const Flow flow : {Flow::leftToRight, Flow::topToBottom}) {
            test(std::string(topology.name) + (flow == Flow::topToBottom ? " laid out top to bottom" : " laid out left to right") + " reads back as its flow") = [topology, flow] {
                const auto   blockTurns = [flow](Frame frame) { return flow == Flow::topToBottom && frame == Frame::fixed ? Frame::rectangle : frame; }; // a block, not a region's frame
                const Layout layout     = compute(topology.sizes, topology.edges, {.flow = flow}, {}, framesOf(topology) | std::views::transform(blockTurns) | std::ranges::to<std::vector>());
                expectValidLayout(topology.sizes, layout.positions);
                expect(placedFlow(layout.positions, topology.sizes, topology.edges) == flow); // no outline frames: every box drawn as declared
            };
        }
    }
};

const boost::ut::suite<"FlowgraphLayout wrapped rows"> wrappedRowsTests = [] { // NOSONAR test lambda length
    static constexpr float       kGap                    = 10.f;
    static constexpr std::size_t kMinimumNodesOnFirstRow = 3UZ;

    const auto expectPositions = [](const WrappedRows& rows, const std::vector<Position>& expected) {
        expect(eq(rows.offsets.size(), expected.size())) << fatal;
        for (std::size_t i = 0UZ; i < expected.size(); i++) {
            expect(eq(rows.offsets[i].x, expected[i].x)) << "x of node " << i;
            expect(eq(rows.offsets[i].y, expected[i].y)) << "y of node " << i;
        }
    };

    "if there are no blocks then the container should be {0,0} in size"_test = [] {
        const auto rows = computeFixedBlockWrappingWithGap({}, 500.f, kGap, kMinimumNodesOnFirstRow);
        expect(rows.offsets.empty());
        expect(eq(rows.containerSize.width, 0.f));
        expect(eq(rows.containerSize.height, 0.f));
    };

    "nodes have a gap both around and between them"_test = [expectPositions] {
        const std::vector<Size> sizes = {{100.f, 40.f}, {50.f, 60.f}};
        const auto              rows  = computeFixedBlockWrappingWithGap(sizes, 500.f, kGap, kMinimumNodesOnFirstRow);
        expectPositions(rows, {{10.f, 10.f}, {120.f, 10.f}});
        expect(eq(rows.containerSize.width, 500.f)) << "the container is the minimum width";
        expect(eq(rows.containerSize.height, kGap + std::max(sizes[0].height, sizes[1].height) + kGap)) << "container size should be gap + tallest node + gap";
    };

    "wrapping happens when many nodes are present, test row heights"_test = [expectPositions] {
        const std::vector<Size> sizes                = {{100.f, 40.f}, {100.f, 70.f}, {100.f, 40.f}, {100.f, 50.f}, {100.f, 30.f}};
        const auto              widthsOfMinimumItems = sizes | std::views::transform(&Size::width) | std::views::take(kMinimumNodesOnFirstRow);
        expect(eq(std::accumulate(widthsOfMinimumItems.begin(), widthsOfMinimumItems.end(), 0.f) + (kGap * static_cast<float>(kMinimumNodesOnFirstRow + 1)), 340.0F));
        const float enoughSpaceForMinimumNodesOnFirstRow = 400.f;
        const float firstRowHeight                       = 70.f; // largest height of block
        const float secondRowStart                       = (2 * kGap) + firstRowHeight;
        const auto  rows                                 = computeFixedBlockWrappingWithGap(sizes, enoughSpaceForMinimumNodesOnFirstRow, kGap, kMinimumNodesOnFirstRow);
        expectPositions(rows, {{kGap, kGap}, {100.f + (2 * kGap), kGap}, {200.f + (3.f * kGap), kGap}, {10.f, secondRowStart}, {120.f, secondRowStart}});
        expect(eq(rows.containerSize.width, enoughSpaceForMinimumNodesOnFirstRow)) << "minimum size was indeed enough to contain all three minimum required items";
        expect(eq(rows.containerSize.height, (kGap * 3.f) + 50.f + 70.f)) << "total height of a two row container should be three gaps plus the height of the biggest node on each row";
    };

    "if all the blocks fit exactly, then they form a single row"_test = [expectPositions] {
        const std::vector<Size> sizes       = {{100.f, 40.f}, {100.f, 40.f}, {100.f, 40.f}, {100.f, 40.f}};
        const float             gaps        = kGap * static_cast<float>(sizes.size() + 1);
        const float             nonGapsSize = 100.f * static_cast<float>(sizes.size());
        const auto              rows        = computeFixedBlockWrappingWithGap(sizes, gaps + nonGapsSize, kGap, kMinimumNodesOnFirstRow);
        expectPositions(rows, {{kGap, kGap}, {120.f, kGap}, {230.f, kGap}, {340.f, kGap}});
        expect(eq(rows.containerSize.width, gaps + nonGapsSize));
    };

    "blocks might expand the minimum width if less than 3 of them would fit in the first row"_test = [expectPositions] {
        const std::vector<Size> sizes                  = {{100.f, 40.f}, {100.f, 40.f}, {100.f, 40.f}, {100.f, 40.f}};
        const float             gapsFirstRow           = kGap * static_cast<float>(kMinimumNodesOnFirstRow + 1);
        const float             nonGapsSizeFirstRow    = 100.f * static_cast<float>(kMinimumNodesOnFirstRow);
        const float             notEnoughSpaceForThree = 150.f;
        const auto              rows                   = computeFixedBlockWrappingWithGap(sizes, notEnoughSpaceForThree, kGap, kMinimumNodesOnFirstRow);
        expectPositions(rows, {{kGap, kGap}, {120.f, kGap}, {230.f, kGap}, /* wrap to next line */ {kGap, 60.f}});
        expect(eq(rows.containerSize.width, gapsFirstRow + nonGapsSizeFirstRow)) << "the container expands to the new minimum size imposed by the few number of blocks";
        expect(eq(rows.containerSize.height, 110.f));
    };

    "an extremely wide node will expand the entire region to fit it and its gaps"_test = [expectPositions] {
        const float             hugeNodeWidth = 300.f;
        const std::vector<Size> sizes         = {{50.f, 40.f}, {50.f, 40.f}, {50.f, 40.f}, {hugeNodeWidth, 40.f}, {50.f, 40.f}};
        const auto              rows          = computeFixedBlockWrappingWithGap(sizes, 200.f, kGap, kMinimumNodesOnFirstRow);
        expectPositions(rows, {{kGap, kGap}, {70.f, kGap}, {130.f, kGap}, {kGap, 60.f}, {kGap, 110.f}});
        expect(eq(rows.containerSize.width, hugeNodeWidth + (kGap * 2.f)));
        expect(eq(rows.containerSize.height, 160.f));
    };
};

const boost::ut::suite<"FlowgraphLayout fit"> fitTests = [] {
    struct Row {
        std::string_view scenario;
        Position         contentMin;
        Size             contentSize;
        Size             areaSize;
        float            scale;
        Position         offset;
    };
    // area 220 x 70 with 10 of padding leaves 200 x 50; a scaled point lands at scale * p + offset
    const std::array rows{
        Row{"a wide graph shrinks to the free width and height, centred", {-50.f, 0.f}, {400.f, 100.f}, {220.f, 70.f}, .5f, {35.f, 10.f}},
        Row{"a small graph is centred, never enlarged", {0.f, 0.f}, {40.f, 20.f}, {220.f, 70.f}, 1.f, {90.f, 25.f}},
        Row{"a tall graph shrinks to the free height", {0.f, 100.f}, {50.f, 200.f}, {220.f, 70.f}, .25f, {103.75f, -15.f}},
        Row{"an empty graph sits in the middle", {5.f, 5.f}, {0.f, 0.f}, {220.f, 70.f}, 1.f, {105.f, 30.f}},
    };
    for (const Row& row : rows) {
        boost::ut::test(std::string(row.scenario)) = [&row] {
            const Fit fit = fitInto(row.contentMin, row.contentSize, row.areaSize, 10.f);
            expect(eq(fit.scale, row.scale));
            expect(eq(fit.offset.x, row.offset.x));
            expect(eq(fit.offset.y, row.offset.y));
        };
    }
};

const boost::ut::suite<"FlowgraphLayout frame side"> frameSideTests = [] {
    "a port meets the side of the frame it points out of, whichever way its block is turned"_test = [] {
        constexpr Position kFrameMin{.x = 0.f, .y = 0.f};
        constexpr Position kFrameMax{.x = 100.f, .y = 50.f};
        constexpr Position kPivot{.x = 30.f, .y = 20.f};
        for (const auto& [orientation, outward, expected] : std::array{
                 std::tuple{"an input left to right", Position{.x = -1.f, .y = 0.f}, Position{.x = 0.f, .y = 20.f}},
                 std::tuple{"an input right to left", Position{.x = 1.f, .y = 0.f}, Position{.x = 100.f, .y = 20.f}},
                 std::tuple{"an input top to bottom", Position{.x = 0.f, .y = -1.f}, Position{.x = 30.f, .y = 0.f}},
                 std::tuple{"an input bottom to top", Position{.x = 0.f, .y = 1.f}, Position{.x = 30.f, .y = 50.f}},
                 std::tuple{"a port pointing more up than sideways", Position{.x = .6f, .y = -.8f}, Position{.x = 30.f, .y = 0.f}},
             }) {
            const Position onSide = frameSidePointOf(kFrameMin, kFrameMax, kPivot, outward);
            expect(eq(onSide.x, expected.x) && eq(onSide.y, expected.y)) << orientation;
        }
    };
};

const boost::ut::suite<"FlowgraphLayout making room"> makingRoomTests = [] {
    constexpr Position kGap{.x = 50.f, .y = 20.f};

    "a group growing 300 right and 200 down moves what it comes too near just clear of it, what that comes too near in turn, and nothing else"_test = [kGap] {
        constexpr Box     kGroup{.min = {100.f, 100.f}, .max = {200.f, 150.f}};
        constexpr Opening kOpening{.box = 0UZ, .growth = {.width = 300.f, .height = 200.f}}; // to (500, 350)
        struct Row {
            std::string_view                                 scenario;
            std::vector<Box>                                 others;
            std::vector<Position>                            moved;
            std::vector<std::pair<std::size_t, std::size_t>> links = {};
        };
        const std::array rows{
            Row{"right of it: to the gap", {{{260.f, 110.f}, {320.f, 140.f}}}, {{290.f, 0.f}}},
            Row{"right of it, nearer than the gap: by the growth, so it stays as near", {{{210.f, 110.f}, {270.f, 140.f}}}, {{300.f, 0.f}}},
            Row{"far enough right: not at all", {{{560.f, 110.f}, {620.f, 140.f}}}, {{0.f, 0.f}}},
            Row{"a second one in the way of the first: pushed on", {{{260.f, 110.f}, {320.f, 140.f}}, {{600.f, 110.f}, {660.f, 140.f}}}, {{290.f, 0.f}, {60.f, 0.f}}},
            Row{"left and above: not at all", {{{0.f, 110.f}, {60.f, 140.f}}, {{120.f, 10.f}, {180.f, 60.f}}}, {{0.f, 0.f}, {0.f, 0.f}}},
            Row{"below it: down to the gap", {{{120.f, 200.f}, {180.f, 240.f}}}, {{0.f, 170.f}}},
            Row{"diagonal to it: down only", {{{300.f, 200.f}, {360.f, 240.f}}}, {{0.f, 170.f}}},
            Row{"diagonal to it and linked from it: right as well, still after its source", {{{300.f, 200.f}, {360.f, 240.f}}}, {{250.f, 0.f}}, {{0UZ, 1UZ}}},
        };
        for (const Row& row : rows) {
            std::vector<Box> boxes{kGroup};
            boxes.append_range(row.others);
            const auto opened = withRoomFor(boxes, std::array{kOpening}, row.links, kGap);
            expect(eq(opened[0].max.x, 500.f) && eq(opened[0].max.y, 350.f)) << row.scenario;
            for (std::size_t i = 1UZ; i < boxes.size(); ++i) {
                expect(eq(opened[i].min.x - boxes[i].min.x, row.moved[i - 1UZ].x) && eq(opened[i].min.y - boxes[i].min.y, row.moved[i - 1UZ].y)) << row.scenario << opened[i].min.x << opened[i].min.y;
            }
        }
    };

    "boxes apart stay apart whichever groups are open, in whichever order they opened"_test = [kGap] {
        std::mt19937 random(7U);
        const auto   between    = [&random](float low, float high) { return std::uniform_real_distribution<float>(low, high)(random); };
        const auto   overlap    = [](const Box& a, const Box& b) { return a.min.x + .01f < b.max.x && b.min.x + .01f < a.max.x && a.min.y + .01f < b.max.y && b.min.y + .01f < a.max.y; };
        const auto   anyOverlap = [&overlap](const std::vector<Box>& boxes) { return std::ranges::any_of(std::views::iota(0UZ, boxes.size()), [&](std::size_t i) { return std::ranges::any_of(boxes | std::views::drop(i + 1UZ), [&](const Box& other) { return overlap(boxes[i], other); }); }); };
        for (std::size_t graph = 0UZ; graph < 2000UZ; ++graph) {
            std::vector<Box> boxes;
            while (boxes.size() < 12UZ) {
                const Position at{between(0.f, 1500.f), between(0.f, 1000.f)};
                const Box      box{.min = at, .max = {at.x + between(40.f, 200.f), at.y + between(30.f, 120.f)}};
                if (std::ranges::none_of(boxes, [&](const Box& other) { return overlap(box, other); })) {
                    boxes.push_back(box);
                }
            }
            std::vector<std::pair<std::size_t, std::size_t>> links;
            std::ranges::generate_n(std::back_inserter(links), 10, [&random] { return std::pair{random() % 12UZ, random() % 12UZ}; });
            std::vector<Opening> openings;
            for (const std::size_t group : {random() % 4UZ, 4UZ + random() % 4UZ, 8UZ + random() % 4UZ}) {
                openings.push_back({.box = group, .growth = {.width = between(50.f, 400.f), .height = between(50.f, 300.f)}});
                expect(!anyOverlap(withRoomFor(boxes, openings, links, kGap))) << "graph" << graph << "with" << openings.size() << "groups open";
            }
        }
    };
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
