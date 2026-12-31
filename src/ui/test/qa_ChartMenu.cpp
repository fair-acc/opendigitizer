#include "ImGuiTestApp.hpp"
#include "TestSinks.hpp"

#include <boost/ut.hpp>

#include <gnuradio-4.0/meta/utils.hpp>

#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

using namespace gr::od;

using namespace boost;
using namespace boost::ut;

namespace {
using charts::AxisKind;
using charts::AxisPlacement;
using charts::AxisScale;
using charts::LabelFormat;

constexpr ImVec2      kChartPos{50.f, 50.f};
constexpr ImVec2      kChartSize{640.f, 400.f};
constexpr ImVec2      kChartCenter{kChartPos.x + kChartSize.x / 2.f, kChartPos.y + kChartSize.y / 2.f};
constexpr std::size_t kSampleCount = 400UZ;
constexpr float       kSampleRate  = 100.f;
constexpr double      kLowest      = 1.0; // the samples' range, positive for the logarithmic scales
constexpr double      kHighest     = 3.0;

template<typename E>
const char* enumValueName(E value) {
    return gr::meta::enumName(value).value_or("").data();
}

std::string sliderValueRef(std::string_view settingName) { return std::format("{}/{}", charts::detail::settingWidgetId(settingName), gr::od::detail::kSliderValueInputId); }

struct TestState {
    std::shared_ptr<SignalSink>              samples; // the registry does not keep the sinks
    std::shared_ptr<SignalSink>              spectra;
    std::unique_ptr<charts::XYChart>         xyChart;
    std::unique_ptr<charts::SpectrumDensity> densityChart;
    bool                                     showsDensity = false;
    std::size_t                              numXYCharts  = 0UZ;
    std::string                              removedChart;

    void resetXYChart() {
        showsDensity              = false;
        xyChart                   = std::make_unique<charts::XYChart>();
        xyChart->chart_name.value = std::format("xyChart{}", ++numXYCharts); // ImPlot keeps a plot's axes by its name
        xyChart->data_sinks.value = {std::string(samples->name())};
    }

    void setManualYRange(double min, double max) {
        xyChart->y_auto_scale.value[0] = false;
        xyChart->y_min.value[0]        = min;
        xyChart->y_max.value[0]        = max;
    }

    [[nodiscard]] bool isYRangeFittedToSamples() const {
        const double min    = xyChart->y_min.value[0];
        const double max    = xyChart->y_max.value[0];
        const double margin = kHighest - kLowest;
        return !xyChart->y_auto_scale.value[0] && min <= kLowest && max >= kHighest && min > kLowest - margin && max < kHighest + margin;
    }

    /// beside the plot, where the tick labels of the first Y axis are
    [[nodiscard]] ImVec2 positionOnYAxis(ImGuiTestContext* ctx) const {
        const auto findDrawnPlot = [this] { return ImPlot::GetCurrentContext()->Plots.GetByKey(xyChart->_lastDrawnPlotId); };
        test::waitUntil(ctx, "the chart has room for its Y axis", [findDrawnPlot] {
            const ImPlotPlot* plot = findDrawnPlot();
            return plot != nullptr && plot->AxesRect.Min.x < plot->PlotRect.Min.x;
        });
        const ImPlotPlot* plot = findDrawnPlot();
        if (plot == nullptr) {
            return {};
        }
        return {(plot->AxesRect.Min.x + plot->PlotRect.Min.x) / 2.f, plot->PlotRect.GetCenter().y};
    }
};

TestState* gState = nullptr;
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    static void waitForOpenPopups(ImGuiTestContext* ctx, int count) {
        test::waitUntil(ctx, std::format("{} popups are open", count), [count] { return ImGui::GetCurrentContext()->OpenPopupStack.Size == count; });
    }

    static void openMenuAndUseAsRef(ImGuiTestContext* ctx, ImVec2 position) {
        ctx->MouseMoveToPos(position);
        ctx->MouseClick(ImGuiMouseButton_Right);
        waitForOpenPopups(ctx, 1);
        ctx->SetRef(frontmostPopupId());
    }

    static void openSubmenuAndUseAsRef(ImGuiTestContext* ctx, const char* label) {
        ctx->ItemClick(test::itemRefAtAnyDepth(label).c_str());
        waitForOpenPopups(ctx, 2);
        ctx->SetRef(frontmostPopupId());
    }

    static void closeMenus(ImGuiTestContext* ctx) {
        ctx->PopupCloseAll();
        waitForOpenPopups(ctx, 0);
    }

