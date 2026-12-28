#include "App.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <Dashboard.hpp>
#include <GraphModel.hpp>
#include <MapUtils.hpp>
#include <common/Imw.hpp>
#include <components/ImGuiNotify.hpp>

#include <blocks/ImPlotSink.hpp>
#include <charts/SinkRegistry.hpp>

#include <gnuradio-4.0/AtomicRef.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/YamlPmt.hpp>
#include <gnuradio-4.0/annotated.hpp>
#include <gnuradio-4.0/testing/NullSources.hpp>

#include <gnuradio-4.0/meta/utils.hpp>

#include <boost/ut.hpp>

#include <array>
#include <chrono>
#include <format>
#include <limits>
#include <string>
#include <vector>

using namespace gr::od;

CMRC_DECLARE(ui_test_assets);

using namespace boost;
using namespace boost::ut;
using namespace std::string_literals;

test::TestDashboardRunner* gState = nullptr;

void reloadSubgraph() { gState->reloadSubgraph(); }
void reloadGrouping() { gState->reloadGrouping(); }

struct SubgraphBlockTypenameAndDescription {
    std::string_view description;
    std::string_view typeName;
};

constexpr std::array kSubgraphBlockTypenameAndDescriptions{
    SubgraphBlockTypenameAndDescription{"unmanaged subgraph", "gr::Graph"},
    SubgraphBlockTypenameAndDescription{"managed subgraph", "gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>"},
};

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;
    using CountingSink = gr::testing::AtomicCountingSink<float>;

    struct Owners {
        std::string scheduler;
        std::string graph;
    };

    static gr::property_map blockData(const std::string& uniqueName, gr::property_map inputPorts, gr::property_map outputPorts) {
        return gr::property_map{
            {std::pmr::string(gr::serialization_fields::kBlockUniqueName), uniqueName},
            {"name", uniqueName},
            {"type_name", "test::Block"},
            {std::pmr::string(gr::serialization_fields::kBlockInputPorts), std::move(inputPorts)},
            {std::pmr::string(gr::serialization_fields::kBlockOutputPorts), std::move(outputPorts)},
        };
    }

    static UiGraphBlock* rootGraph() {
        auto& rootChildren = gState->dashboard->session.graphModel.rootBlock.childBlocks;
        expect(rootChildren.size() == 1UZ) << fatal;
        return rootChildren[0].get();
    }

    static UiGraphBlock* findByName(std::string_view name) { return gState->dashboard->session.graphModel.recursiveFindBlockByName(name).block; }

    static std::vector<std::string> takeAllErrorNotifications() {
        const auto result = std::move(ImGui::notifications)                                                                        //
                            | std::views::filter([](const ImGuiToast& toast) { return toast.getType() == ImGuiToastType::Error; }) //
                            | std::views::transform([](const ImGuiToast& toast) { return std::string(toast.getContent()); })       //
                            | std::ranges::to<std::vector>();
        ImGui::notifications.clear();
        return result;
    }

    // equivalent to .graph() on a scheduler or gr::Graph
    static UiGraphBlock* getGraph(UiGraphBlock* subgraph) {
        if (!subgraph->isScheduler()) {
            return subgraph;
        }
        return subgraph->childBlocks.empty() ? nullptr : subgraph->childBlocks.front().get();
    }

    static UiGraphBlock* findSubgraphIn(UiGraphBlock* graph) {
        auto it = std::ranges::find_if(graph->childBlocks, [](const auto& child) { return child->isGraph() || child->isScheduler(); });
        return it == graph->childBlocks.end() ? nullptr : it->get();
    }

    // like FlowgraphEditor::ownersForRoot()
    static Owners ownersFor(UiGraphBlock* graphOrScheduler) {
        expect(graphOrScheduler != nullptr) << fatal;
        if (graphOrScheduler->isScheduler()) {
            expect(!graphOrScheduler->childBlocks.empty()) << fatal << "a scheduler block must have its graph loaded";
            return Owners{graphOrScheduler->blockUniqueName, graphOrScheduler->childBlocks.front()->blockUniqueName};
        }
        return Owners{graphOrScheduler->ownerSchedulerUniqueName(), graphOrScheduler->blockUniqueName};
    }

    static Owners rootOwners() { return ownersFor(rootGraph()); }

    static void sendGroupBlocks(const std::vector<std::string>& uniqueNames, const std::string& graphType, const Owners& owners) {
        gr::Tensor<gr::pmt::Value> names(gr::extents_from, {uniqueNames.size()});
        for (std::size_t i = 0; i < uniqueNames.size(); ++i) {
            names[i] = uniqueNames[i];
        }
        gState->dashboard->session.graphModel.send(gr::message::Command::Set, owners.scheduler, std::string(gr::scheduler::property::kGroupBlocks), {{gr::message::key::kType, graphType}, {gr::message::key::kUniqueNames, std::move(names)}, {gr::message::key::kTargetGraph, owners.graph}});
    }

    static void sendUngroupBlocks(const std::string& subgraphUniqueName, const Owners& owners) { gState->dashboard->session.graphModel.send(gr::message::Command::Set, owners.scheduler, std::string(gr::scheduler::property::kUngroupBlocks), {{gr::message::key::kUniqueName, subgraphUniqueName}, {gr::message::key::kTargetGraph, owners.graph}}); }

    static void sendRemoveBlock(const std::string& uniqueName, const Owners& owners) { gState->dashboard->session.graphModel.send(gr::message::Command::Set, owners.scheduler, std::string(gr::scheduler::property::kRemoveBlock), {{gr::message::key::kUniqueName, uniqueName}, {gr::message::key::kTargetGraph, owners.graph}}); }

    static void sendEmplaceBlock(const std::string& type, const Owners& owners) { gState->dashboard->session.graphModel.send(gr::message::Command::Set, owners.scheduler, std::string(gr::scheduler::property::kEmplaceBlock), {{gr::message::key::kType, type}, {gr::message::key::kTargetGraph, owners.graph}}); }

    static void sendEmplaceEdge(const std::string& sourceUniqueName, const std::string& sourcePort, const std::string& destinationUniqueName, const std::string& destinationPort, const Owners& owners) {
        gr::property_map edgeData = emplaceEdgeData(sourceUniqueName, sourcePort, destinationUniqueName, destinationPort);
        edgeData.insert_or_assign(std::string_view(gr::message::key::kTargetGraph), owners.graph);
        gState->dashboard->session.graphModel.send(gr::message::Command::Set, owners.scheduler, std::string(gr::scheduler::property::kEmplaceEdge), std::move(edgeData));
    }

    static const UiGraphEdge* findEdge(const UiGraphBlock* graph, std::string_view sourceBlockUniqueName, std::string_view destinationBlockUniqueName) {
        auto it = std::ranges::find_if(graph->childEdges, [&](const UiGraphEdge& edge) { //
            return edge.edgeSourceBlockUniqueName == sourceBlockUniqueName && edge.edgeDestinationBlockUniqueName == destinationBlockUniqueName;
        });
        return it == graph->childEdges.end() ? nullptr : std::to_address(it);
    }

    static std::string uniqueNameOf(std::string_view name) {
        UiGraphBlock* block = findByName(name);
        expect(block != nullptr) << fatal << std::format("expected a block named {}", name);
        return block->blockUniqueName;
    }

    static bool isRootChild(std::string_view name) {
        const auto found = gState->dashboard->session.graphModel.recursiveFindBlockByName(name);
        return found.block != nullptr && found.parentGraph == rootGraph();
    }

    // qa_grouping's edges in its normal state, also after returning to it
    static void expectEdgesOfQaGrouping() {
        for (const auto& [from, to] : {std::pair{"source", "middleA"}, {"middleA", "middleB"}, {"middleB", "sink"}}) {
            const UiGraphEdge* edge = findEdge(rootGraph(), uniqueNameOf(from), uniqueNameOf(to));
            expect(edge != nullptr) << std::format("edge {} -> {} should be present in the root graph", from, to);
            expect(edge == nullptr || (edge->edgeSourcePort != nullptr && edge->edgeDestinationPort != nullptr)) << "the edge should resolve its ports";
        }
    }

    // the BlockModel behind qa_grouping's counting sink, which counts the samples processed
    static CountingSink* findCountingSink(std::string_view uniqueName) {
        auto blocks     = gState->dashboard->session.graph().blocks();
        auto findResult = std::ranges::find(blocks, uniqueName, &gr::BlockModel::uniqueName);
        return findResult == std::end(blocks) ? nullptr : static_cast<CountingSink*>((*findResult)->raw());
    }

    static gr::Size_t sampleCount(CountingSink* sink) { return gr::atomic_ref(sink->count.value).load_acquire(); }

    static bool waitForSamples(ImGuiTestContext* ctx, CountingSink* sink) {
        const gr::Size_t baseline = sampleCount(sink);
        return gState->waitUntil(ctx, "the graph model follows", [sink, baseline] { return sampleCount(sink) > baseline; });
    }

    [[nodiscard]] static bool hasInvalidEdges() {
        bool hasInvalid = false;
        gState->dashboard->session.graphModel.recursiveForEachBlock([&hasInvalid](const UiGraphModel::FindBlockResult& element) {
            for (const UiGraphEdge& edge : element.block->childEdges) {
                if (edge.edgeSourcePort == nullptr || edge.edgeDestinationPort == nullptr) {
                    hasInvalid = true;
                    return UiGraphModel::VisitorResult::Break;
                }
            }
            return UiGraphModel::VisitorResult::Recurse;
        });
        return hasInvalid;
    }

    static void expectGraphRunningAndConnected(ImGuiTestContext* ctx, CountingSink* sink, std::string_view stage) {
        expect(gr::lifecycle::isActive(gState->dashboard->session.state())) << std::format("{}: the scheduler should still be active", stage);
        expect(!hasInvalidEdges()) << std::format("{}: every edge should resolve to real ports, unresolved", stage);
        expect(waitForSamples(ctx, sink)) << std::format("{}: samples should keep arriving at the counting sink", stage);
    }

    void registerTests() override { // NOSONAR (cognitive complexity)
        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "property decoding");
            t->TestFunc  = [](ImGuiTestContext*) {
                "tensor property decoding"_test = [] {
                    using Tensor = gr::Tensor<gr::pmt::Value>;
                    const gr::property_map child{{"unique_name", "test-block"}};
                    const gr::property_map data{{"graph", gr::property_map{{"blocks", Tensor(gr::data_from, {gr::pmt::Value(child)})}}}};
                    const auto             children = gr::getProperty<Tensor>(data, "graph", "blocks");
                    expect(children.has_value()) << fatal;
                    expect(eq(children->size(), 1UZ)) << fatal;
                    const auto block = (*children)[0].get_if<gr::property_map>();
                    expect(block.has_value()) << fatal;
                    expect(eq(gr::getProperty<std::string>(*block, "unique_name").value_or(std::string{}), std::string("test-block")));
                    expect(!gr::getProperty<Tensor>(gr::property_map{{"blocks", "not a tensor"}}, "blocks"));
                };
                "registry type decoding"_test = [] {
                    UiGraphModel model;
                    model.sendMessage               = [](gr::Message) {};
                    model.rootBlock.blockUniqueName = "root";
                    const gr::property_map data{{gr::message::key::kTypes, gr::Tensor<gr::pmt::Value>(gr::data_from, {gr::pmt::Value("gr::basic::SignalGenerator<float32>")})}};
                    expect(model.apply(makeMessage(gr::message::Command::Notify, "root", gr::graph::property::kRegistryBlockTypes, data)));
                    expect(eq(model.knownBlockTypes.size(), 1UZ));
                    const auto type = model.knownBlockTypes.find("gr::basic::SignalGenerator");
                    expect(type != model.knownBlockTypes.end()) << fatal;
                    expect(eq(type->second.size(), 1UZ));
                    expect(type->second.contains("<float32>"));

                    const gr::property_map schedulerData{{gr::message::key::kTypes, gr::Tensor<gr::pmt::Value>(gr::data_from, {gr::pmt::Value("gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>")})}};
                    expect(model.apply(makeMessage(gr::message::Command::Notify, "root", gr::graph::property::kRegistrySchedulerTypes, schedulerData)));
                    const std::map<std::string, std::set<std::string>> expectedSchedulers{{"gr::Graph", {"<>"}}, {"gr::scheduler::Simple", {"<gr::scheduler::ExecutionPolicy::singleThreaded>"}}};
                    expect(model.knownSchedulerTypes == expectedSchedulers);
                };
                "repeated error popup"_test = [] {
                    UiGraphModel                                model;
                    const auto                                  message = makeMessage(gr::message::Command::Notify, "RTLSDR", "ioReadLoop()");
                    const auto                                  window  = LookAndFeel::instance().notificationRepeatWindow;
                    const std::chrono::steady_clock::time_point start{};
                    expect(!model.isRepeatedError(message, "A", start));
                    expect(model.isRepeatedError(message, "A", start + window)) << "each repeat restarts the window";
                    expect(model.isRepeatedError(message, "A", start + 2 * window));
                    expect(!model.isRepeatedError(message, "B", start + 2 * window)) << "another text";
                    expect(!model.isRepeatedError(message, "A", start + 4 * window)) << "after a quiet window";
                };
                "an error reply marks the block its request names, else the block that replied, else none"_test = [] {
                    struct Row {
                        std::string_view replier;
                        std::string_view requestNamed;
                        std::string_view marked;
                    };
                    for (const Row& row : {Row{.replier = "scheduler#1", .requestNamed = "generator#1", .marked = "generator#1"}, Row{.replier = "generator#1", .requestNamed = "", .marked = "generator#1"}, Row{.replier = "generator#1", .requestNamed = "rm", .marked = "generator#1"}, Row{.replier = "scheduler#1", .requestNamed = "", .marked = ""}}) {
                        UiGraphModel model;
                        model.sendMessage               = [](gr::Message) {};
                        model.rootBlock.blockUniqueName = "root";
                        model.rootBlock.childBlocks.push_back(model.makeGraphBlock(&model.rootBlock, blockData("generator#1", {}, {}), "scheduler#1", "root"));
                        const UiGraphBlock& generator = *model.rootBlock.childBlocks.back();

                        gr::Message request = makeMessage(gr::message::Command::Set, std::string(row.replier), gr::scheduler::property::kReplaceBlock, {}, std::string(row.requestNamed));
                        expect(!model.apply(gr::toErrorReply(request, "refused")));
                        expect(eq(generator.errorText.empty(), row.marked.empty())) << std::format("replied by '{}', request naming '{}'", row.replier, row.requestNamed);
                    }
                };
                "GR4's warning of inputs without a connection marks their block once, also when it comes before the blocks, and an output's marks none"_test = [] {
                    for (const auto& [port, blocksKnown, marked] : {std::tuple{"input", true, true}, std::tuple{"input", false, true}, std::tuple{"output", true, false}}) {
                        UiGraphModel model;
                        model.sendMessage               = [](gr::Message) {};
                        model.rootBlock.blockUniqueName = "root";
                        const auto loadBlocks           = [&model] {
                            model.rootBlock.childBlocks.push_back(model.makeGraphBlock(&model.rootBlock, blockData("recorder#1", {}, {}), "scheduler#1", "root"));
                            model.onTopologyChanged();
                        };
                        ImGui::notifications.clear();
                        if (blocksKnown) {
                            loadBlocks();
                        }
                        for (const char* index : {"#4", "#5"}) {
                            const gr::property_map warning{{std::pmr::string(gr::message::key::kWarning), std::format("block 'recorder#1': mandatory {} port 'in{}' is not connected", port, index)}};
                            expect(model.apply(makeMessage(gr::message::Command::Notify, "scheduler#1", "start()", warning)));
                        }
                        if (!blocksKnown) {
                            loadBlocks();
                        }
                        const std::string& shown = model.rootBlock.childBlocks.back()->errorText;
                        expect(eq(shown.contains("in#4") && shown.contains("in#5"), marked)) << std::format("{} ports, blocks {} known: '{}'", port, blocksKnown ? "already" : "not yet", shown);
                        expect(eq(ImGui::notifications.size(), marked ? 1UZ : 0UZ)) << "one notification for the block";
                    }
                };
                "a request sequence sends each request after the previous reply, and a refusal or a reply that does not arrive in time undoes the confirmed ones, newest first"_test = [] {
                    struct Row {
                        std::string_view         replies; // '+' confirms the awaited request, '-' refuses it, 't' lets its deadline pass
                        std::vector<std::string> sent;
                        bool                     marked;
                        bool                     reloaded;
                    };
                    for (const Row& row : {Row{.replies = "+++", .sent = {"a", "b", "c"}, .marked = false, .reloaded = false},                                                                                               //
                             Row{.replies = "++-++", .sent = {"a", "b", "c", "undo b", "undo a"}, .marked = true, .reloaded = false}, Row{.replies = "+--", .sent = {"a", "b", "undo a"}, .marked = true, .reloaded = true}, //
                             Row{.replies = "+t+", .sent = {"a", "b", "undo a"}, .marked = true, .reloaded = false}, Row{.replies = "+tt", .sent = {"a", "b", "undo a"}, .marked = true, .reloaded = true}}) {
                        UiGraphModel             model;
                        std::vector<gr::Message> sent;
                        model.sendMessage               = [&sent](gr::Message message) { sent.push_back(std::move(message)); };
                        model.rootBlock.blockUniqueName = "root";
                        model.rootBlock.childBlocks.push_back(model.makeGraphBlock(&model.rootBlock, blockData("generator#1", {}, {}), "scheduler#1", "root"));
                        const auto step = [](std::string name) { return UiGraphModel::RequestSequence::Step{.request = makeMessage(gr::message::Command::Set, "root", name), .inverse = makeMessage(gr::message::Command::Set, "root", "undo " + name)}; };
                        model.sendRequestSequence("generator#1", {step("a"), step("b"), step("c")});

                        gr::Message unrelated = makeMessage(gr::message::Command::Set, "scheduler#1", "a", {}, "another request");
                        std::ignore           = model.apply(gr::toErrorReply(unrelated, "refused"));
                        expect(eq(std::ranges::count_if(sent, [](const gr::Message& message) { return gr::message::endpoint(message) != gr::scheduler::property::kSchedulerInspect; }), 1)) << "a reply to another request leaves the sequence waiting";

                        const auto isRequest = [](const gr::Message& message) { return gr::message::endpoint(message) != gr::scheduler::property::kSchedulerInspect; };
                        for (const char reply : row.replies) {
                            if (reply == 't') {
                                model.expireAwaitedRequest(0.);
                                model.expireAwaitedRequest(60.);
                                continue;
                            }
                            gr::Message awaited = *std::ranges::find_last_if(sent, isRequest).begin();
                            std::ignore         = model.apply(reply == '+' ? gr::toReply(awaited, {}) : gr::toErrorReply(awaited, "refused"));
                        }
                        const auto requests = sent | std::views::filter(isRequest) | std::views::transform([](const gr::Message& message) { return std::string(gr::message::endpoint(message)); }) | std::ranges::to<std::vector>();
                        expect(requests == row.sent) << std::format("replies {}: sent {}", row.replies, requests);
                        expect(!model.requestSequence.has_value()) << "the sequence ends";
                        expect(eq(!model.rootBlock.childBlocks.back()->errorText.empty(), row.marked)) << "a refusal marks the block named";
                        expect(eq(model.requestedFullUpdate, row.reloaded)) << "a refused undo reloads the whole graph";
                    }
                };
                "a staged setting confirms its step once a running block notifies it applied, and rolls back if the block stays idle"_test = [] {
                    struct Row {
                        bool                     running;
                        std::string_view         events; // 'o': notification of the old value, 'a': of the applied value, 't': the deadline passes
                        std::vector<std::string> sentAfterReply;
                    };
                    for (const Row& row : {Row{.running = true, .events = "", .sentAfterReply = {}}, Row{.running = true, .events = "o", .sentAfterReply = {}}, Row{.running = true, .events = "oa", .sentAfterReply = {"next"}}, //
                             Row{.running = false, .events = "", .sentAfterReply = {"next"}}, Row{.running = true, .events = "t", .sentAfterReply = {"undo staged"}}}) {
                        UiGraphModel             model;
                        std::vector<gr::Message> sent;
                        model.sendMessage               = [&sent](gr::Message message) { sent.push_back(std::move(message)); };
                        model.rootBlock.blockUniqueName = "root";
                        model.rootBlock.childBlocks.push_back(model.makeGraphBlock(&model.rootBlock, blockData("generator#1", {}, {}), "scheduler#1", "root"));
                        model.rootSchedulerRunning = row.running;
                        const gr::Message staged   = makeMessage(gr::message::Command::Set, "generator#1", gr::block::property::kStagedSetting, {{"disconnect_on_done", false}});
                        model.sendRequestSequence("generator#1", {{.request = staged, .inverse = makeMessage(gr::message::Command::Set, "generator#1", "undo staged"), .confirmedWhenApplied = true}, {.request = makeMessage(gr::message::Command::Set, "root", "next"), .inverse = {}}});
                        const std::size_t sentBeforeReply = sent.size();
                        const auto        requestsSent    = [&sent, sentBeforeReply] { return sent | std::views::drop(sentBeforeReply) | std::views::transform([](const gr::Message& message) { return std::string(gr::message::endpoint(message)); }) | std::views::filter([](const std::string& endpoint) { return endpoint != gr::scheduler::property::kSchedulerInspect; }) | std::ranges::to<std::vector>(); };
                        std::ignore                       = model.apply(gr::toReply(sent.back(), {{"disconnect_on_done", false}}));
                        for (const char event : row.events) {
                            if (event == 't') {
                                model.expireAwaitedRequest(0.);
                                expect(requestsSent().empty()) << "the deadline starts at the first check";
                                model.expireAwaitedRequest(60.);
                                continue;
                            }
                            gr::Message notification = makeMessage(gr::message::Command::Notify, "generator#1", gr::block::property::kSetting, {{"disconnect_on_done", event == 'o'}, {"name", "generator"}}, "UI");
                            std::ignore              = model.apply(notification);
                        }
                        const auto requests = requestsSent();
                        expect(requests == row.sentAfterReply) << std::format("running {}, events '{}': sent {}", row.running, row.events, requests);
                    }
                };
                "a runner change ungroups and regroups under the same name, regroups with the old runner if refused, unexports a port the enclosing group exports until the restore, and is refused for a group without blocks"_test = [] {
                    struct Row {
                        std::string_view         replies; // '+' confirms the awaited request, '-' refuses it
                        bool                     exportedFurther;
                        bool                     empty;
                        std::vector<std::string> sentTypes; // "ungroup", "unexport", else the runner each GroupBlocks asks for
                        std::string              restoredGroup;
                        std::size_t              outerExports;
                    };
                    for (const Row& row : {
                             Row{.replies = "++", .exportedFurther = false, .empty = false, .sentTypes = {"ungroup", "new::Runner"}, .restoredGroup = "group#2", .outerExports = 0UZ},
                             Row{.replies = "+-+", .exportedFurther = false, .empty = false, .sentTypes = {"ungroup", "new::Runner", "test::Block"}, .restoredGroup = "group#2", .outerExports = 0UZ},
                             Row{.replies = "+++", .exportedFurther = true, .empty = false, .sentTypes = {"unexport", "ungroup", "new::Runner"}, .restoredGroup = "group#2", .outerExports = 1UZ},
                             Row{.replies = "+-", .exportedFurther = true, .empty = false, .sentTypes = {"unexport", "ungroup"}, .restoredGroup = "group#1", .outerExports = 1UZ},
                             Row{.replies = "", .exportedFurther = false, .empty = true, .sentTypes = {}, .restoredGroup = "", .outerExports = 0UZ},
                         }) {
                        UiGraphModel             model;
                        std::vector<gr::Message> sent;
                        model.sendMessage                 = [&sent](gr::Message message) { sent.push_back(std::move(message)); };
                        model.rootBlock.blockUniqueName   = "root";
                        model.rootBlock.blockCategoryInfo = UiGraphBlock::SchedulerBlockInfo{};
                        model.rootBlock.childBlocks.push_back(model.makeGraphBlock(&model.rootBlock, blockData("group#1", gr::property_map{{"in", gr::property_map{{"type", "float32"}}}}, {}), "scheduler#1", "root"));
                        UiGraphBlock& group = *model.rootBlock.childBlocks.back();
                        if (!row.empty) {
                            group.childBlocks.push_back(model.makeGraphBlock(&group, blockData("member#1", {}, {}), "scheduler#1", "group#1"));
                        }
                        group.exportedInputPorts["member#1"].insert({.internalName = "in", .exportedName = "custom"});
                        if (row.exportedFurther) {
                            model.rootBlock.exportedInputPorts["group#1"].insert({.internalName = "in", .exportedName = "outer_in"});
                        }
                        const auto isRequest = [](const gr::Message& message) { return gr::message::endpoint(message) != gr::scheduler::property::kSchedulerInspect; };
                        expect(eq(model.changeRunner(group, "new::Runner"), !row.empty)) << "a refused change tells its caller nothing was sent";
                        for (const char reply : row.replies) {
                            gr::Message awaited   = *std::ranges::find_last_if(sent, isRequest).begin();
                            const bool  isRegroup = gr::message::endpoint(awaited) == gr::scheduler::property::kGroupBlocks;
                            gr::Message answer    = reply == '+' ? gr::toReply(awaited, gr::property_map{{gr::message::key::kUniqueName, std::string("group#2")}}) : gr::toErrorReply(awaited, "refused");
                            if (isRegroup) {
                                answer.insert_or_assign(std::string_view(gr::message::key::kEndpoint), std::string_view(gr::scheduler::property::kBlocksGrouped));
                            }
                            std::ignore = model.apply(answer);
                        }
                        const auto typeOf = [](const gr::Message& message) {
                            const std::string_view endpoint = gr::message::endpoint(message);
                            return endpoint == gr::scheduler::property::kUngroupBlocks ? std::string("ungroup") : endpoint == gr::graph::property::kSubgraphExportPort ? std::string("unexport") : gr::property_map(*gr::message::data(message)).value_or<std::string>(std::string_view(gr::message::key::kType), {});
                        };
                        const auto sentTypes = sent | std::views::filter(isRequest) | std::views::transform(typeOf) | std::ranges::to<std::vector>();
                        expect(sentTypes == row.sentTypes) << std::format("replies {}: sent {}", row.replies, sentTypes);
                        const auto nameOf     = [](const gr::Message& message) { return gr::property_map(*gr::message::data(message)).value_or<gr::property_map>(std::string_view(gr::message::key::kProperties), {}).value_or<std::string>("name", {}); };
                        const auto isGrouping = [](const gr::Message& message) { return gr::message::endpoint(message) == gr::scheduler::property::kGroupBlocks; };
                        expect(std::ranges::all_of(sent | std::views::filter(isGrouping), [&](const gr::Message& message) { return nameOf(message) == "group#1"; })) << "each regrouping keeps the group's name";
                        expect(eq(model.exportsToRestore.has_value(), !row.restoredGroup.empty())) << "the exports wait to be restored";
                        if (model.exportsToRestore) {
                            expect(model.exportsToRestore->groupUniqueName == row.restoredGroup) << "the new group is the one the reply names";
                            expect(model.exportsToRestore->exports.size() == 1UZ && model.exportsToRestore->exports.front().names.exportedName == "custom");
                            expect(eq(model.exportsToRestore->outerExports.size(), row.outerExports)) << "the enclosing group's export waits to be restored too";
                        }
                    }
                };
                "a runner change carries a scheduler's own settings to another scheduler but not to a graph, and back to the scheduler if refused"_test = [] {
                    for (const std::string_view newRunner : {"new::Runner", "gr::Graph"}) {
                        UiGraphModel             model;
                        std::vector<gr::Message> sent;
                        model.sendMessage                 = [&sent](gr::Message message) { sent.push_back(std::move(message)); };
                        model.rootBlock.blockUniqueName   = "root";
                        model.rootBlock.blockCategoryInfo = UiGraphBlock::SchedulerBlockInfo{};
                        model.rootBlock.childBlocks.push_back(model.makeGraphBlock(&model.rootBlock, blockData("group#1", {}, {}), "scheduler#1", "root"));
                        UiGraphBlock& group     = *model.rootBlock.childBlocks.back();
                        group.blockCategoryInfo = UiGraphBlock::SchedulerBlockInfo{};
                        group.blockSettings     = gr::property_map{{"timeout_ms", gr::Size_t(5)}, {"unique_name", "group#1"}, {"_internal", true}};
                        group.childBlocks.push_back(model.makeGraphBlock(&group, blockData("graph#1", {}, {}), "group#1", "group#1"));
                        group.childBlocks.back()->childBlocks.push_back(model.makeGraphBlock(group.childBlocks.back().get(), blockData("member#1", {}, {}), "group#1", "graph#1"));
                        model.changeRunner(group, std::string(newRunner));
                        expect(!sent.empty()) << fatal;
                        std::ignore         = model.apply(gr::toReply(sent.back(), gr::property_map{}));
                        const auto grouping = std::ranges::find_if(sent, [](const gr::Message& message) { return gr::message::endpoint(message) == gr::scheduler::property::kGroupBlocks; });
                        expect(grouping != sent.end()) << fatal << "the group is grouped anew";
                        const auto properties = gr::property_map(*gr::message::data(*grouping)).value_or<gr::property_map>(std::string_view(gr::message::key::kProperties), {});
                        expect(eq(properties.contains("timeout_ms"), newRunner != "gr::Graph")) << std::format("to {}: {}", newRunner, properties);
                        expect(!properties.contains("unique_name") && !properties.contains("_internal")) << "neither its identity nor internal state";
                        std::ignore            = model.apply(gr::toErrorReply(sent.back(), "refused"));
                        const auto regroupedAs = gr::property_map(*gr::message::data(sent.back())).value_or<gr::property_map>(std::string_view(gr::message::key::kProperties), {});
                        expect(eq(gr::message::endpoint(sent.back()), std::string_view(gr::scheduler::property::kGroupBlocks)) && regroupedAs.contains("timeout_ms")) << "the old scheduler comes back with its settings";
                    }
                };
                "a group's port is exported further when the enclosing group, or the scheduler owning its graph, exports it"_test = [] {
                    for (const bool underScheduler : {false, true}) {
                        for (const bool exported : {false, true}) {
                            UiGraphModel model;
                            model.sendMessage               = [](gr::Message) {};
                            model.rootBlock.blockUniqueName = "root";
                            model.rootBlock.childBlocks.push_back(model.makeGraphBlock(&model.rootBlock, blockData("outer#1", {}, {}), "scheduler#1", "root"));
                            UiGraphBlock& outer = *model.rootBlock.childBlocks.back();
                            UiGraphBlock* graph = &outer;
                            if (underScheduler) {
                                outer.blockCategoryInfo = UiGraphBlock::SchedulerBlockInfo{};
                                outer.childBlocks.push_back(model.makeGraphBlock(&outer, blockData("graph#1", {}, {}), "outer#1", "outer#1"));
                                graph = outer.childBlocks.back().get();
                            }
                            graph->childBlocks.push_back(model.makeGraphBlock(graph, blockData("group#1", {}, {}), "scheduler#1", graph->blockUniqueName));
                            if (exported) {
                                outer.exportedInputPorts["group#1"].insert({.internalName = "in", .exportedName = "outer_in"});
                            }
                            expect(eq(isExportedFurther(*graph->childBlocks.back(), "in"), exported)) << std::format("under a scheduler: {}", underScheduler);
                            expect(!isExportedFurther(*graph->childBlocks.back(), "out"));
                        }
                    }
                };
                "a block's ComputeDomainFallback is kept until its compute_domain changes"_test = [] {
                    UiGraphModel model;
                    model.sendMessage               = [](gr::Message) {};
                    model.rootBlock.blockUniqueName = "root";
                    const gr::property_map fallback{{"compute_domain", "gpu"}, {gr::message::key::kWarning, "kernel not translated: f64"}};
                    expect(model.apply(makeMessage(gr::message::Command::Notify, "root", gr::block::property::kComputeDomainFallback, fallback)));
                    expect(eq(model.rootBlock.computeDomainFallbackReason, std::string("kernel not translated: f64")));

                    const gr::property_map otherSetting{{"name", "renamed"}};
                    expect(model.apply(makeMessage(gr::message::Command::Notify, "root", gr::block::property::kSetting, otherSetting)));
                    expect(eq(model.rootBlock.computeDomainFallbackReason, std::string("kernel not translated: f64"))) << "another setting leaves it";

                    const gr::property_map newDomain{{"compute_domain", "host"}};
                    expect(model.apply(makeMessage(gr::message::Command::Notify, "root", gr::block::property::kSetting, newDomain)));
                    expect(model.rootBlock.computeDomainFallbackReason.empty()) << "a new compute_domain clears it";
                };
            };
        }
        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "flow-graph file edits: regions, copy and paste");
            t->TestFunc  = [](ImGuiTestContext*) {
                const auto listOf  = [](const gr::property_map& graph, std::string_view key) { return gr::getProperty<gr::Tensor<gr::pmt::Value>>(graph, std::string(key)).value_or(gr::Tensor<gr::pmt::Value>{}); };
                const auto linksOf = [&listOf](const gr::property_map& graph, std::string_view key = "connections") {
                    std::set<std::string> links;
                    for (const gr::pmt::Value& link : listOf(graph, key)) {
                        const auto  fields = link.get_if<gr::TensorView<gr::pmt::Value>>()->owned();
                        std::string text;
                        for (const gr::pmt::Value& field : fields | std::views::take(4)) {
                            text += field.is_string() ? field.value_or(std::string{}) : std::to_string(field.value_or(std::int64_t{-1}));
                            text += ' ';
                        }
                        links.insert(text + std::format("({} fields)", fields.size()));
                    }
                    return links;
                };
                const auto nameOf  = [](const gr::pmt::Value& block) { return gr::getProperty<std::string>(block.value_or(gr::property_map{}), "parameters", "name").value_or(std::string{}); };
                const auto namesOf = [&](const gr::property_map& graph) { return listOf(graph, "blocks") | std::views::transform(nameOf) | std::ranges::to<std::set>(); };
                const auto innerOf = [&](const gr::property_map& graph, const std::string& regionName) {
                    const auto blocks = listOf(graph, "blocks");
                    const auto region = std::ranges::find(blocks, regionName, nameOf);
                    return region == blocks.end() ? gr::property_map{} : region->value_or(gr::property_map{}).value_or<gr::property_map>("graph", {});
                };

                "a block grouped as a loop moves with its head into a region linked in its place, other links kept as written"_test = [&] {
                    auto flowGraph = gr::pmt::yaml::deserialize(R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", unique_name: "source#1", parameters: { name: source } }
  - { id: "gr::testing::Copy<float32>", unique_name: "middle#2", parameters: { name: middle } }
  - { id: "gr::testing::Copy<float32>", unique_name: "after#3", parameters: { name: after } }
  - { id: "gr::testing::Copy<float32>", unique_name: "tail#4", parameters: { name: tail } }
connections:
  - [source, 0, middle, 0]
  - [middle, 0, after, 0]
  - [after, 0, tail, 0, !!uint32 8192]
)");
                    expect(flowGraph.has_value()) << fatal;
                    const RegionPlan plan{.kind = RegionKind::Loop, .memberUniqueName = "middle#2", .headType = "gr::basic::Loop<float32>", .regionName = "region", .source = {"source", "out"}, .sinks = {{"after", "in"}}, .branches = {{.members = {"middle"}, .entries = {{"middle", "in"}}, .exit = {"middle", "out"}}}};
                    expect(withRegion(*flowGraph, plan).has_value()) << fatal;
                    expect(namesOf(*flowGraph) == std::set<std::string>{"source", "after", "tail", "region"});
                    expect(linksOf(*flowGraph) == std::set<std::string>{"after 0 tail 0 (5 fields)", "source out region in (4 fields)", "region result after in (4 fields)"});
                    const auto inner = innerOf(*flowGraph, "region");
                    expect(namesOf(inner) == std::set<std::string>{"middle", "loop"});
                    expect(linksOf(inner) == std::set<std::string>{"loop out middle in (4 fields)", "middle out loop next (4 fields)"});
                    expect(linksOf(inner, "exported_ports") == std::set<std::string>{"loop INPUT in in (4 fields)", "loop OUTPUT result result (4 fields)"});
                };

                "a region's head takes a name unused in the region's graph, a block of that name outside it keeping its own"_test = [&] {
                    auto flowGraph = gr::pmt::yaml::deserialize(R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", unique_name: "source#1", parameters: { name: source } }
  - { id: "gr::testing::Copy<float32>", unique_name: "middle#2", parameters: { name: middle } }
  - { id: "gr::testing::Copy<float32>", unique_name: "after#3", parameters: { name: after } }
  - { id: "gr::testing::Copy<float32>", unique_name: "loop#4", parameters: { name: loop } }
connections:
  - [source, 0, middle, 0]
  - [middle, 0, after, 0]
)");
                    expect(flowGraph.has_value()) << fatal;
                    const RegionPlan plan{.kind = RegionKind::Loop, .memberUniqueName = "middle#2", .headType = "gr::basic::Loop<float32>", .regionName = "region", .source = {"source", "out"}, .sinks = {{"after", "in"}}, .branches = {{.members = {"middle"}, .entries = {{"middle", "in"}}, .exit = {"middle", "out"}}}};
                    expect(withRegion(*flowGraph, plan).has_value()) << fatal;
                    expect(namesOf(innerOf(*flowGraph, "region")) == std::set<std::string>{"middle", "loop"}) << "GR4 keeps a name unique within its graph only";
                    expect(namesOf(*flowGraph).contains("loop"));
                };

                "a block moved into a region keeps its place where GR4 reads it: under its scheduler's parameters when a scheduler runs it"_test = [&] {
                    auto flowGraph = gr::pmt::yaml::deserialize(R"(blocks:
  - id: SUBGRAPH
    unique_name: "region#5"
    parameters: { name: region }
    scheduler: { id: "gr::DeviceGroup" }
    graph:
      blocks:
        - { id: "gr::basic::Loop<float32>", unique_name: "loop#6", parameters: { name: loop } }
        - { id: "gr::testing::Copy<float32>", unique_name: "body#7", parameters: { name: body } }
      connections:
        - [loop, body, body, 0]
        - [body, 0, loop, next]
      exported_ports:
        - [loop, INPUT, in, in]
        - [loop, OUTPUT, result, result]
  - id: SUBGRAPH
    unique_name: "run#8"
    parameters: { name: run }
    scheduler: { id: "gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>", parameters: { name: run, ui_constraints: { x: !!float32 1, y: !!float32 2 } } }
    graph: { blocks: [ { id: "gr::testing::Copy<float32>", unique_name: "inner#9", parameters: { name: inner } } ] }
  - { id: "gr::testing::Copy<float32>", unique_name: "plain#3", parameters: { name: plain } }
)");
                    expect(flowGraph.has_value()) << fatal;
                    const RegionEdit edit{.regionUniqueName = "region#5", .moved = {{.block = "run", .inside = true, .x = 30.f, .y = 40.f}, {.block = "plain", .inside = true, .x = 50.f, .y = 60.f}}};
                    const auto       edited = withRegionEdited(*flowGraph, edit);
                    expect(edited.has_value()) << fatal << (edited ? std::string{} : edited.error());
                    const auto placeOf = [&](std::string_view uniqueName, bool underScheduler) {
                        for (const gr::pmt::Value& value : listOf(innerOf(*flowGraph, "region"), "blocks")) {
                            const auto block = value.value_or(gr::property_map{});
                            if (block.value_or<std::string>("unique_name", {}) == uniqueName) {
                                const auto holder      = underScheduler ? block.value_or<gr::property_map>("scheduler", {}) : block;
                                const auto constraints = holder.value_or<gr::property_map>("parameters", {}).value_or<gr::property_map>("ui_constraints", {});
                                return std::format("{} {}", constraints.value_or<float>("x", -1.f), constraints.value_or<float>("y", -1.f));
                            }
                        }
                        return std::string("not in the region");
                    };
                    expect(eq(placeOf("run#8", true), std::string("30 40")));
                    expect(eq(placeOf("run#8", false), std::string("-1 -1"))) << "one place, not a second one GR4 overrules";
                    expect(eq(placeOf("plain#3", false), std::string("50 60")));
                };

                "a removed region's blocks join its parent graph without the blocks it drops, linked as the removal names, other links kept as written"_test = [&] {
                    auto flowGraph = gr::pmt::yaml::deserialize(R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", unique_name: "source#1", parameters: { name: source } }
  - id: SUBGRAPH
    unique_name: "region#5"
    parameters: { name: region }
    scheduler: { id: "gr::DeviceGroup" }
    graph:
      blocks:
        - { id: "gr::basic::Case<float32>", unique_name: "case#6", parameters: { name: case } }
        - { id: "gr::testing::Copy<float32>", unique_name: "first#7", parameters: { name: first } }
        - { id: "gr::testing::Copy<float32>", unique_name: "second#8", parameters: { name: second } }
        - { id: "gr::basic::SignalGenerator<uint32>", unique_name: "selector#9", parameters: { name: selector } }
      connections:
        - [selector, 0, case, select]
        - [case, [1, 0], first, 0]
        - [first, 0, second, 0, !!uint32 8192]
        - [second, out, case, "next#0"]
      exported_ports:
        - [case, INPUT, in, in]
        - [case, OUTPUT, result, result]
  - { id: "gr::testing::Copy<float32>", unique_name: "after#3", parameters: { name: after } }
connections:
  - [source, 0, region, in]
  - [region, result, after, 0]
)");
                    expect(flowGraph.has_value()) << fatal;
                    const RegionRemoval removal{.regionUniqueName = "region#5", .droppedNames = {"case", "selector"}, .links = {{{"source", "out"}, {"first", "in"}}, {{"second", "out"}, {"after", "in"}}}};
                    expect(withoutRegion(*flowGraph, removal).has_value()) << fatal;
                    expect(namesOf(*flowGraph) == std::set<std::string>{"source", "first", "second", "after"});
                    expect(linksOf(*flowGraph) == std::set<std::string>{"first 0 second 0 (5 fields)", "source out first in (4 fields)", "second out after in (4 fields)"});
                };

                "a file saved while another context applied takes the default context's values for the blocks named by unique name, also inside a region and for two blocks of one name in two groups, and keeps their other values and every other block's"_test = [&] {
                    auto flowGraph = gr::pmt::yaml::deserialize(R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", unique_name: "source#1", parameters: { name: source, amplitude: !!float32 5, frequency: !!float64 2 }, ctx_parameters: [ { "gr:context": calibration, parameters: { amplitude: !!float32 5 } } ] }
  - id: SUBGRAPH
    unique_name: "region#5"
    parameters: { name: region }
    graph:
      blocks:
        - { id: "gr::basic::SignalGenerator<float32>", unique_name: "inner#6", parameters: { name: inner, amplitude: !!float32 7 }, ctx_parameters: [ { "gr:context": calibration, parameters: { amplitude: !!float32 7 } } ] }
        - { id: "gr::testing::Copy<float32>", unique_name: "copy#7", parameters: { name: copy }, ctx_parameters: [] }
  - id: SUBGRAPH
    unique_name: "twin#8"
    parameters: { name: twin }
    graph:
      blocks:
        - { id: "gr::basic::SignalGenerator<float32>", unique_name: "inner#9", parameters: { name: inner, amplitude: !!float32 7 }, ctx_parameters: [ { "gr:context": calibration, parameters: { amplitude: !!float32 7 } } ] }
  - { id: "gr::testing::Copy<float32>", unique_name: "after#3", parameters: { name: after } }
)");
                    expect(flowGraph.has_value()) << fatal;
                    expect(blocksWithStoredContexts(*flowGraph) == std::vector<std::string>{"source#1", "inner#6", "inner#9"});
                    withDefaultContextValues(*flowGraph, {{"source#1", gr::property_map{{"amplitude", 1.f}}}, {"inner#6", gr::property_map{{"amplitude", 3.f}}}, {"inner#9", gr::property_map{{"amplitude", 4.f}}}});
                    const auto parametersOf = [&](const gr::property_map& graph, std::string_view name) {
                        const auto blocks = listOf(graph, "blocks");
                        const auto block  = std::ranges::find(blocks, name, nameOf);
                        return block == blocks.end() ? gr::property_map{} : block->value_or(gr::property_map{}).value_or<gr::property_map>("parameters", {});
                    };
                    expect(eq(parametersOf(*flowGraph, "source").value_or<float>("amplitude", 0.f), 1.f) && eq(parametersOf(*flowGraph, "source").value_or<double>("frequency", 0.), 2.));
                    expect(eq(parametersOf(innerOf(*flowGraph, "region"), "inner").value_or<float>("amplitude", 0.f), 3.f));
                    expect(eq(parametersOf(innerOf(*flowGraph, "twin"), "inner").value_or<float>("amplitude", 0.f), 4.f)) << "the block of the same name in another group takes its own";
                    expect(!parametersOf(*flowGraph, "after").contains("amplitude"));
                };

                "a region whose blocks are not in the flow graph is refused, leaving it unchanged"_test = [&] {
                    gr::property_map flowGraph{{"blocks", gr::Tensor<gr::pmt::Value>{}}};
                    expect(!withoutRegion(flowGraph, RegionRemoval{.regionUniqueName = "missing#1", .droppedNames = {"loop"}, .links = {}}).has_value());
                    expect(namesOf(flowGraph).empty());
                };

                constexpr std::string_view kChainWithGroup = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", unique_name: "source#1", parameters: { name: source } }
  - { id: "gr::testing::Copy<float32>", unique_name: "a#2", parameters: { name: a, ui_constraints: { x: !!float32 10, y: !!float32 20 } } }
  - { id: "gr::testing::Copy<float32>", unique_name: "b#3", parameters: { name: b } }
  - id: SUBGRAPH
    unique_name: "group#4"
    parameters: { name: group }
    scheduler: { id: "gr::scheduler::Simple" }
    graph:
      blocks:
        - { id: "gr::testing::Copy<float32>", unique_name: "inner#5", parameters: { name: inner } }
      connections: []
connections:
  - [source, 0, a, 0]
  - [a, 0, b, 0, !!uint32 8192]
  - [b, 0, group, in]
)";

                "copied blocks carry the links among them and not those to the blocks left out"_test = [&] {
                    const auto flowGraph = gr::pmt::yaml::deserialize(kChainWithGroup);
                    expect(flowGraph.has_value()) << fatal;
                    const auto copied = copyOf(*flowGraph, std::vector<std::string>{"a#2", "b#3"});
                    expect(copied.has_value()) << fatal;
                    expect(namesOf(*copied) == std::set<std::string>{"a", "b"});
                    expect(linksOf(*copied) == std::set<std::string>{"a 0 b 0 (5 fields)"});
                };

                const std::map<std::string, std::set<std::string>> kKnownTypes{{"gr::basic::SignalGenerator", {"<float32>"}}, {"gr::testing::Copy", {"<float32>"}}, {"DigitizerUi::ImControlNumber", {""}}};

                "pasted blocks join the graph under unused names, linked among themselves, the highest at the given height and the others at their distance to it"_test = [&] {
                    auto flowGraph = gr::pmt::yaml::deserialize(kChainWithGroup);
                    expect(flowGraph.has_value()) << fatal;
                    const auto copied = copyOf(*flowGraph, std::vector<std::string>{"a#2", "b#3"});
                    expect(copied.has_value()) << fatal;
                    expect(withPasted(*flowGraph, PastePlace{.memberUniqueName = "", .top = 300.f}, *copied, kKnownTypes).has_value()) << fatal;
                    expect(namesOf(*flowGraph) == std::set<std::string>{"source", "a", "b", "group", "a 2", "b 2"});
                    expect(linksOf(*flowGraph) == std::set<std::string>{"source 0 a 0 (4 fields)", "a 0 b 0 (5 fields)", "b 0 group in (4 fields)", "a 2 0 b 2 0 (5 fields)"});
                    const auto blocks    = listOf(*flowGraph, "blocks");
                    const auto pasted    = std::ranges::find(blocks, std::string("a 2"), nameOf)->value_or(gr::property_map{}).value_or<gr::property_map>("parameters", {});
                    const auto pastedAtX = gr::getProperty<float>(pasted, "ui_constraints", "x");
                    const auto pastedAtY = gr::getProperty<float>(pasted, "ui_constraints", "y");
                    expect(pastedAtX == 10.f && pastedAtY == 300.f) << std::format("pasted at ({}, {})", pastedAtX.value_or(-1.f), pastedAtY.value_or(-1.f));
                };

                "a copied group pastes with its body moved with it, and a paste reaches the group holding the given block"_test = [&] {
                    auto flowGraph = gr::pmt::yaml::deserialize(R"(blocks:
  - { id: "gr::testing::Copy<float32>", unique_name: "a#2", parameters: { name: a } }
  - id: SUBGRAPH
    unique_name: "group#4"
    parameters: { name: group }
    scheduler: { id: "gr::scheduler::Simple", parameters: { ui_constraints: { x: !!float32 0, y: !!float32 40 } } }
    graph:
      blocks:
        - { id: "gr::testing::Copy<float32>", unique_name: "inner#5", parameters: { name: inner, ui_constraints: { x: !!float32 5, y: !!float32 50 } } }
      connections: []
connections: []
)");
                    expect(flowGraph.has_value()) << fatal;
                    const auto copiedGroup = copyOf(*flowGraph, std::vector<std::string>{"group#4"});
                    expect(copiedGroup.has_value()) << fatal;
                    expect(withPasted(*flowGraph, PastePlace{.memberUniqueName = "", .top = 200.f}, *copiedGroup, kKnownTypes).has_value()) << fatal;
                    const auto blocks      = listOf(*flowGraph, "blocks");
                    const auto pastedGroup = std::ranges::find(blocks, std::string("group 2"), nameOf)->value_or(gr::property_map{});
                    expect(gr::getProperty<float>(pastedGroup, "scheduler", "parameters", "ui_constraints", "y") == 200.f) << "the group moves to the given height";
                    const auto inner = innerOf(*flowGraph, "group 2");
                    expect(namesOf(inner) == std::set<std::string>{"inner"}) << "the group's body comes along";
                    expect(gr::getProperty<float>(listOf(inner, "blocks")[0].value_or(gr::property_map{}), "parameters", "ui_constraints", "y") == 210.f) << "its body keeps its distance to the group";
                    const auto copiedBlock = copyOf(*flowGraph, std::vector<std::string>{"a#2"});
                    expect(copiedBlock.has_value()) << fatal;
                    expect(withPasted(*flowGraph, PastePlace{.memberUniqueName = "inner#5", .top = 0.f}, *copiedBlock, kKnownTypes).has_value()) << fatal;
                    expect(namesOf(innerOf(*flowGraph, "group")) == std::set<std::string>{"inner", "a"}) << "a name taken only outside the group stays";
                };

                "a clipboard that cannot be pasted as it is leaves the flow graph unchanged"_test = [&] {
                    struct Row {
                        std::string_view clipboard;
                        std::string_view memberUniqueName;
                        std::string_view why;
                    };
                    for (const Row& row : {
                             Row{R"({ blocks: [], connections: [] })", "", "no blocks"},
                             Row{R"({ blocks: [{ id: "gr::testing::Copy<float32>", parameters: { name: x } }, { id: "gr::testing::Copy<float32>", parameters: { name: x } }] })", "", "two blocks of one name"},
                             Row{R"({ blocks: [{ id: "gr::testing::Unknown<float32>", parameters: { name: x } }] })", "", "an unknown block type"},
                             Row{R"({ blocks: [{ id: "gr::testing::Copy<float32>", parameters: { name: x } }], connections: [[x, 0, elsewhere, 0]] })", "", "a link to a block not held"},
                             Row{R"({ blocks: [{ id: "gr::testing::Copy<float32>", parameters: { name: x } }], connections: [[x, 0]] })", "", "a link of two fields"},
                             Row{R"({ blocks: [{ id: "DigitizerUi::ImControlNumber", parameters: { name: x } }] })", "inner#5", "a UI control block into a group"},
                         }) {
                        auto flowGraph = gr::pmt::yaml::deserialize(kChainWithGroup);
                        auto copied    = gr::pmt::yaml::deserialize(row.clipboard);
                        expect(flowGraph.has_value() && copied.has_value()) << fatal << row.why;
                        expect(!withPasted(*flowGraph, PastePlace{.memberUniqueName = std::string(row.memberUniqueName), .top = 0.f}, *copied, kKnownTypes).has_value()) << row.why;
                        expect(namesOf(*flowGraph) == std::set<std::string>{"source", "a", "b", "group"} && namesOf(innerOf(*flowGraph, "group")) == std::set<std::string>{"inner"}) << row.why;
                    }
                };

                "blocks of two graphs are refused as one copy"_test = [&] {
                    const auto flowGraph = gr::pmt::yaml::deserialize(kChainWithGroup);
                    expect(flowGraph.has_value()) << fatal;
                    expect(!copyOf(*flowGraph, std::vector<std::string>{"a#2", "inner#5"}).has_value());
                };
            };
        }
        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "port exporting from subgraphs");

            t->GuiFunc = [](ImGuiTestContext*) {
                imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
                ImGui::SetWindowPos({0, 0});
                ImGui::SetWindowSize(ImVec2(800, 800));
                gState->dashboard->session.receiveMessages();
            };

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                reloadAndWait(ctx, reloadSubgraph);
                gr::on_scope_exit stopScheduler = [] { gState->stopScheduler(); };

                UiGraphBlock* rootBlock = gState->dashboard->session.graphModel.recursiveFindBlockByName("simpleScheduler").block;
                expect(rootBlock) << fatal;

                UiGraphBlock* outputsBlock = gState->dashboard->session.graphModel.recursiveFindBlockByName("subgraphSignalGenerator").block;
                expect(outputsBlock) << fatal;

                "returns not-exported for port with no exports"_test = [rootBlock, outputsBlock] {
                    auto* testPort = &outputsBlock->_outputPorts.front();
                    expect(!testPort->isExportedTo(rootBlock)) << "shouldn't be exported";
                };

                "returns not-exported for null ownerBlock"_test = [rootBlock] {
                    UiGraphPort orphanPort(nullptr);
                    orphanPort.portName      = "orphan";
                    orphanPort.portDirection = gr::PortDirection::OUTPUT;

                    expect(!orphanPort.isExportedTo(rootBlock));
                };

                "a block shows its type's icon as registered, without an SVG that is not inert or too large"_test = [] {
                    constexpr std::string_view                                             kGlyph   = R"(<svg viewBox="6 6 36 36"></svg>)";
                    constexpr std::string_view                                             kOutline = R"(<svg viewBox="0 0 48 48"><path d="M8 8H40V40H8Z" stroke="currentColor"/></svg>)";
                    static const std::string                                               tooLarge = std::format("<svg>{}</svg>", std::string(gr::kMaxIconSvgBytes, ' '));
                    constexpr auto                                                         create   = [](const gr::module::CreateContext&, const gr::property_map&) noexcept -> std::expected<gr::BlockModel*, gr::Error> { return std::unexpected(gr::Error("not created here")); };
                    static constexpr gr::module::TypeFacts                                 kFacts{};
                    static const std::array<gr::module::InstanceEntry, 7>                  entries{{
                        {"icon::none", "", create, {}, gr::BlockShape::rectangle, {}, &kFacts},
                        {"icon::glyphInCircle", "", create, kGlyph, gr::BlockShape::circle, {}, &kFacts},
                        {"icon::outline", "", create, {}, gr::BlockShape::rectangle, kOutline, &kFacts},
                        {"", "icon::typeNameOnly", create, kGlyph, gr::BlockShape::rectangle, {}, &kFacts},
                        {"icon::script", "", create, "<svg><script>alert(1)</script></svg>", gr::BlockShape::rectangle, {}, &kFacts},
                        {"icon::tooLarge", "", create, tooLarge, gr::BlockShape::rectangle, {}, &kFacts},
                        {"icon::foreignColourAndText", "", create, R"(<svg viewBox="6 6 36 36"><path d="M8 8H40" stroke="#ff0000"/></svg>)", gr::BlockShape::rectangle, R"(<svg><text>x</text></svg>)", &kFacts},
                    }};
                    static const std::array<std::span<const gr::module::InstanceEntry>, 1> units{entries};
                    static const gr::module::Tables                                        tables{units, {}, {}};
                    static const gr::module::Descriptor                                    descriptor = gr::module::makeDescriptor("qa_GraphModel_icons", "1.0.0", "LGPL-3.0-or-later", tables);
                    expect(gr::globalBlockRegistry().attach(descriptor).has_value()) << fatal;
                    const gr::on_scope_exit detach = [] { std::ignore = gr::globalBlockRegistry().detach(descriptor); };

                    struct Shown {
                        std::string_view type;
                        std::string_view glyph;
                        std::string_view outline;
                        gr::BlockShape   shape = gr::BlockShape::rectangle;
                    };
                    for (const Shown& shown : {Shown{"icon::none", "", ""}, Shown{"icon::glyphInCircle", kGlyph, "", gr::BlockShape::circle}, Shown{"icon::outline", "", kOutline}, Shown{"icon::typeNameOnly", kGlyph, ""}, Shown{"icon::script", "", ""}, Shown{"icon::tooLarge", "", ""}, Shown{"icon::foreignColourAndText", "", ""}, Shown{"icon::notRegistered", "", ""}}) {
                        UiGraphModel model;
                        const auto   block = model.makeGraphBlock(&model.rootBlock, {{std::pmr::string(gr::serialization_fields::kBlockUniqueName), "sum#1"}, {"name", "sum"}, {std::pmr::string(gr::serialization_fields::kBlockId), std::string(shown.type)}}, "scheduler#1", "parentGraph#1");
                        expect(eq(block->iconGlyphSvg, std::string(shown.glyph))) << shown.type;
                        expect(eq(block->iconOutlineSvg, std::string(shown.outline))) << shown.type;
                        expect(block->iconShape == shown.shape) << shown.type;
                    }
                };

                "the exports of a regrouped group wait until the model shows the new group, and are dropped once it is ungrouped"_test = [] {
                    for (const bool ungrouped : {false, true}) {
                        UiGraphModel model;
                        model.sendMessage               = [](gr::Message) {};
                        model.rootBlock.blockUniqueName = "root";
                        model.exportsToRestore          = UiGraphModel::ExportsToRestore{.groupUniqueName = "group#2"};
                        model.restoreExportsAfterRegroup();
                        expect(model.exportsToRestore.has_value()) << "GR4 made the group, the model does not show it yet";
                        if (ungrouped) {
                            std::ignore               = model.apply(makeMessage(gr::message::Command::Notify, "root", gr::scheduler::property::kBlocksUngrouped, {{gr::message::key::kUniqueName, std::string("group#2")}}));
                            model.requestedFullUpdate = false;
                        } else {
                            model.rootBlock.childBlocks.push_back(model.makeGraphBlock(&model.rootBlock, {{std::pmr::string(gr::serialization_fields::kBlockUniqueName), "group#2"}, {"children", gr::property_map{}}}, "root", "root"));
                        }
                        model.restoreExportsAfterRegroup();
                        expect(!model.exportsToRestore.has_value()) << (ungrouped ? "no group is left to restore them to" : "nothing is left to restore");
                    }
                };

                "transparent subgraph exposes exported ports after emplace data"_test = [] {
                    UiGraphModel model;

                    const auto makePortData        = [](std::string_view portType) { return gr::property_map{{"type", std::string(portType)}}; };
                    const auto makeNormalBlockData = [&](const std::string& uniqueName, gr::property_map inputPorts, gr::property_map outputPorts) {
                        return gr::property_map{
                            {std::pmr::string(gr::serialization_fields::kBlockUniqueName), uniqueName},
                            {"name", uniqueName},
                            {"type_name", "test::Block"},
                            {std::pmr::string(gr::serialization_fields::kBlockInputPorts), std::move(inputPorts)},
                            {std::pmr::string(gr::serialization_fields::kBlockOutputPorts), std::move(outputPorts)},
                        };
                    };

                    const std::string sourceUniqueName = "source#1";
                    const std::string sinkUniqueName   = "sink#1";

                    const auto subgraphData = gr::property_map{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "subgraph#1"},
                        {"name", "subgraph"},
                        {"type_name", "SUBGRAPH"},
                        {"exportedInputPorts", gr::property_map{{sinkUniqueName, gr::property_map{{"in", gr::property_map{{"exportedName", "exposedIn"}}}}}}},
                        {"exportedOutputPorts", gr::property_map{{sourceUniqueName, gr::property_map{{"out", gr::property_map{{"exportedName", "exposedOut"}}}}}}},
                        {"children",
                            gr::property_map{
                                {sourceUniqueName, makeNormalBlockData(sourceUniqueName, {}, gr::property_map{{"out", makePortData("float32")}})},
                                {sinkUniqueName, makeNormalBlockData(sinkUniqueName, gr::property_map{{"in", makePortData("float32")}}, {})},
                            }},
                    };

                    auto subgraph = model.makeGraphBlock(&model.rootBlock, subgraphData, "scheduler#1", "parentGraph#1");

                    expect(subgraph->inputPorts().size() == 1UZ);
                    expect(subgraph->outputPorts().size() == 1UZ);
                    expect(subgraph->inputPorts().front().portName == std::string("exposedIn"));
                    expect(subgraph->outputPorts().front().portName == std::string("exposedOut"));
                    expect(subgraph->inputPorts().front().portType == std::string("float32"));
                    expect(subgraph->outputPorts().front().portType == std::string("float32"));

                    UiGraphBlock* source = subgraph->findBlockByUniqueName(sourceUniqueName);
                    UiGraphBlock* sink   = subgraph->findBlockByUniqueName(sinkUniqueName);
                    expect(source && sink) << fatal;
                    expect(sink->_inputPorts.front().getExportedName(subgraph.get()) == std::string("exposedIn"));
                    expect(source->_outputPorts.front().getExportedName(subgraph.get()) == std::string("exposedOut"));
                    expect(sink->_inputPorts.front().isExportedTo(subgraph.get()));
                    expect(!source->_outputPorts.front().isExportedTo(nullptr));
                };

                "an index-based edge reaches every exported port of a subgraph, not only the first"_test = [] {
                    UiGraphModel model;

                    const auto floatPort  = gr::property_map{{"type", "float32"}};
                    const auto exportedAs = [](std::string_view name) { return gr::property_map{{"out", gr::property_map{{"exportedName", std::string(name)}}}}; };

                    const auto subgraphData = gr::property_map{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "subgraph#1"},
                        {"name", "subgraph"},
                        {"type_name", "SUBGRAPH"},
                        {"exportedOutputPorts", gr::property_map{{"source#1", exportedAs("first")}, {"source#2", exportedAs("second")}}},
                        {"children",
                            gr::property_map{
                                {"source#1", blockData("source#1", {}, gr::property_map{{"out", floatPort}})},
                                {"source#2", blockData("source#2", {}, gr::property_map{{"out", floatPort}})},
                            }},
                    };
                    const auto outerData = gr::property_map{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "outer#1"},
                        {"name", "outer"},
                        {"type_name", "SUBGRAPH"},
                        {"children", gr::property_map{{"subgraph#1", subgraphData}}},
                    };
                    auto outer = model.makeGraphBlock(&model.rootBlock, outerData, "scheduler#1", "parentGraph#1");

                    UiGraphPort* first  = outer->resolveChildPort("subgraph#1", gr::PortDirection::OUTPUT, gr::PortDefinition(0UZ));
                    UiGraphPort* second = outer->resolveChildPort("subgraph#1", gr::PortDirection::OUTPUT, gr::PortDefinition(1UZ));
                    expect(first != nullptr && first->portName == "first");
                    expect(second != nullptr && second->portName == "second") << "the second exported port has index 1";
                    expect(outer->resolveChildPort("subgraph#1", gr::PortDirection::OUTPUT, gr::PortDefinition(2UZ)) == nullptr) << "no third exported port";
                };

                "a port collection shows as one port per member, and an edge reaches the member it names"_test = [] {
                    UiGraphModel model;

                    const auto port       = [](std::string_view name) { return gr::property_map{{"name", std::string(name)}, {"type", "float32"}}; };
                    const auto collection = [](std::string_view name, gr::Size_t size) { return gr::property_map{{"name", std::string(name)}, {"size", size}, {"type", "float32"}}; };

                    const auto graphData = gr::property_map{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "graph#1"},
                        {"name", "graph"},
                        {"type_name", "SUBGRAPH"},
                        {"children",
                            gr::property_map{
                                {"source#1", blockData("source#1", {}, gr::property_map{{"out", port("out")}})},
                                {"merge#1", blockData("merge#1", gr::property_map{{"in", collection("in", 3U)}, {"enable", port("enable")}}, gr::property_map{{"out", port("out")}})},
                            }},
                    };
                    auto graph = model.makeGraphBlock(&model.rootBlock, graphData, "scheduler#1", "parentGraph#1");

                    UiGraphBlock* merge = graph->findBlockByUniqueName("merge#1");
                    expect(merge != nullptr) << fatal;
                    std::vector<std::string> names;
                    for (const UiGraphPort& input : merge->inputPorts()) {
                        names.push_back(input.portName);
                    }
                    expect(names == std::vector<std::string>{"in#0", "in#1", "in#2", "enable"}) << std::format("{}", names);

                    UiGraphPort* byIndex = graph->resolveChildPort("merge#1", gr::PortDirection::INPUT, gr::PortDefinition(0UZ, 2UZ));
                    UiGraphPort* byName  = graph->resolveChildPort("merge#1", gr::PortDirection::INPUT, gr::PortDefinition("in#1"));
                    UiGraphPort* after   = graph->resolveChildPort("merge#1", gr::PortDirection::INPUT, gr::PortDefinition(1UZ));
                    expect(byIndex != nullptr && byIndex->portName == "in#2");
                    expect(byName != nullptr && byName->portName == "in#1");
                    expect(after != nullptr && after->portName == "enable") << "the top-level index counts a collection once";
                    expect(graph->resolveChildPort("merge#1", gr::PortDirection::INPUT, gr::PortDefinition(0UZ, 3UZ)) == nullptr) << "no fourth member";
                };

                "an exported port is labelled with its partners outside the group"_test = [] {
                    struct Row {
                        gr::PortDirection        direction;
                        std::vector<std::string> partners;
                        std::string_view         label;
                    };
                    for (const Row& row : {Row{gr::PortDirection::INPUT, {"source"}, "port · from source"}, Row{gr::PortDirection::OUTPUT, {"fft"}, "port · to fft"}, Row{gr::PortDirection::OUTPUT, {"fft", "sink", "chart"}, "port · to fft and 2 more"}, Row{gr::PortDirection::INPUT, {}, "port · unconnected"}}) {
                        expect(eq(exportedPortLabel("port", row.direction, row.partners), std::string(row.label)));
                    }
                };

                "a group's runner is named by its execution policy, as GR4 documents it"_test = [] {
                    struct Row {
                        std::string_view groupType;
                        std::string_view runner;
                    };
                    for (const Row& row : {Row{"gr::Graph", "with parent"}, Row{"gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>", "own thread"}, Row{"gr::scheduler::BreadthFirst<gr::scheduler::ExecutionPolicy::multiThreaded>", "thread pool"}, Row{"gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreadedBlocking>", "own thread, idle while waiting"}, Row{"gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::multiThreadedBlocking>", "thread pool, idle while waiting"}, Row{"gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::externalStep>", "stepped by the application"}, Row{"gr::DeviceGroup", "on its compute domain"}, Row{"my::Custom<other::Thing>", "Custom"}}) {
                        expect(eq(runnerName(row.groupType), std::string(row.runner))) << row.groupType;
                    }
                };

                "the signal path of a block in a feedback loop holds the loop and its feeders, and ends there"_test = [] {
                    UiGraphModel model;

                    const auto ports = [](std::initializer_list<std::string_view> names) {
                        gr::property_map map;
                        for (std::string_view name : names) {
                            map[std::pmr::string(name)] = gr::property_map{{"name", std::string(name)}, {"type", "float32"}};
                        }
                        return map;
                    };

                    const auto edge = [](std::string_view source, std::string_view destination, std::string_view destinationPort) {
                        return gr::property_map{
                            {std::pmr::string(gr::serialization_fields::kEdgeSourceBlock), std::string(source)},
                            {std::pmr::string(gr::serialization_fields::kEdgeSourcePort), std::string("out")},
                            {std::pmr::string(gr::serialization_fields::kEdgeDestinationBlock), std::string(destination)},
                            {std::pmr::string(gr::serialization_fields::kEdgeDestinationPort), std::string(destinationPort)},
                        };
                    };

                    const auto graphData = gr::property_map{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "graph#1"},
                        {"name", "graph"},
                        {"type_name", "SUBGRAPH"},
                        {"children",
                            gr::property_map{
                                {"feeder#1", blockData("feeder#1", {}, ports({"out"}))},
                                {"mixer#1", blockData("mixer#1", ports({"in", "feedback"}), ports({"out"}))},
                                {"filter#1", blockData("filter#1", ports({"in"}), ports({"out"}))},
                                {"monitor#1", blockData("monitor#1", ports({"in"}), {})},
                                {"unrelated#1", blockData("unrelated#1", {}, ports({"out"}))},
                                {"sink#1", blockData("sink#1", ports({"in"}), {})},
                            }},
                        {"edges",
                            gr::property_map{
                                {"0", edge("feeder#1", "mixer#1", "in")},
                                {"1", edge("mixer#1", "filter#1", "in")},
                                {"2", edge("filter#1", "mixer#1", "feedback")},
                                {"3", edge("feeder#1", "monitor#1", "in")},
                                {"4", edge("unrelated#1", "sink#1", "in")},
                            }},
                    };
                    auto graph = model.makeGraphBlock(&model.rootBlock, graphData, "scheduler#1", "parentGraph#1");
                    expect(eq(graph->childEdges.size(), 5UZ)) << fatal;

                    const auto links       = graph->childEdges | std::views::transform([](const UiGraphEdge& graphEdge) { return std::pair<const UiGraphBlock*, const UiGraphBlock*>{graphEdge.getBlock(UiGraphPort::Role::Source), graphEdge.getBlock(UiGraphPort::Role::Destination)}; }) | std::ranges::to<std::vector>();
                    const auto namesOnPath = [&graph, &links](std::string_view uniqueName) {
                        std::set<std::string> names;
                        for (const UiGraphBlock* block : signalPathOf(*graph->findBlockByUniqueName(std::string(uniqueName)), links)) {
                            names.insert(block->blockUniqueName);
                        }
                        return names;
                    };
                    expect(namesOnPath("filter#1") == std::set<std::string>{"feeder#1", "mixer#1", "filter#1"}) << "the monitor hangs off an upstream block, so it is not on the path";
                    expect(namesOnPath("feeder#1") == std::set<std::string>{"feeder#1", "mixer#1", "filter#1", "monitor#1"});
                    expect(namesOnPath("sink#1") == std::set<std::string>{"unrelated#1", "sink#1"});
                };

                "a port collection larger than the cap shows only the capped number of members"_test = [] {
                    UiGraphModel     model;
                    const auto       collection = gr::property_map{{"name", "in"}, {"size", std::numeric_limits<gr::Size_t>::max()}, {"type", "float32"}};
                    gr::property_map data{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "merge#1"},
                        {"name", "merge"},
                        {"type_name", "test::Block"},
                        {std::pmr::string(gr::serialization_fields::kBlockInputPorts), gr::property_map{{"in", collection}}},
                    };
                    auto block = model.makeGraphBlock(&model.rootBlock, data, "scheduler#1", "parentGraph#1");
                    expect(eq(block->inputPorts().size(), 1024UZ));
                };

                "saving strips the blocks hidden by an issued preview id and their connections, and keeps the others"_test = [] {
                    auto graph = gr::pmt::yaml::deserialize("blocks:\n"
                                                            "  - name: source\n"
                                                            "  - name: issuedSink\n"
                                                            "    parameters:\n"
                                                            "      ui_constraints: { hidden: true, graph_preview: 42 }\n"
                                                            "  - name: foreignSink\n"
                                                            "    parameters:\n"
                                                            "      ui_constraints: { hidden: true, graph_preview: 43 }\n"
                                                            "connections:\n"
                                                            "  - [source, 0, issuedSink, 0]\n"
                                                            "  - [source, 0, foreignSink, 0]\n"
                                                            "  - [source]\n");
                    expect(graph.has_value()) << fatal;
                    removeHiddenBlocksAndConnections(*graph, {42U});

                    std::vector<std::string> blockNames;
                    for (const gr::pmt::Value& block : graph->get_if<gr::TensorView<gr::pmt::Value>>("blocks")->owned()) {
                        blockNames.push_back(block.value_or(gr::property_map{}).value_or<std::string>("name", {}));
                    }
                    expect(blockNames == std::vector<std::string>{"source", "foreignSink"}) << std::format("{}", blockNames);
                    expect(eq(graph->get_if<gr::TensorView<gr::pmt::Value>>("connections")->size(), 2UZ)) << "a malformed connection is kept, not read past its end";
                };

                gState->stopScheduler();
            };
        }

        registerMessageTest("hidden blocks are not present in search results of graph model search operations", [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            static constexpr const char* kGraphWithHiddenSink = "blocks:\n"
                                                                "  - id: gr::basic::SignalGenerator<float32>\n"
                                                                "    parameters:\n"
                                                                "      name: testSource\n"
                                                                "  - id: opendigitizer::ImPlotSink<float32>\n"
                                                                "    parameters:\n"
                                                                "      name: visibleTestSink\n"
                                                                "  - id: opendigitizer::ImPlotSink<float32>\n"
                                                                "    parameters:\n"
                                                                "      name: hiddenTestSink\n"
                                                                "      ui_constraints:\n"
                                                                "        hidden: true\n"
                                                                "        graph_preview: 42\n"
                                                                "  - id: opendigitizer::ImPlotSink<float32>\n"
                                                                "    parameters:\n"
                                                                "      name: hiddenByAnotherSessionSink\n"
                                                                "      ui_constraints:\n"
                                                                "        hidden: true\n"
                                                                "        graph_preview: 43\n"
                                                                "connections:\n"
                                                                "  - [testSource, 0, visibleTestSink, 0]\n"
                                                                "  - [testSource, 0, hiddenTestSink, 0]\n"
                                                                "  - [testSource, 0, hiddenByAnotherSessionSink, 0]\n"
                                                                "dashboard:\n"
                                                                "  layout: Free\n"
                                                                "  sources: []\n"
                                                                "  plots: []\n";
            reloadAndWait(ctx, [] { gState->reloadFromYamlString(kGraphWithHiddenSink); });
            gr::on_scope_exit stopScheduler = [] { gState->stopScheduler(); };

            auto& graphModel = gState->dashboard->session.graphModel;
            graphModel.issuedGraphPreviewIds.insert(42U);
            const UiGraphBlock* visibleSink       = findByName("visibleTestSink");
            const UiGraphBlock* hiddenSink        = findByName("hiddenTestSink");
            const UiGraphBlock* foreignHiddenSink = findByName("hiddenByAnotherSessionSink");
            const UiGraphBlock* source            = findByName("testSource");
            expect(visibleSink != nullptr && hiddenSink != nullptr && foreignHiddenSink != nullptr && source != nullptr) << fatal;

            "isHidden()"_test = [&] {
                expect(hiddenSink->isHidden());
                expect(!visibleSink->isHidden());
                expect(!foreignHiddenSink->isHidden()) << "hidden only with a preview id this session issued";
            };

            "recursiveGatherPlotSinks() does not show hidden blocks"_test = [&] {
                const auto plotSinks = graphModel.recursiveGatherPlotSinks();
                expect(std::ranges::contains(plotSinks, visibleSink));
                expect(!std::ranges::contains(plotSinks, hiddenSink));
            };

            "isConnectableProperty() and connectableProperties() don't accept hidden blocks"_test = [&] {
                constexpr std::string_view kAnyType = "";
                expect(visibleSink->isConnectableProperty("sample_rate", kAnyType));
                expect(!hiddenSink->isConnectableProperty("sample_rate", kAnyType));
                expect(hiddenSink->connectableProperties(kAnyType).empty());
            };

            "glob ui control target does not target hidden blocks"_test = [&] {
                const auto targets = TargetMap::fromString("*:sample_rate");
                expect(targets.has_value()) << fatal;
                const auto controlled = graphModel.resolveControlledProperties(*source, *targets);
                expect(std::ranges::any_of(controlled, [&](const auto& pair) { return pair.block == visibleSink; }));
                expect(std::ranges::none_of(controlled, [&](const auto& pair) { return pair.block == hiddenSink; }));
            };
        });

        registerMessageTest("export returns kSubgraphExportedPort and model gets updated accordingly", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, reloadSubgraph);

            UiGraphBlock* subgraph    = findByName("simpleScheduler");
            UiGraphBlock* innerSource = findByName("subgraphSignalGenerator");
            expect(subgraph != nullptr && innerSource != nullptr) << fatal;

            sendExportPort(subgraph->blockUniqueName, innerSource->blockUniqueName, "output", "out", "sigOut");
            expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort)) << "scheduler never replied about the port export";

            const auto subgraphHasExportedPort = [uniqueName = subgraph->blockUniqueName] {
                UiGraphBlock* block = gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(uniqueName).block;
                return block && std::ranges::count(block->outputPorts(), "sigOut", &UiGraphPort::portName) == 1;
            };
            expect(gState->waitUntil(ctx, "the graph model follows", subgraphHasExportedPort)) << "exported port did not show up on the subgraph block";

            gState->stopScheduler();
        });

        registerMessageTest("connect to an exported port", [](ImGuiTestContext* ctx) { // NOSONAR (cognitive complexity)
            reloadAndWait(ctx, reloadSubgraph);

            UiGraphBlock* subgraph    = findByName("simpleScheduler");
            UiGraphBlock* innerSource = findByName("subgraphSignalGenerator");
            expect(subgraph != nullptr && innerSource != nullptr) << fatal;
            const auto& subgraphUniqueName = subgraph->blockUniqueName;

            sendExportPort(subgraph->blockUniqueName, innerSource->blockUniqueName, "output", "out", "sigOut");
            expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort)) << "scheduler never replied about the port export";
            expect(gState->waitUntil(ctx, "the graph model follows",
                [subgraphUniqueName] {
                    UiGraphBlock* block = gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(subgraphUniqueName).block;
                    return block && !block->outputPorts().empty();
                }))
                << fatal << "exported port did not show up on the subgraph block";

            sendEmplaceBlock("gr::basic::DataSink<float32>", rootOwners());

            const auto findOuterSink = [subgraphUniqueName] {
                auto& children = rootGraph()->childBlocks;
                auto  it       = std::ranges::find_if(children, [&](const auto& child) { //
                    return child->blockUniqueName != subgraphUniqueName && child->blockTypeName.starts_with("gr::basic::DataSink");
                });
                return it == children.end() ? nullptr : it->get();
            };
            expect(gState->waitUntil(ctx, "the graph model follows", [&] { return findOuterSink() != nullptr; })) << fatal << "emplaced sink did not show up in the root graph";
            const auto& outerSinkUniqueName = findOuterSink()->blockUniqueName;

            sendEmplaceEdge(subgraphUniqueName, "sigOut", outerSinkUniqueName, "in", rootOwners());

            expect(gState->waitForReplies(ctx, gr::scheduler::property::kEdgeEmplaced)) << "edge should be reported as emplaced by the scheduler";

            expect(gState->waitUntil(ctx, "the graph model follows", [&] {
                const UiGraphEdge* edge = findEdge(rootGraph(), subgraphUniqueName, outerSinkUniqueName);
                return edge && edge->edgeSourcePort && edge->edgeDestinationPort && edge->edgeSourcePort->portName == "sigOut";
            })) << "edge did not get created to exported port in our graph model";

            gState->stopScheduler();
        });

        registerGroupingTest("group middle blocks of a chain", [](ImGuiTestContext* ctx) { // NOSONAR (cognitive complexity)
            reloadAndWait(ctx, reloadGrouping);
            CountingSink* sink = findCountingSink(uniqueNameOf("sink"));
            expect(sink != nullptr) << fatal << "qa_grouping.grc should end in an AtomicCountingSink";

            ImGui::notifications.clear();

            UiGraphBlock* subgraph = groupAndWait(ctx, {uniqueNameOf("middleA"), uniqueNameOf("middleB")});
            expect(subgraph != nullptr) << fatal;
            expect(isManagedVariant(ctx) ? subgraph->isScheduler() : subgraph->isGraph()) << fatal << "grouping did not create the expected type of block";
            expect(gState->waitUntil(ctx, "the graph model follows", [] { return rootGraph()->childEdges.size() == 2UZ; })) << fatal << "boundary edges did not show up in the root graph";

            UiGraphBlock* interior = getGraph(subgraph);
            expect(interior != nullptr) << fatal;
            UiGraphBlock* innerA = interior->findBlockByUniqueName(uniqueNameOf("middleA"));
            UiGraphBlock* innerB = interior->findBlockByUniqueName(uniqueNameOf("middleB"));
            expect(innerA != nullptr && innerB != nullptr) << fatal;

            const UiGraphEdge* interiorEdge = findEdge(interior, uniqueNameOf("middleA"), uniqueNameOf("middleB"));
            expect(interiorEdge != nullptr) << fatal << "interior edge middleA->middleB should stay inside the graph";
            expect(interiorEdge->edgeSourcePort != nullptr && interiorEdge->edgeDestinationPort != nullptr);
            expect(eq(interior->childEdges.size(), 1UZ));

            expect(subgraph->inputPorts().size() == 1UZ) << fatal << "middleA's input should be the only exported input";
            expect(subgraph->outputPorts().size() == 1UZ) << fatal << "middleB's output should be the only exported output";
            expect(subgraph->inputPorts().front().portName.starts_with("middleA.")) << "exported input should be named after middleA";
            expect(subgraph->outputPorts().front().portName.starts_with("middleB.")) << "exported output should be named after middleB";
            expect(innerA->_inputPorts.front().getExportedName(subgraph) == subgraph->inputPorts().front().portName);
            expect(innerB->_outputPorts.front().getExportedName(subgraph) == subgraph->outputPorts().front().portName);

            const UiGraphEdge* inEdge = findEdge(rootGraph(), uniqueNameOf("source"), subgraph->blockUniqueName);
            expect(inEdge != nullptr) << fatal << "source should be connected to the subgraph";
            expect(inEdge->edgeDestinationPort != nullptr && inEdge->edgeDestinationPort->ownerBlock == subgraph);
            expect(inEdge->edgeDestinationPort->portName == subgraph->inputPorts().front().portName);

            const UiGraphEdge* outEdge = findEdge(rootGraph(), subgraph->blockUniqueName, uniqueNameOf("sink"));
            expect(outEdge != nullptr) << fatal << "subgraph should be connected to the sink";
            expect(outEdge->edgeSourcePort != nullptr && outEdge->edgeSourcePort->ownerBlock == subgraph);
            expect(outEdge->edgeSourcePort->portName == subgraph->outputPorts().front().portName);

            expectGraphRunningAndConnected(ctx, sink, "after grouping the middle of the chain");

            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("grouping reported errors: {}", errors);

            gState->stopScheduler();
        });

        registerGroupingTest("renaming a linked exported port keeps the link and the data flowing", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, reloadGrouping);
            CountingSink* sink = findCountingSink(uniqueNameOf("sink"));
            expect(sink != nullptr) << fatal;
            ImGui::notifications.clear();
            UiGraphBlock* group = groupAndWait(ctx, {uniqueNameOf("middleA"), uniqueNameOf("middleB")});
            expect(group != nullptr) << fatal;
            expect(gState->waitUntil(ctx, "the graph model follows", [] { return rootGraph()->childEdges.size() == 2UZ; })) << fatal;
            expectGraphRunningAndConnected(ctx, sink, "after grouping");

            auto&              model     = gState->dashboard->session.graphModel;
            const UiGraphPort& innerPort = getGraph(group)->findBlockByUniqueName(uniqueNameOf("middleA"))->_inputPorts.front();
            model.renameExportedPort(*group, innerPort, group->inputPorts().front().portName, "renamed");
            const auto renamedLinkExists = [] { return std::ranges::any_of(rootGraph()->childEdges, [](const UiGraphEdge& edge) { return edge.edgeSourcePort->ownerBlock->blockName == "source" && edge.edgeDestinationPort->portName == "renamed"; }); };
            expect(gState->waitUntil(ctx, "the source links to the renamed port", [&] { return !model.requestSequence && renamedLinkExists(); })) << fatal;
            expectGraphRunningAndConnected(ctx, sink, "after renaming the port");
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("renaming reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerGroupingTest("a group changing its runner keeps its name, place, exports, links and data flow", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, reloadGrouping);
            CountingSink* sink = findCountingSink(uniqueNameOf("sink"));
            expect(sink != nullptr) << fatal;
            ImGui::notifications.clear();
            UiGraphBlock* group = groupAndWait(ctx, {uniqueNameOf("middleA"), uniqueNameOf("middleB")});
            expect(group != nullptr) << fatal;
            expect(gState->waitUntil(ctx, "the graph model follows", [] { return rootGraph()->childEdges.size() == 2UZ; })) << fatal;

            auto&      model   = gState->dashboard->session.graphModel;
            const auto groupOf = [] -> UiGraphBlock* {
                const auto found = std::ranges::find(rootGraph()->childBlocks, std::string("custom group"), [](const auto& child) { return child->blockName; });
                return found != rootGraph()->childBlocks.end() ? found->get() : nullptr;
            };
            group->setSetting("name", gr::pmt::Value(std::string("custom group")));
            expect(gState->waitUntil(ctx, "the group takes its custom name", [&] { return groupOf() != nullptr; })) << fatal;
            const UiGraphPort& linkedInput = getGraph(groupOf())->findBlockByUniqueName(uniqueNameOf("middleA"))->_inputPorts.front();
            model.renameExportedPort(*groupOf(), linkedInput, groupOf()->inputPorts().front().portName, "renamed");
            expect(gState->waitUntil(ctx, "the linked input is renamed", [&] { return !model.requestSequence && std::ranges::contains(groupOf()->inputPorts(), std::string("renamed"), &UiGraphPort::portName); })) << fatal;
            const UiGraphPort& unlinkedOutput = getGraph(groupOf())->findBlockByUniqueName(uniqueNameOf("middleA"))->_outputPorts.front();
            model.renameExportedPort(*groupOf(), unlinkedOutput, "", "tap");
            expect(gState->waitUntil(ctx, "an unlinked output is exported by hand", [&] { return !model.requestSequence && std::ranges::contains(groupOf()->outputPorts(), std::string("tap"), &UiGraphPort::portName); })) << fatal;

            groupOf()->storedXY         = UiGraphBlock::StoredXY{120.f, 80.f};
            const auto        exportsOf = [](const UiGraphBlock& g) { return std::pair{g.exportedInputPorts, g.exportedOutputPorts}; };
            const auto        before    = exportsOf(*groupOf());
            const auto        place     = groupOf()->storedXY;
            const std::string oldRunner(kSubgraphBlockTypenameAndDescriptions[static_cast<std::size_t>(ctx->Test->ArgVariant)].typeName);
            const std::string newRunner(kSubgraphBlockTypenameAndDescriptions[1UZ - static_cast<std::size_t>(ctx->Test->ArgVariant)].typeName);
            const auto        runnerOf = [](const UiGraphBlock& g) { return g.isGraph() ? std::string("gr::Graph") : g.blockTypeName; };
            model.changeRunner(*groupOf(), newRunner);
            expect(gState->waitUntil(ctx, "the group runs anew with its exports restored", [&] { return !model.requestSequence && !model.exportsToRestore && groupOf() != nullptr && runnerOf(*groupOf()) == newRunner && exportsOf(*groupOf()) == before; })) << fatal << std::format("from {} to {}", oldRunner, newRunner);
            const auto& placeAfter = groupOf()->storedXY;
            expect(placeAfter.has_value()) << fatal << "the new group has a place";
            expect(placeAfter->x == place->x && placeAfter->y == place->y) << std::format("the group keeps its place: ({}, {}) -> ({}, {})", place->x, place->y, placeAfter->x, placeAfter->y);
            expect(gState->waitUntil(ctx, "the group keeps its two outside links", [] { return rootGraph()->childEdges.size() == 2UZ; }));
            expectGraphRunningAndConnected(ctx, sink, std::format("after changing the runner to {}", newRunner));
            const auto errors = takeAllErrorNotifications();
            if (oldRunner == "gr::Graph") { // the pinned GR4 reports false message-port errors in the other direction
                expect(errors.empty()) << std::format("changing the runner reported errors: {}", errors);
            }
            gState->stopScheduler();
        });

        registerMessageTest("a loop region loaded from a flow-graph file carries data", [](ImGuiTestContext* ctx) {
            gState->reloadFromYamlString(R"(blocks:
  - id: gr::basic::SignalGenerator<float32>
    parameters:
      name: source
  - id: SUBGRAPH
    parameters:
      name: region
      compute_domain: host
    scheduler:
      id: gr::DeviceGroup
    graph:
      blocks:
        - id: gr::basic::Loop<float32>
          parameters:
            name: loop
            max_iterations: !!uint32 1
        - id: gr::testing::Copy<float32>
          parameters:
            name: body
      connections:
        - [loop, out, body, in]
        - [body, out, loop, next]
      exported_ports:
        - [loop, INPUT, in, in]
        - [loop, OUTPUT, result, result]
  - id: gr::testing::AtomicCountingSink<float32>
    parameters:
      name: sink
connections:
  - [source, 0, region, in]
  - [region, result, sink, 0]
dashboard: { sources: [], plots: [] }
)",
                "grouping_test");
            gState->waitForScheduler(ctx);
            gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
            CountingSink* sink = findCountingSink(uniqueNameOf("sink"));
            expect(sink != nullptr) << fatal;
            expectGraphRunningAndConnected(ctx, sink, "a loaded loop region");
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("loading the region reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerMessageTest("two blocks of one name in two groups are each found by the path of their group, a scheduler's own graph left out, and keep their own setting", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - id: SUBGRAPH
    parameters: { name: left }
    graph:
      blocks:
        - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: gen, amplitude: !!float32 1 } }
  - id: SUBGRAPH
    parameters: { name: right }
    scheduler: { id: "gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>" }
    graph:
      blocks:
        - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: gen, amplitude: !!float32 2 } }
