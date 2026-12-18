#include "App.hpp"
#include "DashboardBlocks.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>

#include <components/AppHeader.hpp>
#include <components/Block.hpp>
#include <components/ThemeLayout.hpp>
#include <layout/SvgLayout.hpp>
#include <stdex/tolower.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <expected>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>

CMRC_DECLARE(sample_dashboards);
CMRC_DECLARE(ui_assets);

using namespace gr::od;
using namespace boost::ut;

namespace {

constexpr ImVec2 kScreenSize{1600.f, 1000.f};
constexpr ImVec2 kPhoneScreenSize{412.f, 915.f};

struct TestState : test::TestDashboardRunner {
    std::unique_ptr<App> app;
};

TestState* gState = nullptr;

void capture(ImGuiTestContext* ctx) { test::ImGuiTestApp::captureScreenshot(*ctx); }

[[nodiscard]] std::string pageTabPath(const components::ApplicationPageButton& page) { return digitizer::utils::to_upper_copy(page.label); }

[[nodiscard]] const components::ApplicationPageButton& pageButtonOfMode(ViewMode mode) { return *std::ranges::find(components::kPageButtons, mode, &components::ApplicationPageButton::mode); }

/// the window shown in the last frame whose name contains `part`, e.g. a child window's own name
[[nodiscard]] const ImGuiWindow* activeWindowNamed(std::string_view part) {
    for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
        if (window->WasActive && std::string_view(window->Name).contains(part)) {
            return window;
        }
    }
    return nullptr;
}

[[nodiscard]] float windowLeft(std::string_view windowName) {
    const ImGuiWindow* window = activeWindowNamed(windowName);
    return window != nullptr ? window->Pos.x : -1.f;
}

[[nodiscard]] std::string headerItemPath(const char* label) { return std::format("{}/{}", components::AppHeader::kIdScope, label); }

/// draws the application of the test filling the viewport, once the test has started it
void drawLcarsApp() {
    if (!gState->app) {
        return;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->Pos);
    ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
    gState->app->drawFrame();
}

/// starts the application of the test in the LCARS theme, with the demo dashboard shown, and makes its window the reference
App& startAppInLcarsTheme(ImGuiTestContext* ctx) {
    test::resizeViewport(ctx, kScreenSize);
    gState->reload(cmrc::sample_dashboards::get_filesystem(), "assets/sampleDashboards/DemoDashboard.grc", "DemoDashboard");
    gState->waitForScheduler(ctx);

    gState->app = std::make_unique<App>();
    App& app    = *gState->app;
    app.setTheme("LCARS");
    app.dashboard = std::move(gState->dashboard);
    app.flowgraphPage.setDashboard(app.dashboard.get());
    test::waitUntil(ctx, "the dashboard page shows the dashboard", [&app] { return app.dashboardPage != nullptr; });
    ctx->SetRef("//Main Window");
    return app;
}

void closeLcarsApp(ImGuiTestContext* ctx) {
    ctx->SetRef("");
    gState->app->closeDashboard();
    gState->app.reset();
}

constexpr std::string_view kAppLayoutPath           = "assets/layouts/LCARS/App.svg";
constexpr std::string_view kBlockPanelLayoutPath    = "assets/layouts/LCARS/BlockPanel.svg";
constexpr std::string_view kFlowgraphPageLayoutPath = "assets/layouts/LCARS/FlowgraphPage.svg";

/// the block of the editor's root graph named `name`, once the meta information of its settings is known
[[nodiscard]] UiGraphBlock* findBlockNamedWithKnownSettings(const FlowgraphEditor& editor, std::string_view name) {
    UiGraphBlock* root = editor.rootBlock();
    if (root == nullptr) {
        return nullptr;
    }
    const auto block = std::ranges::find(root->childBlocks, name, [](const auto& child) { return std::string_view{child->blockName}; });
    return block != root->childBlocks.end() && !(*block)->blockSettingsMetaInformation.empty() ? block->get() : nullptr;
}

/// waits until the meta information of the settings of the block of the editor's root graph named `name` is known
[[nodiscard]] UiGraphBlock& waitForBlockNamedWithKnownSettings(ImGuiTestContext* ctx, const FlowgraphEditor& editor, std::string_view name) {
    UiGraphBlock* block = nullptr;
    test::waitUntil(ctx, std::format("the meta information of the settings of {} is known", name), [&editor, &block, name] {
        block = findBlockNamedWithKnownSettings(editor, name);
        return block != nullptr;
    });
    return *block;
}

