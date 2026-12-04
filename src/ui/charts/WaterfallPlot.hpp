#ifndef OPENDIGITIZER_CHARTS_WATERFALLPLOT_HPP
#define OPENDIGITIZER_CHARTS_WATERFALLPLOT_HPP

#include "Chart.hpp"
#include "SignalSink.hpp"
#include "SpectrumHelper.hpp"

#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockRegistry.hpp>

#include "../common/LookAndFeel.hpp"
#include "../common/TouchHandler.hpp"
#include <imgui.h>
#include <implot.h>

namespace gr::od::charts {

enum class WaterfallOrientation : int { Vertical = 0, Horizontal = 1 }; // time on Y (Vertical) or on X with frequency on Y (Horizontal)

struct WaterfallPlot : gr::Block<WaterfallPlot, gr::Drawable<gr::UICategory::Content, "ImGui">>, Chart {
    using Description = gr::Doc<"Scrolling spectrogram using a GPU ring-buffer texture with single-row updates.">;

    template<typename T, gr::meta::fixed_string description = "", typename... Arguments>
    using A = gr::Annotated<T, description, Arguments...>;

    static constexpr std::string_view kChartTypeName    = "WaterfallPlot";
    static constexpr SignalKind       kSupportedSignals = SignalKind::Dataset1D;

    A<std::string, "chart name", gr::Visible>              chart_name;
    A<std::string, "chart title">                          chart_title;
    A<std::vector<std::string>, "data sinks", gr::Visible> data_sinks  = {};
    A<bool, "show legend", gr::Visible>                    show_legend = false;
    A<bool, "show grid", gr::Visible>                      show_grid   = true;

    A<gr::Size_t, "history depth", gr::Visible, gr::Limits<16U, 4096U>>                                                                         n_history    = 256U;
    A<ImPlotColormap_, "colormap", gr::Visible>                                                                                                 colormap     = ImPlotColormap_Viridis;
    A<WaterfallOrientation, "orientation", gr::Visible, gr::Doc<"scroll axis: Vertical (time on Y) or Horizontal (time on X, frequency on Y)">> orientation  = WaterfallOrientation::Vertical;
    A<bool, "X auto-scale">                                                                                                                     x_auto_scale = true;
    A<bool, "Y auto-scale">                                                                                                                     y_auto_scale = true;
    A<double, "X-axis min">                                                                                                                     x_min        = std::numeric_limits<double>::lowest();
    A<double, "X-axis max">                                                                                                                     x_max        = std::numeric_limits<double>::max();
    A<double, "Y-axis min">                                                                                                                     y_min        = std::numeric_limits<double>::lowest();
    A<double, "Y-axis max">                                                                                                                     y_max        = std::numeric_limits<double>::max();

    RangeStyleSetting      range_style     = RangeStyle::hidden;
    RangeMinSetting        range_min       = std::numeric_limits<double>::quiet_NaN();
    RangeMaxSetting        range_max       = std::numeric_limits<double>::quiet_NaN();
    RangeMinWidthSetting   range_min_width = 0.0;
    RangeColorSetting      range_color     = 0U;
    RangeMinTargetsSetting range_min_targets;
    RangeMaxTargetsSetting range_max_targets;
    F0StyleSetting         f0_style = MarkerStyle::hidden;
    F0Setting              f0       = std::numeric_limits<double>::quiet_NaN();
    F0ColorSetting         f0_color = 0U;
    F0TargetsSetting       f0_targets;
    FollowInputsSetting    follow_inputs     = true;
    SnapToBinsSetting      snap_to_bins      = true;
    RangeLabelsSetting     show_range_labels = true;
    F0LabelsSetting        show_f0_labels    = true;

    GR_MAKE_REFLECTABLE(WaterfallPlot, chart_name, chart_title, data_sinks, show_legend, show_grid, n_history, colormap, orientation, x_auto_scale, y_auto_scale, x_min, x_max, y_min, y_max, range_style, range_min, range_max, range_min_width, range_color, range_min_targets, range_max_targets, f0_style, f0, f0_color, f0_targets, follow_inputs, snap_to_bins, show_range_labels, show_f0_labels);

    WaterfallBuffer              _waterfall;
    std::array<std::string, 6>   _unitStore{};
    std::size_t                  _lastPushedSampleCount = std::numeric_limits<std::size_t>::max();
    std::optional<FrequencySpan> _lastRenderInfo;

    void reset() { requestRenderReset(); }

    [[nodiscard]] std::optional<AxisScale> getAxisScale(AxisKind axis) const noexcept {
        if (auto cfg = parseAxisConfig(this->ui_constraints.value, axis)) {
            if (cfg->scale) {
                return cfg->scale;
            }
        }
        return (axis == AxisKind::Y) ? AxisScale::LinearReverse : AxisScale::Linear;
    }

    gr::work::Result work(std::size_t = std::numeric_limits<std::size_t>::max(), gr::device::DeviceContext& = gr::device::hostBackend()) noexcept { return {0UZ, 0UZ, gr::work::Status::OK}; }

    void settingsChanged(const gr::property_map& /*oldSettings*/, const gr::property_map& newSettings) { applyChartSettings(newSettings); }