    void registerTests() override {
        const auto drawChart = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(kChartPos);
            ImGui::SetNextWindowSize(kChartSize);
            imw::Window            window("Chart", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            const gr::property_map config = charts::makeChartDrawConfig(charts::ChartMode::Interaction);
            if (gState->showsDensity) {
                std::ignore = gState->densityChart->draw(config);
            } else if (gState->xyChart) {
                std::ignore = gState->xyChart->draw(config);
            }
        };

        ImGuiTest* axisTest = IM_REGISTER_TEST(engine(), "chart_menu", "axis menu");
        axisTest->GuiFunc   = drawChart;
        axisTest->TestFunc  = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            "the axis menu sets the scale, format, placement and title of the axis it was opened on"_test = [ctx] {
                using enum AxisScale;
                using enum AxisPlacement;
                gState->resetXYChart();
                const charts::XYChart& chart = *gState->xyChart;
                openMenuAndUseAsRef(ctx, gState->positionOnYAxis(ctx));
                captureScreenshot(*ctx, "//Chart");
                for (const AxisScale scale : {Log10, SymLog, Linear}) {
                    chooseComboOption(ctx, charts::detail::kScaleComboId, enumValueName(scale));
                    expect(chart.getAxisScale(AxisKind::Y) == scale) << enumValueName(scale);
                }
                for (const LabelFormat format : {LabelFormat::Scientific, LabelFormat::Metric, LabelFormat::Auto}) { // no `using enum`: its None is also a placement
                    chooseComboOption(ctx, charts::detail::kFormatComboId, enumValueName(format));
                    expect(chart.getAxisFormat(AxisKind::Y) == format) << enumValueName(format);
                }
                for (const AxisPlacement placement : {Canvas, None, Outside}) {
                    chooseComboOption(ctx, charts::detail::kPlacementComboId, enumValueName(placement));
                    expect(chart.axisDecoration(AxisKind::Y).placement == placement) << enumValueName(placement);
                }
                ctx->ItemClick(charts::detail::kShowTitleCheckboxLabel);
                expect(!chart.axisDecoration(AxisKind::Y).showTitle);
                ctx->ItemClick(charts::detail::kShowTitleCheckboxLabel);
                expect(chart.axisDecoration(AxisKind::Y).showTitle);
                expect(!chart.getAxisScale(AxisKind::X).has_value()) << "the X axis keeps its defaults";
                closeMenus(ctx);
            };

            "the wheel steps through the choices of a combo box and stops at either end"_test = [ctx] {
                using enum AxisPlacement;
                gState->resetXYChart();
                const auto placement = [] { return gState->xyChart->axisDecoration(AxisKind::Y).placement; };
                openMenuAndUseAsRef(ctx, gState->positionOnYAxis(ctx));
                ctx->MouseMove(charts::detail::kPlacementComboId);
                ctx->MouseWheelY(1.f);
                test::waitUntil(ctx, "the next choice is taken", [placement] { return placement() == Canvas; });
                ctx->MouseWheelY(-1.f);
                test::waitUntil(ctx, "the previous choice is taken", [placement] { return placement() == Outside; });
                ctx->MouseWheelY(-1.f);
                expect(placement() == Outside) << "there is no choice before the first";
                closeMenus(ctx);
            };

            "switching the automatic range off keeps the shown range, which the spinners then change"_test = [ctx] {
                gState->resetXYChart();
                const charts::XYChart& chart = *gState->xyChart;
                openMenuAndUseAsRef(ctx, gState->positionOnYAxis(ctx));
                expect(chart.y_auto_scale.value[0]) << fatal << "automatic by default";
                ctx->ItemClick(charts::detail::kAutoFitCheckboxId);
                expect(gState->isYRangeFittedToSamples()) << std::format("the samples' range is kept: {} to {}", chart.y_min.value[0], chart.y_max.value[0]);

                const double min = chart.y_min.value[0];
                const double max = chart.y_max.value[0];
                ctx->ItemClick(gr::od::detail::increaseLimitButtonLabel(gr::od::detail::kMaximumSpinnerId).c_str());
                expect(gt(chart.y_max.value[0], max));
                expect(eq(chart.y_min.value[0], min)) << "the other limit is kept";
                ctx->ItemClick(gr::od::detail::decreaseLimitButtonLabel(gr::od::detail::kMinimumSpinnerId).c_str());
                expect(lt(chart.y_min.value[0], min));

                ctx->ItemClick(charts::detail::kAutoFitCheckboxId);
                expect(chart.y_auto_scale.value[0]) << "automatic again";
                closeMenus(ctx);
            };

            "Fit once and a double click on the axis fit a manual range to the samples and leave it manual"_test = [ctx] {
                constexpr double kFarOutside = 100.0;
                gState->resetXYChart();
                gState->setManualYRange(-kFarOutside, kFarOutside);
                openMenuAndUseAsRef(ctx, gState->positionOnYAxis(ctx));
                ctx->ItemClick(charts::detail::kFitOnceButtonLabel);
                test::waitUntil(ctx, "the range is fitted from the menu", [] { return gState->isYRangeFittedToSamples(); });
                closeMenus(ctx);

                gState->resetXYChart();
                gState->setManualYRange(-kFarOutside, kFarOutside);
                ctx->MouseMoveToPos(gState->positionOnYAxis(ctx));
                ctx->MouseDoubleClick(ImGuiMouseButton_Left);
                test::waitUntil(ctx, "the range is fitted by the double click", [] { return gState->isYRangeFittedToSamples(); });
            };
        };