connections: []
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            auto&      model     = gState->dashboard->session.graphModel;
            const auto genIn     = [&model](const char* group) { return model.findBlockByPath(BlockPath{group, "gen"}).block; };
            const auto amplitude = [](const UiGraphBlock* block) { return gr::getProperty<float>(block->blockSettings, "amplitude").value_or(-1.f); };
            expect(gState->waitUntil(ctx, "both blocks are known", [&] { return genIn("left") != nullptr && genIn("right") != nullptr; })) << fatal;
            expect(genIn("left") != genIn("right")) << fatal;
            expect(blockPathOf(*genIn("left")) == BlockPath{"left", "gen"} && blockPathOf(*genIn("right")) == BlockPath{"right", "gen"});
            expect(model.findBlockByPath(BlockPath{"gen"}).block == nullptr) << "no block named so in the top graph";
            genIn("left")->setSetting("amplitude", gr::pmt::Value(5.f));
            expect(gState->waitUntil(ctx, "the setting reaches its block", [&] {
                if (ImGui::GetFrameCount() % 30 == 0) {
                    model.send(gr::message::Command::Get, genIn("left")->blockUniqueName, gr::block::property::kSetting, {});
                    model.send(gr::message::Command::Get, genIn("right")->blockUniqueName, gr::block::property::kSetting, {});
                }
                return amplitude(genIn("left")) == 5.f;
            })) << fatal;
            expect(eq(amplitude(genIn("right")), 2.f)) << "the block of the same name in the other group keeps its own";
            gState->stopScheduler();
        });

        registerMessageTest("a chain grouped as a loop through the flow-graph file keeps its samples flowing, and removing the loop restores its links", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, reloadGrouping);
            ImGui::notifications.clear();
            auto& model = gState->dashboard->session.graphModel;
            model.requestAvailableBlocksTypesUpdate();
            expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::basic::Loop"); })) << fatal;
            const std::array<const UiGraphBlock*, 2> body{rootGraph()->findBlockByUniqueName(uniqueNameOf("middleA")), rootGraph()->findBlockByUniqueName(uniqueNameOf("middleB"))};
            const auto                               plan = regionPlanOf(body, RegionKind::Loop, model.knownBlockTypes);
            expect(plan.has_value()) << fatal << (plan ? std::string{} : plan.error());
            expect(eq(plan->headType, std::string("gr::basic::Loop<float32>")));
            expect(plan->source == BlockPort{"source", "out"});
            expect(plan->sinks == std::vector{BlockPort{"sink", "in"}});
            expect(plan->branches.size() == 1UZ && plan->branches.front().exit == BlockPort{"middleB", "out"}) << fatal;

            reloadEdited(ctx, [&plan](gr::property_map& flowGraph) { return withRegion(flowGraph, *plan); });
            const auto regionNow = [] { return std::ranges::find(rootGraph()->childBlocks, std::string("region"), [](const auto& child) { return child->blockName; }); };
            expect(regionNow() != rootGraph()->childBlocks.end() && regionHead(**regionNow()) != nullptr) << fatal << "the region holds a loop head";
            expect(eq((*regionNow())->childBlocks.size(), 3UZ)) << "the head and the two blocks";
            expectGraphRunningAndConnected(ctx, findCountingSink(uniqueNameOf("sink")), "after grouping as a loop");

            const auto removal = regionRemovalOf(**regionNow());
            expect(removal.has_value()) << fatal << (removal ? std::string{} : removal.error());
            reloadEdited(ctx, [&removal](gr::property_map& flowGraph) { return withoutRegion(flowGraph, *removal); });
            expect(regionNow() == rootGraph()->childBlocks.end()) << "the region is gone";
            for (const auto& [from, to] : {std::pair{"source", "middleA"}, std::pair{"middleA", "middleB"}, std::pair{"middleB", "sink"}}) {
                expect(findEdge(rootGraph(), uniqueNameOf(from), uniqueNameOf(to)) != nullptr) << std::format("{} links to {} again", from, to);
            }
            expectGraphRunningAndConnected(ctx, findCountingSink(uniqueNameOf("sink")), "after removing the loop");
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the edits reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerMessageTest("a loop's repeat count set while the graph runs takes effect on the values that follow", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - id: gr::basic::SignalGenerator<float32>
    parameters: { name: one, signal_type: Const, amplitude: 1 }
  - id: SUBGRAPH
    parameters: { name: halve, compute_domain: host }
    scheduler: { id: gr::DeviceGroup }
    graph:
      blocks:
        - id: gr::basic::Loop<float32>
          parameters: { name: loop, max_iterations: !!uint32 3 }
        - id: gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>
          parameters: { name: gain, value: 0.5 }
      connections:
        - [loop, out, gain, in]
        - [gain, out, loop, next]
      exported_ports:
        - [loop, INPUT, in, in]
        - [loop, OUTPUT, result, result]
  - id: opendigitizer::ImPlotSink<float32>
    parameters: { name: halved }
connections:
  - [one, out, halve, in]
  - [halve, result, halved, in]
dashboard: { sources: [], plots: [] }
)",
                    "repeat_count_test");
            });
            const auto newestHalved = [] -> double {
                const auto sink = charts::SinkRegistry::instance().findSink([](const auto& candidate) { return candidate.name() == "halved"; });
                if (sink == nullptr) {
                    return std::numeric_limits<double>::quiet_NaN();
                }
                const DataGuard guard = sink->dataGuard();
                return sink->sampleCount() == 0UZ ? std::numeric_limits<double>::quiet_NaN() : sink->samples().newest(1UZ).yAt(0UZ);
            };
            expect(gState->waitUntil(ctx, "1 halved three times arrives", [&] { return std::abs(newestHalved() - 0.125) < 1e-6; }));
            const UiGraphBlock* head = gState->dashboard->session.graphModel.recursiveFindBlockByName("loop").block;
            expect(head != nullptr) << fatal;
            gState->dashboard->session.graphModel.send(gr::message::Command::Set, head->blockUniqueName, gr::block::property::kSetting, {{"max_iterations", gr::Size_t{2U}}});
            expect(gState->waitUntil(ctx, "1 halved twice arrives once the repeat count is 2", [&] { return std::abs(newestHalved() - 0.25) < 1e-6; }));
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the setting reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerMessageTest("a case's constant selector keeps pace with a source that fills every free output slot", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - id: gr::testing::CountingSource<float32>
    parameters:
      name: source
  - id: gr::testing::Copy<float32>
    parameters:
      name: body
  - id: gr::testing::AtomicCountingSink<float32>
    parameters:
      name: sink
connections:
  - [source, 0, body, 0]
  - [body, 0, sink, 0]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            ImGui::notifications.clear();
            auto& model = gState->dashboard->session.graphModel;
            model.requestAvailableBlocksTypesUpdate();
            expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::basic::Case"); })) << fatal;
            const std::array chain{rootGraph()->findBlockByUniqueName(uniqueNameOf("body"))};
            const auto       plan = regionPlanOf(chain, RegionKind::Case, model.knownBlockTypes);
            expect(plan.has_value()) << fatal << (plan ? std::string{} : plan.error());
            reloadEdited(ctx, [&plan](gr::property_map& flowGraph) { return withRegion(flowGraph, *plan); });

            constexpr gr::Size_t kSamples = 200'000U; // a selector paced at SignalGenerator's default 1 kHz would take 200 s
            CountingSink*        sink     = findCountingSink(uniqueNameOf("sink"));
            expect(sink != nullptr) << fatal;
            expect(gState->waitUntil(ctx, "the sink counts the source's samples through the case", [sink] { return sampleCount(sink) >= kSamples; }));
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the grouping reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerMessageTest("grouping blocks whose signal a preview shows leaves the preview's hidden sink out of the region, so the edited file loads", [](ImGuiTestContext* ctx) {
            constexpr std::uint64_t kPreviewId = 4242U;
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - id: gr::testing::CountingSource<float32>
    parameters:
      name: source
  - id: gr::testing::Copy<float32>
    parameters:
      name: body
  - id: gr::testing::AtomicCountingSink<float32>
    parameters:
      name: sink
  - id: gr::testing::AtomicCountingSink<float32>
    parameters:
      name: sink preview
      ui_constraints: { hidden: true, graph_preview: !!uint64 4242 }
connections:
  - [source, 0, body, 0]
  - [body, 0, sink, 0]
  - [body, 0, sink preview, 0]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            ImGui::notifications.clear();
            auto& model = gState->dashboard->session.graphModel;
            model.issuedGraphPreviewIds.insert(kPreviewId);
            model.requestAvailableBlocksTypesUpdate();
            expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::basic::Case"); })) << fatal;
            const std::array chain{rootGraph()->findBlockByUniqueName(uniqueNameOf("body"))};
            const auto       plan = regionPlanOf(chain, RegionKind::Case, model.knownBlockTypes);
            expect(plan.has_value()) << fatal << (plan ? std::string{} : plan.error());
            expect(plan->sinks == std::vector{BlockPort{"sink", "in"}}) << "only the saved link moves to the region's result";
            reloadEdited(ctx, [&plan](gr::property_map& flowGraph) { return withRegion(flowGraph, *plan); });
            expectGraphRunningAndConnected(ctx, findCountingSink(uniqueNameOf("sink")), "after grouping with a preview open");
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the grouping reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerMessageTest("a case at a 1 kHz signal follows a changed selector within seconds, not once 65536 queued selector values have passed", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - id: gr::basic::SignalGenerator<float32>
    parameters:
      name: source
      sample_rate: 1000
  - id: gr::testing::Copy<float32>
    parameters:
      name: unlinked
  - id: gr::testing::Copy<float32>
    parameters:
      name: linked
  - id: gr::testing::AtomicCountingSink<float32>
    parameters:
      name: sink
connections:
  - [source, 0, unlinked, 0]
  - [source, 0, linked, 0]
  - [linked, 0, sink, 0]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            ImGui::notifications.clear();
            auto& model = gState->dashboard->session.graphModel;
            model.requestAvailableBlocksTypesUpdate();
            expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::basic::Case"); })) << fatal;
            const auto       blockNamed = [](const char* name) -> const UiGraphBlock* { return rootGraph()->findBlockByUniqueName(uniqueNameOf(name)); };
            const std::array chains{blockNamed("unlinked"), blockNamed("linked")};
            const auto       plan = regionPlanOf(chains, RegionKind::Case, model.knownBlockTypes);
            expect(plan.has_value()) << fatal << (plan ? std::string{} : plan.error());
            reloadEdited(ctx, [&plan](gr::property_map& flowGraph) { return withRegion(flowGraph, *plan); });
            auto& reloaded = gState->dashboard->session.graphModel; // the reload replaced the dashboard and its model
            expect(gState->waitUntil(ctx, "the case's selector is known", [&reloaded] { return reloaded.recursiveFindBlockByName("selector").block != nullptr; })) << fatal;
            const UiGraphBlock* selector = reloaded.recursiveFindBlockByName("selector").block;
            const UiGraphBlock* head     = regionHead(*selector->parentBlock);
            expect(head != nullptr) << fatal;
            const auto activeBranch = [&reloaded, head] {
                reloaded.send(gr::message::Command::Get, head->blockUniqueName, gr::block::property::kSetting, {});
                return gr::getProperty<gr::Size_t>(head->blockSettings, "active_branch").value_or(0U);
            };
            expect(gState->waitUntil(ctx, "branch 0 runs", [&] { return activeBranch() == 0U; })) << fatal;
            reloaded.send(gr::message::Command::Set, selector->blockUniqueName, gr::block::property::kSetting, {{"amplitude", 1.f}});
            const auto changed = std::chrono::steady_clock::now();
            expect(gState->waitUntil(ctx, "branch 1 runs", [&] { return activeBranch() == 1U; })) << fatal;
            const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - changed).count();
            expect(lt(seconds, 10.)) << "seconds from the selector's change to the case taking branch 1, 65 s with the selector's values queued in a 65536-value buffer";
            gState->stopScheduler();
        });

        registerMessageTest("chains grouped as a case put the chain linked outside on branch 0, so the samples keep flowing, and removing the case restores the links", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - id: gr::basic::SignalGenerator<float32>
    parameters:
      name: source
  - id: gr::testing::Copy<float32>
    parameters:
      name: unlinked
  - id: gr::testing::Copy<float32>
    parameters:
      name: first
  - id: gr::testing::Copy<float32>
    parameters:
      name: second
  - id: gr::testing::AtomicCountingSink<float32>
    parameters:
      name: sink
connections:
  - [source, 0, unlinked, 0]
  - [source, 0, first, 0]
  - [first, 0, second, 0]
  - [second, 0, sink, 0]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            ImGui::notifications.clear();
            auto& model = gState->dashboard->session.graphModel;
            model.requestAvailableBlocksTypesUpdate();
            expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::basic::Case"); })) << fatal;
            const auto       blockNamed = [](const char* name) -> const UiGraphBlock* { return rootGraph()->findBlockByUniqueName(uniqueNameOf(name)); };
            const std::array chains{blockNamed("unlinked"), blockNamed("second"), blockNamed("first")};
            auto             plan = regionPlanOf(chains, RegionKind::Case, model.knownBlockTypes);
            expect(plan.has_value()) << fatal << (plan ? std::string{} : plan.error());
            plan->regionName = "switch";
            expect(eq(plan->branches.size(), 2UZ)) << fatal;
            expect(plan->branches[0].exit == BlockPort{"second", "out"}) << "the chain linked outside is branch 0";
            expect(plan->branches[0].entries == std::vector{BlockPort{"first", "in"}});
            expect(plan->branches[1].exit == BlockPort{"unlinked", "out"}) << "a chain with one unlinked output hands back on it";

            reloadEdited(ctx, [&plan](gr::property_map& flowGraph) { return withRegion(flowGraph, *plan); });
            expectGraphRunningAndConnected(ctx, findCountingSink(uniqueNameOf("sink")), "after grouping as a case");

            const auto region = std::ranges::find(rootGraph()->childBlocks, std::string("switch"), [](const auto& child) { return child->blockName; });
            expect(region != rootGraph()->childBlocks.end()) << fatal;
            const auto removal = regionRemovalOf(**region);
            expect(removal.has_value()) << fatal << (removal ? std::string{} : removal.error());
            reloadEdited(ctx, [&removal](gr::property_map& flowGraph) { return withoutRegion(flowGraph, *removal); });
            for (const auto& [from, to] : {std::pair{"source", "unlinked"}, std::pair{"source", "first"}, std::pair{"first", "second"}, std::pair{"second", "sink"}}) {
                expect(findEdge(rootGraph(), uniqueNameOf(from), uniqueNameOf(to)) != nullptr) << std::format("{} links to {} again", from, to);
            }
            expect(!std::ranges::any_of(rootGraph()->childBlocks, [](const auto& child) { return child->blockTypeName == "gr::basic::SignalGenerator<uint32>"; })) << "the selector the grouping added goes with the case";
            expectGraphRunningAndConnected(ctx, findCountingSink(uniqueNameOf("sink")), "after removing the case");
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the edits reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerMessageTest("a chain grouped as lanes per context runs once per context its blocks store, each copy applying its context's values, and removing the lanes links each lane as before", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - id: gr::basic::ClockSource
    parameters: { name: clock, sample_rate: 1000, chunk_size: 20, n_samples_max: 0, do_zero_order_hold: true, repeat_period: !!uint64 400000000, tag_times: !!uint64 [10000000, 200000000], tag_values: !!str ["CMD/A", "CMD/B"] }
  - { id: gr::basic::SignalGenerator<float32>, parameters: { name: source, sample_rate: 1000, signal_type: Const, amplitude: 1 } }
  - id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>"
    parameters: { name: gain, value: 1 }
    ctx_parameters: [ { "gr:context": A, "gr:ctx_time": !!uint64 0, parameters: { value: 2 } }, { "gr:context": B, "gr:ctx_time": !!uint64 0, parameters: { value: 3 } } ]
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: sinkA } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: sinkB } }
connections:
  - [clock, out, source, clk]
  - [source, out, gain, in]
  - [gain, out, sinkA, in]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            ImGui::notifications.clear();
            auto& model = gState->dashboard->session.graphModel;
            model.requestAvailableBlocksTypesUpdate();
            expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::basic::Demux"); })) << fatal;
            const std::array chain{static_cast<const UiGraphBlock*>(findByName("gain"))};
            auto             plan = regionPlanOf(chain, RegionKind::PerContext, model.knownBlockTypes);
            expect(plan.has_value()) << fatal << (plan ? std::string{} : plan.error());
            plan->regionName           = "per beam";
            const auto asTheEditorDoes = [](auto edit) { // a stored context loses the block's name, as each edit of the editor's
                return [edit](gr::property_map& flowGraph) {
                    withDefaultContextValues(flowGraph, {});
                    return edit(flowGraph);
                };
            };
            reloadEdited(ctx, asTheEditorDoes([&plan](gr::property_map& flowGraph) {
                return withRegion(flowGraph, *plan).and_then([&flowGraph]() -> std::expected<void, std::string> { // the second lane linked outside too
                    auto                       links = flowGraph.value_or<gr::Tensor<gr::pmt::Value>>("connections", {});
                    gr::Tensor<gr::pmt::Value> link;
                    for (const char* field : {"per beam", "out\u00b7B", "sinkB", "in"}) {
                        link.push_back(gr::pmt::Value(std::string(field)));
                    }
                    links.push_back(gr::pmt::Value(std::move(link)));
                    flowGraph["connections"] = std::move(links);
                    return {};
                });
            }));

            expect(gState->waitUntil(ctx, "the lanes are known", [] { return findByName("per beam") != nullptr && branchesOf(*findByName("per beam")).size() == 2UZ && std::ranges::none_of(branchesOf(*findByName("per beam")), &std::vector<const UiGraphBlock*>::empty); })) << fatal << "a plain group whose Demux takes its input is a region";
            UiGraphBlock*       region = findByName("per beam");
            const UiGraphBlock& head   = *regionHead(*region);
            expect(regionKindOf(head) == RegionKind::PerContext && !region->isScheduler()) << "it runs with its parent graph";
            expect(std::ranges::equal(laneContextsOf(head), std::vector<std::string>{"A", "B"})) << "one lane per context the chain's blocks store";
            const auto namesOf   = [](const auto& blocks) { return blocks | std::views::transform(&UiGraphBlock::blockName) | std::ranges::to<std::vector<std::string>>(); };
            const auto laneNames = branchesOf(*region) | std::views::transform(namesOf) | std::ranges::to<std::vector>();
            expect(std::ranges::equal(laneNames, std::vector<std::vector<std::string>>{{"gain\u00b7A"}, {"gain\u00b7B"}})) << "each lane a copy named for its context";
            expect(std::ranges::equal(branchStacksOf(*region), std::vector<std::vector<std::size_t>>{{0UZ, 1UZ}})) << "alike lanes stack as tabs";
            for (const auto* sink : {"sinkA", "sinkB"}) {
                expect(findEdge(rootGraph(), region->blockUniqueName, uniqueNameOf(sink)) != nullptr) << std::format("{} takes its lane's result", sink);
            }

            const auto valueOf = [](const char* name) {
                UiGraphBlock* block = findByName(name);
                if (block == nullptr) {
                    return 0.f;
                }
                if (ImGui::GetFrameCount() % 10 == 0) {
                    block->ownerGraph->send(gr::message::Command::Get, block->blockUniqueName, gr::block::property::kSetting, {});
                    block->getActiveContext();
                }
                return gr::getProperty<float>(block->blockSettings, "value").value_or(0.f);
            };
            expect(gState->waitUntil(ctx, "each lane's copy applies its own context's value", [&] { return valueOf("gain\u00b7A") == 2.f && valueOf("gain\u00b7B") == 3.f; }));
            expect(gState->waitUntil(ctx, "each copy names its lane's context as the one it applies", [&] { return valueOf("gain\u00b7A") > 0.f && valueOf("gain\u00b7B") > 0.f && findByName("gain\u00b7A")->activeContext.context == "A" && findByName("gain\u00b7B")->activeContext.context == "B"; }));
            for (const char* name : {"gain\u00b7A", "gain\u00b7B"}) {
                findByName(name)->setSetting("value", gr::pmt::Value(5.f));
            }
            const auto storedValueOf = [](const char* name) {
                UiGraphBlock*     block   = findByName(name);
                const std::string context = block->activeContext.context;
                if (ImGui::GetFrameCount() % 10 == 0) {
                    block->getStoredSettings(context);
                }
                const auto stored = block->storedSettings.find(context);
                return stored == block->storedSettings.end() || !stored->second.settings ? 0.f : gr::getProperty<float>(*stored->second.settings, "value").value_or(0.f);
            };
            expect(gState->waitUntil(ctx, "each lane stores the edit in its own context", [&] { return storedValueOf("gain\u00b7A") == 5.f && storedValueOf("gain\u00b7B") == 5.f; }));
            reloadEdited(ctx, asTheEditorDoes([](gr::property_map&) -> std::expected<void, std::string> { return {}; }));
            expect(gState->waitUntil(ctx, "an edit on alike lanes outlives a rebuild, in each lane's context", [&] { return valueOf("gain\u00b7A") == 5.f && valueOf("gain\u00b7B") == 5.f; }));

            const auto removal = regionRemovalOf(*findByName("per beam"));
            expect(removal.has_value()) << fatal << (removal ? std::string{} : removal.error());
            reloadEdited(ctx, asTheEditorDoes([&removal](gr::property_map& flowGraph) { return withoutRegion(flowGraph, *removal); }));
            for (const auto& [from, to] : {std::pair{"source", "gain\u00b7A"}, std::pair{"source", "gain\u00b7B"}, std::pair{"gain\u00b7A", "sinkA"}, std::pair{"gain\u00b7B", "sinkB"}}) {
                expect(findEdge(rootGraph(), uniqueNameOf(from), uniqueNameOf(to)) != nullptr) << std::format("{} links to {}", from, to);
            }
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the edits reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerMessageTest("a chain linked by port index and ending in another sample type groups as lanes for the contexts its blocks saw live, each copy linked as the chain was", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - id: gr::basic::ClockSource
    parameters: { name: clock, sample_rate: 1000, chunk_size: 20, n_samples_max: 0, do_zero_order_hold: true, repeat_period: !!uint64 400000000, tag_times: !!uint64 [10000000, 200000000], tag_values: !!str ["CMD/P", "CMD/Q"] }
  - { id: gr::basic::SignalGenerator<float32>, parameters: { name: source, sample_rate: 1000, signal_type: Const, amplitude: 1 } }
  - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: gain, value: 2 } }
  - { id: "gr::blocks::math::Comparator<float32, uint8>", parameters: { name: above, high: 0.5 } }
  - { id: gr::testing::NullSink<uint8>, parameters: { name: flags } }
