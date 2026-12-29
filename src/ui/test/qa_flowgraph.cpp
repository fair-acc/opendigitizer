#include "App.hpp"
#include "FlowgraphPage.hpp"
#include "FlowgraphTestApp.hpp"
#include "ImGuiTestApp.hpp"
#include "PropertyLimitsTarget.hpp"
#include "TestDashboardRunner.hpp"
#include "UiControlCompatibilityTarget.hpp"
#include "common/TouchHandler.hpp"

#include <ToolbarView.hpp>
#include <common/ImguiNodeEditorWrap.hpp>
#include <common/LookAndFeel.hpp>
#include <components/SheetPopup.hpp>
#include <components/ThemeLayout.hpp>
#include <layout/SvgLayout.hpp>

#include <imgui_node_editor_internal.h>

#include <boost/ut.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <gnuradio-4.0/Graph_yaml_importer.hpp>
#include <gnuradio-4.0/Profiler.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <string>
#include <utility>

#include <gnuradio-4.0/device/DeviceContext.hpp>
#include <gnuradio-4.0/testing/NullSources.hpp>

#include <Dashboard.hpp>
#include <DashboardPage.hpp>

#include "blocks/ImControlChoice.hpp"
#include "blocks/ImControlNumber.hpp"
#include "blocks/ImControlText.hpp"
#include "blocks/ImControlToggle.hpp"
#include "blocks/ImControlTrigger.hpp"
#include "blocks/ImPlotSink.hpp"
#include "blocks/ImPropertyReadout.hpp"
#include "common/ProcessorGlyphs.hpp"
#include "components/DataTypeStyle.hpp"

#include <cmrc/cmrc.hpp>

#include <memory.h>

using namespace gr::od;

CMRC_DECLARE(ui_test_assets);

using namespace boost;
using namespace boost::ut;

constexpr const char* kSimpleGraph = "connections: []\n"
                                     "blocks:\n"
                                     "  - parameters:\n"
                                     "      name: \"connectSignalGenerator\"\n"
                                     "    id: \"gr::basic::SignalGenerator<float32>\"\n"
                                     "  - parameters:\n"
                                     "      name: \"connectDataSink\"\n"
                                     "    id: \"gr::basic::DataSink<float32>\"";

using namespace test;

constexpr ImVec2 kUiControlWindowSize{1024.f, 800.f};
ImVec2           gUiControlWindowSize = kUiControlWindowSize;

struct TestApp : public FlowgraphTestApp { // NOSONAR (more methods than authorized)
    using FlowgraphTestApp::FlowgraphTestApp;

    static constexpr const char* kLocalTabRef = "//Fit Window/Local";

    [[nodiscard]] static ImGuiTestRef toolbarButton(const char* name) {
        ImGuiWindow* overlay = ImGui::FindWindowByName("Button Overlay");
        return overlay == nullptr ? ImGuiTestRef{} : ImGuiTestRef{overlay->GetID(std::format("###{}", name).c_str())};
    }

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

        auto* editorContext = imw::node_editor::toEditorContextInternal(editor._editorPtr);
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

