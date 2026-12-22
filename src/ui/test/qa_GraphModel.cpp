#include "App.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <Dashboard.hpp>
#include <GraphModel.hpp>
#include <MapUtils.hpp>
#include <common/Imw.hpp>
#include <components/ImGuiNotify.hpp>

#include <blocks/ImPlotSink.hpp>

#include <gnuradio-4.0/AtomicRef.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/YamlPmt.hpp>
#include <gnuradio-4.0/annotated.hpp>
#include <gnuradio-4.0/testing/NullSources.hpp>

#include <gnuradio-4.0/meta/utils.hpp>

#include <boost/ut.hpp>

#include <array>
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

                "a block's icon is read from its data, and kept until its glyph changes"_test = [] {
                    UiGraphModel     model;
                    gr::property_map data{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "sum#1"},
                        {std::pmr::string(gr::serialization_fields::kBlockCategory), "NormalBlock"},
                        {"name", "sum"},
                        {"type_name", "test::Block"},
                    };
                    auto block = model.makeGraphBlock(&model.rootBlock, data, "scheduler#1", "parentGraph#1");
                    expect(block->iconGlyphSvg.empty() && block->iconShape == gr::BlockShape::rectangle) << "without an icon: no glyph, the rectangle";

                    data["icon"] = gr::property_map{{"glyph", R"(<svg viewBox="6 6 36 36"></svg>)"}, {"shape", "circle"}};
                    block->setBasicBlockData(data);
                    expect(block->iconGlyphSvg == R"(<svg viewBox="6 6 36 36"></svg>)");
                    expect(block->iconShape == gr::BlockShape::circle);
                    expect(block->iconOutlineSvg.empty());

                    data["icon"] = gr::property_map{{"outline", R"(<svg viewBox="0 0 48 48"><path d="M8 8H40V40H8Z" stroke="currentColor"/></svg>)"}};
                    block->setBasicBlockData(data);
                    expect(block->iconGlyphSvg.empty());
                    expect(block->iconOutlineSvg == R"(<svg viewBox="0 0 48 48"><path d="M8 8H40V40H8Z" stroke="currentColor"/></svg>)");
                };

                "transparent subgraph exposes exported ports after emplace data"_test = [] {
                    UiGraphModel model;

                    const auto makePortData        = [](std::string_view portType) { return gr::property_map{{"type", std::string(portType)}}; };
                    const auto makeNormalBlockData = [&](const std::string& uniqueName, gr::property_map inputPorts, gr::property_map outputPorts) {
                        return gr::property_map{
                            {std::pmr::string(gr::serialization_fields::kBlockUniqueName), uniqueName},
                            {std::pmr::string(gr::serialization_fields::kBlockCategory), "NormalBlock"},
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
                        {std::pmr::string(gr::serialization_fields::kBlockCategory), "TransparentBlockGroup"},
                        {"name", "subgraph"},
                        {"type_name", "SUBGRAPH"},
                        {std::pmr::string(gr::serialization_fields::kBlockMetaInformation),
                            gr::property_map{
                                {"exportedInputPorts", gr::property_map{{sinkUniqueName, gr::property_map{{"in", gr::property_map{{"exportedName", "exposedIn"}}}}}}},
                                {"exportedOutputPorts", gr::property_map{{sourceUniqueName, gr::property_map{{"out", gr::property_map{{"exportedName", "exposedOut"}}}}}}},
                            }},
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

                    const auto blockData = [](const std::string& uniqueName, gr::property_map inputPorts, gr::property_map outputPorts) {
                        return gr::property_map{
                            {std::pmr::string(gr::serialization_fields::kBlockUniqueName), uniqueName},
                            {std::pmr::string(gr::serialization_fields::kBlockCategory), "NormalBlock"},
                            {"name", uniqueName},
                            {"type_name", "test::Block"},
                            {std::pmr::string(gr::serialization_fields::kBlockInputPorts), std::move(inputPorts)},
                            {std::pmr::string(gr::serialization_fields::kBlockOutputPorts), std::move(outputPorts)},
                        };
                    };
                    const auto floatPort  = gr::property_map{{"type", "float32"}};
                    const auto exportedAs = [](std::string_view name) { return gr::property_map{{"out", gr::property_map{{"exportedName", std::string(name)}}}}; };

                    const auto subgraphData = gr::property_map{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "subgraph#1"},
                        {std::pmr::string(gr::serialization_fields::kBlockCategory), "TransparentBlockGroup"},
                        {"name", "subgraph"},
                        {"type_name", "SUBGRAPH"},
                        {std::pmr::string(gr::serialization_fields::kBlockMetaInformation), gr::property_map{{"exportedOutputPorts", gr::property_map{{"source#1", exportedAs("first")}, {"source#2", exportedAs("second")}}}}},
                        {"children",
                            gr::property_map{
                                {"source#1", blockData("source#1", {}, gr::property_map{{"out", floatPort}})},
                                {"source#2", blockData("source#2", {}, gr::property_map{{"out", floatPort}})},
                            }},
                    };
                    const auto outerData = gr::property_map{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "outer#1"},
                        {std::pmr::string(gr::serialization_fields::kBlockCategory), "TransparentBlockGroup"},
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

                    const auto blockData = [](const std::string& uniqueName, gr::property_map inputPorts, gr::property_map outputPorts) {
                        return gr::property_map{
                            {std::pmr::string(gr::serialization_fields::kBlockUniqueName), uniqueName},
                            {std::pmr::string(gr::serialization_fields::kBlockCategory), "NormalBlock"},
                            {"name", uniqueName},
                            {"type_name", "test::Block"},
                            {std::pmr::string(gr::serialization_fields::kBlockInputPorts), std::move(inputPorts)},
                            {std::pmr::string(gr::serialization_fields::kBlockOutputPorts), std::move(outputPorts)},
                        };
                    };
                    const auto port       = [](std::string_view name) { return gr::property_map{{"name", std::string(name)}, {"type", "float32"}}; };
                    const auto collection = [](std::string_view name, gr::Size_t size) { return gr::property_map{{"name", std::string(name)}, {"size", size}, {"type", "float32"}}; };

                    const auto graphData = gr::property_map{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "graph#1"},
                        {std::pmr::string(gr::serialization_fields::kBlockCategory), "TransparentBlockGroup"},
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

                "a port collection larger than the cap shows only the capped number of members"_test = [] {
                    UiGraphModel     model;
                    const auto       collection = gr::property_map{{"name", "in"}, {"size", std::numeric_limits<gr::Size_t>::max()}, {"type", "float32"}};
                    gr::property_map data{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "merge#1"},
                        {std::pmr::string(gr::serialization_fields::kBlockCategory), "NormalBlock"},
                        {"name", "merge"},
                        {"type_name", "test::Block"},
                        {std::pmr::string(gr::serialization_fields::kBlockInputPorts), gr::property_map{{"in", collection}}},
                    };
                    auto block = model.makeGraphBlock(&model.rootBlock, data, "scheduler#1", "parentGraph#1");
                    expect(eq(block->inputPorts().size(), 1024UZ));
                };

                "the icon shape is parsed by its gr::BlockShape name, an unknown one falls back to the rectangle"_test = [] {
                    UiGraphModel     model;
                    gr::property_map data{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "sum#1"},
                        {std::pmr::string(gr::serialization_fields::kBlockCategory), "NormalBlock"},
                        {"name", "sum"},
                        {"type_name", "test::Block"},
                    };
                    auto block = model.makeGraphBlock(&model.rootBlock, data, "scheduler#1", "parentGraph#1");
                    for (const gr::BlockShape shape : gr::meta::enumValues<gr::BlockShape>()) {
                        data["icon"] = gr::property_map{{"shape", std::string(gr::meta::enumName(shape).value_or(""))}};
                        block->setBasicBlockData(data);
                        expect(block->iconShape == shape) << gr::meta::enumName(shape).value_or("");
                    }
                    data["icon"] = gr::property_map{{"shape", "hexagon"}};
                    block->setBasicBlockData(data);
                    expect(block->iconShape == gr::BlockShape::rectangle);
                };

                "an icon glyph or outline which is not inert SVG or too large is dropped"_test = [] {
                    UiGraphModel     model;
                    gr::property_map data{
                        {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "sum#1"},
                        {std::pmr::string(gr::serialization_fields::kBlockCategory), "NormalBlock"},
                        {"name", "sum"},
                        {"type_name", "test::Block"},
                        {"icon", gr::property_map{{"glyph", "<svg><script>alert(1)</script></svg>"}}},
                    };
                    auto block = model.makeGraphBlock(&model.rootBlock, data, "scheduler#1", "parentGraph#1");
                    expect(block->iconGlyphSvg.empty()) << "a script";

                    data["icon"] = gr::property_map{{"glyph", std::format("<svg>{}</svg>", std::string(gr::kMaxIconSvgBytes, ' '))}};
                    block->setBasicBlockData(data);
                    expect(block->iconGlyphSvg.empty()) << "beyond gr::kMaxIconSvgBytes";

                    data["icon"] = gr::property_map{{"glyph", R"(<svg viewBox="6 6 36 36"><path d="M8 8H40" stroke="#ff0000"/></svg>)"}, {"outline", R"(<svg><text>x</text></svg>)"}};
                    block->setBasicBlockData(data);
                    expect(block->iconGlyphSvg.empty()) << "a colour outside the theme's three";
                    expect(block->iconOutlineSvg.empty()) << "text";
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

    static void ungroupAndWait(ImGuiTestContext* ctx, const std::string& subgraphUniqueName, UiGraphBlock* parentGraph = nullptr) {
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