connections:
  - [clock, out, source, clk]
  - [source, out, gain, in]
  - [gain, 0, above, 0]
  - [above, out, flags, in]
dashboard: { sources: [], plots: [] }
)",
                    "indexed_lanes_test");
            });
            ImGui::notifications.clear();
            auto& model = gState->dashboard->session.graphModel;
            model.requestAvailableBlocksTypesUpdate();
            expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::basic::Demux"); })) << fatal;
            const auto seesBoth = [] { // as the editor asks its selection
                if (ImGui::GetFrameCount() % 10 == 0) {
                    findByName("gain")->getActiveContext();
                    findByName("above")->getActiveContext();
                }
                return std::ranges::contains(findByName("gain")->liveContextsSeen, std::string("P")) && std::ranges::contains(findByName("above")->liveContextsSeen, std::string("Q"));
            };
            expect(gState->waitUntil(ctx, "the chain has seen both contexts of the alternating beam", seesBoth)) << fatal;
            const std::array chain{static_cast<const UiGraphBlock*>(findByName("gain")), static_cast<const UiGraphBlock*>(findByName("above"))};
            auto             plan = regionPlanOf(chain, RegionKind::PerContext, model.knownBlockTypes);
            expect(plan.has_value()) << fatal << (plan ? std::string{} : plan.error());
            plan->regionName = "per beam";
            reloadEdited(ctx, [&plan](gr::property_map& flowGraph) { return withRegion(flowGraph, *plan); });

            expect(gState->waitUntil(ctx, "the lanes are known", [] { return findByName("per beam") != nullptr && branchesOf(*findByName("per beam")).size() == 2UZ && std::ranges::none_of(branchesOf(*findByName("per beam")), &std::vector<const UiGraphBlock*>::empty); })) << fatal;
            const UiGraphBlock* region    = findByName("per beam");
            const auto          namesOf   = [](const auto& blocks) { return blocks | std::views::transform(&UiGraphBlock::blockName) | std::ranges::to<std::vector<std::string>>(); };
            const auto          laneNames = branchesOf(*region) | std::views::transform(namesOf) | std::ranges::to<std::vector>();
            expect(std::ranges::equal(laneNames, std::vector<std::vector<std::string>>{{"gain\u00b7P", "above\u00b7P"}, {"gain\u00b7Q", "above\u00b7Q"}})) << "each lane a copy of the whole chain";
            expect(std::ranges::equal(laneContextsOf(*regionHead(*region)), std::vector<std::string>{"P", "Q"})) << "the blocks store no context: the contexts they saw live";
            for (const char* context : {"P", "Q"}) {
                expect(findEdge(region, uniqueNameOf(std::format("gain\u00b7{}", context)), uniqueNameOf(std::format("above\u00b7{}", context))) != nullptr) << std::format("lane {} keeps the link given by port index", context);
            }
            expect(uniqueNameOf("gain\u00b7P") != uniqueNameOf("gain\u00b7Q")) << "each copy has a unique name of its own";
            expect(findEdge(rootGraph(), region->blockUniqueName, uniqueNameOf("flags")) != nullptr) << "lane P's result of the other type takes the chain's outside link";
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the edits reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerMessageTest("a lane added to lanes per context copies the shown lane and its values for the next unused context, removing a lane takes its context and blocks along, renaming a lane renames its context, blocks and result, and a block moved in starts the shown lane and is renamed along", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - { id: gr::basic::SignalGenerator<float32>, parameters: { name: source, sample_rate: 1000, signal_type: Const, amplitude: 1 } }
  - id: SUBGRAPH
    parameters: { name: lanes }
    graph:
      blocks:
        - { id: "gr::basic::Demux<float32, 0, gr::basic::Routing::context>", parameters: { name: demux, contexts: !!str [A, B] } }
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: "gain·A", value: 2 } }
        - { id: gr::testing::Copy<float32>, parameters: { name: "copy·A" } }
        - id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>"
          parameters: { name: "gain·B", value: 3 }
          ctx_parameters: [ { "gr:context": B, "gr:ctx_time": !!uint64 0, parameters: { value: 4 } } ]
        - { id: gr::testing::Copy<float32>, parameters: { name: "copy·B" } }
      connections:
        - [demux, "out#0", "gain·A", in]
        - ["gain·A", out, "copy·A", in]
        - [demux, "out#1", "gain·B", in]
        - ["gain·B", out, "copy·B", in]
      exported_ports:
        - [demux, INPUT, in, in]
        - ["copy·A", OUTPUT, out, "out·A"]
        - ["copy·B", OUTPUT, out, "out·B"]
        - [demux, OUTPUT, unmatched, unmatched]
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: sink } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: unclaimed } }
  - id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>"
    parameters: { name: trim, value: 1 }
    ctx_parameters: [ { "gr:context": E, "gr:ctx_time": !!uint64 0, parameters: { value: 9 } } ]
