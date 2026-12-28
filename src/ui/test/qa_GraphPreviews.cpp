#include "App.hpp"
#include "FlowgraphTestApp.hpp"

#include <GraphPreview.hpp>
#include <common/LookAndFeel.hpp>
#include <deque>

#include "blocks/ImPlotSink.hpp"
#include "charts/XYChart.hpp"

#include <boost/ut.hpp>

#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/YamlPmt.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <limits>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <Dashboard.hpp>
#include <DashboardBlocks.hpp>

using namespace test;

struct TestApp : public FlowgraphTestApp {
    using FlowgraphTestApp::FlowgraphTestApp;

    static GraphPreviews& graphPreviews() { return gState->flowgraphPage._graphPreviews; }

    [[nodiscard]] static auto enableGraphPreviewsUntilTestEnds() {
        auto&      lookAndFeel                  = LookAndFeel::mutableInstance();
        const auto style                        = lookAndFeel.flowgraph.graphPreviewStyle;
        const auto maxCount                     = lookAndFeel.flowgraph.graphPreviewMaxCount;
        const auto compactEnterShortSide        = lookAndFeel.compactEnterShortSide;
        const auto compactLeaveShortSide        = lookAndFeel.compactLeaveShortSide;
        const auto sessionStyle                 = std::exchange(gAppState.graphPreviewStyle, std::nullopt);
        const auto sessionMaxCount              = std::exchange(gAppState.graphPreviewMaxCount, std::nullopt);
        lookAndFeel.flowgraph.graphPreviewStyle = GraphPreviewStyle::Inline;
        return gr::on_scope_exit([&lookAndFeel, style, maxCount, compactEnterShortSide, compactLeaveShortSide, sessionStyle, sessionMaxCount] {
            lookAndFeel.flowgraph.graphPreviewStyle    = style;
            lookAndFeel.flowgraph.graphPreviewMaxCount = maxCount;
            lookAndFeel.compactEnterShortSide          = compactEnterShortSide;
            lookAndFeel.compactLeaveShortSide          = compactLeaveShortSide;
            gAppState.graphPreviewStyle                = sessionStyle;
            gAppState.graphPreviewMaxCount             = sessionMaxCount;
            gState->stopScheduler();
        });
    }

    struct PreviewTest {
        ImGuiTestTestFunc* testFunc;
        GraphPreviewStyle  style;
    };
    static inline std::deque<PreviewTest> previewTests; // the tests point into it

    void registerPreviewTest(const char* name, ImGuiTestTestFunc* testFunc, GraphPreviewStyle style = GraphPreviewStyle::Inline) const {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", name);
        t->GuiFunc   = pageGuiFunc;
        t->UserData  = &previewTests.emplace_back(testFunc, style);
        t->TestFunc  = [](ImGuiTestContext* ctx) {
            const PreviewTest& test                                    = *static_cast<const PreviewTest*>(ctx->Test->UserData);
            const auto         restoreSettings                         = enableGraphPreviewsUntilTestEnds();
            LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle = test.style;
            test.testFunc(ctx);
        };
    }

    static FlowgraphEditor& loadGraphPreviewGraph(ImGuiTestContext* ctx) {
        gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_graph_preview.grc", "graphpreview");
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
        ctx->SetRef("Test Window");
        auto& editor = gState->flowgraphPage.currentEditor();
        waitForSettledView(ctx, editor);
        return editor;
    }

    [[nodiscard]] static UiGraphBlock& rootChild(std::string_view blockName) {
        UiGraphBlock* block = findRootChildByName(blockName);
        expect(block != nullptr) << fatal << blockName << " not found";
        return *block;
    }

    [[nodiscard]] static const UiGraphEdge* incomingEdgeOf(const UiGraphBlock& block) {
        if (!block.parentBlock) {
            return nullptr;
        }
        const auto edge = std::ranges::find_if(block.parentBlock->childEdges, [&block](const UiGraphEdge& candidate) { return candidate.edgeDestinationPort && candidate.edgeDestinationPort->ownerBlock == &block; });
        return edge == block.parentBlock->childEdges.end() ? nullptr : std::to_address(edge);
    }

    [[nodiscard]] static const UiGraphPort& sourcePortOfIncomingEdgeOfBlock(const UiGraphBlock* block) {
        const UiGraphEdge* edge = block != nullptr ? incomingEdgeOf(*block) : nullptr;
        if (edge == nullptr || edge->edgeSourcePort == nullptr) {
            expect(false) << fatal << "the block has an incoming edge from a port";
            std::unreachable();
        }
        return *edge->edgeSourcePort;
    }

    [[nodiscard]] static const UiGraphBlock* graphPreviewBlock(std::uint64_t previewId, GraphPreviewBlockRole role) {
        const std::vector<const UiGraphBlock*> blocks = findGraphPreviewBlocks(gatherAllGraphPreviewBlocks(graphModel()), previewId, role);
        return blocks.empty() ? nullptr : blocks.front();
    }

    [[nodiscard]] static std::vector<const UiGraphBlock*> graphPreviewSinks(std::uint64_t previewId) { return findGraphPreviewBlocks(gatherAllGraphPreviewBlocks(graphModel()), previewId, GraphPreviewBlockRole::Sink); }

    [[nodiscard]] static const UiGraphBlock* graphPreviewBlock(std::uint64_t previewId, GraphPreviewBlockRole role, const UiGraphPort& source) { return findGraphPreviewBlock(gatherAllGraphPreviewBlocks(graphModel()), previewId, role, source); }

    [[nodiscard]] static std::uint64_t graphPreviewIdOfTarget(const UiGraphBlock& target) {
        const GraphPreview* preview = graphPreviews().findPreviewOfBlock(target.blockUniqueName);
        expect(preview != nullptr) << fatal << "no graph preview of " << target.blockName;
        return preview == nullptr ? 0U : preview->id;
    }

    static void waitUntilGraphPreviewIsConnected(ImGuiTestContext* ctx, std::uint64_t previewId, std::source_location location = std::source_location::current()) {
        gState->waitUntil(
            ctx, std::format("the hidden blocks of graph preview {} are connected", previewId),
            [previewId] {
                const GraphPreview*                    preview      = graphPreviews().findPreviewWithId(previewId);
                const std::vector<const UiGraphBlock*> hiddenBlocks = gatherAllGraphPreviewBlocks(graphModel()) | std::views::filter([previewId](const UiGraphBlock* block) { return getGraphPreviewIdOfHiddenBlock(*block) == previewId; }) | std::ranges::to<std::vector>();
                return preview != nullptr && preview->chart != nullptr && !hiddenBlocks.empty() && std::ranges::all_of(hiddenBlocks, [](const UiGraphBlock* block) { return incomingEdgeOf(*block) != nullptr; });
            },
            location);
    }

    static void waitUntilGraphPreviewSinksAreConnected(ImGuiTestContext* ctx, std::uint64_t previewId, std::size_t sinkCount, std::source_location location = std::source_location::current()) {
        gState->waitUntil(
            ctx, std::format("the {} hidden sinks of graph preview {} are connected", sinkCount, previewId),
            [previewId, sinkCount] {
                const GraphPreview*                    preview = graphPreviews().findPreviewWithId(previewId);
                const std::vector<const UiGraphBlock*> sinks   = graphPreviewSinks(previewId);
                return preview != nullptr && preview->chart != nullptr && sinks.size() == sinkCount && std::ranges::all_of(sinks, [](const UiGraphBlock* sink) { return incomingEdgeOf(*sink) != nullptr; });
            },
            location);
    }

    static void waitUntilGraphPreviewBlocksAreRemoved(ImGuiTestContext* ctx, std::uint64_t previewId, std::source_location location = std::source_location::current()) {
        gState->waitUntil(ctx, std::format("the hidden blocks of graph preview {} are removed", previewId), [previewId] { return std::ranges::none_of(std::array{GraphPreviewBlockRole::Fft, GraphPreviewBlockRole::Sink}, [previewId](GraphPreviewBlockRole role) { return graphPreviewBlock(previewId, role) != nullptr; }); }, location);
    }

    [[nodiscard]] static bool isGraphPreviewDockShown() {
        return std::ranges::any_of(GImGui->Windows, [](const ImGuiWindow* window) { return window->LastFrameActive == GImGui->FrameCount && std::string_view(window->Name).contains(kGraphPreviewDockWindowId); });
    }

