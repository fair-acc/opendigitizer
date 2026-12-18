#include "App.hpp"
#include "DashboardBlocks.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>

#include <components/AppHeader.hpp>
#include <components/Block.hpp>
#include <components/FramedPopup.hpp>
#include <components/LcarsOutline.hpp>
#include <components/StyledWidgets.hpp>
#include <components/ThemeLayout.hpp>
#include <layout/SvgLayout.hpp>
#include <stdex/tolower.hpp>

#include <cmrc/cmrc.hpp>

#include <gnuradio-4.0/meta/utils.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <expected>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

// ---- framed popups and outlined graph previews ----

namespace {

constexpr const char* kTestPopupWindow             = "LCARS popup test";
constexpr const char* kTestPopup                   = "lcarsTestPopup";
constexpr const char* kTestPopupText               = "inside the frame";
constexpr const char* kTestPopupSelectable         = "selectable";
constexpr const char* kTestSubmenuItem             = "inside the submenu";
constexpr int         kScrollingTestPopupLineCount = 100;
constexpr const char* kTestColorEdit               = "testColor";

struct FramedPopupTestState {
    bool    openTestPopup    = false;
    bool    testPopupScrolls = false; // its contents are taller than the popup may be
    ImRect  testPopupWindow;          // the popup's own window, around the frame and the child window of its contents
    ImRect  testPopupText;
    ImRect  testPopupScrollbar; // empty without a scrollbar
    ImVec2  testSubmenuItemCenter{};
    ImVec2  testSelectableCenter{};      // the items are clicked where they are, as test references would name the IDs of the window holding them
    ImVec2  testSubmenuMenuItemCenter{}; // inside the submenu
    ImGuiID testPopupWindowId       = 0;
    ImGuiID testPopupProbeId        = 0; // GetID() inside the popup's contents
    float   topmostPopupWidth       = 0.f;
    bool    isTopmostPopupWidthKept = false; // the topmost popup is as wide as at the frame before
};

FramedPopupTestState* gFramedPopupState = nullptr;

std::array<float, 3UZ> gTestColor{1.f, .6f, .2f};

void drawTestPopup() {
    FramedPopupTestState& state = *gFramedPopupState;
    ImGui::SetNextWindowPos(ImVec2{kScreenSize.x * .5f, kScreenSize.y * .5f});
    imw::Window window(kTestPopupWindow, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoBackground);
    if (std::exchange(state.openTestPopup, false)) {
        ImGui::OpenPopup(kTestPopup);
    }
    std::ignore = colorEdit3(kTestColorEdit, gTestColor.data(), ImGuiColorEditFlags_NoInputs);
    if (state.testPopupScrolls) {
        ImGui::SetNextWindowSizeConstraints(ImVec2{}, ImVec2{FLT_MAX, kScreenSize.y * .3f});
    }
    if (auto popup = Popup(kTestPopup, PopupOptions{.flags = PopupFlags::None})) {
        ImGui::TextUnformatted(kTestPopupText);
        state.testPopupText             = ImRect{ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};
        const ImVec2 submenuItemTopLeft = ImGui::GetCursorScreenPos();
        if (auto submenu = Menu("submenu")) {
            ImGui::MenuItem(kTestSubmenuItem);
            state.testSubmenuMenuItemCenter = (ImGui::GetItemRectMin() + ImGui::GetItemRectMax()) * .5f;
        }
        state.testSubmenuItemCenter = submenuItemTopLeft + ImVec2{ImGui::GetFontSize(), .5f * ImGui::GetTextLineHeight()};
        if (!state.testPopupScrolls) {
            ImGui::Button("wide", ImVec2{-FLT_MIN, 0.f});
            ImGui::Selectable(kTestPopupSelectable);
            state.testSelectableCenter = (ImGui::GetItemRectMin() + ImGui::GetItemRectMax()) * .5f;
        }
        for (int line = 0; state.testPopupScrolls && line < kScrollingTestPopupLineCount; ++line) {
            ImGui::Text("line %d", line);
        }
        ImGuiWindow* contents    = ImGui::GetCurrentWindow();
        state.testPopupWindow    = contents->RootWindow->Rect();
        state.testPopupWindowId  = contents->RootWindow->ID;
        state.testPopupProbeId   = ImGui::GetID("probe");
        state.testPopupScrollbar = contents->ScrollbarY ? ImGui::GetWindowScrollbarRect(contents, ImGuiAxis_Y) : ImRect{};
    }
}

[[nodiscard]] bool isTopmostPopupShown() {
    const ImGuiWindow* popup = test::ImGuiTestApp::frontmostPopupWindow();
    return popup != nullptr && !popup->Hidden;
}

/// a popup which widens every frame never keeps its width
void observeTopmostPopupWidth() {
    FramedPopupTestState& state   = *gFramedPopupState;
    const ImGuiWindow*    popup   = test::ImGuiTestApp::frontmostPopupWindow();
    const float           width   = popup != nullptr ? popup->Size.x : 0.f;
    state.isTopmostPopupWidthKept = width > 0.f && width == std::exchange(state.topmostPopupWidth, width);
}

/// where the theme's popup frame places the contents of a popup whose window is `popupWindow`
[[nodiscard]] ImRect rectOfFramedPopupContents(const ImRect& popupWindow) {
    const layout::SvgLayout* frame = popupFrameLayoutOfTheme();
    expect(frame != nullptr) << fatal << "the theme frames popups";
    const layout::NodeRegionRects placed = layout::resolveLayout(*frame, layout::resolveDisplayedNodes(*frame, {}).isDisplayed, popupWindow, {});
    return components::rectOfWidgetInPlacedLayout(*frame, placed, "popupContents").value_or(ImRect{});
}

/// whether a child window of `popup` lies where the frame places the contents
[[nodiscard]] bool isPopupContentsWindowInsideItsFrame(const ImGuiWindow* popup) {
    if (popup == nullptr) {
        return false;
    }
    const ImRect contents = rectOfFramedPopupContents(popup->Rect());
    return contents.GetArea() > 0.f && std::ranges::any_of(ImGui::GetCurrentContext()->Windows, [popup, &contents](const ImGuiWindow* window) { return window->ParentWindow == popup && window->Active && contents.Contains(window->Rect()); });
}

void closeTopmostPopupByClickingOutsideIt(ImGuiTestContext* ctx) {
    ctx->MouseMoveToPos(ImVec2{kScreenSize.x * .5f, 1.f}); // the top band, outside the popup
    ctx->MouseClick(ImGuiMouseButton_Left);
    test::waitUntil(ctx, "the popup is closed", [] { return ImGui::GetCurrentContext()->OpenPopupStack.empty(); });
}

void registerFramedPopupTest(ImGuiTestEngine* engine) {
    ImGuiTest* t = IM_REGISTER_TEST(engine, "lcars_theme", "the LCARS theme frames popups");
    t->GuiFunc   = [](ImGuiTestContext*) {
        drawLcarsApp();
        if (gState->app) {
            drawTestPopup();
            observeTopmostPopupWidth();
        }
    };
    t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
        FramedPopupTestState popupState;
        gFramedPopupState = std::addressof(popupState);
        App& app          = startAppInLcarsTheme(ctx);

        "the traffic lights open the log popup in the frame"_test = [&] {
            ctx->ItemClick("**/##errorDot");
            test::waitUntil(ctx, "the log popup is open", [&app] { return app.statusBarView._logOpen; });
            expect(isPopupContentsWindowInsideItsFrame(test::ImGuiTestApp::frontmostPopupWindow())) << "the log popup's contents are in a window inside its frame";
            capture(ctx);
            closeTopmostPopupByClickingOutsideIt(ctx);
        };

        "a popup draws its contents inside its frame"_test = [&] {
            popupState.openTestPopup = true;
            test::waitUntil(ctx, "the test popup is shown, sized to its contents", [&popupState] { return isTopmostPopupShown() && popupState.testPopupWindow.GetArea() > 0.f; });
            expect(rectOfFramedPopupContents(popupState.testPopupWindow).Contains(popupState.testPopupText)) << "the text lies where the frame places the contents";
            expect(eq(popupState.testPopupProbeId, ImHashStr("probe", 0, popupState.testPopupWindowId))) << "the contents have the IDs they would have in a popup without a frame";
            test::waitUntil(ctx, "contents as wide as the popup's contents region leave the popup's width as it is", [&popupState] { return popupState.isTopmostPopupWidthKept; });
            capture(ctx);
            closeTopmostPopupByClickingOutsideIt(ctx);
        };

        "a submenu draws its contents inside its frame, as wide as they are"_test = [&] {
            popupState.openTestPopup = true;
            test::waitUntil(ctx, "the test popup is shown", [&popupState] { return isTopmostPopupShown() && popupState.testPopupWindow.GetArea() > 0.f; });
            ctx->MouseMoveToPos(popupState.testSubmenuItemCenter);
            test::waitUntil(ctx, "the submenu is shown", [] { return ImGui::GetCurrentContext()->OpenPopupStack.size() == 2UZ && isTopmostPopupShown(); });
            expect(isPopupContentsWindowInsideItsFrame(test::ImGuiTestApp::frontmostPopupWindow())) << "the submenu's contents are in a window inside its frame";
            test::waitUntil(ctx, "the submenu keeps its width", [&popupState] { return popupState.isTopmostPopupWidthKept; });
            const float widestPopup = ImGui::GetMainViewport()->WorkSize.x - 2.f * ImGui::GetStyle().DisplaySafeAreaPadding.x;
            expect(lt(popupState.topmostPopupWidth, widestPopup)) << "the submenu is as wide as its contents";
            closeTopmostPopupByClickingOutsideIt(ctx);
        };

        "a selectable in a popup and a menu item in a submenu close the popups"_test = [&] {
            popupState.openTestPopup = true;
            test::waitUntil(ctx, "the test popup is shown", [&popupState] { return isTopmostPopupShown() && popupState.testPopupWindow.GetArea() > 0.f; });
            ctx->MouseMoveToPos(popupState.testSelectableCenter);
            ctx->MouseClick(ImGuiMouseButton_Left);
            test::waitUntil(ctx, "the selectable closed the popup", [] { return ImGui::GetCurrentContext()->OpenPopupStack.empty(); });

            popupState.openTestPopup = true;
            test::waitUntil(ctx, "the test popup is shown", [&popupState] { return isTopmostPopupShown() && popupState.testPopupWindow.GetArea() > 0.f; });
            ctx->MouseMoveToPos(popupState.testSubmenuItemCenter);
            test::waitUntil(ctx, "the submenu is shown", [] { return ImGui::GetCurrentContext()->OpenPopupStack.size() == 2UZ && isTopmostPopupShown(); });
            ctx->MouseMoveToPos(popupState.testSubmenuMenuItemCenter);
            ctx->MouseClick(ImGuiMouseButton_Left);
            test::waitUntil(ctx, "the menu item closed the popups", [] { return ImGui::GetCurrentContext()->OpenPopupStack.empty(); });
        };

        "a popup's scrollbar lies inside its frame"_test = [&] {
            popupState.testPopupScrolls = true;
            popupState.openTestPopup    = true;
            const ImRect& scrollbar     = popupState.testPopupScrollbar;
            // the popup widens by the scrollbar a frame after its contents
            test::waitUntil(ctx, "the test popup is shown with a scrollbar where the frame places the contents", [&scrollbar, &popupState] { return isTopmostPopupShown() && scrollbar.GetArea() > 0.f && rectOfFramedPopupContents(popupState.testPopupWindow).Contains(scrollbar); });
            capture(ctx);
            closeTopmostPopupByClickingOutsideIt(ctx);
            popupState.testPopupScrolls = false;
        };

        "a color editor's picker opens in a framed popup"_test = [&] {
            ctx->SetRef(std::format("//{}", kTestPopupWindow).c_str());
            ctx->ItemClick(std::format("{}/##ColorButton", kTestColorEdit).c_str());
            test::waitUntil(ctx, "the picker is shown", [] { return isTopmostPopupShown(); });
            expect(isPopupContentsWindowInsideItsFrame(test::ImGuiTestApp::frontmostPopupWindow())) << "the picker is in a window inside the popup's frame";
            ctx->SetRef("//Main Window");
            capture(ctx);
            closeTopmostPopupByClickingOutsideIt(ctx);
        };

        "the New Chart popup keeps its width"_test = [&] {
            ctx->ItemClick(std::format("**/{}", DashboardPage::kNewChartButtonIcon).c_str());
            test::waitUntil(ctx, "the New Chart popup is shown", [] { return isTopmostPopupShown(); });
            test::waitUntil(ctx, "the Cancel button leaves the popup's width as it is", [&popupState] { return popupState.isTopmostPopupWidthKept; });
            capture(ctx);
            ctx->ItemClick("**/Cancel");
            test::waitUntil(ctx, "the New Chart popup is closed", [] { return ImGui::GetCurrentContext()->OpenPopupStack.empty(); });
        };

        closeLcarsApp(ctx);
        gFramedPopupState = nullptr;
    };
}

} // namespace