        ImGuiTest* chartTest = IM_REGISTER_TEST(engine(), "chart_menu", "chart menu");
        chartTest->GuiFunc   = drawChart;
        chartTest->TestFunc  = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            "the chart menu has a submenu per axis"_test = [ctx] {
                using enum AxisPlacement;
                gState->resetXYChart();
                openMenuAndUseAsRef(ctx, kChartCenter);
                openSubmenuAndUseAsRef(ctx, charts::detail::axisSubmenuLabel(AxisKind::Y, 0UZ).c_str());
                chooseComboOption(ctx, charts::detail::kPlacementComboId, enumValueName(Canvas));
                expect(gState->xyChart->axisDecoration(AxisKind::Y).placement == Canvas);
                expect(gState->xyChart->axisDecoration(AxisKind::X).placement == Outside);
                closeMenus(ctx);
            };

            "the history depth is set in samples or in seconds of the signal's sample rate"_test = [ctx] {
                using enum charts::HistoryUnit;
                gState->resetXYChart();
                const auto& history = gState->xyChart->n_history.value;
                openMenuAndUseAsRef(ctx, kChartCenter);

                chooseComboOption(ctx, charts::detail::kHistoryUnitComboId, enumValueName(samples));
                ctx->ItemInputValue(charts::detail::kHistoryValueInputId, "1000");
                expect(eq(history, gr::Size_t{1000U}));
                chooseComboOption(ctx, charts::detail::kHistoryUnitComboId, enumValueName(seconds));
                expect(eq(history, gr::Size_t{1000U})) << "another unit alone changes nothing";
                ctx->ItemInputValue(charts::detail::kHistoryValueInputId, "2");
                expect(eq(history, static_cast<gr::Size_t>(2.f * kSampleRate)));

                for (const charts::HistoryUnit unit : {seconds, samples}) {
                    chooseComboOption(ctx, charts::detail::kHistoryUnitComboId, enumValueName(unit));
                    const gr::Size_t before = history;
                    ctx->ItemClick(charts::detail::kIncreaseHistoryButtonLabel);
                    const gr::Size_t increased = history;
                    expect(gt(increased, before)) << enumValueName(unit);
                    ctx->ItemClick(charts::detail::kDecreaseHistoryButtonLabel);
                    expect(lt(history, increased)) << enumValueName(unit);
                }

                ctx->ItemInputValue(charts::detail::kHistoryValueInputId, "0");
                expect(gt(history, gr::Size_t{0U})) << "some history is always kept";
                closeMenus(ctx);
            };