    /// selecting a block opens the block panel, which slides in over the canvas
    static void waitUntilBlockPanelIsOpenAndStays(ImGuiTestContext* ctx, FlowgraphEditor& editor) {
        setBlockPanelAlwaysOpen(editor);
        gState->waitUntil(ctx, "the block panel has finished opening", [&editor] { return editor._splitter.animState == components::SplitterState::State::Shown; });
    }

    static void doubleClickPreviewArea(ImGuiTestContext* ctx, std::uint64_t previewId) {
        ctx->ItemDoubleClick(std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(previewId)).c_str(), ImGuiTestOpFlags_NoCheckHoveredId); // the area is no hoverable item: the chart under it is
    }

    static void openGraphPreviewContextMenuInDock(ImGuiTestContext* ctx, std::uint64_t previewId) {
        ctx->SetRef("Test Window");
        ctx->ItemClick(std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(previewId)).c_str(), ImGuiMouseButton_Right, ImGuiTestOpFlags_NoCheckHoveredId);
        ctx->SetRef(getFrontmostPopupID(ctx));
    }

    void registerTests() override {                                                                                                                                  // NOSONAR (cognitive complexity)
        registerPreviewTest("Selecting a block previews its signal with hidden blocks which the flowgraph and other charts leave alone", [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            auto&         editor = loadGraphPreviewGraph(ctx);
            UiGraphBlock& source = rootChild("previewSource");

            editor.selectBlock(source);
            expect(eq(graphPreviews().previewCount(), 1UZ)) << fatal << "selecting a block with a previewable port adds a preview";
            const std::uint64_t previewId = graphPreviewIdOfTarget(source);
            waitUntilGraphPreviewIsConnected(ctx, previewId);

            const GraphPreview  preview = *graphPreviews().findPreviewWithId(previewId);
            const UiGraphBlock* sink    = graphPreviewBlock(previewId, GraphPreviewBlockRole::Sink);
            const UiGraphEdge*  edge    = incomingEdgeOf(*sink);

            "the preview's sink is fed by the first output port of the selected block"_test = [&] {
                expect(sink->isHidden());
                expect(graphPreviewBlock(previewId, GraphPreviewBlockRole::Fft) == nullptr) << "a signal over time needs no fft";
                expect(edge->edgeSourcePort == findFirstValidPortForGraphPreview(source));
                expect(edge->edgeSourcePort->portDirection == gr::PortDirection::OUTPUT);
            };

            "the flowgraph draws neither the hidden blocks nor their edges"_test = [&] {
                auto* editorContext = imw::node_editor::toEditorContextInternal(editor._editorPtr);
                gState->waitUntil(ctx, "the previewed block has its node", [editorContext, &source] { return editorContext->FindNode(ax::NodeEditor::NodeId(&source)) != nullptr; });
                expect(editorContext->FindNode(ax::NodeEditor::NodeId(sink)) == nullptr) << "no node for the hidden sink";
                expect(editorContext->FindLink(ax::NodeEditor::LinkId(edge)) == nullptr) << "no link to the hidden sink";
            };

            "the preview's chart draws only the preview's sink"_test = [&] {
                expect(grc_compat::getBlockSinkNames(preview.chart.get()) == std::vector<std::string>{sink->blockName});
                const auto& chart = *static_cast<const charts::XYChart*>(preview.chart->raw());
                gState->waitUntil(ctx, "the drawn chart binds the preview's sink", [&chart] { return chart.signalSinkCount() == 1UZ; });
                expect(eq(chart.signalSinks().front()->name(), std::string_view(sink->blockName)));
            };

            "no other chart can find the preview's sink by the user's signal name"_test = [&] {
                const auto sinksOfUserSignal = charts::SinkRegistry::instance().findSinks([](const SignalSink& candidate) { return candidate.name() == "previewSignal" || candidate.signalName() == "previewSignal"; });
                expect(eq(sinksOfUserSignal.size(), 1UZ)) << "the user's signal names only the user's sink";
            };
        });

        registerPreviewTest("a peek at a bus shows each signal in a plot of its own and keeps those while one of its signals cannot be shown", [](ImGuiTestContext* ctx) {
            std::ignore                           = loadGraphPreviewGraph(ctx);
            const UiGraphBlock&            source = rootChild("previewSource");
            const std::vector<std::string> bus{findFirstValidPortForGraphPreview(source)->portName, "noSuchPort"};
            auto&                          model = gState->dashboard->session.graphModel;
            graphPreviews().peekAt(model, source.blockUniqueName, bus, std::chrono::steady_clock::now());
            expect(eq(graphPreviews().peeks.size(), 2UZ) >> fatal) << "a plot for each signal of the bus";
            expect(graphPreviews().peeks.front().has_value() && !graphPreviews().peeks.back().has_value() >> fatal) << "the port that cannot be shown has none";
            const std::uint64_t shownId = graphPreviews().peeks.front()->id;
            graphPreviews().peekAt(model, source.blockUniqueName, bus, std::chrono::steady_clock::now());
            expect(graphPreviews().peeks.front().has_value() && graphPreviews().peeks.front()->id == shownId) << "the next frame keeps the shown signal's plot instead of asking for a new one";
            expect(eq(graphPreviews().peeked(source.blockUniqueName, bus).size(), 1UZ)) << "the loupe draws the one shown";
        });

        registerPreviewTest("hidden blocks are not included in yaml serialization", [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            auto&         editor = loadGraphPreviewGraph(ctx);
            UiGraphBlock& source = rootChild("previewSource");

            editor.selectBlock(source);
            graphPreviews().setChartKind(graphModel(), graphPreviewIdOfTarget(source), GraphPreviewChartKind::Frequency);
            const std::uint64_t previewId = graphPreviewIdOfTarget(source);
            waitUntilGraphPreviewIsConnected(ctx, previewId);

            const auto expectOnlyVisibleBlocksAreSerialized = [](const gr::property_map& serializedGraph) { // NOSONAR test lambda length
                const auto blocksView      = serializedGraph.get_if<gr::TensorView<gr::pmt::Value>>("blocks");
                const auto connectionsView = serializedGraph.get_if<gr::TensorView<gr::pmt::Value>>("connections");
                expect(blocksView.has_value() && connectionsView.has_value()) << fatal << "the serialized graph has blocks and connections";

                std::set<std::string, std::less<>> serializedBlockNames;
                for (const gr::pmt::Value& blockValue : blocksView->owned()) {
                    const auto        block     = blockValue.value_or(gr::property_map{});
                    const std::string blockName = block.value_or<std::string>("name", {});
                    expect(!gr::getProperty<bool>(block, "parameters", "ui_constraints", kHiddenBlockUiConstraintsKey).value_or(false)) << blockName << " is hidden but was serialized";
                    serializedBlockNames.insert(blockName);
                }
                expect(serializedBlockNames.contains("previewSource") && serializedBlockNames.contains("previewUserSink")) << "regular blocks were serialized";

                bool regularEdgeConnectionsAreSerialized = false;
                for (const gr::pmt::Value& connection : connectionsView->owned()) {
                    const auto        endpoints            = connection.get_if<gr::TensorView<gr::pmt::Value>>();
                    const std::string sourceBlockName      = (*endpoints)[0UZ].value_or(std::string{});
                    const std::string destinationBlockName = (*endpoints)[2UZ].value_or(std::string{});
                    regularEdgeConnectionsAreSerialized |= sourceBlockName == "previewSource" && destinationBlockName == "previewUserSink";
                    expect(serializedBlockNames.contains(sourceBlockName) && serializedBlockNames.contains(destinationBlockName)) << std::format("the connection {} -> {} has an unknown endpoint", sourceBlockName, destinationBlockName);
                }
                expect(regularEdgeConnectionsAreSerialized);
            };

            "save dashboard as"_test = [&] { expectOnlyVisibleBlocksAreSerialized(gState->dashboard->serialise().second); };

            "YAML tab in the flowgraph"_test = [&] {
                std::string& grc = graphModel().localFlowgraphGrc;
                grc.clear();
                ctx->SetRef("Test Window");
                ctx->ItemClick("**/Local - YAML");
                gState->waitUntil(ctx, "graph yaml is visible", [&grc] { return !grc.empty(); });
                expect(graphPreviewBlock(previewId, GraphPreviewBlockRole::Sink) != nullptr) << fatal << "preview blocks still exist";
                const auto serializedGraph = gr::pmt::yaml::deserialize(grc);
                expect(serializedGraph.has_value()) << fatal;
                expectOnlyVisibleBlocksAreSerialized(*serializedGraph);
                ctx->ItemClick("**/Local");
            };
        });

        registerPreviewTest("An input port is previewed with the output port which feeds it", [](ImGuiTestContext* ctx) {
            auto&               editor   = loadGraphPreviewGraph(ctx);
            UiGraphBlock&       userSink = rootChild("previewUserSink");
            const UiGraphBlock& source   = rootChild("previewSource");

            editor.selectBlock(userSink);
            const std::uint64_t previewId = graphPreviewIdOfTarget(userSink);
            waitUntilGraphPreviewIsConnected(ctx, previewId);
            expect(findFirstValidPortForGraphPreview(userSink)->portDirection == gr::PortDirection::INPUT);
            expect(sourcePortOfIncomingEdgeOfBlock(graphPreviewBlock(previewId, GraphPreviewBlockRole::Sink)).ownerBlock == &source);
        });

        registerPreviewTest("A preview of an output port also shows the signal of the first input port of the same type, in the same chart", [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            using enum GraphPreviewBlockRole;
            using enum GraphPreviewChartKind;
            auto& editor = loadGraphPreviewGraph(ctx);

            editor.selectBlock(rootChild("previewCopy"));
            const std::uint64_t timeId = graphPreviewIdOfTarget(rootChild("previewCopy"));
            waitUntilGraphPreviewSinksAreConnected(ctx, timeId, 2UZ);

            // looked up again after every wait, as an update of the graph model may replace the ports of a block
            const auto previewedPorts = [] {
                std::vector<const UiGraphPort*> ports = findPortsForGraphPreview(rootChild("previewCopy"));
                expect(eq(ports.size(), 2UZ)) << fatal;
                return ports;
            };
            const auto sinkOfPreviewedPort = [](std::uint64_t previewId, const UiGraphPort& port) { return graphPreviewBlock(previewId, Sink, *findOutputPortForPreviewOfPort(port)); };

            "the output port and the input port of the same type are previewed"_test = [&] {
                using enum gr::PortDirection;
                const std::vector<const UiGraphPort*> ports = previewedPorts();
                expect(ports[0UZ]->portDirection == OUTPUT);
                expect(ports[1UZ]->portDirection == INPUT);
                expect(eq(ports[0UZ]->portType, ports[1UZ]->portType));
            };

            "each previewed port feeds its own sink, the input port through the output port which feeds it, and the chart shows both"_test = [&] {
                const std::vector<const UiGraphPort*> ports      = previewedPorts();
                const UiGraphBlock*                   outputSink = sinkOfPreviewedPort(timeId, *ports[0UZ]);
                const UiGraphBlock*                   inputSink  = sinkOfPreviewedPort(timeId, *ports[1UZ]);
                expect(outputSink != nullptr && inputSink != nullptr) << fatal;
                expect(&sourcePortOfIncomingEdgeOfBlock(outputSink) == ports[0UZ]);
                expect(eq(sourcePortOfIncomingEdgeOfBlock(inputSink).ownerBlock->blockName, std::string("previewSource")));
                expect(inputSink->blockName.starts_with("previewCopy input preview")) << inputSink->blockName;
                expect(grc_compat::getBlockSinkNames(graphPreviews().findPreviewWithId(timeId)->chart.get()) == std::vector<std::string>{outputSink->blockName, inputSink->blockName});
            };

            std::uint64_t frequencyId                                                       = 0;
            "a frequency preview puts an FFT between each previewed port and its sink"_test = [&] {
                graphPreviews().setChartKind(graphModel(), timeId, Frequency);
                frequencyId = graphPreviewIdOfTarget(rootChild("previewCopy"));
                expect(frequencyId != timeId) << fatal;
                waitUntilGraphPreviewSinksAreConnected(ctx, frequencyId, 2UZ);
                expect(eq(findGraphPreviewBlocks(gatherAllGraphPreviewBlocks(graphModel()), frequencyId, Fft).size(), 2UZ));
                expect(eq(grc_compat::getBlockSinkNames(graphPreviews().findPreviewWithId(frequencyId)->chart.get()).size(), 2UZ));
                waitUntilGraphPreviewBlocksAreRemoved(ctx, timeId);
            };
        });

        registerPreviewTest("A preview shows a single port unless an input port of the same type as the previewed output port has a signal", [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            auto&             editor           = loadGraphPreviewGraph(ctx);
            const std::string unfedCopyName    = rootChild("previewUnfedCopy").blockUniqueName;
            const std::string secondSourceName = rootChild("previewSecondSource").blockUniqueName;

            "an input port of another type is not previewed with the output port"_test = [&] {
                UiGraphBlock& source = rootChild("previewSource");
                expect(eq(findPortsForGraphPreview(source).size(), 1UZ));
                editor.selectBlock(source);
                const std::uint64_t previewId = graphPreviewIdOfTarget(source);
                waitUntilGraphPreviewSinksAreConnected(ctx, previewId, 1UZ);
            };

            std::uint64_t unfedId                                                   = 0;
            "an input port of the same type without a source is not previewed"_test = [&] {
                UiGraphBlock& unfedCopy = rootChild("previewUnfedCopy");
                expect(eq(findPortsForGraphPreview(unfedCopy).size(), 1UZ));
                editor.selectBlock(unfedCopy);
                unfedId = graphPreviewIdOfTarget(unfedCopy);
                waitUntilGraphPreviewSinksAreConnected(ctx, unfedId, 1UZ);
            };

            "connecting the input port adds its signal to the preview"_test = [&] {
                const auto owners = editor.ownersForRoot();
                expect(owners.has_value()) << fatal;
                gr::property_map edgeData = emplaceEdgeData(secondSourceName, "out", unfedCopyName, "in");
                edgeData.insert_or_assign(std::string_view(gr::message::key::kTargetGraph), owners->graph);
                graphModel().sendMessage(makeMessage(gr::message::Command::Set, owners->scheduler, std::string(gr::scheduler::property::kEmplaceEdge), std::move(edgeData)));
                gState->waitUntil(ctx, "the preview is recreated", [&unfedCopyName, unfedId] {
                    const GraphPreview* preview = graphPreviews().findPreviewOfBlock(unfedCopyName);
                    return preview != nullptr && preview->id != unfedId;
                });
                const std::uint64_t fedId = graphPreviews().findPreviewOfBlock(unfedCopyName)->id;
                waitUntilGraphPreviewSinksAreConnected(ctx, fedId, 2UZ);
                waitUntilGraphPreviewBlocksAreRemoved(ctx, unfedId);
            };
        });

        registerPreviewTest("The previews of the most recently selected blocks are kept, each in a fixed slot", [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            constexpr std::size_t kMaxCount                               = 2UZ;
            LookAndFeel::mutableInstance().flowgraph.graphPreviewMaxCount = kMaxCount;
            auto&         editor                                          = loadGraphPreviewGraph(ctx);
            UiGraphBlock& first                                           = rootChild("previewSource");
            UiGraphBlock& second                                          = rootChild("previewSecondSource");
            UiGraphBlock& third                                           = rootChild("previewComplexSource");
            const auto    targets                                         = [] { return graphPreviews().previewPool | std::views::transform([](const std::optional<GraphPreview>& slot) { return slot ? slot->targetBlockUniqueName : std::string(); }) | std::ranges::to<std::vector>(); };

            editor.selectBlock(first);
            const std::uint64_t firstId = graphPreviewIdOfTarget(first);
            editor.selectBlock(second);
            const std::uint64_t secondId = graphPreviewIdOfTarget(second);
            expect(targets() == std::vector{first.blockUniqueName, second.blockUniqueName}) << "new previews fill the empty slots in order";
            waitUntilGraphPreviewIsConnected(ctx, firstId);
            waitUntilGraphPreviewIsConnected(ctx, secondId);

            "a preview beyond the maximum count replaces the least recently selected one, and its hidden blocks"_test = [&] {
                editor.selectBlock(third);
                expect(eq(graphPreviews().previewPool.size(), kMaxCount));
                expect(targets() == std::vector{third.blockUniqueName, second.blockUniqueName});
                waitUntilGraphPreviewBlocksAreRemoved(ctx, firstId);
            };

            "selecting a block which has a preview keeps it in its slot, with the same hidden blocks"_test = [&] {
                const UiGraphBlock* sinkBefore = graphPreviewBlock(secondId, GraphPreviewBlockRole::Sink);
                editor.selectBlock(second);
                expect(targets() == std::vector{third.blockUniqueName, second.blockUniqueName});
                expect(eq(graphPreviewIdOfTarget(second), secondId)) << "no new preview id: no new hidden blocks requested";
                expect(graphPreviewBlock(secondId, GraphPreviewBlockRole::Sink) == sinkBefore);
            };

            "selecting a block which has a preview makes another preview the least recently selected one"_test = [&] {
                editor.selectBlock(first);
                expect(targets() == std::vector{first.blockUniqueName, second.blockUniqueName});
            };

            "a block without a previewable port gets no preview"_test = [&] {
                editor.selectBlock(rootChild("previewUnconnectedSink"));
                expect(targets() == std::vector{first.blockUniqueName, second.blockUniqueName});
            };

            "the hidden blocks of a preview closed before they arrive are removed when they arrive"_test = [&] {
                UiGraphBlock& userSink = rootChild("previewUserSink");
                gState->clearMessages();
                editor.selectBlock(userSink);
                const std::uint64_t closedId = graphPreviewIdOfTarget(userSink);
                graphPreviews().close(closedId);
                // the sink may arrive and be removed between two checks of the graph model: the replies record both
                const auto emplacedSinkOfClosedPreview = [closedId] {
                    const auto isEmplacedSink = [closedId](const gr::Message& reply) { //
                        const auto data = gr::message::data(reply);
                        return gr::message::endpoint(reply) == gr::scheduler::property::kBlockEmplaced && data && gr::getProperty<std::uint64_t>(gr::property_map(*data), "parameters", "ui_constraints", kGraphPreviewIdUiConstraintsKey) == closedId;
                    };
                    const auto reply = std::ranges::find_if(gState->collectedMessages, isEmplacedSink);
                    return reply == gState->collectedMessages.end() ? std::string() : std::string(gr::message::data(*reply)->get_if<std::string_view>("unique_name").value_or(std::string_view{}));
                };
                gState->waitUntil(ctx, "the sink of the closed preview arrived and was removed", [&emplacedSinkOfClosedPreview] {
                    const std::string sink = emplacedSinkOfClosedPreview();
                    return !sink.empty() && std::ranges::any_of(gState->collectedMessages, [&sink](const gr::Message& reply) {
                        const auto data = gr::message::data(reply);
                        return gr::message::endpoint(reply) == gr::scheduler::property::kBlockRemoved && data && data->get_if(gr::message::key::kUniqueName) == std::optional<std::string_view>(sink);
                    });
                });
            };
        });

        registerPreviewTest("A preview follows the port which its block previews, and is dropped when the block has none", [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            auto&             editor           = loadGraphPreviewGraph(ctx);
            UiGraphBlock&     twoInputSink     = rootChild("previewTwoInputSink");
            UiGraphBlock&     firstSource      = rootChild("previewSource");
            const std::string twoInputSinkName = twoInputSink.blockUniqueName;
            const std::string firstSourceName  = firstSource.blockUniqueName;
            const std::string firstSourcePort  = findFirstValidPortForGraphPreview(firstSource)->portName;
            const std::string secondSourceName = rootChild("previewSecondSource").blockUniqueName;

            const auto previewOfTwoInputSink  = [&twoInputSinkName] { return graphPreviews().findPreviewOfBlock(twoInputSinkName); };
            const auto waitUntilPreviewedFrom = [ctx, &previewOfTwoInputSink](const std::string& sourceName) {
                gState->waitUntil(ctx, std::format("the preview shows the signal of {}", sourceName), [&previewOfTwoInputSink, &sourceName] {
                    const GraphPreview* preview = previewOfTwoInputSink();
                    const UiGraphBlock* sink    = preview != nullptr ? graphPreviewBlock(preview->id, GraphPreviewBlockRole::Sink) : nullptr;
                    const UiGraphEdge*  edge    = sink != nullptr ? incomingEdgeOf(*sink) : nullptr;
                    return preview != nullptr && preview->chart != nullptr && edge != nullptr && edge->edgeSourcePort->ownerBlock->blockUniqueName == sourceName;
                });
                return previewOfTwoInputSink()->id;
            };

            editor.selectBlock(twoInputSink);
            const std::uint64_t secondInputId = waitUntilPreviewedFrom(secondSourceName);

            "an edge to an earlier input port moves the preview to it"_test = [&] {
                const auto owners = editor.ownersForRoot();
                expect(owners.has_value()) << fatal;
                gr::property_map edgeData = emplaceEdgeData(firstSourceName, firstSourcePort, twoInputSinkName, "first");
                edgeData.insert_or_assign(std::string_view(gr::message::key::kTargetGraph), owners->graph);
                graphModel().sendMessage(makeMessage(gr::message::Command::Set, owners->scheduler, std::string(gr::scheduler::property::kEmplaceEdge), std::move(edgeData)));
                expect(waitUntilPreviewedFrom(firstSourceName) != secondInputId) << "a new preview id";
                waitUntilGraphPreviewBlocksAreRemoved(ctx, secondInputId);
            };

            "deleting the block which feeds the previewed port moves the preview to the next port with a source"_test = [&] {
                const std::uint64_t firstInputId = previewOfTwoInputSink()->id;
                editor.requestBlockDeletion(firstSourceName);
                std::ignore = waitUntilPreviewedFrom(secondSourceName);
                waitUntilGraphPreviewBlocksAreRemoved(ctx, firstInputId);
            };

            "deleting the block which feeds the last port with a source drops the preview"_test = [&] {
                const std::uint64_t previewId = previewOfTwoInputSink()->id;
                editor.requestBlockDeletion(secondSourceName);
                gState->waitUntil(ctx, "the preview is dropped", [&previewOfTwoInputSink] { return previewOfTwoInputSink() == nullptr; });
                waitUntilGraphPreviewBlocksAreRemoved(ctx, previewId);
            };
        });

        registerPreviewTest(
            "The carousel buttons cycle through the chart kinds available for a preview, and the context menu closes it",
            [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto&         editor = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source = rootChild("previewSource");

                editor.selectBlock(source);
                const std::uint64_t timeId = graphPreviewIdOfTarget(source);
                waitUntilGraphPreviewIsConnected(ctx, timeId);
                waitUntilBlockPanelIsOpenAndStays(ctx, editor);

                const auto clickNextChartKindButton     = [ctx](std::uint64_t previewId) { ctx->ItemClick(std::format("**/{}", gr::od::detail::graphPreviewNextChartKindButtonLabel(previewId)).c_str()); };
                const auto clickPreviousChartKindButton = [ctx](std::uint64_t previewId) { ctx->ItemClick(std::format("**/{}", gr::od::detail::graphPreviewPreviousChartKindButtonLabel(previewId)).c_str()); };

                std::uint64_t frequencyId                                                                                   = 0;
                "next switches to Frequency and recreates the hidden blocks with an FFT between the port and the sink"_test = [&] {
                    clickNextChartKindButton(timeId);
                    frequencyId = graphPreviewIdOfTarget(source);
                    expect(frequencyId != timeId) << fatal;
                    expect(graphPreviews().findPreviewOfBlock(source.blockUniqueName)->chartKind == GraphPreviewChartKind::Frequency);
                    waitUntilGraphPreviewIsConnected(ctx, frequencyId);
                    const UiGraphBlock* fft = graphPreviewBlock(frequencyId, GraphPreviewBlockRole::Fft);
                    expect(sourcePortOfIncomingEdgeOfBlock(fft).ownerBlock == &source);
                    expect(sourcePortOfIncomingEdgeOfBlock(graphPreviewBlock(frequencyId, GraphPreviewBlockRole::Sink)).ownerBlock == fft);
                    waitUntilGraphPreviewBlocksAreRemoved(ctx, timeId);
                };

                "next switches from Frequency to Spectrogram"_test = [&] {
                    const std::string                     sinkUniqueName = graphPreviewBlock(frequencyId, GraphPreviewBlockRole::Sink)->blockUniqueName;
                    const std::shared_ptr<gr::BlockModel> frequencyChart = graphPreviews().findPreviewWithId(frequencyId)->chart;
                    clickNextChartKindButton(frequencyId);
                    expect(graphPreviews().findPreviewWithId(frequencyId) != nullptr) << fatal << "same preview ID indicates that the optimization where blocks don't have to be reinstantiated is working";
                    expect(graphPreviews().findPreviewWithId(frequencyId)->chartKind == GraphPreviewChartKind::Spectrogram);
                    gState->waitUntil(ctx, "chart gets replaced", [frequencyId, &frequencyChart] { return graphPreviews().findPreviewWithId(frequencyId)->chart != frequencyChart; });
                    const GraphPreview preview = *graphPreviews().findPreviewWithId(frequencyId);
                    expect(preview.chart->typeName().contains("WaterfallPlot"));
                    expect(grc_compat::getBlockSinkNames(preview.chart.get()) == grc_compat::getBlockSinkNames(frequencyChart.get()));
                    expect(eq(graphPreviewBlock(frequencyId, GraphPreviewBlockRole::Sink)->blockUniqueName, sinkUniqueName));
                };

                std::uint64_t wrappedTimeId                                                                 = 0;
                "a float signal offers no complex view, so next wraps around from Spectrogram to Time"_test = [&] {
                    clickNextChartKindButton(frequencyId);
                    wrappedTimeId = graphPreviewIdOfTarget(source);
                    expect(graphPreviews().findPreviewWithId(wrappedTimeId)->chartKind == GraphPreviewChartKind::Time) << fatal;
                    waitUntilGraphPreviewIsConnected(ctx, wrappedTimeId);
                };

                std::uint64_t spectrogramId                                                      = 0;
                "previous skips the complex view and wraps around from Time to Spectrogram"_test = [&] {
                    clickPreviousChartKindButton(wrappedTimeId);
                    spectrogramId = graphPreviewIdOfTarget(source);
                    expect(graphPreviews().findPreviewWithId(spectrogramId)->chartKind == GraphPreviewChartKind::Spectrogram) << fatal;
                    waitUntilGraphPreviewIsConnected(ctx, spectrogramId);
                };

                "Close preview removes the preview and its hidden blocks"_test = [&] {
                    openGraphPreviewContextMenuInDock(ctx, spectrogramId);
                    ctx->ItemClick(std::format("**/{}", kGraphPreviewCloseMenuItem).c_str());
                    ctx->SetRef("Test Window");
                    expect(eq(graphPreviews().previewCount(), 0UZ));
                    waitUntilGraphPreviewBlocksAreRemoved(ctx, spectrogramId);
                };
            },
            GraphPreviewStyle::BottomDock);

        registerPreviewTest(
            "A preview in the dock shows its close button while hovered, and a double-click on it focuses its block",
            [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto&         editor = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source = rootChild("previewSource");
                UiGraphBlock& other  = rootChild("previewSecondSource");

                editor.selectBlock(source);
                const std::uint64_t sourceId = graphPreviewIdOfTarget(source);
                editor.selectBlock(other);
                const std::uint64_t otherId = graphPreviewIdOfTarget(other);
                waitUntilGraphPreviewIsConnected(ctx, sourceId);
                waitUntilBlockPanelIsOpenAndStays(ctx, editor);
                expect(isGraphPreviewDockShown()) << fatal;

                "double-clicking a preview focuses its block without selecting it"_test = [&] {
                    expect(graphModel().selectedBlock == &other) << fatal;
                    doubleClickPreviewArea(ctx, sourceId);
                    waitForSettledView(ctx, editor);
                    expectBlockCenteredAtDefaultZoom(editor, "previewSource");
                    expect(graphModel().selectedBlock == &other);
                    editor.makeCurrent();
                    expect(!ax::NodeEditor::IsNodeSelected(ax::NodeEditor::NodeId(&source)));
                    expect(graphPreviews().previewPool[1UZ].has_value() && graphPreviews().previewPool[1UZ]->id == otherId) << "the previews keep their slots";
                };

                "hovering a preview shows its close button, which closes it"_test = [&] {
                    const std::string closeButton  = std::format("**/{}", gr::od::detail::graphPreviewCloseButtonLabel(otherId));
                    const auto        hoverPreview = [ctx](std::uint64_t previewId) { ctx->MouseMoveToPos(ctx->ItemInfo(std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(previewId)).c_str()).RectFull.GetCenter()); };
                    hoverPreview(sourceId);
                    expect(!ctx->ItemExists(closeButton.c_str())) << "no close button while another preview is hovered";
                    hoverPreview(otherId);
                    expect(ctx->ItemExists(closeButton.c_str())) << fatal;
                    ctx->ItemClick(closeButton.c_str());
                    expect(graphPreviews().findPreviewWithId(otherId) == nullptr);
                    waitUntilGraphPreviewBlocksAreRemoved(ctx, otherId);
                };
            },
            GraphPreviewStyle::BottomDock);

        registerPreviewTest(
            "Double-clicking a docked preview of a block in a closed subgraph opens the subgraph and focuses the block",
            [](ImGuiTestContext* ctx) {
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                ctx->SetRef("Test Window");

                gState->enterSubgraphEditor();
                FlowgraphEditor&  subgraphEditor      = gState->flowgraphPage.currentEditor();
                const std::string subgraphUniqueName  = gState->currentRootBlock().blockUniqueName;
                UiGraphBlock&     generator           = rootChild("subgraphSignalGenerator");
                const std::string generatorUniqueName = generator.blockUniqueName;
                subgraphEditor.selectBlock(generator);
                const std::uint64_t previewId = graphPreviewIdOfTarget(generator);
                waitUntilGraphPreviewIsConnected(ctx, previewId);

                gState->flowgraphPage.popEditor();
                expect(eq(gState->flowgraphPage.editorCount(), 1UZ)) << fatal;
                gState->waitUntil(ctx, "the dock keeps the preview of a block in a subgraph which is no longer open", [] { return isGraphPreviewDockShown(); });
                expect(graphPreviews().findPreviewWithId(previewId) != nullptr) << fatal;

                doubleClickPreviewArea(ctx, previewId);
                expect(eq(gState->flowgraphPage.editorCount(), 2UZ)) << fatal;
                FlowgraphEditor& reopenedEditor = gState->flowgraphPage.currentEditor();
                expect(eq(gState->currentRootBlock().blockUniqueName, subgraphUniqueName));
                waitForSettledView(ctx, reopenedEditor);
                expectBlockCenteredAtDefaultZoom(reopenedEditor, "subgraphSignalGenerator");
                expect(graphPreviews().findPreviewOfBlock(generatorUniqueName) != nullptr);
            },
            GraphPreviewStyle::BottomDock);

        registerPreviewTest("A preview opens over the canvas below its block: no block moves or grows, and the graph is not laid out again", [](ImGuiTestContext* ctx) {
            auto&         editor    = loadGraphPreviewGraph(ctx);
            UiGraphBlock& source    = rootChild("previewSource");
            const auto    nodeRects = [&editor] { return gState->blocks() | std::views::filter([](const auto& block) { return !block->isHidden(); }) | std::views::transform([&editor](const auto& block) { return editor.nodeRectInCanvas(*block); }) | std::ranges::to<std::vector>(); };
            const auto    sameRects = [](const std::vector<ImRect>& first, const std::vector<ImRect>& second) { return std::ranges::equal(first, second, [](const ImRect& a, const ImRect& b) { return a.Min.x == b.Min.x && a.Min.y == b.Min.y && a.Max.x == b.Max.x && a.Max.y == b.Max.y; }); };
            const auto    before    = nodeRects();
            const auto    structure = editor._layoutStructure;

            editor.selectBlock(source);
            const std::uint64_t previewId = graphPreviewIdOfTarget(source);
            waitUntilGraphPreviewIsConnected(ctx, previewId);
            ctx->Yield(3);
            waitForSettledView(ctx, editor);

            expect(eq(editor._layoutStructure, structure)) << "the preview's hidden blocks do not count as an edit";
            expect(sameRects(nodeRects(), before)) << "every block keeps its place and size";
            const ImRect previewArea = ctx->ItemInfo(std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(previewId)).c_str()).RectFull;
            editor.makeCurrent();
            const ImRect sourceOnScreen(ax::NodeEditor::CanvasToScreen(editor.nodeRectInCanvas(source).Min), ax::NodeEditor::CanvasToScreen(editor.nodeRectInCanvas(source).Max));
            expect(previewArea.GetWidth() > 0.f && !sourceOnScreen.Overlaps(previewArea)) << "the preview is drawn beside its block, not inside it";

            ctx->MouseMoveToPos(previewArea.GetCenter());
            ctx->MouseClick(ImGuiMouseButton_Left);
            ctx->Yield(2);
            expect(graphPreviews().findPreviewOfBlock(source.blockUniqueName) != nullptr) << "a click in the preview keeps it open";
            expect(editor._editPaneContext.selectedBlock() == &source) << "and keeps its block selected";
        });

        registerPreviewTest("A preview of a block by the block panel stays on the canvas, clear of the panel", [](ImGuiTestContext* ctx) {
            auto&         editor = loadGraphPreviewGraph(ctx);
            UiGraphBlock& sink   = rootChild("previewUserSink");
            editor.selectBlock(sink);
            waitUntilBlockPanelIsOpenAndStays(ctx, editor);
            const std::uint64_t previewId = graphPreviewIdOfTarget(sink);
            waitUntilGraphPreviewIsConnected(ctx, previewId);
            ctx->Yield(3);

            const ImGuiWindow* panel = ctx->GetWindowByRef("//BlockControlsPanel");
            expect(panel != nullptr && panel->Active) << fatal << "the block panel is open";

            // the block ends just left of the panel: a preview as wide as the block or wider would reach into it
            auto*        context = imw::node_editor::toEditorContextInternal(editor._editorPtr);
            const ImRect view    = context->GetViewRect();
            const float  zoom    = context->GetRect().GetWidth() / view.GetWidth();
            const float  shift   = editor.nodeRectInCanvas(sink).Max.x - view.Min.x - (panel->Rect().Min.x - 10.f - context->GetRect().Min.x) / zoom;
            context->NavigateTo(ImRect(view.Min + ImVec2{shift, 0.f}, view.Max + ImVec2{shift, 0.f}), true, 0.f);
            waitForSettledView(ctx, editor);

            const ImRect previewArea = ctx->ItemInfo(std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(previewId)).c_str()).RectFull;
            expect(previewArea.GetWidth() > 0.f) << fatal << "the preview is shown";
            expect(!previewArea.Overlaps(panel->Rect())) << "the preview keeps clear of the block panel";
        });

        registerPreviewTest("A preview below its block shows its close button while hovered, which closes it without reopening it", [](ImGuiTestContext* ctx) {
            auto&         editor = loadGraphPreviewGraph(ctx);
            UiGraphBlock& source = rootChild("previewSource");
            editor.selectBlock(source);
            const std::uint64_t previewId = graphPreviewIdOfTarget(source);
            waitUntilGraphPreviewIsConnected(ctx, previewId);

            const std::string closeButton = std::format("**/{}", gr::od::detail::graphPreviewCloseButtonLabel(previewId));
            ctx->MouseMove(std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(previewId)).c_str(), ImGuiTestOpFlags_NoCheckHoveredId);
            expect(ctx->ItemExists(closeButton.c_str())) << fatal;
            ctx->ItemClick(closeButton.c_str());
            expect(graphPreviews().findPreviewOfBlock(source.blockUniqueName) == nullptr) << "clicking the close button does not select the block, which would preview it again";
            waitUntilGraphPreviewBlocksAreRemoved(ctx, previewId);
        });

        registerPreviewTest("switching away from the flowgraph page or disabling graph previews should cause the graph preview blocks to be erased from the graph altogether, after a delay", [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            auto&         editor = loadGraphPreviewGraph(ctx);
            UiGraphBlock& source = rootChild("previewSource");
            // note that we can pass the current time point to updateGraphPreviews(), so we can fake time passing and the test doesn't actually have to wait the graphPreviewRemovalDelaySeconds
            const auto delay = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(LookAndFeel::instance().flowgraph.graphPreviewRemovalDelaySeconds));

            "the previews are removed after the delay time is up"_test = [&] {
                editor.selectBlock(source);
                const std::uint64_t previewId = graphPreviewIdOfTarget(source);
                waitUntilGraphPreviewIsConnected(ctx, previewId);
                gState->flowgraphPage.updateGraphPreviews(gState->flowgraphPage._graphPreviewsLastShown + delay);
                expect(graphPreviews().findPreviewWithId(previewId) != nullptr);
                gState->flowgraphPage.updateGraphPreviews(gState->flowgraphPage._graphPreviewsLastShown + delay + std::chrono::seconds(1));
                expect(eq(graphPreviews().previewCount(), 0UZ));
                waitUntilGraphPreviewBlocksAreRemoved(ctx, previewId);
            };

            "if graph previews are disabled then the previews are eventually removed and new ones can't be added"_test = [&] {
                editor.selectBlock(source);
                const std::uint64_t previewId = graphPreviewIdOfTarget(source);
                waitUntilGraphPreviewIsConnected(ctx, previewId);
                LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle = GraphPreviewStyle::Disabled;
                waitUntilGraphPreviewBlocksAreRemoved(ctx, previewId);
                expect(eq(graphPreviews().previewCount(), 0UZ));
                editor.selectBlock(source);
                expect(eq(graphPreviews().previewCount(), 0UZ));
            };
        });

        registerPreviewTest(
            "axis adjustment submenus for graph previews",
            [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto&         editor = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source = rootChild("previewSource");
                editor.selectBlock(source);
                const std::uint64_t previewId = graphPreviewIdOfTarget(source);
                waitUntilGraphPreviewIsConnected(ctx, previewId);
                waitUntilBlockPanelIsOpenAndStays(ctx, editor);

                const auto chart = [previewId] {
                    const GraphPreview* preview = graphPreviews().findPreviewWithId(previewId);
                    return preview != nullptr && preview->chart != nullptr ? static_cast<charts::XYChart*>(preview->chart->raw()) : nullptr;
                };
                gState->waitUntil(ctx, "the preview chart has been drawn", [&chart] { return chart() != nullptr && chart()->lastDrawnAxisRange(ImAxis_X1).has_value(); });
                const auto openXAxisMenu = [ctx, previewId] {
                    openGraphPreviewContextMenuInDock(ctx, previewId);
                    ctx->ItemClick(std::format("**/{}", charts::axisAdjustmentMenuLabel(charts::AxisKind::X, 0UZ, 1UZ)).c_str());
                    ctx->SetRef(getFrontmostPopupID(ctx));
                };
                const auto isDisabled = [ctx](const char* item) { return (ctx->ItemInfo(std::format("**/{}", item).c_str()).ItemFlags & ImGuiItemFlags_Disabled) != 0; };

                "axis adjustment spinners should be mutually exclusive with autofit"_test = [&] {
                    expect(chart()->x_auto_scale.value[0]) << fatal;
                    openXAxisMenu();
                    expect(isDisabled("##min"));
                    expect(isDisabled("##width"));
                };

                "show label button"_test = [&] {
                    using enum charts::AxisPlacement;
                    expect(chart()->axisDecoration(charts::AxisKind::X).placement == Canvas) << "the X axis label is shown in the canvas by default";
                    expect(chart()->axisDecoration(charts::AxisKind::Y).placement == None) << "the Y axis has no label by default";
                    ctx->ItemClick("**/show label");
                    expect(chart()->axisDecoration(charts::AxisKind::X).placement == None);
                    ctx->ItemClick("**/show label");
                    expect(chart()->axisDecoration(charts::AxisKind::X).placement == Canvas);
                };

                "disabling autofit keeps the axis range and enables the spinners"_test = [&] {
                    ctx->ItemClick("**/auto-fit");
                    expect(!chart()->x_auto_scale.value[0]);
                    const std::optional<ImPlotRange> range = chart()->lastDrawnAxisRange(ImAxis_X1);
                    expect(range.has_value()) << fatal;
                    expect(eq(chart()->x_min.value[0], range->Min));
                    expect(eq(chart()->x_max.value[0], range->Max));
                    expect(!isDisabled("##min"));
                    expect(!isDisabled("##width"));
                };

                "the width spinner widens the axis range without moving its min"_test = [&] {
                    const double minBefore   = chart()->x_min.value[0];
                    const double widthBefore = chart()->x_max.value[0] - chart()->x_min.value[0];
                    ctx->ItemClick("**/\uf0fe##width_inc");
                    expect(eq(chart()->x_min.value[0], minBefore));
                    expect(gt(chart()->x_max.value[0] - chart()->x_min.value[0], widthBefore));
                };

                "autofit"_test = [&] {
                    ctx->ItemClick("**/auto-fit");
                    expect(chart()->x_auto_scale.value[0]);
                    ctx->PopupCloseAll();
                    ctx->SetRef("Test Window");
                };
            },
            GraphPreviewStyle::BottomDock);

        registerPreviewTest(
            "The signals of a preview share a Y axis if their quantity and unit match, else each Y axis has its own adjustment submenu",
            [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                using enum charts::AxisKind;
                using enum charts::AxisPlacement;
                auto& editor = loadGraphPreviewGraph(ctx);
                editor.selectBlock(rootChild("previewCopy"));
                const std::uint64_t previewId = graphPreviewIdOfTarget(rootChild("previewCopy"));
                waitUntilGraphPreviewSinksAreConnected(ctx, previewId, 2UZ);
                waitUntilBlockPanelIsOpenAndStays(ctx, editor);

                const auto chart           = [previewId] { return static_cast<charts::XYChart*>(graphPreviews().findPreviewWithId(previewId)->chart->raw()); };
                const auto drawnYAxisCount = [&chart] { return chart()->lastDrawnAxisIndices(Y).size(); };
                const auto closeMenus      = [ctx] {
                    ctx->PopupCloseAll();
                    ctx->SetRef("Test Window");
                };

                "signals with the same quantity and unit share one Y axis, which has an unnumbered submenu"_test = [&] {
                    gState->waitUntil(ctx, "the preview chart has drawn both signals", [&chart] { return chart()->signalSinkCount() == 2UZ && chart()->lastDrawnAxisRange(ImAxis_Y1).has_value(); });
                    expect(eq(drawnYAxisCount(), 1UZ));
                    openGraphPreviewContextMenuInDock(ctx, previewId);
                    expect(ctx->ItemExists(std::format("**/{}", charts::axisAdjustmentMenuLabel(Y, 0UZ, 1UZ)).c_str()));
                    closeMenus();
                };

                "a signal with another unit gets its own Y axis, and each Y axis its own numbered submenu"_test = [&] {
                    const UiGraphPort*  inputPortSource = findOutputPortForPreviewOfPort(*findPortsForGraphPreview(rootChild("previewCopy")).at(1UZ));
                    const UiGraphBlock* inputSink       = graphPreviewBlock(previewId, GraphPreviewBlockRole::Sink, *inputPortSource);
                    expect(inputSink != nullptr) << fatal;
                    graphModel().sendMessage(makeMessage(gr::message::Command::Set, inputSink->blockUniqueName, std::string(gr::block::property::kSetting), {{"signal_unit", std::string("V")}}));
                    gState->waitUntil(ctx, "the chart draws a second Y axis", [&drawnYAxisCount] { return drawnYAxisCount() == 2UZ; });

                    openGraphPreviewContextMenuInDock(ctx, previewId);
                    expect(ctx->ItemExists(std::format("**/{}", charts::axisAdjustmentMenuLabel(Y, 0UZ, 2UZ)).c_str()));
                    ctx->ItemClick(std::format("**/{}", charts::axisAdjustmentMenuLabel(Y, 1UZ, 2UZ)).c_str());
                    ctx->SetRef(getFrontmostPopupID(ctx));
                    expect(chart()->axisDecoration(Y, 1UZ).placement == None) << fatal << "the second Y axis hides its label like the first";
                    ctx->ItemClick("**/show label");
                    expect(chart()->axisDecoration(Y, 1UZ).placement == Canvas);
                    expect(chart()->axisDecoration(Y, 0UZ).placement == None) << "the submenu of the second Y axis leaves the first one alone";
                    closeMenus();
                };
            },
            GraphPreviewStyle::BottomDock);

        registerPreviewTest(
            "compact mode keeps the graph previews docked",
            [](ImGuiTestContext* ctx) {
                auto&         editor = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source = rootChild("previewSource");
                editor.selectBlock(source);
                waitUntilGraphPreviewIsConnected(ctx, graphPreviewIdOfTarget(source));

                gState->waitUntil(ctx, "the dock is visible", [] { return isGraphPreviewDockShown(); });
                LookAndFeel::mutableInstance().compactEnterShortSide = std::numeric_limits<float>::max();
                LookAndFeel::mutableInstance().compactLeaveShortSide = std::numeric_limits<float>::max();
                gState->waitUntil(ctx, "the dock is drawn in a compact frame", [] { return gAppState.compact && isGraphPreviewDockShown(); });
                expect(effectiveGraphPreviewStyle() == GraphPreviewStyle::BottomDock);
            },
            GraphPreviewStyle::BottomDock);

        registerPreviewTest(
            "a compact dock keeps its previews side by side in one row, at most three eighths of a landscape page high",
            [](ImGuiTestContext* ctx) {
                auto&             lookAndFeel              = LookAndFeel::mutableInstance();
                const float       dockHeightOfTheme        = std::exchange(lookAndFeel.flowgraph.graphPreviewDockHeight, std::numeric_limits<float>::max());
                gr::on_scope_exit restoreDockHeight        = [&lookAndFeel, dockHeightOfTheme] { lookAndFeel.flowgraph.graphPreviewDockHeight = dockHeightOfTheme; };
                lookAndFeel.flowgraph.graphPreviewMaxCount = kMaxGraphPreviewCount;
                auto&         editor                       = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source                       = rootChild("previewSource");
                editor.selectBlock(source);
                expect(editor.isBlockHoveredOrSelected(source.blockUniqueName)) << "the block selected in the block panel highlights its docked preview";
                const std::uint64_t previewId = graphPreviewIdOfTarget(source);
                waitUntilGraphPreviewIsConnected(ctx, previewId);
                const std::string previewArea = std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(previewId));
                const auto        slotWidth   = [ctx, &previewArea] { return ctx->ItemInfo(previewArea.c_str(), ImGuiTestOpFlags_NoError).RectFull.GetWidth(); };
                const auto        dockWindow  = [] {
                    const auto dock = std::ranges::find_if(GImGui->Windows, [](const ImGuiWindow* window) { return std::string_view(window->Name).contains(kGraphPreviewDockWindowId); });
                    expect(dock != GImGui->Windows.end()) << fatal << "the dock has a window";
                    return *dock;
                };
                const auto oneOfAllSlots = [&dockWindow] { return dockWindow()->Size.x / static_cast<float>(kMaxGraphPreviewCount); };

                gState->waitUntil(ctx, "the dock is visible", [] { return isGraphPreviewDockShown(); });
                expect(le(slotWidth(), oneOfAllSlots())) << "the wide frame splits the dock into the maximum count of slots";

                LookAndFeel::mutableInstance().compactEnterShortSide = std::numeric_limits<float>::max();
                LookAndFeel::mutableInstance().compactLeaveShortSide = std::numeric_limits<float>::max();
                gState->waitUntil(ctx, "the dock is drawn in a compact frame", [] { return gAppState.compact && isGraphPreviewDockShown(); });
                ctx->Yield(2);
                expect(le(slotWidth(), oneOfAllSlots())) << "the compact dock keeps every slot in its one row";
                const auto& flowgraph = LookAndFeel::instance().flowgraph;
                expect(gt(dockWindow()->Size.y, flowgraph.compactDockMaxHeightFraction * ImGui::FindWindowByName("Test Window")->Size.y)) << "a landscape page gives the dock more than a quarter";
                expect(le(dockWindow()->Size.y, flowgraph.compactDockMaxHeightFraction * flowgraph.compactLandscapeDockGrowth * ImGui::FindWindowByName("Test Window")->Size.y));
            },
            GraphPreviewStyle::BottomDock);
    }
};

