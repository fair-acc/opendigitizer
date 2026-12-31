#include "App.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>

#include <gnuradio-4.0/BlockRegistry.hpp>

#include <Dashboard.hpp>
#include <DashboardPage.hpp>
#include <common/LookAndFeel.hpp>
#include <components/YesNoPopup.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <concepts>
#include <format>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace gr::od;

CMRC_DECLARE(ui_test_assets);

using namespace boost;
using namespace boost::ut;

namespace {
using Mode = DashboardPage::Mode;
using test::RectsByChartName;

const std::string kChartDragArea = test::itemRefAtAnyDepth(gr::od::detail::kWindowDragButtonId);

struct TestState : test::TestDashboardRunner {
    std::unique_ptr<DashboardPage> page;
    Mode                           mode = Mode::Interaction;

    void onDashboardLoaded() override {
        mode = Mode::Interaction;
        page = std::make_unique<DashboardPage>();
        page->setDashboard(*dashboard);
        page->setRequestSetLayoutModeHandler([this](bool isLayout) {
            using enum charts::ChartMode;
            mode = isLayout ? Layout : Interaction;
        });
        page->setRequestViewOnlyModeHandler([this] { mode = Mode::View; });
    }
    void onDashboardAboutToBeUnloaded() override { page.reset(); }
};

TestState* gState = nullptr;

std::size_t numDistinct(const RectsByChartName& rects, std::invocable<const ImRect&> auto edgeOfRect) {
    std::set<float> edges;
    for (const auto& [chartName, rect] : rects) {
        edges.insert(edgeOfRect(rect));
    }
    return edges.size();
}
std::size_t numDistinctLeftEdges(const RectsByChartName& rects) {
    return numDistinct(rects, [](const ImRect& rect) { return rect.Min.x; });
}
std::size_t numDistinctTopEdges(const RectsByChartName& rects) {
    return numDistinct(rects, [](const ImRect& rect) { return rect.Min.y; });
}

void expectChartsDoNotOverlap(const RectsByChartName& rects, std::string_view layoutName) {
    for (auto first = rects.begin(); first != rects.end(); ++first) {
        for (auto second = std::next(first); second != rects.end(); ++second) {
            expect(!first->second.Overlaps(second->second)) << std::format("{} layout: '{}' at {} does not overlap '{}' at {}", layoutName, first->first, test::formatImRect(first->second), second->first, test::formatImRect(second->second));
        }
    }
}

std::set<std::string> chartBlockNames() {
    std::set<std::string> names;
    for (const Dashboard::UIWindow& uiWindow : gState->dashboard->uiWindows) {
        if (uiWindow.block) {
            names.emplace(uiWindow.block->uniqueName());
        }
    }
    return names;
}

void loadDashboardAndWaitForCharts(ImGuiTestContext* ctx) {
    gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_layout.grc", "layout mode");
    gState->waitForScheduler(ctx);
    test::waitForStableCharts(ctx, *gState->dashboard);
}

void enterLayoutMode(ImGuiTestContext* ctx) {
    ctx->ItemClick(test::itemRefAtAnyDepth(DashboardPage::kEnterLayoutModeButtonIcon).c_str());
    gState->waitUntil(ctx, "the page is in layout mode", [] { return gState->mode == Mode::Layout; });
    test::waitForStableCharts(ctx, *gState->dashboard);
}

void clickLayoutButton(ImGuiTestContext* ctx, const char* buttonIcon, DockingLayoutType layoutType) {
    ctx->ItemClick(test::itemRefAtAnyDepth(buttonIcon).c_str());
    gState->waitUntil(ctx, "the dashboard has the clicked layout", [layoutType] { return gState->dashboard->layoutType == layoutType; });
    test::waitForStableCharts(ctx, *gState->dashboard);
}

/// the unique name of the one chart block which is not in `namesBefore`, once its window is shown
std::string waitForNewChart(ImGuiTestContext* ctx, const std::set<std::string>& namesBefore) {
    std::string newChart;
    gState->waitUntil(ctx, "one more chart is shown", [&namesBefore, &newChart] {
        const std::set<std::string> names    = chartBlockNames();
        const auto                  newNames = std::ranges::find_if(names, [&namesBefore](const std::string& name) { return !namesBefore.contains(name); });
        if (names.size() != namesBefore.size() + 1UZ || newNames == names.end()) {
            return false;
        }
        newChart = *newNames;
        return test::chartRects(*gState->dashboard).size() == names.size();
    });
    return newChart;
}

void rightClickChart(ImGuiTestContext* ctx, std::string_view blockUniqueName) {
    const Dashboard::UIWindow* uiWindow = gState->dashboard->findUIWindowByName(blockUniqueName);
    if (uiWindow == nullptr) {
        expect(false) << fatal << blockUniqueName << " has a window";
        std::unreachable();
    }
    ctx->MouseMoveToPos(test::chartRects(*gState->dashboard).at(uiWindow->window->name).GetCenter());
    ctx->MouseClick(ImGuiMouseButton_Right);
}
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    static void drawPage(ImGuiTestContext*) {
        ImGui::SetNextWindowPos(ImVec2{});
        ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
        imw::Window window("Host", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
        if (gState->page) {
            gState->page->draw(gState->mode);
        }
    }

    void registerTests() override {
        ImGuiTest* layoutTest = IM_REGISTER_TEST(engine(), "dashboard_layout_mode", "layout buttons");
        layoutTest->GuiFunc   = &drawPage;
        layoutTest->TestFunc  = [](ImGuiTestContext* ctx) {
            loadDashboardAndWaitForCharts(ctx);

            "drag area handles are only present in layout mode"_test = [ctx] {
                expect(!ctx->ItemExists(kChartDragArea.c_str())) << "no drag areas while interacting with the charts";
                enterLayoutMode(ctx);
                expect(ctx->ItemExists(kChartDragArea.c_str()));
                captureScreenshot(*ctx, "//Host");

                ctx->ItemClick(test::itemRefAtAnyDepth(DashboardPage::kFinishLayoutModeButtonIcon).c_str());
                gState->waitUntil(ctx, "the page has left layout mode", [] { return gState->mode == Mode::Interaction; });
                gState->waitUntil(ctx, "the drag areas are gone", [ctx] { return !ctx->ItemExists(kChartDragArea.c_str()); });
            };

            "each layout button arranges every chart in its layout, and Free brings the previous free layout back"_test = [ctx] {
                using enum DockingLayoutType;
                enterLayoutMode(ctx);
                const std::size_t      numCharts  = gState->dashboard->uiWindows.size();
                const RectsByChartName freeLayout = test::chartRects(*gState->dashboard);
                expect(eq(freeLayout.size(), numCharts)) << fatal;

                clickLayoutButton(ctx, DashboardPage::kRowLayoutButtonIcon, Row);
                const RectsByChartName row = test::chartRects(*gState->dashboard);
                expect(eq(numDistinctTopEdges(row), 1UZ)) << "a row has one top edge";
                expect(eq(numDistinctLeftEdges(row), numCharts)) << "a row has its charts beside each other";
                expectChartsDoNotOverlap(row, "row");

                clickLayoutButton(ctx, DashboardPage::kColumnLayoutButtonIcon, Column);
                const RectsByChartName column = test::chartRects(*gState->dashboard);
                expect(eq(numDistinctLeftEdges(column), 1UZ)) << "a column has one left edge";
                expect(eq(numDistinctTopEdges(column), numCharts)) << "a column has its charts below each other";
                expectChartsDoNotOverlap(column, "column");

                clickLayoutButton(ctx, DashboardPage::kGridLayoutButtonIcon, Grid);
                const RectsByChartName grid = test::chartRects(*gState->dashboard);
                expect(gt(numDistinctLeftEdges(grid), 1UZ)) << "a grid has several columns";
                expect(gt(numDistinctTopEdges(grid), 1UZ)) << "a grid has several rows";
                expectChartsDoNotOverlap(grid, "grid");

                clickLayoutButton(ctx, DashboardPage::kFreeLayoutButtonIcon, Free);
                const RectsByChartName restored = test::chartRects(*gState->dashboard);
                test::expectChartsAreBackInPlace(freeLayout, restored);
            };
        };

        ImGuiTest* dragTest = IM_REGISTER_TEST(engine(), "dashboard_layout_mode", "dragging a chart");
        dragTest->GuiFunc   = &drawPage;
        dragTest->TestFunc  = [](ImGuiTestContext* ctx) {
            loadDashboardAndWaitForCharts(ctx);

            "a chart dragged in layout mode is undocked, follows the pointer and is docked again by the next layout"_test = [ctx] {
                enterLayoutMode(ctx);
                const RectsByChartName chartRects    = test::chartRects(*gState->dashboard);
                const auto             largestChart  = std::ranges::max_element(chartRects, {}, [](const auto& entry) { return entry.second.GetArea(); });
                const auto             draggedChart  = std::ranges::find_if(chartRects, [&largestChart](const auto& entry) { return entry.first != largestChart->first; });
                const ImGuiWindow*     draggedWindow = ImGui::FindWindowByName(draggedChart->first.c_str());
                if (draggedWindow == nullptr) {
                    expect(false) << fatal << draggedChart->first << " has a window";
                    std::unreachable(); // for static analysis
                }
                expect(draggedWindow->DockIsActive) << "charts start docked";

                // a quarter into the largest chart: away from the targets in its center, which would dock the chart there
                const ImVec2 releasePosition = largestChart->second.Min + largestChart->second.GetSize() * .25f;
                ctx->MouseMoveToPos(draggedChart->second.GetCenter());
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(releasePosition - ImVec2{20.f, 10.f});
                gState->waitUntil(ctx, "the dragged chart is undocked", [draggedWindow] { return !draggedWindow->DockIsActive; });

                const ImVec2 windowBefore  = draggedWindow->Pos;
                const ImVec2 pointerBefore = ImGui::GetIO().MousePos;
                ctx->MouseMoveToPos(releasePosition);
                const ImVec2 windowMovement  = draggedWindow->Pos - windowBefore;
                const ImVec2 pointerMovement = ImGui::GetIO().MousePos - pointerBefore;
                expect(approx(windowMovement.x, pointerMovement.x, 1.f) && approx(windowMovement.y, pointerMovement.y, 1.f)) << "the chart follows the pointer";

                ctx->MouseUp(ImGuiMouseButton_Left);
                test::waitForStableCharts(ctx, *gState->dashboard);
                expect(!draggedWindow->DockIsActive) << "the chart floats where it was released";
                captureScreenshot(*ctx, "//Host");

                clickLayoutButton(ctx, DashboardPage::kGridLayoutButtonIcon, DockingLayoutType::Grid);
                expectChartsDoNotOverlap(test::chartRects(*gState->dashboard), "grid");
                expect(draggedWindow->DockIsActive) << "the grid takes the floating chart back in";
            };
        };

        ImGuiTest* chartTest = IM_REGISTER_TEST(engine(), "dashboard_layout_mode", "adding and removing charts");
        chartTest->GuiFunc   = &drawPage;
        chartTest->TestFunc  = [](ImGuiTestContext* ctx) {
            loadDashboardAndWaitForCharts(ctx);

            "Duplicate adds a chart of the same signals, and Remove takes only that chart away"_test = [ctx] {
                enterLayoutMode(ctx);
                clickLayoutButton(ctx, DashboardPage::kGridLayoutButtonIcon, DockingLayoutType::Grid); // docks the copy too, which the free layout does not know
                const std::set<std::string>    chartsBefore = chartBlockNames();
                const Dashboard::UIWindow&     original     = gState->dashboard->uiWindows.front();
                const std::string              originalName(original.block->uniqueName());
                const std::string              originalType(original.block->typeName());
                const std::vector<std::string> originalSinks = grc_compat::getBlockSinkNames(original.block.get());
                expect(!originalSinks.empty()) << fatal << "the chart shows a signal";

                rightClickChart(ctx, originalName);
                clickItemInFrontmostPopup(ctx, test::itemRefAtAnyDepth(charts::detail::kDuplicateChartMenuItemLabel).c_str());
                const std::string copyName = waitForNewChart(ctx, chartsBefore);
                test::waitForStableCharts(ctx, *gState->dashboard);

                const Dashboard::UIWindow* copy = gState->dashboard->findUIWindowByName(copyName);
                if (copy == nullptr) {
                    expect(false) << fatal << "the copy has a window";
                    std::unreachable();
                }
                expect(copy->block->typeName() == originalType);
                expect(grc_compat::getBlockSinkNames(copy->block.get()) == originalSinks) << "the copy shows the same signals";

                rightClickChart(ctx, copyName);
                clickItemInFrontmostPopup(ctx, test::itemRefAtAnyDepth(charts::detail::kRemoveChartMenuItemLabel).c_str());
                gState->waitUntil(ctx, "the copy is no longer in the dashboard nor in the graph", [&copyName] { //
                    return !chartBlockNames().contains(copyName) && gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(copyName).block == nullptr;
                });
                expect(chartBlockNames() == chartsBefore) << "the other charts are kept";
            };

            "the New Chart popup adds a chart of the clicked type"_test = [ctx] {
                constexpr const char*       kChartType   = "opendigitizer::charts::YYChart";
                const std::set<std::string> chartsBefore = chartBlockNames();
                ctx->ItemClick(test::itemRefAtAnyDepth(DashboardPage::kNewChartButtonIcon).c_str());
                clickItemInFrontmostPopup(ctx, kChartType);
                const Dashboard::UIWindow* newChart = gState->dashboard->findUIWindowByName(waitForNewChart(ctx, chartsBefore));
                if (newChart == nullptr) {
                    expect(false) << fatal << "the new chart has a window";
                    std::unreachable();
                }
                expect(registeredId(newChart->block->typeName()) == kChartType) << newChart->block->typeName();
                expect(!gState->dashboard->pendingCharts.contains(newChart->window->name)) << "the new chart is no longer awaited";
            };

            "a new chart shows a signal only if that signal was dropped onto the button this time"_test = [ctx] {
                constexpr const char* kChartType      = "opendigitizer::charts::XYChart";
                constexpr const char* kDroppedSignal  = "PlotSink1";
                const std::string     newChartButton  = test::itemRefAtAnyDepth(DashboardPage::kNewChartButtonIcon);
                const auto            sinksOfNewChart = [ctx](const std::set<std::string>& chartsBefore) {
                    clickItemInFrontmostPopup(ctx, kChartType);
                    const Dashboard::UIWindow* newChart = gState->dashboard->findUIWindowByName(waitForNewChart(ctx, chartsBefore));
                    return newChart == nullptr ? std::vector<std::string>{} : grc_compat::getBlockSinkNames(newChart->block.get());
                };
                gState->mode = Mode::Interaction; // shows the signal legend
                gState->waitUntil(ctx, "the signal legend is shown", [ctx] { return ctx->ItemExists(test::itemRefAtAnyDepth(kDroppedSignal).c_str()); });

                std::set<std::string> chartsBefore = chartBlockNames();
                ctx->MouseMove(test::itemRefAtAnyDepth(kDroppedSignal).c_str());
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(ctx->ItemInfo(newChartButton.c_str()).RectFull.GetCenter());
                ctx->MouseUp(ImGuiMouseButton_Left);
                expect(sinksOfNewChart(chartsBefore) == std::vector<std::string>{kDroppedSignal}) << "the dropped signal is shown";

                chartsBefore = chartBlockNames();
                ctx->ItemClick(newChartButton.c_str());
                expect(sinksOfNewChart(chartsBefore).empty()) << "no signal was dropped for the second chart";
            };
        };

        ImGuiTest* lockTest = IM_REGISTER_TEST(engine(), "dashboard_layout_mode", "locking the dashboard");
        lockTest->GuiFunc   = &drawPage;
        lockTest->TestFunc  = [](ImGuiTestContext* ctx) {
            loadDashboardAndWaitForCharts(ctx);

            "the dashboard is locked only once the popup is confirmed, and then has no editing buttons"_test = [ctx] {
                const auto isPopupClosed = [] { return frontmostPopupWindow() == nullptr; };

                ctx->ItemClick(test::itemRefAtAnyDepth(DashboardPage::kLockButtonIcon).c_str());
                clickItemInFrontmostPopup(ctx, test::itemRefAtAnyDepth(components::YesNoPopupOptions{}.noText).c_str());
                gState->waitUntil(ctx, "the popup is closed", isPopupClosed);
                expect(gState->mode == Mode::Interaction) << "Cancel does not lock the dashboard";

                ctx->ItemClick(test::itemRefAtAnyDepth(DashboardPage::kLockButtonIcon).c_str());
                clickItemInFrontmostPopup(ctx, test::itemRefAtAnyDepth(DashboardPage::kConfirmLockButtonLabel).c_str());
                gState->waitUntil(ctx, "the dashboard is locked", [] { return gState->mode == Mode::View; });
                gState->waitUntil(ctx, "the popup is closed", isPopupClosed);
                for (const char* buttonIcon : {DashboardPage::kEnterLayoutModeButtonIcon, DashboardPage::kLockButtonIcon}) {
                    expect(!ctx->ItemExists(test::itemRefAtAnyDepth(buttonIcon).c_str())) << buttonIcon;
                }
                expect(!ctx->ItemExists(test::itemRefAtAnyDepth(DashboardPage::kNewChartButtonIcon).c_str())) << "no charts can be added";
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "dashboard_layout_mode";
    TestApp app(options);
    app.initImGui();

    LookAndFeel::mutableInstance().autoHideDelaySeconds = std::numeric_limits<float>::infinity(); // the bar's buttons stay in place

    TestState state;
    gState = std::addressof(state);
    registerAppBlocks(gr::globalBlockRegistry());

    const bool result = app.runTests();
    state.unloadDashboard();
    gState = nullptr;
    return result ? 0 : 1;
}