// ---- outlined nodes ----

namespace {

/// a block of the editor's graph whose node is drawn, with a name which needs no change to be the node's title
[[nodiscard]] UiGraphBlock* findDrawnBlockWithPlainName(FlowgraphEditor& editor) {
    UiGraphBlock* root = editor.rootBlock();
    if (root == nullptr) {
        return nullptr;
    }
    editor.makeCurrent();
    for (auto& child : root->childBlocks) {
        if (!child->isHidden() && !child->blockName.contains("::") && ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(child.get())).x > 0.f) {
            return child.get();
        }
    }
    return nullptr;
}

/// in the node editor's canvas coordinates, in which the items inside the editor lie too
[[nodiscard]] ImRect measureNodeInCanvas(FlowgraphEditor& editor, const UiGraphBlock& block) {
    editor.makeCurrent();
    const ax::NodeEditor::NodeId nodeId(std::addressof(block));
    const ImVec2                 position = ax::NodeEditor::GetNodePosition(nodeId);
    return ImRect{position, position + ax::NodeEditor::GetNodeSize(nodeId)};
}

void registerOutlinedNodeTest(ImGuiTestEngine* engine) {
    ImGuiTest* t = IM_REGISTER_TEST(engine, "lcars_theme", "the LCARS theme draws nodes inside an outline, with the menu button inside it");
    t->GuiFunc   = [](ImGuiTestContext*) { drawLcarsApp(); };
    t->TestFunc  = [](ImGuiTestContext* ctx) {
        App& app = startAppInLcarsTheme(ctx);

        "the regions of a column between gaps never touch a gap or its margin, whatever the order of the gaps"_test = [] {
            constexpr float               kMargin = 6.f;
            const ImRect                  column{ImVec2{0.f, 0.f}, ImVec2{16.f, 300.f}};
            const std::array<ImRect, 3UZ> gaps{ImRect{ImVec2{0.f, 160.f}, ImVec2{16.f, 176.f}}, ImRect{ImVec2{0.f, 100.f}, ImVec2{16.f, 116.f}}, ImRect{ImVec2{0.f, 110.f}, ImVec2{16.f, 126.f}}}; // unsorted, the last two overlapping
            const std::vector<ImRect>     regions = lcars::regionsOfColumnBetweenGaps(column, gaps, kMargin);
            expect(eq(regions.size(), 3UZ)) << "a region above, between and below the gaps";
            for (const ImRect& region : regions) {
                expect(column.Contains(region)) << "the regions lie in the column";
                for (const ImRect& gap : gaps) {
                    const ImRect gapWithMargin{gap.Min - ImVec2{0.f, kMargin}, gap.Max + ImVec2{0.f, kMargin}};
                    expect(!region.Overlaps(gapWithMargin)) << "a segment of the side does not reach over a port";
                }
            }
        };

        "the menu button of a node is inside its outline"_test = [&] {
            app.mainViewMode = ViewMode::FLOWGRAPH;
            test::waitUntil(ctx, "the flowgraph editor exists", [&app] { return app.flowgraphPage.editorCount() > 0UZ; });
            FlowgraphEditor& editor = app.flowgraphPage.currentEditor();
            UiGraphBlock*    block  = nullptr;
            test::waitUntil(ctx, "a node is drawn", [&editor, &block] {
                block = findDrawnBlockWithPlainName(editor);
                return block != nullptr;
            });
            const auto&  flowgraph = LookAndFeel::instance().flowgraph;
            const ImRect node      = measureNodeInCanvas(editor, *block);
            const ImRect button    = ctx->ItemInfo(std::format("**/{}.menuButton", block->blockName).c_str()).RectFull;
            expect(ge(button.Min.x, node.Min.x + flowgraph.nodeOutlineSideBand)) << "the button is right of the left band";
            expect(le(button.Max.x, node.Max.x - flowgraph.nodeOutlineSideBand)) << "the button is left of the right band";
            expect(ge(button.Min.y, node.Min.y + flowgraph.nodeOutlineEdgeBand)) << "the button is below the top band";
            expect(le(button.Max.y, node.Max.y - flowgraph.nodeOutlineEdgeBand)) << "the button is above the bottom band";
            expect(le(button.Min.y, node.Min.y + flowgraph.nodeOutlineEdgeBand + flowgraph.nodeOutlineInnerPadding)) << "the button is at the top of the contents, which begin right below the top band";
            capture(ctx);
            app.mainViewMode = ViewMode::INTERACTION;
        };

        closeLcarsApp(ctx);
    };
}