connections:
  - [source, out, lanes, in]
  - [lanes, "out·B", sink, in]
  - [lanes, unmatched, unclaimed, in]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            ImGui::notifications.clear();
            const auto namesOf    = [](const auto& blocks) { return blocks | std::views::transform(&UiGraphBlock::blockName) | std::ranges::to<std::vector<std::string>>(); };
            const auto lanes      = [&namesOf] { return branchesOf(*findByName("lanes")) | std::views::transform(namesOf) | std::ranges::to<std::vector>(); };
            const auto lanesKnown = [](std::size_t count) {
                return [count] {
                    const UiGraphBlock* region = findByName("lanes");
                    return region != nullptr && branchesOf(*region).size() == count && std::ranges::none_of(branchesOf(*region), [](const auto& lane) { return lane.size() != 2UZ; });
                };
            };
            expect(gState->waitUntil(ctx, "the two lanes are known", lanesKnown(2UZ))) << fatal;
            const auto added = laneAddedOf(*findByName("lanes"), 1UZ);
            expect(added.has_value()) << fatal << (added ? std::string{} : added.error());
            expect(eq(added->context, std::string("C"))) << "the first letter no lane names";
            reloadEdited(ctx, [&added](gr::property_map& flowGraph) { return withLaneAdded(flowGraph, *added); });
            expect(gState->waitUntil(ctx, "the three lanes are known", lanesKnown(3UZ))) << fatal;
            expect(std::ranges::equal(laneContextsOf(*regionHead(*findByName("lanes"))), std::vector<std::string>{"A", "B", "C"}));
            expect(std::ranges::equal(lanes(), std::vector<std::vector<std::string>>{{"gain\u00b7A", "copy\u00b7A"}, {"gain\u00b7B", "copy\u00b7B"}, {"gain\u00b7C", "copy\u00b7C"}})) << "a copy of lane B, named for C";
            expect(gr::getProperty<float>(findByName("gain\u00b7C")->blockSettings, "value").value_or(0.f) == 3.f) << "with lane B's values";
            expect(std::ranges::contains(findByName("lanes")->_outputPorts, std::string("out\u00b7C"), &UiGraphPort::portName)) << "its result a port of the region, as each lane's";
            const auto storesContext = [](const char* block, const char* context) {
                return [block, context] {
                    UiGraphBlock* found = findByName(block);
                    if (found != nullptr && ImGui::GetFrameCount() % 30 == 0) {
                        found->refreshContexts();
                    }
                    return found != nullptr && std::ranges::contains(found->contexts, std::string(context), &UiGraphBlock::ContextTime::context);
                };
            };
            expect(gState->waitUntil(ctx, "the copy stores lane B's values for its own context", storesContext("gain\u00b7C", "C")));

            const auto removed = branchRemovalOf(*findByName("lanes"), 0UZ);
            expect(removed.has_value()) << fatal << (removed ? std::string{} : removed.error());
            reloadEdited(ctx, [&removed](gr::property_map& flowGraph) { return withRegionEdited(flowGraph, *removed); });
            expect(gState->waitUntil(ctx, "two lanes are known again", lanesKnown(2UZ))) << fatal;
            expect(std::ranges::equal(laneContextsOf(*regionHead(*findByName("lanes"))), std::vector<std::string>{"B", "C"})) << "lane A's context goes";
            expect(std::ranges::equal(lanes(), std::vector<std::vector<std::string>>{{"gain\u00b7B", "copy\u00b7B"}, {"gain\u00b7C", "copy\u00b7C"}})) << "with its blocks, the later lanes moving up";
            expect(findEdge(rootGraph(), findByName("lanes")->blockUniqueName, uniqueNameOf("unclaimed")) != nullptr) << "the Demux's unmatched samples, linked outside, keep their link through the edit";
            expect(findEdge(rootGraph(), findByName("lanes")->blockUniqueName, uniqueNameOf("sink")) != nullptr) << "lane B keeps its outside link";

            expect(!laneRenamedOf(*findByName("lanes"), 0UZ, "C").has_value()) << "a lane cannot take another lane's context";
            UiGraphBlock&              demux       = *gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(regionHead(*findByName("lanes"))->blockUniqueName).block;
            const gr::property_map     twoContexts = demux.blockSettings;
            gr::Tensor<gr::pmt::Value> threeContexts;
            for (const char* context : {"B", "C", "X"}) {
                threeContexts.push_back(gr::pmt::Value(std::string(context)));
            }
            demux.blockSettings.insert_or_assign("contexts", std::move(threeContexts));
            expect(eq(laneRenamedOf(*findByName("lanes"), 2UZ, "Y").error_or(std::string("renamed")), std::string("'lanes' has no lane 2."))) << "a context the Demux was given without a lane, e.g. set in its settings";
            demux.blockSettings = twoContexts;
            const auto toD      = laneRenamedOf(*findByName("lanes"), 1UZ, "D");
            const auto toE      = laneRenamedOf(*findByName("lanes"), 0UZ, "E");
            expect(toD.has_value() && toE.has_value()) << fatal;
            reloadEdited(ctx, [&](gr::property_map& flowGraph) { return withLaneRenamed(flowGraph, *toD).and_then([&] { return withLaneRenamed(flowGraph, *toE); }); });
            expect(gState->waitUntil(ctx, "the renamed lanes are known", [&] { return lanesKnown(2UZ)() && findByName("gain\u00b7E") != nullptr; })) << fatal;
            expect(std::ranges::equal(laneContextsOf(*regionHead(*findByName("lanes"))), std::vector<std::string>{"E", "D"})) << "each lane runs its new context";
            expect(std::ranges::equal(lanes(), std::vector<std::vector<std::string>>{{"gain\u00b7E", "copy\u00b7E"}, {"gain\u00b7D", "copy\u00b7D"}})) << "its blocks named for it";
            expect(std::ranges::contains(findByName("lanes")->_outputPorts, std::string("out\u00b7E"), &UiGraphPort::portName)) << "its result renamed";
            expect(findEdge(rootGraph(), findByName("lanes")->blockUniqueName, uniqueNameOf("sink")) != nullptr) << "and still linked outside";
            expect(gState->waitUntil(ctx, "a renamed lane's block stores its values for its new context", storesContext("gain\u00b7E", "E")));

            const UiGraphBlock* region    = findByName("lanes");
            const auto          laneStart = std::ranges::find_if(region->childEdges, [region](const UiGraphEdge& edge) { return edge.edgeSourcePort != nullptr && edge.edgeSourcePort->ownerBlock == regionHead(*region) && edge.edgeSourcePort->portName == "out#0"; });
            expect(laneStart != region->childEdges.end()) << fatal;
            const auto moveIn = regionMoveInOf(*findByName("trim"), *laneStart->edgeSourcePort, *laneStart->edgeDestinationPort, 0.f, 0.f);
            expect(moveIn.has_value()) << fatal << (moveIn ? std::string{} : moveIn.error());
            reloadEdited(ctx, [&moveIn](gr::property_map& flowGraph) { return withRegionEdited(flowGraph, *moveIn); });
            expect(gState->waitUntil(ctx, "the moved block starts lane E", [&] { return findByName("lanes") != nullptr && !branchesOf(*findByName("lanes")).empty() && branchesOf(*findByName("lanes")).front().size() == 3UZ; })) << fatal;
            expect(std::ranges::equal(lanes(), std::vector<std::vector<std::string>>{{"trim", "gain\u00b7E", "copy\u00b7E"}, {"gain\u00b7D", "copy\u00b7D"}})) << "between the Demux and the lane's first block";
            const auto toF = laneRenamedOf(*findByName("lanes"), 0UZ, "F");
            expect(toF.has_value()) << fatal << (toF ? std::string{} : toF.error());
            reloadEdited(ctx, [&toF](gr::property_map& flowGraph) { return withLaneRenamed(flowGraph, *toF); });
            expect(gState->waitUntil(ctx, "the lane runs F", [] { return findByName("gain\u00b7F") != nullptr; })) << fatal;
            expect(findByName("trim") != nullptr) << "a block without the lane's suffix keeps its name";
            expect(gState->waitUntil(ctx, "and stores its values for the lane's new context", storesContext("trim", "F")));
            expect(gr::lifecycle::isActive(gState->dashboard->session.state()) && !hasInvalidEdges()) << "the graph runs with every link resolved; without context tags no lane takes samples";
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the edits reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerMessageTest("a lane copied or renamed onto a context its blocks already store keeps one version of it, the lane's own values", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - { id: gr::basic::SignalGenerator<float32>, parameters: { name: source, sample_rate: 1000, signal_type: Const, amplitude: 1 } }
  - id: SUBGRAPH
    parameters: { name: lanes }
    graph:
      blocks:
        - { id: "gr::basic::Demux<float32, 0, gr::basic::Routing::context>", parameters: { name: demux, contexts: !!str [A, B] } }
        - id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>"
          parameters: { name: "gain·A", value: 1 }
          ctx_parameters: [ { "gr:context": A, "gr:ctx_time": !!uint64 0, parameters: { value: 5 } }, { "gr:context": B, "gr:ctx_time": !!uint64 0, parameters: { value: 6 } } ]
        - id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>"
          parameters: { name: "gain·B", value: 1 }
          ctx_parameters: [ { "gr:context": A, "gr:ctx_time": !!uint64 0, parameters: { value: 7 } }, { "gr:context": B, "gr:ctx_time": !!uint64 0, parameters: { value: 8 } } ]
      connections:
        - [demux, "out#0", "gain·A", in]
        - [demux, "out#1", "gain·B", in]
      exported_ports:
        - [demux, INPUT, in, in]
        - ["gain·A", OUTPUT, out, "out·A"]
        - ["gain·B", OUTPUT, out, "out·B"]
connections:
  - [source, out, lanes, in]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            ImGui::notifications.clear();
            const auto laneCount     = [](std::size_t count) { return [count] { return findByName("lanes") != nullptr && branchesOf(*findByName("lanes")).size() == count && std::ranges::none_of(branchesOf(*findByName("lanes")), &std::vector<const UiGraphBlock*>::empty); }; };
            const auto storedValueOf = [](const char* block, const char* context) {
                return [block, context] {
                    UiGraphBlock* found = findByName(block);
                    if (found == nullptr) {
                        return 0.f;
                    }
                    if (ImGui::GetFrameCount() % 30 == 0) {
                        found->getStoredSettings(context);
                    }
                    const auto stored = found->storedSettings.find(context);
                    return stored == found->storedSettings.end() || !stored->second.settings ? 0.f : gr::getProperty<float>(*stored->second.settings, "value").value_or(0.f);
                };
            };
            const auto removeLane = [&](std::size_t lane, std::size_t remaining) {
                const auto removed = branchRemovalOf(*findByName("lanes"), lane);
                expect(removed.has_value()) << fatal << (removed ? std::string{} : removed.error());
                reloadEdited(ctx, [&removed](gr::property_map& flowGraph) { return withRegionEdited(flowGraph, *removed); });
                expect(gState->waitUntil(ctx, "a lane fewer", laneCount(remaining))) << fatal;
            };
            const auto renameLane = [&](std::size_t lane, const char* context, const char* renamedBlock) {
                const auto renamed = laneRenamedOf(*findByName("lanes"), lane, context);
                expect(renamed.has_value()) << fatal << (renamed ? std::string{} : renamed.error());
                reloadEdited(ctx, [&renamed](gr::property_map& flowGraph) { return withLaneRenamed(flowGraph, *renamed); });
                expect(gState->waitUntil(ctx, "the renamed lane", [renamedBlock] { return findByName(renamedBlock) != nullptr; })) << fatal;
            };
            expect(gState->waitUntil(ctx, "the two lanes are known", laneCount(2UZ))) << fatal;

            removeLane(1UZ, 1UZ);
            const auto added = laneAddedOf(*findByName("lanes"), 0UZ);
            expect(added.has_value() && added->context == "B") << fatal << "the first letter no lane names";
            reloadEdited(ctx, [&added](gr::property_map& flowGraph) { return withLaneAdded(flowGraph, *added); });
            expect(gState->waitUntil(ctx, "lane B is back, a copy of lane A", laneCount(2UZ))) << fatal;
            expect(gState->waitUntil(ctx, "the copy stores lane A's value for B, not the B its original kept", [&] { return storedValueOf("gain\u00b7B", "B")() == 5.f; }));

            renameLane(0UZ, "C", "gain\u00b7C");
            expect(gState->waitUntil(ctx, "a renamed lane stores its value for its new context", [&] { return storedValueOf("gain\u00b7C", "C")() == 5.f; }));
            removeLane(1UZ, 1UZ);
            renameLane(0UZ, "B", "gain\u00b7B");
            expect(gState->waitUntil(ctx, "renamed onto a context it already stored, it keeps its lane's value", [&] { return storedValueOf("gain\u00b7B", "B")() == 5.f; }));
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the edits reported errors: {}", errors);
            gState->stopScheduler();
        });

        static constexpr std::string_view kRegionsBesideBlocks    = R"(blocks:
  - id: gr::basic::SignalGenerator<float32>
    parameters: { name: source, signal_type: Const, amplitude: 1, sample_rate: 1000 }
  - id: SUBGRAPH
    parameters: { name: repeat, compute_domain: host }
    scheduler: { id: gr::DeviceGroup }
    graph:
      blocks:
        - { id: gr::basic::Loop<float32>, parameters: { name: loop, max_iterations: !!uint32 2 } }
        - { id: gr::testing::Copy<float32>, parameters: { name: a } }
        - { id: gr::testing::Copy<float32>, parameters: { name: b } }
      connections:
        - [loop, out, a, in]
        - [a, out, b, in]
        - [b, out, loop, next]
      exported_ports:
        - [loop, INPUT, in, in]
        - [loop, OUTPUT, result, result]
  - id: SUBGRAPH
    parameters: { name: choose, compute_domain: host }
    scheduler: { id: gr::DeviceGroup }
    graph:
      blocks:
        - { id: gr::basic::Case<float32>, parameters: { name: case, out: !!uint32 2 } }
        - { id: gr::basic::SignalGenerator<uint32>, parameters: { name: selector, signal_type: Const, amplitude: 0.5, offset: 0.5, sample_rate: 1e9 } }
        - { id: gr::testing::Copy<float32>, parameters: { name: x0 } }
        - { id: gr::testing::Copy<float32>, parameters: { name: x1 } }
      connections:
        - [selector, out, case, select]
        - [case, "out#0", x0, in]
        - [x0, out, case, "next#0"]
        - [case, "out#1", x1, in]
        - [x1, out, case, "next#1"]
      exported_ports:
        - [case, INPUT, in, in]
        - [case, OUTPUT, result, result]
  - { id: gr::testing::Copy<float32>, parameters: { name: tap } }
  - { id: gr::testing::Copy<float32>, parameters: { name: spare } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: sink } }
