#ifndef OPENDIGITIZER_CHARTS_SPECTRUMVIEW_HPP
#define OPENDIGITIZER_CHARTS_SPECTRUMVIEW_HPP

#include "Chart.hpp"
#include "SignalSink.hpp"
#include "SpectrumHelper.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockRegistry.hpp>

#include "../common/LookAndFeel.hpp"
#include <imgui.h>
#include <implot.h>

namespace gr::od::charts {

enum class TopPaneMode : int {
    Spectrum = 0, // magnitude line traces (max/min hold, average)
    Density  = 1  // 2-D histogram heatmap
};

struct SpectrumView : gr::Block<SpectrumView, gr::Drawable<gr::UICategory::Content, "ImGui">>, Chart {
    using Description = gr::Doc<"Composite spectrum display: magnitude plot or density (top) + waterfall (bottom) with synchronised X-axis.">;

    template<typename T, gr::meta::fixed_string description = "", typename... Arguments>
    using A = gr::Annotated<T, description, Arguments...>;

    static constexpr std::string_view kChartTypeName    = "SpectrumView";
    static constexpr SignalKind       kSupportedSignals = SignalKind::Dataset1D;

    A<std::string, "chart name", gr::Visible>              chart_name;
    A<std::vector<std::string>, "data sinks", gr::Visible> data_sinks  = {};
    A<bool, "show legend", gr::Visible>                    show_legend = false;
    A<bool, "show grid", gr::Visible>                      show_grid   = true;

    A<TopPaneMode, "top pane mode", gr::Visible> top_pane_mode = TopPaneMode::Spectrum;

    A<bool, "show max hold", gr::Visible>                                                                                    show_max_hold    = true;
    A<bool, "show min hold", gr::Visible>                                                                                    show_min_hold    = true;
    A<bool, "show average", gr::Visible>                                                                                     show_average     = false;
    A<std::uint32_t, "trace color", gr::Visible, gr::Unit<"Color">, gr::Doc<"RGB colour for accumulated traces (0xRRGGBB)">> trace_color      = 0x8855BBU;
    A<gr::Size_t, "decay tau frames", gr::Doc<"exponential decay time constant in frames (0 = infinite hold)">>              decay_tau_frames = 100U;

    A<gr::Size_t, "amplitude bins", gr::Visible, gr::Limits<4U, 1024U>>                       amplitude_bins             = 256U;
    A<gr::Size_t, "histogram decay tau", gr::Doc<"histogram decay in frames (0 = infinite)">> histogram_decay_tau_frames = 100U;
    A<bool, "show current overlay", gr::Visible>                                              show_current_overlay       = true;

    A<gr::Size_t, "history depth", gr::Visible, gr::Limits<16U, 4096U>>                                                                                                               n_history             = 256U;
    A<ImPlotColormap_, "colormap", gr::Visible>                                                                                                                                       colormap              = ImPlotColormap_Viridis;
    A<DensityNormalisation, "density normalisation", gr::Visible, gr::Doc<"peak: a steady signal at full scale (p ← p (1 − 1/τ) + 1, → τ); maximum: the densest cell at full scale">> density_normalisation = DensityNormalisation::peak;

    A<float, "top pane ratio", gr::Limits<0.2f, 0.8f>, gr::Doc<"fraction of height for top pane">> top_pane_ratio = 0.4f;

    A<bool, "X auto-scale"> x_auto_scale = true;
    A<bool, "Y auto-scale"> y_auto_scale = true;
    A<double, "X-axis min"> x_min        = std::numeric_limits<double>::lowest();
    A<double, "X-axis max"> x_max        = std::numeric_limits<double>::max();
    A<double, "Y-axis min"> y_min        = -120.0;
    A<double, "Y-axis max"> y_max        = 0.0;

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

    GR_MAKE_REFLECTABLE(SpectrumView, chart_name, data_sinks, show_legend, show_grid, top_pane_mode, show_max_hold, show_min_hold, show_average, trace_color, decay_tau_frames, amplitude_bins, histogram_decay_tau_frames, show_current_overlay, n_history, colormap, density_normalisation, top_pane_ratio, x_auto_scale, y_auto_scale, x_min, x_max, y_min, y_max, range_style, range_min, range_max, range_min_width, range_color, range_min_targets, range_max_targets, f0_style, f0, f0_color, f0_targets, follow_inputs, snap_to_bins, show_range_labels, show_f0_labels);

