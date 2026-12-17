#include "ImGuiTestApp.hpp"
#include "TestSinks.hpp"

#include <boost/ut.hpp>

#include "charts/Charts.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <map>
#include <memory>
#include <numbers>
#include <optional>

using namespace gr::od;

using namespace boost;
using namespace boost::ut;

namespace {

constexpr ImVec2 kChartPos{50.f, 50.f};
constexpr ImVec2 kChartSize{640.f, 400.f};

using Mode = charts::ChartMode;

struct TestState {
    std::shared_ptr<SignalSink>      voltage;
    std::shared_ptr<SignalSink>      current;
    std::unique_ptr<charts::XYChart> singleAxis;
    std::unique_ptr<charts::XYChart> twoAxes;
    charts::XYChart*                 drawn = nullptr;
    Mode                             mode  = Mode::View;
    std::optional<ImVec4>            hostBackground;
    std::optional<ChartStyle>        fontProbeStyle;
    ImFont*                          probedFont     = nullptr;
    float                            probedFontSize = 0.f;
};

std::shared_ptr<SignalSink> makeSink(std::string name, std::uint32_t color, std::string quantity, std::string unit, double amplitude, double phase) {
    auto sink                     = test::makeTestStreamingSink(std::move(name), 512);
    sink->metadata.color          = color;
    sink->metadata.signalQuantity = std::move(quantity);
    sink->metadata.signalUnit     = std::move(unit);
    for (std::size_t i = 0UZ; i < 400UZ; ++i) {
        const double t = static_cast<double>(i) / 100.0;
        sink->pushSample(t, static_cast<float>(amplitude * std::sin(2.0 * std::numbers::pi * t + phase)));
    }
    std::ignore = charts::SinkRegistry::instance().registerSink(sink);
    return sink;
}

std::unique_ptr<charts::XYChart> makeChart(std::string name, std::vector<std::string> sinks, bool showLegend) {
    auto chart               = std::make_unique<charts::XYChart>();
    chart->chart_name.value  = std::move(name);
    chart->data_sinks.value  = std::move(sinks);
    chart->show_legend.value = showLegend;
    return chart;
}

TestState* gState = nullptr;

constexpr ImVec4 kMagenta{1.f, 0.f, 1.f, 1.f};

using Rgb = test::ImGuiTestApp::CapturedPixels::Rgb;

struct Region {
    float x0;
    float y0;
    float x1;
    float y1;
};

constexpr Region kWholeChart{0.f, 0.f, 1.f, 1.f};
constexpr Region kPlotInterior{.25f, .10f, .90f, .75f};
constexpr Region kLeftAxis{0.f, 0.f, .11f, .85f};
constexpr Region kRightAxis{.88f, 0.f, 1.f, .90f};
constexpr Region kTopLeft{.14f, .03f, .40f, .18f};
constexpr Region kTopRight{.55f, .03f, .85f, .18f};
constexpr Region kLegendInside{.16f, .06f, .34f, .15f};

bool isMagenta(Rgb c) { return c.red > 240 && c.green < 15 && c.blue > 240; }
bool isVoltageGreen(Rgb c) { return c.green > 100 && c.red < 80 && c.blue < 80; }                   // 0x00C000, also blended into the dark background
bool isCurrentOrange(Rgb c) { return c.red > 150 && c.green > 20 && c.green < 110 && c.blue < 50; } // 0xE04000
bool isWhite(Rgb c) { return c.red > 200 && c.green > 200 && c.blue > 200; }
bool isGrey(Rgb c) { return std::abs(c.red - c.green) <= 2 && std::abs(c.green - c.blue) <= 2; }

struct Pixels {
    test::ImGuiTestApp::CapturedPixels _image;

    explicit Pixels(ImGuiTestContext* ctx) : _image(test::ImGuiTestApp::captureSettledPixels(*ctx, ImRect(kChartPos, kChartPos + kChartSize))) {}

    [[nodiscard]] Rgb at(int x, int y) const { return test::ImGuiTestApp::CapturedPixels::rgb(_image.rgba[static_cast<std::size_t>(y * _image.width + x)]); }

    [[nodiscard]] std::size_t count(Region region, auto predicate) const {
        std::size_t n = 0UZ;
        for (int y = static_cast<int>(region.y0 * static_cast<float>(_image.height)); y < static_cast<int>(region.y1 * static_cast<float>(_image.height)); ++y) {
            for (int x = static_cast<int>(region.x0 * static_cast<float>(_image.width)); x < static_cast<int>(region.x1 * static_cast<float>(_image.width)); ++x) {
                n += predicate(at(x, y)) ? 1UZ : 0UZ;
            }
        }
        return n;
    }

