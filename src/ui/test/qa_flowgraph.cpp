#include "App.hpp"
#include "FlowgraphPage.hpp"
#include "ImGuiTestApp.hpp"
#include "PropertyLimitsTarget.hpp"
#include "TestDashboardRunner.hpp"
#include "UiControlCompatibilityTarget.hpp"

#include <ToolbarView.hpp>
#include <common/LookAndFeel.hpp>
#include <components/SheetPopup.hpp>

#include <imgui_node_editor_internal.h>

#include <boost/ut.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <gnuradio-4.0/Graph_yaml_importer.hpp>
#include <gnuradio-4.0/Profiler.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/YamlPmt.hpp>
#include <set>
#include <string>
#include <utility>

#include <gnuradio-4.0/device/DeviceContext.hpp>
#include <gnuradio-4.0/testing/NullSources.hpp>

#include <Dashboard.hpp>
#include <DashboardBlocks.hpp>
#include <DashboardPage.hpp>

#include "blocks/Arithmetic.hpp"
#include "blocks/ImControlChoice.hpp"
#include "blocks/ImControlNumber.hpp"
#include "blocks/ImControlText.hpp"
#include "blocks/ImControlToggle.hpp"
#include "blocks/ImControlTrigger.hpp"
#include "blocks/ImPlotSink.hpp"
#include "blocks/ImPropertyReadout.hpp"
#include "charts/XYChart.hpp"
#include "common/ProcessorGlyphs.hpp"
#include "components/DataTypeStyle.hpp"

#include <cmrc/cmrc.hpp>

#include <memory.h>

using namespace gr::od;

CMRC_DECLARE(ui_test_assets);

using namespace boost;
using namespace boost::ut;

struct TestState : public test::TestDashboardRunner {
    FlowgraphPage flowgraphPage;
    ToolbarView   toolbar; // need to draw the toolbar since ui control blocks only do things when drawn

    ~TestState() override { TestState::onDashboardAboutToBeUnloaded(); }

    void onDashboardLoaded() override { flowgraphPage.setDashboard(dashboard.get()); }
    void onDashboardAboutToBeUnloaded() override { flowgraphPage.setDashboard(nullptr); }

    void waitForScheduler(ImGuiTestContext* ctx, std::source_location location = std::source_location::current()) override {
        test::TestDashboardRunner::waitForScheduler(ctx, location);

        // the base waits for an active scheduler, not for the inspection
        if (flowgraphPage.editorCount() == 0) {
            std::println("\tScheduler started, sending kSchedulerInspect message");
            dashboard->session.graphModel.send(gr::message::Command::Get, "", std::string(gr::scheduler::property::kSchedulerInspect));
        } else {
            std::println("\tGraph does not need inspection / it seems populated already");
        }

        waitUntil(ctx, "the scheduler inspection yields a root block", [this] { return !dashboard->session.graphModel.rootBlock.blockUniqueName.empty(); }, location);
        std::println("\tInspection succeeded, we got a root editor");
        flowgraphPage.pushEditor("rootBlock node editor", dashboard->session.graphModel, std::addressof(dashboard->session.graphModel.rootBlock));
    }

    void waitForGraphModelUpdate(ImGuiTestContext* ctx, std::size_t expectedBlockCount) {
        waitUntil(ctx, std::format("the graph has {} blocks", expectedBlockCount), [this, expectedBlockCount] { return blocks().size() == expectedBlockCount; });
    }

    void deleteBlock(const std::string& blockName) { flowgraphPage.currentEditor().requestBlockDeletion(blockName); }

    std::string nameOfFirstBlock() const {
        if (blocks().empty()) {
            return {};
        }

        return blocks()[0]->blockUniqueName;
    }

    void setFilterBlock(const UiGraphBlock* block) { flowgraphPage.currentEditor().setFilterBlock(block); }

    void drawGraph() {
        // draw it here since we can't make FlowgraphPage a friend of the GuiFunc lambda
        if (hasBlocks() && flowgraphPage.editorCount() > 0) {
            auto& editor = flowgraphPage.currentEditor();
            if (const auto graphDrawResult = editor.drawGraph(ImGui::GetContentRegionAvail()); graphDrawResult.dragConnectOverlay) {
                graphDrawResult.dragConnectOverlay->draw();
            }
        }
    }

    void enterSubgraphEditor() {
        auto& graphChildren = blocks();
        for (auto& block : graphChildren) {
            if (!block->isScheduler()) {
                continue;
            }
            expect(!block->childBlocks.empty());
            std::println("Entering subgraph editor for {} (children: {})", block->blockUniqueName, block->childBlocks.size());
            flowgraphPage.pushEditor(block->blockUniqueName, dashboard->session.graphModel, block.get());
            return;
        }
        assert(false && "No subgraph block found in graph children");
    }

    UiGraphBlock& currentRootBlock() {
        if (auto* ptr = flowgraphPage.currentEditor().rootBlock()) {
            return *ptr;
        }
        expect(false) << "flowgraph page should have an editor and some contents";
        std::unreachable();
    }
};

constexpr const char* kSimpleGraph = "connections: []\n"
                                     "blocks:\n"
                                     "  - parameters:\n"
                                     "      name: \"connectSignalGenerator\"\n"
                                     "    id: \"gr::basic::SignalGenerator<float32>\"\n"
                                     "  - parameters:\n"
                                     "      name: \"connectDataSink\"\n"
                                     "    id: \"gr::basic::DataSink<float32>\"";

TestState* gState = nullptr;

using namespace test;

struct TestApp : public test::ImGuiTestApp { // NOSONAR (more methods than authorized)
    using test::ImGuiTestApp::ImGuiTestApp;

    static constexpr std::array  kEditingButtons{"Add block...", "Add sub graph...", "Add remote signal...", "Rearrange blocks"};
    static constexpr const char* kLocalTabRef = "//Fit Window/maintabbar/Local";