/// that the embedded layout at `path` parses without warnings, and places `requiredWidget` in every combination of the
/// values of `conditionNames`
void expectEmbeddedLayoutPlacesWidgetInEveryState(std::string_view path, std::string_view requiredWidget, std::span<const std::string_view> conditionNames) {
    const cmrc::file                                    file   = cmrc::ui_assets::get_filesystem().open(std::string(path));
    const std::expected<layout::SvgLayout, std::string> parsed = layout::parseSvgLayout(std::string_view(file.begin(), file.size()));
    expect(parsed.has_value() && parsed->warnings.empty()) << fatal << path << " parses without warnings";
    for (std::size_t combination = 0UZ; combination < (1UZ << conditionNames.size()); ++combination) {
        layout::LayoutConditions conditions;
        for (std::size_t index = 0UZ; index < conditionNames.size(); ++index) {
            conditions.emplace(conditionNames[index], ((combination >> index) & 1UZ) != 0UZ);
        }
        const layout::NodeIsDisplayedBools displayed = layout::resolveDisplayedNodes(*parsed, conditions);
        const layout::NodeRegionRects      placed    = layout::resolveLayout(*parsed, displayed.isDisplayed, ImRect(ImVec2{}, kScreenSize), {});
        expect(displayed.warnings.empty() && components::isWidgetPlaced(*parsed, placed, requiredWidget)) << std::format("{}, the conditions numbered {}", path, combination);
    }
}

} // namespace