namespace gr::od::test {

/// a graph preview of it shows its first input port which has a source
struct TwoInputSink : gr::Block<TwoInputSink> {
    using Description = gr::Doc<"testing sink with two optional inputs and no output">;

    gr::PortIn<float, gr::Optional> first;
    gr::PortIn<float, gr::Optional> second;

    GR_MAKE_REFLECTABLE(TwoInputSink, first, second);

    [[nodiscard]] gr::work::Status processBulk(gr::InputSpanLike auto& firstInput, gr::InputSpanLike auto& secondInput) {
        std::ignore = firstInput.consume(firstInput.size());
        std::ignore = secondInput.consume(secondInput.size());
        return gr::work::Status::OK;
    }
};

} // namespace gr::od::test

namespace {
template<typename Registry>
void registerTestBlocks(Registry& registry) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
    registerWithIdPrefix<ImPlotSink, float, gr::DataSet<float>>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::TwoInputSink>(registry, kOpendigitizerIdPrefix);
#pragma GCC diagnostic pop
}
} // namespace

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "graphpreview";

    gr::BlockRegistry& registry = gr::globalBlockRegistry();

    registerAppBlocks(registry);
    registerTestBlocks(registry);
    registerDashboardBlocks(registry);

    "PreviewBlockTypes::create() offers each chart kind only for the signals it can show"_test = [] {
        using namespace gr::od::detail;
        using enum GraphPreviewChartKind;
        const auto timeOfFloat = PreviewBlockTypes::create(Time, "float32");
        expect(timeOfFloat.has_value()) << fatal;
        expect(!timeOfFloat->fftBlockType.has_value() && !timeOfFloat->hasImaginarySink);

        const auto frequencyOfFloat   = PreviewBlockTypes::create(Frequency, "float32");
        const auto spectrogramOfFloat = PreviewBlockTypes::create(Spectrogram, "float32");
        expect(frequencyOfFloat.has_value() && spectrogramOfFloat.has_value()) << fatal;
        expect(frequencyOfFloat->fftBlockType.has_value()) << "a spectrum needs an FFT";
        expect(frequencyOfFloat == spectrogramOfFloat) << "Frequency and Spectrogram differ only by their chart";
        expect(gr::od::detail::chartTypeForPreviewChartKind(Frequency) != gr::od::detail::chartTypeForPreviewChartKind(Spectrogram));
        expect(isDataSetPlotSinkTypeName(frequencyOfFloat->sinkBlockType)) << "the FFT emits DataSets";

        expect(!PreviewBlockTypes::create(Complex, "float32").has_value());
        const auto complexOfComplex = PreviewBlockTypes::create(Complex, "complex<float32>");
        expect(complexOfComplex.has_value()) << fatal;
        expect(complexOfComplex->hasImaginarySink);
        expect(PreviewBlockTypes::create(Time, "complex<float32>")->hasImaginarySink) << "the time view shows both parts";
        expect(defaultChartKindForPortType("complex<float32>") == Complex && defaultChartKindForPortType("float32") == Time) << "a new preview of a complex signal defaults to the complex view";

        expect(PreviewBlockTypes::create(Time, "gr::DataSet<float32>").has_value());
        expect(!PreviewBlockTypes::create(Frequency, "gr::DataSet<float32>").has_value()) << "the FFT takes streams, not DataSets";
        expect(!PreviewBlockTypes::create(Time, gr::meta::type_name<gr::property_map_view>()).has_value()) << "events are no signal";
        expect(!PreviewBlockTypes::create(Time, "an unknown type").has_value());
    };

    "chartSinkNamesForPreview() names the sinks of every previewed port, but a spectrogram only those of the first port"_test = [] {
        using namespace gr::od::detail;
        using enum GraphPreviewChartKind;
        UiGraphBlock outputSink(nullptr, nullptr);
        UiGraphBlock inputSink(nullptr, nullptr);
        outputSink.blockName = "outputSink";
        inputSink.blockName  = "inputSink";
        const std::array realPorts{GraphPreviewBlocksOfPort{.fft = nullptr, .sink = &outputSink, .hasImaginarySink = false}, GraphPreviewBlocksOfPort{.fft = nullptr, .sink = &inputSink, .hasImaginarySink = false}};
        const std::array complexPorts{GraphPreviewBlocksOfPort{.fft = nullptr, .sink = &outputSink, .hasImaginarySink = true}, GraphPreviewBlocksOfPort{.fft = nullptr, .sink = &inputSink, .hasImaginarySink = true}};

        for (const GraphPreviewChartKind chartKind : {Time, Frequency, Complex}) {
            expect(chartSinkNamesForPreview(realPorts, chartKind) == std::vector{outputSink.blockName, inputSink.blockName});
        }
        expect(chartSinkNamesForPreview(realPorts, Spectrogram) == std::vector{outputSink.blockName});

        const std::vector<std::string> outputPortNames = chartSinkNamesForPreview(std::span(complexPorts).first(1UZ), Complex);
        const std::vector<std::string> inputPortNames  = chartSinkNamesForPreview(std::span(complexPorts).last(1UZ), Complex);
        expect(eq(outputPortNames.size(), 2UZ)) << "a port with an imaginary sink shows both parts";
        expect(chartSinkNamesForPreview(complexPorts, Complex) == std::vector{outputPortNames[0UZ], outputPortNames[1UZ], inputPortNames[0UZ], inputPortNames[1UZ]});
    };

    "the maximum preview count is held between 1 and kMaxGraphPreviewCount, and the session's choice wins over the theme's"_test = [] {
        auto&             lookAndFeel  = LookAndFeel::mutableInstance();
        const auto        themeStyle   = lookAndFeel.flowgraph.graphPreviewStyle;
        const auto        themeCount   = lookAndFeel.flowgraph.graphPreviewMaxCount;
        const auto        sessionCount = gAppState.graphPreviewMaxCount;
        gr::on_scope_exit restore      = [&] {
            lookAndFeel.flowgraph.graphPreviewStyle    = themeStyle;
            lookAndFeel.flowgraph.graphPreviewMaxCount = themeCount;
            gAppState.graphPreviewMaxCount             = sessionCount;
        };
        lookAndFeel.flowgraph.graphPreviewStyle = GraphPreviewStyle::Inline;
        gAppState.graphPreviewMaxCount.reset();
        UiGraphModel  model;
        GraphPreviews previews;
        const auto    poolSizeOfMaxCount = [&](std::size_t maxCount) {
            lookAndFeel.flowgraph.graphPreviewMaxCount = maxCount;
            previews.select(model, "noSuchBlock", std::chrono::steady_clock::time_point{});
            return previews.previewPool.size();
        };
        expect(eq(poolSizeOfMaxCount(0UZ), 1UZ));
        expect(eq(poolSizeOfMaxCount(3UZ), 3UZ));
        expect(eq(poolSizeOfMaxCount(std::numeric_limits<std::size_t>::max()), kMaxGraphPreviewCount));
        gAppState.graphPreviewMaxCount = 2UZ;
        expect(eq(poolSizeOfMaxCount(3UZ), 2UZ));
        expect(eq(previews.previewCount(), 0UZ)) << "an unknown block gets no preview";
    };

    "a block whose only output is a port collection previews its first member"_test = [] {
        UiGraphModel     model;
        gr::property_map data{
            {std::pmr::string(gr::serialization_fields::kBlockUniqueName), "split#1"},
            {"name", "split"},
            {"type_name", "test::Block"},
            {std::pmr::string(gr::serialization_fields::kBlockOutputPorts), gr::property_map{{"out", gr::property_map{{"name", "out"}, {"size", gr::Size_t{2U}}, {"type", "float32"}}}}},
        };
        auto                                  block = model.makeGraphBlock(&model.rootBlock, data, "scheduler#1", "parentGraph#1");
        const std::vector<const UiGraphPort*> ports = findPortsForGraphPreview(*block);
        expect(eq(ports.size(), 1UZ)) << fatal;
        expect(eq(ports.front()->portName, std::string("out#0")));
        expect(gr::od::detail::PreviewBlockTypes::create(GraphPreviewChartKind::Time, ports.front()->portType).has_value());
    };

    // qa_subgraph.grc uses the singlethreaded simple scheduler
    std::ignore = registry.insert<gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>>();

    TestApp app(options);
    return runTestsWithFlowgraphTestState(app);
}
