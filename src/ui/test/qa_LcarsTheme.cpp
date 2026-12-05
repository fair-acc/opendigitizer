#include "App.hpp"
#include "DashboardBlocks.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>

#include <components/Lcars.hpp>
#include <components/StyledWidgets.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <format>
#include <memory>
#include <ranges>
#include <string>

CMRC_DECLARE(sample_dashboards);

using namespace gr::od;
using namespace boost::ut;

namespace {

constexpr const char* kTestPopupWindow = "LCARS popup test";
constexpr const char* kTestPopup       = "lcarsTestPopup";
constexpr const char* kTestPopupText   = "inside the frame";
constexpr ImVec2      kScreenSize{1600.f, 1000.f};
constexpr int         kScrollingTestPopupLineCount = 100;
constexpr const char* kTestColorEdit               = "testColor";

struct TestState : test::TestDashboardRunner {
    std::unique_ptr<App> app;
    bool                 openTestPopup    = false;
    bool                 testPopupScrolls = false; // its contents are taller than the popup may be
    ImRect               testPopupWindow;          // the popup's own window, around the frame and the child window of its contents
    ImRect               testPopupText;
    ImRect               testPopupScrollbar; // empty without a scrollbar
    std::array<float, 3> testColor{1.f, .6f, .2f};
    ImGuiID              testPopupWindowId = 0;
    ImGuiID              testPopupProbeId  = 0; // GetID() inside the popup's contents
    ImVec2               testSubmenuItemCenter{};
    bool                 testSubmenuFramed = false; // its contents are in a child window of the menu's window
};

TestState* gState = nullptr;

void drawTestPopup() {
    ImGui::SetNextWindowPos(ImVec2{kScreenSize.x * .5f, kScreenSize.y * .5f});
    imw::Window window(kTestPopupWindow, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoBackground);
    if (std::exchange(gState->openTestPopup, false)) {
        ImGui::OpenPopup(kTestPopup);
    }
    std::ignore = colorEdit3(kTestColorEdit, gState->testColor.data(), ImGuiColorEditFlags_NoInputs);
    if (gState->testPopupScrolls) {
        ImGui::SetNextWindowSizeConstraints(ImVec2{}, ImVec2{FLT_MAX, kScreenSize.y * .3f});
    }
    if (auto popup = Popup(kTestPopup, PopupOptions{.flags = PopupFlags::None})) {
        ImGui::TextUnformatted(kTestPopupText);
        gState->testPopupText           = ImRect{ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};
        const ImVec2 submenuItemTopLeft = ImGui::GetCursorScreenPos();
        if (auto submenu = Menu("submenu")) {
            ImGui::MenuItem("inside the submenu");
            const ImGuiWindow* contents = ImGui::GetCurrentWindow();
            gState->testSubmenuFramed   = (contents->Flags & ImGuiWindowFlags_ChildWindow) != 0 && (contents->ParentWindow->Flags & ImGuiWindowFlags_ChildMenu) != 0;
        }
        gState->testSubmenuItemCenter = submenuItemTopLeft + ImVec2{ImGui::GetFontSize(), .5f * ImGui::GetTextLineHeight()};
        if (!gState->testPopupScrolls) {
            // sized as the "Cancel" button of the "New Chart" popup: from the window's size and the style's padding
            ImGui::Button("wide", ImVec2{ImGui::GetWindowSize().x - 2.f * ImGui::GetStyle().WindowPadding.x, 0.f});
        }
        for (int line = 0; gState->testPopupScrolls && line < kScrollingTestPopupLineCount; ++line) {
            ImGui::Text("line %d", line);
        }
        ImGuiWindow* contents      = ImGui::GetCurrentWindow();
        gState->testPopupWindow    = contents->RootWindow->Rect();
        gState->testPopupWindowId  = contents->RootWindow->ID;
        gState->testPopupProbeId   = ImGui::GetID("probe");
        gState->testPopupScrollbar = contents->ScrollbarY ? ImGui::GetWindowScrollbarRect(contents, ImGuiAxis_Y) : ImRect{};
    }
}

[[nodiscard]] bool hasVisibleSetting(const UiGraphBlock& block) {
    return std::ranges::any_of(block.blockSettingsMetaInformation, [](const auto& entry) { return entry.second.isVisible; });
}

/// a block of the editor's graph with settings in both tabs of the block panel and an output port to preview
[[nodiscard]] UiGraphBlock* findBlockWithVisibleSettings(const FlowgraphEditor& editor) {
    UiGraphBlock* root = editor.rootBlock();
    if (root == nullptr) {
        return nullptr;
    }
    for (auto& child : root->childBlocks) {
        if (!child->isHidden() && hasVisibleSetting(*child) && !child->outputPorts().empty()) {
            return child.get();
        }
    }
    return nullptr;
}

void capture(ImGuiTestContext* ctx) { test::ImGuiTestApp::captureScreenshot(*ctx); }

[[nodiscard]] bool isTopmostPopupShown() {
    const ImGuiContext& context = *ImGui::GetCurrentContext();
    return !context.OpenPopupStack.empty() && context.OpenPopupStack.back().Window != nullptr && !context.OpenPopupStack.back().Window->Hidden;
}

} // namespace