    static constexpr auto fitGuiFunc = [](ImGuiTestContext*) {
        imw::Window window("Fit Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
        ImGui::SetWindowPos({0, 0});
        ImGui::SetWindowSize(ImVec2(640, 420));
        if (gState->dashboard) {
            gState->flowgraphPage.draw();
            gState->dashboard->session.receiveMessages();
        }
    };

    static void dragPinToPin(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphPort* fromPort, const UiGraphPort* toPort) {
        ctx->Yield(2); // ax::NodeEditor pin positions are not resolved until the frame after the first draw
        waitForSettledView(ctx, editor);

        editor.makeCurrent();
        ctx->Yield();
        ax::NodeEditor::NavigateToContent(0.0f);
        ctx->Yield();

        auto* editorContext = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor._editorPtr);
        auto* fromPin       = editorContext->FindPin(ax::NodeEditor::PinId(fromPort));
        auto* toPin         = editorContext->FindPin(ax::NodeEditor::PinId(toPort));
        expect(fromPin != nullptr) << fatal;
        expect(toPin != nullptr) << fatal;

        ctx->MouseTeleportToPos(ax::NodeEditor::CanvasToScreen(fromPin->m_Bounds.GetCenter()));
        ctx->Yield();
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->Yield();
        ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
        ctx->Yield();
        ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(toPin->m_Bounds.GetCenter()));
        ctx->Yield();
        ctx->MouseUp(ImGuiMouseButton_Left);
    }

    [[nodiscard]] static bool edgeExistsIn(const UiGraphBlock& graph, std::string_view sourceBlockName, std::string_view destinationPortName) {
        return std::ranges::any_of(graph.childEdges, [&](const UiGraphEdge& edge) {
            return edge.edgeSourcePort && edge.edgeSourcePort->ownerBlock && edge.edgeSourcePort->ownerBlock->blockName == sourceBlockName && //
                   edge.edgeDestinationPort && edge.edgeDestinationPort->portName == destinationPortName;
        });
    }

    [[nodiscard]] static UiGraphPort* findFirstPortOfBlock(UiGraphBlock& graph, std::string_view blockName, gr::PortDirection direction) {
        for (auto& block : graph.childBlocks) {
            if (block->blockName != blockName) {
                continue;
            }
            auto& ports = direction == gr::PortDirection::INPUT ? block->_inputPorts : block->_outputPorts;
            return ports.empty() ? nullptr : std::addressof(ports.front());
        }
        return nullptr;
    }

    static ImRect getBlockRegionCanvasSpace(FlowgraphEditor& editor, const UiGraphBlock* block) {
        editor.makeCurrent();
        const auto   nodeId   = ax::NodeEditor::NodeId(block);
        const ImVec2 position = ax::NodeEditor::GetNodePosition(nodeId);
        return ImRect(position, position + ax::NodeEditor::GetNodeSize(nodeId));
    }

    // do Yield(2) before calling this if the node was just created
    static ImVec2 nodeCentreOnScreen(FlowgraphEditor& editor, const UiGraphBlock* block) {
        const ImRect node = getBlockRegionCanvasSpace(editor, block);
        expect(node.Min.x < FLT_MAX && node.Min.y < FLT_MAX) << fatal << "the node editor does not know about this block yet";
        expect(node.GetWidth() > 0.f && node.GetHeight() > 0.f) << fatal << "the node has not been laid out yet, probably do Yield(2) in the test";
        return ax::NodeEditor::CanvasToScreen(node.GetCenter());
    }

    static void clickNode(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* block, ImGuiMouseButton button) {
        ctx->MouseMoveToPos(nodeCentreOnScreen(editor, block));
        ctx->Yield();
        ctx->MouseClick(button);
        ctx->Yield();
    }

    /// moves the mouse onto the node for real, but selects through the node editor's API: the test engine's mouse actions do not select nodes
    static void selectNode(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* block, bool addToSelection = false) {
        ctx->MouseMoveToPos(nodeCentreOnScreen(editor, block));
        ctx->Yield();
        editor.makeCurrent();
        ax::NodeEditor::SelectNode(ax::NodeEditor::NodeId(block), addToSelection);
        ctx->Yield();
    }

    [[nodiscard]] static ImGuiID frontmostPopupId() {
        const ImGuiContext& g = *GImGui;
        return g.OpenPopupStack.Size > 0 && g.OpenPopupStack.back().Window ? g.OpenPopupStack.back().Window->ID : 0;
    }

    [[nodiscard]] static ImGuiWindow* frontmostPopupWindow() {
        const ImGuiContext& g = *GImGui;
        return g.OpenPopupStack.Size > 0 ? g.OpenPopupStack.back().Window : nullptr;
    }

    static void clickInBlockContextMenu(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* block, const char* menuItem) {
        clickNode(ctx, editor, block, ImGuiMouseButton_Right);
        ctx->Yield();
        const ImGuiID contextMenuId = frontmostPopupId();
        expect(contextMenuId != 0u) << fatal << "right-clicking a block should open its context menu";
        ctx->SetRef(contextMenuId);
        ctx->ItemClick(menuItem);
        ctx->Yield();
        ctx->SetRef("Test Window");
    }

    static void openSubmenuOfBlockContextMenu(ImGuiTestContext* ctx, const char* label) {
        gState->waitUntil(ctx, "the block context menu is open", [] { return frontmostPopupId() != 0; });
        const ImGuiID contextMenuId = frontmostPopupId();
        ctx->SetRef(contextMenuId);
        ctx->ItemClick(label);
        gState->waitUntil(ctx, std::format("the submenu \"{}\" is open", label), [contextMenuId] { return frontmostPopupId() != 0 && frontmostPopupId() != contextMenuId; });
        ctx->SetRef(frontmostPopupId());
    }

    static void chooseInBlockSelector(ImGuiTestContext* ctx, const char* typeName, const char* parametrization) {
        ctx->SetRef("//New Block");
        ctx->ItemClick("**/##filterTypenameType");
        ctx->KeyCharsReplace(typeName);
        ctx->Yield();
        ctx->ItemClick(std::format("**/##{}", typeName).c_str());
        ctx->Yield();
        ctx->ItemClick(std::format("**/{}", parametrization).c_str());
        ctx->Yield();
        ctx->ItemClick("Ok");
        ctx->Yield();
        ctx->SetRef("Test Window");
    }

    static UiGraphBlock* findRootChildByName(std::string_view blockName) {
        auto& children = gState->currentRootBlock().childBlocks;
        auto  it       = std::ranges::find(children, blockName, [](const auto& child) { return std::string_view(child->blockName); });
        return it == children.end() ? nullptr : it->get();
    }

    static UiGraphBlock* findRootChildByUniqueName(std::string_view uniqueName) {
        auto& children = gState->currentRootBlock().childBlocks;
        auto  it       = std::ranges::find(children, uniqueName, [](const auto& child) { return std::string_view(child->blockUniqueName); });
        return it == children.end() ? nullptr : it->get();
    }

    static UiGraphBlock* findSubgraphInCurrentRoot() {
        auto& children = gState->currentRootBlock().childBlocks;
        auto  it       = std::ranges::find_if(children, [](const auto& child) { return child->isGraph() || child->isScheduler(); });
        return it == children.end() ? nullptr : it->get();
    }

    static void requestEmplaceBlock(FlowgraphEditor& editor, std::string blockType) {
        auto owner = editor.ownersForRoot();
        expect(owner.has_value()) << fatal;

        gState->dashboard->session.graphModel.send(gr::message::Command::Set, owner->scheduler, std::string(gr::scheduler::property::kEmplaceBlock), {{"type", std::move(blockType)}, {"_targetGraph", owner->graph}});
    }

    // scattered pairs carry deliberately tangled stored positions (ui_constraints): loading neither arranges nor fits
    static std::string sourceSinkPairsGraph(std::size_t nPairs, bool scattered = false) {
        const auto  position = [scattered](std::size_t seed) { return scattered ? std::format("      ui_constraints:\n        x: {}\n        y: {}\n", static_cast<int>((seed * 389UZ) % 1300UZ), static_cast<int>((seed * 233UZ) % 900UZ)) : std::string{}; };
        std::string blocks;
        std::string connections;
        for (std::size_t i = 0UZ; i < nPairs; ++i) {
            blocks += std::format("  - id: \"gr::basic::SignalGenerator<float32>\"\n    parameters:\n      name: \"source{0}\"\n{1}"
                                  "  - id: \"gr::basic::DataSink<float32>\"\n    parameters:\n      name: \"sink{0}\"\n{2}",
                i, position(2UZ * i + 1UZ), position(2UZ * i + 2UZ));
            connections += std::format("  - [source{0}, 0, sink{0}, 0]\n", i);
        }
        return std::format("blocks:\n{}connections:\n{}", blocks, connections);
    }

    static bool allNodesAboveButtonBar(FlowgraphEditor& editor, float barPixels) {
        const auto* context      = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor._editorPtr);
        const float barTopCanvas = context->GetViewRect().Max.y - barPixels * context->GetViewRect().GetHeight() / context->GetRect().GetHeight();
        return contentBounds(editor).Max.y <= barTopCanvas;
    }

    static ImRect contentBounds(FlowgraphEditor& editor) {
        editor.makeCurrent();
        ImRect bounds(ImVec2(std::numeric_limits<float>::max(), std::numeric_limits<float>::max()), ImVec2(std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()));
        for (const auto& block : gState->blocks()) {
            const auto id       = ax::NodeEditor::NodeId(block.get());
            const auto position = ax::NodeEditor::GetNodePosition(id);
            bounds.Add(ImRect(position, position + ax::NodeEditor::GetNodeSize(id)));
        }
        return bounds;
    }

    static std::vector<ImVec2> nodePositions(FlowgraphEditor& editor) {
        editor.makeCurrent();
        std::vector<ImVec2> positions;
        for (const auto& block : gState->blocks()) {
            positions.push_back(ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(block.get())));
        }
        return positions;
    }

    static float viewZoom(FlowgraphEditor& editor) {
        const auto* context = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor._editorPtr);
        return context->GetRect().GetWidth() / context->GetViewRect().GetWidth();
    }

    static bool allNodesInView(FlowgraphEditor& editor) {
        const auto* context = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor._editorPtr);
        return context->GetViewRect().Contains(contentBounds(editor));
    }

    static void waitForSettledView(ImGuiTestContext* ctx, FlowgraphEditor& editor) {
        const auto* context      = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor._editorPtr);
        ImRect      previous     = context->GetViewRect();
        std::size_t stableFrames = 0UZ;
        while (stableFrames < 5UZ) {
            ctx->Yield();
            const ImRect current = context->GetViewRect();
            const bool   pending = editor._firstDraw || editor._rearrangeRequested || editor._fitRequested || editor._fitJustApplied || editor.graphModel()->requestedFullUpdate;
            stableFrames         = (!pending && current.Min == previous.Min && current.Max == previous.Max) ? stableFrames + 1UZ : 0UZ;
            previous             = current;
        }
    }

    // the page's editor would find blocks already arranged by the root editor's: keep only the page's
    static FlowgraphEditor& loadGraph(ImGuiTestContext* ctx, std::size_t nPairs, bool scattered = false) {
        gState->reloadFromYamlString(sourceSinkPairsGraph(nPairs, scattered));
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
        while (gState->flowgraphPage.editorCount() > 1UZ) {
            gState->flowgraphPage.popEditor();
        }
        return gState->flowgraphPage.currentEditor();
    }

    static FlowgraphEditor& loadUiControlGraph(ImGuiTestContext* ctx, const char* grc) {
        gState->flowgraphPage.showEditorControls = false; // make sure mouse can click everything within the view rect
        gState->reload(cmrc::ui_test_assets::get_filesystem(), grc, "uicontrol");
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
        ctx->SetRef("Test Window");
        auto& editor = gState->flowgraphPage.currentEditor();
        ctx->Yield(2);
        waitForSettledView(ctx, editor);
        editor.makeCurrent();
        ax::NodeEditor::NavigateToContent(0.0f);
        ctx->Yield(2);
        return editor;
    }

    static ImVec2 centerUiControlDragHandleInView(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* control) {
        const ImGuiTestItemInfo info = ctx->ItemInfo(std::format("**/{}.uiDragHandle", control->blockName).c_str());
        expect(info.ID != 0u) << fatal << "no drag handle item found for " << control->blockName;
        editor.makeCurrent();
        return ax::NodeEditor::CanvasToScreen(info.RectFull.GetCenter());
    }

    /// items drawn inside the node editor report their rectangle in canvas coordinates
    static ImRect canvasItemRect(ImGuiTestContext* ctx, const char* itemRef) {
        const ImGuiTestItemInfo info = ctx->ItemInfo(itemRef);
        expect(info.ID != 0u) << fatal << "no item found for " << itemRef;
        return info.RectFull;
    }

    static void moveMouseToCanvasItem(ImGuiTestContext* ctx, FlowgraphEditor& editor, const char* itemRef) {
        const ImRect rect = canvasItemRect(ctx, itemRef);
        editor.makeCurrent();
        ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(rect.GetCenter()));
        ctx->Yield();
    }

    static void clickCanvasItem(ImGuiTestContext* ctx, FlowgraphEditor& editor, const char* itemRef) {
        moveMouseToCanvasItem(ctx, editor, itemRef);
        ctx->MouseClick(ImGuiMouseButton_Left);
        ctx->Yield();
    }

    static void pressAndHoldUiControlDragHandle(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* control) {
        ctx->MouseTeleportToPos(centerUiControlDragHandleInView(ctx, editor, control));
        ctx->Yield();
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->Yield();
        expect(editor._blockDragConnect.has_value()) << fatal << "pressing the handle starts a drag";
        ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
    }

    static void dragUiControlDragHandleToPosition(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* control, ImVec2 dropScreenPos) {
        // the edit panel may cover the view, e.g. when releasing a drag selected a block
        editor._editPaneContext.setSelectedBlock(nullptr, nullptr);
        ctx->Yield();
        pressAndHoldUiControlDragHandle(ctx, editor, control);
        ctx->Yield();
        ctx->MouseMoveToPos(dropScreenPos);
        ctx->Yield();
        ctx->MouseUp(ImGuiMouseButton_Left);
        ctx->Yield(2); // one frame to handle the drop, one to open the popup
    }

    static ImVec2 findEmptySpotInFlowgraph(FlowgraphEditor& editor) {
        editor.makeCurrent();
        const auto*  context = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor._editorPtr);
        const ImRect view    = context->GetRect();
        for (const float fractionX : {0.9f, 0.1f, 0.5f}) {
            for (const float fractionY : {0.5f, 0.1f, 0.9f}) {
                const ImVec2 screenPos{view.Min.x + view.GetWidth() * fractionX, view.Min.y + view.GetHeight() * fractionY};
                const ImVec2 canvasPos = ax::NodeEditor::ScreenToCanvas(screenPos);
                const bool   onNode    = std::ranges::any_of(gState->blocks(), [&](const auto& block) { return getBlockRegionCanvasSpace(editor, block.get()).Contains(canvasPos); });
                if (!onNode) {
                    return screenPos;
                }
            }
        }
        expect(false) << fatal << "flowgraph view is completely full of blocks?";
        return {};
    }

    static ImGuiID rightClickBackgroundAndReturnContextMenu(ImGuiTestContext* ctx, FlowgraphEditor& editor) {
        ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor));
        ctx->Yield();
        ctx->MouseClick(ImGuiMouseButton_Right);
        ctx->Yield();
        const ImGuiID contextMenuId = frontmostPopupId();
        expect(contextMenuId != 0u) << fatal << "right-clicking the graph background should open its context menu";
        return contextMenuId;
    }

    static ImGuiID getFrontmostPopupID(ImGuiTestContext* ctx, std::source_location location = std::source_location::current()) {
        ctx->Yield();
        const ImGuiID popupId = frontmostPopupId();
        expect(popupId != 0u) << fatal << std::format("a popup should be open (requested at line {})", location.line());
        return popupId;
    }

    static std::string getTargetMapForBlock(const char* controlName) { return gState->setting(controlName, "target_map").value_or(std::string{}); }

    /// drags a selection from the top-left to the bottom-right corner; after NavigateToContent, where both are empty space and therefore clickable
    static void selectAllVisibleNodes(ImGuiTestContext* ctx, FlowgraphEditor& editor) {
        const auto*  context = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor._editorPtr);
        const ImRect view    = context->GetRect();
        const ImVec2 inset{4.f, 4.f};
        ctx->MouseTeleportToPos(view.Min + inset);
        ctx->Yield();
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
        ctx->MouseMoveToPos(view.Max - inset);
        ctx->MouseUp(ImGuiMouseButton_Left);
        ctx->Yield();
    }

    static void finishUiControlTest() {
        gState->flowgraphPage.showEditorControls = true;
        gState->stopScheduler();
    }

    /// expect()s `condition` once every setting sent to `blocks` so far, and in the frame after, has been applied
    static void expectStaysTrue(ImGuiTestContext* ctx, std::initializer_list<std::string_view> blocks, const std::function<bool()>& condition, const char* what) {
        for (const std::string_view block : blocks) {
            gState->waitUntilApplied(ctx, block);
        }
        ctx->Yield();
        for (const std::string_view block : blocks) {
            gState->waitUntilApplied(ctx, block);
        }
        expect(condition()) << what << fatal;
    }

    static void setBlockPanelAlwaysOpen(FlowgraphEditor& editor) { editor._editPaneContext.closeTime = std::chrono::system_clock::now() + std::chrono::hours(1); }

    static void openBlockPanel(ImGuiTestContext* ctx, FlowgraphEditor& editor, UiGraphBlock* block) {
        const auto owners = editor.ownersForRoot();
        expect(owners.has_value()) << fatal;
        editor._editPaneContext.targetGraph = owners->graph;
        editor._editPaneContext.setSelectedBlock(block, std::addressof(gState->dashboard->session.graphModel));
        setBlockPanelAlwaysOpen(editor);
        gState->waitUntil(ctx, "the block panel has finished opening", [&editor] { return editor._splitter.animState == components::SplitterState::State::Shown; });
    }

    static void openBlockPropertyPanelWaitMetainfo(ImGuiTestContext* ctx, FlowgraphEditor& editor, std::string_view blockName) {
        UiGraphBlock* block = findRootChildByName(blockName);
        expect(block != nullptr) << fatal << blockName << " not found";
        gState->waitUntil(ctx, "the meta information of the setting is known", [block] { return block->blockSettingsMetaInformation.contains("value"); });
        openBlockPanel(ctx, editor, block);
        ctx->SetRef("//BlockControlsPanel");
        ctx->Yield(2);
    }

    /// clicks one of the buttons which the block panel draws in place of the editor of a UI-controlled property, for example "**/Unlink##unlink_signal_name"
    static void clickLockedPropertyButton(ImGuiTestContext* ctx, FlowgraphEditor& editor, const char* buttonRef) {
        setBlockPanelAlwaysOpen(editor);
        ctx->SetRef("//BlockControlsPanel");
        ctx->ItemClick(buttonRef);
        ctx->Yield();
        ctx->SetRef("Test Window");
    }

    static void dragAndDropControlToTargetAndUsePopupAsRef(ImGuiTestContext* ctx, FlowgraphEditor& editor, std::string_view controlName, std::string_view targetName) {
        const UiGraphBlock* control = findRootChildByName(controlName);
        const UiGraphBlock* target  = findRootChildByName(targetName);
        expect(control != nullptr) << fatal << controlName << " not found";
        expect(target != nullptr) << fatal << targetName << " not found";
        dragUiControlDragHandleToPosition(ctx, editor, control, nodeCentreOnScreen(editor, target));
        ctx->SetRef(getFrontmostPopupID(ctx));
    }

    static bool isPropertyCheckboxEnabled(ImGuiTestContext* ctx, std::string_view property) {
        const ImGuiTestItemInfo info = ctx->ItemInfo(std::format("**/{}", property).c_str());
        expect(info.ID != 0u) << fatal << property << " is offered in the popup";
        return (info.ItemFlags & ImGuiItemFlags_Disabled) == 0;
    }

    static bool doesItemWithPropertyNameExist(ImGuiTestContext* ctx, std::string_view property) { return ctx->ItemExists(std::format("**/{}", property).c_str()); }

    static void closePopupWithDone(ImGuiTestContext* ctx) {
        ctx->ItemClick("**/Done");
        ctx->SetRef("Test Window");
        ctx->Yield();
    }

    static void closePopupWithEscape(ImGuiTestContext* ctx) {
        ctx->SetRef("Test Window");
        ctx->KeyPress(ImGuiKey_Escape);
        gState->waitUntil(ctx, "escape closed the popup", [] { return frontmostPopupId() == 0u; });
    }

    static bool targetMapHasExactly(const char* controlName, const std::vector<TargetEntry>& expected) {
        const auto targets = TargetMap::fromString(getTargetMapForBlock(controlName));
        return targets && targets->entries().size() == expected.size() && std::ranges::all_of(expected, [&targets](const TargetEntry& entry) { return targets->contains(entry); });
    }

    static void dragAndDropConnectToTargetAndProperty(ImGuiTestContext* ctx, FlowgraphEditor& editor, const char* controlName, const char* targetName, const char* property) {
        dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, controlName, targetName);
        ctx->ItemClick(std::format("**/{}", property).c_str());
        closePopupWithDone(ctx);
        gState->waitUntil(ctx, std::format("{} is connected to {}:{}", controlName, targetName, property), [controlName, targetName, property] {
            const auto targets = TargetMap::fromString(getTargetMapForBlock(controlName));
            return targets && targets->contains({targetName, property});
        });
    }

    static void expectBlockCenteredAtDefaultZoom(FlowgraphEditor& editor, const char* blockName, std::source_location location = std::source_location::current()) {
        const UiGraphBlock* block = findRootChildByName(blockName);
        expect(block != nullptr) << fatal;
        expect(approx(viewZoom(editor), 1.f, 1e-3f)) << std::format("jumping shows {} at 1:1 zoom (line {})", blockName, location.line());
        editor.makeCurrent();
        const auto*  context                       = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor._editorPtr);
        const auto   nodeId                        = ax::NodeEditor::NodeId(block);
        const ImVec2 blockCenter                   = ax::NodeEditor::GetNodePosition(nodeId) + ax::NodeEditor::GetNodeSize(nodeId) * 0.5f;
        const ImVec2 offsetOfCameraFromBlockCenter = blockCenter - context->GetViewRect().GetCenter();
        expect(std::abs(offsetOfCameraFromBlockCenter.x) < 2.f && std::abs(offsetOfCameraFromBlockCenter.y) < 2.f) //
            << std::format("{} centered in the view, offset ({}, {}) (line {})", blockName, offsetOfCameraFromBlockCenter.x, offsetOfCameraFromBlockCenter.y, location.line());
    }

    static GraphPreviews& graphPreviews() { return gState->flowgraphPage._graphPreviews; }

    static UiGraphModel& graphModel() { return gState->dashboard->session.graphModel; }

    /// the returned guard restores the look and feel and stops the scheduler when the test ends
    [[nodiscard]] static auto enableGraphPreviewsUntilTestEnds() {
        auto&      lookAndFeel                  = LookAndFeel::mutableInstance();
        const auto style                        = lookAndFeel.flowgraph.graphPreviewStyle;
        const auto maxCount                     = lookAndFeel.flowgraph.graphPreviewMaxCount;
        const auto compactEnterShortSide        = lookAndFeel.compactEnterShortSide;
        const auto compactLeaveShortSide        = lookAndFeel.compactLeaveShortSide;
        lookAndFeel.flowgraph.graphPreviewStyle = GraphPreviewStyle::Inline;
        return gr::on_scope_exit([&lookAndFeel, style, maxCount, compactEnterShortSide, compactLeaveShortSide] {
            lookAndFeel.flowgraph.graphPreviewStyle    = style;
            lookAndFeel.flowgraph.graphPreviewMaxCount = maxCount;
            lookAndFeel.compactEnterShortSide          = compactEnterShortSide;
            lookAndFeel.compactLeaveShortSide          = compactLeaveShortSide;
            gState->stopScheduler();
        });
    }

    static FlowgraphEditor& loadGraphPreviewGraph(ImGuiTestContext* ctx) {
        gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_graph_preview.grc", "graphpreview");
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
        ctx->SetRef("Test Window");
        auto& editor = gState->flowgraphPage.currentEditor();
        ctx->Yield(2);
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

    /// the first hidden block with the given role, which is the only one if the preview shows a single signal
    [[nodiscard]] static const UiGraphBlock* graphPreviewBlock(std::uint64_t previewId, GraphPreviewBlockRole role) {
        const std::vector<const UiGraphBlock*> blocks = findGraphPreviewBlocks(gatherAllGraphPreviewBlocks(graphModel()), previewId, role);
        return blocks.empty() ? nullptr : blocks.front();
    }

    [[nodiscard]] static std::vector<const UiGraphBlock*> graphPreviewSinks(std::uint64_t previewId) { return findGraphPreviewBlocks(gatherAllGraphPreviewBlocks(graphModel()), previewId, GraphPreviewBlockRole::Sink); }

    [[nodiscard]] static const UiGraphBlock* graphPreviewBlock(std::uint64_t previewId, GraphPreviewBlockRole role, const UiGraphPort& source) { return findGraphPreviewBlock(gatherAllGraphPreviewBlocks(graphModel()), previewId, role, source); }

    [[nodiscard]] static std::uint64_t graphPreviewIdOfTarget(const UiGraphBlock& target) {
        const GraphPreview* preview = graphPreviews().findByTarget(target.blockUniqueName);
        expect(preview != nullptr) << fatal << "no graph preview of " << target.blockName;
        return preview->id;
    }

    static void waitUntilGraphPreviewIsConnected(ImGuiTestContext* ctx, std::uint64_t previewId, bool withFft, std::source_location location = std::source_location::current()) {
        gState->waitUntil(
            ctx, std::format("the hidden blocks of graph preview {} are connected", previewId),
            [previewId, withFft] {
                const GraphPreview* preview      = graphPreviews().findById(previewId);
                const UiGraphBlock* fft          = graphPreviewBlock(previewId, GraphPreviewBlockRole::Fft);
                const UiGraphBlock* sink         = graphPreviewBlock(previewId, GraphPreviewBlockRole::Sink);
                const bool          fftConnected = !withFft || (fft != nullptr && incomingEdgeOf(*fft) != nullptr);
                return preview != nullptr && preview->chart != nullptr && fftConnected && sink != nullptr && incomingEdgeOf(*sink) != nullptr;
            },
            location);
    }

    static void waitUntilGraphPreviewSinksAreConnected(ImGuiTestContext* ctx, std::uint64_t previewId, std::size_t sinkCount, std::source_location location = std::source_location::current()) {
        gState->waitUntil(
            ctx, std::format("the {} hidden sinks of graph preview {} are connected", sinkCount, previewId),
            [previewId, sinkCount] {
                const GraphPreview*                    preview = graphPreviews().findById(previewId);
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

    static void openGraphPreviewContextMenuInDock(ImGuiTestContext* ctx, std::uint64_t previewId) {
        ctx->SetRef("Test Window");
        ctx->ItemClick(std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(previewId)).c_str(), ImGuiMouseButton_Right, ImGuiTestOpFlags_NoCheckHoveredId);
        ctx->SetRef(getFrontmostPopupID(ctx));
    }

    void registerTests() override { // NOSONAR (cognitive complexity)
        constexpr auto basicGuiFunc = [](ImGuiTestContext*) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowPos({0, 0});
            ImGui::SetWindowSize(ImVec2(800, 800));
            gState->drawGraph();
            gState->dashboard->session.receiveMessages();
        };

        constexpr auto pageGuiFunc = [](ImGuiTestContext*) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowPos({0, 0});
            ImGui::SetWindowSize(ImVec2(1024, 800));
            if (gState->dashboard) {
                gState->flowgraphPage.draw();
                gState->dashboard->session.receiveMessages();
            }
        };

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Drawing, deleting and filtering test");

            t->GuiFunc = basicGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                "FlowgraphPage::drawNodeEditor"_test = [ctx] {
                    ctx->SetRef("Test Window");

                    gState->waitForScheduler(ctx);
                    gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                    test::waitUntilAllSamplesDrawn(ctx, *gState->dashboard);

                    std::string firstBlockName = gState->nameOfFirstBlock();
                    expect(that % !firstBlockName.empty()) << "There should be at least one block";

                    const auto numBlocksBefore = gState->blocks().size();

                    gState->deleteBlock(firstBlockName);
                    ctx->Yield();

                    // deletion is asynchronous: wait for kBlockRemoved
                    const auto expectedBlockCount = numBlocksBefore - 1;
                    gState->waitForGraphModelUpdate(ctx, expectedBlockCount);

                    const auto numBlocksAfter = gState->blocks().size();

                    expect(that % (numBlocksAfter == numBlocksBefore - 1)) << "Exactly one block should be removed";

                    ctx->Yield();

                    gState->stopScheduler();
                    captureScreenshot(*ctx);

                    if (!gState->blocks().empty()) {
                        gState->setFilterBlock(gState->blocks()[0].get());
                        captureScreenshot(*ctx);
                    }
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Export port by dragging outside subgraph bounds");

            t->GuiFunc = basicGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                gState->enterSubgraphEditor();
                expect(gState->flowgraphPage.editorCount() > 1) << fatal;

                auto& editor = gState->flowgraphPage.currentEditor();

                const auto findTargetPort = []() -> UiGraphPort* {
                    for (auto& block : gState->currentRootBlock().childBlocks) {
                        if (!block->_outputPorts.empty()) {
                            return &block->_outputPorts.front();
                        }
                    }
                    return nullptr;
                };
                UiGraphPort* targetPort = findTargetPort();
                expect(targetPort != nullptr) << fatal;

                ctx->Yield(2); // ax::NodeEditor pin positions resolve only the frame after the first draw

                waitForSettledView(ctx, gState->flowgraphPage.currentEditor());
                gState->flowgraphPage.currentEditor().makeCurrent();
                ctx->Yield();
                ax::NodeEditor::NavigateToContent(0.0f);
                ctx->Yield();

                auto  pinId         = ax::NodeEditor::PinId(targetPort);
                auto* editorContext = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor._editorPtr);
                auto* pin           = editorContext->FindPin(pinId);
                expect(pin) << fatal;
                ImVec2 pinCanvasPosition = pin->m_Bounds.GetCenter();
                ImVec2 pinScreenPosition = ax::NodeEditor::CanvasToScreen(pinCanvasPosition);

                ctx->MouseTeleportToPos(pinScreenPosition);
                ctx->Yield();
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->Yield();
                ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                ctx->Yield();
                // canvas-space bounding box for qa_subgraph.grc is min: (-402 19), max: (796 294)
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen({400, 400}));
                ctx->Yield();
                ctx->MouseUp(ImGuiMouseButton_Left);

                const bool receivedReplyAboutExport = gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort);
                expect(receivedReplyAboutExport) << "Scheduler never responded about the request to export a port\n";

                // a second message follows the export confirmation (receivedReplyAboutExport): the full block update to wait for
                expect(gState->waitUntil(ctx, "the graph model follows", [&] {
                    auto* port = findTargetPort();
                    return port && port->isExportedTo(editor.exportPortTargetBlock());
                })) << "ui action should have caused port to become exported\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Export and unexport a port with the block context menu");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                gState->enterSubgraphEditor();
                expect(gState->flowgraphPage.editorCount() > 1) << fatal;

                ctx->SetRef("Test Window");
                auto& editor = gState->flowgraphPage.currentEditor();
                ctx->Yield(2); // nodeeditor node positions need a frame to resolve their positions
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                ax::NodeEditor::NavigateToContent(0.0f);
                ctx->Yield(2);

                // this function needs to be called again every frame as the graph may change
                const auto findTargetPort = []() -> UiGraphPort* {
                    for (auto& block : gState->currentRootBlock().childBlocks) {
                        if (!block->_outputPorts.empty()) {
                            return &block->_outputPorts.front();
                        }
                    }
                    return nullptr;
                };
                const auto isTargetPortExported = [&] {
                    const UiGraphPort* port = findTargetPort();
                    return port != nullptr && port->isExportedTo(editor.exportPortTargetBlock());
                };
                const auto toggleTargetPortInContextMenu = [&] {
                    const UiGraphPort* port = findTargetPort();
                    if (port == nullptr) {
                        expect(false) << fatal << "a block in the subgraph has an output port";
                        std::unreachable();
                    }
                    const std::string portName = port->portName;
                    clickNode(ctx, editor, port->ownerBlock, ImGuiMouseButton_Right);
                    openSubmenuOfBlockContextMenu(ctx, "Exported output ports...");
                    ctx->ItemClick(portName.c_str());
                    ctx->PopupCloseAll();
                    ctx->SetRef("Test Window");
                };
                expect(!isTargetPortExported()) << fatal;

                "exported name popup"_test = [&] {
                    toggleTargetPortInContextMenu();
                    expect(editor.exportPortRequest.has_value()) << "pressing the toggle opens the name input popup";
                    gState->waitUntil(ctx, "the exported name input popup is open", [] { return frontmostPopupId() != 0; });
                    ctx->SetRef(frontmostPopupId());
                    ctx->ItemClick("OK");
                    ctx->SetRef("Test Window");
                    expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort)) << fatal;
                    expect(gState->waitUntil(ctx, "the port is exported", isTargetPortExported));
                };

                "if a port doesn't have external edges then disconnecting/unexporting it just works without confirmation"_test = [&] {
                    toggleTargetPortInContextMenu();
                    expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort)) << fatal;
                    expect(gState->waitUntil(ctx, "the port is not exported", [&] { return !isTargetPortExported(); }));
                };

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Connect root graph block to exported input port");

            t->GuiFunc = basicGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                // emplaced separately: a scheduler loaded together with its contents does not reproduce this
                requestEmplaceBlock(gState->flowgraphPage.currentEditor(), "gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlockEmplaced)) << "Scheduler never responded about the request to create the subgraph\n" << fatal;

                const auto findSubgraphBlock = []() -> UiGraphBlock* {
                    for (auto& block : gState->currentRootBlock().childBlocks) {
                        if (block->isScheduler()) {
                            return block.get();
                        }
                    }
                    return nullptr;
                };
                expect(gState->waitUntil(ctx, "the graph model follows",
                    [&] {
                        auto* subgraphBlock = findSubgraphBlock();
                        return subgraphBlock && !subgraphBlock->childBlocks.empty();
                    }))
                    << "subgraph and its child graph should appear in the model\n"
                    << fatal;

                gState->enterSubgraphEditor();
                expect(gState->flowgraphPage.editorCount() > 1) << fatal;

                requestEmplaceBlock(gState->flowgraphPage.currentEditor(), "gr::basic::DataSink<float32>");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlockEmplaced)) << "Scheduler never responded about the request to create the DataSink\n" << fatal;

                const auto findSinkPort = []() -> UiGraphPort* {
                    for (auto& block : gState->currentRootBlock().childBlocks) {
                        if (block->blockTypeName.starts_with("gr::basic::DataSink") && !block->_inputPorts.empty()) {
                            return std::addressof(block->_inputPorts.front());
                        }
                    }
                    return nullptr;
                };
                expect(gState->waitUntil(ctx, "the graph model follows", [&] { return findSinkPort() != nullptr; })) << "the DataSink should appear in the subgraph\n" << fatal;

                {
                    auto& subgraphEditor = gState->flowgraphPage.currentEditor();
                    auto* sinkPort       = findSinkPort();
                    expect(sinkPort) << fatal;

                    subgraphEditor.requestExportPort({
                        .uniqueBlockName = sinkPort ? sinkPort->ownerBlock->blockUniqueName : "", // -Werror=null-dereference
                        .portDirection   = "input",
                        .portName        = sinkPort ? sinkPort->portName : "", // -Werror=null-dereference
                        .exportedName    = "exported_in",
                        .exportFlag      = true,
                    });
                    expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort)) << "Scheduler never responded about the request to export a port\n" << fatal;
                    // re-find the port each time, the model may have been rebuilt in the meantime
                    expect(gState->waitUntil(ctx, "the graph model follows",
                        [&] {
                            auto* port = findSinkPort();
                            return port && port->isExportedTo(gState->flowgraphPage.currentEditor().exportPortTargetBlock());
                        }))
                        << "port should be exported\n"
                        << fatal;
                }

                gState->flowgraphPage.popEditor();
                expect(gState->flowgraphPage.editorCount() == 1_ul) << fatal;

                // the full model update triggered by popEditor() gives the subgraph block in the root graph the exported input port
                const auto findExportedPort = [&]() -> UiGraphPort* {
                    auto* subgraphBlock = findSubgraphBlock();
                    if (!subgraphBlock) {
                        return nullptr;
                    }
                    auto portIterator = std::ranges::find_if(subgraphBlock->_inputPorts, [](const UiGraphPort& port) { return port.portName == "exported_in"; });
                    return portIterator != subgraphBlock->_inputPorts.end() ? std::addressof(*portIterator) : nullptr;
                };
                expect(gState->waitUntil(ctx, "the graph model follows", [&] { return findExportedPort() != nullptr; })) << "exported input port should appear on the subgraph block in the root graph\n" << fatal;

                auto* sourcePort = findFirstPortOfBlock(gState->currentRootBlock(), "connectSignalGenerator", gr::PortDirection::OUTPUT);
                expect(sourcePort != nullptr) << fatal;

                dragPinToPin(ctx, gState->flowgraphPage.currentEditor(), sourcePort, findExportedPort());

                expect(gState->waitUntil(ctx, "the graph model follows", [] { return edgeExistsIn(gState->currentRootBlock(), "connectSignalGenerator", "exported_in"); })) << "edge from root graph block to exported input port should appear in the UI\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Connect two pins dragging backwards from input to output");

            t->GuiFunc = basicGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                auto* sourcePort      = findFirstPortOfBlock(gState->currentRootBlock(), "connectSignalGenerator", gr::PortDirection::OUTPUT);
                auto* destinationPort = findFirstPortOfBlock(gState->currentRootBlock(), "connectDataSink", gr::PortDirection::INPUT);
                expect(sourcePort != nullptr) << fatal;
                expect(destinationPort != nullptr) << fatal;

                dragPinToPin(ctx, gState->flowgraphPage.currentEditor(), destinationPort, sourcePort);

                expect(gState->waitUntil(ctx, "the graph model follows", [] { return edgeExistsIn(gState->currentRootBlock(), "connectSignalGenerator", "in"); })) << "edge should appear in the UI when connecting backwards\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Export all unused ports");

            t->GuiFunc = basicGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                gState->enterSubgraphEditor();
                expect(gState->flowgraphPage.editorCount() > 1) << fatal;

                auto& editor = gState->flowgraphPage.currentEditor();

                const auto isConnected = [](const UiGraphPort& port) {
                    return std::ranges::any_of(gState->currentRootBlock().childEdges, [&port](const auto& edge) { //
                        return edge.edgeSourcePort == &port || edge.edgeDestinationPort == &port;
                    });
                };

                std::size_t totalUnconnectedPorts = 0;
                for (auto& block : gState->currentRootBlock().childBlocks) {
                    for (const auto& port : block->_inputPorts) {
                        totalUnconnectedPorts += isConnected(port) ? 0 : 1;
                    }
                    for (const auto& port : block->_outputPorts) {
                        totalUnconnectedPorts += isConnected(port) ? 0 : 1;
                    }
                }
                expect(totalUnconnectedPorts > 0_ul) << "subgraph should have unconnected ports";

                const auto expectAndUnexportAllWithFilter = [ctx, &editor, &isConnected](std::span<UiGraphPort> ports, UiGraphPort* filter = nullptr, std::source_location location = std::source_location::current()) {
                    for (const auto& port : ports) {
                        if (std::addressof(port) == filter || isConnected(port)) {
                            continue;
                        }
                        expect(gState->waitUntil(ctx, "the graph model follows", [&] { return port.isExportedTo(editor.exportPortTargetBlock()); })) << "all ports should be exported, this was not: " << port.portName << " of " << port.ownerBlock->blockName << std::format(" - line {}\n", location.line());
                        editor.requestExportPort({
                            .uniqueBlockName = port.ownerBlock->blockUniqueName,
                            .portDirection   = port.portDirection == gr::PortDirection::INPUT ? "input" : "output",
                            .portName        = port.portName,
                            .exportedName    = {},
                            .exportFlag      = false,
                        });
                        expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort)) << "Scheduler never responded about the request to un-export a port\n" << fatal;
                        expect(gState->waitUntil(ctx, "the graph model follows", [&] { return !port.isExportedTo(editor.exportPortTargetBlock()); })) << "failed to un-export" << port.portName << "of" << port.ownerBlock->blockName << std::format("- line {}\n", location.line()) << fatal;
                    }
                };

                "export all unconnected ports"_test = [ctx, &editor, &expectAndUnexportAllWithFilter, totalUnconnectedPorts] {
                    editor.exportAllUnusedPorts();
                    std::println("waitForRepliesOnEndpoint() about to be called for all port messages, {} in total...", totalUnconnectedPorts);
                    expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort, totalUnconnectedPorts)) << "Scheduler never responded about the request to export all ports\n" << fatal;

                    for (const auto& block : gState->currentRootBlock().childBlocks) {
                        expectAndUnexportAllWithFilter(block->_outputPorts);
                        expectAndUnexportAllWithFilter(block->_inputPorts);
                    }
                };

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Selection does not report blocks deleted by grouping");

            t->GuiFunc = basicGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR (cognitive complexity)
                gState->reloadGrouping();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                auto& graphModel = gState->dashboard->session.graphModel;
                auto& editor     = gState->flowgraphPage.currentEditor();

                UiGraphBlock* loner1 = graphModel.recursiveFindBlockByName("loner1").block;
                UiGraphBlock* loner2 = graphModel.recursiveFindBlockByName("loner2").block;
                expect(loner1 != nullptr && loner2 != nullptr) << fatal;
                const std::vector<std::string> groupedNames{loner1->blockUniqueName, loner2->blockUniqueName};

                ctx->Yield(2); // the node editor needs a frame before nodes become selectable

                editor.makeCurrent();
                ax::NodeEditor::SelectNode(ax::NodeEditor::NodeId(loner1), true);
                ax::NodeEditor::SelectNode(ax::NodeEditor::NodeId(loner2), true);
                expect(eq(editor.selectedBlockUniqueNames().size(), 2UZ)) << fatal << "both blocks should report as selected before grouping";

                editor.requestBlocksGrouping("gr::Graph", groupedNames);
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksGrouped)) << "scheduler should confirm grouping";

                const auto groupedBlocksLeftRootGraph = [&] {
                    return std::ranges::none_of(gState->currentRootBlock().childBlocks, [&](const auto& child) { //
                        return std::ranges::contains(groupedNames, child->blockUniqueName);
                    });
                };
                gState->waitUntil(ctx, "the grouped blocks moved into the subgraph", groupedBlocksLeftRootGraph);

                ctx->Yield(); // draw a frame so the editor can observe the model change

                const std::vector<std::string> selectedAfter = editor.selectedBlockUniqueNames();
                for (const std::string& name : selectedAfter) {
                    expect(graphModel.recursiveFindBlockByUniqueName(name).block != nullptr) << "selection reported a block that does not exist: " << name;
                }
                expect(selectedAfter.empty()) << "blocks deleted by grouping should not be reported as selected";

                gState->stopScheduler();
            };
        }

        {
            // an embedding host draws the page away from the screen origin
            static constexpr ImVec2 kHostPos{200.f, 150.f};
            ImGuiTest*              t = IM_REGISTER_TEST(engine(), "flowgraph", "Button overlay stays inside an offset host window");

            t->GuiFunc = [](ImGuiTestContext*) {
                imw::Window window("Offset Host", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
                ImGui::SetWindowPos(kHostPos);
                ImGui::SetWindowSize(ImVec2(800, 600));
                if (gState->dashboard) {
                    gState->flowgraphPage.draw();
                    gState->dashboard->session.receiveMessages();
                }
            };

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                ctx->Yield(2);

                const ImGuiWindow* host    = ImGui::FindWindowByName("Offset Host");
                const ImGuiWindow* overlay = ImGui::FindWindowByName("Button Overlay");
                expect(host != nullptr && overlay != nullptr) << fatal;
                const ImRect hostRect(host->Pos, host->Pos + host->Size);
                expect(hostRect.Contains(ImRect(overlay->Pos, overlay->Pos + overlay->Size))) << std::format("overlay at ({}, {}) outside host at ({}, {}) size ({}, {})", overlay->Pos.x, overlay->Pos.y, host->Pos.x, host->Pos.y, host->Size.x, host->Size.y);

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Place a block using the new block selector");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                auto& graphModel = gState->dashboard->session.graphModel;
                graphModel.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the graph model follows", [&graphModel] { return graphModel.knownBlockTypes.contains("opendigitizer::Arithmetic"); })) << fatal << "the block registry should have reached the UI before the selector is opened\n";

                const auto arithmeticBlockCount = [] { return std::ranges::count_if(gState->currentRootBlock().childBlocks, [](const auto& child) { return child->blockTypeName == "opendigitizer::Arithmetic<float64>"; }); };
                expect(arithmeticBlockCount() == 0) << fatal << "initial number of blocks should be 0, verifying that it increases to 1";

                ctx->SetRef("Test Window");
                ctx->ItemClick("//Button Overlay/Add block...");
                ctx->Yield();

                chooseInBlockSelector(ctx, "opendigitizer::Arithmetic", "<float64>");

                expect(gState->waitUntil(ctx, "the graph model follows", [&] { return arithmeticBlockCount() == 1; })) << "the type chosen in the dialog should be emplaced into the graph\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "The YAML tab copies its text to the clipboard and pastes the clipboard's in its place");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                static std::string testClipboard;
                ImGuiPlatformIO&   platform      = ImGui::GetPlatformIO();
                const auto         desktopGetter = std::exchange(platform.Platform_GetClipboardTextFn, [](ImGuiContext*) -> const char* { return testClipboard.c_str(); });
                const auto         desktopSetter = std::exchange(platform.Platform_SetClipboardTextFn, [](ImGuiContext*, const char* text) { testClipboard = text; });

                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                const std::string& grc = gState->dashboard->session.graphModel.localFlowgraphGrc;
                ctx->SetRef("Test Window");
                ctx->ItemClick("**/Local - YAML");
                gState->waitUntil(ctx, "the tab shows the graph's YAML", [&grc] { return grc.contains("blocks:"); });

                ctx->ItemClick("**/Copy");
                expect(testClipboard == grc) << "Copy puts the tab's YAML on the clipboard";

                constexpr std::string_view kPasted = "blocks: []\n";
                testClipboard                      = kPasted;
                ctx->ItemClick("**/Paste");
                expect(gState->waitUntil(ctx, "the pasted text replaces the tab's", [&grc, kPasted] { return grc == kPasted; })) << "Paste replaces the tab's YAML with the clipboard's text";

                ctx->ItemClick("**/Local");
                platform.Platform_GetClipboardTextFn = desktopGetter;
                platform.Platform_SetClipboardTextFn = desktopSetter;
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Deleting a block clears the node selection");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadGrouping();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                ctx->SetRef("Test Window");
                auto& editor = gState->flowgraphPage.currentEditor();
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                ax::NodeEditor::NavigateToContent(0.0f);
                ctx->Yield(2);

                UiGraphBlock* middleA = findRootChildByName("middleA");
                UiGraphBlock* middleB = findRootChildByName("middleB");
                UiGraphBlock* loner1  = findRootChildByName("loner1");
                expect(middleA != nullptr && middleB != nullptr && loner1 != nullptr) << fatal;
                const std::string loner1UniqueName = loner1->blockUniqueName;

                selectNode(ctx, editor, middleA);
                selectNode(ctx, editor, middleB, /*addToSelection*/ true);
                expect(eq(editor.selectedBlockUniqueNames().size(), 2UZ)) << fatal << "both blocks should be selected before the deletion\n";

                editor.requestBlockDeletion(loner1UniqueName);
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlockRemoved)) << fatal << "scheduler did not confirm the removal\n";
                expect(gState->waitUntil(ctx, "the graph model follows", [&] { return findRootChildByUniqueName(loner1UniqueName) == nullptr; })) << fatal << "the deleted block should disappear from the graph model\n";
                ctx->Yield(); // let the editor draw once, which is where stale node ids are dropped

                expect(findRootChildByName("middleA") != nullptr && findRootChildByName("middleB") != nullptr) << "the selected blocks themselves should still be there\n";
                expect(editor.selectedBlockUniqueNames().empty()) << "deleting a block should clear the node editor selection\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Group and ungroup blocks from the context menu");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reloadGrouping();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                ctx->SetRef("Test Window");
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor); // a zoom-to-fill would push blocks added by grouping under the button bar

                UiGraphBlock* middleA = findRootChildByName("middleA");
                UiGraphBlock* middleB = findRootChildByName("middleB");
                expect(middleA != nullptr && middleB != nullptr) << fatal;
                const std::vector<std::string> groupedNames{middleA->blockUniqueName, middleB->blockUniqueName};

                selectNode(ctx, editor, middleA);
                selectNode(ctx, editor, middleB, /*addToSelection*/ true);
                expect(eq(editor.selectedBlockUniqueNames().size(), 2UZ)) << fatal << "clicking and ctrl-clicking should select both blocks\n";

                clickInBlockContextMenu(ctx, editor, middleB, "Group blocks");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksGrouped)) << fatal << "the menu item should have asked the scheduler to group the selection\n";

                expect(gState->waitUntil(ctx, "the graph model follows",
                    [&] {
                        UiGraphBlock* subgraph = findSubgraphInCurrentRoot();
                        UiGraphBlock* interior = subgraph && subgraph->isScheduler() ? (subgraph->childBlocks.empty() ? nullptr : subgraph->childBlocks.front().get()) : subgraph;
                        return interior && std::ranges::all_of(groupedNames, [interior](const std::string& name) { //
                            return interior->findBlockByUniqueName(name) != nullptr && findRootChildByUniqueName(name) == nullptr;
                        });
                    }))
                    << fatal << "both selected blocks should have moved into a new subgraph\n";

                editor.requestRelayout();
                waitForSettledView(ctx, editor);

                UiGraphBlock* subgraph = findSubgraphInCurrentRoot();
                expect(subgraph != nullptr) << fatal;
                clickInBlockContextMenu(ctx, editor, subgraph, "Ungroup blocks");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksUngrouped)) << fatal << "the menu item should have asked the scheduler to ungroup\n";

                expect(gState->waitUntil(ctx, "the graph model follows", [&] {
                    return findSubgraphInCurrentRoot() == nullptr && //
                           std::ranges::all_of(groupedNames, [](const std::string& name) { return findRootChildByUniqueName(name) != nullptr; });
                })) << "ungrouping through the context menu should bring both blocks back to the root graph\n";

                gState->stopScheduler();
            };
        }

        for (bool pickGraphTypeInDialog : {false, true}) {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Group blocks inside a subgraph editor");
            t->SetOwnedName(pickGraphTypeInDialog ? "Group blocks inside a subgraph editor, managed subgraph picked in the dialog" : "Group blocks inside a subgraph editor, unmanaged subgraph");
            t->ArgVariant = pickGraphTypeInDialog ? 1 : 0;

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                const bool pickInDialog = ctx->Test->ArgVariant == 1;

                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                gState->enterSubgraphEditor();
                expect(gState->flowgraphPage.editorCount() > 1) << fatal;

                auto& graphModel = gState->dashboard->session.graphModel;
                graphModel.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the graph model follows", [&graphModel] { return graphModel.knownSchedulerTypes.contains("gr::scheduler::Simple"); })) << fatal << "the scheduler registry should have reached the UI\n";

                ctx->SetRef("Test Window");
                auto& editor = gState->flowgraphPage.currentEditor();
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                ax::NodeEditor::NavigateToContent(0.0f);
                ctx->Yield(2);

                auto& innerBlocks = gState->currentRootBlock().childBlocks;
                expect(innerBlocks.size() >= 2UZ) << fatal << "qa_subgraph.grc should have at least two blocks inside its subgraph\n";
                UiGraphBlock*                  first  = innerBlocks[0].get();
                UiGraphBlock*                  second = innerBlocks[1].get();
                const std::vector<std::string> groupedNames{first->blockUniqueName, second->blockUniqueName};

                selectNode(ctx, editor, first);
                selectNode(ctx, editor, second, /*addToSelection*/ true);
                expect(eq(editor.selectedBlockUniqueNames().size(), 2UZ)) << fatal << "both blocks inside the subgraph should be selected\n";

                if (pickInDialog) {
                    clickInBlockContextMenu(ctx, editor, second, "Group blocks and pick graph type...");
                    chooseInBlockSelector(ctx, "gr::scheduler::Simple", "<gr::scheduler::ExecutionPolicy::singleThreaded>");
                } else {
                    clickInBlockContextMenu(ctx, editor, second, "Group blocks");
                }

                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksGrouped)) << fatal << "grouping inside a subgraph editor should reach the owning scheduler\n";

                expect(gState->waitUntil(ctx, "the graph model follows",
                    [&] {
                        UiGraphBlock* nested = findSubgraphInCurrentRoot();
                        if (!nested) {
                            return false;
                        }
                        UiGraphBlock* interior = nested->isScheduler() ? (nested->childBlocks.empty() ? nullptr : nested->childBlocks.front().get()) : nested;
                        return interior && std::ranges::all_of(groupedNames, [interior](const std::string& name) { return interior->findBlockByUniqueName(name) != nullptr; });
                    }))
                    << fatal << "a nested subgraph holding both blocks should appear inside the subgraph editor\n";

                UiGraphBlock* nested = findSubgraphInCurrentRoot();
                expect(nested != nullptr) << fatal;
                expect(pickInDialog ? nested->isScheduler() : nested->isGraph()) << "the type of subgraph should match what the user asked for\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Blocks and links take their compute domain's colour and glyph: grey on the host, orange on a GPU, cyan on a TPU");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                // ground truth by construction: `gpu` and `tpu` ask for domains the test serves (CPU contexts under device names),
                // `stuck` for one nobody serves, the source for none; four blocks fit the view at 1:1. The copies keep running without
                // a consumer: a graph whose blocks are all done leaves a scheduler that reads RUNNING but serves no messages
                "each block shows its compute domain"_test = [&] {
                    expect(gr::device::DeviceContextRegistry::instance().registerContext("gpu:qa_flowgraph", std::make_unique<gr::device::DeviceContextCpu>()) >> fatal);
                    expect(gr::device::DeviceContextRegistry::instance().registerContext("tpu:qa_flowgraph", std::make_unique<gr::device::DeviceContextCpu>()) >> fatal);
                    gState->reloadFromYamlString(R"(blocks:
  - id: "gr::basic::SignalGenerator<float32>"
    parameters:
      name: "source"
  - id: "gr::testing::Copy<float32>"
    parameters:
      name: "gpu"
      compute_domain: "gpu:qa_flowgraph"
      disconnect_on_done: false
  - id: "gr::testing::Copy<float32>"
    parameters:
      name: "stuck"
      compute_domain: "gpu:qa_unserved"
      disconnect_on_done: false
  - id: "gr::testing::Copy<float32>"
    parameters:
      name: "tpu"
      compute_domain: "tpu:qa_flowgraph"
      disconnect_on_done: false
connections:
  - [source, 0, gpu, 0]
  - [source, 0, stuck, 0]
  - [source, 0, tpu, 0]
)");
                    gState->waitForScheduler(ctx);
                    gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                    while (gState->flowgraphPage.editorCount() > 1UZ) {
                        gState->flowgraphPage.popEditor();
                    }
                    auto& editor = gState->flowgraphPage.currentEditor();
                    waitForSettledView(ctx, editor);

                    auto&       graphModel = gState->dashboard->session.graphModel;
                    const auto  block      = [&graphModel](std::string_view name) { return static_cast<const UiGraphBlock*>(graphModel.recursiveFindBlockByName(std::string(name)).block); };
                    const auto *source = block("source"), *gpu = block("gpu"), *stuck = block("stuck"), *tpu = block("tpu");
                    expect(source && gpu && stuck && tpu) << fatal;
                    expect(gpu->computeDomainFallbackReason.empty() && tpu->computeDomainFallbackReason.empty()) << "both run on their domains" << fatal;

                    const auto onScreen = [&editor](const UiGraphBlock* node) {
                        const ImRect rect = getBlockRegionCanvasSpace(editor, node);
                        return ImRect(ax::NodeEditor::CanvasToScreen(rect.Min), ax::NodeEditor::CanvasToScreen(rect.Max));
                    };
                    // between two blocks' facing edges, inset past their port icons, which keep their data type's colour
                    const auto linkArea = [&onScreen](const UiGraphBlock* from, const UiGraphBlock* to) {
                        const ImRect a = onScreen(from), b = onScreen(to);
                        return ImRect(ImVec2(a.Max.x + 8.f, std::min(a.Min.y, b.Min.y)), ImVec2(b.Min.x - 8.f, std::max(a.Max.y, b.Max.y)));
                    };
                    // the glyph's upper half, clear of the bottom border that runs through it
                    const auto& style     = LookAndFeel::instance().flowgraph;
                    const auto  glyphArea = [&editor, &style](const UiGraphBlock* node) {
                        const ImVec2 corner = getBlockRegionCanvasSpace(editor, node).Max;
                        const float  size   = style.computeDomainGlyphSize;
                        const ImVec2 min    = ax::NodeEditor::CanvasToScreen(ImVec2(corner.x - style.nodeRounding - size - 1.f, corner.y - .5f * size - 1.f));
                        const ImVec2 max    = ax::NodeEditor::CanvasToScreen(ImVec2(corner.x - style.nodeRounding + 1.f, corner.y));
                        return ImRect(min, max - ImVec2(0.f, 2.f));
                    };
                    const auto& palette  = LookAndFeel::instance().palette();
                    const auto  colourOf = [](unsigned int pixel) {
                        const auto [red, green, blue] = CapturedPixels::rgb(pixel);
                        return ImVec4(static_cast<float>(red) / 255.f, static_cast<float>(green) / 255.f, static_cast<float>(blue) / 255.f, 1.f);
                    };
                    const auto matches = [&colourOf](unsigned int pixel, const ImVec4& colour) {
                        const ImVec4 seen = colourOf(pixel);
                        return std::abs(seen.x - colour.x) < .1f && std::abs(seen.y - colour.y) < .1f && std::abs(seen.z - colour.z) < .1f;
                    };
                    const auto pixelsOf = [ctx, &matches](const ImRect& screenRect, const ImVec4& colour) { return std::ranges::count_if(captureSettledPixels(*ctx, screenRect).rgba, [&](unsigned int pixel) { return matches(pixel, colour); }); };
                    // the chip's strokes are under 1 px wide: ink is any pixel at least 40 % of the way from the block's background to `colour`
                    const auto inkOf = [&colourOf, &palette](unsigned int pixel, const ImVec4& colour) {
                        const ImVec4& background = palette.flowgraphNodeBg;
                        const ImVec4  seen       = colourOf(pixel);
                        const ImVec4  d(colour.x - background.x, colour.y - background.y, colour.z - background.z, 0.f);
                        const ImVec4  p(seen.x - background.x, seen.y - background.y, seen.z - background.z, 0.f);
                        const float   share = (p.x * d.x + p.y * d.y + p.z * d.z) / (d.x * d.x + d.y * d.y + d.z * d.z);
                        return share > .4f && std::hypot(p.x - share * d.x, p.y - share * d.y, p.z - share * d.z) < .15f;
                    };
                    const auto inkPixels    = [ctx, &inkOf](const ImRect& screenRect, const ImVec4& colour) { return std::ranges::count_if(captureSettledPixels(*ctx, screenRect).rgba, [&](unsigned int pixel) { return inkOf(pixel, colour); }); };
                    const auto float32Style = ImGui::ColorConvertU32ToFloat4(styleForDataType("float32").color());

                    for (char32_t codepoint = glyphs::kFirstCodepoint; codepoint <= glyphs::kLastCodepoint; ++codepoint) {
                        expect(LookAndFeel::instance().fontGlyphs->IsGlyphInFont(static_cast<ImWchar>(codepoint))) << std::format("od-glyphs has U+{:04X}", static_cast<unsigned>(codepoint));
                    }
                    // ~80 of a 1.5 px border around a 63 x 42 px block are unblended; a chip glyph's upper half inks 14 pixels, none without it
                    for (const auto& [node, colour, name] : {std::tuple{gpu, palette.flowgraphGpu, "GPU"}, std::tuple{tpu, palette.flowgraphTpu, "TPU"}}) {
                        const auto border = pixelsOf(onScreen(node), colour);
                        const auto glyph  = inkPixels(glyphArea(node), colour);
                        expect(border > 40) << std::format("the {} block's border: {} pixels", name, border);
                        expect(glyph > 6) << std::format("the {} block's glyph: {} pixels", name, glyph);
                    }
                    const auto gpuLink  = pixelsOf(linkArea(source, gpu), palette.flowgraphGpu); // each counts its own colour only: the three links fan out of one port
                    const auto tpuLink  = pixelsOf(linkArea(source, tpu), palette.flowgraphTpu);
                    const auto hostLink = pixelsOf(linkArea(source, stuck), palette.flowgraphHostLink);
                    // a 1 px link keeps its full colour in at least every other column of the gap it crosses, anti-aliasing blends the rest
                    const auto halfGap = [&](const UiGraphBlock* to) { return static_cast<std::ptrdiff_t>(linkArea(source, to).GetWidth() / 2.f); };
                    expect(gpuLink > halfGap(gpu) && tpuLink > halfGap(tpu)) << std::format("the links into the device blocks: {} GPU, {} TPU pixels", gpuLink, tpuLink);
                    expect(hostLink > halfGap(stuck)) << std::format("the host link: {} pixels", hostLink);
                    expect(eq(pixelsOf(linkArea(source, stuck), float32Style), 0)) << "no link in its data type's colour";
                    expect(eq(pixelsOf(onScreen(source), palette.flowgraphGpu), 0)) << "the host block's border";
                    expect(eq(pixelsOf(onScreen(stuck), palette.flowgraphGpu), 0)) << "the block that fell back has the host's border";
                    const auto glyphOnStuck = inkPixels(glyphArea(stuck), palette.flowgraphGpuError);
                    expect(glyphOnStuck > 10) << std::format("the red glyph of the block that fell back: {} pixels", glyphOnStuck);

                    // below the GPU block only its glyph has the GPU colour: its ink ends where the corner's rounding begins
                    const auto outsideGlyph = [&](const UiGraphBlock* node) {
                        const ImRect frame = onScreen(node);
                        const ImRect below(ImVec2(frame.Min.x, frame.Max.y + 2.f), ImVec2(frame.Max.x + 20.f, frame.Max.y + 20.f));
                        const auto   image = captureSettledPixels(*ctx, below);
                        ImRect       ink(ImVec2(FLT_MAX, FLT_MAX), ImVec2(-FLT_MAX, -FLT_MAX));
                        for (int y = 0; y < image.height; ++y) {
                            for (int x = 0; x < image.width; ++x) {
                                if (inkOf(image.rgba[static_cast<std::size_t>(y * image.width + x)], palette.flowgraphGpu)) {
                                    ink.Add(below.Min + ImVec2(static_cast<float>(x), static_cast<float>(y)));
                                }
                            }
                        }
                        return std::pair{frame, ink};
                    };
                    const auto [gpuBlock, gpuInk] = outsideGlyph(gpu);
                    const float roundingStart     = gpuBlock.Max.x - style.nodeRounding * viewZoom(editor);
                    expect(gpuInk.Max.x <= roundingStart + .5f && gpuInk.Max.x > roundingStart - 3.f) << std::format("the glyph's ink ends at {}, where the rounding begins at {}", gpuInk.Max.x, roundingStart);

                    // zoomed out, the glyph shrinks with its block: its ink shrinks with the area, under half of it below a zoom of 0.6
                    const auto   glyphAtOne = inkPixels(glyphArea(gpu), palette.flowgraphGpu);
                    auto*        context    = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor._editorPtr);
                    const ImRect view       = context->GetViewRect();
                    context->NavigateTo(ImRect(view.GetCenter() - view.GetSize(), view.GetCenter() + view.GetSize()), true, 0.f);
                    waitForSettledView(ctx, editor);
                    const float zoomedOut  = viewZoom(editor);
                    const auto  glyphSmall = inkPixels(glyphArea(gpu), palette.flowgraphGpu);
                    expect(zoomedOut < .6f) << std::format("zoomed out: {}", zoomedOut);
                    expect(2 * glyphSmall < glyphAtOne) << std::format("the GPU glyph: {} pixels at 1:1, {} at {:.2f}", glyphAtOne, glyphSmall, zoomedOut);

                    ctx->MouseMoveToPos(glyphArea(stuck).GetCenter());
                    gState->waitUntil(ctx, "the glyph of the block that fell back shows its tooltip", [] { return std::ranges::any_of(GImGui->Windows, [](const ImGuiWindow* window) { return window->WasActive && std::string_view(window->Name).contains("##Tooltip"); }); });
                    captureScreenshot(*ctx, "Fit Window");
                };
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Editor controls are shown by default and relayout equals the button");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGraph(ctx, 2UZ);
                waitForSettledView(ctx, editor);

                for (const char* label : kEditingButtons) {
                    expect(ctx->ItemExists(std::format("//Button Overlay/{}", label).c_str())) << std::format("'{}' shown by default", label);
                }
                expect(ctx->ItemExists(kLocalTabRef)) << "tab bar shown by default";

                ctx->ItemClick("//Button Overlay/Rearrange blocks");
                waitForSettledView(ctx, editor);
                const auto arrangedByButton = nodePositions(editor);

                auto& movedBlock = *gState->blocks().front();
                expect(movedBlock.storedXY.has_value()) << fatal << "an arranged block has a stored position";
                movedBlock.storedXY = UiGraphBlock::StoredXY{movedBlock.storedXY->x + 150.f, movedBlock.storedXY->y + 90.f};
                ctx->Yield(2);
                expect(nodePositions(editor) != arrangedByButton) << fatal << "moving a block changes the layout";

                gState->flowgraphPage.requestRelayout();
                waitForSettledView(ctx, editor);
                expect(nodePositions(editor) == arrangedByButton) << "requestRelayout() arranges as the button does";
                expect(allNodesAboveButtonBar(editor, 53.f)) << "with the controls shown the fit leaves the button bar free";
                captureScreenshot(*ctx, "Fit Window");

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Hidden editor controls and a relayout that fits the graph into the view");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->flowgraphPage.showEditorControls = false;

                auto& largeEditor = loadGraph(ctx, 8UZ);
                waitForSettledView(ctx, largeEditor);

                for (const char* label : kEditingButtons) {
                    expect(!ctx->ItemExists(std::format("//Button Overlay/{}", label).c_str())) << std::format("'{}' hidden", label);
                }
                expect(!ctx->ItemExists(kLocalTabRef)) << "no tab bar";

                expect(viewZoom(largeEditor) < 1.f) << fatal << "the large graph needs shrinking to fit the view";
                expect(allNodesInView(largeEditor)) << "the first-draw arrange fits the whole graph into the view";
                captureScreenshot(*ctx, "Fit Window");

                auto& smallEditor = loadGraph(ctx, 1UZ);
                waitForSettledView(ctx, smallEditor);

                auto* context = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(smallEditor._editorPtr);
                smallEditor.makeCurrent();
                context->NavigateTo(ImRect(ImVec2(-3000.f, -3000.f), ImVec2(3000.f, 3000.f)), true, 0.f);
                waitForSettledView(ctx, smallEditor);
                expect(viewZoom(smallEditor) < 1.f) << fatal << "zoomed out before the relayout";

                gState->flowgraphPage.requestRelayout();
                waitForSettledView(ctx, smallEditor);
                expect(approx(viewZoom(smallEditor), 1.f, 1e-3f)) << "a graph that fits is shown at 1:1, never enlarged";
                expect(allNodesInView(smallEditor));
                const ImVec2 offCentre = contentBounds(smallEditor).GetCenter() - context->GetViewRect().GetCenter();
                expect(std::abs(offCentre.x) < 1.f && std::abs(offCentre.y) < 1.f) << std::format("graph centred, offset ({}, {})", offCentre.x, offCentre.y);
                captureScreenshot(*ctx, "Fit Window");

                gState->flowgraphPage.showEditorControls = true;
                gState->stopScheduler();
            };
        }

        // draws the toolbar too: ui control blocks act only when drawn
        constexpr auto uiControlGuiFunc = [](ImGuiTestContext*) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowPos({0, 0});
            ImGui::SetWindowSize(ImVec2(1024, 800));
            if (gState->dashboard) {
                if (gState->dashboard->isInitialised) {
                    gState->toolbar.draw(gState->dashboard->session, false);
                }
                gState->flowgraphPage.draw();
                gState->dashboard->session.receiveMessages();
            }
        };

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI control drag and drop lists only properties with a matching type");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_dragdrop.grc");

                struct FilterCase {
                    const char*              control;
                    std::vector<const char*> offered;
                    std::vector<const char*> notOffered;
                };
                const std::vector<FilterCase> cases{
                    {"controlToggle", {"visible", "plot_tags"}, {"signal_name", "sample_rate"}},
                    {"controlTrigger", {"visible", "plot_tags"}, {"signal_name", "sample_rate"}},
                    {"controlText", {"signal_name", "signal_unit"}, {"visible", "sample_rate", "line_style"}},
                    {"controlNumber", {"sample_rate", "signal_min"}, {"visible", "signal_name"}},
                    {"controlChoice", {"line_style"}, {"visible", "signal_name", "sample_rate"}},
                    {"readout", {"visible", "signal_name", "sample_rate", "line_style"}, {}},
                };
                for (const FilterCase& filterCase : cases) {
                    UiGraphBlock* control = findRootChildByName(filterCase.control);
                    UiGraphBlock* sink    = findRootChildByName("sink1");
                    expect(control != nullptr && sink != nullptr) << fatal;

                    dragUiControlDragHandleToPosition(ctx, editor, control, nodeCentreOnScreen(editor, sink));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    for (const char* property : filterCase.offered) {
                        expect(ctx->ItemExists(std::format("**/{}", property).c_str())) << filterCase.control << " offers " << property;
                    }
                    for (const char* property : filterCase.notOffered) {
                        expect(!ctx->ItemExists(std::format("**/{}", property).c_str())) << filterCase.control << " must not offer " << property;
                    }
                    ctx->SetRef("Test Window");
                    ctx->KeyPress(ImGuiKey_Escape);
                    gState->waitUntil(ctx, "escape closed the property selector", [] { return frontmostPopupId() == 0u; });
                    expect(frontmostPopupId() == 0u) << "escape closes the property selector";
                }

                "if there are no compatible properties then the popup is empty"_test = [&] {
                    UiGraphBlock* toggle = findRootChildByName("controlToggle");
                    UiGraphBlock* text2  = findRootChildByName("controlText2");
                    expect(toggle != nullptr && text2 != nullptr) << fatal;
                    dragUiControlDragHandleToPosition(ctx, editor, toggle, nodeCentreOnScreen(editor, text2));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    expect(!ctx->ItemExists("**/value")) << "the properties shown are not the ones expected (none of them)";
                    captureScreenshot(*ctx);
                    ctx->ItemClick("**/Done");
                    ctx->Yield();
                    ctx->SetRef("Test Window");
                    expect(frontmostPopupId() == 0u) << "Done closes the property selector";
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI control drag and drop connects when the user closes the popup");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_dragdrop.grc");

                "the connection is made when Done is pressed and not during the interaction"_test = [&] {
                    gState->waitUntil(ctx, "sink1 starts invisible", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); });

                    dragUiControlDragHandleToPosition(ctx, editor, findRootChildByName("controlToggle"), nodeCentreOnScreen(editor, findRootChildByName("sink1")));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    ctx->ItemClick("**/visible");
                    expectStaysTrue(ctx, {"controlToggle", "sink1"}, [] { return getTargetMapForBlock("controlToggle").empty() && gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); }, "unchecking something in the popup doesn't do anything");

                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "Done connects the property", [] { return getTargetMapForBlock("controlToggle") == "sink1:visible"; });
                    expectStaysTrue(ctx, {"sink1"}, [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); }, "closing the popup makes a connection but connecting does not send an initial value, the user must interact with the control first");
                };

                "a property can be set by something other than its ui controls, and the ui controls will not notice or try to change that"_test = [&] {
                    gState->sendSetting("sink1", {{"visible", true}});
                    gState->waitUntil(ctx, "settings were applied", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", true); });
                    expectStaysTrue(ctx, {"sink1"}, [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", true); }, "connection doesn't try to adjust mismatched properties");
                };

                "escape cancels the user's changes in the popup"_test = [&] {
                    expect(gState->blockHasStringKeyValuePair("sink1", "signal_name", "first")) << fatal;
                    dragUiControlDragHandleToPosition(ctx, editor, findRootChildByName("controlText"), nodeCentreOnScreen(editor, findRootChildByName("sink1")));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    ctx->ItemClick("**/signal_name");
                    ctx->SetRef("Test Window");
                    ctx->KeyPress(ImGuiKey_Escape);
                    expectStaysTrue(ctx, {"controlText", "sink1"}, [] { return getTargetMapForBlock("controlText").empty() && gState->blockHasStringKeyValuePair("sink1", "signal_name", "first"); }, "operation is cancelled after the user presses escape");
                };

                "you can try to use a UI control to control another UI control"_test = [&] {
                    dragUiControlDragHandleToPosition(ctx, editor, findRootChildByName("controlText2"), nodeCentreOnScreen(editor, findRootChildByName("controlText")));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    ctx->ItemClick("**/value");
                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "connection has completed", [] { return getTargetMapForBlock("controlText2") == "controlText:value"; });
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "add glob entries with the Multi-Select dialog");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_dragdrop.grc");

                "when opening multi-select with a number control, the popup only shows properties which are numbers (are compatible)"_test = [&] {
                    dragUiControlDragHandleToPosition(ctx, editor, findRootChildByName("controlNumber"), findEmptySpotInFlowgraph(editor));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    expect(ctx->ItemExists("**/sample_rate"));
                    expect(!ctx->ItemExists("**/visible"));
                    expect(!ctx->ItemExists("**/signal_name"));
                    ctx->SetRef("Test Window");
                    ctx->KeyPress(ImGuiKey_Escape);
                    gState->waitUntil(ctx, "escape closed the popup", [] { return frontmostPopupId() == 0u; });
                };

                "when opening multi-select for a boolean control, only compatible properties appear, and the connections about to be made are previewed"_test = [&] {
                    gState->waitUntil(ctx, "sink1 starts invisible", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); });

                    dragUiControlDragHandleToPosition(ctx, editor, findRootChildByName("controlToggle"), findEmptySpotInFlowgraph(editor));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    expect(ctx->ItemExists("**/visible"));
                    expect(ctx->ItemExists("**/plot_tags"));
                    expect(!ctx->ItemExists("**/signal_name"));
                    expect(!ctx->ItemExists("**/sample_rate"));

                    // a hovered option previews its selection
                    ctx->MouseMove("**/visible");
                    ctx->Yield(2);
                    captureScreenshot(*ctx, "//Test Window");

                    ctx->ItemClick("**/visible");
                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "the '*' selector lands in the control's target_map", [] { return getTargetMapForBlock("controlToggle") == "*:visible"; });
                    expectStaysTrue(ctx, {"sink1"}, [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); }, "connecting does not set the value on the matching blocks");
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI controls can only be connected to compatible properties");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                "a number control can only select properties of one number type in the selection popup"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "signalGenerator1");
                    expect(isPropertyCheckboxEnabled(ctx, "input_chunk_size")) << "uint32 property is enabled initially";
                    expect(isPropertyCheckboxEnabled(ctx, "frequency")) << "float64 property is enabled initially";

                    ctx->ItemClick("**/input_chunk_size");
                    expect(!isPropertyCheckboxEnabled(ctx, "frequency")) << "selecting the uint32 property disables the float64 property";

                    ctx->ItemClick("**/frequency");
                    closePopupWithDone(ctx);
                    gState->waitUntil(ctx, "the UI recognizes that the control is connected", [] { return !getTargetMapForBlock("controlNumber").empty(); });
                    expect(targetMapHasExactly("controlNumber", {{"signalGenerator1", "input_chunk_size"}})) << "only the first selected property is connected, target_map: " << getTargetMapForBlock("controlNumber");
                };

                "a number control can't connect to a number with a disjoint range from another existing property connection"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropConnectToTargetAndProperty(ctx, editor, "controlNumber", "targetA", "low_range");

                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "targetB");
                    expect(doesItemWithPropertyNameExist(ctx, "low_range")) << "property is shown if it has the same range";
                    expect(doesItemWithPropertyNameExist(ctx, "overlapping_both_high_and_low_range")) << "property is shown if it has an overlapping range";
                    expect(!doesItemWithPropertyNameExist(ctx, "high_range")) << "property is not shown if its range does not overlap at all";
                    closePopupWithEscape(ctx);
                };

                "a number control can't connect to a number with a disjoint range from another existing property connection, even if one of the items it is connected to does overlap"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropConnectToTargetAndProperty(ctx, editor, "controlNumber", "targetA", "overlapping_both_high_and_low_range");
                    dragAndDropConnectToTargetAndProperty(ctx, editor, "controlNumber", "targetA", "low_range");

                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "targetB");
                    expect(!doesItemWithPropertyNameExist(ctx, "high_range")) << "cant connect to property even if it overlaps with the first property, as the valid range for this control has shrunk";
                    closePopupWithEscape(ctx);
                };

                "a number control can only select properties with intersecting ranges"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "targetA");
                    for (const char* property : {"low_range", "high_range", "overlapping_both_high_and_low_range"}) {
                        expect(isPropertyCheckboxEnabled(ctx, property)) << property << " is enabled initially";
                    }

                    ctx->ItemClick("**/low_range");
                    expect(!isPropertyCheckboxEnabled(ctx, "high_range")) << "selecting [0, 1] disables [10, 20]";
                    expect(isPropertyCheckboxEnabled(ctx, "overlapping_both_high_and_low_range")) << "selecting [0, 1] doesn't affect [0.5, 15]";

                    ctx->ItemClick("**/high_range");
                    ctx->ItemClick("**/overlapping_both_high_and_low_range");
                    closePopupWithDone(ctx);
                    gState->waitUntil(ctx, "the UI is aware that the control has been connected", [] { return !getTargetMapForBlock("controlNumber").empty(); });
                    expect(targetMapHasExactly("controlNumber", {{"targetA", "low_range"}, {"targetA", "overlapping_both_high_and_low_range"}})) << "the disjoint property is not connected, target_map: " << getTargetMapForBlock("controlNumber");
                };

                "selecting a property for a number control disables properties of other number types in the same popup"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "targetA");
                    for (const char* property : {"low_range", "float64_number", "int32_number"}) {
                        expect(isPropertyCheckboxEnabled(ctx, property)) << property << " is enabled before anything is selected";
                    }

                    ctx->ItemClick("**/low_range");
                    expect(!isPropertyCheckboxEnabled(ctx, "float64_number")) << "selecting a float32 property disables the float64 property";
                    expect(!isPropertyCheckboxEnabled(ctx, "int32_number")) << "selecting a float32 property disables the int32 property";
                    expect(isPropertyCheckboxEnabled(ctx, "overlapping_both_high_and_low_range")) << "selecting a float32 property keeps another float32 property enabled";

                    ctx->ItemClick("**/float64_number");
                    closePopupWithDone(ctx);
                    gState->waitUntil(ctx, "the UI is aware that the control has been connected", [] { return !getTargetMapForBlock("controlNumber").empty(); });
                    expect(targetMapHasExactly("controlNumber", {{"targetA", "low_range"}})) << "the float64 property is not connected, target_nap: " << getTargetMapForBlock("controlNumber");
                };

                "when opening a new popup for a number control, options with different number types are not shown"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropConnectToTargetAndProperty(ctx, editor, "controlNumber", "targetA", "low_range");

                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "targetB");
                    expect(doesItemWithPropertyNameExist(ctx, "low_range")) << "float32 is valid";
                    expect(!doesItemWithPropertyNameExist(ctx, "float64_number")) << "no float64";
                    expect(!doesItemWithPropertyNameExist(ctx, "int32_number")) << "no int32";
                    closePopupWithEscape(ctx);
                };

                "selecting an enum for a choice control disables enums with other variants"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlChoice", "targetA");
                    for (const char* property : {"shape", "other_shape", "color"}) {
                        expect(isPropertyCheckboxEnabled(ctx, property)) << property << " is enabled initially";
                    }

                    ctx->ItemClick("**/shape");
                    expect(isPropertyCheckboxEnabled(ctx, "other_shape")) << "selecting a Shape enum keeps the other Shape enum enabled";
                    expect(!isPropertyCheckboxEnabled(ctx, "color")) << "selecting a Shape enum disables a selection of Color enum";

                    ctx->ItemClick("**/color");
                    ctx->ItemClick("**/other_shape");
                    closePopupWithDone(ctx);
                    gState->waitUntil(ctx, "the UI is aware that the control has been connected", [] { return !getTargetMapForBlock("controlChoice").empty(); });
                    expect(targetMapHasExactly("controlChoice", {{"targetA", "shape"}, {"targetA", "other_shape"}})) << "both Shapes and not the Color are connected, target_map " << getTargetMapForBlock("controlChoice");
                };

                "a choice control which is already connected does not get incompatible enum types when making additional connections"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropConnectToTargetAndProperty(ctx, editor, "controlChoice", "targetA", "shape");

                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlChoice", "targetB");
                    expect(doesItemWithPropertyNameExist(ctx, "shape")) << "the same enum type is valid";
                    expect(doesItemWithPropertyNameExist(ctx, "other_shape")) << "the same enum type is valid";
                    expect(!doesItemWithPropertyNameExist(ctx, "color")) << "different enum type is disabled";
                    closePopupWithEscape(ctx);
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A UI control is operated from its block in the flowgraph");
            t->GuiFunc   = pageGuiFunc; // without the toolbar, so the block in the flowgraph is the only place where the control is drawn

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_dragdrop.grc");
                gState->waitUntil(ctx, "sink1 is not visible to start out", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); });

                gState->sendSetting("controlTrigger", {{"target_map", std::string("sink1:visible")}});
                gState->waitUntil(ctx, "controlTrigger -> sink1", [] {
                    const UiGraphBlock* trigger = findRootChildByName("controlTrigger");
                    return getTargetMapForBlock("controlTrigger") == "sink1:visible" && trigger != nullptr && trigger->blockSettings.value_or<std::string>("target_map", std::string{}) == "sink1:visible";
                });
                ctx->Yield(2); // the block resizes: the node editor needs two frames to settle

                "the button for the trigger is in the block itself"_test = [&] {
                    const ImRect button = canvasItemRect(ctx, "**/Trig");
                    editor.makeCurrent();
                    const auto   nodeId       = ax::NodeEditor::NodeId(findRootChildByName("controlTrigger"));
                    const ImVec2 nodePosition = ax::NodeEditor::GetNodePosition(nodeId);
                    expect(ImRect(nodePosition, nodePosition + ax::NodeEditor::GetNodeSize(nodeId)).Contains(button));
                };

                "pressing the button sets the targeted property"_test = [&] {
                    clickCanvasItem(ctx, editor, "**/Trig");
                    gState->waitUntil(ctx, "sink1 is visible", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", true); });
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI-controlled properties in the block properties panel are marked as locked");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                openBlockPanel(ctx, editor, findRootChildByName("sinkA"));
                ctx->SetRef("//BlockControlsPanel");

                "a locked property shows the Unlink and Jump to control buttons in place of its editor"_test = [&] {
                    expect(gState->blockHasStringKeyValuePair("sinkA", "signal_name", "alpha")) << fatal;
                    expect(!ctx->ItemExists("**/##parameter_signal_name")) << "a locked property has no editor";
                    expect(ctx->ItemExists("**/Unlink##unlink_signal_name"));
                    expect(ctx->ItemExists("**/Jump to control##jumpToControl_signal_name"));
                    captureScreenshot(*ctx);
                };

                "the buttons of a locked property are on one line"_test = [&] {
                    const ImRect unlink = ctx->ItemInfo("**/Unlink##unlink_signal_name").RectFull;
                    const ImRect jump   = ctx->ItemInfo("**/Jump to control##jumpToControl_signal_name").RectFull;
                    expect(eq(unlink.Min.y, jump.Min.y));
                    expect(unlink.Max.x <= jump.Min.x) << "the buttons do not overlap";
                };

                "an unlocked property keeps its editor and has no Unlink or Jump to control button"_test = [&] {
                    expect(ctx->ItemExists("**/##parameter_signal_unit"));
                    expect(!ctx->ItemExists("**/Unlink##unlink_signal_unit"));
                    expect(!ctx->ItemExists("**/Jump to control##jumpToControl_signal_unit"));
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "ImPropertyReadout shouldn't cause a property to become locked in the properties edit panel");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&         editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_readout.grc");
                UiGraphBlock* sink   = findRootChildByName("sinkA");
                expect(sink != nullptr) << fatal << "sinkA not found";
                openBlockPanel(ctx, editor, sink);
                ctx->SetRef("//BlockControlsPanel");

                "block is connected to signal_quantity"_test = [&] { //
                    expect(sink->ownerGraph->uiControlledProperties(*sink).contains("signal_quantity")) << fatal;
                };

                "target property still has its editor and not the UI for a locked property"_test = [&] {
                    expect(ctx->ItemExists("**/##parameter_signal_quantity"));
                    expect(!ctx->ItemExists("**/Unlink##unlink_signal_quantity"));
                    expect(!ctx->ItemExists("**/Jump to control##jumpToControl_signal_quantity"));
                };

                "locking does still work for non-viewonly controls"_test = [&] {
                    expect(!ctx->ItemExists("**/##parameter_signal_name"));
                    expect(ctx->ItemExists("**/Unlink##unlink_signal_name"));
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Unlink opens a dialog to remove or edit UI control connections");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                "a single direct connection is removed without a dialog"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    openBlockPanel(ctx, editor, findRootChildByName("sinkA"));
                    clickLockedPropertyButton(ctx, editor, "**/Unlink##unlink_signal_quantity");
                    ctx->Yield();
                    expect(frontmostPopupId() == 0u) << "no dialog should appear for a single direct connection";
                    gState->waitUntil(ctx, "the entry has been removed from the control's target_map", [] { return getTargetMapForBlock("controlA").empty(); });
                    finishUiControlTest();
                };

                "if there is a glob type connection, then the unlink dialog should open"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    openBlockPanel(ctx, editor, findRootChildByName("sinkA"));
                    clickLockedPropertyButton(ctx, editor, "**/Unlink##unlink_signal_name");
                    ctx->SetRef("Modify Connections");
                    expect(ctx->ItemExists("**/##connected0")) << fatal << "the glob connection is shown in the dialog";

                    ctx->ItemClick("**/##connected0");
                    ctx->Yield(2);
                    captureScreenshot(*ctx);
                    expectStaysTrue(ctx, {"controlB"}, [] { return getTargetMapForBlock("controlB") == "*:signal_name"; }, "unchecking doesn't change the target_map, you have to press Done");
                    ctx->ItemClick("**/Cancel");
                    gState->waitUntil(ctx, "cancel closed the popup", [] { return frontmostPopupId() == 0u; });
                    ctx->SetRef("Test Window");
                    expectStaysTrue(ctx, {"controlB"}, [] { return getTargetMapForBlock("controlB") == "*:signal_name"; }, "if you press cancel, nothing is changed");

                    clickLockedPropertyButton(ctx, editor, "**/Unlink##unlink_signal_name");
                    ctx->SetRef("Modify Connections");
                    ctx->ItemClick("**/##connected0");
                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "pressing Done applies the changes", [] { return getTargetMapForBlock("controlB").empty(); });
                    finishUiControlTest();
                };

                "multiple direct connections open the dialog as well"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    openBlockPanel(ctx, editor, findRootChildByName("sinkB"));
                    clickLockedPropertyButton(ctx, editor, "**/Unlink##unlink_signal_quantity");
                    ctx->SetRef("Modify Connections");
                    expect(ctx->ItemExists("**/##connected0") && ctx->ItemExists("**/##connected1")) << fatal << "both connections are listed";

                    ctx->ItemClick("**/##connected0");
                    ctx->ItemClick("**/##connected1");
                    ctx->ItemClick("**/##connected1");
                    expectStaysTrue(ctx, {"controlC", "controlD"}, [] { return getTargetMapForBlock("controlC") == "sinkB:signal_quantity" && getTargetMapForBlock("controlD") == "sinkB:signal_quantity"; }, "checking/unchecking should not apply changes");
                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "the one deselected connection was removed", [] { return getTargetMapForBlock("controlC").empty() != getTargetMapForBlock("controlD").empty(); });
                    expect((getTargetMapForBlock("controlC") == "sinkB:signal_quantity") != (getTargetMapForBlock("controlD") == "sinkB:signal_quantity")) << "the connection that was still selected is still present";
                    finishUiControlTest();
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "jump to control functionality");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                "if there is only one ui control, it gets focused without a dialog"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    openBlockPanel(ctx, editor, findRootChildByName("sinkA"));
                    clickLockedPropertyButton(ctx, editor, "**/Jump to control##jumpToControl_signal_name");
                    ctx->Yield();
                    expect(frontmostPopupId() == 0u) << "a single controller needs no chooser";
                    waitForSettledView(ctx, editor);
                    expectBlockCenteredAtDefaultZoom(editor, "controlB");
                    finishUiControlTest();
                };

                "if there are multiple UI control blocks controlling a property, a dialog opens asking which one to jump to"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    openBlockPanel(ctx, editor, findRootChildByName("sinkB"));
                    clickLockedPropertyButton(ctx, editor, "**/Jump to control##jumpToControl_signal_quantity");
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    expect(ctx->ItemExists("**/controlC") && ctx->ItemExists("**/controlD")) << fatal << "both controllers are in the popup";

                    ctx->ItemClick("**/controlC");
                    waitForSettledView(ctx, editor);
                    expectBlockCenteredAtDefaultZoom(editor, "controlC");
                    expect(frontmostPopupId() != 0u) << "if you select a controller to jump to, it does not close the popup";

                    ctx->ItemClick("**/controlD");
                    waitForSettledView(ctx, editor);
                    expectBlockCenteredAtDefaultZoom(editor, "controlD");

                    ctx->ItemClick("**/Done");
                    gState->waitUntil(ctx, "done closed the popup", [] { return frontmostPopupId() == 0u; });
                    ctx->SetRef("Test Window");
                    expect(frontmostPopupId() == 0u) << "Done closes the popup";
                    finishUiControlTest();
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI control blocks connections list");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                "the label of the only control block of a property"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    clickCanvasItem(ctx, editor, "**/sinkA.signal_quantity.controlA.label");
                    waitForSettledView(ctx, editor);
                    expectBlockCenteredAtDefaultZoom(editor, "controlA");
                    finishUiControlTest();
                };

                "when several control blocks control the same property, induvidual labels still work for jumping to control"_test = [ctx] {
                    for (const char* controlName : {"controlC", "controlD"}) {
                        auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                        clickCanvasItem(ctx, editor, std::format("**/sinkB.signal_quantity.{}.label", controlName).c_str());
                        waitForSettledView(ctx, editor);
                        expectBlockCenteredAtDefaultZoom(editor, controlName);
                        finishUiControlTest();
                    }
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Using connection indicator to unlink UI control");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                "a single direct connection is removed immediately"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    moveMouseToCanvasItem(ctx, editor, "**/sinkA.signal_quantity.controlA.unlink");
                    ctx->MouseDown(ImGuiMouseButton_Left);
                    ctx->Yield();
                    captureScreenshot(*ctx);
                    expectStaysTrue(ctx, {"controlA"}, [] { return getTargetMapForBlock("controlA") == "sinkA:signal_quantity"; }, "button should be act on release not act on press");
                    ctx->MouseUp(ImGuiMouseButton_Left);
                    ctx->Yield();
                    expect(frontmostPopupId() == 0u) << "no dialog should happen";
                    gState->waitUntil(ctx, "entry has been removed from target_map", [] { return getTargetMapForBlock("controlA").empty(); });
                    finishUiControlTest();
                };

                "if there's a glob connection, then we open the ModifyConnections popup and let the user handle it explicitly"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    expect(editor._editPaneContext.selectedBlock() == nullptr) << fatal << "the block panel is closed";
                    clickCanvasItem(ctx, editor, "**/sinkA.signal_name.controlB.unlink");
                    ctx->SetRef("Modify Connections");
                    expect(ctx->ItemExists("**/##connected0")) << fatal << "the glob connection is shown in the dialog";
                    ctx->ItemClick("**/##connected0");
                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "pressing Done applies the changes", [] { return getTargetMapForBlock("controlB").empty(); });
                    finishUiControlTest();
                };

                "if there's multiple non-glob connections, it also open the Modify Connections dialog"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    clickCanvasItem(ctx, editor, "**/sinkB.signal_quantity.controlD.unlink");
                    ctx->SetRef("Modify Connections");
                    expect(ctx->ItemExists("**/##connected0") && ctx->ItemExists("**/##connected1")) << fatal << "both connections are listed";
                    ctx->ItemClick("**/Cancel");
                    ctx->SetRef("Test Window");
                    expectStaysTrue(ctx, {"controlC", "controlD"}, [] { return getTargetMapForBlock("controlC") == "sinkB:signal_quantity" && getTargetMapForBlock("controlD") == "sinkB:signal_quantity"; }, "Cancel should cancel the operation");
                    finishUiControlTest();
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "list of targets with unlink buttons drawn below UI control blocks");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");

                static constexpr const char* specificTargetUnlinkButton = "**/controlA.target.sinkA:signal_quantity.unlink";
                static constexpr const char* globTargetUnlinkButton     = "**/controlB.target.*:signal_name.unlink";

                "the target list is drawn below the control block, within its horizontal extent"_test = [&] {
                    const ImRect button = canvasItemRect(ctx, specificTargetUnlinkButton);
                    editor.makeCurrent();
                    const auto   nodeId       = ax::NodeEditor::NodeId(findRootChildByName("controlA"));
                    const ImVec2 nodePosition = ax::NodeEditor::GetNodePosition(nodeId);
                    const ImVec2 nodeSize     = ax::NodeEditor::GetNodeSize(nodeId);
                    expect(ge(button.Min.y, nodePosition.y + nodeSize.y)) << "drawn below the block";
                    expect(ge(button.Min.x, nodePosition.x) && le(button.Max.x, nodePosition.x + nodeSize.x)) << "drawn between the min and max X of the block";
                };

                "pressing the line above the dot of a target removes that entry from the target_map"_test = [&] {
                    clickCanvasItem(ctx, editor, specificTargetUnlinkButton);
                    gState->waitUntil(ctx, "the entry naming a block has been removed", [] { return getTargetMapForBlock("controlA").empty(); });
                    clickCanvasItem(ctx, editor, globTargetUnlinkButton);
                    gState->waitUntil(ctx, "the glob entry has been removed", [] { return getTargetMapForBlock("controlB").empty(); });
                    expect(getTargetMapForBlock("controlC") == "sinkB:signal_quantity" && getTargetMapForBlock("controlD") == "sinkB:signal_quantity") << "other control blocks keep their targets";
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI control drag handle");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");

                const UiGraphBlock* control = findRootChildByName("controlA");
                expect(control != nullptr) << fatal;

                "even if there are not control targets, the handle is still present"_test = [&] {
                    clickCanvasItem(ctx, editor, "**/controlA.target.sinkA:signal_quantity.unlink");
                    expect(gState->waitUntil(ctx, "the target has been removed", [] { return getTargetMapForBlock("controlA").empty(); })) << fatal;
                    expect(gState->waitUntil(ctx, "the line segment of the target is gone", [&] { return !ctx->ItemExists("**/controlA.target.sinkA:signal_quantity.unlink"); }));
                    expect(ge(canvasItemRect(ctx, "**/controlA.uiDragHandle").Min.y, getBlockRegionCanvasSpace(editor, control).Max.y)) << "below the block";
                    captureScreenshot(*ctx);
                };

                "drag the drag handle to begin making a connection"_test = [&] {
                    pressAndHoldUiControlDragHandle(ctx, editor, control);
                    ctx->MouseMoveToPos(nodeCentreOnScreen(editor, control));
                    ctx->MouseUp(ImGuiMouseButton_Left);
                    expect(gState->waitUntil(ctx, "the drag has ended", [&] { return !editor._blockDragConnect.has_value(); }));
                    expect(frontmostPopupId() == 0u) << "no property selector opens";
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Filter and Remove filter actions");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto&               editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                const UiGraphBlock* sink   = findRootChildByName("sinkA");
                expect(sink != nullptr) << fatal;

                "filter a block from its context menu"_test = [&] {
                    expect(editor._filterBlock == nullptr) << fatal << "no filter is set after loading";
                    clickInBlockContextMenu(ctx, editor, sink, "Filter");
                    expect(editor._filterBlock == sink) << fatal;
                    expect(frontmostPopupId() == 0u) << "the menu closes";
                    captureScreenshot(*ctx);
                };

                "remove filter context menu item is present for filtered block"_test = [&] {
                    clickInBlockContextMenu(ctx, editor, sink, "Remove filter");
                    expect(editor._filterBlock == nullptr) << fatal;
                };

                "remove filter context menu option when right clicking background of flowgraph"_test = [&] {
                    expect(editor._filterBlock == nullptr) << fatal;
                    ctx->SetRef(rightClickBackgroundAndReturnContextMenu(ctx, editor));
                    expect(!ctx->ItemExists("Remove filter"));
                    ctx->PopupCloseAll();
                    ctx->Yield();

                    clickInBlockContextMenu(ctx, editor, sink, "Filter");
                    expect(editor._filterBlock == sink) << fatal;
                    ctx->SetRef(rightClickBackgroundAndReturnContextMenu(ctx, editor));
                    ctx->ItemClick("Remove filter");
                    ctx->Yield();
                    ctx->SetRef("Test Window");
                    expect(editor._filterBlock == nullptr);
                    expect(frontmostPopupId() == 0u) << "context menu closed";
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Block menu button");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&               editor     = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                const UiGraphBlock* sink       = findRootChildByName("sinkA");
                const char*         menuButton = "**/sinkA.menuButton";
                expect(sink != nullptr) << fatal;

                "blocks have menu button"_test = [&] {
                    for (const char* blockName : {"sinkA", "sinkB", "controlA"}) {
                        expect(ctx->ItemExists(std::format("**/{}.menuButton", blockName).c_str())) << blockName;
                    }
                };

                "opening menu with left click"_test = [&] {
                    editor._editPaneContext.setSelectedBlock(nullptr, nullptr);
                    ctx->Yield();
                    clickCanvasItem(ctx, editor, menuButton);
                    const ImGuiID contextMenuId = frontmostPopupId();
                    expect(contextMenuId != 0u) << fatal << "the menu opens";
                    expect(eq(editor._selectedBlockUniqueName, sink->blockUniqueName));
                    expect(!editor._editPaneContext.selectedBlock()) << "clicking the button does not select the block";

                    ctx->SetRef(contextMenuId);
                    ctx->ItemClick("Filter");
                    ctx->Yield();
                    ctx->SetRef("Test Window");
                    expect(editor._filterBlock == sink) << "the menu is the block context menu";
                    expect(frontmostPopupId() == 0u) << "the menu closes";
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A page of the block context menu sheet closes when the selected block stops drawing it");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gr::on_scope_exit restoreStyle                 = [] { LookAndFeel::mutableInstance().choiceMenuStyle = ChoiceMenuStyle::Desktop; };
                LookAndFeel::mutableInstance().choiceMenuStyle = ChoiceMenuStyle::Sheet;

                auto&               editor          = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                const UiGraphBlock* signalGenerator = findRootChildByName("signalGenerator1");
                const UiGraphBlock* clockSource     = findRootChildByName("clockSource1");
                expect(signalGenerator != nullptr && clockSource != nullptr) << fatal;
                gState->dashboard->session.graphModel.requestAvailableBlocksTypesUpdate();
                gState->waitUntil(ctx, "the signal generator has more than one parametrization, so its menu has a \"Change type to...\" page", [signalGenerator] {
                    const auto parametrizations = gState->dashboard->session.graphModel.availableParametrizationsFor(signalGenerator->blockTypeName).availableParametrizations;
                    return parametrizations != nullptr && parametrizations->size() > 1UZ;
                });
                expect(!gState->dashboard->session.graphModel.availableParametrizationsFor(clockSource->blockTypeName).availableParametrizations) << fatal << "the clock source has no \"Change type to...\" page";

                const auto isMenuOpenAndStill = [] { return frontmostPopupWindow() != nullptr && !gr::od::detail::isAnyPopupSheetAnimating(); };
                const auto isPageShown        = [ctx] { return ctx->ItemExists(gr::od::detail::kSheetBackButtonLabel); }; // the root page has no back button

                clickNode(ctx, editor, signalGenerator, ImGuiMouseButton_Right);
                gState->waitUntil(ctx, "the block context menu sheet is open and does not move", isMenuOpenAndStill);
                ctx->SetRef(frontmostPopupWindow());
                ctx->ItemClick("**/Change type to...");
                gState->waitUntil(ctx, "the \"Change type to...\" page is shown", [&] { return isMenuOpenAndStill() && isPageShown(); });

                editor._selectedBlockUniqueName = clockSource->blockUniqueName;
                gState->waitUntil(ctx, "the root page is shown", [&] { return isMenuOpenAndStill() && !isPageShown(); });
                expect(!ctx->ItemExists("**/Change type to..."));
                expect(ctx->ItemExists("**/Filter"));

                ctx->ItemClick(gr::od::detail::kSheetCloseButtonLabel);
                gState->waitUntil(ctx, "the block context menu sheet is closed", [] { return frontmostPopupWindow() == nullptr; });
                ctx->SetRef("Test Window");
                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "change block type via submenu");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto&               editor          = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                const UiGraphBlock* signalGenerator = findRootChildByName("signalGenerator1");
                expect(signalGenerator != nullptr) << fatal;
                UiGraphModel& graphModel = gState->dashboard->session.graphModel;
                graphModel.requestAvailableBlocksTypesUpdate();
                gState->waitUntil(ctx, "parameterizations are visible", [&graphModel, signalGenerator] {
                    const auto parametrizations = graphModel.availableParametrizationsFor(signalGenerator->blockTypeName).availableParametrizations;
                    return parametrizations != nullptr && parametrizations->size() > 1UZ;
                });
                const auto        typeParameters        = graphModel.availableParametrizationsFor(signalGenerator->blockTypeName);
                const auto        otherParametrization  = std::ranges::find_if(*typeParameters.availableParametrizations, [&typeParameters](const std::string& parametrization) { return parametrization != typeParameters.parametrization; });
                const std::string chosenParametrization = *otherParametrization;
                const std::string chosenTypeName        = typeParameters.baseType + chosenParametrization;

                clickNode(ctx, editor, signalGenerator, ImGuiMouseButton_Right);
                openSubmenuOfBlockContextMenu(ctx, "Change type to...");
                ctx->ItemClick(chosenParametrization.c_str());
                ctx->SetRef("Test Window");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlockReplaced)) << fatal;
                expect(gState->waitUntil(ctx, "the graph model reflects requested block changes", [&chosenTypeName] {
                    const UiGraphBlock* block = findRootChildByName("signalGenerator1");
                    return block != nullptr && block->blockTypeName == chosenTypeName;
                }));

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI control blocks stay in the root graph when a selection which contains them is grouped");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_dragdrop.grc");

                constexpr std::array regularBlockNames{"clockSource1", "signalGenerator1", "sink1"};
                constexpr std::array controlBlockNames{"controlNumber", "controlToggle", "controlText", "controlText2", "controlTrigger", "controlChoice", "readout"};
                const auto           uniqueNamesOf = [](const auto& blockNames) {
                    std::vector<std::string> uniqueNames;
                    for (const char* blockName : blockNames) {
                        const UiGraphBlock* block = findRootChildByName(blockName);
                        expect(block != nullptr) << fatal << blockName << " is in the root graph before grouping";
                        uniqueNames.push_back(block->blockUniqueName);
                    }
                    return uniqueNames;
                };
                const std::vector<std::string> regularUniqueNames = uniqueNamesOf(regularBlockNames);
                const std::vector<std::string> controlUniqueNames = uniqueNamesOf(controlBlockNames);

                selectAllVisibleNodes(ctx, editor);
                auto selectedUniqueNames = editor.selectedBlockUniqueNames();
                auto allUniqueNames      = regularUniqueNames;
                allUniqueNames.insert(allUniqueNames.end(), controlUniqueNames.cbegin(), controlUniqueNames.cend());
                std::ranges::sort(selectedUniqueNames);
                std::ranges::sort(allUniqueNames);
                expect(selectedUniqueNames == allUniqueNames) << fatal << "selection should include the UI control blocks";

                clickInBlockContextMenu(ctx, editor, findRootChildByName("signalGenerator1"), "Group blocks");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksGrouped)) << fatal << "the scheduler reports that grouping was successful";

                gState->waitUntil(ctx, "non-ui blocks have been grouped normally", [&regularUniqueNames] {
                    UiGraphBlock* subgraph = findSubgraphInCurrentRoot();
                    return subgraph && std::ranges::all_of(regularUniqueNames, [subgraph](const std::string& uniqueName) { //
                        return subgraph->findBlockByUniqueName(uniqueName) != nullptr && findRootChildByUniqueName(uniqueName) == nullptr;
                    });
                });

                UiGraphBlock* subgraph = findSubgraphInCurrentRoot();
                for (const std::string& uniqueName : controlUniqueNames) {
                    const UiGraphBlock* control = findRootChildByUniqueName(uniqueName);
                    expect(control != nullptr) << fatal << uniqueName << " is a ui control which is a child of the root graph";
                    expect(subgraph->findBlockByUniqueName(uniqueName) == nullptr) << uniqueName << " is a ui control which is not present in the subgraph created by grouping";
                }
                expect(eq(gState->currentRootBlock().childBlocks.size(), controlBlockNames.size() + 1UZ)) << "the root graph holds the UI control blocks and the new subgraph";

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "One graph with and without editor controls, as loaded and after a relayout");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                for (const bool showControls : {true, false}) {
                    gState->flowgraphPage.showEditorControls = showControls;
                    auto& editor                             = loadGraph(ctx, 8UZ, /*scattered*/ true);
                    waitForSettledView(ctx, editor);

                    const auto stored = [] {
                        std::vector<ImVec2> positions;
                        for (const auto& block : gState->blocks()) {
                            positions.emplace_back(block->storedXY ? ImVec2(block->storedXY->x, block->storedXY->y) : ImVec2(-1.f, -1.f));
                        }
                        return positions;
                    }();
                    expect(nodePositions(editor) == stored) << "as loaded: blocks keep their stored positions, not arranged";
                    expect(approx(viewZoom(editor), 1.f, 1e-3f)) << "as loaded: not fitted";
                    captureScreenshot(*ctx, "Fit Window");

                    gState->flowgraphPage.requestRelayout();
                    waitForSettledView(ctx, editor);
                    expect(nodePositions(editor) != stored) << "after the relayout the blocks are arranged";
                    expect(allNodesInView(editor)) << "after the relayout the whole graph is visible";
                    if (showControls) {
                        expect(allNodesAboveButtonBar(editor, 53.f)) << "the button bar covers no block";
                    }
                    captureScreenshot(*ctx, "Fit Window");

                    gState->stopScheduler();
                }
                gState->flowgraphPage.showEditorControls = true;
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "we can draw valid imgui slider for values with min/max ranges, regression test");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "doubleToNumericLimit");

                "control exists"_test = [&] { expect(ctx->ItemExists("**/##parameter_value")); };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "valid number editor for int64 with extremely large min and max values");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "int64ToNumericLimit");

                "control exists"_test = [&] { expect(ctx->ItemExists("**/##parameter_value")); };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "keypad editor field's text input");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "unlimitedDouble");

                "typing into the text input of the keypad"_test = [&] {
                    expect(gState->blockHasBasicTypeKeyValuePair<double>("unlimitedDouble", "value", 1.)) << fatal;
                    // reached by tab, without a click, which would open the keypad popup: tabbing keeps the keypad closed and does not skip the item
                    const ImGuiID fieldId = ctx->ItemInfo("**/##parameter_value").ID;
                    ctx->NavMoveTo("**/##parameter_value");
                    // the only tab-navigation target: the tab cannot leave it
                    ctx->KeyPress(ImGuiKey_Tab);
                    expect(ImGui::GetActiveID() == fieldId) << fatal << "the text input of the field is activated by tab";
                    ctx->KeyCharsReplaceEnter("5");
                    expect(!components::InputKeypad::isVisible());
                    const auto changed = [] { return gState->setting("unlimitedDouble", "value").value_or(1.) == 5.; };
                    for (int frame = 0; frame < 60 && !changed(); ++frame) {
                        gState->dashboard->session.receiveMessages();
                        ctx->Yield();
                    }
                    expect(changed()) << "the setting is " << gState->setting("unlimitedDouble", "value").value_or(1.);
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "right clicking a slider or numeric editor to edit the value as text");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "unlimitedDouble");
                const ImGuiID fieldId = ctx->ItemInfo("**/##parameter_value").ID;

                "using right click interaction can be used to set value via ui control"_test = [&] {
                    expect(gState->blockHasBasicTypeKeyValuePair<double>("unlimitedDouble", "value", 1.)) << fatal;
                    ctx->ItemClick("**/##parameter_value", ImGuiMouseButton_Right);
                    expect(ImGui::TempInputIsActive(fieldId)) << fatal << "the editor is a text input";
                    expect(!components::InputKeypad::isVisible());
                    ctx->KeyCharsReplaceEnter("5");
                    expect(!ImGui::TempInputIsActive(fieldId)) << "enter confirms changes";
                    expect(gState->waitUntil(ctx, "the value gets set on the block", [] { return gState->blockHasBasicTypeKeyValuePair<double>("unlimitedDouble", "value", 5.); }));
                };

                "end text input by clicking outside it"_test = [&] {
                    ctx->ItemClick("**/##parameter_value", ImGuiMouseButton_Right);
                    expect(ImGui::TempInputIsActive(fieldId)) << fatal << "the editor is a text input";
                    const ImGuiWindow* panel = ctx->GetWindowByRef("//BlockControlsPanel");
                    expect(panel != nullptr) << fatal;
                    ctx->MouseMoveToPos(panel->InnerRect.Max - ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));
                    expect(ImGui::GetHoveredID() == 0U) << fatal << "click was in empty space";
                    ctx->MouseClick(ImGuiMouseButton_Left);
                    expect(!ImGui::TempInputIsActive(fieldId)) << "text input is gone";
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "Selecting a block previews its signal with hidden blocks which the flowgraph and other charts leave alone");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                const auto    restoreSettings = enableGraphPreviewsUntilTestEnds();
                auto&         editor          = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source          = rootChild("previewSource");

                editor.selectBlock(source);
                expect(eq(graphPreviews().occupiedCount(), 1UZ)) << fatal << "selecting a block with a previewable port adds a preview";
                const std::uint64_t previewId = graphPreviewIdOfTarget(source);
                waitUntilGraphPreviewIsConnected(ctx, previewId, /*withFft*/ false);

                const GraphPreview& preview = *graphPreviews().findById(previewId);
                const UiGraphBlock* sink    = graphPreviewBlock(previewId, GraphPreviewBlockRole::Sink);
                const UiGraphEdge*  edge    = incomingEdgeOf(*sink);

                "the preview's sink is fed by the first output port of the selected block"_test = [&] {
                    expect(sink->isHidden());
                    expect(graphPreviewBlock(previewId, GraphPreviewBlockRole::Fft) == nullptr) << "a signal over time needs no fft";
                    expect(edge->edgeSourcePort == findFirstValidPortForGraphPreview(source));
                    expect(edge->edgeSourcePort->portDirection == gr::PortDirection::OUTPUT);
                };

                "the flowgraph draws neither the hidden blocks nor their edges"_test = [&] {
                    ctx->Yield(); // one frame drawn with the hidden blocks in the graph model
                    auto* editorContext = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(editor._editorPtr);
                    expect(editorContext->FindNode(ax::NodeEditor::NodeId(sink)) == nullptr) << "no node for the hidden sink";
                    expect(editorContext->FindLink(ax::NodeEditor::LinkId(edge)) == nullptr) << "no link to the hidden sink";
                    expect(editorContext->FindNode(ax::NodeEditor::NodeId(&source)) != nullptr) << "the previewed block has its node";
                };

                "the preview's chart is in no graph, and draws only the preview's sink"_test = [&] {
                    expect(std::ranges::none_of(gState->dashboard->session.graph().blocks(), [&preview](const auto& block) { return block == preview.chart; }));
                    expect(grc_compat::getBlockSinkNames(preview.chart.get()) == std::vector<std::string>{sink->blockName});
                    const auto& chart = *static_cast<const charts::XYChart*>(preview.chart->raw());
                    gState->waitUntil(ctx, "the drawn chart binds the preview's sink", [&chart] { return chart.signalSinkCount() == 1UZ; });
                    expect(eq(chart.signalSinks().front()->name(), std::string_view(sink->blockName)));
                };

                "no other chart can find the preview's sink by the user's signal name"_test = [&] {
                    const auto sinksOfUserSignal = charts::SinkRegistry::instance().findSinks([](const SignalSink& candidate) { return candidate.name() == "previewSignal" || candidate.signalName() == "previewSignal"; });
                    expect(eq(sinksOfUserSignal.size(), 1UZ)) << "the user's signal names only the user's sink";
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "hidden blocks are not included in yaml serialization");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                const auto    restoreSettings = enableGraphPreviewsUntilTestEnds();
                auto&         editor          = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source          = rootChild("previewSource");

                editor.selectBlock(source);
                graphPreviews().setChartKind(graphModel(), graphPreviewIdOfTarget(source), GraphPreviewChartKind::Frequency);
                const std::uint64_t previewId = graphPreviewIdOfTarget(source);
                waitUntilGraphPreviewIsConnected(ctx, previewId, /*withFft*/ true);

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
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "An input port is previewed with the output port which feeds it");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                const auto          restoreSettings = enableGraphPreviewsUntilTestEnds();
                auto&               editor          = loadGraphPreviewGraph(ctx);
                UiGraphBlock&       userSink        = rootChild("previewUserSink");
                const UiGraphBlock& source          = rootChild("previewSource");

                editor.selectBlock(userSink);
                const std::uint64_t previewId = graphPreviewIdOfTarget(userSink);
                waitUntilGraphPreviewIsConnected(ctx, previewId, /*withFft*/ false);
                expect(findFirstValidPortForGraphPreview(userSink)->portDirection == gr::PortDirection::INPUT);
                expect(incomingEdgeOf(*graphPreviewBlock(previewId, GraphPreviewBlockRole::Sink))->edgeSourcePort->ownerBlock == &source);
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "A preview of an output port also shows the signal of the first input port of the same type, in the same chart");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                using enum GraphPreviewBlockRole;
                using enum GraphPreviewChartKind;
                const auto restoreSettings = enableGraphPreviewsUntilTestEnds();
                auto&      editor          = loadGraphPreviewGraph(ctx);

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
                    expect(incomingEdgeOf(*outputSink)->edgeSourcePort == ports[0UZ]);
                    expect(eq(incomingEdgeOf(*inputSink)->edgeSourcePort->ownerBlock->blockName, std::string("previewSource")));
                    expect(inputSink->blockName.starts_with("previewCopy input preview")) << inputSink->blockName;
                    expect(grc_compat::getBlockSinkNames(graphPreviews().findById(timeId)->chart.get()) == std::vector<std::string>{outputSink->blockName, inputSink->blockName});
                };

                std::uint64_t frequencyId                                                       = 0;
                "a frequency preview puts an FFT between each previewed port and its sink"_test = [&] {
                    graphPreviews().setChartKind(graphModel(), timeId, Frequency);
                    frequencyId = graphPreviewIdOfTarget(rootChild("previewCopy"));
                    expect(frequencyId != timeId) << fatal;
                    waitUntilGraphPreviewSinksAreConnected(ctx, frequencyId, 2UZ);
                    expect(eq(findGraphPreviewBlocks(gatherAllGraphPreviewBlocks(graphModel()), frequencyId, Fft).size(), 2UZ));
                    expect(eq(grc_compat::getBlockSinkNames(graphPreviews().findById(frequencyId)->chart.get()).size(), 2UZ));
                    waitUntilGraphPreviewBlocksAreRemoved(ctx, timeId);
                };

                const auto switchChartKindAndGetChartSinkNames = [ctx, &frequencyId](GraphPreviewChartKind chartKind) {
                    const std::shared_ptr<gr::BlockModel> chartBefore = graphPreviews().findById(frequencyId)->chart;
                    graphPreviews().setChartKind(graphModel(), frequencyId, chartKind);
                    expect(graphPreviews().findById(frequencyId) != nullptr) << fatal << "switching between frequency and spectrogram keeps the hidden blocks";
                    gState->waitUntil(ctx, "the chart gets replaced", [&frequencyId, &chartBefore] { return graphPreviews().findById(frequencyId)->chart != chartBefore; });
                    return grc_compat::getBlockSinkNames(graphPreviews().findById(frequencyId)->chart.get());
                };

                "a spectrogram shows only the signal of the output port, and frequency both again"_test = [&] {
                    const std::string outputSinkName = sinkOfPreviewedPort(frequencyId, *previewedPorts()[0UZ])->blockName;
                    expect(switchChartKindAndGetChartSinkNames(Spectrogram) == std::vector<std::string>{outputSinkName});
                    expect(eq(switchChartKindAndGetChartSinkNames(Frequency).size(), 2UZ));
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "A preview shows a single port unless an input port of the same type as the previewed output port has a signal");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                const auto        restoreSettings  = enableGraphPreviewsUntilTestEnds();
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
                    edgeData.insert_or_assign(std::pmr::string("_targetGraph"), owners->graph);
                    graphModel().sendMessage(makeMessage(gr::message::Command::Set, owners->scheduler, std::string(gr::scheduler::property::kEmplaceEdge), std::move(edgeData)));
                    gState->waitUntil(ctx, "the preview is recreated", [&unfedCopyName, unfedId] {
                        const GraphPreview* preview = graphPreviews().findByTarget(unfedCopyName);
                        return preview != nullptr && preview->id != unfedId;
                    });
                    const std::uint64_t fedId = graphPreviews().findByTarget(unfedCopyName)->id;
                    waitUntilGraphPreviewSinksAreConnected(ctx, fedId, 2UZ);
                    waitUntilGraphPreviewBlocksAreRemoved(ctx, unfedId);
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "The previews of the most recently selected blocks are kept, each in a fixed slot");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                const auto            restoreSettings                         = enableGraphPreviewsUntilTestEnds();
                constexpr std::size_t kMaxCount                               = 2UZ;
                LookAndFeel::mutableInstance().flowgraph.graphPreviewMaxCount = kMaxCount;
                auto&         editor                                          = loadGraphPreviewGraph(ctx);
                UiGraphBlock& first                                           = rootChild("previewSource");
                UiGraphBlock& second                                          = rootChild("previewSecondSource");
                UiGraphBlock& third                                           = rootChild("previewComplexSource");
                const auto    targets                                         = [] { return graphPreviews().previews | std::views::transform([](const std::optional<GraphPreview>& slot) { return slot ? slot->targetBlockUniqueName : std::string(); }) | std::ranges::to<std::vector>(); };

                editor.selectBlock(first);
                const std::uint64_t firstId = graphPreviewIdOfTarget(first);
                editor.selectBlock(second);
                const std::uint64_t secondId = graphPreviewIdOfTarget(second);
                expect(targets() == std::vector{first.blockUniqueName, second.blockUniqueName}) << "new previews fill the empty slots in order";
                waitUntilGraphPreviewIsConnected(ctx, firstId, false);
                waitUntilGraphPreviewIsConnected(ctx, secondId, false);

                "a preview beyond the maximum count replaces the least recently selected one, and its hidden blocks"_test = [&] {
                    editor.selectBlock(third);
                    expect(eq(graphPreviews().previews.size(), kMaxCount));
                    expect(targets() == std::vector{third.blockUniqueName, second.blockUniqueName});
                    waitUntilGraphPreviewBlocksAreRemoved(ctx, firstId);
                };

                "selecting a block which has a preview keeps it in its slot, with the same hidden blocks"_test = [&] {
                    const UiGraphBlock* sinkBefore = graphPreviewBlock(secondId, GraphPreviewBlockRole::Sink);
                    editor.selectBlock(second);
                    expect(targets() == std::vector{third.blockUniqueName, second.blockUniqueName});
                    expect(eq(graphPreviewIdOfTarget(second), secondId));
                    ctx->Yield();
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

                "a closed preview leaves its slot empty, and the next preview occupies it"_test = [&] {
                    graphPreviews().close(graphPreviewIdOfTarget(first));
                    expect(targets() == std::vector{std::string(), second.blockUniqueName});
                    editor.selectBlock(third);
                    expect(targets() == std::vector{third.blockUniqueName, second.blockUniqueName});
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
                            return reply.endpoint == gr::scheduler::property::kBlockEmplaced && reply.data.has_value() && gr::getProperty<std::uint64_t>(*reply.data, "parameters", "ui_constraints", kGraphPreviewIdUiConstraintsKey) == closedId;
                        };
                        const auto reply = std::ranges::find_if(gState->collectedMessages, isEmplacedSink);
                        return reply == gState->collectedMessages.end() ? std::string() : reply->data->value_or<std::string>("unique_name", {});
                    };
                    gState->waitUntil(ctx, "the sink of the closed preview arrived and was removed", [&emplacedSinkOfClosedPreview] {
                        const std::string sink = emplacedSinkOfClosedPreview();
                        return !sink.empty() && std::ranges::any_of(gState->collectedMessages, [&sink](const gr::Message& reply) { return reply.endpoint == gr::scheduler::property::kBlockRemoved && reply.data.has_value() && reply.data->value_or<std::string>("uniqueName", {}) == sink; });
                    });
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "A preview follows the port which its block previews, and is dropped when the block has none");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                const auto        restoreSettings  = enableGraphPreviewsUntilTestEnds();
                auto&             editor           = loadGraphPreviewGraph(ctx);
                UiGraphBlock&     twoInputSink     = rootChild("previewTwoInputSink");
                UiGraphBlock&     firstSource      = rootChild("previewSource");
                const std::string twoInputSinkName = twoInputSink.blockUniqueName;
                const std::string firstSourceName  = firstSource.blockUniqueName;
                const std::string firstSourcePort  = findFirstValidPortForGraphPreview(firstSource)->portName;
                const std::string secondSourceName = rootChild("previewSecondSource").blockUniqueName;

                const auto previewOfTwoInputSink  = [&twoInputSinkName] { return graphPreviews().findByTarget(twoInputSinkName); };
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
                    edgeData.insert_or_assign(std::pmr::string("_targetGraph"), owners->graph);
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
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "The carousel buttons cycle through the chart kinds available for a preview, and the context menu closes it");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                const auto restoreSettings                                 = enableGraphPreviewsUntilTestEnds();
                LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle = GraphPreviewStyle::BottomDock;
                auto&         editor                                       = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source                                       = rootChild("previewSource");

                editor.selectBlock(source);
                const std::uint64_t timeId = graphPreviewIdOfTarget(source);
                waitUntilGraphPreviewIsConnected(ctx, timeId, false);
                waitUntilBlockPanelIsOpenAndStays(ctx, editor);

                const auto clickNextChartKindButton     = [ctx](std::uint64_t previewId) { ctx->ItemClick(std::format("**/{}", gr::od::detail::graphPreviewNextChartKindButtonLabel(previewId)).c_str()); };
                const auto clickPreviousChartKindButton = [ctx](std::uint64_t previewId) { ctx->ItemClick(std::format("**/{}", gr::od::detail::graphPreviewPreviousChartKindButtonLabel(previewId)).c_str()); };

                std::uint64_t frequencyId                                                                                   = 0;
                "next switches to Frequency and recreates the hidden blocks with an FFT between the port and the sink"_test = [&] {
                    clickNextChartKindButton(timeId);
                    frequencyId = graphPreviewIdOfTarget(source);
                    expect(frequencyId != timeId) << fatal;
                    expect(graphPreviews().findByTarget(source.blockUniqueName)->chartKind == GraphPreviewChartKind::Frequency);
                    waitUntilGraphPreviewIsConnected(ctx, frequencyId, /*withFft*/ true);
                    const UiGraphBlock* fft = graphPreviewBlock(frequencyId, GraphPreviewBlockRole::Fft);
                    expect(incomingEdgeOf(*fft)->edgeSourcePort->ownerBlock == &source);
                    expect(incomingEdgeOf(*graphPreviewBlock(frequencyId, GraphPreviewBlockRole::Sink))->edgeSourcePort->ownerBlock == fft);
                    waitUntilGraphPreviewBlocksAreRemoved(ctx, timeId);
                };

                "next switches from Frequency to Spectrogram"_test = [&] {
                    const std::string                     sinkUniqueName = graphPreviewBlock(frequencyId, GraphPreviewBlockRole::Sink)->blockUniqueName;
                    const std::shared_ptr<gr::BlockModel> frequencyChart = graphPreviews().findById(frequencyId)->chart;
                    clickNextChartKindButton(frequencyId);
                    expect(graphPreviews().findById(frequencyId) != nullptr) << fatal << "same preview ID indicates that the optimization where blocks don't have to be reinstantiated is working";
                    expect(graphPreviews().findById(frequencyId)->chartKind == GraphPreviewChartKind::Spectrogram);
                    gState->waitUntil(ctx, "chart gets replaced", [frequencyId, &frequencyChart] { return graphPreviews().findById(frequencyId)->chart != frequencyChart; });
                    const GraphPreview& preview = *graphPreviews().findById(frequencyId);
                    expect(preview.chart->typeName().contains("WaterfallPlot"));
                    expect(grc_compat::getBlockSinkNames(preview.chart.get()) == grc_compat::getBlockSinkNames(frequencyChart.get()));
                    expect(eq(graphPreviewBlock(frequencyId, GraphPreviewBlockRole::Sink)->blockUniqueName, sinkUniqueName));
                };

                std::uint64_t wrappedTimeId                                                                 = 0;
                "a float signal offers no complex view, so next wraps around from Spectrogram to Time"_test = [&] {
                    clickNextChartKindButton(frequencyId);
                    wrappedTimeId = graphPreviewIdOfTarget(source);
                    expect(graphPreviews().findById(wrappedTimeId)->chartKind == GraphPreviewChartKind::Time) << fatal;
                    waitUntilGraphPreviewIsConnected(ctx, wrappedTimeId, false);
                };

                std::uint64_t spectrogramId                                                      = 0;
                "previous skips the complex view and wraps around from Time to Spectrogram"_test = [&] {
                    clickPreviousChartKindButton(wrappedTimeId);
                    spectrogramId = graphPreviewIdOfTarget(source);
                    expect(graphPreviews().findById(spectrogramId)->chartKind == GraphPreviewChartKind::Spectrogram) << fatal;
                    waitUntilGraphPreviewIsConnected(ctx, spectrogramId, /*withFft*/ true);
                };

                "Close preview removes the preview and its hidden blocks"_test = [&] {
                    openGraphPreviewContextMenuInDock(ctx, spectrogramId);
                    ctx->ItemClick(std::format("**/{}", kGraphPreviewCloseMenuItem).c_str());
                    ctx->SetRef("Test Window");
                    expect(eq(graphPreviews().occupiedCount(), 0UZ));
                    waitUntilGraphPreviewBlocksAreRemoved(ctx, spectrogramId);
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "A preview in the dock shows its close button while hovered, and a double-click on it focuses its block");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                const auto restoreSettings                                 = enableGraphPreviewsUntilTestEnds();
                LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle = GraphPreviewStyle::BottomDock;
                auto&         editor                                       = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source                                       = rootChild("previewSource");
                UiGraphBlock& other                                        = rootChild("previewSecondSource");

                editor.selectBlock(source);
                const std::uint64_t sourceId = graphPreviewIdOfTarget(source);
                editor.selectBlock(other);
                const std::uint64_t otherId = graphPreviewIdOfTarget(other);
                waitUntilGraphPreviewIsConnected(ctx, sourceId, false);
                waitUntilBlockPanelIsOpenAndStays(ctx, editor);
                expect(isGraphPreviewDockShown()) << fatal;

                "double-clicking a preview focuses its block without selecting it"_test = [&] {
                    expect(graphModel().selectedBlock == &other) << fatal;
                    ctx->ItemDoubleClick(std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(sourceId)).c_str(), ImGuiTestOpFlags_NoCheckHoveredId); // the area is no hoverable item: the chart under it is
                    waitForSettledView(ctx, editor);
                    expectBlockCenteredAtDefaultZoom(editor, "previewSource");
                    expect(graphModel().selectedBlock == &other);
                    editor.makeCurrent();
                    expect(!ax::NodeEditor::IsNodeSelected(ax::NodeEditor::NodeId(&source)));
                    expect(graphPreviews().previews[1UZ].has_value() && graphPreviews().previews[1UZ]->id == otherId) << "the previews keep their slots";
                };

                "hovering a preview shows its close button, which closes it"_test = [&] {
                    const std::string closeButton  = std::format("**/{}", gr::od::detail::graphPreviewCloseButtonLabel(otherId));
                    const auto        hoverPreview = [ctx](std::uint64_t previewId) { ctx->MouseMoveToPos(ctx->ItemInfo(std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(previewId)).c_str()).RectFull.GetCenter()); };
                    hoverPreview(sourceId);
                    expect(!ctx->ItemExists(closeButton.c_str())) << "no close button while another preview is hovered";
                    hoverPreview(otherId);
                    expect(ctx->ItemExists(closeButton.c_str())) << fatal;
                    ctx->ItemClick(closeButton.c_str());
                    expect(graphPreviews().findById(otherId) == nullptr);
                    waitUntilGraphPreviewBlocksAreRemoved(ctx, otherId);
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "Double-clicking a docked preview of a block in a closed subgraph opens the subgraph and focuses the block");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                const auto restoreSettings                                 = enableGraphPreviewsUntilTestEnds();
                LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle = GraphPreviewStyle::BottomDock;
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                while (gState->flowgraphPage.editorCount() > 1UZ) {
                    gState->flowgraphPage.popEditor();
                }
                ctx->SetRef("Test Window");

                gState->enterSubgraphEditor();
                FlowgraphEditor&  subgraphEditor      = gState->flowgraphPage.currentEditor();
                const std::string subgraphUniqueName  = subgraphEditor.rootBlock()->blockUniqueName;
                UiGraphBlock&     generator           = rootChild("subgraphSignalGenerator");
                const std::string generatorUniqueName = generator.blockUniqueName;
                subgraphEditor.selectBlock(generator);
                const std::uint64_t previewId = graphPreviewIdOfTarget(generator);
                waitUntilGraphPreviewIsConnected(ctx, previewId, false);

                gState->flowgraphPage.popEditor();
                expect(eq(gState->flowgraphPage.editorCount(), 1UZ)) << fatal;
                ctx->Yield(2);
                expect(isGraphPreviewDockShown()) << fatal << "the dock keeps the preview of a block in a subgraph which is no longer open";
                expect(graphPreviews().findById(previewId) != nullptr) << fatal;

                ctx->ItemDoubleClick(std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(previewId)).c_str(), ImGuiTestOpFlags_NoCheckHoveredId); // the area is no hoverable item: the chart under it is
                expect(eq(gState->flowgraphPage.editorCount(), 2UZ)) << fatal;
                FlowgraphEditor& reopenedEditor = gState->flowgraphPage.currentEditor();
                expect(eq(reopenedEditor.rootBlock()->blockUniqueName, subgraphUniqueName));
                waitForSettledView(ctx, reopenedEditor);
                expectBlockCenteredAtDefaultZoom(reopenedEditor, "subgraphSignalGenerator");
                expect(graphPreviews().findByTarget(generatorUniqueName) != nullptr);
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "A preview inside its block shows its close button while hovered, which closes it without reopening it");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                const auto restoreSettings                                 = enableGraphPreviewsUntilTestEnds();
                LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle = GraphPreviewStyle::Inline;
                auto&         editor                                       = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source                                       = rootChild("previewSource");
                editor.selectBlock(source);
                const std::uint64_t previewId = graphPreviewIdOfTarget(source);
                waitUntilGraphPreviewIsConnected(ctx, previewId, false);

                const std::string closeButton = std::format("**/{}", gr::od::detail::graphPreviewCloseButtonLabel(previewId));
                moveMouseToCanvasItem(ctx, editor, std::format("**/{}", gr::od::detail::graphPreviewAreaLabel(previewId)).c_str());
                expect(ctx->ItemExists(closeButton.c_str())) << fatal;
                clickCanvasItem(ctx, editor, closeButton.c_str());
                ctx->Yield(2);
                expect(graphPreviews().findByTarget(source.blockUniqueName) == nullptr) << "clicking the close button does not select the block, which would preview it again";
                waitUntilGraphPreviewBlocksAreRemoved(ctx, previewId);
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "switching away from the flowgraph page or disabling graph previews should cause the graph preview blocks to be erased from the graph altogether, after a delay");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                const auto    restoreSettings = enableGraphPreviewsUntilTestEnds();
                auto&         editor          = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source          = rootChild("previewSource");
                // note that we can pass the current time point to updateGraphPreviews(), so we can fake time passing and the test doesn't actually have to wait the graphPreviewRemovalDelay
                const auto delay = LookAndFeel::instance().flowgraph.graphPreviewRemovalDelay;

                "the previews are removed after the delay time is up"_test = [&] {
                    editor.selectBlock(source);
                    const std::uint64_t previewId = graphPreviewIdOfTarget(source);
                    waitUntilGraphPreviewIsConnected(ctx, previewId, false);
                    gState->flowgraphPage.updateGraphPreviews(gState->flowgraphPage._graphPreviewsLastShown + delay);
                    expect(graphPreviews().findById(previewId) != nullptr);
                    gState->flowgraphPage.updateGraphPreviews(gState->flowgraphPage._graphPreviewsLastShown + delay + std::chrono::seconds(1));
                    expect(eq(graphPreviews().occupiedCount(), 0UZ));
                    waitUntilGraphPreviewBlocksAreRemoved(ctx, previewId);
                };

                "if graph previews are disabled then the previews are eventually removed and new ones can't be added"_test = [&] {
                    editor.selectBlock(source);
                    const std::uint64_t previewId = graphPreviewIdOfTarget(source);
                    waitUntilGraphPreviewIsConnected(ctx, previewId, false);
                    LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle = GraphPreviewStyle::Disabled;
                    waitUntilGraphPreviewBlocksAreRemoved(ctx, previewId);
                    expect(eq(graphPreviews().occupiedCount(), 0UZ));
                    editor.selectBlock(source);
                    expect(eq(graphPreviews().occupiedCount(), 0UZ));
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "axis adjustment submenus for graph previews");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                const auto restoreSettings                                 = enableGraphPreviewsUntilTestEnds();
                LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle = GraphPreviewStyle::BottomDock;
                auto&         editor                                       = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source                                       = rootChild("previewSource");
                editor.selectBlock(source);
                const std::uint64_t previewId = graphPreviewIdOfTarget(source);
                waitUntilGraphPreviewIsConnected(ctx, previewId, false);
                waitUntilBlockPanelIsOpenAndStays(ctx, editor);

                const auto chart = [previewId] {
                    const GraphPreview* preview = graphPreviews().findById(previewId);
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
                    expect(chart()->axisDecoration(charts::AxisKind::X).placement == Canvas); // default for X is shown in canvas
                    expect(chart()->axisDecoration(charts::AxisKind::Y).placement == None);   // default for Y is no label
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
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "The signals of a preview share a Y axis if their quantity and unit match, else each Y axis has its own adjustment submenu");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                using enum charts::AxisKind;
                using enum charts::AxisPlacement;
                const auto restoreSettings                                 = enableGraphPreviewsUntilTestEnds();
                LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle = GraphPreviewStyle::BottomDock;
                auto& editor                                               = loadGraphPreviewGraph(ctx);
                editor.selectBlock(rootChild("previewCopy"));
                const std::uint64_t previewId = graphPreviewIdOfTarget(rootChild("previewCopy"));
                waitUntilGraphPreviewSinksAreConnected(ctx, previewId, 2UZ);
                waitUntilBlockPanelIsOpenAndStays(ctx, editor);

                const auto chart           = [previewId] { return static_cast<charts::XYChart*>(graphPreviews().findById(previewId)->chart->raw()); };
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
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "graphpreview", "compact mode uses inline graph preview mode, regardless of setting");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                const auto restoreSettings                                 = enableGraphPreviewsUntilTestEnds();
                LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle = GraphPreviewStyle::BottomDock;
                auto&         editor                                       = loadGraphPreviewGraph(ctx);
                UiGraphBlock& source                                       = rootChild("previewSource");
                editor.selectBlock(source);
                waitUntilGraphPreviewIsConnected(ctx, graphPreviewIdOfTarget(source), false);

                gState->waitUntil(ctx, "the dock is visible", [] { return isGraphPreviewDockShown(); });
                LookAndFeel::mutableInstance().compactEnterShortSide = std::numeric_limits<float>::max();
                LookAndFeel::mutableInstance().compactLeaveShortSide = std::numeric_limits<float>::max();
                gState->waitUntil(ctx, "no more dock", [] { return !isGraphPreviewDockShown(); });
                expect(gAppState.compact);
                expect(effectiveGraphPreviewStyle() == GraphPreviewStyle::Inline);
            };
        }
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
    registerWithIdPrefix<Arithmetic, float, double>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<ImPlotSink, float, gr::DataSet<float>>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<ImControlNumber>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlToggle>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlTrigger>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlText>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlChoice>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImPropertyReadout>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<test::UiControlCompatibilityTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::TwoInputSink>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::DoubleToNumericLimitTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::Int64ToNumericLimitTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::UnlimitedDoubleTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::SliderDoubleTarget>(registry, kOpendigitizerIdPrefix);
    // the explicit alias: GR4 does not register the block under its own name
    gr::registerBlock<"gr::testing::AtomicCountingSink", gr::testing::AtomicCountingSink, float>(registry);