            "the settings are edited by the widget of their type, within their limits"_test = [ctx] {
                gState->resetXYChart();
                const charts::XYChart& chart = *gState->xyChart;
                openMenuAndUseAsRef(ctx, kChartCenter);
                const bool showedGrid = chart.show_grid.value;
                ctx->ItemClick(charts::detail::settingWidgetId("show_grid").c_str());
                expect(eq(chart.show_grid.value, !showedGrid)) << "a boolean";
                chooseComboOption(ctx, charts::detail::settingWidgetId("error_style").c_str(), enumValueName(charts::ErrorStyle::bars));
                expect(chart.error_style.value == charts::ErrorStyle::bars) << "an enumeration";

                openSubmenuAndUseAsRef(ctx, charts::detail::kSettingsSubmenuLabel);
                captureScreenshot(*ctx, "//Chart");
                using HistoryCountLimits = std::remove_cvref_t<decltype(chart.max_history_count)>::LimitType;
                ctx->ItemInputValue(sliderValueRef("max_history_count").c_str(), "64");
                expect(eq(chart.max_history_count.value, gr::Size_t{64U})) << "an integer";
                ctx->ItemInputValue(sliderValueRef("max_history_count").c_str(), "100000");
                expect(eq(chart.max_history_count.value, static_cast<gr::Size_t>(HistoryCountLimits::MaxRange))) << "an integer beyond its limit";
                ctx->ItemInputValue(sliderValueRef("history_vertical_offset").c_str(), "2.5");
                expect(approx(chart.history_vertical_offset.value, 2.5f, 1e-3f)) << "a floating point number";

                const float updateRate = chart.update_rate.value;
                ctx->MouseMove(charts::detail::settingWidgetId("update_rate").c_str());
                ctx->MouseWheelY(1.f);
                test::waitUntil(ctx, "the wheel increases a setting", [&chart, updateRate] { return chart.update_rate.value > updateRate; });

                ctx->ItemInputValue(charts::detail::settingWidgetId("history_seconds").c_str(), "1.5");
                expect(approx(chart.history_seconds.value, 1.5f, 1e-3f)) << "a floating point number without limits";
                closeMenus(ctx);
                test::waitUntil(ctx, "the history depth follows the seconds", [&chart] { return chart.n_history.value == static_cast<gr::Size_t>(1.5f * kSampleRate); });
            };

            "colormaps and texts are settings too"_test = [ctx] {
                constexpr ImPlotColormap_ kColormap = ImPlotColormap_Plasma;
                constexpr const char*     kTargets  = "BlockA:setting";
                charts::SpectrumDensity&  chart     = *gState->densityChart;
                gState->showsDensity                = true;
                expect(chart.colormap.value != kColormap) << fatal << "the test chooses another colormap";
                openMenuAndUseAsRef(ctx, kChartCenter);
                chooseComboOption(ctx, charts::detail::settingWidgetId("colormap").c_str(), charts::detail::colormapOptionId(kColormap).c_str());
                expect(chart.colormap.value == kColormap);

                openSubmenuAndUseAsRef(ctx, charts::detail::kSettingsSubmenuLabel);
                ctx->ItemInputValue(charts::detail::settingWidgetId("range_min_targets").c_str(), kTargets);
                expect(eq(chart.range_min_targets.value, std::string(kTargets)));
                closeMenus(ctx);
                gState->showsDensity = false;
            };

            "Remove asks for the removal of the chart whose menu it is in"_test = [ctx] {
                gState->resetXYChart();
                charts::ChartRequests requests{.transmute = {}, .duplicate = {}, .remove = [](std::string_view chart) { gState->removedChart = chart; }};
                gr::on_scope_exit     restore = [previous = std::exchange(charts::gChartRequests, std::addressof(requests))] { charts::gChartRequests = previous; };
                openMenuAndUseAsRef(ctx, kChartCenter);
                ctx->ItemClick(test::itemRefAtAnyDepth(charts::detail::kRemoveChartMenuItemLabel).c_str());
                waitForOpenPopups(ctx, 0);
                expect(eq(gState->removedChart, std::string(gState->xyChart->unique_name)));
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "chart_menu";
    TestApp app(options);
    app.initImGui();

    TestState state;
    gState                             = std::addressof(state);
    state.samples                      = test::makeTestStreamingSink("chart_menu_samples");
    state.samples->metadata.sampleRate = kSampleRate;
    for (std::size_t i = 0UZ; i < kSampleCount; ++i) {
        const double phase = static_cast<double>(i) / static_cast<double>(kSampleCount - 1UZ);
        state.samples->pushSample(static_cast<double>(i) / static_cast<double>(kSampleRate), static_cast<float>(kLowest + phase * (kHighest - kLowest)));
    }
    std::ignore = charts::SinkRegistry::instance().registerSink(state.samples);

    state.spectra                        = test::makeTestDataSetSink("chart_menu_spectra");
    std::ignore                          = charts::SinkRegistry::instance().registerSink(state.spectra);
    state.densityChart                   = std::make_unique<charts::SpectrumDensity>();
    state.densityChart->chart_name.value = "density";
    state.densityChart->data_sinks.value = {std::string(state.spectra->name())};

    const bool result = app.runTests();
    state.densityChart.reset(); // its textures and those of the XYChart need the GL context
    state.xyChart.reset();
    gState = nullptr;
    return result ? 0 : 1;
}
