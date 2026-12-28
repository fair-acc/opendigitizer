#include "App.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>

#include <gnuradio-4.0/BlockRegistry.hpp>

#include <Dashboard.hpp>
#include <DashboardPage.hpp>
#include <DashboardView.hpp>
#include <common/LookAndFeel.hpp>
#include <components/GlobalSignalLegend.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace gr::od;

CMRC_DECLARE(ui_test_assets);

using namespace boost;
using namespace boost::ut;

namespace {
using Mode = DashboardPage::Mode;

constexpr std::array kPhoneScreenSizes{
    ImVec2{320.f, 568.f},
    ImVec2{360.f, 640.f},
    ImVec2{390.f, 844.f},
    ImVec2{430.f, 932.f},
    ImVec2{568.f, 320.f},
    ImVec2{844.f, 390.f},
};
constexpr std::size_t kNumSignalsInManySignalsGrc = 31UZ;
constexpr ImVec2      kScreenResolutionSmallerThanNewChartPopup{1600.f, 360.f};

struct TestState : test::TestDashboardRunner {
    std::unique_ptr<DashboardPage> page;
    Mode                           mode = Mode::Interaction;
};

TestState* gState = nullptr;

ImRect screenRect() { return ImRect(ImVec2{}, ImGui::GetMainViewport()->Size); }

struct NamedRect {
    ImGuiID     id;
    std::string name;
    ImRect      rect;
};

std::vector<NamedRect> chartRects() {
    std::vector<NamedRect> rects;
    for (const auto& uiWindow : gState->dashboard->uiWindows) {
        if (!uiWindow.window || !uiWindow.block) {
            continue;
        }
        const ImGuiWindow* window = ImGui::FindWindowByName(uiWindow.window->name.c_str());
        if (window != nullptr && window->Active) {
            rects.emplace_back(window->ID, uiWindow.window->name, ImRect(window->Pos, window->Pos + window->Size));
        }
    }
    return rects;
}

const ImGuiWindow* dashboardViewWindow() {
    const ImGuiWindow* host = ImGui::FindWindowByName("Host");
    for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
        if (window->ParentWindow == host && window->Active && std::string_view(window->Name).contains("##plots")) {
            return window;
        }
    }
    return nullptr;
}

std::vector<NamedRect> gatherItemRects(ImGuiTestContext* ctx, ImGuiID idScope) {
    std::vector<NamedRect> rects;
    ImGuiTestItemList      items;
    ctx->GatherItems(&items, idScope);
    for (const ImGuiTestItemInfo& item : items) {
        rects.push_back({item.ID, item.DebugLabel, item.RectFull});
    }
    return rects;
}

// @returns the same ID that the signal legend will push around the induvidual signal items based on index
ImGuiID signalIdScope(ImGuiID legendIdScope, int signalIndex) { return ImHashData(&signalIndex, sizeof(signalIndex), legendIdScope); }

/// given rects, exclude any ones that are fully contained by larger ones. this has the effect of removing the color swatch button rects from the list since those are inside the signal button
std::vector<NamedRect> outermostRects(const std::vector<NamedRect>& rects) {
    std::vector<NamedRect> outermost;
    for (const NamedRect& candidate : rects) {
        const bool isInsideAnother = std::ranges::any_of(rects, [&candidate](const NamedRect& other) { return other.id != candidate.id && other.rect.Contains(candidate.rect); });
        if (!isInsideAnother) {
            outermost.push_back(candidate);
        }
    }
    return outermost;
}

ImRect boundingRect(const std::vector<NamedRect>& rects) {
    ImRect bounds{ImVec2{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()}, ImVec2{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()}};
    for (const NamedRect& rect : rects) {
        bounds.Add(rect.rect);
    }
    return bounds;
}

bool isComplexSignal(const UiGraphBlock& sink) { return GlobalSignalLegend::imaginaryPartSink(sink) != nullptr; }

ImGuiID barIdScope(ImGuiTestContext* ctx) {
    const ImGuiWindow* view = dashboardViewWindow();
    if (view == nullptr) {
        expect(false) << fatal << "the dashboard view is drawn";
        std::unreachable(); // needs to be marked unreachable to avoid -Werror=null-dereference on code below this
    }
    return ctx->GetID(DashboardView::kBarIdScope, view->ID);
}