    std::unordered_map<std::string, TraceAccumulator> _tracesPerSink;
    std::unordered_map<std::string, std::size_t>      _topPaneSampleCountPerSink;
    DensityHistogram                                  _density;
    WaterfallBuffer                                   _waterfall;
    std::size_t                                       _lastWaterfallSampleCount = std::numeric_limits<std::size_t>::max();
    std::array<float, 2UZ>                            _rowRatios                = {0.4f, 0.6f};
    std::array<std::string, 6UZ>                      _unitStore{};

    std::optional<FrequencySpan> _lastRenderInfo;
    ImPlotCond                   _sharedXCond = ImPlotCond_Once; // computed once per frame, shared across both panes
    double                       _topPaneYMin = -120.0;          // captured from the displayed top-pane Y-axis range
    double                       _topPaneYMax = 0.0;

    void reset() { requestRenderReset(); }

    gr::work::Result work(std::size_t = std::numeric_limits<std::size_t>::max(), gr::device::DeviceContext& = gr::device::hostBackend()) noexcept { return {0UZ, 0UZ, gr::work::Status::OK}; }

    void settingsChanged(const gr::property_map& /*oldSettings*/, const gr::property_map& newSettings) { applyChartSettings(newSettings); }

    void resetRenderState() {
        _tracesPerSink.clear();
        _topPaneSampleCountPerSink.clear();
        _lastWaterfallSampleCount = std::numeric_limits<std::size_t>::max();
        _density.reset();
        _waterfall.clear();
    }

    gr::work::Status draw(const gr::property_map& config = {}) {
        [[maybe_unused]] auto [plotFlags, plotSize, showLegend, chartMode, showGrid, chartStyle] = prepareDrawPrologue(config);

        if (_pendingResizeTime == 0.0 && _waterfall.width() > 0) {
            _waterfall.resizeHistory(static_cast<std::size_t>(n_history));
        }

        if (_signalSinks.empty()) {
            drawEmptyPlot("No signals", plotFlags, plotSize, chartMode);
            return gr::work::Status::OK;
        }

        _rowRatios[0] = top_pane_ratio;
        _rowRatios[1] = 1.0f - top_pane_ratio;

        // once for both panes: they share the x-axis via LinkAllX
        const auto [xMinLim, xMaxLim] = axisLimits(x_auto_scale.value, x_min.value, x_max.value, parseAxisConfig(this->ui_constraints.value, true));
        _sharedXCond                  = trackLimitsCond(true, xMinLim, xMaxLim);

        const auto& lnf                   = LookAndFeel::instance();
        const auto [labelFace, labelSize] = chartTextFont(lnf.fontSmall());
        imw::FontWithSize plotFont(labelFace, labelSize);

        ImPlotSubplotFlags subplotFlags = ImPlotSubplotFlags_LinkCols | ImPlotSubplotFlags_LinkAllX;
        auto               subplotId    = std::format("##combined_{}", chart_name.value);
        if (!ImPlot::BeginSubplots(subplotId.c_str(), 2, 1, plotSize, subplotFlags, _rowRatios.data())) {
            return gr::work::Status::OK;
        }

        drawTopPane(plotFlags, plotSize, showGrid, chartMode);
        drawBottomPane(plotFlags, plotSize, showGrid, chartMode);

        ImPlot::EndSubplots();
        return gr::work::Status::OK;
    }

    void drawTopPane(ImPlotFlags plotFlags, const ImVec2& plotSize, bool showGrid, ChartMode chartMode) {
        const bool   isDensity = (top_pane_mode.value == TopPaneMode::Density);
        const ImVec2 paneSize{plotSize.x, plotSize.y * _rowRatios[0]};

        ImGui::PushID("top");
        if (isDensity) {
            ImPlot::PushStyleColor(ImPlotCol_AxisGrid, contrastingGridColor(colormap.value));
        }

        ImPlot::PushStyleVar(ImPlotStyleVar_FitPadding, LookAndFeel::instance().chartStyle.spectrumFitPadding);
        _xDecorationEntryOffset = 1UZ; // the top pane's frequency axis repeats the waterfall's below it: hidden unless a second X entry says otherwise
        _x1DecorationFallback   = {.placement = AxisPlacement::None};
        if (ImPlot::BeginPlot("##spectrum", ImVec2(0, 0), plotFlags)) {
            setupSingleAxis(true, ImAxis_X1, paneSize, showGrid, LabelFormat::MetricInline, /*foreground=*/true, _sharedXCond);
            setupSingleAxis(false, ImAxis_Y1, paneSize, showGrid);
            setupFinish();

            if (isDensity) {
                drawDensitySignals();
            } else {
                drawSpectrumSignals(*this, _topPaneSampleCountPerSink);
            }
            drawFrequencyMarkers(0UZ);

            tooltip::showPlotMouseTooltip();
            updateInteractions(chartMode);

            auto yLimits = ImPlot::GetPlotLimits(ImAxis_X1, ImAxis_Y1).Y;
            _topPaneYMin = yLimits.Min;
            _topPaneYMax = yLimits.Max;

            ImPlot::EndPlot();
        }
        ImPlot::PopStyleVar();

        if (isDensity) {
            ImPlot::PopStyleColor();
        }
        ImGui::PopID();
    }