    [[nodiscard]] std::size_t area(Region region) const {
        return count(region, [](Rgb) { return true; });
    }

    [[nodiscard]] std::size_t greyLines(Region region) const { return greyLinePixels(region).size(); }

    [[nodiscard]] double meanGreyLineBrightness(Region region) const {
        const std::vector<Rgb> pixels = greyLinePixels(region);
        double                 sum    = 0.0;
        for (const Rgb& c : pixels) {
            sum += static_cast<double>(c.green);
        }
        return pixels.empty() ? 0.0 : sum / static_cast<double>(pixels.size());
    }

    [[nodiscard]] std::vector<Rgb> greyLinePixels(Region region) const {
        std::map<int, std::size_t> histogram;
        std::ignore                 = count(region, [&](Rgb c) { return ++histogram[(c.red << 16) | (c.green << 8) | c.blue] > 0UZ; });
        const int        background = std::ranges::max_element(histogram, {}, [](const auto& entry) { return entry.second; })->first;
        const Rgb        bg{background >> 16, (background >> 8) & 0xFF, background & 0xFF};
        std::vector<Rgb> lines;
        std::ignore = count(region, [&](Rgb c) {
            if (isGrey(c) && (std::abs(c.red - bg.red) > 4 || std::abs(c.green - bg.green) > 4 || std::abs(c.blue - bg.blue) > 4)) {
                lines.push_back(c);
            }
            return false;
        });
        return lines;
    }
};

ChartStyle chartStyle(auto configure) {
    ChartStyle style;
    configure(style);
    return style;
}

/// the plot of the chart with two Y axes, the only one that enables Y2
const ImPlotPlot* twoAxesPlot() {
    return test::ImGuiTestApp::findPlot([](const ImPlotPlot& plot) { return plot.Axes[ImAxis_Y2].Enabled; });
}

std::unique_ptr<Pixels> drawAndCapture(ImGuiTestContext* ctx, charts::XYChart& chart, Mode mode, const ChartStyle& style) {
    gState->drawn                             = std::addressof(chart);
    gState->mode                              = mode;
    LookAndFeel::mutableInstance().chartStyle = style;
    auto pixels                               = std::make_unique<Pixels>(ctx);
    LookAndFeel::mutableInstance().chartStyle = {};
    return pixels;
}
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "chartstyle", "chart over fixed data");

        t->GuiFunc = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(kChartPos);
            ImGui::SetNextWindowSize(kChartSize);
            if (gState->hostBackground) {
                ImGui::PushStyleColor(ImGuiCol_WindowBg, *gState->hostBackground);
            }
            imw::Window window("Chart", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            if (gState->hostBackground) {
                ImGui::PopStyleColor();
            }
            if (gState->fontProbeStyle) {
                const charts::ScopedChartStyle style(*gState->fontProbeStyle);
                gState->probedFont     = ImGui::GetFont();
                gState->probedFontSize = ImGui::GetStyle().FontSizeBase;
                return;
            }
            if (!gState->drawn) {
                return;
            }
            std::ignore = gState->drawn->draw(charts::makeChartDrawConfig(gState->mode));
        };

        t->TestFunc = [](ImGuiTestContext* ctx) {
            LookAndFeel::mutableInstance().autoHideLegends = false; // the captures below need a legend that stays
            ctx->MouseMoveToPos(ImVec2(5.f, 5.f));

            auto& state                                           = *gState;
            "the default style draws the reference captures"_test = [&] {
                state.drawn = state.singleAxis.get();
                state.mode  = Mode::View;
                std::ignore = Pixels(ctx);
                captureScreenshot(*ctx, ImRect(kChartPos, kChartPos + kChartSize));
                state.drawn = state.twoAxes.get();
                state.mode  = Mode::Interaction;
                std::ignore = Pixels(ctx);
                captureScreenshot(*ctx, ImRect(kChartPos, kChartPos + kChartSize));
            };

            "an opaque plot background fills the plot area"_test = [&] {
                const auto plain   = drawAndCapture(ctx, *state.singleAxis, Mode::View, {});
                const auto magenta = drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([](ChartStyle& s) { s.plotBackground = kMagenta; }));
                expect(eq(plain->count(kWholeChart, isMagenta), 0UZ));
                expect(magenta->count(kWholeChart, isMagenta) > magenta->area(kWholeChart) / 2UZ) << "more than half of the chart is plot area";
            };

            "a transparent plot background shows the host's background"_test = [&] {
                state.hostBackground   = kMagenta;
                const auto plain       = drawAndCapture(ctx, *state.singleAxis, Mode::View, {});
                const auto transparent = drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([](ChartStyle& s) { s.plotBackground = ImVec4(0.f, 0.f, 0.f, 0.f); }));
                state.hostBackground.reset();
                expect(plain->count(kPlotInterior, isMagenta) < plain->area(kPlotInterior) / 10UZ) << "by default the plot covers the host";
                expect(transparent->count(kPlotInterior, isMagenta) > transparent->area(kPlotInterior) / 2UZ);
            };

            "a wider line covers proportionally more pixels"_test = [&] {
                const auto thin  = drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([](ChartStyle& s) { s.lineWidth = 1.f; }));
                const auto thick = drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([](ChartStyle& s) { s.lineWidth = 4.f; }));
                const auto nThin = thin->count(kPlotInterior, isVoltageGreen);
                expect(nThin > 500UZ) << fatal;
                expect(thick->count(kPlotInterior, isVoltageGreen) > 5UZ * nThin / 2UZ) << std::format("4 px line: {} green pixels, 1 px line: {}", thick->count(kPlotInterior, isVoltageGreen), nThin);
            };

            "a series takes its sink's line width unless the host's style sets one"_test = [&] {
                const auto thin                   = drawAndCapture(ctx, *state.singleAxis, Mode::View, {});
                state.voltage->metadata.lineWidth = 4.f;
                const auto thick                  = drawAndCapture(ctx, *state.singleAxis, Mode::View, {});
                const auto hostOverrides          = drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([](ChartStyle& s) { s.lineWidth = 1.f; }));
                state.voltage->metadata.lineWidth = 1.f;
                const auto nThin                  = thin->count(kPlotInterior, isVoltageGreen);
                expect(nThin > 500UZ) << fatal;
                expect(thick->count(kPlotInterior, isVoltageGreen) > 5UZ * nThin / 2UZ) << std::format("sink width 4: {} green pixels, sink width 1: {}", thick->count(kPlotInterior, isVoltageGreen), nThin);
                expect(hostOverrides->count(kPlotInterior, isVoltageGreen) < 6UZ * nThin / 5UZ) << std::format("host width 1 over sink width 4: {} green pixels, 1 px line: {}", hostOverrides->count(kPlotInterior, isVoltageGreen), nThin);
            };

            "grid alpha 0 removes the grid lines, alpha 1 makes them stronger"_test = [&] {
                const auto plain  = drawAndCapture(ctx, *state.singleAxis, Mode::View, {});
                const auto hidden = drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([](ChartStyle& s) { s.gridAlpha = 0.f; }));
                const auto opaque = drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([](ChartStyle& s) { s.gridAlpha = 1.f; }));
                expect(plain->greyLines(kPlotInterior) > 500UZ) << fatal << "the default grid is visible";
                expect(eq(hidden->greyLines(kPlotInterior), 0UZ));
                // ImPlot's grid is the axis text colour at alpha 0.25; alpha 1 stands out at least twice as far
                expect(opaque->meanGreyLineBrightness(kPlotInterior) - 15.0 > 2.0 * (plain->meanGreyLineBrightness(kPlotInterior) - 15.0)) << std::format("mean grid brightness {} at alpha 1, {} by default (background 15)", opaque->meanGreyLineBrightness(kPlotInterior), plain->meanGreyLineBrightness(kPlotInterior));
            };

            "axis alpha 0 hides the tick labels and the axis label"_test = [&] {
                const auto plain  = drawAndCapture(ctx, *state.singleAxis, Mode::View, {});
                const auto hidden = drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([](ChartStyle& s) { s.axisAlpha = 0.f; }));
                expect(plain->count(kLeftAxis, isWhite) > 100UZ) << fatal;
                expect(eq(hidden->count(kLeftAxis, isWhite), 0UZ));
            };

            "without axis colouring the second y axis is no longer drawn in its signal's colour"_test = [&] {
                const auto coloured = drawAndCapture(ctx, *state.twoAxes, Mode::Interaction, {});
                const auto neutral  = drawAndCapture(ctx, *state.twoAxes, Mode::Interaction, chartStyle([](ChartStyle& s) { s.colourAxesBySignal = false; }));
                expect(coloured->count(kRightAxis, isCurrentOrange) > 100UZ) << fatal;
                expect(eq(neutral->count(kRightAxis, isCurrentOrange), 0UZ));
                expect(neutral->count(kRightAxis, isWhite) > 100UZ) << "the labels are still drawn";
            };

            "the legend moves to the requested corner"_test = [&] {
                const auto northWest = drawAndCapture(ctx, *state.twoAxes, Mode::Interaction, {});
                const auto northEast = drawAndCapture(ctx, *state.twoAxes, Mode::Interaction, chartStyle([](ChartStyle& s) { s.legendLocation = ImPlotLocation_NorthEast; }));
                expect(northWest->count(kTopLeft, isWhite) > 100UZ) << fatal << "the legend's white text, top left by default";
                expect(northWest->count(kTopRight, isWhite) < 20UZ);
                expect(northEast->count(kTopLeft, isWhite) < 20UZ);
                expect(northEast->count(kTopRight, isWhite) > 100UZ);
            };

            "the legend panel is see-through at alpha 0 and opaque at alpha 1"_test = [&] {
                const auto seeThrough = drawAndCapture(ctx, *state.twoAxes, Mode::Interaction, chartStyle([](ChartStyle& s) {
                    s.plotBackground = kMagenta;
                    s.legendAlpha    = 0.f;
                }));
                const auto opaque     = drawAndCapture(ctx, *state.twoAxes, Mode::Interaction, chartStyle([](ChartStyle& s) {
                    s.plotBackground = kMagenta;
                    s.legendAlpha    = 1.f;
                }));
                expect(seeThrough->count(kLegendInside, isMagenta) > 100UZ);
                expect(eq(opaque->count(kLegendInside, isMagenta), 0UZ));
            };

            "an auto-hiding legend fades without movement in its plot and returns when the mouse moves there"_test = [&] {
                auto& look           = LookAndFeel::mutableInstance();
                look.autoHideLegends = true;
                gState->drawn        = state.twoAxes.get();
                gState->mode         = Mode::Interaction;
                auto& chart          = *state.twoAxes;
                test::waitUntil(ctx, "the legend has faded out", [&chart] { return chart.legendVisibility() <= 0.f; });
                ctx->MouseMoveToPos(ImVec2(6.f, 6.f));
                ctx->Yield();
                expect(eq(chart.legendVisibility(), 0.f)) << "movement outside the plot does not reveal it";
                ctx->MouseMoveToPos(ImVec2(kChartPos.x + 0.5f * kChartSize.x, kChartPos.y + 0.5f * kChartSize.y));
                test::waitUntil(ctx, "the legend has faded in", [&chart] { return chart.legendVisibility() >= 1.f; });
                expect(eq(chart.legendVisibility(), 1.f)) << "movement in the plot shows it";
                ctx->MouseMoveToPos(ImVec2(5.f, 5.f));
                look.autoHideLegends = false;
            };

            "the axis menu's placement and title choices are kept in the chart's axes entries, spelt as a .grc spells them"_test = [] {
                charts::XYChart chart;
                chart.setAxisPlacement(charts::AxisKind::Y, charts::AxisPlacement::Canvas, 1UZ);
                chart.setAxisShowTitle(charts::AxisKind::Y, false, 1UZ);
                chart.setAxisPlacement(charts::AxisKind::X, charts::AxisPlacement::None);
                expect(chart.axisDecoration(charts::AxisKind::Y, 1UZ).placement == charts::AxisPlacement::Canvas);
                expect(!chart.axisDecoration(charts::AxisKind::Y, 1UZ).showTitle);
                expect(chart.axisDecoration(charts::AxisKind::Y).placement == charts::AxisPlacement::Outside && chart.axisDecoration(charts::AxisKind::Y).showTitle) << "the first Y entry only holds the second's place";
                expect(chart.axisDecoration(charts::AxisKind::X).placement == charts::AxisPlacement::None);
                const auto axes = chart.ui_constraints.value.get_if<gr::TensorView<gr::pmt::Value>>("axes");
                expect(axes.has_value()) << fatal;
                std::size_t nY = 0UZ;
                for (const gr::pmt::Value& value : *axes) {
                    const auto entry = value.get_if<gr::property_map>();
                    if (!entry || entry->value_or<std::string_view>("axis", std::string_view{}) != std::string_view{"Y"}) {
                        continue;
                    }
                    if (nY == 1UZ) {
                        expect(eq(entry->value_or<std::string_view>("placement", std::string_view{}), std::string_view{"Canvas"})) << "the second Y entry holds the enum by its name";
                        const auto showTitle = entry->get_if<bool>("show_title");
                        expect(showTitle && !*showTitle) << "and the title as a boolean";
                    }
                    ++nY;
                }
                expect(eq(nY, 2UZ)) << "a placeholder and the second Y entry";
            };

            "a second Y axis on the canvas draws its labels on the plot, None draws none, and either leaves the plot the axis' room"_test = [&] {
                auto&      chart     = *state.twoAxes;
                const auto drawnWith = [&](charts::AxisPlacement placement) {
                    chart.setAxisPlacement(charts::AxisKind::Y, placement, 1UZ);
                    auto              pixels = drawAndCapture(ctx, chart, Mode::Interaction, {});
                    const ImPlotPlot* plot   = twoAxesPlot();
                    return std::pair{std::move(pixels), plot != nullptr ? plot->PlotRect.GetWidth() : 0.f};
                };
                const auto [outside, outsideWidth] = drawnWith(charts::AxisPlacement::Outside);
                const auto [canvas, canvasWidth]   = drawnWith(charts::AxisPlacement::Canvas);
                const auto [none, noneWidth]       = drawnWith(charts::AxisPlacement::None);
                chart.setAxisPlacement(charts::AxisKind::Y, charts::AxisPlacement::Outside, 1UZ);

                // outside, the axis takes at least its title's room: a text line and ImPlot's label padding
                expect(canvasWidth >= outsideWidth + ImGui::GetTextLineHeight() + ImPlot::GetStyle().LabelPadding.x) << std::format("the plot is {} px wide with the axis outside, {} on the canvas", outsideWidth, canvasWidth);
                expect(approx(noneWidth, canvasWidth, 1.f)) << std::format("{} px without the axis", noneWidth);
                // ground truth by construction: Canvas and None draw the same plot and traces, so only the labels tell them apart; a
                // label inks at least a digit's stroke, a text line high
                constexpr Region kInsideRight{.85f, .05f, .99f, .85f};
                const auto       onCanvas = canvas->count(kInsideRight, isCurrentOrange);
                const auto       bare     = none->count(kInsideRight, isCurrentOrange);
                expect(onCanvas > bare + static_cast<std::size_t>(ImGui::GetTextLineHeight())) << std::format("{} current-coloured pixels inside the right edge on the canvas, {} without the axis", onCanvas, bare);
            };

            "show_title false keeps an axis' ticks and labels outside and drops its title"_test = [&] {
                auto&             chart       = *state.twoAxes;
                const auto        titled      = drawAndCapture(ctx, chart, Mode::Interaction, {});
                const ImPlotPlot* plot        = twoAxesPlot();
                const bool        hadTitle    = plot != nullptr && plot->Axes[ImAxis_Y2].HasLabel();
                const float       titledWidth = plot != nullptr ? plot->PlotRect.GetWidth() : 0.f;
                chart.setAxisShowTitle(charts::AxisKind::Y, false, 1UZ);
                const auto untitled       = drawAndCapture(ctx, chart, Mode::Interaction, {});
                plot                      = twoAxesPlot();
                const bool  hasTitle      = plot != nullptr && plot->Axes[ImAxis_Y2].HasLabel();
                const bool  hasLabels     = plot != nullptr && plot->Axes[ImAxis_Y2].HasTickLabels();
                const float untitledWidth = plot != nullptr ? plot->PlotRect.GetWidth() : 0.f;
                const auto  labelCount    = plot != nullptr ? static_cast<std::size_t>(std::ranges::count_if(plot->Axes[ImAxis_Y2].Ticker.Ticks, &ImPlotTick::ShowLabel)) : 0UZ;
                chart.setAxisShowTitle(charts::AxisKind::Y, true, 1UZ);

                expect(hadTitle && !hasTitle) << "the title goes";
                expect(hasLabels) << "the tick labels stay";
                expect(untitledWidth >= titledWidth + ImGui::GetTextLineHeight()) << std::format("the title's text line goes to the plot: {} px wide, {} with the title", untitledWidth, titledWidth);
                expect(untitled->count(kRightAxis, isCurrentOrange) > labelCount * static_cast<std::size_t>(ImGui::GetTextLineHeight())) << "the labels outside, in the signal's colour, each at least a digit's stroke";
            };

            "an axis colour draws the tick labels, axis label and ticks in that colour"_test = [&] {
                const auto plain    = drawAndCapture(ctx, *state.singleAxis, Mode::View, {});
                const auto coloured = drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([](ChartStyle& s) { s.axisColour = kMagenta; }));
                expect(eq(plain->count(kLeftAxis, isMagenta), 0UZ));
                expect(coloured->count(kLeftAxis, isMagenta) > 200UZ) << std::format("{} magenta pixels left of the plot", coloured->count(kLeftAxis, isMagenta));
            };

            "a grid colour draws the grid lines in that colour, and the grid alpha still applies"_test = [&] {
                const auto plain    = drawAndCapture(ctx, *state.singleAxis, Mode::View, {});
                const auto coloured = drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([](ChartStyle& s) { s.gridColour = kMagenta; }));
                const auto hidden   = drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([](ChartStyle& s) {
                    s.gridColour = kMagenta;
                    s.gridAlpha  = 0.f;
                }));
                expect(eq(plain->count(kPlotInterior, isMagenta), 0UZ));
                expect(coloured->count(kPlotInterior, isMagenta) > 200UZ) << std::format("{} magenta pixels in the plot", coloured->count(kPlotInterior, isMagenta));
                expect(eq(hidden->count(kPlotInterior, isMagenta), 0UZ)) << "grid alpha 0 hides the coloured grid";
            };

            "a larger label size draws larger tick and axis labels"_test = [&] {
                const float baseSize = ImGui::GetStyle().FontSizeBase;
                const auto  atSize   = [&](float size) {
                    return drawAndCapture(ctx, *state.singleAxis, Mode::View, chartStyle([size](ChartStyle& s) {
                        s.axisColour    = kMagenta;
                        s.labelFontSize = size;
                    }));
                };
                const std::size_t normal = atSize(baseSize)->count(kWholeChart, isMagenta);
                const std::size_t large  = atSize(2.f * baseSize)->count(kWholeChart, isMagenta);
                expect(normal > 200UZ) << fatal;
                expect(large > 2UZ * normal) << std::format("glyph area grows with the square of the size: {} magenta pixels at twice the size, {} at the base size", large, normal);
            };

            "the label face and size are current while a chart draws, and its own smaller text uses them"_test = [&] {
                auto&         lnf  = LookAndFeel::mutableInstance();
                ImFont* const face = lnf.fontTiny();
                expect(face != nullptr && face != ImGui::GetFont()) << fatal << "a face other than the default";
                state.probedFont     = nullptr;
                state.fontProbeStyle = chartStyle([face](ChartStyle& s) {
                    s.labelFont     = face;
                    s.labelFontSize = 23.f;
                });
                test::waitUntil(ctx, "a frame probed the font", [&] { return state.probedFont != nullptr; });
                state.fontProbeStyle.reset();
                expect(state.probedFont == face);
                expect(eq(state.probedFontSize, 23.f));

                const auto defaultText = charts::chartTextFont(lnf.fontSmall());
                expect(defaultText.first == lnf.fontSmall() && defaultText.second == lnf.relativeFontSize(lnf.fontSmall())) << "unset: the small face at its relative size";
                lnf.chartStyle.labelFont     = face;
                lnf.chartStyle.labelFontSize = 23.f;
                const auto hostText          = charts::chartTextFont(lnf.fontSmall());
                lnf.chartStyle               = {};
                expect(hostText.first == face && hostText.second == 23.f) << "set: the host's face and size";
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "chart_style";
    TestApp app(options);
    app.initImGui();
    TestState state;
    gState = std::addressof(state);

    state.voltage    = makeSink("style_voltage", 0x00C000, "voltage", "V", 1.0, 0.0);
    state.current    = makeSink("style_current", 0xE04000, "current", "A", 2.0, 1.0);
    state.singleAxis = makeChart("single axis", {"style_voltage"}, false);
    state.twoAxes    = makeChart("two axes", {"style_voltage", "style_current"}, true);

    const bool result = app.runTests();
    std::ignore       = charts::SinkRegistry::instance().unregisterSink("style_voltage");
    std::ignore       = charts::SinkRegistry::instance().unregisterSink("style_current");
    return result ? 0 : 1;
}