#pragma GCC diagnostic pop
}
} // namespace

int main(int argc, char* argv[]) {
    using BoundingBox = FlowgraphEditor::BoundingBox;

    "addRectangle()"_test = [] {
        BoundingBox bb{.minX = 50, .minY = 50, .maxX = 50, .maxY = 50};
        bb.addRectangle({10, 20}, {30, 30});
        bb.addRectangle({80, 90}, {40, 40});
        expect(bb.minX == 10.0f);
        expect(bb.minY == 20.0f);
        expect(bb.maxX == 120.0f);
        expect(bb.maxY == 130.0f);
    };

    "contains()"_test = [] {
        BoundingBox bb{.minX = 0, .minY = 0, .maxX = 100, .maxY = 100};
        expect(bb.contains({50, 50}));
        expect(bb.contains({0, 0}));
        expect(bb.contains({100, 100}));
        expect(bb.contains({0, 100}));
        expect(bb.contains({100, 0}));
        expect(!bb.contains({-1, 50}));
        expect(!bb.contains({50, -1}));
        expect(!bb.contains({101, 50}));
        expect(!bb.contains({50, 101}));
    };

    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "flowgraph";

    gr::BlockRegistry&     registry          = gr::globalBlockRegistry();
    gr::SchedulerRegistry& schedulerRegistry = gr::globalSchedulerRegistry();

    registerAppBlocks(registry);
    registerTestBlocks(registry);
    registerDashboardBlocks(registry);

    "getBlocksNeededForPreviewMode() offers each mode only for the signals it can show"_test = [] {
        using namespace gr::od::detail;
        using enum GraphPreviewChartKind;
        const auto timeOfFloat = GraphPreviewNeededBlockDescription::create(Time, "float32");
        expect(timeOfFloat.has_value()) << fatal;
        expect(!timeOfFloat->fftBlockType.has_value() && !timeOfFloat->hasImaginarySink);

        const auto frequencyOfFloat   = GraphPreviewNeededBlockDescription::create(Frequency, "float32");
        const auto spectrogramOfFloat = GraphPreviewNeededBlockDescription::create(Spectrogram, "float32");
        expect(frequencyOfFloat.has_value() && spectrogramOfFloat.has_value()) << fatal;
        expect(frequencyOfFloat->fftBlockType.has_value()) << "a spectrum needs an FFT";
        expect(frequencyOfFloat == spectrogramOfFloat) << "Frequency and Spectrogram differ only by their chart";
        expect(gr::od::detail::chartTypeForPreviewChartKind(Frequency) != gr::od::detail::chartTypeForPreviewChartKind(Spectrogram));
        expect(isDataSetPlotSinkTypeName(frequencyOfFloat->sinkBlockType)) << "the FFT emits DataSets";

        expect(!GraphPreviewNeededBlockDescription::create(Complex, "float32").has_value());
        const auto complexOfComplex = GraphPreviewNeededBlockDescription::create(Complex, "complex<float32>");
        expect(complexOfComplex.has_value()) << fatal;
        expect(complexOfComplex->hasImaginarySink);
        expect(GraphPreviewNeededBlockDescription::create(Time, "complex<float32>")->hasImaginarySink) << "the time view shows both parts";

        expect(GraphPreviewNeededBlockDescription::create(Time, "gr::DataSet<float32>").has_value());
        expect(!GraphPreviewNeededBlockDescription::create(Frequency, "gr::DataSet<float32>").has_value()) << "the FFT takes streams, not DataSets";
        expect(!GraphPreviewNeededBlockDescription::create(Time, gr::meta::type_name<gr::property_map_view>()).has_value()) << "events are no signal";
        expect(!GraphPreviewNeededBlockDescription::create(Time, "an unknown type").has_value());
    };

    "a new preview of a complex signal defaults to the complex view"_test = [] {
        using enum GraphPreviewChartKind;
        expect(gr::od::detail::defaultChartKindForPortType("complex<float32>") == Complex);
        expect(gr::od::detail::defaultChartKindForPortType("complex<float64>") == Complex);
        expect(gr::od::detail::defaultChartKindForPortType("float32") == Time);
    };

    // qa_subgraph.grc uses the singlethreaded simple scheduler
    schedulerRegistry.insert<gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>>();

    TestApp app(options);

    // before the dashboard, which sets ImGui styles
    app.initImGui();
    TestState state;
    gState = std::addressof(state);

    // let the flowgraph editors draw the block properties panel, as the application does
    state.flowgraphPage.requestBlockControlsPanel = [](components::BlockControlsPanelContext& panelContext, const ImVec2& pos, const ImVec2& size, bool verticalLayout) { components::blockControlsPanel(panelContext, pos, size, verticalLayout); };

    state.reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_chart.grc");

    auto result = app.runTests();
    return result ? 0 : 1;
}