    void drawDensitySignals() {
        const auto logRange = logFreqRange(parseAxisConfig(this->ui_constraints.value, AxisKind::X));
        forEachValidSpectrum(_signalSinks, [&](const auto& sink, const SpectrumFrame& f) {
            const auto ampBins = static_cast<std::size_t>(amplitude_bins);
            double     effYMin = y_min.value;
            double     effYMax = y_max.value;

            const std::string sinkKey = std::string(sink.uniqueName());
            const std::size_t nNew    = consumeNewData(_topPaneSampleCountPerSink[sinkKey], sink.totalSampleCount());
            _density.accumulateAndPlot(f, nNew, logRange, ampBins, static_cast<double>(histogram_decay_tau_frames), effYMin, effYMax, colormap.value, density_normalisation);

            ImVec4 traceBase = sinkColor(trace_color);
            drawTraceOverlays(_tracesPerSink[sinkKey], f, nNew, static_cast<double>(decay_tau_frames), traceBase, show_max_hold, show_min_hold, show_average);

            if (show_current_overlay.value && sink.drawEnabled()) {
                plotTrace("##current", f.xValues, f.yValues, f.nBins, ImVec4(traceBase.x, traceBase.y, traceBase.z, 1.0f));
            }

            return false; // density display uses first valid sink only
        });
    }

    void drawBottomPane(ImPlotFlags plotFlags, const ImVec2& plotSize, bool showGrid, ChartMode chartMode) {
        const ImVec2 paneSize{plotSize.x, plotSize.y * _rowRatios[1]};

        ImGui::PushID("bottom");
        ImPlot::PushStyleColor(ImPlotCol_AxisGrid, contrastingGridColor(colormap.value));
        ImPlot::PushStyleVar(ImPlotStyleVar_FitPadding, LookAndFeel::instance().chartStyle.spectrumFitPadding);

        _xDecorationEntryOffset = 0UZ;
        _x1DecorationFallback   = {};
        if (ImPlot::BeginPlot("##waterfall", ImVec2(0, 0), plotFlags | ImPlotFlags_NoLegend)) {
            setupSingleAxis(true, ImAxis_X1, paneSize, showGrid, LabelFormat::MetricInline, /*foreground=*/true, _sharedXCond);
            setupTimeAxis(ImAxis_Y1, AxisScale::LinearReverse, showGrid);

            const auto renderInfo = _waterfall.pushNewSpectra(_signalSinks, _lastWaterfallSampleCount, logFreqRange(parseAxisConfig(this->ui_constraints.value, AxisKind::X)), static_cast<std::size_t>(n_history), colormap.value, [&] { return std::pair{_topPaneYMin, _topPaneYMax}; });
            if (renderInfo) {
                _lastRenderInfo = renderInfo;
            }

            auto [tOldest, tNewest] = _waterfall.rawTimeBounds();
            auto [yLo, yHi]         = timeAxisBounds(tOldest, tNewest, AxisScale::LinearReverse);

            if (_waterfall.filledRows() > 0 && yHi > yLo) {
                ImPlot::SetupAxisLimits(ImAxis_Y1, yLo, yHi, ImPlotCond_Always);
            }

            setupFinish();

            constexpr bool kNewestAtTop = true;
            if (_lastRenderInfo && (renderInfo || _waterfall.filledRows() > 0)) {
                _waterfall.render(_lastRenderInfo->freqMin, _lastRenderInfo->freqMax, yLo, yHi, kNewestAtTop);
            }
            drawFrequencyMarkers(1UZ);

            tooltip::showPlotMouseTooltip();
            drawContextMenu(chartMode, "SpectrumViewBottom");
            if (chartMode == ChartMode::Interaction) {
                acceptPlotDrop();
            }
            ImPlot::EndPlot();
        }

        ImPlot::PopStyleVar();
        ImPlot::PopStyleColor();
        ImGui::PopID();
    }
};

} // namespace gr::od::charts

#endif // OPENDIGITIZER_CHARTS_SPECTRUMVIEW_HPP