struct TestApp : test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "lcars_theme", "the LCARS theme frames the application, the popups, the block panel and the nodes");
        t->GuiFunc   = [](ImGuiTestContext*) {
            if (!gState->app) {
                return;
            }
            ImGui::SetNextWindowPos(ImGui::GetMainViewport()->Pos);
            ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
            gState->app->drawFrame();
            drawTestPopup();
        };
        t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            test::resizeViewport(ctx, kScreenSize);
            gState->reload(cmrc::sample_dashboards::get_filesystem(), "assets/sampleDashboards/DemoDashboard.grc", "DemoDashboard");
            gState->waitForScheduler(ctx);

            const LookAndFeel::Style testStyle = LookAndFeel::instance().style; // the App takes the style of the settings
            gState->app                        = std::make_unique<App>();
            App& app                           = *gState->app;
            app.setStyle(testStyle);
            app.setTheme(LookAndFeel::Theme::Lcars);
            app.header.requestApplicationSwitchMode                                = [](ViewMode mode) { gState->app->mainViewMode = mode; };
            app.flowgraphPage.requestBlockControlsPanel                            = [](components::BlockControlsPanelContext& panelContext, const ImVec2& pos, const ImVec2& size, bool verticalLayout) { components::blockControlsPanel(panelContext, pos, size, verticalLayout); };
            LookAndFeel::mutableInstance().flowgraph.advancedModeGraphPreviewStyle = AdvancedModeGraphPreviewStyle::BottomDock;
            app.dashboard                                                          = std::move(gState->dashboard);
            app.flowgraphPage.setDashboard(app.dashboard.get());
            test::waitUntil(ctx, "the dashboard page shows the dashboard", [&app] { return app.dashboardPage != nullptr; });
            ctx->SetRef("//Main Window");
            capture(ctx);

            "the left band makes the layout compact at a wider window"_test = [] {
                LookAndFeel& lookAndFeel = LookAndFeel::mutableInstance();
                const float  compactAt   = lookAndFeel.compactEnterShortSide;
                const ImVec2 tall{compactAt + lookAndFeel.lcars.appLeftBandWidthOutsideCompact - 1.f, 2.f * compactAt};
                lookAndFeel.updateFormFactor(tall);
                expect(gAppState.compact) << "a window less wide than the compact width plus the left band is compact";
                lookAndFeel.updateFormFactor(kScreenSize);
                expect(!gAppState.compact) << "the test's window is not compact";
            };

            "the page tabs in the left band switch the page"_test = [&] {
                ctx->ItemClick("LcarsAppFrame/##flowgraphTab");
                expect(app.mainViewMode == ViewMode::FLOWGRAPH) << "the flowgraph tab shows the flowgraph";
                ctx->ItemClick("LcarsAppFrame/##dashboardsTab");
                expect(app.mainViewMode == ViewMode::OPEN_SAVE_DASHBOARD) << "the dashboards tab shows the dashboards";
                ctx->ItemClick("LcarsAppFrame/##chartsTab");
                expect(app.mainViewMode == ViewMode::INTERACTION) << "the charts tab shows the charts";
            };

            "the log level segment opens the log popup inside a frame"_test = [&] {
                ctx->ItemClick("LcarsAppFrame/##StatusBar/##logLevels");
                test::waitUntil(ctx, "the log popup is open", [&app] { return app.statusBarView._logOpen; });
                capture(ctx);
                ctx->MouseMoveToPos(ImVec2{kScreenSize.x * .5f, 1.f}); // the top band, outside the popup
                ctx->MouseClick(ImGuiMouseButton_Left);
                test::waitUntil(ctx, "the log popup is closed", [&app] { return !app.statusBarView._logOpen; });
            };

            "a popup draws its contents inside its frame"_test = [&] {
                gState->openTestPopup = true;
                test::waitUntil(ctx, "the test popup is shown, sized to its contents", [] { return isTopmostPopupShown() && gState->testPopupWindow.GetArea() > 0.f; });
                const auto& sizes = LookAndFeel::instance().lcars;
                expect(ge(gState->testPopupText.Min.x, gState->testPopupWindow.Min.x + sizes.popupSideThickness)) << "the text is right of the left band";
                expect(le(gState->testPopupText.Max.x, gState->testPopupWindow.Max.x - sizes.popupSideThickness)) << "the text is left of the right band";
                expect(ge(gState->testPopupText.Min.y, gState->testPopupWindow.Min.y + sizes.popupEdgeThickness)) << "the text is below the top band";
                expect(eq(gState->testPopupProbeId, ImHashStr("probe", 0, gState->testPopupWindowId))) << "the contents have the IDs they would have in a popup without a frame";
                const float width = gState->testPopupWindow.GetWidth();
                ctx->Yield(10);
                expect(eq(gState->testPopupWindow.GetWidth(), width)) << "contents sized from the window's size and the style's padding keep the popup's width";
                capture(ctx);
                ctx->MouseMoveToPos(ImVec2{kScreenSize.x * .5f, 1.f});
                ctx->MouseClick(ImGuiMouseButton_Left);
            };

            "a submenu draws its contents inside its frame"_test = [&] {
                gState->openTestPopup = true;
                test::waitUntil(ctx, "the test popup is shown", [] { return isTopmostPopupShown() && gState->testPopupWindow.GetArea() > 0.f; });
                ctx->MouseMoveToPos(gState->testSubmenuItemCenter);
                test::waitUntil(ctx, "the submenu is shown", [] { return ImGui::GetCurrentContext()->OpenPopupStack.size() == 2UZ && isTopmostPopupShown(); });
                expect(gState->testSubmenuFramed) << "the submenu's contents are in the child window inside its frame";
                capture(ctx);
                ctx->MouseMoveToPos(ImVec2{kScreenSize.x * .5f, 1.f});
                ctx->MouseClick(ImGuiMouseButton_Left);
                test::waitUntil(ctx, "the popups are closed", [] { return ImGui::GetCurrentContext()->OpenPopupStack.empty(); });
            };

            "a popup's scrollbar lies inside its frame"_test = [&] {
                gState->testPopupScrolls = true;
                gState->openTestPopup    = true;
                test::waitUntil(ctx, "the test popup is shown with a scrollbar", [] { return isTopmostPopupShown() && gState->testPopupScrollbar.GetArea() > 0.f; });
                ctx->Yield(); // the popup widens by the scrollbar a frame after its contents
                const auto&   sizes     = LookAndFeel::instance().lcars;
                const ImRect& scrollbar = gState->testPopupScrollbar;
                expect(le(scrollbar.Max.x, gState->testPopupWindow.Max.x - sizes.popupSideThickness)) << "the scrollbar is left of the right band";
                expect(ge(scrollbar.Min.y, gState->testPopupWindow.Min.y + sizes.popupEdgeThickness)) << "the scrollbar is below the top band";
                expect(le(scrollbar.Max.y, gState->testPopupWindow.Max.y - sizes.popupEdgeThickness)) << "the scrollbar is above the bottom band";
                capture(ctx);
                ctx->MouseMoveToPos(ImVec2{kScreenSize.x * .5f, 1.f});
                ctx->MouseClick(ImGuiMouseButton_Left);
                gState->testPopupScrolls = false;
            };

            "a color editor's picker opens in a framed popup"_test = [&] {
                ctx->SetRef(std::format("//{}", kTestPopupWindow).c_str());
                ctx->ItemClick(std::format("{}/##ColorButton", kTestColorEdit).c_str());
                test::waitUntil(ctx, "the picker is shown", [] { return isTopmostPopupShown(); });
                const ImGuiWindow* popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
                expect(popup->Flags & ImGuiWindowFlags_NoScrollbar) << "the picker is in a framed popup, whose child window scrolls";
                ctx->SetRef("//Main Window");
                capture(ctx);
                ctx->MouseMoveToPos(ImVec2{kScreenSize.x * .5f, 1.f});
                ctx->MouseClick(ImGuiMouseButton_Left);
                test::waitUntil(ctx, "the picker is closed", [] { return ImGui::GetCurrentContext()->OpenPopupStack.empty(); });
            };

            "the New Chart popup keeps its width"_test = [&] {
                ctx->ItemClick("**/\u{F201}");
                test::waitUntil(ctx, "the New Chart popup is shown", [] { return isTopmostPopupShown(); });
                const ImGuiWindow* popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
                const float        width = popup->Size.x;
                ctx->Yield(10);
                expect(eq(popup->Size.x, width)) << "the Cancel button, sized from the window's size and the style's padding, keeps the popup's width";
                capture(ctx);
                ctx->ItemClick("**/Cancel");
                test::waitUntil(ctx, "the New Chart popup is closed", [] { return ImGui::GetCurrentContext()->OpenPopupStack.empty(); });
            };

            "the flowgraph page's tab segments switch between the editor and the YAML"_test = [&] {
                ctx->ItemClick("LcarsAppFrame/##flowgraphTab");
                test::waitUntil(ctx, "the flowgraph editor exists", [&app] { return app.flowgraphPage.editorCount() > 0UZ; });
                ctx->ItemClick("**/##localYamlTab");
                expect(app.flowgraphPage._lcarsSelectedTab == FlowgraphPage::Tab::LocalYaml) << "the second tab shows the YAML";
                capture(ctx);
                ctx->ItemClick("**/##localTab");
                expect(app.flowgraphPage._lcarsSelectedTab == FlowgraphPage::Tab::Local) << "the first tab shows the editor";
            };

            "the block panel's tab segments switch between its settings"_test = [&] {
                ctx->ItemClick("LcarsAppFrame/##flowgraphTab");
                test::waitUntil(ctx, "the flowgraph editor exists", [&app] { return app.flowgraphPage.editorCount() > 0UZ; });
                FlowgraphEditor& editor = app.flowgraphPage.currentEditor();
                UiGraphBlock*    block  = nullptr;
                test::waitUntil(ctx, "the meta information of a block's settings is known", [&editor, &block] {
                    block = findBlockWithVisibleSettings(editor);
                    return block != nullptr;
                });
                editor.selectBlock(*block);
                editor._editPaneContext.closeTime = std::chrono::system_clock::now() + std::chrono::hours(1);
                test::waitUntil(ctx, "the block panel has finished opening", [&editor] { return editor._splitter.animState == components::SplitterState::State::Shown; });

                expect(editor._editPaneContext.lcarsSettingsTab == components::BlockControlsPanelContext::SettingsTab::Visible) << "the panel opens on the visible settings";
                ctx->ItemClick("//BlockControlsPanel/##moreSettingsTab");
                expect(editor._editPaneContext.lcarsSettingsTab == components::BlockControlsPanelContext::SettingsTab::More) << "the second tab shows the other settings";
                capture(ctx);
                ctx->ItemClick("//BlockControlsPanel/##settingsTab");
                expect(editor._editPaneContext.lcarsSettingsTab == components::BlockControlsPanelContext::SettingsTab::Visible) << "the first tab shows the visible settings";
                ctx->MouseMoveToPos(ImVec2{kScreenSize.x * .5f, 1.f});
                const auto sineSum = std::ranges::find(editor.rootBlock()->childBlocks, std::string_view{"sineSum"}, [](const auto& child) { return std::string_view{child->blockName}; });
                if (sineSum != editor.rootBlock()->childBlocks.end()) { // in view
                    editor.makeCurrent();
                    ax::NodeEditor::SelectNode(ax::NodeEditor::NodeId(sineSum->get()));
                    ctx->Yield(3);
                    capture(ctx); // the selected node's frame
                }
            };

            "a dashboard with a toolbar keeps its page right of the left band"_test = [&] {
                ctx->ItemClick("LcarsAppFrame/##dashboardsTab");
                const Dashboard* previous         = app.dashboard.get();
                app.prepareForANewDashboardToLoad = true;
                app.loadDashboard("example://builtin-samples/UIControlledSines");
                test::waitUntil(ctx, "the new dashboard is shown", [&app, previous] { return app.dashboard.get() != previous && app.loadedDashboard == app.dashboard.get() && app.mainViewMode == ViewMode::INTERACTION; });
                test::waitUntil(ctx, "the toolbar is shown", [ctx] { return ctx->WindowInfo("##Toolbar", ImGuiTestOpFlags_NoError).Window != nullptr; });
                const float leftBandRight = ctx->ItemInfo("LcarsAppFrame/##chartsTab").RectFull.Max.x;
                expect(ge(ctx->WindowInfo("##Toolbar").Window->Pos.x, leftBandRight)) << "the toolbar is right of the left band";
                expect(ge(ctx->WindowInfo("##pageArea").Window->Pos.x, leftBandRight)) << "the page is right of the left band";
                capture(ctx);
            };

            ctx->SetRef("");
            gState->app->closeDashboard();
            gState->app.reset();
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "lcars_theme";
    TestApp app(options);
    app.initImGui();
    TestState state;
    gState = std::addressof(state);

    auto& registry = gr::globalBlockRegistry();
    registerDashboardBlocks(registry);
    registerAppBlocks(registry);

    const bool result = app.runTests();
    gState            = nullptr;
    return result ? 0 : 1;
}