    // do Yield(2) before calling this if the node was just created
    static ImVec2 nodeCentreOnScreen(FlowgraphEditor& editor, const UiGraphBlock* block) {
        const ImRect node = editor.nodeRectInCanvas(*block);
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

    /// `confirmButtonLabel` is the popup's Ok button
    static void chooseInBlockSelector(ImGuiTestContext* ctx, const char* popupName, const char* confirmButtonLabel, const char* typeName, const char* parametrization) {
        ctx->SetRef(std::format("//{}", popupName).c_str());
        ctx->ItemClick("**/##filterTypenameType");
        ctx->KeyCharsReplace(typeName);
        ctx->Yield();
        ctx->ItemClick(std::format("**/##{}", typeName).c_str());
        ctx->Yield();
        ctx->ItemClick(std::format("**/{}", parametrization).c_str());
        ctx->Yield();
        ctx->ItemClick(confirmButtonLabel);
        ctx->Yield();
        ctx->SetRef("Test Window");
    }

    static constexpr const char* kAddToGraphConfirmButtonLabel = "Add";

    [[nodiscard]] static std::string addToGraphPopupItemRef(const char* label) { return std::format("//{}/{}", gr::od::detail::kAddToGraphPopupName, label); }

    [[nodiscard]] static std::string addToGraphKindButtonRef(AddToGraphPopupMode kind) { return std::format("//{}/{}/{}", gr::od::detail::kAddToGraphPopupName, gr::od::detail::kAddPopupModeButtonsId, addPopupModeLabel(kind)); }

    [[nodiscard]] static bool isAddToGraphConfirmButtonEnabled(ImGuiTestContext* ctx) { return (ctx->ItemInfo(addToGraphPopupItemRef(kAddToGraphConfirmButtonLabel).c_str()).ItemFlags & ImGuiItemFlags_Disabled) == 0; }

    [[nodiscard]] static bool isAddToGraphPopupOpen() {
        const ImGuiWindow* popup = frontmostPopupWindow();
        if (popup == nullptr) {
            return false;
        }
        return std::string_view(popup->Name) == gr::od::detail::kAddToGraphPopupName;
    }

    [[nodiscard]] static std::optional<AddToGraphPopupMode> selectedAddToGraphKind() { return gState->flowgraphPage.selectedAddPopupModeOfEditor(gState->flowgraphPage.currentEditor()); }

    static void waitForControlsBar(ImGuiTestContext* ctx) {
        gState->waitUntil(ctx, "the controls bar is drawn", [] { return toolbarButton(gr::od::detail::kFlowgraphAddButtonName).ID != 0u; });
    }

    static void openAddToGraphPopup(ImGuiTestContext* ctx) {
        waitForControlsBar(ctx);
        ctx->ItemClick(toolbarButton(gr::od::detail::kFlowgraphAddButtonName));
        gState->waitUntil(ctx, "the Add popup is open", [] { return isAddToGraphPopupOpen(); });
    }

    static void openAddToGraphPopupWithKind(ImGuiTestContext* ctx, AddToGraphPopupMode kind) {
        openAddToGraphPopup(ctx);
        selectAddToGraphKind(ctx, kind);
    }

    /// the items of the Add popup besides its kind buttons and its Add and Cancel buttons
    [[nodiscard]] static std::size_t countAddToGraphPopupContentsItems(ImGuiTestContext* ctx) {
        ImGuiTestItemList items;
        ctx->GatherItems(&items, std::format("//{}", gr::od::detail::kAddToGraphPopupName).c_str());
        const std::array frameIds{ctx->GetID(addToGraphKindButtonRef(AddToGraphPopupMode::Block).c_str()), ctx->GetID(addToGraphKindButtonRef(AddToGraphPopupMode::Subgraph).c_str()), ctx->GetID(addToGraphKindButtonRef(AddToGraphPopupMode::RemoteSignal).c_str()), ctx->GetID(addToGraphPopupItemRef(kAddToGraphConfirmButtonLabel).c_str()), ctx->GetID(addToGraphPopupItemRef("Cancel").c_str())};
        std::size_t      count = 0UZ;
        for (int i = 0; i < items.GetSize(); ++i) {
            if (!std::ranges::contains(frameIds, items.GetByIndex(i)->ID)) {
                ++count;
            }
        }
        return count;
    }

    static void selectAddToGraphKind(ImGuiTestContext* ctx, AddToGraphPopupMode kind) {
        ctx->ItemClick(addToGraphKindButtonRef(kind).c_str());
        gState->waitUntil(ctx, std::format("\"{}\" is selected", addPopupModeLabel(kind)), [kind] { return selectedAddToGraphKind() == kind; });
    }

    static void cancelAddToGraphPopup(ImGuiTestContext* ctx) {
        ctx->ItemClick(addToGraphPopupItemRef("Cancel").c_str());
        gState->waitUntil(ctx, "the Add popup is closed", [] { return !isAddToGraphPopupOpen(); });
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

        gState->dashboard->session.graphModel.send(gr::message::Command::Set, owner->scheduler, std::string(gr::scheduler::property::kEmplaceBlock), {{gr::message::key::kType, std::move(blockType)}, {gr::message::key::kTargetGraph, owner->graph}});
    }

    enum class Stored { none, scattered, stacked }; // scattered: tangled, apart; stacked: all on one spot

    static std::string sourceSinkPairsGraph(std::size_t nPairs, Stored stored = Stored::none) {
        const auto position = [stored](std::size_t seed) {
            switch (stored) {
            case Stored::scattered: return std::format("      ui_constraints:\n        x: {}\n        y: {}\n", ((seed * 7UZ) % 16UZ) % 4UZ * 360UZ, ((seed * 7UZ) % 16UZ) / 4UZ * 240UZ); // a permuted grid
            case Stored::stacked: return std::string("      ui_constraints:\n        x: 100\n        y: 100\n");
            case Stored::none: break;
            }
            return std::string{};
        };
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
        const auto* context      = imw::node_editor::toEditorContextInternal(editor._editorPtr);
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

    static bool allNodesInView(FlowgraphEditor& editor) {
        const auto* context = imw::node_editor::toEditorContextInternal(editor._editorPtr);
        return context->GetViewRect().Contains(contentBounds(editor));
    }

    // the page's editor would find blocks already arranged by the root editor's: keep only the page's
    static FlowgraphEditor& loadGraph(ImGuiTestContext* ctx, std::size_t nPairs, Stored stored = Stored::none) {
        gState->reloadFromYamlString(sourceSinkPairsGraph(nPairs, stored));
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

    static void pressAndHoldUiControlDragHandle(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* control) {
        editor.makeCurrent();
        ax::NodeEditor::NavigateToContent(0.0f);
        ctx->Yield(2);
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
        const auto*  context = imw::node_editor::toEditorContextInternal(editor._editorPtr);
        const ImRect view    = context->GetRect();
        for (const float fractionX : {0.9f, 0.1f, 0.5f}) {
            for (const float fractionY : {0.5f, 0.1f, 0.9f}) {
                const ImVec2 screenPos{view.Min.x + view.GetWidth() * fractionX, view.Min.y + view.GetHeight() * fractionY};
                const ImVec2 canvasPos = ax::NodeEditor::ScreenToCanvas(screenPos);
                const bool   onNode    = std::ranges::any_of(gState->blocks(), [&](const auto& block) { return editor.nodeRectInCanvas(*block).Contains(canvasPos); });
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

    static std::string getTargetMapForBlock(const char* controlName) { return gState->setting(controlName, "target_map").value_or(std::string{}); }

    /// drags a selection from the top-left to the bottom-right corner; after NavigateToContent, where both are empty space and therefore clickable
    static void selectAllVisibleNodes(ImGuiTestContext* ctx, FlowgraphEditor& editor) {
        const auto*  context = imw::node_editor::toEditorContextInternal(editor._editorPtr);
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

    void registerTests() override { // NOSONAR (cognitive complexity)
        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "drawBlockShape draws each gr::BlockShape inside its rectangle, each with its own outline");
            t->TestFunc  = [](ImGuiTestContext*) {
                constexpr ImU32 kFill = IM_COL32(10, 20, 30, 255);
                const ImRect    rect({0.f, 0.f}, {200.f, 60.f});
                constexpr float kBorder        = 2.f;
                constexpr int   kProbesPerSide = 21;
                constexpr float kOffCentre     = .37f; // no probe on the diagonal two fill triangles share
                const auto      filledAt       = [](const ImDrawList& drawList, ImVec2 point) {
                    for (int i = 0; i + 2 < drawList.IdxBuffer.Size; i += 3) {
                        const ImDrawVert& a = drawList.VtxBuffer[static_cast<int>(drawList.IdxBuffer[i])];
                        const ImDrawVert& b = drawList.VtxBuffer[static_cast<int>(drawList.IdxBuffer[i + 1])];
                        const ImDrawVert& c = drawList.VtxBuffer[static_cast<int>(drawList.IdxBuffer[i + 2])];
                        if (a.col != kFill || b.col != kFill || c.col != kFill) {
                            continue;
                        }
                        if (ImTriangleContainsPoint(a.pos, b.pos, c.pos, point)) {
                            return true;
                        }
                    }
                    return false;
                };

                std::vector<std::vector<bool>> coverages;
                for (const gr::BlockShape shape : gr::meta::enumValues<gr::BlockShape>()) {
                    const std::string_view shapeName = gr::meta::enumName(shape).value_or("");
                    ImDrawList             drawList(ImGui::GetDrawListSharedData());
                    drawList._ResetForNewFrame();
                    drawList.Flags &= ~(ImDrawListFlags_AntiAliasedLines | ImDrawListFlags_AntiAliasedLinesUseTex | ImDrawListFlags_AntiAliasedFill); // mitred joins would reach past the rectangle
                    drawList.PushClipRectFullScreen();
                    gr::od::drawBlockShape(drawList, rect, shape, kFill, IM_COL32_WHITE, kBorder, 0.f);
                    expect(drawList.VtxBuffer.Size > 0) << shapeName;
                    const ImRect bounds(rect.Min - ImVec2(kBorder, kBorder), rect.Max + ImVec2(kBorder, kBorder));
                    expect(std::ranges::all_of(drawList.VtxBuffer, [&bounds](const ImDrawVert& vertex) { return bounds.Contains(vertex.pos); })) << shapeName << " stays inside its rectangle";

                    std::vector<bool> coverage;
                    for (int row = 0; row < kProbesPerSide; ++row) {
                        for (int column = 0; column < kProbesPerSide; ++column) {
                            const ImVec2 fraction{(static_cast<float>(column) + kOffCentre) / kProbesPerSide, (static_cast<float>(row) + .5f) / kProbesPerSide};
                            coverage.push_back(filledAt(drawList, rect.Min + rect.GetSize() * fraction));
                        }
                    }
                    expect(coverage[(kProbesPerSide * kProbesPerSide) / 2]) << shapeName << " fills its centre";
                    if (shape == gr::BlockShape::rectangle) {
                        expect(std::ranges::all_of(coverage, std::identity{})) << "the rectangle fills it all";
                    } else {
                        expect(!std::ranges::all_of(coverage, std::identity{})) << shapeName << " leaves part of its rectangle free";
                    }
                    coverages.push_back(std::move(coverage));
                }
                std::ranges::sort(coverages);
                expect(std::ranges::adjacent_find(coverages) == coverages.end()) << "no two shapes cover the same probes";
            };
        }

        constexpr auto basicGuiFunc = [](ImGuiTestContext*) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowPos({0, 0});
            ImGui::SetWindowSize(ImVec2(800, 800));
            gState->drawGraph();
            gState->dashboard->session.receiveMessages();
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
                auto* editorContext = imw::node_editor::toEditorContextInternal(editor._editorPtr);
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
                expect(gState->waitUntil(ctx, "the graph model follows", [&graphModel] { return graphModel.knownBlockTypes.contains("gr::blocks::math::AddPair"); })) << fatal << "the block registry should have reached the UI before the selector is opened\n";

                const auto addPairBlockCount = [] { return std::ranges::count_if(gState->currentRootBlock().childBlocks, [](const auto& child) { return child->blockTypeName == "gr::blocks::math::AddPair<float64, std::plus<float64>>"; }); };
                expect(addPairBlockCount() == 0) << fatal << "initial number of blocks should be 0, verifying that it increases to 1";

                ctx->SetRef("Test Window");
                openAddToGraphPopupWithKind(ctx, AddToGraphPopupMode::Block);

                chooseInBlockSelector(ctx, gr::od::detail::kAddToGraphPopupName, kAddToGraphConfirmButtonLabel, "gr::blocks::math::AddPair", "<float64, std::plus<float64>>");

                expect(gState->waitUntil(ctx, "the graph model follows", [&] { return addPairBlockCount() == 1; })) << "the type chosen in the dialog should be emplaced into the graph\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Place a subgraph by switching the Add popup from Block to Subgraph");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                auto& graphModel = gState->dashboard->session.graphModel;
                graphModel.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the graph model follows", [&graphModel] { return graphModel.knownSchedulerTypes.contains("gr::scheduler::Simple"); })) << fatal << "the scheduler registry should have reached the UI before the popup is opened\n";

                const auto schedulerBlockCount        = [] { return std::ranges::count_if(gState->currentRootBlock().childBlocks, [](const auto& child) { return child->isScheduler(); }); };
                const auto initialSchedulerBlockCount = schedulerBlockCount();

                ctx->SetRef("Test Window");
                openAddToGraphPopupWithKind(ctx, AddToGraphPopupMode::Block);
                selectAddToGraphKind(ctx, AddToGraphPopupMode::Subgraph);
                chooseInBlockSelector(ctx, gr::od::detail::kAddToGraphPopupName, kAddToGraphConfirmButtonLabel, "gr::scheduler::Simple", "<gr::scheduler::ExecutionPolicy::singleThreaded>");

                expect(gState->waitUntil(ctx, "the graph model follows", [&] { return schedulerBlockCount() == initialSchedulerBlockCount + 1; })) << "the scheduler type chosen after switching to Subgraph should be emplaced into the graph\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Add button caches the last mode it had");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                gState->flowgraphPage._lastChosenAddToGraphPopupMode.reset(); // as when the application starts

                openAddToGraphPopup(ctx);
                expect(!selectedAddToGraphKind().has_value()) << "no kind is selected before one is chosen";
                for (const AddToGraphPopupMode kind : {AddToGraphPopupMode::Block, AddToGraphPopupMode::Subgraph, AddToGraphPopupMode::RemoteSignal}) {
                    expect(ctx->ItemExists(addToGraphKindButtonRef(kind).c_str())) << std::format("the popup of the root graph of a dashboard has \"{}\"", addPopupModeLabel(kind));
                }
                expect(eq(countAddToGraphPopupContentsItems(ctx), 0UZ)) << "without a selected kind the popup has only the kind buttons and Add and Cancel";
                expect(!isAddToGraphConfirmButtonEnabled(ctx)) << "without a selected kind there is nothing to add";

                selectAddToGraphKind(ctx, AddToGraphPopupMode::Subgraph);
                expect(countAddToGraphPopupContentsItems(ctx) > 0UZ) << "a selected kind shows its contents";
                expect(!isAddToGraphConfirmButtonEnabled(ctx)) << "without a selected type there is nothing to add";
                cancelAddToGraphPopup(ctx);

                openAddToGraphPopup(ctx);
                expect(selectedAddToGraphKind() == AddToGraphPopupMode::Subgraph) << "the popup reopens on the last chosen kind";
                cancelAddToGraphPopup(ctx);

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "The Remote signal mode of the Add popup has Refresh at the end of the filter row and adds nothing without a selected signal");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                openAddToGraphPopupWithKind(ctx, AddToGraphPopupMode::RemoteSignal);
                auto& page = gState->flowgraphPage;
                gState->waitUntil(ctx, "the signal selector is created", [&page] { return page._remoteSignalSelector != nullptr || page._remoteSignalSelectorCreationError.has_value(); });
                expect(page._remoteSignalSelector != nullptr) << fatal << page._remoteSignalSelectorCreationError.value_or("");

                const std::string refreshRef = std::format("//{}/**/Refresh", gr::od::detail::kAddToGraphPopupName);
                expect(ctx->ItemExists(refreshRef.c_str())) << fatal << "the Remote signal mode has a Refresh button";
                const ImGuiTestItemInfo refresh = ctx->ItemInfo(refreshRef.c_str());
                expect(refresh.Window != nullptr) << fatal;
                expect(std::abs(refresh.RectFull.Max.x - refresh.Window->WorkRect.Max.x) <= 1.f) << std::format("Refresh ends at {}, the row at {}", refresh.RectFull.Max.x, refresh.Window->WorkRect.Max.x);

                ctx->ItemClick(refreshRef.c_str());
                expect(!isAddToGraphConfirmButtonEnabled(ctx)) << "without a selected signal there is nothing to add";

                cancelAddToGraphPopup(ctx);
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "subgraph add button and close button");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                while (gState->flowgraphPage.editorCount() > 1UZ) {
                    gState->flowgraphPage.popEditor();
                }
                waitForControlsBar(ctx);
                expect(!ctx->ItemExists(toolbarButton(gr::od::detail::kFlowgraphCloseSubGraphButtonName))) << "the editor of the root graph cannot be closed";

                gState->enterSubgraphEditor();
                const std::size_t editorCountWithSubGraph = gState->flowgraphPage.editorCount();
                expect(editorCountWithSubGraph > 1UZ) << fatal;

                openAddToGraphPopupWithKind(ctx, AddToGraphPopupMode::Block);
                expect(ctx->ItemExists(addToGraphKindButtonRef(AddToGraphPopupMode::Subgraph).c_str())) << "the popup of a subgraph has a Subgraph button";
                expect(!ctx->ItemExists(addToGraphKindButtonRef(AddToGraphPopupMode::RemoteSignal).c_str())) << "the popup of a subgraph has no Remote signal button";
                cancelAddToGraphPopup(ctx);

                ctx->ItemClick(toolbarButton(gr::od::detail::kFlowgraphCloseSubGraphButtonName));
                expect(gState->waitUntil(ctx, "the subgraph editor is closed", [editorCountWithSubGraph] { return gState->flowgraphPage.editorCount() == editorCountWithSubGraph - 1UZ; })) << "the door button closes the subgraph editor";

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
                    chooseInBlockSelector(ctx, "New Block", "Ok", "gr::scheduler::Simple", "<gr::scheduler::ExecutionPolicy::singleThreaded>");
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
                // `stuck` for one nobody serves, the source for none; four blocks fit the view at 1:1, which the controls bar would shrink.
                // The copies keep running without a consumer: a graph whose blocks are all done leaves a scheduler that reads RUNNING but
                // serves no messages
                gState->flowgraphPage.showEditorControls   = false;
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
                        const ImRect rect = editor.nodeRectInCanvas(*node);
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
                        const ImVec2 corner = editor.nodeRectInCanvas(*node).Max;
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
                    // the chip's strokes and the links are at most 1 px wide: ink is any pixel at least 40 % of the way from the background to `colour`
                    const auto inkOf = [&colourOf](unsigned int pixel, const ImVec4& background, const ImVec4& colour) {
                        const ImVec4 seen = colourOf(pixel);
                        const ImVec4 d(colour.x - background.x, colour.y - background.y, colour.z - background.z, 0.f);
                        const ImVec4 p(seen.x - background.x, seen.y - background.y, seen.z - background.z, 0.f);
                        const float  share = (p.x * d.x + p.y * d.y + p.z * d.z) / (d.x * d.x + d.y * d.y + d.z * d.z);
                        return share > .4f && std::hypot(p.x - share * d.x, p.y - share * d.y, p.z - share * d.z) < .15f;
                    };
                    const auto inkPixelsOver = [ctx, &inkOf](const ImRect& screenRect, const ImVec4& background, const ImVec4& colour) { return std::ranges::count_if(captureSettledPixels(*ctx, screenRect).rgba, [&](unsigned int pixel) { return inkOf(pixel, background, colour); }); };
                    const auto inkPixels     = [&inkPixelsOver, &palette](const ImRect& screenRect, const ImVec4& colour) { return inkPixelsOver(screenRect, palette.flowgraph.nodeBackground, colour); };
                    const auto linkPixels    = [&inkPixelsOver](const ImRect& screenRect, const ImVec4& colour) { return inkPixelsOver(screenRect, FlowgraphEditor::canvasBackgroundColor().value_or(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg)), colour); };
                    const auto float32Style  = ImGui::ColorConvertU32ToFloat4(styleForDataType("float32").color());

                    for (char32_t codepoint = glyphs::kFirstCodepoint; codepoint <= glyphs::kLastCodepoint; ++codepoint) {
                        expect(LookAndFeel::instance().fontGlyphs->IsGlyphInFont(static_cast<ImWchar>(codepoint))) << std::format("od-glyphs has U+{:04X}", static_cast<unsigned>(codepoint));
                    }
                    // ~80 of a 1.5 px border around a 63 x 42 px block are unblended; a chip glyph's upper half inks 14 pixels, none without it
                    for (const auto& [node, colour, name] : {std::tuple{gpu, palette.flowgraph.gpu, "GPU"}, std::tuple{tpu, palette.flowgraph.tpu, "TPU"}}) {
                        const auto border = pixelsOf(onScreen(node), colour);
                        const auto glyph  = inkPixels(glyphArea(node), colour);
                        expect(border > 40) << std::format("the {} block's border: {} pixels", name, border);
                        expect(glyph > 6) << std::format("the {} block's glyph: {} pixels", name, glyph);
                    }
                    const auto gpuLink  = linkPixels(linkArea(source, gpu), palette.flowgraph.gpu); // each counts its own colour only: the three links fan out of one port
                    const auto tpuLink  = linkPixels(linkArea(source, tpu), palette.flowgraph.tpu);
                    const auto hostLink = linkPixels(linkArea(source, stuck), palette.flowgraph.hostLink);
                    // a 1 px link inks at least one pixel of every column of the gap it crosses, wherever it lies on the pixel grid
                    const auto halfGap = [&](const UiGraphBlock* to) { return static_cast<std::ptrdiff_t>(linkArea(source, to).GetWidth() / 2.f); };
                    expect(gpuLink > halfGap(gpu) && tpuLink > halfGap(tpu)) << std::format("the links into the device blocks: {} GPU, {} TPU pixels", gpuLink, tpuLink);
                    expect(hostLink > halfGap(stuck)) << std::format("the host link: {} pixels", hostLink);
                    expect(eq(pixelsOf(linkArea(source, stuck), float32Style), 0)) << "no link in its data type's colour";
                    expect(eq(pixelsOf(onScreen(source), palette.flowgraph.gpu), 0)) << "the host block's border";
                    expect(eq(pixelsOf(onScreen(stuck), palette.flowgraph.gpu), 0)) << "the block that fell back has the host's border";
                    const auto glyphOnStuck = inkPixels(glyphArea(stuck), palette.flowgraph.gpuError);
                    expect(glyphOnStuck > 10) << std::format("the red glyph of the block that fell back: {} pixels", glyphOnStuck);

                    // below the GPU block only its glyph has the GPU colour: its ink ends where the corner's rounding begins
                    const auto outsideGlyph = [&](const UiGraphBlock* node) {
                        const ImRect frame = onScreen(node);
                        const ImRect below(ImVec2(frame.Min.x, frame.Max.y + 2.f), ImVec2(frame.Max.x + 20.f, frame.Max.y + 20.f));
                        const auto   image = captureSettledPixels(*ctx, below);
                        ImRect       ink(ImVec2(FLT_MAX, FLT_MAX), ImVec2(-FLT_MAX, -FLT_MAX));
                        for (int y = 0; y < image.height; ++y) {
                            for (int x = 0; x < image.width; ++x) {
                                if (inkOf(image.rgba[static_cast<std::size_t>(y * image.width + x)], palette.flowgraph.nodeBackground, palette.flowgraph.gpu)) {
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
                    const auto   glyphAtOne = inkPixels(glyphArea(gpu), palette.flowgraph.gpu);
                    auto*        context    = imw::node_editor::toEditorContextInternal(editor._editorPtr);
                    const ImRect view       = context->GetViewRect();
                    context->NavigateTo(ImRect(view.GetCenter() - view.GetSize(), view.GetCenter() + view.GetSize()), true, 0.f);
                    waitForSettledView(ctx, editor);
                    const float zoomedOut  = viewZoom(editor);
                    const auto  glyphSmall = inkPixels(glyphArea(gpu), palette.flowgraph.gpu);
                    expect(zoomedOut < .6f) << std::format("zoomed out: {}", zoomedOut);
                    expect(2 * glyphSmall < glyphAtOne) << std::format("the GPU glyph: {} pixels at 1:1, {} at {:.2f}", glyphAtOne, glyphSmall, zoomedOut);

                    const ImVec2 stuckCorner = editor.nodeRectInCanvas(*stuck).Max;
                    ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(ImVec2(stuckCorner.x - style.nodeRounding - .5f * style.computeDomainGlyphSize, stuckCorner.y)));
                    gState->waitUntil(ctx, "the glyph of the block that fell back shows its tooltip", [] { return std::ranges::any_of(GImGui->Windows, [](const ImGuiWindow* window) { return window->WasActive && std::string_view(window->Name).contains("##Tooltip"); }); });
                    captureScreenshot(*ctx, "Fit Window");
                };
                gState->flowgraphPage.showEditorControls = true;
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A two-finger pinch zooms the view about the fingers, which keep the canvas point between them");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                using Touch  = TouchHandler<>;
                auto& editor = loadGraph(ctx, 2UZ);
                waitForSettledView(ctx, editor);
                auto*        context = imw::node_editor::toEditorContextInternal(editor._editorPtr);
                const ImVec2 centre  = context->GetRect().GetCenter();
                editor.makeCurrent();
                const ImVec2 canvasPointAtCentre = ax::NodeEditor::ScreenToCanvas(centre);
                const float  zoomBefore          = viewZoom(editor);

                const auto placeFingers = [&centre](float halfDistance) {
                    Touch::nFingers         = 2UZ;
                    Touch::fingerPressed[0] = Touch::fingerPressed[1] = true;
                    Touch::fingerPos[0]                               = centre - ImVec2(halfDistance, 0.f);
                    Touch::fingerPos[1]                               = centre + ImVec2(halfDistance, 0.f);
                    Touch::gestureCentre                              = centre;
                    Touch::fingerLastChangeTimeStamp[0] = Touch::fingerLastChangeTimeStamp[1] = std::chrono::system_clock::now();
                };
                for (float halfDistance = 40.f; halfDistance <= 80.f; halfDistance += 5.f) {
                    placeFingers(halfDistance);
                    ctx->Yield();
                }
                Touch::nFingers         = 0UZ;
                Touch::fingerPressed[0] = Touch::fingerPressed[1] = false;
                waitForSettledView(ctx, editor);

                expect(approx(viewZoom(editor), 2.f * zoomBefore, .05f * zoomBefore)) << std::format("spreading the fingers to twice their distance doubles the zoom: {} -> {}", zoomBefore, viewZoom(editor));
                editor.makeCurrent();
                const ImVec2 drift = ax::NodeEditor::ScreenToCanvas(centre) - canvasPointAtCentre;
                expect(std::abs(drift.x) < 2.f && std::abs(drift.y) < 2.f) << std::format("the canvas point between the fingers stays there, drift ({}, {})", drift.x, drift.y);
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A one-finger drag on the empty canvas pans the view at the same zoom; one starting on a block does not");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                using Touch  = TouchHandler<>;
                auto& editor = loadGraph(ctx, 2UZ);
                waitForSettledView(ctx, editor);
                auto*      context    = imw::node_editor::toEditorContextInternal(editor._editorPtr);
                const auto dragFinger = [&](ImVec2 from, ImVec2 to) {
                    ctx->MouseMoveToPos(from);
                    Touch::nFingers         = 1UZ;
                    Touch::fingerPressed[0] = true;
                    constexpr int kSteps    = 10;
                    for (int step = 0; step <= kSteps; ++step) {
                        Touch::fingerPos[0]                 = from + (to - from) * (static_cast<float>(step) / kSteps);
                        Touch::fingerLastChangeTimeStamp[0] = std::chrono::system_clock::now();
                        ctx->Yield();
                    }
                    Touch::nFingers          = 0UZ;
                    Touch::fingerPressed[0]  = false;
                    Touch::gestureDragActive = false;
                    ctx->Yield();
                };

                const ImVec2 emptyPoint = context->GetRect().Min + ImVec2(8.f, 8.f);
                editor.makeCurrent();
                const ImVec2 canvasPointUnderFinger = ax::NodeEditor::ScreenToCanvas(emptyPoint);
                const float  zoomBefore             = viewZoom(editor);
                const ImVec2 moveBy{120.f, 60.f};
                dragFinger(emptyPoint, emptyPoint + moveBy);
                editor.makeCurrent();
                const ImVec2 drift = ax::NodeEditor::ScreenToCanvas(emptyPoint + moveBy) - canvasPointUnderFinger;
                expect(std::abs(drift.x) < 2.f && std::abs(drift.y) < 2.f) << std::format("the canvas point under the finger follows it, drift ({}, {})", drift.x, drift.y);
                expect(approx(viewZoom(editor), zoomBefore, .01f * zoomBefore)) << "panning keeps the zoom";

                editor.makeCurrent();
                const ImVec2 blockCentre = ax::NodeEditor::CanvasToScreen(editor.nodeRectInCanvas(*gState->blocks().front()).GetCenter());
                const ImVec2 viewBefore  = context->GetViewRect().Min;
                dragFinger(blockCentre, blockCentre + moveBy);
                const ImVec2 viewMoved = context->GetViewRect().Min - viewBefore;
                expect(std::abs(viewMoved.x) < 1.f && std::abs(viewMoved.y) < 1.f) << std::format("a drag starting on a block leaves the view, moved ({}, {})", viewMoved.x, viewMoved.y);
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Editor controls are shown by default and relayout equals Rearrange blocks");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGraph(ctx, 2UZ);
                waitForSettledView(ctx, editor);

                const ImGuiWindow* buttonOverlay = ctx->GetWindowByRef("//Button Overlay");
                expect(ctx->ItemExists(toolbarButton(gr::od::detail::kFlowgraphAddButtonName))) << "the Add button is shown by default";
                const ImRect addButton = ctx->ItemInfo(toolbarButton(gr::od::detail::kFlowgraphAddButtonName)).RectFull;
                expect(buttonOverlay != nullptr && buttonOverlay->InnerClipRect.Contains(addButton)) << "the Add button is not cut off by the bar";
                expect(ctx->ItemExists(kLocalTabRef)) << "tab bar shown by default";

                ctx->SetRef(rightClickBackgroundAndReturnContextMenu(ctx, editor));
                ctx->ItemClick("Rearrange blocks");
                ctx->SetRef(ImGuiTestRef());
                waitForSettledView(ctx, editor);
                const auto arrangedByMenu = nodePositions(editor);

                auto& movedBlock = *gState->blocks().front();
                expect(movedBlock.storedXY.has_value()) << fatal << "an arranged block has a stored position";
                movedBlock.storedXY = UiGraphBlock::StoredXY{movedBlock.storedXY->x + 150.f, movedBlock.storedXY->y + 90.f};
                ctx->Yield(2);
                expect(nodePositions(editor) != arrangedByMenu) << fatal << "moving a block changes the layout";

                gState->flowgraphPage.requestRelayout();
                waitForSettledView(ctx, editor);
                expect(nodePositions(editor) == arrangedByMenu) << "requestRelayout() arranges as Rearrange blocks does";
                expect(allNodesAboveButtonBar(editor, 53.f)) << "with the controls shown the fit leaves the button bar free";
                captureScreenshot(*ctx, "Fit Window");

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An added block is laid out with the graph in its earlier order; after a hand move only the new block is placed");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGraph(ctx, 3UZ);
                waitForSettledView(ctx, editor);

                const auto heightOrder = [&editor](std::size_t count) {
                    editor.makeCurrent();
                    auto blocks = gState->blocks() | std::views::take(count) | std::views::transform([](const auto& block) { return block.get(); }) | std::ranges::to<std::vector>();
                    std::ranges::stable_sort(blocks, {}, [](const UiGraphBlock* block) { return ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(block)).y; });
                    return blocks | std::views::transform([](const UiGraphBlock* block) { return block->blockUniqueName; }) | std::ranges::to<std::vector>();
                };
                const auto overlapping = [&editor] {
                    std::size_t count = 0UZ;
                    for (const auto& first : gState->blocks()) {
                        for (const auto& second : gState->blocks()) {
                            count += first.get() < second.get() && editor.nodeRectInCanvas(*first).Overlaps(editor.nodeRectInCanvas(*second));
                        }
                    }
                    return count;
                };
                const std::size_t nBlocks    = gState->blocks().size();
                const auto        laidOut    = heightOrder(nBlocks);
                const auto        addAndWait = [&](std::size_t expectedBlocks) {
                    requestEmplaceBlock(editor, "gr::blocks::math::AddPair<float64, std::plus<float64>>");
                    expect(gState->waitUntil(ctx, "the block is added", [expectedBlocks] { return gState->blocks().size() == expectedBlocks; })) << fatal;
                    ctx->Yield(3);
                    waitForSettledView(ctx, editor);
                };

                const std::size_t laidOutStructure = editor._layoutStructure;
                const auto        viewBeforeEdit   = imw::node_editor::toEditorContextInternal(editor._editorPtr)->GetViewRect();
                addAndWait(nBlocks + 1UZ);
                expect(editor._layoutStructure != laidOutStructure) << "adding a block lays the graph out again";
                expect(eq(overlapping(), 0UZ)) << "the added block is laid out with the graph, clear of the others";
                const auto viewAfterEdit = imw::node_editor::toEditorContextInternal(editor._editorPtr)->GetViewRect();
                expect(viewAfterEdit.Min.x == viewBeforeEdit.Min.x && viewAfterEdit.Max.x == viewBeforeEdit.Max.x && viewAfterEdit.Min.y == viewBeforeEdit.Min.y) << "a graph that still fits the view does not move it";
                expect(heightOrder(nBlocks) == laidOut) << "the earlier blocks keep their vertical order";

                const UiGraphBlock* moved      = gState->blocks().front().get();
                const auto          beforeDrag = nodePositions(editor);
                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, moved));
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, moved) + ImVec2{0.f, 90.f});
                ctx->MouseUp(ImGuiMouseButton_Left);
                ctx->Yield(2);
                const auto handPlaced = nodePositions(editor);
                expect(handPlaced != beforeDrag) << fatal << "dragging moves the block by hand";
                expect(!editor._ownsLayout) << "a hand move hands the layout to the user";

                addAndWait(nBlocks + 2UZ);
                const auto afterEdit = nodePositions(editor);
                expect(std::ranges::equal(afterEdit | std::views::take(handPlaced.size()), handPlaced)) << "after a hand move an edit keeps every earlier position";
                const UiGraphBlock* added = gState->blocks().back().get();
                expect(std::ranges::none_of(gState->blocks(), [&](const auto& other) { return other.get() != added && editor.nodeRectInCanvas(*other).Overlaps(editor.nodeRectInCanvas(*added)); })) << "the new block is placed clear of the others";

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

                expect(toolbarButton(gr::od::detail::kFlowgraphAddButtonName).ID == 0 || !ctx->ItemExists(toolbarButton(gr::od::detail::kFlowgraphAddButtonName))) << "the Add button is hidden";
                expect(!ctx->ItemExists(kLocalTabRef)) << "no tab bar";

                expect(viewZoom(largeEditor) < 1.f) << fatal << "the large graph needs shrinking to fit the view";
                expect(allNodesInView(largeEditor)) << "the first-draw arrange fits the whole graph into the view";
                captureScreenshot(*ctx, "Fit Window");

                auto& smallEditor = loadGraph(ctx, 1UZ);
                waitForSettledView(ctx, smallEditor);

                ctx->SetRef(rightClickBackgroundAndReturnContextMenu(ctx, smallEditor));
                expect(!ctx->ItemExists("Rearrange blocks")) << "the background context menu cannot rearrange the blocks with hidden editor controls";
                ctx->PopupCloseAll();
                ctx->SetRef(ImGuiTestRef());

                auto* context = imw::node_editor::toEditorContextInternal(smallEditor._editorPtr);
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
            ImGui::SetWindowSize(gUiControlWindowSize);
            if (gState->dashboard) {
                if (gState->dashboard->isInitialised) {
                    test::drawToolbarAtCursor(gState->toolbar, gState->dashboard->session, false);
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
                    expect(editor.nodeRectInCanvas(*findRootChildByName("controlTrigger")).Contains(button));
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
                    const ImRect node   = editor.nodeRectInCanvas(*findRootChildByName("controlA"));
                    expect(ge(button.Min.y, node.Max.y)) << "drawn below the block";
                    expect(ge(button.Min.x, node.Min.x) && le(button.Max.x, node.Max.x)) << "drawn between the min and max X of the block";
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
                    expect(ge(canvasItemRect(ctx, "**/controlA.uiDragHandle").Min.y, editor.nodeRectInCanvas(*control).Max.y)) << "below the block";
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
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Stored positions that overlap are laid out on load");
            t->GuiFunc   = fitGuiFunc;
            t->TestFunc  = [](ImGuiTestContext* ctx) {
                auto& editor = loadGraph(ctx, 4UZ, Stored::stacked);
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                std::vector<ImRect> rects;
                for (const auto& block : gState->blocks()) {
                    const auto id = ax::NodeEditor::NodeId(block.get());
                    rects.emplace_back(ax::NodeEditor::GetNodePosition(id), ax::NodeEditor::GetNodePosition(id) + ax::NodeEditor::GetNodeSize(id));
                }
                const bool overlapping = std::ranges::any_of(rects, [&](const ImRect& a) { return std::ranges::any_of(rects, [&](const ImRect& b) { return &a != &b && a.Overlaps(b); }); });
                expect(!overlapping) << "no two blocks overlap";
                expect(allNodesInView(editor)) << "laid out and fitted";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "One graph with and without editor controls, as loaded and after a relayout");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                for (const bool showControls : {true, false}) {
                    gState->flowgraphPage.showEditorControls = showControls;
                    auto& editor                             = loadGraph(ctx, 8UZ, Stored::scattered);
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
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "the block panel places the editor below the preview and from its left edge, beside and below the graph");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                const auto windowNamed = [](std::string_view part) -> const ImGuiWindow* {
                    for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
                        if (window->WasActive && std::string_view(window->Name).starts_with("BlockControlsPanel/") && std::string_view(window->Name).contains(part)) {
                            return window;
                        }
                    }
                    return nullptr;
                };
                const auto rectOfWindow = [](const ImGuiWindow* window) { return window != nullptr ? ImRect(window->Pos, window->Pos + window->Size) : ImRect{}; };
                auto&      editor       = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "doubleToNumericLimit");

                const auto editorBelowPreviewFromItsLeftEdge = [&] {
                    const ImRect preview     = rectOfWindow(windowNamed("scroll_area"));
                    const ImRect editorChild = rectOfWindow(windowNamed("Settings"));
                    return preview.GetArea() > 0.f && editorChild.GetArea() > 0.f && preview.Max.y <= editorChild.Min.y && std::abs(preview.Min.x - editorChild.Min.x) <= 1.f;
                };

                "a panel beside the graph has the neighbors preview above the editor, which starts at its left edge, and no tabs"_test = [&] {
                    expect(editorBelowPreviewFromItsLeftEdge());
                    expect(!ctx->ItemExists("**/settings_tabs/more...")) << "one list, no tabs";
                };

                "one list has the visible settings first and the others below them"_test = [&] {
                    expect(ctx->ItemExists("**/##parameter_value") && ctx->ItemExists("**/##parameter_compute_domain")) << fatal << "a visible and a further setting";
                    expect(lt(ctx->ItemInfo("**/##parameter_value").RectFull.Max.y, ctx->ItemInfo("**/##parameter_compute_domain").RectFull.Min.y)) << "the visible one first";
                };

                "the settings beside the graph fit without a horizontal scrollbar"_test = [&] {
                    const ImGuiWindow* editorChild = windowNamed("Settings");
                    expect(editorChild != nullptr) << fatal;
                    expect(le(editorChild->ScrollMax.x, 0.f)) << std::format("{} px scroll", editorChild->ScrollMax.x);
                };

                "a panel below the graph has the neighbors preview above the editor too, which starts at its left edge"_test = [&] {
                    gUiControlWindowSize = ImVec2{700.f, 900.f};
                    gState->waitUntil(ctx, "the panel below the graph has the editor below the preview, from its left edge", editorBelowPreviewFromItsLeftEdge);
                    gUiControlWindowSize = kUiControlWindowSize;
                };

                "on a phone the panel's block icon is as high as the block's name, in a margin scaled with it"_test = [&] {
                    auto&             lookAndFeel              = LookAndFeel::mutableInstance();
                    gr::on_scope_exit restoreCompactThresholds = [&lookAndFeel, enter = lookAndFeel.compactEnterShortSide, leave = lookAndFeel.compactLeaveShortSide] {
                        lookAndFeel.compactEnterShortSide = enter;
                        lookAndFeel.compactLeaveShortSide = leave;
                    };
                    lookAndFeel.compactEnterShortSide = std::numeric_limits<float>::max();
                    lookAndFeel.compactLeaveShortSide = std::numeric_limits<float>::max();
                    gState->waitUntil(ctx, "the frame is compact", [] { return gAppState.compact; });
                    ctx->Yield(2);
                    const ImGuiWindow* preview = windowNamed("scroll_area");
                    expect(preview != nullptr) << fatal;
                    ImGui::PushFont(lookAndFeel.fontBig());
                    const float nameHeight = ImGui::GetFontSize();
                    ImGui::PopFont();
                    const auto& flowgraph  = lookAndFeel.flowgraph;
                    const float iconHeight = flowgraph.compactPreviewCenterBlockFontMultiple * nameHeight;
                    const float margin     = flowgraph.previewMargin.y * iconHeight / flowgraph.previewCenterBlockSize;
                    expect(approx(preview->Size.y, iconHeight + 2.f * margin, 1.f)) << std::format("preview {} px, name {} px", preview->Size.y, nameHeight);
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "a one-finger drag up the settings scrolls them and leaves the graph where it is");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                using Touch          = TouchHandler<>;
                gUiControlWindowSize = ImVec2{1200.f, 360.f};
                auto& editor         = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "doubleToNumericLimit");
                const auto settingsWindow = [] {
                    for (ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
                        if (window->WasActive && std::string_view(window->Name).starts_with("BlockControlsPanel/") && std::string_view(window->Name).contains("Settings")) {
                            return window;
                        }
                    }
                    return static_cast<ImGuiWindow*>(nullptr);
                };
                gState->waitUntil(ctx, "the settings overflow their list", [&] { return settingsWindow() != nullptr && settingsWindow()->ScrollMax.y > 0.f; });

                auto*        context    = imw::node_editor::toEditorContextInternal(editor._editorPtr);
                const ImVec2 viewBefore = context->GetViewRect().Min;
                const ImRect list       = settingsWindow()->InnerRect;
                const ImVec2 from{list.Min.x + 4.f, list.Max.y - 8.f};
                const ImVec2 to = from - ImVec2{0.f, list.GetHeight() / 2.f};
                ctx->MouseMoveToPos(from);
                Touch::nFingers         = 1UZ;
                Touch::fingerPressed[0] = true;
                constexpr int kSteps    = 10;
                for (int step = 0; step <= kSteps; ++step) {
                    Touch::fingerPos[0]                 = from + (to - from) * (static_cast<float>(step) / kSteps);
                    Touch::fingerLastChangeTimeStamp[0] = std::chrono::system_clock::now();
                    ctx->Yield();
                }
                Touch::nFingers          = 0UZ;
                Touch::fingerPressed[0]  = false;
                Touch::gestureDragActive = false;
                ctx->Yield();

                expect(gt(settingsWindow()->Scroll.y, 0.f)) << "the list follows the finger";
                expect(approx(settingsWindow()->Scroll.y, std::min(from.y - to.y, settingsWindow()->ScrollMax.y), 2.f));
                const ImVec2 viewDrift = context->GetViewRect().Min - viewBefore;
                expect(std::abs(viewDrift.x) < 1.f && std::abs(viewDrift.y) < 1.f) << "the graph under the panel does not pan";
                expect(!components::InputKeypad::isVisible()) << "the release opens no keypad";
                gUiControlWindowSize = kUiControlWindowSize;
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
    }
};

namespace {
template<typename Registry>
void registerTestBlocks(Registry& registry) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
    registerWithIdPrefix<ImPlotSink, float, gr::DataSet<float>>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<ImControlNumber>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlToggle>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlTrigger>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlText>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlChoice>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImPropertyReadout>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<test::UiControlCompatibilityTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::DoubleToNumericLimitTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::Int64ToNumericLimitTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::UnlimitedDoubleTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::SliderDoubleTarget>(registry, kOpendigitizerIdPrefix);
    // the explicit alias: GR4 does not register the block under its own name
    std::ignore = registry.template insert<gr::testing::AtomicCountingSink<float>, "gr::testing::AtomicCountingSink<float32>">();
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

    gr::BlockRegistry& registry = gr::globalBlockRegistry();

    registerAppBlocks(registry);
    registerTestBlocks(registry);

    // qa_subgraph.grc uses the singlethreaded simple scheduler
    std::ignore = registry.insert<gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>>();

    TestApp app(options);
    return runTestsWithFlowgraphTestState(app);
}