void showScreen(ImGuiTestContext* ctx, ImVec2 screenSize, Mode mode) {
    gState->mode = mode;
    test::resizeViewport(ctx, screenSize);
    test::waitForStableCharts(ctx, *gState->dashboard);
}
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "dashboard_page_layout", "phone screens");

        t->GuiFunc = [](ImGuiTestContext*) {
            auto& state = *gState;
            ImGui::SetNextWindowPos(ImVec2{});
            ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
            imw::Window window("Host", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
            state.page->draw(state.mode);
        };

        t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            auto& state = *gState;

            // force disable autohide so that we can test the shown locations of everything
            gr::on_scope_exit restore = [autoHideDelaySeconds = std::exchange(LookAndFeel::mutableInstance().autoHideDelaySeconds, std::numeric_limits<float>::infinity())] { //
                LookAndFeel::mutableInstance().autoHideDelaySeconds = autoHideDelaySeconds;
            };

            state.waitUntil(ctx, "signals are all loaded", [&] { return state.dashboard->session.graphModel.recursiveGatherPlotSinks().size() >= kNumSignalsInManySignalsGrc; });
            state.waitUntil(ctx, "the complex signal's imaginary part is registered", [&] { return std::ranges::any_of(state.dashboard->session.graphModel.recursiveGatherPlotSinks(), [](const UiGraphBlock* sink) { return isComplexSignal(*sink); }); });

            "signal legend layout at different small screen sizes"_test = [&] {
                for (const Mode mode : {Mode::Interaction, Mode::View}) {
                    for (const ImVec2 screenSize : kPhoneScreenSizes) {
                        showScreen(ctx, screenSize, mode);
                        const std::string description = std::format("{} {}x{}", magic_enum::enum_name(mode), screenSize.x, screenSize.y);
                        captureScreenshot(*ctx, screenRect());
                        const std::vector<NamedRect> charts = chartRects();
                        for (const NamedRect& chart : charts) {
                            expect(chart.rect.GetArea() > 0.f && screenRect().Contains(chart.rect)) << std::format("{}: the chart {} at {} is inside the screen", description, chart.name, test::formatImRect(chart.rect));
                        }

                        const ImGuiID          barId       = barIdScope(ctx);
                        std::vector<NamedRect> legendItems = gatherItemRects(ctx, ctx->GetID(GlobalSignalLegend::kIdScope, barId));
                        std::vector<NamedRect> otherBarItems;
                        for (NamedRect& item : gatherItemRects(ctx, barId)) {
                            const bool isLegendItem = std::ranges::any_of(legendItems, [&item](const NamedRect& legendItem) { return legendItem.id == item.id; });
                            if (!isLegendItem && item.rect.GetArea() > 0.f) {
                                otherBarItems.push_back(std::move(item));
                            }
                        }
                        expect(legendItems.size() >= kNumSignalsInManySignalsGrc) << fatal << description << ": all signals are present in the signal legend";
                        for (const std::vector<NamedRect>* items : {&legendItems, &otherBarItems}) {
                            for (const NamedRect& item : *items) {
                                expect(screenRect().Contains(item.rect)) << std::format("{}: the bar item '{}' at {} is inside the screen", description, item.name, test::formatImRect(item.rect));
                                for (const NamedRect& chart : charts) {
                                    expect(!item.rect.Overlaps(chart.rect)) << std::format("{}: the bar item '{}' at {} does not overlap the chart {} at {}", description, item.name, test::formatImRect(item.rect), chart.name, test::formatImRect(chart.rect));
                                }
                            }
                        }
                        for (const NamedRect& item : otherBarItems) {
                            for (const NamedRect& legendItem : legendItems) {
                                expect(!item.rect.Overlaps(legendItem.rect)) << std::format("{}: the bar item '{}' at {} does not overlap the signal legend item '{}' at {}", description, item.name, test::formatImRect(item.rect), legendItem.name, test::formatImRect(legendItem.rect));
                            }
                        }

                        const std::vector<UiGraphBlock*> sinks         = state.dashboard->session.graphModel.recursiveGatherPlotSinks();
                        const ImGuiID                    legendIdScope = ctx->GetID(GlobalSignalLegend::kIdScope, barId);
                        std::vector<NamedRect>           signalRects;
                        for (std::size_t signalIndex = 0UZ; signalIndex < sinks.size(); ++signalIndex) {
                            const ImGuiID                idScope    = signalIdScope(legendIdScope, static_cast<int>(signalIndex));
                            const std::vector<NamedRect> buttons    = outermostRects(gatherItemRects(ctx, idScope));
                            const std::string            signalName = GlobalSignalLegend::sinkLabel(*sinks[signalIndex]);
                            if (isComplexSignal(*sinks[signalIndex])) {
                                expect(eq(buttons.size(), 2UZ)) << fatal << std::format("{}: the complex signal '{}' has a legend item for its real part and one for its imaginary part", description, signalName);
                                const auto [realPart, imaginaryPart] = std::minmax(buttons[0], buttons[1], [](const NamedRect& left, const NamedRect& right) { return left.rect.Min.x < right.rect.Min.x; });
                                expect(eq(realPart.rect.Min.y, imaginaryPart.rect.Min.y)) << std::format("{}: the imaginary part of '{}' at {} is on the same row as its real part at {}", description, signalName, test::formatImRect(imaginaryPart.rect), test::formatImRect(realPart.rect));
                                expect(eq(realPart.rect.GetHeight(), imaginaryPart.rect.GetHeight())) << std::format("{}: the imaginary part of '{}' is drawn at the same size as its real part", description, signalName);
                                expect(le(realPart.rect.Max.x, imaginaryPart.rect.Min.x)) << std::format("{}: the imaginary part of '{}' at {} is beside its real part at {}", description, signalName, test::formatImRect(imaginaryPart.rect), test::formatImRect(realPart.rect));
                            } else {
                                expect(eq(buttons.size(), 1UZ)) << fatal << std::format("{}: the signal '{}' has one legend item", description, signalName);
                            }
                            signalRects.push_back({idScope, signalName, boundingRect(buttons)});
                        }
                        for (std::size_t first = 0UZ; first < signalRects.size(); ++first) {
                            for (std::size_t second = first + 1UZ; second < signalRects.size(); ++second) {
                                expect(!signalRects[first].rect.Overlaps(signalRects[second].rect)) << std::format("{}: the legend items of '{}' at {} do not overlap those of '{}' at {}", description, signalRects[first].name, test::formatImRect(signalRects[first].rect), signalRects[second].name, test::formatImRect(signalRects[second].rect));
                            }
                        }
                    }
                }
            };

            "clicking the color box of a complex signal's imaginary part toggles the signal"_test = [&] {
                UiGraphModel& graphModel = state.dashboard->session.graphModel;
                showScreen(ctx, kPhoneScreenSizes.back(), Mode::Interaction);
                const std::vector<UiGraphBlock*> sinks       = graphModel.recursiveGatherPlotSinks();
                const auto                       complexSink = std::ranges::find_if(sinks, [](const UiGraphBlock* sink) { return isComplexSignal(*sink); });
                expect(complexSink != sinks.end()) << fatal << "the dashboard has a complex signal";
                const std::string      uniqueName    = (*complexSink)->blockUniqueName;
                const int              signalIndex   = static_cast<int>(std::distance(sinks.begin(), complexSink));
                const ImGuiID          legendIdScope = ctx->GetID(GlobalSignalLegend::kIdScope, barIdScope(ctx));
                std::vector<NamedRect> items         = gatherItemRects(ctx, signalIdScope(legendIdScope, signalIndex));
                const NamedRect        imaginaryPart = std::ranges::max(outermostRects(items), {}, [](const NamedRect& button) { return button.rect.Min.x; });
                const auto             colorBox      = std::ranges::find_if(items, [&imaginaryPart](const NamedRect& item) { return item.id != imaginaryPart.id && imaginaryPart.rect.Contains(item.rect); });
                expect(colorBox != items.end()) << fatal << std::format("the imaginary part at {} has a color box inside it", test::formatImRect(imaginaryPart.rect));

                const auto isVisible  = [&graphModel, &uniqueName] { return graphModel.recursiveFindBlockByUniqueName(uniqueName).block->blockSettings.value_or<bool>("visible", true); };
                const bool wasVisible = isVisible();
                ctx->MouseMoveToPos(colorBox->rect.GetCenter());
                ctx->MouseClick(ImGuiMouseButton_Left);
                state.waitUntil(ctx, "the click on the imaginary part's color box toggles the signal", [&] { return isVisible() != wasVisible; });
                ctx->MouseClick(ImGuiMouseButton_Left);
                state.waitUntil(ctx, "a second click toggles the signal back", [&] { return isVisible() == wasVisible; });
            };

            "the Cancel button of the New Chart popup, taller than the screen, leaves room for the scrollbar"_test = [&] {
                showScreen(ctx, kScreenResolutionSmallerThanNewChartPopup, Mode::Interaction);
                ctx->ItemClick(std::format("**/{}", DashboardPage::kNewChartButtonIcon).c_str());
                state.waitUntil(ctx, "the New Chart popup is shown with its vertical scrollbar", [] {
                    const ImGuiWindow* popup = frontmostPopupWindow();
                    return popup != nullptr && !popup->Hidden && popup->ScrollbarY;
                });
                if (const ImGuiWindow* popup = frontmostPopupWindow(); popup != nullptr) {
                    ctx->ScrollToBottom(popup->ID); // a scrolled-out item is not submitted
                    expect(le(ctx->ItemInfo("**/Cancel").RectFull.Max.x, popup->InnerRect.Max.x)) << "the right of the Cancel button is left of the scrollbar";
                }
                captureScreenshot(*ctx, screenRect());
                ctx->PopupCloseAll(); // "Cancel" button is below the end of the screen
                state.waitUntil(ctx, "the New Chart popup is closed", [] { return ImGui::GetCurrentContext()->OpenPopupStack.empty(); });
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "dashboard_page_layout";
    TestApp app(options);
    app.initImGui();

    TestState state;
    gState = std::addressof(state);

    registerAppBlocks(gr::globalBlockRegistry());

    state.reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_many_signals.grc", "many signals");
    state.page = std::make_unique<DashboardPage>();
    state.page->setDashboard(*state.dashboard);

    const bool result = app.runTests();
    state.page.reset();
    gState = nullptr;
    return result ? 0 : 1;
}
