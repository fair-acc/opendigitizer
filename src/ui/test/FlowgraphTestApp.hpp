#ifndef OPENDIGITIZER_TEST_FLOWGRAPHTESTAPP_HPP
#define OPENDIGITIZER_TEST_FLOWGRAPHTESTAPP_HPP

#include "FlowgraphPage.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <ToolbarView.hpp>
#include <common/ImguiNodeEditorWrap.hpp>
#include <common/LookAndFeel.hpp>
#include <components/Block.hpp>

#include <imgui_node_editor_internal.h>

#include <boost/ut.hpp>

#include <gnuradio-4.0/Scheduler.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

using namespace gr::od;

using namespace boost;
using namespace boost::ut;

struct FlowgraphTestState : public test::TestDashboardRunner {
    FlowgraphPage              flowgraphPage;
    ToolbarView                toolbar;      // need to draw the toolbar since ui control blocks only do things when drawn
    std::optional<std::string> graphToApply; // as the app's: a test loads it anew with reloadFromYamlString

    FlowgraphTestState() {
        flowgraphPage.requestApplyGraph = [this](std::string graphYaml) { graphToApply = std::move(graphYaml) + "\ndashboard: { sources: [], plots: [] }\n"; }; // the app keeps its open dashboard's
    }
    ~FlowgraphTestState() override { FlowgraphTestState::onDashboardAboutToBeUnloaded(); }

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
        if (flowgraphPage.editorCount() == 0UZ) {
            flowgraphPage.pushEditor("rootBlock node editor", dashboard->session.graphModel, std::addressof(dashboard->session.graphModel.rootBlock));
        }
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

inline FlowgraphTestState* gState = nullptr;

struct FlowgraphTestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    static constexpr auto pageGuiFunc = [](ImGuiTestContext*) {
        imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
        ImGui::SetWindowPos({0, 0});
        ImGui::SetWindowSize(ImVec2(1024, 800));
        if (gState->dashboard) {
            gState->flowgraphPage.draw();
            gState->dashboard->session.receiveMessages();
        }
    };

    static UiGraphBlock* findRootChildByName(std::string_view blockName) {
        auto& children = gState->currentRootBlock().childBlocks;
        auto  it       = std::ranges::find(children, blockName, [](const auto& child) { return std::string_view(child->blockName); });
        return it == children.end() ? nullptr : it->get();
    }

    static float viewZoom(FlowgraphEditor& editor) {
        const auto* context = imw::node_editor::toEditorContextInternal(editor._editorPtr);
        return context->GetRect().GetWidth() / context->GetViewRect().GetWidth();
    }

    static void waitForSettledView(ImGuiTestContext* ctx, FlowgraphEditor& editor) {
        const auto* context      = imw::node_editor::toEditorContextInternal(editor._editorPtr);
        ImRect      previous     = context->GetViewRect();
        std::size_t stableFrames = 0UZ;
        test::waitUntil(ctx, "the view of the node editor is unchanged for five frames", [context, &editor, &previous, &stableFrames] {
            const ImRect current = context->GetViewRect();
            const bool   pending = editor._firstDraw || editor._relayout != FlowgraphEditor::Relayout::Idle || editor._openingGroup || editor._slide || editor.graphModel()->requestedFullUpdate;
            stableFrames         = (!pending && current.Min == previous.Min && current.Max == previous.Max) ? stableFrames + 1UZ : 0UZ;
            previous             = current;
            return stableFrames >= 5UZ;
        });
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
    }

    static void clickCanvasItem(ImGuiTestContext* ctx, FlowgraphEditor& editor, const char* itemRef) {
        moveMouseToCanvasItem(ctx, editor, itemRef);
        ctx->MouseClick(ImGuiMouseButton_Left);
    }

    static ImGuiID getFrontmostPopupID(ImGuiTestContext* ctx, std::source_location location = std::source_location::current()) {
        test::waitUntil(ctx, "a popup is open", [] { return frontmostPopupId() != 0u; }, location);
        return frontmostPopupId();
    }

    static void setBlockPanelAlwaysOpen(FlowgraphEditor& editor) { editor._editPaneContext.closeTime = std::chrono::system_clock::now() + std::chrono::hours(1); }

    static void expectBlockCenteredAtDefaultZoom(FlowgraphEditor& editor, const char* blockName, std::source_location location = std::source_location::current()) {
        const UiGraphBlock* block = findRootChildByName(blockName);
        expect(block != nullptr) << fatal;
        expect(approx(viewZoom(editor), 1.f, 1e-3f)) << std::format("jumping shows {} at 1:1 zoom (line {})", blockName, location.line());
        editor.makeCurrent();
        const auto*  context                       = imw::node_editor::toEditorContextInternal(editor._editorPtr);
        const auto   nodeId                        = ax::NodeEditor::NodeId(block);
        const ImVec2 blockCenter                   = ax::NodeEditor::GetNodePosition(nodeId) + ax::NodeEditor::GetNodeSize(nodeId) * 0.5f;
        const ImVec2 offsetOfCameraFromBlockCenter = blockCenter - context->GetViewRect().GetCenter();
        expect(std::abs(offsetOfCameraFromBlockCenter.x) < 2.f && std::abs(offsetOfCameraFromBlockCenter.y) < 2.f) //
            << std::format("{} centered in the view, offset ({}, {}) (line {})", blockName, offsetOfCameraFromBlockCenter.x, offsetOfCameraFromBlockCenter.y, location.line());
    }

    static UiGraphModel& graphModel() { return gState->dashboard->session.graphModel; }
};

inline int runTestsWithFlowgraphTestState(test::ImGuiTestApp& app) {
    // before the dashboard, which sets ImGui styles
    app.initImGui();
    FlowgraphTestState state;
    gState = std::addressof(state);

    // let the flowgraph editors draw the block properties panel, as the application does
    state.flowgraphPage.requestBlockControlsPanel = &components::blockControlsPanel;

    state.reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_chart.grc");

    auto result = app.runTests();
    return result ? 0 : 1;
}

#endif // OPENDIGITIZER_TEST_FLOWGRAPHTESTAPP_HPP