connections:
  - [source, 0, repeat, in]
  - [repeat, result, choose, in]
  - [choose, result, sink, 0]
  - [source, 0, spare, 0]
dashboard: { sources: [], plots: [] }
)";
        static constexpr auto             loadRegionsBesideBlocks = [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] { gState->reloadFromYamlString(std::string(kRegionsBesideBlocks), "grouping_test"); });
            ImGui::notifications.clear();
        };
        static constexpr auto blockNamed = [](std::string_view name) -> UiGraphBlock& {
            UiGraphBlock* block = findByName(name);
            expect(block != nullptr) << fatal << std::format("expected a block named {}", name);
            return *block;
        };
        static constexpr auto portOf = [](std::string_view block, std::string_view port) -> UiGraphPort& {
            UiGraphBlock& owner = blockNamed(block);
            for (auto* ports : {&owner._inputPorts, &owner._outputPorts}) {
                if (const auto found = std::ranges::find(*ports, port, &UiGraphPort::portName); found != ports->end()) {
                    return *found;
                }
            }
            expect(false) << fatal << std::format("expected {} to have a port {}", block, port);
            std::unreachable();
        };
        static constexpr auto edited = [](ImGuiTestContext* ctx, const std::expected<RegionEdit, std::string>& edit, std::string_view stage) {
            expect(edit.has_value()) << fatal << stage << ": " << (edit ? std::string{} : edit.error());
            reloadEdited(ctx, [&edit](gr::property_map& flowGraph) { return withRegionEdited(flowGraph, *edit); });
            expectGraphRunningAndConnected(ctx, findCountingSink(uniqueNameOf("sink")), stage);
        };
        static constexpr auto isLinkedIn = [](std::string_view graph, std::string_view from, std::string_view to) { return findEdge(&blockNamed(graph), uniqueNameOf(from), uniqueNameOf(to)) != nullptr; };

        registerMessageTest("a case's branches with the same blocks and links stack whatever their names and settings, and an edit there reaches the same block of each until unstacked", [](ImGuiTestContext* ctx) {
            static constexpr std::string_view kStackedCase = R"(blocks:
  - { id: gr::basic::SignalGenerator<float32>, parameters: { name: source, signal_type: Const, amplitude: 1, sample_rate: 1000 } }
  - id: SUBGRAPH
    parameters: { name: choose, compute_domain: host }
    scheduler: { id: gr::DeviceGroup }
    graph:
      blocks:
        - { id: gr::basic::Case<float32>, parameters: { name: case, out: !!uint32 6 } }
        - { id: gr::basic::SignalGenerator<uint32>, parameters: { name: selector, signal_type: Const, amplitude: 0, sample_rate: 1e9 } }
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: g0, value: 2 } }
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: g1, value: 2 } }
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: g2, value: 3 } }
        - { id: gr::testing::Copy<float32>, parameters: { name: h0 } }
        - { id: gr::testing::Copy<float32>, parameters: { name: h1 } }
        - { id: gr::testing::Copy<float32>, parameters: { name: h2 } }
        - { id: gr::testing::Copy<float32>, parameters: { name: c3 } }
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: g3, value: 2 } }
        - { id: gr::testing::Copy<float32>, parameters: { name: c4 } }
        - { id: gr::testing::Copy<float32>, parameters: { name: c5 } }
      connections:
        - [selector, out, case, select]
        - [case, "out#0", g0, in]
        - [g0, out, h0, in]
        - [h0, out, case, "next#0"]
        - [case, "out#1", g1, in]
        - [g1, out, h1, in]
        - [h1, out, case, "next#1"]
        - [case, "out#2", g2, in]
        - [g2, out, h2, in]
        - [h2, out, case, "next#2"]
        - [case, "out#3", c3, in]
        - [c3, out, g3, in]
        - [g3, out, case, "next#3"]
        - [case, "out#4", c4, in]
        - [c4, out, case, "next#4"]
        - [case, "out#5", c5, in]
        - [c5, out, case, "next#5"]
      exported_ports:
        - [case, INPUT, in, in]
        - [case, OUTPUT, result, result]
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: sink } }
connections:
  - [source, 0, choose, in]
  - [choose, result, sink, 0]