struct TestApp : test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "lcars_theme", "the LCARS theme lays the application out in an outline of bands");
        t->GuiFunc   = [](ImGuiTestContext*) { drawLcarsApp(); };
        t->TestFunc  = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            App& app                                    = startAppInLcarsTheme(ctx);
            app.flowgraphPage.requestBlockControlsPanel = &components::blockControlsPanel;
            capture(ctx);

            "the theme's layouts place their required widget in every state, without warnings"_test = [] {
                expect(LookAndFeel::instance().appLayoutUri == std::format("embedded:{}", kAppLayoutPath));
                expectEmbeddedLayoutPlacesWidgetInEveryState(kAppLayoutPath, "page", std::array<std::string_view, 5UZ>{"editable", "hasStatusBarBlocks", "showToolbar", "compact", "isLandscape"});
                expect(LookAndFeel::instance().blockPanelLayoutUri == std::format("embedded:{}", kBlockPanelLayoutPath));
                expectEmbeddedLayoutPlacesWidgetInEveryState(kBlockPanelLayoutPath, "blockPropertiesEditor", std::array<std::string_view, 2UZ>{"hasVisibleSettings", "isLandscape"});
                expect(LookAndFeel::instance().flowgraphPageLayoutUri == std::format("embedded:{}", kFlowgraphPageLayoutPath));
                expectEmbeddedLayoutPlacesWidgetInEveryState(kFlowgraphPageLayoutPath, "flowgraphTabContents", std::array<std::string_view, 1UZ>{"isLandscape"});
            };

            "the page tabs in the left band switch the page"_test = [&] {
                for (const ViewMode mode : {ViewMode::FLOWGRAPH, ViewMode::OPEN_SAVE_DASHBOARD, ViewMode::INTERACTION}) {
                    const components::ApplicationPageButton& page = pageButtonOfMode(mode);
                    ctx->ItemClick(pageTabPath(page).c_str());
                    test::waitUntil(ctx, std::format("the {} tab shows its page", page.label), [&app, mode] { return app.mainViewMode == mode; });
                }
            };

            "the dashboards page fits next to the left band without a scrollbar in its sidebar"_test = [&] {
                ctx->ItemClick(pageTabPath(pageButtonOfMode(ViewMode::OPEN_SAVE_DASHBOARD)).c_str());
                test::waitUntil(ctx, "the dashboards page is shown", [] { return activeWindowNamed("##dashboardSidebar") != nullptr; });
                const ImGuiWindow* sidebar = activeWindowNamed("##dashboardSidebar");
                expect(sidebar != nullptr && !sidebar->ScrollbarY) << "no vertical scrollbar in the dashboards page's sidebar";
                capture(ctx);
                ctx->ItemClick(pageTabPath(pageButtonOfMode(ViewMode::INTERACTION)).c_str());
            };

            "a locked dashboard has no page tabs and no developer menu button, and keeps the page where it is"_test = [&] {
                const float editablePageLeft = windowLeft("##pageArea");
                app._forcedEditable.reset();
                app.dashboard->editable = false;
                test::waitUntil(ctx, "the page tabs are gone", [ctx] { return !ctx->ItemExists(pageTabPath(components::kPageButtons.front()).c_str()); });
                expect(!ctx->ItemExists(headerItemPath(components::AppHeader::kDeveloperMenuButtonLabel).c_str())) << "no developer menu button";
                expect(le(std::abs(windowLeft("##pageArea") - editablePageLeft), 1.f)) << "the left band keeps about its width";
                capture(ctx);
                app.dashboard->editable = true;
                test::waitUntil(ctx, "the page tabs are back", [ctx] { return ctx->ItemExists(pageTabPath(components::kPageButtons.front()).c_str()); });
            };

            "the compact layout has a thin left band and the page menu button left of the title"_test = [&] {
                const float pageTabsRight = ctx->ItemInfo(pageTabPath(components::kPageButtons.front()).c_str()).RectFull.Max.x;
                test::resizeViewport(ctx, kPhoneScreenSize);
                const std::string menuButtonPath = headerItemPath(components::AppHeader::kMenuButtonLabel);
                test::waitUntil(ctx, "the page menu button is shown", [ctx, &menuButtonPath] { return ctx->ItemExists(menuButtonPath.c_str()); });
                test::waitUntil(ctx, "the page tabs are gone", [ctx] { return !ctx->ItemExists(pageTabPath(components::kPageButtons.front()).c_str()); });
                expect(lt(windowLeft("##pageArea"), pageTabsRight)) << "the page takes the room of the page tabs";
                expect(lt(ctx->ItemInfo(menuButtonPath.c_str()).RectFull.Max.x, ctx->ItemInfo(headerItemPath(components::AppHeader::kTitleLabel).c_str()).RectFull.Min.x)) << "the menu button is left of the title";
                capture(ctx);
                test::resizeViewport(ctx, kScreenSize);
            };

            "the block panel's tabs in its top band switch between its settings, and a block without visible settings has none"_test = [&] {
                ctx->ItemClick(pageTabPath(pageButtonOfMode(ViewMode::FLOWGRAPH)).c_str());
                test::waitUntil(ctx, "the flowgraph editor exists", [&app] { return app.flowgraphPage.editorCount() > 0UZ; });
                FlowgraphEditor& editor = app.flowgraphPage.currentEditor();
                editor.selectBlock(waitForBlockNamedWithKnownSettings(ctx, editor, "sineSource1"));
                editor._editPaneContext.closeTime = std::chrono::system_clock::now() + std::chrono::hours(1);
                test::waitUntil(ctx, "the block panel has finished opening", [&editor] { return editor._splitter.animState == components::SplitterState::State::Shown; });

                using enum components::BlockControlsPanelContext::SettingsTab;
                test::waitUntil(ctx, "the panel shows its settings tabs", [ctx] { return ctx->ItemExists("//BlockControlsPanel/settings_tabs/more..."); });
                ctx->ItemClick("//BlockControlsPanel/settings_tabs/more...");
                test::waitUntil(ctx, "the second tab is selected", [&editor] { return editor._editPaneContext.selectedSettingsTab == More; });
                capture(ctx);
                ctx->ItemClick("//BlockControlsPanel/settings_tabs/Settings");
                test::waitUntil(ctx, "the first tab is selected", [&editor] { return editor._editPaneContext.selectedSettingsTab == Visible; });

                editor.selectBlock(waitForBlockNamedWithKnownSettings(ctx, editor, "sineSum")); // a block without visible settings
                test::waitUntil(ctx, "the block panel of a block without visible settings has no settings tabs", [ctx] { return !ctx->ItemExists("//BlockControlsPanel/settings_tabs/Settings"); });
                capture(ctx); // the top band of the panel is one segment
                editor._editPaneContext.closeTime = std::chrono::system_clock::now();
            };

            "the flowgraph page's tabs in its top band switch between the editor and the YAML below them"_test = [&] {
                ctx->ItemClick("**/Local - YAML");
                test::waitUntil(ctx, "the second tab shows the YAML", [ctx] { return ctx->ItemExists("**/##grc"); });
                expect(ge(ctx->ItemInfo("**/##grc").RectFull.Min.y, ctx->ItemInfo("**/Local").RectFull.Max.y)) << "the YAML lies below the tabs";
                capture(ctx);
                ctx->ItemClick("**/Local");
                test::waitUntil(ctx, "the first tab shows the editor", [ctx] { return !ctx->ItemExists("**/##grc"); });
                ctx->ItemClick(pageTabPath(pageButtonOfMode(ViewMode::INTERACTION)).c_str());
            };

            "a newly loaded dashboard with a toolbar keeps its page, toolbar and charts right of the left band"_test = [&] {
                ctx->ItemClick(pageTabPath(pageButtonOfMode(ViewMode::OPEN_SAVE_DASHBOARD)).c_str());
                const Dashboard* previous         = app.dashboard.get();
                app.prepareForANewDashboardToLoad = true;
                app.loadDashboard("example://builtin-samples/UIControlledSines");
                test::waitUntil(ctx, "the new dashboard is shown", [&app, previous] { return app.dashboard.get() != previous && app.loadedDashboard == app.dashboard.get() && app.mainViewMode == ViewMode::INTERACTION; });
                test::waitUntil(ctx, "the toolbar is shown", [] { return activeWindowNamed("##Toolbar") != nullptr; });
                test::waitForStableCharts(ctx, *app.dashboard);

                const float leftBandRight = ctx->ItemInfo(pageTabPath(components::kPageButtons.front()).c_str()).RectFull.Max.x;
                expect(ge(windowLeft("##Toolbar"), leftBandRight)) << "the toolbar is right of the left band";
                expect(ge(windowLeft("##pageArea"), leftBandRight)) << "the page is right of the left band";
                for (const ImGuiWindow* chart : test::chartWindows(*app.dashboard)) {
                    expect(chart != nullptr && chart->Pos.x >= leftBandRight) << std::format("the chart '{}' is right of the left band", chart != nullptr ? chart->Name : "?");
                }
                capture(ctx);
            };

            closeLcarsApp(ctx);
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
