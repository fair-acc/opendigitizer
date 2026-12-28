#include "ImGuiTestApp.hpp"
#include "ThemeTestSupport.hpp"

#include <boost/ut.hpp>

#include <LogHistory.hpp>
#include <StatusBarView.hpp>
#include <ToolbarView.hpp>
#include <common/AppState.hpp>
#include <common/LookAndFeel.hpp>
#include <components/AppHeader.hpp>
#include <components/PopupMenu.hpp>
#include <components/ThemeLayout.hpp>
#include <layout/SvgLayout.hpp>

#include <cmrc/cmrc.hpp>

#include <gnuradio-4.0/meta/utils.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

CMRC_DECLARE(ui_assets);
CMRC_DECLARE(ui_test_assets);

using namespace gr::od;

using namespace boost;
using namespace boost::ut;

namespace {
using components::AppHeader;
using CapturedPixels = test::ImGuiTestApp::CapturedPixels;

constexpr std::array kPhoneScreenSizes{
    ImVec2{320.f, 568.f},
    ImVec2{360.f, 640.f},
    ImVec2{375.f, 667.f},
    ImVec2{390.f, 844.f},
    ImVec2{412.f, 915.f},
    ImVec2{430.f, 932.f},
    ImVec2{568.f, 320.f},
    ImVec2{844.f, 390.f},
};
constexpr float kWidthSweepStep      = 10.f;
constexpr float kNarrowestSweptWidth = 300.f;
constexpr float kRoundingTolerance   = 1.f; // the app layout rounds the edges of a rect to whole pixels

struct TestState {
    AppHeader                                  header;
    ToolbarView                                toolbar;
    StatusBarView                              statusBar;
    std::string                                title = "Pulsed power converter acquisition overview";
    std::optional<components::AppHeaderResult> firstClickResult;
    const layout::SvgLayout*                   appLayout = nullptr;
    bool                                       editable  = true;
    ImRect                                     lastFramePageRegion;
};

[[nodiscard]] bool isSomethingClicked(const components::AppHeaderResult& result) {
    const components::DeveloperMenuResult& developerMenu = result.developerMenu;
    return result.pickedMode || developerMenu.themeMode || developerMenu.openThemes || developerMenu.windowMode || developerMenu.prototypeMode || developerMenu.touchDiagnostics || developerMenu.stop;
}

TestState* gState = nullptr;

constexpr const char* kMainMenuWindow      = "MenuPopup_1";
constexpr const char* kDeveloperMenuWindow = "MenuPopup_2";

ImRect screenRect() { return ImRect(ImVec2{}, ImGui::GetMainViewport()->Size); }

struct NamedRect {
    std::string name;
    ImRect      rect;
};

/// @returns the screen rects of all header items that are drawn with a nonzero area
std::vector<NamedRect> findAllDrawnHeaderItemRects(ImGuiTestContext* ctx) {
    ImGuiTestItemList gatheredItems;
    ctx->GatherItems(&gatheredItems, std::format("//Test Window/{}", AppHeader::kIdScope).c_str(), 1);
    std::vector<NamedRect> drawnHeaderItemRects;
    for (const ImGuiTestItemInfo& item : gatheredItems) {
        if (item.RectFull.GetArea() > 0.f) {
            drawnHeaderItemRects.push_back({item.DebugLabel, item.RectFull});
        }
    }
    return drawnHeaderItemRects;
}

/// @returns empty rect when the item is not drawn
ImRect drawnItemRect(ImGuiTestContext* ctx, std::string_view label) {
    ImGuiTestItemList gatheredItems;
    ctx->GatherItems(&gatheredItems, std::format("//Test Window/{}", AppHeader::kIdScope).c_str(), 1);
    const ImGuiID id = ctx->GetID(std::format("//Test Window/{}/{}", AppHeader::kIdScope, label).c_str());
    for (const ImGuiTestItemInfo& item : gatheredItems) {
        if (item.ID == id && item.RectFull.GetArea() > 0.f) {
            return item.RectFull;
        }
    }
    return {};
}

ImVec2 titlePreferredSize(std::string_view title) {
    imw::Font titleFont(LookAndFeel::instance().fontLarge());
    return AppHeader::calculateTitlePreferredSize(title);
}

void expectRectsAreVisibleAndNonOverlapping(const std::vector<NamedRect>& items, std::string_view context) {
    const ImRect screen = screenRect();
    for (std::size_t i = 0UZ; i < items.size(); ++i) {
        expect(screen.Contains(items[i].rect)) << std::format("{}: the {} at {} lies inside the screen {}", context, items[i].name, test::formatImRect(items[i].rect), test::formatImRect(screen));
        for (std::size_t j = i + 1UZ; j < items.size(); ++j) {
            expect(!items[i].rect.Overlaps(items[j].rect)) << std::format("{}: the {} at {} does not overlap the {} at {}", context, items[i].name, test::formatImRect(items[i].rect), items[j].name, test::formatImRect(items[j].rect));
        }
    }
}

void showScreen(ImGuiTestContext* ctx, ImVec2 screenSize) { test::resizeViewport(ctx, screenSize); }

bool isWindowActive(const char* windowName) {
    const ImGuiWindow* window = ImGui::FindWindowByName(windowName);
    return window != nullptr && window->Active;
}

std::vector<NamedRect> popupButtonRects(ImGuiTestContext* ctx, const char* popupWindowName) {
    std::vector<NamedRect> rects;
    if (!isWindowActive(popupWindowName)) {
        return rects;
    }
    ImGuiTestItemList items;
    ctx->GatherItems(&items, std::format("//{}", popupWindowName).c_str(), 1);
    for (const ImGuiTestItemInfo& item : items) {
        rects.push_back({popupWindowName, item.RectFull});
    }
    return rects;
}

constexpr float kShortAutoHideDelaySeconds = .001f; // over after a frame; with 0 even items held in place would slide

[[nodiscard]] std::string textOfFixture(std::string_view name) {
    const cmrc::file file = cmrc::ui_test_assets::get_filesystem().open(std::format("examples/layouts/{}", name));
    return std::string(file.begin(), file.end());
}

[[nodiscard]] layout::SvgLayout parseFixtureLayout(std::string_view name) {
    auto parsed = layout::parseSvgLayout(textOfFixture(name));
    expect(parsed.has_value()) << fatal << std::format("the fixture {} parses", name);
    return std::move(*parsed);
}

[[nodiscard]] bool isHeaderItemDrawn(ImGuiTestContext* ctx, std::string_view label) { return drawnItemRect(ctx, label).GetArea() > 0.f; }

/// draws `appLayout` until its items are where it puts them: a layout measures some of them in the frame before
void showLayout(ImGuiTestContext* ctx, const layout::SvgLayout& appLayout, bool editable, ImVec2 screenSize) {
    gState->appLayout = std::addressof(appLayout);
    gState->editable  = editable;
    test::resizeViewport(ctx, screenSize);
    ImRect previousPage{};
    test::waitUntil(ctx, "the page region is the same in two frames", [&previousPage] { return std::exchange(previousPage, gState->lastFramePageRegion).Min == gState->lastFramePageRegion.Min && previousPage.Max == gState->lastFramePageRegion.Max; });
}

[[nodiscard]] const layout::SvgLayout& layoutOfUriOnceRead(ImGuiTestContext* ctx, components::LayoutOfUri& loader, std::string_view uri) {
    test::waitUntil(ctx, std::format("{} is read", uri), [&loader, uri] {
        std::ignore = loader.layoutOfUri(uri);
        return !loader.isReading();
    });
    return loader.layoutOfUri(uri);
}
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "app_header", "layout on narrow screens");

        t->GuiFunc = [](ImGuiTestContext*) {
            auto& state = *gState;
            ImGui::SetNextWindowPos(ImVec2{});
            ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
            gAppState.editable = state.editable;
            const AppLayoutContents contents{
                .header                = state.header,
                .toolbar               = state.toolbar,
                .statusBar             = state.statusBar,
                .session               = nullptr,
                .title                 = state.title,
                .shownMode             = ViewMode::INTERACTION,
                .showToolbar           = false,
                .showSchedulerControls = false,
            };
            const AppLayoutResult layout = drawAppLayout(*state.appLayout, contents);
            state.header.applyAutoHideOfResult(layout.header);
            state.lastFramePageRegion = layout.pageRegion;
            if (!state.firstClickResult && isSomethingClicked(layout.header)) {
                state.firstClickResult = layout.header;
            }
            ImGui::Dummy(ImVec2{}); // the layout leaves the cursor at the page for the next item
        };

        t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            auto& state = *gState;
            ctx->SetRef("//Test Window");
            // the menu buttons slide out of sight while the mouse is away from them, which is not tested here
            const float autoHideDelaySeconds                    = LookAndFeel::instance().autoHideDelaySeconds;
            LookAndFeel::mutableInstance().autoHideDelaySeconds = std::numeric_limits<float>::infinity();

            "on a variety of phone screen sizes the header items do not seem to overlap or go off the screen"_test = [&] {
                for (const ImVec2 screenSize : kPhoneScreenSizes) {
                    showScreen(ctx, screenSize);
                    expectRectsAreVisibleAndNonOverlapping(findAllDrawnHeaderItemRects(ctx), std::format("{}x{}", screenSize.x, screenSize.y));
                }
            };

            "the title is complete on a desktop screen, and the header items do not overlap at any screen width"_test = [&] {
                showScreen(ctx, test::kLandscapeScreenSize);
                expect(eq(drawnItemRect(ctx, AppHeader::kTitleLabel).GetWidth(), titlePreferredSize(state.title).x)) << "the complete title on a desktop screen";

                for (float width = test::kLandscapeScreenSize.x; width >= kNarrowestSweptWidth; width -= kWidthSweepStep) {
                    showScreen(ctx, ImVec2{width, test::kLandscapeScreenSize.y});
                    expectRectsAreVisibleAndNonOverlapping(findAllDrawnHeaderItemRects(ctx), std::format("width {}", width));
                }
            };

            "on a desktop screen the header widgets are drawn at their preferred sizes"_test = [&] {
                showScreen(ctx, test::kLandscapeScreenSize);
                const auto expectDrawnSize = [ctx](const char* label, ImVec2 preferredSize) {
                    const ImRect drawn = drawnItemRect(ctx, label);
                    expect(std::abs(drawn.GetWidth() - preferredSize.x) < kRoundingTolerance && std::abs(drawn.GetHeight() - preferredSize.y) < kRoundingTolerance) << std::format("the {} is drawn at {}x{}, its preferred size is {}x{}", label, drawn.GetWidth(), drawn.GetHeight(), preferredSize.x, preferredSize.y);
                };
                expectDrawnSize(AppHeader::kMenuButtonLabel, AppHeader::calculateMenuButtonPreferredSize());
                expectDrawnSize(AppHeader::kDeveloperMenuButtonLabel, AppHeader::calculateDeveloperMenuButtonPreferredSize());
                expectDrawnSize(AppHeader::kTitleLabel, titlePreferredSize(state.title));

                // the clock's width follows the time, which may have changed since it was drawn
                const ImRect clock(drawnItemRect(ctx, AppHeader::kLocalClockLabel).Min, drawnItemRect(ctx, AppHeader::kUtcClockLabel).Max);
                expect(std::abs(clock.GetHeight() - AppHeader::calculateClockTextPreferredSize(AppHeader::ClockLines::LocalAndUtc).y) < kRoundingTolerance) << "the clock's two lines";

                const float logoHeight = drawnItemRect(ctx, AppHeader::kLogoLabel).GetHeight();
                expect(gt(logoHeight, 0.f)) << fatal << "the logo is drawn";
                expectDrawnSize(AppHeader::kLogoLabel, ImVec2{logoHeight * state.header.calculateLogoWidthPerHeight(), logoHeight});
            };

            "on phone screens the clock shows the UTC time only, at its preferred height"_test = [&] {
                for (const ImVec2 screenSize : kPhoneScreenSizes) {
                    showScreen(ctx, screenSize);
                    expect(drawnItemRect(ctx, AppHeader::kLocalClockLabel).GetArea() == 0.f) << std::format("{}x{}: no local clock", screenSize.x, screenSize.y);
                    expect(std::abs(drawnItemRect(ctx, AppHeader::kUtcClockLabel).GetHeight() - AppHeader::calculateClockTextPreferredSize(AppHeader::ClockLines::UtcOnly).y) < kRoundingTolerance) << std::format("{}x{}: one line", screenSize.x, screenSize.y);
                }
            };

            "the radial menu and hamburger menu icons shouldn't overlap on small screens"_test = [&] {
                for (const ImVec2 screenSize : kPhoneScreenSizes) {
                    showScreen(ctx, screenSize);
                    const std::string context = std::format("{}x{}", screenSize.x, screenSize.y);

                    {
                        // force windows to stay open after mouse away so we can easily have them both open for the test
                        gr::on_scope_exit restore = [mouseoutCloseDelaySeconds = std::exchange(LookAndFeel::mutableInstance().popupMenuMouseoutCloseDelaySeconds, std::numeric_limits<float>::infinity())] {
                            LookAndFeel::mutableInstance().popupMenuMouseoutCloseDelaySeconds = mouseoutCloseDelaySeconds; //
                        };

                        ctx->MouseMoveToPos(drawnItemRect(ctx, AppHeader::kMenuButtonLabel).GetCenter());
                        test::waitUntil(ctx, "the main menu is open", [] { return isWindowActive(kMainMenuWindow); });
                        ctx->MouseMoveToPos(drawnItemRect(ctx, AppHeader::kDeveloperMenuButtonLabel).GetCenter());
                        test::waitUntil(ctx, "the developer menu has finished opening", [] { return RadialCircularMenu<2>::animationProgress() >= 1.f; });

                        const std::vector<NamedRect> mainMenuButtons      = popupButtonRects(ctx, kMainMenuWindow);
                        const std::vector<NamedRect> developerMenuButtons = popupButtonRects(ctx, kDeveloperMenuWindow);
                        expect(!mainMenuButtons.empty() && !developerMenuButtons.empty()) << fatal << context << ": both menus are open";
                        for (const NamedRect& developerMenuButton : developerMenuButtons) {
                            expect(screenRect().Contains(developerMenuButton.rect)) << std::format("{}: the developer menu button at {} is inside the screen", context, test::formatImRect(developerMenuButton.rect));
                            for (const NamedRect& mainMenuButton : mainMenuButtons) {
                                expect(!mainMenuButton.rect.Overlaps(developerMenuButton.rect)) << std::format("{}: the main menu button at {} does not overlap the developer menu button at {}", context, test::formatImRect(mainMenuButton.rect), test::formatImRect(developerMenuButton.rect));
                            }
                        }
                    }

                    ctx->MouseMoveToPos(screenRect().GetCenter());
                    test::waitUntil(ctx, "both menus are closed", [] { return !isWindowActive(kMainMenuWindow) && !isWindowActive(kDeveloperMenuWindow); });
                }
            };

            "a page picked in the page menu and a switch clicked in the developer menu are returned"_test = [&] {
                showScreen(ctx, test::kLandscapeScreenSize);
                gr::on_scope_exit restore = [mouseoutCloseDelaySeconds = std::exchange(LookAndFeel::mutableInstance().popupMenuMouseoutCloseDelaySeconds, std::numeric_limits<float>::infinity())] {
                    LookAndFeel::mutableInstance().popupMenuMouseoutCloseDelaySeconds = mouseoutCloseDelaySeconds; //
                };

                state.firstClickResult.reset();
                ctx->MouseMoveToPos(drawnItemRect(ctx, AppHeader::kMenuButtonLabel).GetCenter());
                test::waitUntil(ctx, "the main menu is open", [] { return isWindowActive(kMainMenuWindow); });
                ctx->ItemClick(std::format("//{}/{}", kMainMenuWindow, components::kFlowgraphPageIcon).c_str());
                test::waitUntil(ctx, "the click is returned", [&state] { return state.firstClickResult.has_value(); });
                expect(state.firstClickResult.transform([](const components::AppHeaderResult& result) { return result.pickedMode == ViewMode::FLOWGRAPH; }).value_or(false)) << "the flowgraph page is picked";

                using enum theme::Mode;
                const theme::Mode currentMode = LookAndFeel::instance().themeMode;
                state.firstClickResult.reset();
                ctx->MouseMoveToPos(drawnItemRect(ctx, AppHeader::kDeveloperMenuButtonLabel).GetCenter());
                test::waitUntil(ctx, "the developer menu has finished opening", [] { return RadialCircularMenu<2>::animationProgress() >= 1.f; });
                ctx->ItemClick(std::format("//{}/{}", kDeveloperMenuWindow, currentMode == Light ? AppHeader::kSwitchToDarkStyleButtonLabel : AppHeader::kSwitchToLightStyleButtonLabel).c_str());
                test::waitUntil(ctx, "the click is returned", [&state] { return state.firstClickResult.has_value(); });
                expect(state.firstClickResult.transform([currentMode](const components::AppHeaderResult& result) { return result.developerMenu.themeMode == (currentMode == Light ? Dark : Light); }).value_or(false)) << "the other mode is asked for";
                expect(LookAndFeel::instance().themeMode == currentMode) << "the header leaves the mode to the caller";

                ctx->MouseMoveToPos(screenRect().GetCenter());
                test::waitUntil(ctx, "both menus are closed", [] { return !isWindowActive(kMainMenuWindow) && !isWindowActive(kDeveloperMenuWindow); });
            };

            LookAndFeel::mutableInstance().autoHideDelaySeconds = autoHideDelaySeconds;
        };

        ImGuiTest* layouts = IM_REGISTER_TEST(engine(), "app_header", "the application is laid out from SVG layouts");
        layouts->GuiFunc   = t->GuiFunc;
        layouts->TestFunc  = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            TestState&  state                                   = *gState;
            const float autoHideDelaySeconds                    = LookAndFeel::instance().autoHideDelaySeconds;
            LookAndFeel::mutableInstance().autoHideDelaySeconds = std::numeric_limits<float>::infinity();
            gr::on_scope_exit restore                           = [autoHideDelaySeconds] {
                LookAndFeel::mutableInstance().autoHideDelaySeconds = autoHideDelaySeconds;
                gState->appLayout                                   = std::addressof(defaultAppLayout());
                gState->editable                                    = true;
            };
            ctx->SetRef("//Test Window");

            "a menu logo is accepted only up to the maximum side, so that its byte count cannot overflow"_test = [] {
                expect(AppHeader::rgbaBytesOfMenuLogo(3UZ, 2UZ) == std::optional{24UZ});
                expect(AppHeader::rgbaBytesOfMenuLogo(AppHeader::kMaxMenuLogoSide, AppHeader::kMaxMenuLogoSide).has_value());
                expect(!AppHeader::rgbaBytesOfMenuLogo(AppHeader::kMaxMenuLogoSide + 1UZ, 1UZ).has_value());
                expect(!AppHeader::rgbaBytesOfMenuLogo(1UZ, std::numeric_limits<std::size_t>::max()).has_value());
                expect(!AppHeader::rgbaBytesOfMenuLogo(0UZ, 1UZ).has_value());
            };

            "an embedded layout is read at once, a layout file once its bytes arrive"_test = [&] {
                components::LayoutOfUri  loader("", "page");
                const layout::SvgLayout& fallback = loader.defaultLayout();
                const layout::SvgLayout& embedded = loader.layoutOfUri("embedded:assets/layouts/Default.svg#mainWindow");
                expect(&embedded != &fallback && !loader.isReading()) << "the embedded default layout";
                expect(components::hasNodeOfWidget(embedded, "statusBarBlocks")) << "with the widgets of the default layout";

                const test::TemporaryDirectory directory;
                const std::string              path = (directory.path / "duplicates.svg").string();
                std::ofstream(path) << textOfFixture("qa_app_duplicate_widgets.svg");
                const bool isFallback = &loader.layoutOfUri(path) == &fallback;
                expect(eq(isFallback, loader.isReading())) << "the default layout while the file is read";
                const layout::SvgLayout& fromFile = layoutOfUriOnceRead(ctx, loader, path);
                expect(&fromFile != &fallback && std::ranges::count(fromFile.nodes, std::string{"clock"}, &layout::LayoutNode::widget) == 2) << "the layout of the file";
            };

            "the theme's layouts.file names the file of the mainWindow layout, those of a page and of the compact layout beside it"_test = [&] {
                expect(eq(components::variantOfLayoutsUri("file:/t/Mine.svg", "Flowgraph", true), std::string{"file:/t/Mine_Flowgraph_Compact.svg"}));
                expect(eq(components::variantOfLayoutsUri("file:/t/Mine.svg", "", true), std::string{"file:/t/Mine_Compact.svg"}));
                expect(eq(components::variantOfLayoutsUri("file:/t/Mine.svg", "Charts", false), std::string{"file:/t/Mine_Charts.svg"}));

                const test::TemporaryDirectory directory;
                const auto                     writeMainWindow = [&directory](std::string_view file, std::string text) {
                    if (!text.contains(R"(id="mainWindow")")) {
                        text.insert(text.find("<svg ") + 5UZ, R"(id="mainWindow" )");
                    }
                    std::ofstream(directory.path / file) << text;
                    return (directory.path / file).string();
                };
                const cmrc::file  defaultLayouts = cmrc::ui_assets::get_filesystem().open("assets/layouts/Default.svg");
                const std::string path           = writeMainWindow("Mine.svg", textOfFixture("qa_app_conditions.svg"));
                std::ignore                      = writeMainWindow("Mine_Compact.svg", textOfFixture("qa_app_duplicate_widgets.svg"));
                std::ignore                      = writeMainWindow("Mine_Flowgraph.svg", std::string(defaultLayouts.begin(), defaultLayouts.end()));
                const std::string other          = writeMainWindow("Other.svg", textOfFixture("qa_app_conditions.svg"));
                const AppState    stateBefore    = gAppState;
                const std::string defaultUri     = std::exchange(LookAndFeel::mutableInstance().layouts.file, path);
                gr::on_scope_exit restoreLayouts = [&defaultUri, stateBefore] {
                    LookAndFeel::mutableInstance().layouts.file = defaultUri;
                    gAppState                                   = stateBefore;
                };
                const auto layoutOn = [](std::string_view page, bool isCompact) -> const layout::SvgLayout& {
                    gAppState.shownPageLabel = page;
                    gAppState.compact        = isCompact; // the frame's form factor sets it anew
                    return appLayoutOfTheme();
                };
                const auto isConditionsFixture = [](const layout::SvgLayout& svgLayout) { return !components::hasNodeOfWidget(svgLayout, "statusBarBlocks") && components::hasNodeOfWidget(svgLayout, "page"); };
                const auto isDuplicatesFixture = [](const layout::SvgLayout& svgLayout) { return std::ranges::count(svgLayout.nodes, std::string{"clock"}, &layout::LayoutNode::widget) == 2; };
                const auto isDefaultLayout     = [](const layout::SvgLayout& svgLayout) { return components::hasNodeOfWidget(svgLayout, "statusBarBlocks"); };
                test::waitUntil(ctx, "the theme's layout is read", [&] { return isConditionsFixture(layoutOn("", false)); });
                test::waitUntil(ctx, "in the compact layout, the one of Mine_Compact.svg", [&] { return isDuplicatesFixture(layoutOn("", true)); });
                test::waitUntil(ctx, "on the flowgraph page, the one of Mine_Flowgraph.svg", [&] { return isDefaultLayout(layoutOn("Flowgraph", false)); });
                test::waitUntil(ctx, "on the charts page, without a file of its own, the theme's", [&] { return isConditionsFixture(layoutOn("Charts", false)); });
                test::waitUntil(ctx, "Mine_Charts.svg is found missing", [&] { return isConditionsFixture(layoutOn("Charts", false)) && !components::themeLayouts().mainWindow.isReading(); });
                expect(isConditionsFixture(layoutOn("Charts", false))) << "also once Mine_Charts.svg is found missing";
                test::waitUntil(ctx, "on the flowgraph page in the compact layout, the compact one before the page's", [&] { return isDuplicatesFixture(layoutOn("Flowgraph", true)); });

                LookAndFeel::mutableInstance().layouts.file = other;
                test::waitUntil(ctx, "the layout of a file without a compact one", [&] { return isConditionsFixture(layoutOn("", true)); });
                test::waitUntil(ctx, "Other_Compact.svg is found missing", [&] { return isConditionsFixture(layoutOn("", true)) && !components::themeLayouts().mainWindow.isReading(); });
                expect(isConditionsFixture(layoutOn("", true))) << "also in the compact layout, once Other_Compact.svg is found missing";

                const std::string own = writeMainWindow("Own.svg", textOfFixture("qa_app_conditions.svg"));
                std::ofstream(directory.path / "Own_MainWindow.svg") << textOfFixture("qa_app_duplicate_widgets.svg");
                LookAndFeel::mutableInstance().layouts.file = own;
                test::waitUntil(ctx, "the layout of its own file, Own_MainWindow.svg, without an id", [&] { return isDuplicatesFixture(layoutOn("Charts", false)); });

                LookAndFeel::mutableInstance().layouts.file = defaultUri;
                expect(isDefaultLayout(layoutOn("", false))) << "the default layout once the theme names it again";
            };

            "a layout that cannot be read or parsed, or lacks a required widget, falls back to the default layout"_test = [&] {
                const test::TemporaryDirectory directory;
                for (const std::string_view fixture : {"qa_app_unparsable.svg", "qa_app_without_page.svg"}) {
                    const std::string path = (directory.path / fixture).string();
                    std::ofstream(path) << textOfFixture(fixture);
                    components::LayoutOfUri loader("", "page");
                    expect(&layoutOfUriOnceRead(ctx, loader, path) == &loader.defaultLayout()) << fixture;
                }
                components::LayoutOfUri loader("", "page");
                expect(&layoutOfUriOnceRead(ctx, loader, (directory.path / "missing.svg").string()) == &loader.defaultLayout()) << "a missing file";
                expect(&loader.layoutOfUri("embedded:assets/layouts/Missing.svg") == &loader.defaultLayout()) << "a missing embedded file";
            };

            "of the displayed nodes of a widget, the first draws it"_test = [&] {
                const layout::SvgLayout duplicates = parseFixtureLayout("qa_app_duplicate_widgets.svg");
                showLayout(ctx, duplicates, true, test::kLandscapeScreenSize);
                const ImRect clock = drawnItemRect(ctx, AppHeader::kUtcClockLabel);
                expect(clock.GetArea() > 0.f && le(clock.Max.x, state.lastFramePageRegion.Min.x)) << "the clock left of the page";
            };

            "conditions show and hide nodes by the state of the application and the shape of the window"_test = [&] {
                const layout::SvgLayout conditions = parseFixtureLayout("qa_app_conditions.svg");
                showLayout(ctx, conditions, true, test::kLandscapeScreenSize);
                expect(isHeaderItemDrawn(ctx, AppHeader::kMenuButtonLabel) && !isHeaderItemDrawn(ctx, AppHeader::kDeveloperMenuButtonLabel)) << "editable: the menu button only";
                expect(isHeaderItemDrawn(ctx, AppHeader::kTitleLabel) && !isHeaderItemDrawn(ctx, AppHeader::kUtcClockLabel)) << "a landscape window: the title, no clock";

                showLayout(ctx, conditions, false, test::kPortraitScreenSize);
                expect(!isHeaderItemDrawn(ctx, AppHeader::kMenuButtonLabel) && isHeaderItemDrawn(ctx, AppHeader::kDeveloperMenuButtonLabel)) << "locked: the developer menu button only";
                expect(!isHeaderItemDrawn(ctx, AppHeader::kTitleLabel) && isHeaderItemDrawn(ctx, AppHeader::kUtcClockLabel)) << "a locked portrait window: the clock, no title";
            };

            "the widgets of a node are drawn in the color of its data-text-color"_test = [&] {
                // the version is drawn in the disabled text color, faded by infoTextAlpha
                gr::on_scope_exit       restoreAlpha = [infoTextAlpha = std::exchange(LookAndFeel::mutableInstance().dashboardStyle.infoTextAlpha, 1.f)] { LookAndFeel::mutableInstance().dashboardStyle.infoTextAlpha = infoTextAlpha; };
                const layout::SvgLayout textColor    = parseFixtureLayout("qa_app_text_color.svg");
                showLayout(ctx, textColor, true, test::kLandscapeScreenSize);
                const ImRect clock       = drawnItemRect(ctx, AppHeader::kUtcClockLabel);
                const ImVec4 color       = LookAndFeel::instance().palette().status.error;
                const auto   isTextColor = [&color](unsigned int pixel) {
                    const CapturedPixels::Rgb rgb = CapturedPixels::rgb(pixel);
                    return std::abs(rgb.red - static_cast<int>(std::lround(color.x * 255.f))) <= 1 && std::abs(rgb.green - static_cast<int>(std::lround(color.y * 255.f))) <= 1 && std::abs(rgb.blue - static_cast<int>(std::lround(color.z * 255.f))) <= 1;
                };
                expect(std::ranges::any_of(test::ImGuiTestApp::captureSettledPixels(*ctx, clock).rgba, isTextColor)) << "the clock is drawn in the color of status.error";
                const ImRect version(0.f, clock.Max.y, state.lastFramePageRegion.Min.x, clock.Max.y + ImGui::GetFrameHeight());
                expect(std::ranges::any_of(test::ImGuiTestApp::captureSettledPixels(*ctx, version).rgba, isTextColor)) << "the version's disabled text too";
            };

            "the tabs of the pages pick a page, and the tab of the shown page is selected"_test = [&] {
                const layout::SvgLayout pageTabs = parseFixtureLayout("qa_app_title_and_page_tabs.svg");
                showLayout(ctx, pageTabs, true, test::kLandscapeScreenSize);
                for (const components::ApplicationPageButton& page : components::kPageButtons) {
                    expect(ctx->ItemExists(page.label)) << page.label;
                }
                state.firstClickResult.reset();
                ctx->ItemClick(components::kPageButtons[1].label);
                test::waitUntil(ctx, "the click is returned", [&state] { return state.firstClickResult.has_value(); });
                expect(state.firstClickResult.transform([](const components::AppHeaderResult& result) { return result.pickedMode == components::kPageButtons[1].mode; }).value_or(false)) << "the page of the tab is picked";
            };

            "a title whose capital letters fill its rect reaches its rect's top and bottom"_test = [&] {
                TitleStyle&       titleStyle   = LookAndFeel::mutableInstance().titleStyle;
                gr::on_scope_exit restoreTitle = [themed = titleStyle, title = state.title] {
                    LookAndFeel::mutableInstance().titleStyle = themed;
                    gState->title                             = title;
                };
                titleStyle.capitalsFillHeight = true;
                titleStyle.uppercase          = true;
                state.title                   = "Title";
                const layout::SvgLayout title = parseFixtureLayout("qa_app_title_and_page_tabs.svg");
                showLayout(ctx, title, true, test::kLandscapeScreenSize);
                const float          titleRowBottom = ctx->ItemInfo(components::kPageButtons.front().label).RectFull.Min.y; // the page tabs follow the title's row
                const CapturedPixels pixels         = test::ImGuiTestApp::captureSettledPixels(*ctx, ImRect(0.f, 0.f, test::kLandscapeScreenSize.x, titleRowBottom));
                const unsigned int   background     = pixels.rgba.back(); // right of the title
                const auto           hasInkInRow    = [&pixels, background](int row) { return std::ranges::any_of(std::span(pixels.rgba).subspan(static_cast<std::size_t>(row * pixels.width), static_cast<std::size_t>(pixels.width)), [background](unsigned int pixel) { return pixel != background; }); };
                expect(hasInkInRow(1) && hasInkInRow(pixels.height - 2)) << "the capitals reach the top and the bottom of the row";
            };

            "an item slides out of sight only towards a free window edge, and its neighbors move along"_test = [&] {
                const layout::SvgLayout blocked = parseFixtureLayout("qa_app_blocked_menu.svg");
                showLayout(ctx, blocked, true, test::kLandscapeScreenSize);
                logHistory().clear();
                ctx->MouseMoveToPos(state.lastFramePageRegion.GetCenter());
                LookAndFeel::mutableInstance().autoHideDelaySeconds = kShortAutoHideDelaySeconds;
                test::waitUntil(ctx, "the developer menu button is out of sight", [&state] { return state.header.developerMenuAutoHide.hidden >= 1.f; });
                expect(eq(state.header.menuAutoHide.hidden, 0.f)) << "a decoration between the menu button and the left edge keeps it in place";
                expect(eq(state.statusBar.hiddenFraction(), 0.f)) << "a decoration below the status bar keeps it in place";
                LookAndFeel::mutableInstance().autoHideDelaySeconds = std::numeric_limits<float>::infinity();

                showLayout(ctx, defaultAppLayout(), true, test::kLandscapeScreenSize);
                test::waitUntil(ctx, "the menu buttons are back", [&state] { return state.header.menuAutoHide.hidden <= 0.f && state.header.developerMenuAutoHide.hidden <= 0.f; });
                const float shownLogoLeft                           = drawnItemRect(ctx, AppHeader::kLogoLabel).Min.x;
                LookAndFeel::mutableInstance().autoHideDelaySeconds = kShortAutoHideDelaySeconds;
                test::waitUntil(ctx, "the menu button is out of sight", [&state] { return state.header.menuAutoHide.hidden >= 1.f; });
                const float hiddenLogoLeft = drawnItemRect(ctx, AppHeader::kLogoLabel).Min.x;
                const float menuWithGap    = AppHeader::calculateMenuButtonPreferredSize().x + LookAndFeel::instance().appHeaderMenuToLogoGap;
                expect(std::abs(shownLogoLeft - hiddenLogoLeft - menuWithGap) <= kRoundingTolerance) << std::format("the logo moved from {} to {}, by the width of the menu button and its gap", shownLogoLeft, hiddenLogoLeft);

                LookAndFeel::mutableInstance().autoHideDelaySeconds = std::numeric_limits<float>::infinity();
                ctx->MouseMoveToPos(ImVec2{1.f, 1.f});
                test::waitUntil(ctx, "the menu buttons are back", [&state] { return state.header.menuAutoHide.hidden <= 0.f && state.header.developerMenuAutoHide.hidden <= 0.f; });
            };
        };
    }
};

int main(int argc, char* argv[]) {
    TestState state;
    state.statusBar.version = "2026-12-28"; // as main.cpp sets it: the build date
    gState                  = std::addressof(state);

    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "app_header";
    TestApp app(options);
    app.initImGui();
    state.header.loadAssets();
    // the tests lay the application out from the default layout, which the default look of the title fits
    state.appLayout                           = std::addressof(defaultAppLayout());
    LookAndFeel::mutableInstance().titleStyle = TitleStyle{};

    const bool result = app.runTests();
    gState            = nullptr;
    return result ? 0 : 1;
}