dashboard: { sources: [], plots: [] }
)";
            reloadAndWait(ctx, [] { gState->reloadFromYamlString(std::string(kStackedCase), "stacked_case"); });
            ImGui::notifications.clear();
            UiGraphBlock* region = findByName("choose");
            expect(region != nullptr) << fatal;
            const bool stackedAsWritten = branchStacksOf(*region) == std::vector<std::vector<std::size_t>>{{0UZ, 1UZ, 2UZ}, {3UZ}, {4UZ}, {5UZ}};
            expect(stackedAsWritten) << "branches 0 to 2 run a MultiplyConst before a Copy each, branch 3 a Copy before it, and the pass-through branches 4 and 5 stay in view";
            const std::vector<std::size_t> alike{0UZ, 1UZ, 2UZ};
            expect(shownBranchOf(*region, alike) == 0UZ) << "the selector's constant branch 0 is the tab shown";
            auto shownFlag = gr::getProperty<gr::property_map>(findByName("g2")->blockSettings, "ui_constraints").value_or(gr::property_map{});
            shownFlag.insert_or_assign(std::pmr::string(kShownTabUiConstraintsKey), true);
            findByName("g2")->blockSettings.insert_or_assign(std::pmr::string("ui_constraints"), shownFlag);
            expect(shownBranchOf(*region, alike) == 2UZ) << "until branch 2's tab is chosen";
            expect(shownBranchOf(*region, std::vector{4UZ, 5UZ}) == 4UZ) << "a stack without the selector's branch and without a chosen tab shows its lowest";
            shownFlag.insert_or_assign(std::pmr::string(kShownTabUiConstraintsKey), false);
            findByName("g2")->blockSettings.insert_or_assign(std::pmr::string("ui_constraints"), shownFlag);
            const auto namesOf   = [](const std::vector<UiGraphBlock*>& blocks) { return blocks | std::views::transform(&UiGraphBlock::blockName) | std::ranges::to<std::vector>(); };
            const bool twinsOfG1 = namesOf(stackTwinsOf(*findByName("g1"))) == std::vector<std::string>{"g0", "g2"};
            expect(twinsOfG1) << "an edit on g1 reaches g0 and g2";
            expect(stackTwinsOf(*findByName("g3")).empty() && stackTwinsOf(*findByName("c3")).empty()) << "a branch alike to no other has no twins";
            auto constraints = gr::getProperty<gr::property_map>(region->blockSettings, "ui_constraints").value_or(gr::property_map{});
            constraints.insert_or_assign(std::pmr::string(kUnstackedUiConstraintsKey), true);
            region->blockSettings.insert_or_assign(std::pmr::string("ui_constraints"), constraints);
            expect(stackTwinsOf(*findByName("g1")).empty()) << "unstacked, each branch is edited alone";
            const auto removalOfG1 = regionMemberRemovalOf(*findByName("g1"));
            expect(removalOfG1.has_value()) << fatal;
            expect(mirroredInStack(*region, *removalOfG1).removedMembers.size() == 1UZ) << "and its removal reaches only it";
            constraints.insert_or_assign(std::pmr::string(kUnstackedUiConstraintsKey), false);
            region->blockSettings.insert_or_assign(std::pmr::string("ui_constraints"), constraints);
            const RegionEdit mirrored     = mirroredInStack(*region, *removalOfG1);
            const bool       removesTwins = std::ranges::is_permutation(mirrored.removedMembers, std::vector<std::string>{"g0", "g1", "g2"});
            expect(removesTwins) << "stacked, removing g1 removes g0 and g2 too";
            const auto moveOutOfG1 = regionMoveOutOf(*findByName("g1"), 0.f, 0.f);
            expect(moveOutOfG1.has_value() && mirroredInStack(*region, *moveOutOfG1).moved.size() == 1UZ && mirroredInStack(*region, *moveOutOfG1).links.size() == 1UZ) << "moving g1 out changes only its own branch";
            edited(ctx, mirrored, "after removing a stacked branch's block");
            for (const std::size_t branch : {0UZ, 1UZ, 2UZ}) {
                const std::string out = std::format("out#{}", branch);
                const std::string to  = std::format("h{}", branch);
                expect(std::ranges::any_of(findByName("choose")->childEdges, [&](const UiGraphEdge& edge) { return edge.edgeSourcePort != nullptr && edge.edgeSourcePort->portName == out && edge.edgeDestinationPort != nullptr && edge.edgeDestinationPort->ownerBlock->blockName == to; })) << std::format("branch {}'s head output feeds {} directly", branch, to);
            }
            expect(findByName("g0") == nullptr && findByName("g2") == nullptr && findByName("g3") != nullptr) << "g0 and g2 went with g1, g3 stays";
            gState->stopScheduler();
        });

        registerMessageTest("portsOf reads Convert<float32, int16> as taking float32 and giving int16 and answers for every registered type, and Convert is the converter suggested first, ahead of ScalingConvert and of any block outside the converters", [](ImGuiTestContext* ctx) {
            loadRegionsBesideBlocks(ctx);
            const auto& model = gState->dashboard->session.graphModel;
            expect(gState->waitUntil(ctx, "the block types are known", [&model] { return !model.knownBlockTypes.empty(); })) << fatal;
            const gr::BlockRegistry& registry = gState->dashboard->blockRegistry;
            for (const auto& [from, to] : {std::pair{"float32", "int16"}, std::pair{"uint8", "float32"}}) {
                const auto converters = convertersOf(registry, model.knownBlockTypes, from, to);
                expect(converters.size() == 2UZ) << fatal << std::format("{} to {}: Convert and ScalingConvert, not SignalGenerator with its uint8 clk input", from, to);
                expect(withoutTemplateArguments(converters[0]) == "gr::blocks::type::converter::Convert" && withoutTemplateArguments(converters[1]) == "gr::blocks::type::converter::ScalingConvert") << converters[0];
                const auto ports = portsOf(registry, converters[0]);
                expect(ports.has_value()) << fatal;
                expect(ports->inputs.size() == 1UZ && ports->outputs.size() == 1UZ) << fatal;
                expect(ports->inputs.front().type == from && ports->outputs.front().type == to) << std::format("takes {} and gives {}", ports->inputs.front().type, ports->outputs.front().type);
            }
            expect(convertersOf(registry, model.knownBlockTypes, "float32", "gr::Message").empty()) << "nothing converts samples into messages";
            for (const auto& [baseType, parametrizations] : model.knownBlockTypes) { // a type that aborts as it is made would end the test here
                for (const std::string& parametrization : parametrizations) {
                    if (!isChartTypeName(baseType) && !isPlotSinkTypeName(baseType)) { // they register as they are made
                        std::ignore = portsOf(registry, baseType + parametrization);
                    }
                }
            }
            gState->stopScheduler();
        });

        registerMessageTest("a replacement keeps the settings the user gave that the new type also has, other than its defaults, and never the name", [](ImGuiTestContext* ctx) {
            loadRegionsBesideBlocks(ctx);
            const gr::BlockRegistry& registry = gState->dashboard->blockRegistry;
            UiGraphModel             model;
            const gr::property_map   data{{std::pmr::string(gr::serialization_fields::kBlockUniqueName), "scale#1"}, {"name", "scale"}, {"type_name", "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>"}};
            auto                     block = model.makeGraphBlock(&model.rootBlock, data, "scheduler#1", "parentGraph#1");
            block->blockSettings           = gr::property_map{{"value", 0.5f}, {"name", "scale"}, {"stride", gr::Size_t{0U}}};
            for (const char* key : {"value", "name", "stride"}) {
                block->blockSettingsMetaInformation.insert_or_assign(key, UiGraphBlock::SettingsMetaInformation{});
            }
            const auto toAdder = settingsKeptOf(registry, *block, "gr::blocks::math::AddConst<float32, std::plus<float32>>");
            expect(toAdder.has_value()) << fatal;
            expect(gr::getProperty<float>(*toAdder, "value").value_or(0.f) == .5f && !toAdder->contains("name")) << "an adder takes the value, not the name";
            expect(!toAdder->contains("stride")) << "nor the stride it has by default";
            const auto toCopy = settingsKeptOf(registry, *block, "gr::testing::Copy<float32>");
            expect(toCopy.has_value() && toCopy->empty()) << "a copy has no value";
            expect(!settingsKeptOf(registry, *block, "gr::testing::NoSuchBlock<float32>").has_value()) << "a type the registry cannot make keeps nothing";
            gState->stopScheduler();
        });

        registerMessageTest("a link drawn at a region's block is refused, with the reason, where it cannot run", [](ImGuiTestContext* ctx) {
            loadRegionsBesideBlocks(ctx);
            struct Row {
                const char*                     source[2];
                const char*                     sink[2];
                std::optional<std::string_view> reasonPart;
            };
            for (const Row& row : {
                     Row{{"loop", "out"}, {"b", "in"}, std::nullopt},
                     Row{{"loop", "out"}, {"tap", "in"}, "links only inside its region"},
                     Row{{"a", "out"}, {"x0", "in"}, "are in two regions"},
                     Row{{"b", "out"}, {"loop", "in"}, "links only outside its region"},
                     Row{{"loop", "result"}, {"a", "in"}, "links only outside its region"},
                     Row{{"case", "out#0"}, {"case", "next#1"}, "cannot feed itself"},
                     Row{{"b", "out"}, {"tap", "in"}, std::nullopt},
                     Row{{"source", "out"}, {"tap", "in"}, std::nullopt},
                 }) {
                const auto refusal = regionLinkRefusal(portOf(row.source[0], row.source[1]), portOf(row.sink[0], row.sink[1]));
                expect(refusal.has_value() == row.reasonPart.has_value() && (!refusal || refusal->contains(*row.reasonPart))) << std::format("{} {} -> {} {}: {}", row.source[0], row.source[1], row.sink[0], row.sink[1], refusal.value_or("allowed"));
            }
            const auto      replacing = regionLinkOf(portOf("loop", "out"), portOf("b", "in"));
            const RegionEnd bIn{.block = "b", .port = "in", .inside = true};
            expect(replacing.has_value() && replacing->unlinkedSinks == std::vector{bIn}) << "a link onto an input that takes another replaces that link, as outside a region";
            const auto noConverter = [](std::string_view, std::string_view) { return std::vector<std::string>{}; };
            const auto mismatch    = linkCheck(portOf("selector", "out"), portOf("tap", "in"), noConverter);
            expect(!mismatch.has_value() && mismatch.error().contains("gives uint32 where 'tap' in takes float32")) << "without a converter, data types that differ refuse the link";
            const auto throughConverter = linkCheck(portOf("selector", "out"), portOf("tap", "in"), [](std::string_view from, std::string_view to) { return std::vector{std::format("convert {} to {}", from, to)}; });
            expect(throughConverter.has_value() && throughConverter->size() == 1UZ) << "with one, the link goes through it";
            gState->stopScheduler();
        });

        registerMessageTest("a block of a loop's body replaced by another type stays in the body, linked as before, with the settings kept", [](ImGuiTestContext* ctx) {
            loadRegionsBesideBlocks(ctx);
            const std::string type  = "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>";
            const auto        ports = portsOf(gState->dashboard->blockRegistry, type);
            expect(ports.has_value()) << fatal;
            edited(ctx, regionMemberReplacementOf(blockNamed("a"), type, gr::property_map{{"value", 0.5f}}, *ports), "after replacing a body block");
            expect(blockNamed("a").blockTypeName == type && blockNamed("a").parentBlock == &blockNamed("repeat")) << "a has the new type, in the body";
            expect(isLinkedIn("repeat", "loop", "a") && isLinkedIn("repeat", "a", "b")) << "linked as before";
            expect(gr::getProperty<float>(blockNamed("a").blockSettings, "value").value_or(0.f) == .5f) << "with the value kept";
            gState->stopScheduler();
        });

        registerMessageTest("a loop's body is edited in place: a link out of it is exported, a removed block's neighbours are joined, and a block moves in onto a link and out again", [](ImGuiTestContext* ctx) {
            loadRegionsBesideBlocks(ctx);
            edited(ctx, regionLinkOf(portOf("b", "out"), portOf("tap", "in")), "after linking a body block to an outside block");
            const auto& exports = blockNamed("repeat").exportedOutputPorts;
            const auto  bOut    = exports.find(uniqueNameOf("b"));
            expect(bOut != exports.end() && bOut->second.size() == 1UZ && bOut->second.begin()->internalName == "out") << "b's output is exported";
            expect(findEdge(rootGraph(), uniqueNameOf("repeat"), uniqueNameOf("tap")) != nullptr) << "and the region's port links to tap";
            const auto throughOutside = regionLinkRefusal(portOf("tap", "out"), portOf("a", "in"));
            expect(throughOutside.has_value() && throughOutside->contains("a region cannot run through a block outside it")) << throughOutside.value_or("allowed");
            auto& model = gState->dashboard->session.graphModel;
            model.localFlowgraphGrc.clear();
            model.send(gr::message::Command::Get, rootOwners().scheduler, std::string(gr::scheduler::property::kGraphGRC));
            expect(gState->waitUntil(ctx, "the flow-graph file arrives", [&model] { return !model.localFlowgraphGrc.empty(); })) << fatal;
            auto       flowGraph = gr::pmt::yaml::deserialize(model.localFlowgraphGrc);
            const auto viaFile   = withRegionEdited(*flowGraph, RegionEdit{.regionUniqueName = uniqueNameOf("repeat"), .unlinkedSinks = {{.block = "a", .port = "in", .inside = true}}, .links = {{{.block = "tap", .port = "out"}, {.block = "a", .port = "in", .inside = true}}}});
            expect(!viaFile.has_value() && viaFile.error().contains("a region cannot run through a block outside it")) << "the flow-graph rewrite refuses it too";

            edited(ctx, regionMemberRemovalOf(blockNamed("a")), "after removing a body block");
            expect(findByName("a") == nullptr) << "a is gone";
            expect(isLinkedIn("repeat", "loop", "b")) << "the head feeds b in its place";

            const auto refusedB = regionMemberRemovalOf(blockNamed("b"));
            expect(!refusedB.has_value() && refusedB.error().contains("1 linked inputs and 2 linked outputs")) << "b feeds the head and tap: which to join is unclear";
            expect(!regionMemberRemovalOf(blockNamed("loop")).has_value()) << "the head is not removed alone";

            edited(ctx, regionMoveInOf(blockNamed("spare"), portOf("loop", "out"), portOf("b", "in"), 40.f, 50.f), "after moving a block into the body");
            expect(blockNamed("spare").parentBlock == &blockNamed("repeat")) << "spare is a member";
            expect(isLinkedIn("repeat", "loop", "spare") && isLinkedIn("repeat", "spare", "b")) << "spliced into the link it was dropped on";
            expect(findEdge(rootGraph(), uniqueNameOf("source"), uniqueNameOf("repeat")) != nullptr) << "the region keeps its input";
            expect(gr::getProperty<float>(blockNamed("spare").blockSettings, "ui_constraints", "x").value_or(0.f) == 40.f) << "where it was dropped";

            edited(ctx, regionMoveOutOf(blockNamed("spare"), 60.f, 70.f), "after moving the block out again");
            expect(blockNamed("spare").parentBlock == rootGraph()) << "spare is beside the region again";
            expect(isLinkedIn("repeat", "loop", "b")) << "its neighbours are joined";
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the edits reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerMessageTest("a new loop and a new case come complete, beside the running graph, their input and result for the user to link", [](ImGuiTestContext* ctx) {
            loadRegionsBesideBlocks(ctx);
            auto& model = gState->dashboard->session.graphModel;
            model.requestAvailableBlocksTypesUpdate();
            expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::testing::Copy"); })) << fatal;
            reloadEdited(ctx, [&model](gr::property_map& flowGraph) { return withNewRegion(flowGraph, RegionKind::Loop, {}, 0.f, 400.f, model.knownBlockTypes).and_then([&] { return withNewRegion(flowGraph, RegionKind::Case, {}, 0.f, 600.f, model.knownBlockTypes); }); });
            expectGraphRunningAndConnected(ctx, findCountingSink(uniqueNameOf("sink")), "after adding a loop and a case");
            const auto topBlockNamed = [](std::string_view name) -> const UiGraphBlock& {
                const auto found = std::ranges::find(rootGraph()->childBlocks, name, [](const auto& child) { return std::string_view(child->blockName); });
                expect(found != rootGraph()->childBlocks.end()) << fatal << std::format("expected a top-level block named {}", name);
                return **found;
            };
            const UiGraphBlock& loop = topBlockNamed("loop");
            expect(regionHead(loop) != nullptr && loop.childBlocks.size() == 2UZ) << "the new loop holds its head and one block";
            expect(eq(regionLinksOf(loop).size(), 2UZ)) << "the head feeds the block, which returns to it, and nothing outside links the new loop yet";
            const UiGraphBlock& choice = topBlockNamed("case");
            expect(regionHead(choice) != nullptr && eq(branchesOf(choice).size(), 2UZ)) << "the new case has two branches";
            reloadEdited(ctx, [](gr::property_map& flowGraph) -> std::expected<void, std::string> {
                auto                       links = flowGraph.value_or<gr::Tensor<gr::pmt::Value>>("connections", {});
                gr::Tensor<gr::pmt::Value> link;
                for (const char* field : {"source", "out", "loop", "in"}) {
                    link.push_back(gr::pmt::Value(std::string(field)));
                }
                links.push_back(gr::pmt::Value(std::move(link)));
                flowGraph["connections"] = std::move(links);
                return {};
            });
            edited(ctx, regionLinkOf(portOf("b", "out"), portOf("tap", "in")), "after editing a region whose head shares its name with the new, linked loop");
            gr::property_map emptyGraph;
            const auto       refused = withNewRegion(emptyGraph, RegionKind::Loop, {}, 0.f, 0.f, {});
            expect(!refused.has_value() && refused.error().contains("not loaded yet")) << "without the block types it says why";
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the edits reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerMessageTest("a case gains a pass-through branch, and a removed branch renumbers the later ones and its constant selector", [](ImGuiTestContext* ctx) {
            loadRegionsBesideBlocks(ctx);
            auto& model = gState->dashboard->session.graphModel;
            model.requestAvailableBlocksTypesUpdate();
            expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::testing::Copy"); })) << fatal;
            const auto selectorChoice = [] { return gr::getProperty<float>(blockNamed("selector").blockSettings, "amplitude").value_or(-1.f) + gr::getProperty<float>(blockNamed("selector").blockSettings, "offset").value_or(-1.f); };
            const auto branchCount    = [] { return gr::getProperty<gr::Size_t>(blockNamed("case").blockSettings, "out").value_or(0U); };
            expect(!regionMemberRemovalOf(blockNamed("selector")).has_value()) << "the selector stays with its case";

            edited(ctx, branchAddedOf(blockNamed("choose"), model.knownBlockTypes, 0.f, 300.f), "after adding a branch");
            expect(eq(branchCount(), gr::Size_t{3U}));
            expect(isLinkedIn("choose", "case", "branch 2") && isLinkedIn("choose", "branch 2", "case")) << "the new branch passes its value on";

            edited(ctx, branchRemovalOf(blockNamed("choose"), 0UZ), "after removing branch 0");
            expect(findByName("x0") == nullptr) << "branch 0's block goes with it";
            expect(eq(branchCount(), gr::Size_t{2U}));
            const auto branches = branchesOf(blockNamed("choose"));
            expect(branches.size() == 2UZ && branches[0] == std::vector<const UiGraphBlock*>{&blockNamed("x1")} && branches[1] == std::vector<const UiGraphBlock*>{&blockNamed("branch 2")}) << "the later branches are one lower";
            expect(eq(selectorChoice(), 0.f)) << "the selector still chooses x1";

            edited(ctx, branchRemovalOf(blockNamed("choose"), 1UZ), "after removing the new branch");
            const auto refused = branchRemovalOf(blockNamed("choose"), 0UZ);
            expect(!refused.has_value() && refused.error().contains("at least one branch")) << "the last branch stays";
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("the edits reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerGroupingTest("a group moving to another scheduler keeps the scheduler's settings without a refusal", [](ImGuiTestContext* ctx) {
            if (!isManagedVariant(ctx)) {
                return;
            }
            reloadAndWait(ctx, reloadGrouping);
            ImGui::notifications.clear();
            UiGraphBlock* group = groupAndWait(ctx, {uniqueNameOf("middleA"), uniqueNameOf("middleB")});
            expect(group != nullptr && group->isScheduler()) << fatal;
            auto&                model      = gState->dashboard->session.graphModel;
            const auto           groupNow   = [] { return std::ranges::find_if(rootGraph()->childBlocks, [](const auto& child) { return child->isScheduler(); })->get(); };
            const auto           timeoutOf  = [](const UiGraphBlock& g) { return gr::getProperty<gr::Size_t>(g.blockSettings, "timeout_ms").value_or(0U); };
            constexpr gr::Size_t kTimeoutMs = 123U;
            group->setSetting("timeout_ms", gr::pmt::Value(kTimeoutMs));
            expect(gState->waitUntil(ctx, "the group takes its timeout", [&] { return timeoutOf(*groupNow()) == kTimeoutMs; })) << fatal;
            const std::string newRunner = "gr::scheduler::BreadthFirst<gr::scheduler::ExecutionPolicy::singleThreaded>";
            model.changeRunner(*groupNow(), newRunner);
            expect(gState->waitUntil(ctx, "the group runs on the other scheduler", [&] { return !model.requestSequence && !model.exportsToRestore && groupNow()->blockTypeName == newRunner; })) << fatal;
            expect(eq(timeoutOf(*groupNow()), kTimeoutMs)) << "the scheduler's settings carry over";
            const auto warnings = ImGui::notifications | std::views::transform([](const ImGuiToast& toast) { return std::string(toast.getContent()); }) | std::views::filter([](const std::string& text) { return text.contains("refused"); }) | std::ranges::to<std::vector>();
            expect(warnings.empty()) << std::format("refused settings: {}", warnings);
            gState->stopScheduler();
        });

        registerGroupingTest("a group whose ports the enclosing group exports changes its runner and keeps the outer ports, their links and data flow", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, reloadGrouping);
            CountingSink* sink = findCountingSink(uniqueNameOf("sink"));
            expect(sink != nullptr) << fatal;
            ImGui::notifications.clear();
            UiGraphBlock* inner = groupAndWait(ctx, {uniqueNameOf("middleA"), uniqueNameOf("middleB")});
            expect(inner != nullptr) << fatal;
            sendGroupBlocks({inner->blockUniqueName}, graphTypeFor(ctx), ownersFor(rootGraph()));
            expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksGrouped)) << fatal;
            const auto outerGroup = [] -> UiGraphBlock* {
                const auto found = std::ranges::find_if(rootGraph()->childBlocks, [](const auto& child) { return (child->isGraph() || child->isScheduler()) && getGraph(child.get()) != nullptr && !getGraph(child.get())->childBlocks.empty() && (getGraph(child.get())->childBlocks.front()->isGraph() || getGraph(child.get())->childBlocks.front()->isScheduler()); });
                return found == rootGraph()->childBlocks.end() ? nullptr : found->get();
            };
            const auto innerGroup = [&outerGroup] -> UiGraphBlock* {
                UiGraphBlock* const outer = outerGroup();
                UiGraphBlock* const graph = outer == nullptr ? nullptr : getGraph(outer);
                return graph == nullptr || graph->childBlocks.empty() ? nullptr : graph->childBlocks.front().get();
            };
            const auto innerGroupKnowsItsBlocks = [&innerGroup] {
                UiGraphBlock* const group = innerGroup();
                UiGraphBlock* const graph = group == nullptr ? nullptr : getGraph(group);
                return graph != nullptr && !graph->childBlocks.empty();
            };
            expect(gState->waitUntil(ctx, "the group with its blocks sits in an enclosing group, linked outside", [&] { return innerGroupKnowsItsBlocks() && rootGraph()->childEdges.size() == 2UZ; })) << fatal;
            expectGraphRunningAndConnected(ctx, sink, "after the enclosing grouping");

            auto&      model        = gState->dashboard->session.graphModel;
            const auto outerNamesOf = [](const UiGraphBlock& holder) {
                std::vector<std::string> names;
                for (const auto* exports : {&holder.exportedInputPorts, &holder.exportedOutputPorts}) {
                    for (const auto& mappers : *exports | std::views::values) {
                        names.append_range(mappers | std::views::transform(&UiGraphBlock::PortNameMapper::exportedName));
                    }
                }
                std::ranges::sort(names);
                return names;
            };
            const auto disconnectOnDone = [] { return gr::getProperty<bool>(gState->dashboard->session.graphModel.recursiveFindBlockByName("source").block->blockSettings, "disconnect_on_done").value_or(true); };
            const auto outerBefore      = outerNamesOf(*outerGroup());
            const auto disconnectBefore = disconnectOnDone();
            expect(eq(outerBefore.size(), 2UZ)) << fatal << "the enclosing group exports the group's input and output";
            const std::string newRunner(kSubgraphBlockTypenameAndDescriptions[1UZ - static_cast<std::size_t>(ctx->Test->ArgVariant)].typeName);
            const auto        runnerOf = [](const UiGraphBlock& g) { return g.isGraph() ? std::string("gr::Graph") : g.blockTypeName; };
            model.changeRunner(*innerGroup(), newRunner);
            expect(gState->waitUntil(ctx, "the group runs anew and the enclosing group's ports are back", [&] { return !model.requestSequence && !model.exportsToRestore && innerGroup() != nullptr && runnerOf(*innerGroup()) == newRunner && outerNamesOf(*outerGroup()) == outerBefore; })) << fatal << std::format("to {}: {}", newRunner, outerNamesOf(*outerGroup()));
            expect(gState->waitUntil(ctx, "the enclosing group keeps its two outside links", [] { return rootGraph()->childEdges.size() == 2UZ; }));
            expect(gState->waitUntil(ctx, "the source finishes without downstream again", [&] { return disconnectOnDone() == disconnectBefore; })) << "disconnect_on_done is restored";
            expectGraphRunningAndConnected(ctx, sink, std::format("after changing the nested runner to {}", newRunner));
            gState->stopScheduler();
        });

        registerGroupingTest("renaming a port fed by another group keeps the block producing inside it running", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, reloadGrouping);
            CountingSink* sink = findCountingSink(uniqueNameOf("sink"));
            expect(sink != nullptr) << fatal;
            ImGui::notifications.clear();
            const std::string producer = uniqueNameOf("middleA");
            const std::string consumer = uniqueNameOf("middleB");
            expect(groupAndWait(ctx, {producer}) != nullptr) << fatal;
            sendGroupBlocks({consumer}, graphTypeFor(ctx), ownersFor(rootGraph()));
            expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksGrouped)) << fatal;
            const auto groupHolding = [](const std::string& member) -> UiGraphBlock* {
                const auto found = std::ranges::find_if(rootGraph()->childBlocks, [&member](const auto& child) { return (child->isGraph() || child->isScheduler()) && getGraph(child.get()) != nullptr && getGraph(child.get())->findBlockByUniqueName(member) != nullptr; });
                return found == rootGraph()->childBlocks.end() ? nullptr : found->get();
            };
            expect(gState->waitUntil(ctx, "each block sits in its own group, linked", [&] { return groupHolding(producer) && groupHolding(consumer) && rootGraph()->childEdges.size() == 3UZ; })) << fatal;
            expectGraphRunningAndConnected(ctx, sink, "after grouping both");

            auto&               model       = gState->dashboard->session.graphModel;
            UiGraphBlock*       fed         = groupHolding(consumer);
            UiGraphBlock* const fedGraph    = fed == nullptr ? nullptr : getGraph(fed);
            UiGraphBlock* const fedConsumer = fedGraph == nullptr ? nullptr : fedGraph->findBlockByUniqueName(consumer);
            if (fedConsumer == nullptr || fedConsumer->_inputPorts.empty()) {
                expect(false) << "the consumer's group holds it, with its input";
                return;
            }
            const UiGraphPort& innerPort = fedConsumer->_inputPorts.front();
            model.renameExportedPort(*fed, innerPort, fed->inputPorts().front().portName, "renamed");
            expect(model.requestSequence.has_value()) << fatal;
            expect(eq(std::string(gr::message::serviceName(model.requestSequence->steps.front().request)), producer)) << "the block producing inside the feeding group is kept running";
            expect(gState->waitUntil(ctx, "the rename's requests are all confirmed", [&] { return !model.requestSequence; })) << fatal;
            expectGraphRunningAndConnected(ctx, sink, "after renaming the port");
            const auto errors = takeAllErrorNotifications();
            expect(errors.empty()) << std::format("renaming reported errors: {}", errors);
            gState->stopScheduler();
        });

        registerGroupingTest("group and ungroup a single block", [](ImGuiTestContext* ctx) { // NOSONAR (cognitive complexity)
            reloadAndWait(ctx, reloadGrouping);
            CountingSink* sink = findCountingSink(uniqueNameOf("sink"));
            expect(sink != nullptr) << fatal;

            UiGraphBlock* subgraph = groupAndWait(ctx, {uniqueNameOf("middleA")});
            expect(subgraph != nullptr) << fatal;
            const std::string subgraphUniqueName = subgraph->blockUniqueName;

            UiGraphBlock* interior = getGraph(subgraph);
            expect(interior != nullptr) << fatal;
            expect(eq(interior->childBlocks.size(), 1UZ)) << "only middleA should have moved into the subgraph";
            expect(interior->childEdges.empty()) << "a single grouped block cannot have interior edges";

            expect(gState->waitUntil(ctx, "the graph model follows", [] { return rootGraph()->childEdges.size() == 3UZ; })) << fatal << "the chain should still have three edges, now routed through the subgraph";
            expect(subgraph->inputPorts().size() == 1UZ) << fatal << "middleA's input should be exported";
            expect(subgraph->outputPorts().size() == 1UZ) << fatal << "middleA's output should be exported";
            expect(findEdge(rootGraph(), uniqueNameOf("source"), subgraphUniqueName) != nullptr) << "source should feed the subgraph";
            expect(findEdge(rootGraph(), subgraphUniqueName, uniqueNameOf("middleB")) != nullptr) << "the subgraph should feed middleB";
            expect(!isRootChild("middleA")) << "middleA should no longer be a direct child of the root graph";

            expectGraphRunningAndConnected(ctx, sink, "after grouping a single block");

            ungroupAndWait(ctx, subgraphUniqueName);

            expect(gState->waitUntil(ctx, "the graph model follows", [] { return isRootChild("middleA") && rootGraph()->childEdges.size() == 3UZ; })) << fatal << "middleA and the original chain should be restored";
            expectEdgesOfQaGrouping();
            expectGraphRunningAndConnected(ctx, sink, "after ungrouping a single block");

            gState->stopScheduler();
        });

        registerGroupingTest("group and ungroup unconnected blocks", [](ImGuiTestContext* ctx) { // NOSONAR (cognitive complexity)
            reloadAndWait(ctx, reloadGrouping);
            CountingSink* sink = findCountingSink(uniqueNameOf("sink"));
            expect(sink != nullptr) << fatal;

            UiGraphBlock* subgraph = groupAndWait(ctx, {uniqueNameOf("loner1"), uniqueNameOf("loner2")});
            expect(subgraph != nullptr) << fatal;
            const std::string subgraphUniqueName = subgraph->blockUniqueName;

            expect(isManagedVariant(ctx) ? subgraph->isScheduler() : subgraph->isGraph()) << "grouping did not create the expected type of block";
            expect(subgraph->inputPorts().empty()) << "no connections + nothing to export";
            expect(subgraph->outputPorts().empty()) << "no connections + nothing to export";
            expect(subgraph->exportedInputPorts.empty());
            expect(subgraph->exportedOutputPorts.empty());

            // blocks and edges live in the graph, which for a managed subgraph is the scheduler's only child
            UiGraphBlock* interior = getGraph(subgraph);
            expect(interior != nullptr) << fatal;
            expect(interior->childEdges.empty());
            expect(interior->findBlockByUniqueName(uniqueNameOf("loner1")) != nullptr);
            expect(interior->findBlockByUniqueName(uniqueNameOf("loner2")) != nullptr);
            expect(!isRootChild("loner1")) << "grouped block should no longer be a direct child of the root graph";
            expect(eq(rootGraph()->childEdges.size(), 3UZ)) << "other edges should still be intact after grouping";
            expectGraphRunningAndConnected(ctx, sink, "after grouping unconnected blocks");

            ungroupAndWait(ctx, subgraphUniqueName);

            expect(gState->waitUntil(ctx, "the graph model follows", [] { return isRootChild("loner1") && isRootChild("loner2"); })) << "ungrouped blocks should return to the root graph";
            expectEdgesOfQaGrouping();
            expectGraphRunningAndConnected(ctx, sink, "after ungrouping unconnected blocks");

            gState->stopScheduler();
        });

        registerGroupingTest("ungroup restores boundary connections", [](ImGuiTestContext* ctx) { // NOSONAR (cognitive complexity)
            reloadAndWait(ctx, reloadGrouping);
            CountingSink* sink = findCountingSink(uniqueNameOf("sink"));
            expect(sink != nullptr) << fatal;

            UiGraphBlock* subgraph = groupAndWait(ctx, {uniqueNameOf("middleA"), uniqueNameOf("middleB")});
            expect(subgraph != nullptr) << fatal;

            ungroupAndWait(ctx, subgraph->blockUniqueName);

            expect(gState->waitUntil(ctx, "the graph model follows", [] { return isRootChild("middleA") && rootGraph()->childEdges.size() == 3UZ; })) << fatal << "chain was not restored in the root graph";
            expectEdgesOfQaGrouping();
            expectGraphRunningAndConnected(ctx, sink, "after ungrouping");

            gState->stopScheduler();
        });

        registerGroupingTest("group blocks inside a subgraph", [](ImGuiTestContext* ctx) { // NOSONAR (cognitive complexity)
            reloadAndWait(ctx, reloadGrouping);
            CountingSink* sink = findCountingSink(uniqueNameOf("sink"));
            expect(sink != nullptr) << fatal;

            // group last three, source -> (middleA -> middleB -> sink)
            UiGraphBlock* outer = groupAndWait(ctx, {uniqueNameOf("middleA"), uniqueNameOf("middleB"), uniqueNameOf("sink")});
            expect(outer != nullptr) << fatal;
            const std::string outerUniqueName = outer->blockUniqueName;

            UiGraphBlock* outerInterior = getGraph(outer);
            expect(outerInterior != nullptr) << fatal;
            const std::string outerInteriorUniqueName = outerInterior->blockUniqueName;
            expect(eq(outerInterior->childBlocks.size(), 3UZ));
            expect(eq(outerInterior->childEdges.size(), 2UZ)) << "middleA->middleB and middleB->sink should stay inside";
            expect(eq(outer->inputPorts().size(), 1UZ)) << fatal << "only middleA's input goes between graphs";
            expect(outer->outputPorts().empty()) << "there should be no output from the outer subgraph. the sink is grouped";
            expect(eq(rootGraph()->childEdges.size(), 1UZ));
            expect(findEdge(rootGraph(), uniqueNameOf("source"), outerUniqueName) != nullptr) << fatal << "there should be an edge between the source block and the outer subgraph";
            expectGraphRunningAndConnected(ctx, sink, "after making a group");

            UiGraphBlock* inner = groupAndWait(ctx, {uniqueNameOf("middleB"), uniqueNameOf("sink")}, outerInterior);
            expect(inner != nullptr) << fatal;
            const std::string innerUniqueName = inner->blockUniqueName;

            UiGraphBlock* innerInterior = getGraph(inner);
            expect(innerInterior != nullptr) << fatal;
            expect(eq(innerInterior->childBlocks.size(), 2UZ));
            expect(eq(innerInterior->childEdges.size(), 1UZ)) << "middleB->sink should stay inside the inner subgraph";
            expect(eq(inner->inputPorts().size(), 1UZ)) << fatal << "only middleB's input goes between the inner subgraph and outer subgraph";
            expect(inner->outputPorts().empty());

            UiGraphBlock* reOuterInterior = gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(outerInteriorUniqueName).block;
            expect(reOuterInterior != nullptr) << fatal;
            expect(eq(reOuterInterior->childBlocks.size(), 2UZ)) << "middleA and the new inner subgraph";
            expect(eq(reOuterInterior->childEdges.size(), 1UZ));
            expect(findEdge(reOuterInterior, uniqueNameOf("middleA"), innerUniqueName) != nullptr) << "middleA should now go into a port of the innermost subgraph";
            expect(eq(rootGraph()->childEdges.size(), 1UZ)) << "the root graph looks the same";
            expectGraphRunningAndConnected(ctx, sink, "after making a nested group");

            gState->stopScheduler();
        });

        registerGroupingTest("exported ports are removed when unexporting a port in a subgraph", [](ImGuiTestContext* ctx) { // NOSONAR (cognitive complexity)
            reloadAndWait(ctx, reloadGrouping);

            UiGraphBlock* subgraph = groupAndWait(ctx, {uniqueNameOf("middleA")});
            expect(subgraph != nullptr) << fatal;
            const std::string subgraphUniqueName = subgraph->blockUniqueName;
            expect(eq(subgraph->inputPorts().size(), 1UZ)) << fatal;
            expect(eq(subgraph->outputPorts().size(), 1UZ)) << fatal;
            expect(findEdge(rootGraph(), uniqueNameOf("source"), subgraphUniqueName) != nullptr) << fatal;

            const UiGraphEdge* externalEdge = findEdge(rootGraph(), uniqueNameOf("source"), subgraphUniqueName);
            gState->dashboard->session.graphModel.send(gr::message::Command::Set, rootOwners().scheduler, std::string(gr::scheduler::property::kRemoveEdge), //
                {{gr::message::key::kTargetGraph, rootOwners().graph}, {gr::message::key::kDestinationBlock, subgraphUniqueName}, {gr::message::key::kDestinationPort, externalEdge->edgeDestinationPort->portName}});
            expect(gState->waitForReplies(ctx, gr::scheduler::property::kEdgeRemoved)) << "scheduler did not confirm removing the edge into the exported port";

            // unexporting takes the internal port name, see FlowgraphEditor::drawPortsMenu
            sendExportPort(subgraphUniqueName, uniqueNameOf("middleA"), "input", "in", "", /*exportFlag*/ false);
            expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort)) << "scheduler did not confirm unexporting";

            const auto findSubgraphBlock = [subgraphUniqueName] { return gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(subgraphUniqueName).block; };
            expect(gState->waitUntil(ctx, "the graph model follows",
                [&findSubgraphBlock] {
                    UiGraphBlock* block = findSubgraphBlock();
                    return block && block->inputPorts().empty();
                }))
                << fatal << "the unexported input should be removed from the subgraph block";

            UiGraphBlock* unexported = findSubgraphBlock();
            expect(unexported != nullptr) << fatal;
            expect(eq(unexported->outputPorts().size(), 1UZ)) << "the output export should be the same";
            expect(unexported->exportedInputPorts.empty()) << "the input export mapping should be gone";
            expect(findEdge(rootGraph(), uniqueNameOf("source"), subgraphUniqueName) == nullptr) << "the edge into the unexported port should be gone";
            expect(findEdge(rootGraph(), subgraphUniqueName, uniqueNameOf("middleB")) != nullptr) << "the other edge what connects to an exported port should not have been destroyed/removed";
            expect(!hasInvalidEdges()) << "no edge should be left pointing at a port that no longer exists";
            expect(gr::lifecycle::isActive(gState->dashboard->session.state())) << "unexporting a port should not stop/pause/error the scheduler";

            gState->stopScheduler();
        });

        registerMessageTest("a block's stored context is read and edited without switching to it, and applies once activated", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - { id: gr::basic::SignalGenerator<float32>, parameters: { name: source, sample_rate: 1000, amplitude: 1 } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: sink } }