    gr::work::Status draw(const gr::property_map& config = {}) {
        if (drawRequestedAxisStandaloneMenu(config)) {
            return gr::work::Status::OK;
        }
        [[maybe_unused]] auto [plotFlags, plotSize, showLegend, chartMode, showGrid, chartStyle] = prepareDrawPrologue(config);

        // the UI writes n_history directly, bypassing settingsChanged
        if (_pendingResizeTime == 0.0 && _waterfall.width() > 0) {
            _waterfall.resizeHistory(static_cast<std::size_t>(n_history));
        }

        if (_signalSinks.empty()) {
            drawEmptyPlot("No signals", plotFlags, plotSize, chartMode);
            return gr::work::Status::OK;
        }

        ImPlot::PushStyleColor(ImPlotCol_AxisGrid, contrastingGridColor(colormap.value));

        if (!TouchHandler<>::beginZoomablePlot(chart_name.value, plotSize, plotFlags)) {
            ImPlot::PopStyleColor();
            return gr::work::Status::OK;
        }

        setupAxes(plotSize, showGrid);

        const auto renderInfo = _waterfall.pushNewSpectra(_signalSinks, _lastPushedSampleCount, logFreqRange(parseAxisConfig(this->ui_constraints.value, AxisKind::X)), static_cast<std::size_t>(n_history), colormap.value, [&] { return effectiveColourRange(this->ui_constraints.value, _waterfall.scaleMin(), _waterfall.scaleMax()); });
        if (renderInfo) {
            _lastRenderInfo = renderInfo;
        }

        const bool      horizontal = orientation.value == WaterfallOrientation::Horizontal;
        const ImAxis    timeAxis   = horizontal ? ImAxis_X1 : ImAxis_Y1;
        const AxisScale timeScale  = getAxisScale(AxisKind::Y).value_or(AxisScale::LinearReverse);
        auto [tOldest, tNewest]    = _waterfall.rawTimeBounds();
        auto [timeLo, timeHi]      = timeAxisBounds(tOldest, tNewest, timeScale);

        if (!y_auto_scale.value) {
            ImPlot::SetupAxisLimits(timeAxis, y_min.value, y_max.value, ImPlotCond_Always);
        } else if (_waterfall.filledRows() > 0 && timeHi > timeLo) {
            ImPlot::SetupAxisLimits(timeAxis, timeLo, timeHi, ImPlotCond_Always);
        }

        setupFinish();
        collectDataExtentsThisFrame();

        plotLegendEntries();

        const bool newestLeading = (timeScale == AxisScale::LinearReverse);
        if (_lastRenderInfo && (renderInfo || _waterfall.filledRows() > 0)) {
            _waterfall.render(_lastRenderInfo->freqMin, _lastRenderInfo->freqMax, timeLo, timeHi, newestLeading, horizontal);
        }
        drawFrequencyMarkers(0UZ, horizontal ? ImAxis_Y1 : ImAxis_X1);

        tooltip::showPlotMouseTooltip();
        updateInteractions(chartMode);
        endPlotZoomablePlot();
        ImPlot::PopStyleColor();

        return gr::work::Status::OK;
    }

    void resetRenderState() { _waterfall.clear(); }

    /// function which indicates a mapping of data axes to how they are drawn, this is used to invert the graph axes depending on WaterfallOrientation
    [[nodiscard]] ImAxis plotAxisOf(AxisKind axis) const noexcept {
        const bool horizontal = orientation.value == WaterfallOrientation::Horizontal;
        return (axis == AxisKind::X) != horizontal ? ImAxis_X1 : ImAxis_Y1;
    }

    void setupAxes(const ImVec2& plotSize, bool showGrid) {
        // frequency keeps the "X" dashboard entry, time the "Y" entry; orientation only rotates which screen axis each uses
        const bool   horizontal = orientation.value == WaterfallOrientation::Horizontal;
        const ImAxis freqAxis   = horizontal ? ImAxis_Y1 : ImAxis_X1;
        const ImAxis timeAxis   = horizontal ? ImAxis_X1 : ImAxis_Y1;

        {
            const auto      dashCfg = parseAxisConfig(this->ui_constraints.value, true);
            const AxisScale scale   = dashCfg ? dashCfg->scale.value_or(AxisScale::Linear) : AxisScale::Linear;
            const auto      format  = dashCfg ? dashCfg->format : LabelFormat::MetricInline;

            const auto [minLimit, maxLimit] = axisLimits(x_auto_scale.value, x_min.value, x_max.value, dashCfg);

            auto [xQuantity, xUnit] = sinkAxisInfo(true);
            AxisCategory xCat{.quantity = xQuantity, .unit = xUnit};

            axis::setupAxis(freqAxis, xCat, format, axisLabelWidthOrDefault(dashCfg, defaultAxisLabelWidthFor(freqAxis, plotSize)), minLimit, maxLimit, 1, scale, _unitStore, showGrid, /*foreground=*/true, ImPlotCond_Always, nullptr, this->decorated(freqAxis, AxisKind::X));
        }

        // limits are set in draw() after the data push, so axis and image stay synchronised
        setupTimeAxis(timeAxis, getAxisScale(AxisKind::Y).value_or(AxisScale::LinearReverse), showGrid, this->decorated(timeAxis, AxisKind::Y));
    }
};

} // namespace gr::od::charts

#endif // OPENDIGITIZER_CHARTS_WATERFALLPLOT_HPP