void registerGraphPreviewOutlineTest(ImGuiTestEngine* engine) {
    ImGuiTest* t = IM_REGISTER_TEST(engine, "lcars_theme", "the LCARS theme outlines graph previews");
    t->GuiFunc   = [](ImGuiTestContext*) { drawLcarsApp(); };
    t->TestFunc  = [](ImGuiTestContext* ctx) {
        App& app = startAppInLcarsTheme(ctx);

        "an outline's curved corners round their inner corner along the quarter circle of the inner rounding"_test = [] {
            const lcars::Outline outline{
                 .outer             = ImRect{ImVec2{}, ImVec2{200.f, 100.f}},
                 .sideBandThickness = 30.f,
                 .edgeBandThickness = 10.f,
                 .outerRounding     = 20.f,
                 .innerRounding     = 5.f,
            };
            ImDrawList drawList(ImGui::GetDrawListSharedData());
            drawList._ResetForNewFrame();
            drawList.PushClipRectFullScreen();
            drawList.Flags &= ~ImDrawListFlags_AntiAliasedFill; // only the vertices of the shapes, without their anti-aliased edges
            const std::array segments{lcars::Segment{.region = outline.outer, .color = IM_COL32_WHITE}};
            lcars::drawOutline(&drawList, outline, segments);

            const ImRect inside = outline.inner();
            for (const ImVec2 innerCorner : {inside.Min, inside.GetTR(), inside.Max, inside.GetBL()}) {
                const ImVec2 inward{innerCorner.x == inside.Min.x ? 1.f : -1.f, innerCorner.y == inside.Min.y ? 1.f : -1.f};
                const ImVec2 center = innerCorner + inward * outline.innerRounding;
                const ImRect roundedSquare{ImMin(innerCorner, center), ImMax(innerCorner, center)};
                const auto   isInRoundedSquare = [&roundedSquare](const ImDrawVert& vertex) { return roundedSquare.Contains(vertex.pos); };
                const auto   isOnTheCircle     = [&center, &outline](const ImDrawVert& vertex) { return std::abs(std::sqrt(ImLengthSqr(vertex.pos - center)) - outline.innerRounding) < .01f; };
                expect(std::ranges::count_if(drawList.VtxBuffer, isInRoundedSquare) > 2) << std::format("the inner corner at {} {} is rounded", innerCorner.x, innerCorner.y);
                expect(std::ranges::all_of(drawList.VtxBuffer, [&isInRoundedSquare, &isOnTheCircle](const ImDrawVert& vertex) { return !isInRoundedSquare(vertex) || isOnTheCircle(vertex); })) << std::format("the inner corner at {} {} follows the circle", innerCorner.x, innerCorner.y);
            }
        };

        "three segments follow each other along an axis, the middle one centered and a fraction of the length long"_test = [] {
            constexpr float kMiddleFraction = .2f;
            constexpr float kGap            = 4.f;
            const ImRect    outer{ImVec2{10.f, 20.f}, ImVec2{110.f, 520.f}};
            const auto [first, middle, last] = lcars::regionsOfThreeSegmentsAlongAxis(outer, ImGuiAxis_Y, kMiddleFraction, kGap);
            expect(eq(first.Min.y, outer.Min.y) && eq(last.Max.y, outer.Max.y)) << "the segments span the whole length";
            expect(eq(first.Min.x, outer.Min.x) && eq(first.Max.x, outer.Max.x)) << "the segments span the whole width";
            expect(ge(middle.Min.y - first.Max.y, kGap - 1.f) && ge(last.Min.y - middle.Max.y, kGap - 1.f)) << "the segments are a gap apart, give or take the rounding to whole pixels";
            expect(lt(std::abs(middle.GetCenter().y - outer.GetCenter().y), 1.f)) << "the middle segment is centered";
            expect(lt(std::abs(middle.GetHeight() + kGap - kMiddleFraction * outer.GetHeight()), 2.f)) << "the middle segment is a fraction of the length long, less the gaps beside it";
        };

        "a graph preview in the dock lies inside its outline"_test = [&] {
            GraphPreviewStyle& graphPreviewStyle   = LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle;
            gr::on_scope_exit  restorePreviewStyle = [&graphPreviewStyle, previous = std::exchange(graphPreviewStyle, GraphPreviewStyle::BottomDock)] { graphPreviewStyle = previous; };
            app.mainViewMode                       = ViewMode::FLOWGRAPH;
            test::waitUntil(ctx, "the flowgraph editor exists", [&app] { return app.flowgraphPage.editorCount() > 0UZ; });
            FlowgraphEditor& editor = app.flowgraphPage.currentEditor();
            editor.selectBlock(waitForBlockNamedWithKnownSettings(ctx, editor, "sineSum"));
            test::waitUntil(ctx, "the dock shows the block's preview", [&editor] { return editor.showsGraphPreviewDock(); });
            capture(ctx);
            editor._editPaneContext.closeTime = std::chrono::system_clock::now();
            app.mainViewMode                  = ViewMode::INTERACTION;
        };

        closeLcarsApp(ctx);
    };
}

} // namespace

struct TestApp : test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        registerFramedPopupTest(engine());
        registerGraphPreviewOutlineTest(engine());
        registerOutlinedNodeTest(engine());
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