connections:
  - [source, 0, sink, 0]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            const auto amplitudeOf   = [](const gr::property_map& settings) { return gr::getProperty<float>(settings, "amplitude").value_or(-1.f); };
            const auto liveAmplitude = [&] {
                const UiGraphBlock* source = findByName("source");
                if (ImGui::GetFrameCount() % 30 == 0) {
                    source->ownerGraph->send(gr::message::Command::Get, source->blockUniqueName, gr::block::property::kSetting, {});
                }
                return amplitudeOf(source->blockSettings);
            };
            const auto storedAmplitude = [&](const std::string& context) {
                const auto found = findByName("source")->storedSettings.find(context);
                return found != findByName("source")->storedSettings.end() && found->second.settings ? amplitudeOf(*found->second.settings) : -1.f;
            };

            blockNamed("source").addContext("calibration");
            expect(gState->waitUntil(ctx, "the block lists the new context", [] { return std::ranges::contains(findByName("source")->contexts, std::string("calibration"), &UiGraphBlock::ContextTime::context); })) << fatal;
            blockNamed("source").getStoredSettings("calibration");
            expect(gState->waitUntil(ctx, "its values arrive", [&] { return storedAmplitude("calibration") == 1.f; })) << "a new context starts as a copy of the default's values";

            blockNamed("source").setStoredSetting("calibration", "amplitude", 5.f);
            expect(gState->waitUntil(ctx, "the edit is stored for that context", [&] { return storedAmplitude("calibration") == 5.f; }));
            expect(findByName("source")->storedSettings["calibration"].refused.empty()) << "and not refused";
            expect(blockNamed("source").activeContext.context.empty()) << "the default context still applies";
            expect(gState->waitUntil(ctx, "the running value is read", [&] { return liveAmplitude() == 1.f; })) << "and keeps its value";

            const auto calibration = std::ranges::find(findByName("source")->contexts, std::string("calibration"), &UiGraphBlock::ContextTime::context);
            blockNamed("source").setActiveContext(*calibration);
            expect(gState->waitUntil(ctx, "the context is activated", [] { return findByName("source")->activeContext.context == "calibration"; })) << fatal;
            expect(gState->waitUntil(ctx, "its value applies", [&] { return liveAmplitude() == 5.f; }));

            blockNamed("source").setStoredSetting("calibration", "amplitude", std::string("loud"));
            expect(gState->waitUntil(ctx, "a value of the wrong type is refused", [] { return findByName("source")->storedSettings["calibration"].refused.contains(std::string_view("amplitude")); }));
            expect(eq(storedAmplitude("calibration"), 5.f)) << "and the stored value stays";
            gState->stopScheduler();
        });

        registerMessageTest("a ui constraint the editor set survives a settings reply that predates its Set, and a save before GR4 applies it", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - { id: gr::basic::SignalGenerator<float32>, parameters: { name: source, sample_rate: 1000 } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: sink } }
connections:
  - [source, 0, sink, 0]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            UiGraphBlock*          source = findByName("source");
            const gr::property_map before = gr::getProperty<gr::property_map>(source->blockSettings, "ui_constraints").value_or(gr::property_map{});
            const auto             isSet  = [](const gr::property_map& settings) { return gr::getProperty<bool>(settings, "ui_constraints", kUnstackedUiConstraintsKey).value_or(false); };

            source->setUiConstraint(kUnstackedUiConstraintsKey, true);
            auto movedMeanwhile = before;
            movedMeanwhile.insert_or_assign(std::string_view("x"), 77.f);
            source->applySettings(gr::property_map{{"ui_constraints", movedMeanwhile}});
            expect(isSet(source->blockSettings)) << "a stale reply does not undo the editor's value";
            expect(eq(gr::getProperty<float>(source->blockSettings, "ui_constraints", "x").value_or(0.f), 77.f)) << "but the entries the editor did not set follow the reply";

            gr::property_map file{{"blocks", gr::Tensor<gr::pmt::Value>{gr::pmt::Value(gr::property_map{{"unique_name", source->blockUniqueName}, {"parameters", gr::property_map{{"ui_constraints", before}}}})}}};
            gState->dashboard->session.graphModel.saveUiConstraints(file);
            const auto saved = gr::getProperty<gr::Tensor<gr::pmt::Value>>(file, "blocks").value_or(gr::Tensor<gr::pmt::Value>{});
            expect(!saved.empty() && isSet(saved.data()[0].value_or(gr::property_map{}).value_or<gr::property_map>("parameters", {}))) << "a save GR4 made before applying the Set gets the editor's value";

            expect(gState->waitUntil(ctx, "GR4 reports the same value", [&] { return !findByName("source")->unconfirmedUiConstraints.has_value(); }));
            expect(isSet(findByName("source")->blockSettings)) << "and the value stays";
            gState->stopScheduler();
        });

        registerMessageTest("a reset shows the values the graph was loaded with, and leaves the block its name and place", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - { id: gr::basic::SignalGenerator<float32>, parameters: { name: source, sample_rate: 1000, amplitude: 3, ui_constraints: { x: 10, y: 20 } } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: sink } }
connections:
  - [source, 0, sink, 0]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            const auto amplitude = [] { return gr::getProperty<float>(findByName("renamed")->blockSettings, "amplitude").value_or(-1.f); };
            const auto place     = [] { return gr::getProperty<float>(findByName("renamed")->blockSettings, "ui_constraints", "x").value_or(-1.f); };
            blockNamed("source").setSetting("amplitude", gr::pmt::Value(5.f));
            blockNamed("source").setUiConstraint("x", 77.f);
            blockNamed("source").setSetting("name", gr::pmt::Value(std::string("renamed")));
            expect(gState->waitUntil(ctx, "the edits apply", [&] { return findByName("renamed") != nullptr && amplitude() == 5.f && !findByName("renamed")->unconfirmedUiConstraints.has_value(); })) << fatal;

            blockNamed("renamed").resetDefaults();
            expect(gState->waitUntil(ctx, "the file's value shows again under the new name", [&] { return findByName("renamed") != nullptr && amplitude() == 3.f; })) << fatal;
            ctx->Yield(60);
            blockNamed("renamed").ownerGraph->send(gr::message::Command::Get, blockNamed("renamed").blockUniqueName, gr::block::property::kSetting, {});
            ctx->Yield(60);
            expect(findByName("renamed") != nullptr) << fatal << "the block keeps its new name";
            expect(eq(place(), 77.f)) << "and stays where it was moved to";
            gState->stopScheduler();
        });

        registerMessageTest("a linked block's setting that a tag drives stops following it after a live edit, which is not stored in the context that applies", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - { id: gr::basic::SignalGenerator<float32>, parameters: { name: source, sample_rate: 1000 } }
  - { id: gr::basic::DataSink<float32>, parameters: { name: sink } }
connections:
  - [source, 0, sink, 0]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            const auto sinkRate = [] {
                const UiGraphBlock* sink = findByName("sink");
                if (ImGui::GetFrameCount() % 30 == 0) {
                    for (const UiGraphBlock* block : std::array<const UiGraphBlock*, 2UZ>{sink, findByName("source")}) { // a Get makes a source held up by its sink apply what is staged
                        block->ownerGraph->send(gr::message::Command::Get, block->blockUniqueName, gr::block::property::kSetting, {});
                    }
                }
                return gr::getProperty<float>(sink->blockSettings, "sample_rate").value_or(-1.f);
            };
            blockNamed("source").setSetting("sample_rate", gr::pmt::Value(2000.f));
            expect(gState->waitUntil(ctx, "the sink takes the source's new rate from its tag", [&] { return sinkRate() == 2000.f; })) << fatal;
            blockNamed("sink").setSetting("sample_rate", gr::pmt::Value(7.f));
            expect(gState->waitUntil(ctx, "the edit applies", [&] { return sinkRate() == 7.f; })) << fatal;
            blockNamed("source").setSetting("sample_rate", gr::pmt::Value(3000.f));
            expect(gState->waitUntil(ctx, "the source runs at its next rate", [] { return gr::getProperty<float>(findByName("source")->blockSettings, "sample_rate").value_or(-1.f) == 3000.f; })) << fatal;
            ctx->Yield(120);
            expect(eq(sinkRate(), 7.f)) << "the sink keeps the edited rate, its tag no longer applies";
            findByName("sink")->storedSettings.erase("");
            blockNamed("sink").getStoredSettings("");
            expect(gState->waitUntil(ctx, "the default context's values arrive", [] { return findByName("sink")->storedSettings[""].settings.has_value(); })) << fatal;
            expect(!findByName("sink")->storedSettings[""].settings->contains("sample_rate")) << "and the live edit is not stored in the default context";
            gState->stopScheduler();
        });

        registerMessageTest("a value edited while the default context applies comes back after another context applied, which starts as a copy of it", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, [] {
                gState->reloadFromYamlString(R"(blocks:
  - { id: gr::basic::SignalGenerator<float32>, parameters: { name: source, sample_rate: 1000, amplitude: 1 } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: sink } }
connections:
  - [source, 0, sink, 0]
dashboard: { sources: [], plots: [] }
)",
                    "grouping_test");
            });
            const auto amplitudeOf   = [](const gr::property_map& settings) { return gr::getProperty<float>(settings, "amplitude").value_or(-1.f); };
            const auto liveAmplitude = [&] {
                const UiGraphBlock* source = findByName("source");
                if (ImGui::GetFrameCount() % 30 == 0) {
                    source->ownerGraph->send(gr::message::Command::Get, source->blockUniqueName, gr::block::property::kSetting, {});
                }
                return amplitudeOf(source->blockSettings);
            };
            const auto storedAmplitude = [&](const std::string& context) {
                const auto found = findByName("source")->storedSettings.find(context);
                return found != findByName("source")->storedSettings.end() && found->second.settings ? amplitudeOf(*found->second.settings) : -1.f;
            };

            blockNamed("source").setSetting("amplitude", gr::pmt::Value(2.f));
            expect(gState->waitUntil(ctx, "the edit applies", [&] { return liveAmplitude() == 2.f; })) << fatal;
            blockNamed("source").addContext("calibration");
            expect(gState->waitUntil(ctx, "the new context's values arrive", [&] { return storedAmplitude("calibration") != -1.f; })) << fatal;
            expect(eq(storedAmplitude("calibration"), 2.f)) << "the new context copies the edited value";

            const auto   liveFrequency    = [] { return gr::getProperty<double>(findByName("source")->blockSettings, "frequency").value_or(-1.); };
            const double defaultFrequency = liveFrequency();
            blockNamed("source").setStoredSetting("calibration", "frequency", gr::pmt::Value(defaultFrequency + 3.));
            blockNamed("source").setActiveContext({.context = "calibration", .time = 0});
            expect(gState->waitUntil(ctx, "the other context applies", [&] {
                liveAmplitude();
                return liveFrequency() == defaultFrequency + 3.;
            })) << fatal;
            blockNamed("source").setActiveContext({.context = "", .time = 0});
            expect(gState->waitUntil(ctx, "the default context applies again", [&] {
                liveAmplitude();
                return liveFrequency() == defaultFrequency;
            })) << fatal;
            expect(eq(liveAmplitude(), 2.f)) << "with the edited value";

            const auto  livePhase    = [] { return gr::getProperty<float>(findByName("source")->blockSettings, "phase").value_or(-1.f); };
            const float defaultPhase = livePhase();
            blockNamed("source").setActiveContext({.context = "calibration", .time = 0});
            expect(gState->waitUntil(ctx, "the other context applies anew", [&] {
                liveAmplitude();
                return liveFrequency() == defaultFrequency + 3.;
            })) << fatal;
            findByName("source")->storedSettings.clear();
            blockNamed("source").getStoredSettings("");
            blockNamed("source").getStoredSettings("calibration");
            expect(gState->waitUntil(ctx, "both contexts' values are known, as the block panel reads them", [] { return findByName("source")->storedSettings[""].settings && findByName("source")->storedSettings["calibration"].settings; })) << fatal;
            blockNamed("source").setSetting("phase", gr::pmt::Value(defaultPhase + 1.f));
            expect(gState->waitUntil(ctx, "a live edit of a setting neither context stored applies", [&] {
                liveAmplitude();
                return livePhase() == defaultPhase + 1.f;
            })) << fatal;
            blockNamed("source").setActiveContext({.context = "", .time = 0});
            expect(gState->waitUntil(ctx, "the default context applies once more", [&] {
                liveAmplitude();
                return liveFrequency() == defaultFrequency;
            })) << fatal;
            expect(eq(livePhase(), defaultPhase)) << "with its own value of the setting edited in the other context";
            gState->stopScheduler();
        });

        registerMessageTest("removing the selected block clears the selection", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, reloadGrouping);

            UiGraphBlock* loner1 = findByName("loner1");
            expect(loner1 != nullptr) << fatal;

            gState->dashboard->session.graphModel.selectedBlock = loner1;

            sendRemoveBlock(loner1->blockUniqueName, rootOwners());
            expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlockRemoved)) << "scheduler did not confirm block removal";
            expect(gState->waitUntil(ctx, "the graph model follows", [] { return findByName("loner1") == nullptr; })) << fatal << "removed block should disappear from the graph model";

            expect(gState->dashboard->session.graphModel.selectedBlock == nullptr) << "selection should be cleared when the selected block is deleted";
            gState->stopScheduler();
        });

        registerGroupingTest("removing a subgraph clears the selection of an inner block", [](ImGuiTestContext* ctx) { // NOSONAR (cognitive complexity)
            reloadAndWait(ctx, reloadGrouping);

            const auto groupAndRemoveWithSelection = [ctx](bool selectInnerBlock) {
                UiGraphBlock* subgraph = groupAndWait(ctx, {uniqueNameOf("loner1"), uniqueNameOf("loner2")});
                expect(subgraph != nullptr) << fatal;
                const std::string subgraphUniqueName = subgraph->blockUniqueName;

                UiGraphBlock* innerBlock = findByName("loner1");
                expect(innerBlock != nullptr) << fatal << "the grouped block should still exist, one level deeper";
                gState->dashboard->session.graphModel.selectedBlock = selectInnerBlock ? innerBlock : subgraph;

                sendRemoveBlock(subgraphUniqueName, rootOwners());
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlockRemoved)) << "scheduler did not confirm subgraph removal";
                expect(gState->waitUntil(ctx, "the graph model follows", [subgraphUniqueName] { return rootGraph()->findBlockByUniqueName(subgraphUniqueName) == nullptr; })) << fatal << "removed subgraph should disappear from the graph model";

                expect(gState->dashboard->session.graphModel.selectedBlock == nullptr) << (selectInnerBlock ? "selection should be cleared when a block nested inside the deleted subgraph is selected" : "selection should be cleared when the deleted subgraph itself is selected");
            };

            groupAndRemoveWithSelection(/*selectInnerBlock*/ false);

            reloadAndWait(ctx, reloadGrouping);
            groupAndRemoveWithSelection(/*selectInnerBlock*/ true);

            gState->stopScheduler();
        });

        registerMessageTest("reinspection not reporting the selected block clears the selection", [](ImGuiTestContext* ctx) {
            reloadAndWait(ctx, reloadGrouping);

            UiGraphBlock* loner1 = findByName("loner1");
            expect(loner1 != nullptr) << fatal;
            gState->dashboard->session.graphModel.selectedBlock = loner1;

            // simulate an inspection reply which no longer reports any of the child blocks
            rootGraph()->setGraphChildren(gr::property_map{});
            expect(rootGraph()->childBlocks.empty()) << fatal;

            expect(gState->dashboard->session.graphModel.selectedBlock == nullptr) << "selection should be cleared when the selected block is deleted";
            gState->stopScheduler();
        });

        registerGroupingTest("ungrouping clears the selection of an inner block", [](ImGuiTestContext* ctx) { // NOSONAR (cognitive complexity)
            reloadAndWait(ctx, reloadGrouping);

            UiGraphBlock* subgraph = groupAndWait(ctx, {uniqueNameOf("loner1"), uniqueNameOf("loner2")});
            expect(subgraph != nullptr) << fatal;

            gState->dashboard->session.graphModel.selectedBlock = subgraph;

            ungroupAndWait(ctx, subgraph->blockUniqueName);
            expect(gState->waitUntil(ctx, "the graph model follows", [] { return isRootChild("loner1") && isRootChild("loner2"); })) << fatal << "ungrouped blocks should return to the root graph";

            expect(gState->dashboard->session.graphModel.selectedBlock == nullptr) << "selection should be cleared when the selected block is deleted";
            gState->stopScheduler();
        });
    }

    static void reloadAndWait(ImGuiTestContext* ctx, const std::function<void()>& reloadFunction) {
        reloadFunction();
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
    }

    static constexpr std::string_view kEmptyDashboard = "\ndashboard: { sources: [], plots: [] }\n"; // the app keeps its open dashboard's

    /// as the app applies the YAML tab: the running graph's file, edited, loaded anew
    static void reloadEdited(ImGuiTestContext* ctx, const std::function<std::expected<void, std::string>(gr::property_map&)>& edit) {
        auto& model = gState->dashboard->session.graphModel;
        model.localFlowgraphGrc.clear();
        model.send(gr::message::Command::Get, rootOwners().scheduler, std::string(gr::scheduler::property::kGraphGRC));
        expect(gState->waitUntil(ctx, "the flow-graph file arrives", [&model] { return !model.localFlowgraphGrc.empty(); })) << fatal;
        auto flowGraph = gr::pmt::yaml::deserialize(model.localFlowgraphGrc);
        expect(flowGraph.has_value()) << fatal;
        const auto edited = edit(*flowGraph);
        expect(edited.has_value()) << fatal << (edited ? std::string{} : edited.error());
        reloadAndWait(ctx, [&flowGraph] { gState->reloadFromYamlString(gr::pmt::yaml::serialize(*flowGraph) + std::string(kEmptyDashboard), "grouping_test"); });
    }

    static void sendExportPort(const std::string& subgraphUniqueName, const std::string& innerBlockUniqueName, const std::string& direction, const std::string& portName, const std::string& exportedName, bool exportFlag = true) { gState->dashboard->session.graphModel.send(gr::message::Command::Set, subgraphUniqueName, std::string(gr::graph::property::kSubgraphExportPort), {{gr::message::key::kUniqueName, innerBlockUniqueName}, {gr::message::key::kPortDirection, direction}, {gr::message::key::kPortName, portName}, {gr::message::key::kExportedName, exportedName}, {gr::message::key::kExportFlag, exportFlag}}); }

    static std::string graphTypeFor(ImGuiTestContext* ctx) { return std::string(kSubgraphBlockTypenameAndDescriptions[static_cast<std::size_t>(ctx->Test->ArgVariant)].typeName); }

    static bool isManagedVariant(ImGuiTestContext* ctx) { return !graphTypeFor(ctx).starts_with("gr::Graph"); }

    // groups the blocks and returns the UI graph model's subgraph; the test parameters decide its scheduler or graph type
    static UiGraphBlock* groupAndWait(ImGuiTestContext* ctx, const std::vector<std::string>& uniqueNames, UiGraphBlock* parentGraph = nullptr) {
        const std::string parentUniqueName = (parentGraph ? parentGraph : rootGraph())->blockUniqueName;
        const auto        reFindParent     = [parentUniqueName] { return gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(parentUniqueName).block; };

        sendGroupBlocks(uniqueNames, graphTypeFor(ctx), ownersFor(reFindParent()));
        expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksGrouped)) << "scheduler should confirm grouping";

        const bool grouped = gState->waitUntil(ctx, "the graph model follows", [&] {
            UiGraphBlock* parent   = reFindParent();
            UiGraphBlock* subgraph = parent ? findSubgraphIn(parent) : nullptr;
            UiGraphBlock* interior = subgraph ? getGraph(subgraph) : nullptr;
            if (!interior || interior->childBlocks.size() != uniqueNames.size()) {
                return false;
            }
            return std::ranges::all_of(uniqueNames, [interior](const std::string& name) { return interior->findBlockByUniqueName(name) != nullptr; });
        });
        expect(grouped) << "subgraph with grouped blocks should also appear in the graph model";
        return grouped ? findSubgraphIn(reFindParent()) : nullptr;
    }

    // takes a copy of the name, which may belong to the block it removes
    static void ungroupAndWait(ImGuiTestContext* ctx, std::string subgraphUniqueName, UiGraphBlock* parentGraph = nullptr) {
        const std::string parentUniqueName = (parentGraph ? parentGraph : rootGraph())->blockUniqueName;
        const auto        reFindParent     = [parentUniqueName] { return gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(parentUniqueName).block; };

        sendUngroupBlocks(subgraphUniqueName, ownersFor(reFindParent()));
        expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksUngrouped)) << "scheduler did not confirm ungrouping";
        expect(gState->waitUntil(ctx, "the graph model follows",
            [&] {
                UiGraphBlock* parent = reFindParent();
                return parent && parent->findBlockByUniqueName(subgraphUniqueName) == nullptr;
            }))
            << fatal << "the graph block from an ungrouped subgraph should no longer exist";
    }

    static void messageTestGuiFunc(ImGuiTestContext*) {
        imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
        ImGui::SetWindowPos({0, 0});
        ImGui::SetWindowSize(ImVec2(800, 800));
        gState->dashboard->session.receiveMessages();
    }

    void registerMessageTest(const char* name, ImGuiTestTestFunc testFunc) {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphmodel", name);
        t->GuiFunc   = &messageTestGuiFunc;
        t->TestFunc  = testFunc;
    }

    /// for each item of kSubgraphBlockTypenameAndDescriptions
    void registerGroupingTest(const char* name, ImGuiTestTestFunc testFunc) {
        for (std::size_t variant = 0UZ; variant < kSubgraphBlockTypenameAndDescriptions.size(); ++variant) {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphmodel", name);
            t->SetOwnedName(std::format("{}, {}", name, kSubgraphBlockTypenameAndDescriptions[variant].description).c_str());
            t->ArgVariant = static_cast<int>(variant);
            t->GuiFunc    = &messageTestGuiFunc;
            t->TestFunc   = testFunc;
        }
    }
};

namespace {
template<typename Registry>
void registerTestBlocks(Registry& registry) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
    registerWithIdPrefix<ImPlotSink, float, gr::DataSet<float>>(registry, kOpendigitizerIdPrefix);
    // the explicit alias: GR4 does not register the block under its own name
    std::ignore = registry.template insert<gr::testing::AtomicCountingSink<float>, "gr::testing::AtomicCountingSink<float32>">();
#pragma GCC diagnostic pop
}
} // namespace

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "GraphModel";

    gr::BlockRegistry& registry = gr::globalBlockRegistry();

    registerAppBlocks(registry);
    registerTestBlocks(registry);

    // qa_subgraph.grc uses the singlethreaded simple scheduler
    std::ignore = registry.insert<gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>>();

    TestApp app(options);

    // before the dashboard, which sets ImGui styles
    app.initImGui();
    test::TestDashboardRunner state;
    gState = std::addressof(state);

    state.reload(cmrc::sample_dashboards::get_filesystem(), "assets/sampleDashboards/DemoDashboard.grc");

    auto result = app.runTests();
    return result ? 0 : 1;
}
