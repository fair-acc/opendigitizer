#ifndef OPENDIGITIZER_CHARTS_CHART_HPP
#define OPENDIGITIZER_CHARTS_CHART_HPP

#include "SignalSink.hpp"
#include "SinkRegistry.hpp"

#include "../blocks/ToolbarBlock.hpp"
#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "../components/AutoHide.hpp"
#include "../components/ChoiceMenu.hpp"
#include "../components/ImGuiNotify.hpp"
#include "../components/StyledWidgets.hpp"
#include "../components/SwipeGesture.hpp"

#include <imgui.h>
#include <implot.h>
#include <implot_internal.h>

#include "../common/TouchHandler.hpp"

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockRegistry.hpp>
#include <gnuradio-4.0/PmtTypeHelpers.hpp>
#include <gnuradio-4.0/Tag.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gr::od::charts {

enum class XAxisMode : std::uint8_t { UtcTime, RelativeTime, SampleIndex };

enum class RangeStyle : std::uint8_t { hidden, lines, shaded, both };
enum class MarkerStyle : std::uint8_t { hidden, solid, dashed };
enum class ErrorStyle : std::uint8_t { none, bars, surface, combo }; // as ChartFX names them

using ErrorStyleSetting = gr::Annotated<ErrorStyle, "error style", gr::Visible, gr::Doc<"a signal's uncertainty: combo (bars while their caps do not overlap, else the surface y ± σ), bars, surface, or none (the line only); a signal without uncertainties is a line">>;

using RangeStyleSetting      = gr::Annotated<RangeStyle, "range style", gr::Visible, gr::Doc<"frequency range: hidden, lines, shaded or both">>;
using RangeMinSetting        = gr::Annotated<double, "range min", gr::Unit<"Hz">, gr::Doc<"input: the range's lower edge; NaN: the visible span, inset">>;
using RangeMaxSetting        = gr::Annotated<double, "range max", gr::Unit<"Hz">, gr::Doc<"input: the range's upper edge; NaN: the visible span, inset">>;
using RangeMinWidthSetting   = gr::Annotated<double, "range min width", gr::Unit<"Hz">, gr::Doc<"the dragged edges stay at least this far apart">>;
using RangeColorSetting      = gr::Annotated<std::uint32_t, "range color", gr::Visible, gr::Unit<"Color">, gr::Doc<"RGB colour of the range (0xRRGGBB); 0: LookAndFeel's orange">>;
using RangeMinTargetsSetting = gr::Annotated<std::string, "range min targets", gr::Doc<"'BlockA,BlockB:setting' the dragged lower edge is sent to, on release">>;
using RangeMaxTargetsSetting = gr::Annotated<std::string, "range max targets", gr::Doc<"'BlockA,BlockB:setting' the dragged upper edge is sent to, on release">>;
using F0StyleSetting         = gr::Annotated<MarkerStyle, "f0 style", gr::Visible, gr::Doc<"f0 marker: hidden, solid or dashed">>;
using F0Setting              = gr::Annotated<double, "f0", gr::Unit<"Hz">, gr::Doc<"input: the f0 marker; NaN: the range's centre">>;
using F0ColorSetting         = gr::Annotated<std::uint32_t, "f0 color", gr::Visible, gr::Unit<"Color">, gr::Doc<"RGB colour of f0 (0xRRGGBB); 0: LookAndFeel's orange">>;
using F0TargetsSetting       = gr::Annotated<std::string, "f0 targets", gr::Doc<"'BlockA,BlockB:setting' the dragged f0 is sent to, on release">>;
using FollowInputsSetting    = gr::Annotated<bool, "follow inputs", gr::Visible, gr::Doc<"true: range and f0 follow their inputs; a drag clears it">>;
using SnapToBinsSetting      = gr::Annotated<bool, "snap to bins", gr::Doc<"released handles move to the nearest frequency bin of the first sink">>;
using RangeLabelsSetting     = gr::Annotated<bool, "range labels", gr::Doc<"f₋ and f₊ with their frequencies on the axis">>;
using F0LabelsSetting        = gr::Annotated<bool, "f0 labels", gr::Doc<"f₀ with its frequency on the axis">>;

enum class AxisScale { Linear = 0, LinearReverse, Time, Log10, SymLog };

[[nodiscard]] inline double xOffset(AxisScale scale, double xFirst, double xLast) noexcept {
    switch (scale) {
    case AxisScale::Time: return 0.0;
    case AxisScale::LinearReverse: return xLast;
    default: return xFirst;
    }
}

enum class LabelFormat {
    Auto = 0,
    Metric,       // SI prefixes (k, M, G, etc.)
    MetricInline, // SI prefixes inline with value
    Scientific,
    None,
    Default
};

/// where an axis draws its ticks, tick labels and title: outside the plot (ImPlot's default), on the plot area at its edge
/// without the title (Canvas), or not at all (None), its range, zoom and grid kept
enum class AxisPlacement { Outside = 0, Canvas, None };

enum class HistoryUnit : int {
    seconds = 0, // time-based history depth (resolved via sample rate)
    samples = 1
};

[[nodiscard]] constexpr bool isXAxis(ImAxis axis) noexcept { return axis >= ImAxis_X1 && axis <= ImAxis_X3; }

enum class AxisKind { X = 0, Y, Z };

/// ImPlot has X1 to X3 and Y1 to Y3
inline constexpr std::size_t kMaxAxisCountOfKind = static_cast<std::size_t>(ImAxis_Y1 - ImAxis_X1);

[[nodiscard]] inline ImVec4 sinkColor(std::uint32_t rgb) { return ImGui::ColorConvertU32ToFloat4(rgbToImGuiABGR(rgb)); }

[[nodiscard]] inline float seriesLineWidth(const SignalSink& sink) { return LookAndFeel::instance().chartStyle.lineWidth.value_or(sink.lineWidth()); }

[[nodiscard]] inline std::string plotLabel(const SignalSink& sink) { return std::format("{}###{}", sink.signalName().empty() ? sink.name() : sink.signalName(), sink.uniqueName()); }

[[nodiscard]] inline std::string findSinkReference(const SignalSink& sink) {
    for (const std::string_view name : {sink.name(), sink.signalName()}) {
        if (name.empty()) {
            continue;
        }
        const auto matches = SinkRegistry::instance().findSinks([name](const auto& entry) { return entry.name() == name || entry.signalName() == name; });
        if (matches.size() == 1UZ && matches.front()->uniqueName() == sink.uniqueName()) {
            return std::string(name);
        }
    }
    return {};
}

struct AxisConfig {
    AxisKind                 axis = AxisKind::X;
    float                    min  = std::numeric_limits<float>::quiet_NaN();
    float                    max  = std::numeric_limits<float>::quiet_NaN();
    std::optional<AxisScale> scale;
    LabelFormat              format          = LabelFormat::Auto;
    AxisPlacement            placement       = AxisPlacement::Outside;
    bool                     showTitle       = true;
    float                    width           = std::numeric_limits<float>::quiet_NaN();
    float                    linearThreshold = std::numeric_limits<float>::quiet_NaN(); // SymLog: half-width of the linear band around zero, in axis units
    bool                     plotTags        = true;
};

[[nodiscard]] inline std::optional<AxisKind> axisKindOf(std::string_view name) noexcept {
    if (name == "X" || name == "x") {
        return AxisKind::X;
    }
    if (name == "Y" || name == "y") {
        return AxisKind::Y;
    }
    if (name == "Z" || name == "z") {
        return AxisKind::Z;
    }
    return std::nullopt;
}

inline constexpr float kDefaultAxisLabelWidth = std::numeric_limits<float>::max();

[[nodiscard]] inline float axisLabelWidthOrDefault(const std::optional<AxisConfig>& config, float defaultWidth = kDefaultAxisLabelWidth) noexcept { return config && std::isfinite(config->width) ? config->width : defaultWidth; }

[[nodiscard]] inline float defaultAxisLabelWidthFor(ImAxis axisId, const ImVec2& plotSize) noexcept {
    constexpr float kLabelBudgetFraction = 0.9f;
    const bool      isX                  = isXAxis(axisId);
    const float     axisExtent           = isX ? plotSize.x : plotSize.y;
    return std::isfinite(axisExtent) && axisExtent > 0.f ? axisExtent * kLabelBudgetFraction : kDefaultAxisLabelWidth;
}

struct LogFreqRange {
    double min;
    double max;
};

/// the [min, max] display range when `xCfg` is a Log10 axis with a finite, strictly positive range, else nullopt;
/// texture and surface spectrum charts re-bin a linear FFT onto log-spaced columns drawn over this range (buildLogBinnedRow)
[[nodiscard]] inline std::optional<LogFreqRange> logFreqRange(const std::optional<AxisConfig>& xCfg) {
    if (xCfg && xCfg->scale == AxisScale::Log10 && std::isfinite(xCfg->min) && std::isfinite(xCfg->max) && xCfg->min > 0.f) {
        return LogFreqRange{static_cast<double>(xCfg->min), static_cast<double>(xCfg->max)};
    }
    return std::nullopt;
}

[[nodiscard]] inline std::optional<AxisConfig> parseAxisConfig(const gr::property_map& constraints, AxisKind targetKind, std::size_t index = 0) {
    const auto axesVec = constraints.get_if<gr::TensorView<gr::pmt::Value>>("axes");
    if (!axesVec) {
        return std::nullopt;
    }

    std::size_t count = 0;
    for (const auto& axisPmt : *axesVec) {
        const auto axisMap = axisPmt.get_if<gr::property_map>();
        if (!axisMap) {
            continue;
        }
        const auto parsedKind = axisKindOf(axisMap->value_or<std::string_view>("axis", std::string_view{}));
        if (!parsedKind || *parsedKind != targetKind) {
            continue;
        }
        if (count != index) {
            ++count;
            continue;
        }

        AxisConfig cfg;
        cfg.axis = *parsedKind;
        // accept both integer and floating-point literals from the .grc (value_or<float> alone returns NaN on an int)
        if (auto it = axisMap->find("min"); it != axisMap->end()) {
            if (auto v = gr::pmt::convert_safely<float>(it->second); v) {
                cfg.min = *v;
            }
        }
        if (auto it = axisMap->find("max"); it != axisMap->end()) {
            if (auto v = gr::pmt::convert_safely<float>(it->second); v) {
                cfg.max = *v;
            }
        }
        if (const auto scale = axisMap->get_if<std::string_view>("scale")) {
            cfg.scale = magic_enum::enum_cast<AxisScale>(*scale, magic_enum::case_insensitive).value_or(AxisScale::Linear);
        }
        if (const auto format = axisMap->get_if<std::string_view>("format")) {
            cfg.format = magic_enum::enum_cast<LabelFormat>(*format, magic_enum::case_insensitive).value_or(LabelFormat::Auto);
        }
        if (const auto placement = axisMap->get_if<std::string_view>("placement")) {
            cfg.placement = magic_enum::enum_cast<AxisPlacement>(*placement, magic_enum::case_insensitive).value_or(AxisPlacement::Outside);
        }
        if (auto it = axisMap->find("width"); it != axisMap->end()) {
            if (auto v = gr::pmt::convert_safely<float>(it->second); v) {
                cfg.width = *v;
            }
        }
        if (auto it = axisMap->find("linear_threshold"); it != axisMap->end()) {
            if (auto v = gr::pmt::convert_safely<float>(it->second); v) {
                cfg.linearThreshold = *v;
            }
        }
        cfg.plotTags  = axisMap->value_or<bool>("plot_tags", true);
        cfg.showTitle = axisMap->value_or<bool>("show_title", true);
        return cfg;
    }
    return std::nullopt;
}

[[nodiscard]] inline std::optional<AxisConfig> parseAxisConfig(const gr::property_map& constraints, bool isX, std::size_t index = 0) { return parseAxisConfig(constraints, isX ? AxisKind::X : AxisKind::Y, index); }

struct AxisDecoration {
    AxisPlacement placement = AxisPlacement::Outside;
    bool          showTitle = true;
};

/// `cfg`'s decoration, `fallback` without an entry; an axis without labels (format None) has none on the canvas either
[[nodiscard]] inline AxisDecoration decorationOf(const std::optional<AxisConfig>& cfg, AxisDecoration fallback = {}) noexcept {
    if (!cfg) {
        return fallback;
    }
    return {.placement = cfg->placement == AxisPlacement::Canvas && cfg->format == LabelFormat::None ? AxisPlacement::None : cfg->placement, .showTitle = cfg->showTitle};
}

enum class ConstrainedWhen : std::uint8_t { autoScaled, always };

/// [min, max] of an axis: NaN (auto-fit) when auto-scaled, else the settings; the finite ui_constraints limits replace them when `constrainedWhen` holds
[[nodiscard]] inline std::array<double, 2> axisLimits(bool autoScaled, double settingMin, double settingMax, const std::optional<AxisConfig>& constraints, ConstrainedWhen constrainedWhen = ConstrainedWhen::autoScaled) {
    std::array<double, 2> limits = autoScaled ? std::array{std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()} : std::array{settingMin, settingMax};
    if (constraints && (autoScaled || constrainedWhen == ConstrainedWhen::always)) {
        if (std::isfinite(constraints->min)) {
            limits[0] = static_cast<double>(constraints->min);
        }
        if (std::isfinite(constraints->max)) {
            limits[1] = static_cast<double>(constraints->max);
        }
    }
    return limits;
}

[[nodiscard]] inline std::pair<double, double> effectiveColourRange(const gr::property_map& uiConstraints, double autoScaleMin, double autoScaleMax) {
    const auto z = parseAxisConfig(uiConstraints, AxisKind::Z);
    return {z && std::isfinite(z->min) ? static_cast<double>(z->min) : autoScaleMin, z && std::isfinite(z->max) ? static_cast<double>(z->max) : autoScaleMax};
}

[[nodiscard]] inline std::string labelWithUnit(std::string_view name, std::string_view unit) { return unit.empty() ? std::string(name) : std::format("{} [{}]", name, unit); }

struct AxisCategory {
    std::string   quantity;
    std::string   unit;
    std::uint32_t color = 0xFFFFFFFF; // of the axis labels and ticks
    AxisScale     scale = AxisScale::Linear;

    [[nodiscard]] bool matches(std::string_view q, std::string_view u) const noexcept { return quantity == q && unit == u; }

    [[nodiscard]] std::string buildLabel() const { return quantity.empty() ? unit : labelWithUnit(quantity, unit); }
};

namespace axis {

template<typename Result>
inline int enforceNullTerminate(char* buff, int size, const Result& result) {
    if ((result.out - buff) < static_cast<std::ptrdiff_t>(size)) {
        *result.out = '\0';
    } else if (size > 0) {
        buff[size - 1] = '\0';
    }
    return static_cast<int>(result.out - buff);
}

inline constexpr std::string_view boundedStringView(const char* ptr, std::size_t maxLength) {
    if (!ptr) {
        return "";
    }
    for (std::size_t i = 0UZ; i < maxLength; ++i) {
        if (ptr[i] == '\0') {
            return std::string_view(ptr, i);
        }
    }
    return "";
}

inline int formatMetric(double value, char* buff, int size, void* data) {
    constexpr std::array<double, 11UZ>      kScales{1e15, 1e12, 1e9, 1e6, 1e3, 1.0, 1e-3, 1e-6, 1e-9, 1e-12, 1e-15};
    constexpr std::array<const char*, 11UZ> kPrefixes{"P", "T", "G", "M", "k", "", "m", "u", "n", "p", "f"};
    constexpr std::size_t                   kMaxUnitLength = 10UZ;

    const std::string_view unit = boundedStringView(static_cast<const char*>(data), kMaxUnitLength);
    if (value == 0.0) {
        return enforceNullTerminate(buff, size, std::format_to_n(buff, static_cast<std::ptrdiff_t>(size), "0{}", unit));
    }
    if (!std::isfinite(value)) {
        return enforceNullTerminate(buff, size, std::format_to_n(buff, static_cast<std::ptrdiff_t>(size), "{:g}{}", value, unit));
    }

    std::string_view prefix      = kPrefixes.back();
    double           scaledValue = value / kScales.back();

    for (auto [scale, p] : std::views::zip(kScales, kPrefixes)) {
        if (std::abs(value) >= scale) {
            scaledValue = value / scale;
            prefix      = p;
            break;
        }
    }

    return enforceNullTerminate(buff, size, std::format_to_n(buff, static_cast<std::ptrdiff_t>(size), "{:g}{}{}", scaledValue, prefix, unit));
}

inline std::string formatMinimalScientific(double value, int maxDecimals = 2) {
    if (value == 0.0) {
        return "0";
    }
    if (!std::isfinite(value)) {
        return std::format("{}", value);
    }

    int          exponent = static_cast<int>(std::floor(std::log10(std::abs(value))));
    double       mantissa = value / std::pow(10.0, exponent);
    const double scale    = std::pow(10.0, maxDecimals);
    mantissa              = std::round(mantissa * scale) / scale;
    if (std::abs(mantissa) >= 10.0) {
        mantissa /= 10.0;
        ++exponent;
    }

    std::string mantissaStr = std::format("{:.{}f}", mantissa, maxDecimals);
    while (!mantissaStr.empty() && mantissaStr.back() == '0') {
        mantissaStr.pop_back();
    }
    if (!mantissaStr.empty() && mantissaStr.back() == '.') {
        mantissaStr.pop_back();
    }
    if (exponent == 0) {
        return mantissaStr;
    }
    return std::format("{}E{}", mantissaStr, exponent);
}

inline int formatScientific(double value, char* buff, int size, void* data) {
    constexpr std::size_t  kMaxUnitLength = 10UZ;
    const std::string_view unit           = boundedStringView(static_cast<const char*>(data), kMaxUnitLength);

    if (value == 0.0) {
        return enforceNullTerminate(buff, size, std::format_to_n(buff, static_cast<std::ptrdiff_t>(size), "0{}", unit));
    }
    const double absVal = std::abs(value);
    if (absVal >= 1e-3 && absVal < 10000.0) {
        return enforceNullTerminate(buff, size, std::format_to_n(buff, static_cast<std::ptrdiff_t>(size), "{:.3g}{}", value, unit));
    } else {
        return enforceNullTerminate(buff, size, std::format_to_n(buff, static_cast<std::ptrdiff_t>(size), "{}{}", formatMinimalScientific(value), unit));
    }
}

inline int formatDefault(double value, char* buff, int size, void* data) {
    constexpr std::size_t  kMaxUnitLength = 10UZ;
    const std::string_view unit           = boundedStringView(static_cast<const char*>(data), kMaxUnitLength);

    if (value == 0.0) {
        return enforceNullTerminate(buff, size, std::format_to_n(buff, static_cast<std::ptrdiff_t>(size), "0{}", unit));
    }
    return enforceNullTerminate(buff, size, std::format_to_n(buff, static_cast<std::ptrdiff_t>(size), "{:g}{}", value, unit));
}

inline std::string truncateLabel(std::string_view original, float availableWidth) {
    if (!std::isfinite(availableWidth) || availableWidth <= 0.f) {
        return std::string(original);
    }
    const float textWidth = ImGui::CalcTextSize(original.data()).x;
    if (textWidth <= availableWidth) {
        return std::string(original);
    }
    const float ellipsisWidth = ImGui::CalcTextSize("...").x;
    if (availableWidth <= ellipsisWidth + 1.f) {
        return "...";
    }
    const float       scaleFactor  = (availableWidth - ellipsisWidth) / std::max(1.f, textWidth);
    const std::size_t fitCharCount = static_cast<std::size_t>(std::floor(scaleFactor * static_cast<float>(original.size())));
    return std::format("...{}", original.substr(original.size() - fitCharCount));
}

// the bi-symmetric logarithm sign(v) log10(1 + |v|/c): linear within about ±c, logarithmic beyond, for data spanning decades on both sides of zero.
// ImPlot's own SymLog fixes c at about 1.
// After J. B. W. Webber, "A bi-symmetric log transformation for wide-range data," Meas. Sci. Technol., vol. 24, no. 2, p. 027001, 2013.
[[nodiscard]] inline double symLogForward(double value, void* linearThreshold) noexcept {
    const double c = *static_cast<const double*>(linearThreshold);
    return std::copysign(std::log10(1.0 + std::abs(value) / c), value);
}

[[nodiscard]] inline double symLogInverse(double value, void* linearThreshold) noexcept {
    const double c = *static_cast<const double*>(linearThreshold);
    return std::copysign(c * (std::pow(10.0, std::abs(value)) - 1.0), value);
}

// peak detect: each pixel column's min and max in arrival order, which keeps traces of hundreds of thousands of samples interactive
inline void reduceToColumns(std::vector<double>& x, std::vector<double>& y, std::size_t columns) {
    if (columns == 0UZ || x.size() != y.size() || x.size() <= 2UZ * columns) {
        return;
    }
    const std::size_t perColumn = (x.size() + columns - 1UZ) / columns; // at least three, so writing two a column never overtakes reading
    std::size_t       kept      = 0UZ;
    for (std::size_t from = 0UZ; from < x.size(); from += perColumn) {
        const auto column              = std::span(y).subspan(from, std::min(perColumn, y.size() - from));
        const auto [smallest, largest] = std::ranges::minmax_element(column);
        const std::size_t first        = from + static_cast<std::size_t>(std::min(smallest, largest) - column.begin());
        const std::size_t second       = from + static_cast<std::size_t>(std::max(smallest, largest) - column.begin());
        for (const std::size_t index : {first, second}) {
            x[kept] = x[index];
            y[kept] = y[index];
            ++kept;
        }
    }
    x.resize(kept);
    y.resize(kept);
}

/// the band y ± σ a chart draws: one entry per point while there are no more points than pixel `columns`,
/// else one per column, its lowest y − σ and highest y + σ at its first point's x, so no excursion disappears
struct ErrorBand {
    std::vector<double> x;
    std::vector<double> lower;
    std::vector<double> upper;
    bool                perPoint = true; // false: one entry per pixel column
};

[[nodiscard]] inline ErrorBand errorBand(std::span<const double> x, std::span<const double> y, std::span<const double> sigma, std::size_t columns) {
    const std::size_t n        = std::min({x.size(), y.size(), sigma.size()});
    const bool        perPoint = columns == 0UZ || n <= columns;
    const std::size_t step     = perPoint ? 1UZ : (n + columns - 1UZ) / columns;
    ErrorBand         band{.x = {}, .lower = {}, .upper = {}, .perPoint = perPoint};
    for (std::size_t from = 0UZ; from < n; from += step) {
        double lower = std::numeric_limits<double>::infinity();
        double upper = -std::numeric_limits<double>::infinity();
        for (std::size_t i = from; i < std::min(from + step, n); ++i) {
            lower = std::min(lower, y[i] - sigma[i]);
            upper = std::max(upper, y[i] + sigma[i]);
        }
        band.x.push_back(x[from]);
        band.lower.push_back(lower);
        band.upper.push_back(upper);
    }
    return band;
}

[[nodiscard]] constexpr bool capsOverlap(double firstPixel, double lastPixel, std::size_t n, double capWidthPixels) noexcept { //
    return n >= 2UZ && std::abs(lastPixel - firstPixel) / static_cast<double>(n - 1UZ) < capWidthPixels;
}

struct ErrorDrawing {
    bool surface = false;
    bool bars    = false;
};

/// needs a current ImPlot plot: combo compares the caps with the points' pixel spacing
[[nodiscard]] inline ErrorDrawing errorDrawing(const ErrorBand& band, ErrorStyle style) {
    switch (style) {
    case ErrorStyle::none: return {.surface = false, .bars = false};
    case ErrorStyle::bars: return {.surface = false, .bars = true};
    case ErrorStyle::surface: return {.surface = true, .bars = false};
    case ErrorStyle::combo: break;
    }
    const bool overlap = !band.x.empty() && capsOverlap(static_cast<double>(ImPlot::PlotToPixels(band.x.front(), 0.0).x), static_cast<double>(ImPlot::PlotToPixels(band.x.back(), 0.0).x), band.x.size(), static_cast<double>(ImPlot::GetStyle().ErrorBarSize));
    return {.surface = overlap, .bars = !overlap};
}

/// the current plot's width in pixel columns
[[nodiscard]] inline std::size_t plotColumns() { return static_cast<std::size_t>(std::max(ImPlot::GetPlotSize().x, 0.f)); }

/// the pixel columns from x `first` to `last` in the current plot: more than the plot's own when zoomed in
[[nodiscard]] inline std::size_t spannedColumns(double first, double last) {
    const double pixels = std::abs(static_cast<double>(ImPlot::PlotToPixels(last, 0.0).x) - static_cast<double>(ImPlot::PlotToPixels(first, 0.0).x));
    return std::isfinite(pixels) ? static_cast<std::size_t>(std::clamp(std::ceil(pixels), 1.0, 1e9)) : plotColumns(); // a log axis' 0
}

/// `colour` fades by the look's errorBarAlpha
inline void plotErrorBars(const char* label, std::span<const double> x, std::span<const double> y, std::span<const double> error, ImVec4 colour, float lineWidth, ImPlotErrorBarsFlags flags = 0) {
    colour.w *= LookAndFeel::instance().chartStyle.errorBarAlpha;
    ImPlot::SetNextErrorBarStyle(colour, IMPLOT_AUTO, lineWidth);
    ImPlot::PlotErrorBars(label, x.data(), y.data(), error.data(), static_cast<int>(std::min({x.size(), y.size(), error.size()})), flags);
}

/// bars of a decimated band span their pixel column
inline void drawErrorBand(const ErrorBand& band, ErrorStyle style, ImVec4 colour, float lineWidth, std::string_view uniqueName) {
    const auto&        look    = LookAndFeel::instance().chartStyle;
    const int          count   = static_cast<int>(band.x.size());
    const ErrorDrawing drawing = errorDrawing(band, style);
    if (count == 0) {
        return;
    }
    if (drawing.surface) {
        ImPlot::SetNextFillStyle(colour, look.errorSurfaceAlpha);
        ImPlot::PlotShaded(std::format("##{}_error_surface", uniqueName).c_str(), band.x.data(), band.lower.data(), band.upper.data(), count);
    }
    if (drawing.bars) {
        std::vector<double> centre(band.x.size());
        std::vector<double> halfWidth(band.x.size());
        std::ranges::transform(band.lower, band.upper, centre.begin(), [](double lower, double upper) { return 0.5 * (lower + upper); });
        std::ranges::transform(band.lower, band.upper, halfWidth.begin(), [](double lower, double upper) { return 0.5 * (upper - lower); });
        plotErrorBars(std::format("##{}_error_bars", uniqueName).c_str(), band.x, centre, halfWidth, colour, lineWidth);
    }
}

// 0 and ±c, ±10c, ±100c ... up to `maxMagnitude`: ImPlot's locator for a custom scale places linear ticks
[[nodiscard]] inline std::vector<double> symLogDecadeTicks(double linearThreshold, double maxMagnitude) {
    std::vector<double> ticks{0.0};
    const double        decadesAboveThreshold = std::log10(maxMagnitude / linearThreshold) + 1e-9;
    for (int exponent = 0; exponent <= decadesAboveThreshold; ++exponent) {
        const double decade = linearThreshold * std::pow(10.0, exponent);
        ticks.insert(ticks.begin(), -decade);
        ticks.push_back(decade);
    }
    return ticks;
}

inline void setupAxis(ImAxis axisId, const std::optional<AxisCategory>& category, LabelFormat format, float axisWidth, double minLimit, double maxLimit, std::size_t nTotalAxes, AxisScale scaleOverride, std::array<std::string, 6UZ>& unitStringStorage, bool showGrid = true, bool foreground = false, ImPlotCond limitsCond = ImPlotCond_Always, const double* symLogLinearThreshold = nullptr, AxisDecoration decoration = {}) {
    if (!category.has_value()) {
        return;
    }

    const bool      isX       = isXAxis(axisId);
    const bool      finiteMin = std::isfinite(minLimit);
    const bool      finiteMax = std::isfinite(maxLimit);
    const AxisScale scale     = scaleOverride;

    ImPlotAxisFlags flags = showGrid ? ImPlotAxisFlags_None : ImPlotAxisFlags_NoGridLines;
    if (foreground) {
        flags |= ImPlotAxisFlags_Foreground;
    }
    if (finiteMin && !finiteMax) {
        flags |= ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_RangeFit | ImPlotAxisFlags_LockMin;
    } else if (!finiteMin && finiteMax) {
        flags |= ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_RangeFit | ImPlotAxisFlags_LockMax;
    } else if (!finiteMin && !finiteMax) {
        flags |= ImPlotAxisFlags_AutoFit;
    }

    if ((axisId == ImAxis_X2) || (axisId == ImAxis_X3) || (axisId == ImAxis_Y2) || (axisId == ImAxis_Y3)) {
        flags |= ImPlotAxisFlags_Opposite;
    }

    bool              pushedColor = false;
    const ChartStyle& chartStyle  = LookAndFeel::instance().chartStyle;
    if ((nTotalAxes > 1) && !isX && chartStyle.colourAxesBySignal) {
        ImVec4 col = sinkColor(category->color);
        if (chartStyle.axisAlpha) {
            col.w = *chartStyle.axisAlpha;
        }
        ImPlot::PushStyleColor(ImPlotCol_AxisText, col);
        ImPlot::PushStyleColor(ImPlotCol_AxisTick, col);
        pushedColor = true;
    }

    const bool outside = decoration.placement == AxisPlacement::Outside;
    if (format == LabelFormat::None) {
        flags |= ImPlotAxisFlags_NoTickLabels;
    }
    if (!outside) { // Canvas: drawCanvasAxes draws them on the plot area
        flags |= ImPlotAxisFlags_NoTickLabels | ImPlotAxisFlags_NoTickMarks;
    }

    const std::string label = (scale == AxisScale::Time) || (format == LabelFormat::MetricInline) || (format == LabelFormat::None) || !outside || !decoration.showTitle ? "" : truncateLabel(category->buildLabel(), axisWidth);
    ImPlot::SetupAxis(axisId, label.c_str(), flags);

    if (scale != AxisScale::Time) {
        constexpr std::array kMetricUnits{"s", "m", "A", "K", "V", "g", "eV", "Hz"};
        constexpr std::array kLinearUnits{"dB"};
        const std::string&   unit = category->unit;

        switch (format) {
        case LabelFormat::Auto:
            if (std::ranges::contains(kMetricUnits, unit)) {
                ImPlot::SetupAxisFormat(axisId, formatMetric, nullptr);
            } else if (std::ranges::contains(kLinearUnits, unit)) {
                ImPlot::SetupAxisFormat(axisId, formatDefault, nullptr);
            } else if (isX) {
                constexpr const char* kStr = "s";
                ImPlot::SetupAxisFormat(axisId, formatMetric, const_cast<void*>(static_cast<const void*>(kStr)));
            } else {
                ImPlot::SetupAxisFormat(axisId, formatScientific, nullptr);
            }
            break;
        case LabelFormat::Metric: ImPlot::SetupAxisFormat(axisId, formatMetric, nullptr); break;
        case LabelFormat::MetricInline: {
            unitStringStorage[static_cast<std::size_t>(axisId)] = unit;
            ImPlot::SetupAxisFormat(axisId, formatMetric, const_cast<void*>(static_cast<const void*>(unitStringStorage[static_cast<std::size_t>(axisId)].c_str())));
        } break;
        case LabelFormat::Scientific: ImPlot::SetupAxisFormat(axisId, formatScientific, nullptr); break;
        case LabelFormat::None: break;
        case LabelFormat::Default:
        default: ImPlot::SetupAxisFormat(axisId, formatDefault, nullptr);
        }
    }

    switch (scale) {
    case AxisScale::Log10: ImPlot::SetupAxisScale(axisId, ImPlotScale_Log10); break;
    case AxisScale::SymLog: {
        if (symLogLinearThreshold == nullptr || !std::isfinite(*symLogLinearThreshold) || *symLogLinearThreshold <= 0.0) {
            ImPlot::SetupAxisScale(axisId, ImPlotScale_SymLog);
            break;
        }
        ImPlot::SetupAxisScale(axisId, symLogForward, symLogInverse, const_cast<double*>(symLogLinearThreshold));
        constexpr double kDecadesWhenAutoScaled = 12.0;
        const double     maxMagnitude           = finiteMin && finiteMax ? std::max(std::abs(minLimit), std::abs(maxLimit)) : *symLogLinearThreshold * std::pow(10.0, kDecadesWhenAutoScaled);
        const auto       ticks                  = symLogDecadeTicks(*symLogLinearThreshold, maxMagnitude);
        // labelled here with the axis' own formatter: without labels ImPlot hands a formatter that has no data its default "%g" instead, which the formatters above would print as a unit
        const ImPlotAxis&        plotAxis = ImPlot::GetCurrentPlot()->Axes[axisId];
        std::vector<std::string> labels;
        labels.reserve(ticks.size());
        for (const double tick : ticks) {
            std::array<char, 32UZ> tickText{};
            if (plotAxis.Formatter != nullptr) {
                plotAxis.Formatter(tick, tickText.data(), static_cast<int>(tickText.size()), plotAxis.FormatterData);
            } else {
                std::snprintf(tickText.data(), tickText.size(), "%g", tick);
            }
            labels.emplace_back(tickText.data());
        }
        std::vector<const char*> labelPointers;
        std::ranges::transform(labels, std::back_inserter(labelPointers), &std::string::c_str);
        ImPlot::SetupAxisTicks(axisId, ticks.data(), static_cast<int>(ticks.size()), labelPointers.data());
    } break;
    case AxisScale::Time:
        ImPlot::GetStyle().UseISO8601     = true;
        ImPlot::GetStyle().Use24HourClock = true;
        ImPlot::SetupAxisScale(axisId, ImPlotScale_Time);
        break;
    default: ImPlot::SetupAxisScale(axisId, ImPlotScale_Linear); break;
    }

    if (finiteMin && finiteMax) {
        ImPlot::SetupAxisLimits(axisId, minLimit, maxLimit, limitsCond);
    } else if (finiteMin || finiteMax) {
        ImPlotAxis& axis = ImPlot::GetCurrentPlot()->Axes[axisId]; // the locked end is set, not kept from an earlier range of the same plot ID
        if (finiteMin) {
            axis.SetRange(minLimit, std::max(axis.Range.Max, minLimit + 1.0));
        } else {
            axis.SetRange(std::min(axis.Range.Min, maxLimit - 1.0), maxLimit);
        }
        const double minConstraint = finiteMin ? minLimit : -std::numeric_limits<double>::infinity();
        const double maxConstraint = finiteMax ? maxLimit : +std::numeric_limits<double>::infinity();
        ImPlot::SetupAxisLimitsConstraints(axisId, minConstraint, maxConstraint);
    }

    if (pushedColor) {
        ImPlot::PopStyleColor(2);
    }
}

/// the ticks and tick labels of the axes placed on the Canvas, drawn on the plot area as ImPlot would draw them outside (its
/// ticks, which it labels, its colours); the first such axis on a side sits at the plot's edge, each further one a column
/// or row inward. Call while the plot is open, after the signals, so the labels lie on top of them.
inline void drawCanvasAxes(const std::array<AxisPlacement, ImAxis_COUNT>& placements) {
    ImPlotPlot&            plot     = *ImPlot::GetCurrentPlot();
    const ImRect&          area     = plot.PlotRect;
    ImDrawList&            drawList = *ImPlot::GetPlotDrawList();
    const ImPlotStyle&     style    = ImPlot::GetStyle();
    const ChartStyle&      chart    = LookAndFeel::instance().chartStyle;
    std::array<float, 4UZ> insets{}; // per edge: bottom, top, left, right
    ImPlot::PushPlotClipRect();
    for (int id = 0; id < ImAxis_COUNT; ++id) {
        const ImPlotAxis& axis = plot.Axes[id];
        if (placements[static_cast<std::size_t>(id)] != AxisPlacement::Canvas || !axis.Enabled) {
            continue;
        }
        const bool        isX      = isXAxis(id);
        const bool        opposite = ImHasFlag(axis.Flags, ImPlotAxisFlags_Opposite);
        const std::size_t along    = isX ? 0UZ : 1UZ; // the ticks' coordinate; ImPlot's tick style for this axis
        const std::size_t across   = 1UZ - along;
        const float       inward   = isX == opposite ? 1.f : -1.f; // from the edge into the plot: down from the top, right from the left
        float&            inset    = insets[(isX ? 0UZ : 2UZ) + (opposite ? 1UZ : 0UZ)];
        const float       edge     = (isX == opposite ? area.Min : area.Max)[across] + inward * inset;
        const float       majorLen = style.MajorTickLen[along];
        const float       offset   = majorLen + chart.canvasAxisLabelPadding;
        float             extent   = 0.f; // the widest label across the edge
        const auto&       ticker   = axis.Ticker;
        for (int t = 0; t < ticker.TickCount(); ++t) {
            const ImPlotTick& tick = ticker.Ticks[t];
            ImVec2            at;
            at[along]  = axis.PlotToPixels(tick.PlotPos);
            at[across] = edge;
            if (at[along] < area.Min[along] - 1.f || at[along] > area.Max[along] + 1.f) {
                continue;
            }
            ImVec2 tip = at;
            tip[across] += inward * (tick.Major ? majorLen : style.MinorTickLen[along]);
            drawList.AddLine(at, tip, axis.ColorTick, tick.Major ? style.MajorTickSize[along] : style.MinorTickSize[along]);
            if (!tick.ShowLabel) {
                continue;
            }
            ImVec2 corner;
            corner[along]  = std::clamp(at[along] - (.5f * tick.LabelSize[along]), area.Min[along], std::max(area.Min[along], area.Max[along] - tick.LabelSize[along])); // whole at the plot's ends
            corner[across] = edge + inward * offset - (inward < 0.f ? tick.LabelSize[across] : 0.f);
            drawList.AddText(corner, axis.ColorTxt, ticker.GetText(t));
            extent = std::max(extent, tick.LabelSize[across]);
        }
        inset += offset + extent + chart.canvasAxisColumnGap;
    }
    ImPlot::PopPlotClipRect();
}

inline std::optional<std::size_t> findOrCreateCategory(std::array<std::optional<AxisCategory>, 3>& categories, std::string_view quantity, std::string_view unit, std::uint32_t color) {
    auto existingIt = std::ranges::find_if(categories, [&](const auto& cat) { return cat.has_value() && cat->matches(quantity, unit); });
    if (existingIt != categories.end()) {
        return static_cast<std::size_t>(std::distance(categories.begin(), existingIt));
    }

    auto emptyIt = std::ranges::find_if(categories, [](const auto& cat) { return !cat.has_value(); });
    if (emptyIt != categories.end()) {
        *emptyIt = AxisCategory{.quantity = std::string(quantity), .unit = std::string(unit), .color = color};
        return static_cast<std::size_t>(std::distance(categories.begin(), emptyIt));
    }

    return std::nullopt;
}

inline void buildAxisCategories(const std::vector<std::shared_ptr<SignalSink>>& signalSinks, std::array<std::optional<AxisCategory>, 3>& xCategories, std::array<std::optional<AxisCategory>, 3>& yCategories, std::array<std::vector<std::string>, 3>& xAxisGroups, std::array<std::vector<std::string>, 3>& yAxisGroups) {
    std::ranges::for_each(xCategories, [](auto& cat) { cat.reset(); });
    std::ranges::for_each(yCategories, [](auto& cat) { cat.reset(); });
    std::ranges::for_each(xAxisGroups, [](auto& group) { group.clear(); });
    std::ranges::for_each(yAxisGroups, [](auto& group) { group.clear(); });

    for (const auto& sink : signalSinks) {
        const std::string sinkName = std::string(sink->uniqueName());
        if (auto idx = findOrCreateCategory(xCategories, sink->abscissaQuantity(), sink->abscissaUnit(), sink->color())) {
            xAxisGroups[*idx].push_back(sinkName);
        }
        if (auto idx = findOrCreateCategory(yCategories, sink->signalQuantity(), sink->signalUnit(), sink->color())) {
            yAxisGroups[*idx].push_back(sinkName);
        }
    }
}

inline std::size_t findAxisForSink(std::string_view sinkName, bool isX, const std::array<std::vector<std::string>, 3>& xAxisGroups, const std::array<std::vector<std::string>, 3>& yAxisGroups) {
    const auto& groups  = isX ? xAxisGroups : yAxisGroups;
    auto        foundIt = std::ranges::find_if(groups, [sinkName](const auto& group) { return std::ranges::contains(group, sinkName); });
    return foundIt != groups.end() ? static_cast<std::size_t>(std::distance(groups.begin(), foundIt)) : 0;
}

inline std::size_t activeAxisCount(const std::array<std::optional<AxisCategory>, 3>& categories) noexcept {
    return static_cast<std::size_t>(std::ranges::count_if(categories, [](const auto& c) { return c.has_value(); }));
}

} // namespace axis

namespace detail {
constexpr bool isCompatible(SignalKind signal, SignalKind chartSupport) { return (std::to_underlying(signal) & std::to_underlying(chartSupport)) != 0; }
} // namespace detail

inline std::pair<ImFont*, float> chartTextFont(ImFont* defaultFace) {
    const auto& lnf   = LookAndFeel::instance();
    const auto& style = lnf.chartStyle;
    if (style.labelFont == nullptr && !style.labelFontSize) {
        return {defaultFace, lnf.relativeFontSize(defaultFace)};
    }
    return {style.labelFont, style.labelFontSize.value_or(0.f)};
}

namespace tags {

/// marks tags that arrive out of order or carry suspicious timestamps
inline constexpr std::string_view kFishyTagKey = "ui_fishy_tag";

[[nodiscard]] inline std::string tagText(const gr::property_map& properties, std::string_view key, std::string_view fallback = {}) {
    if (const auto it = properties.find(key); it != properties.end()) {
        if (const auto str = it->second.value_or(std::string_view{}); str.data() != nullptr) {
            return std::string(str);
        }
    }
    return std::string(fallback);
}

inline ImVec2 plotVerticalTagLabel(std::string_view label, double xData, const ImPlotRect& plotLimits, bool plotLeft, double fractionBelowTop = 0.02, double sizeRatioLimit = 0.75) {
    const double yRange   = std::abs(plotLimits.Y.Max - plotLimits.Y.Min);
    const double ySafeTop = plotLimits.Y.Max - fractionBelowTop * yRange;
    const double yClamped = std::clamp(ySafeTop, plotLimits.Y.Min, plotLimits.Y.Max);
    ImVec2       pixelPos = ImPlot::PlotToPixels(xData, yClamped);
    if (label.empty()) {
        return pixelPos;
    }

    const double yPixelRange = static_cast<double>(std::abs(ImPlot::PlotToPixels(0.0, plotLimits.Y.Max).y - ImPlot::PlotToPixels(0.0, plotLimits.Y.Min).y));
    ImVec2       textSize    = ImGui::CalcTextSize(label.data());
    if (static_cast<double>(textSize.x) > sizeRatioLimit * yPixelRange) {
        return pixelPos;
    }

    ImVec2 pixOffset{plotLeft ? (-textSize.y + 2.0f) : (+5.0f), textSize.x};
    ImPlot::PlotText(label.data(), xData, yClamped, pixOffset, static_cast<int>(ImPlotTextFlags_Vertical) | static_cast<int>(ImPlotItemFlags_NoFit));
    return {pixelPos.x + pixOffset.x + textSize.y, pixelPos.y};
}

[[nodiscard]] inline float plotTriggerLabels(const gr::property_map& properties, double xTagPosition, const ImPlotRect& plotLimits, float yPixelRange, float lastTextPixelX) {
    const std::string triggerLabel = tagText(properties, gr::tag::kTriggerName, "TRIGGER");
    if (ImGui::CalcTextSize(triggerLabel.c_str()).x < 0.75f * yPixelRange) {
        lastTextPixelX               = plotVerticalTagLabel(triggerLabel, xTagPosition, plotLimits, true).x;
        const std::string triggerCtx = tagText(properties, gr::tag::kContext);
        if (!triggerCtx.empty() && triggerCtx != triggerLabel && ImGui::CalcTextSize(triggerCtx.c_str()).x < 0.75f * yPixelRange) {
            lastTextPixelX = plotVerticalTagLabel(triggerCtx, xTagPosition, plotLimits, false).x;
        }
    }
    return lastTextPixelX;
}

template<typename ForEachTagFn>
inline void drawTags(ForEachTagFn&& forEachTagFn, AxisScale axisScale, double xMin, double xMax, ImVec4 tagColor) {
    const auto& lnf               = LookAndFeel::instance();
    const auto [tagFace, tagSize] = chartTextFont(lnf.fontTiny());
    imw::FontWithSize titleFont(tagFace, tagSize);

    const float fontHeight  = ImGui::GetFontSize();
    const auto  plotLimits  = ImPlot::GetPlotLimits(IMPLOT_AUTO, IMPLOT_AUTO);
    const float yPixelRange = std::abs(ImPlot::PlotToPixels(0.0, plotLimits.Y.Max).y - ImPlot::PlotToPixels(0.0, plotLimits.Y.Min).y);

    ImGui::PushStyleColor(ImGuiCol_Text, tagColor);

    const double shift          = xOffset(axisScale, xMin, xMax);
    float        lastTextPixelX = ImPlot::PlotToPixels(std::min(xMin, xMax) - shift, 0.0).x;
    float        lastAxisPixelX = ImPlot::PlotToPixels(std::max(xMin, xMax) - shift, 0.0).x;

    forEachTagFn([&](double timestamp, const gr::property_map& properties) {
        if (timestamp < std::min(xMin, xMax) || timestamp > std::max(xMin, xMax)) {
            return;
        }

        double      xTagPosition = timestamp - shift;
        const float xPixelPos    = ImPlot::PlotToPixels(xTagPosition, 0.0).x;

        const bool isDrop = properties.contains(gr::tag::kNDroppedSamples);
        if (properties.contains(kFishyTagKey)) {
            ImPlot::SetNextLineStyle(LookAndFeel::instance().palette().chartTagFishy);
        } else if (isDrop) {
            ImPlot::SetNextLineStyle(LookAndFeel::instance().palette().chartTagDroppedSamples);
        } else {
            ImPlot::SetNextLineStyle(tagColor);
        }
        ImPlot::PlotInfLines("", &xTagPosition, 1, ImPlotInfLinesFlags_None);

        const bool labelClearOfNeighbourAndAxisEnd = (xPixelPos - lastTextPixelX) > 1.5f * fontHeight && (lastAxisPixelX - xPixelPos) > 2.0f * fontHeight;
        if (labelClearOfNeighbourAndAxisEnd) {
            if (isDrop) {
                lastTextPixelX = plotVerticalTagLabel("dropped samples", xTagPosition, plotLimits, true).x;
                return;
            }
            lastTextPixelX = plotTriggerLabels(properties, xTagPosition, plotLimits, yPixelRange, lastTextPixelX);
        }
    });

    ImGui::PopStyleColor();
}

template<typename T>
inline void drawDataSetTimingEvents(const gr::DataSet<T>& dataSet, ImVec4 baseColor) {
    if (dataSet.timing_events.empty() || dataSet.axisValues(0).empty()) {
        return;
    }

    ImVec4 tagColor = baseColor;
    tagColor.w *= LookAndFeel::instance().chartStyle.tagAlpha;

    const auto&  xAxisSpan   = dataSet.axisValues(0);
    const double xMin        = static_cast<double>(xAxisSpan.front());
    const double xMax        = static_cast<double>(xAxisSpan.back());
    const float  fontHeight  = ImGui::GetFontSize();
    const auto   plotLimits  = ImPlot::GetPlotLimits(IMPLOT_AUTO, IMPLOT_AUTO);
    const float  yPixelRange = std::abs(ImPlot::PlotToPixels(0.0, plotLimits.Y.Max).y - ImPlot::PlotToPixels(0.0, plotLimits.Y.Min).y);

    ImGui::PushStyleColor(ImGuiCol_Text, tagColor);

    float lastTextPixelX = ImPlot::PlotToPixels(std::min(xMin, xMax), 0.0).x;
    float lastAxisPixelX = ImPlot::PlotToPixels(std::max(xMin, xMax), 0.0).x;

    for (const auto& eventsForSig : dataSet.timing_events) {
        for (const auto& [xIndex, tagMap] : eventsForSig) {
            if (xIndex < 0 || static_cast<std::size_t>(xIndex) >= xAxisSpan.size()) {
                continue;
            }

            double      xTagPosition = static_cast<double>(xAxisSpan[static_cast<std::size_t>(xIndex)]);
            const float xPixelPos    = ImPlot::PlotToPixels(xTagPosition, 0.0).x;

            ImPlot::SetNextLineStyle(tagColor);
            ImPlot::PlotInfLines("", &xTagPosition, 1, ImPlotInfLinesFlags_None);

            if ((xPixelPos - lastTextPixelX) > 1.5f * fontHeight && (lastAxisPixelX - xPixelPos) > 2.0f * fontHeight) {
                lastTextPixelX = plotTriggerLabels(tagMap, xTagPosition, plotLimits, yPixelRange, lastTextPixelX);
            }
        }
    }

    ImGui::PopStyleColor();
}

} // namespace tags

namespace tooltip {

inline void showPlotMouseTooltip(double onDelay = LookAndFeel::instance().plotTooltipDelay, double offDelay = LookAndFeel::instance().plotTooltipDuration) {
    if (!ImPlot::IsPlotHovered()) {
        return;
    }

    ImPlotContext* ctx  = ImPlot::GetCurrentContext();
    ImPlotPlot*    plot = ImPlot::GetCurrentPlot();
    if (!ctx || !plot) {
        return;
    }

    const ImVec2  px = ImGui::GetMousePos();
    static ImVec2 lastPX{0, 0};
    static double lastTime = 0.0;
    const double  now      = ImGui::GetTime();

    const float epsilon = LookAndFeel::instance().plotTooltipStillDistance;
    const bool  samePos = std::abs(px.x - lastPX.x) < epsilon && std::abs(px.y - lastPX.y) < epsilon;

    if (!samePos) {
        lastPX   = px;
        lastTime = now;
        return;
    }

    if ((now - lastTime) < onDelay || (now - lastTime) > offDelay) {
        return;
    }

    const auto formatAxisValue = [](const ImPlotAxis& axis, double value, char* buf, int size) {
        if (axis.Scale == ImPlotScale_Time) {
            using Clock                                                                                = std::chrono::system_clock;
            const auto timePoint                                                                       = Clock::time_point(std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(value)));
            const auto secs                                                                            = std::chrono::time_point_cast<std::chrono::seconds>(timePoint);
            const auto ms                                                                              = std::chrono::duration_cast<std::chrono::milliseconds>(timePoint - secs).count();
            auto       result                                                                          = std::format_to_n(buf, static_cast<int>(size) - 1, "{:%Y-%m-%dT%H:%M:%S}.{:03}", secs, ms);
            buf[std::min(static_cast<std::size_t>(result.size), static_cast<std::size_t>(size) - 1UZ)] = '\0';
        } else if (axis.Formatter) {
            axis.Formatter(value, buf, size, axis.FormatterData);
        } else {
            auto result = std::format_to_n(buf, static_cast<std::ptrdiff_t>(size) - 1, "{:.6g}", value);
            *result.out = '\0';
        }
    };

    auto drawAxisTooltip = [&formatAxisValue](ImPlotPlot* currentPlot, ImAxis axisIdx) {
        ImPlotAxis& axis = currentPlot->Axes[axisIdx];
        if (!axis.Enabled) {
            return;
        }

        const auto mousePos = ImPlot::GetPlotMousePos(axis.Vertical ? IMPLOT_AUTO : axisIdx, axis.Vertical ? axisIdx : IMPLOT_AUTO);

        char buf[128UZ];
        formatAxisValue(axis, axis.Vertical ? mousePos.y : mousePos.x, buf, sizeof(buf));

        if (axis.LabelOffset < 0) {
            ImGui::Text("%s", buf);
        } else {
            ImGui::Text("%s: %s", currentPlot->GetAxisLabel(axis), buf);
        }
    };

    {
        const auto& lnf                       = LookAndFeel::instance();
        const auto [tooltipFace, tooltipSize] = chartTextFont(lnf.fontSmall());
        imw::FontWithSize font(tooltipFace, tooltipSize);
        imw::ToolTip      tip;
        for (ImAxis axis = ImAxis_X1; axis <= ImAxis_Y3; ++axis) {
            drawAxisTooltip(plot, axis);
        }
    }
}

} // namespace tooltip

namespace dnd {

constexpr const char* kPayloadType = "SIGNAL_SINK_DND";

template<std::size_t N>
constexpr void copyToBuffer(char (&dest)[N], std::string_view src) noexcept {
    const auto count = std::min(src.size(), N - 1);
    std::copy(src.data(), src.data() + count, dest);
    dest[count] = '\0';
}

struct Payload {
    char       sinkUniqueName[256] = {};
    char       sourceChartId[64]   = {};
    SignalKind sinkType            = SignalKind::None;

    [[nodiscard]] bool hasSource() const noexcept { return sourceChartId[0] != '\0'; }
    [[nodiscard]] bool isValid() const noexcept { return sinkUniqueName[0] != '\0'; }
};

[[nodiscard]] inline Payload makePayload(const SignalSink& sink, std::string_view sourceChartId = {}) {
    Payload payload{.sinkType = sink.signalKind()};
    if (sink.uniqueName().size() >= sizeof(payload.sinkUniqueName) || sourceChartId.size() >= sizeof(payload.sourceChartId)) {
        return {};
    }
    copyToBuffer(payload.sinkUniqueName, sink.uniqueName());
    if (!sourceChartId.empty()) {
        copyToBuffer(payload.sourceChartId, sourceChartId);
    }
    return payload;
}

struct State {
    bool        accepted = false;
    std::string sourceChartId;
    std::string sinkUniqueName;

    void reset() {
        accepted = false;
        sourceChartId.clear();
        sinkUniqueName.clear();
    }

    [[nodiscard]] bool isAcceptedFrom(std::string_view chartId) const { return accepted && sourceChartId == chartId; }
};
inline State gState;

struct PayloadStatus {
    const Payload* payload{};
    bool           isCompatible{};
};

[[nodiscard]] inline PayloadStatus getPayloadStatus(const char* payloadType, SignalKind supportedKinds) {
    if (const ImGuiPayload* payload = ImGui::GetDragDropPayload(); payload && payload->Data && payload->IsDataType(payloadType)) {
        const auto* dnd = static_cast<const Payload*>(payload->Data);
        return {.payload = dnd, .isCompatible = detail::isCompatible(dnd->sinkType, supportedKinds)};
    }
    return {};
}

template<typename Callable>
requires std::is_invocable_r_v<bool, Callable, const Payload&>
inline bool acceptDrop(Callable&& handler, const char* payloadType, SignalKind supportedKinds = SignalKind::All) {
    const auto payloadResult = getPayloadStatus(payloadType, supportedKinds);
    if (payloadResult.payload && !payloadResult.isCompatible) {
        return false;
    }

    if (ImGui::BeginDragDropTarget()) {
        gr::on_scope_exit _([] { ImGui::EndDragDropTarget(); });
        if (ImGui::AcceptDragDropPayload(payloadType) && payloadResult.payload && payloadResult.payload->isValid()) {
            gState.accepted = std::invoke(handler, *payloadResult.payload);
            return gState.accepted;
        }
    }
    return false;
}

inline bool acceptLegendDrop(const char* payloadType = kPayloadType) {
    return acceptDrop([](const Payload& payload) { return payload.hasSource(); }, payloadType);
}

inline void setupPayload(const std::shared_ptr<SignalSink>& sink, std::string_view sourceChartId, const char* payloadType = kPayloadType) {
    if (!sink) {
        return;
    }
    const auto payload = makePayload(*sink, sourceChartId);
    if (!payload.isValid()) {
        gState.reset();
        return;
    }
    ImGui::SetDragDropPayload(payloadType, &payload, sizeof(payload));

    gState.accepted       = false;
    gState.sourceChartId  = sourceChartId;
    gState.sinkUniqueName = sink->uniqueName();
}

inline void renderDragTooltip(const std::shared_ptr<SignalSink>& sink) {
    if (!sink) {
        return;
    }
    const ImVec2 cursorPos = ImGui::GetCursorScreenPos();
    const float  boxSize   = ImGui::GetTextLineHeight();
    ImGui::GetWindowDrawList()->AddRectFilled(cursorPos, ImVec2(cursorPos.x + boxSize, cursorPos.y + boxSize), rgbToImGuiABGR(sink->color()), LookAndFeel::instance().dashboardStyle.legendSwatchRounding);
    ImGui::Dummy(ImVec2(boxSize, boxSize));
    ImGui::SameLine();
    const auto signalName = sink->signalName();
    ImGui::TextUnformatted(signalName.data(), signalName.data() + signalName.size());
}

} // namespace dnd

struct ChartRequests {
    std::function<void(std::string_view chartId, std::string_view newChartType)> transmute;
    std::function<void(std::string_view chartId)>                                duplicate;
    std::function<void(std::string_view chartId)>                                remove;
};

inline ChartRequests* gChartRequests = nullptr;

/// Font Awesome code points
namespace menu_icons {
inline constexpr const char* kXAxis      = "\uf547"; // ruler-horizontal
inline constexpr const char* kYAxis      = "\uf548"; // ruler-vertical
inline constexpr const char* kSettings   = "\uf013"; // gear
inline constexpr const char* kMore       = "\uf141"; // ellipsis
inline constexpr const char* kChangeType = "\uf0ec"; // arrows-rotate
inline constexpr const char* kDuplicate  = "\uf0c5"; // copy
inline constexpr const char* kRemove     = "\uf2ed"; // trash-can
inline constexpr const char* kAutoFit    = "\uf0b2"; // arrows-maximize
inline constexpr const char* kLegend     = "\uf0ca"; // list-ul
inline constexpr const char* kTags       = "\uf02b"; // tag
inline constexpr const char* kGrid       = "\uf00a"; // table-cells
inline constexpr const char* kAntiAlias  = "\uf7d9"; // wave-square
inline constexpr const char* kScale      = "\uf545"; // ruler-combined
inline constexpr const char* kMin        = "\uf068"; // minus
inline constexpr const char* kMax        = "\uf067"; // plus
inline constexpr const char* kCheckOn    = "\uf14a"; // square-check
inline constexpr const char* kCheckOff   = "\uf0c8"; // square
inline constexpr const char* kHistory    = "\uf1da"; // clock-rotate-left
inline constexpr const char* kArrow      = "\uf061"; // arrow-right
inline constexpr const char* kFormat     = "\uf031"; // font
inline constexpr const char* kPlacement  = "\uf337"; // left-right
inline constexpr const char* kTitle      = "\uf1dc"; // heading

/// leaves the cursor on the same line, beside the glyph
inline void icon(const char* glyph) {
    {
        imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
        ImGui::TextUnformatted(glyph);
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
}

inline void iconText(const char* glyph, const char* text) {
    icon(glyph);
    ImGui::TextUnformatted(text);
}

} // namespace menu_icons

inline void drawDuplicateChartMenuItem(std::string_view uniqueName) {
    if (choiceMenuAction("Duplicate", {.icon = menu_icons::kDuplicate})) {
        if (gChartRequests && gChartRequests->duplicate) {
            gChartRequests->duplicate(uniqueName);
        }
    }
}

inline void drawRemoveChartMenuItem(std::string_view uniqueName) {
    if (choiceMenuAction("Remove", {.icon = menu_icons::kRemove})) {
        if (gChartRequests && gChartRequests->remove) {
            gChartRequests->remove(uniqueName);
        }
    }
}

enum class ChartMode : std::uint8_t { View, Interaction, Layout };

inline constexpr std::string_view kChartModeKey     = "chartMode";
inline constexpr std::string_view kChartWidthKey    = "chartWidth";
inline constexpr std::string_view kChartHeightKey   = "chartHeight";
inline constexpr std::string_view kChartNoInputsKey = "chartNoInputs";

/// @param size: if this is null then the chart will use the available content area
[[nodiscard]] inline gr::property_map makeChartDrawConfigMap(ChartMode mode, std::optional<ImVec2> size = std::nullopt) {
    gr::property_map config{{std::pmr::string(kChartModeKey), std::string(gr::meta::enumName(mode).value_or(""))}};
    if (size) {
        config.insert_or_assign(std::pmr::string(kChartWidthKey), size->x);
        config.insert_or_assign(std::pmr::string(kChartHeightKey), size->y);
    }
    return config;
}

inline constexpr std::string_view kChartAxisMenuKey = "axisMenu";

/// get the map to pass to draw config to tell it to draw one axis-editing submenu per axis of the given kind which it drew
[[nodiscard]] inline gr::property_map chartAxisMenuConfig(AxisKind axis) { return {{std::pmr::string(kChartAxisMenuKey), std::string(gr::meta::enumName(axis).value_or(""))}}; }

/// the label of the submenu which adjusts the axis of the given kind and index, numbered if the chart has more than one axis of that kind
[[nodiscard]] inline std::string axisAdjustmentMenuLabel(AxisKind axis, std::size_t axisIndex, std::size_t axisCountOfKind) {
    const std::string_view kindName = gr::meta::enumName(axis).value_or("");
    if (axisCountOfKind > 1UZ) {
        return std::format("Adjust {}{} Axis", kindName, axisIndex + 1UZ);
    }
    return std::format("Adjust {} Axis", kindName);
}

[[nodiscard]] inline std::optional<AxisKind> axisMenuFrom(const gr::property_map& config) {
    const auto axis = config.find(kChartAxisMenuKey);
    return axis == config.end() ? std::nullopt : axisKindOf(axis->second.value_or(std::string_view{}));
}

[[nodiscard]] inline std::optional<ImVec2> chartSizeFrom(const gr::property_map& config) {
    const auto width  = gr::getProperty<float>(config, kChartWidthKey);
    const auto height = gr::getProperty<float>(config, kChartHeightKey);
    if (!width || !height) {
        return std::nullopt;
    }
    return ImVec2{*width, *height};
}

/// whether the chart ignores mouse input, so it cannot be panned, zoomed, or box selected
[[nodiscard]] inline bool chartNoInputsFrom(const gr::property_map& config) { return gr::getProperty<bool>(config, kChartNoInputsKey).value_or(false); }

[[nodiscard]] inline ChartMode chartModeFrom(const gr::property_map& config) {
    const auto it = config.find(kChartModeKey);
    if (it == config.end()) {
        return ChartMode::View;
    }
    const auto mode = gr::meta::parseEnum<ChartMode>(it->second.value_or(std::string_view{}));
    assert(mode.has_value() && "unknown chartMode");
    return mode.value_or(ChartMode::View);
}

struct ScopedChartStyle {
    int  _nColours   = 0;
    int  _nVars      = 0;
    bool _pushedFont = false;

    explicit ScopedChartStyle(const ChartStyle& style, float legendAlphaScale = 1.f) {
        if (style.labelFont != nullptr || style.labelFontSize) { // ImPlot measures and draws its text with the current font
            ImGui::PushFont(style.labelFont, style.labelFontSize.value_or(0.f));
            _pushedFont = true;
        }
        if (style.plotBackground) {
            pushColour(ImPlotCol_PlotBg, *style.plotBackground);
        }
        if (style.gridColour) { // colours before the alpha fields, which read the current colour
            pushColour(ImPlotCol_AxisGrid, *style.gridColour);
        }
        if (style.axisColour) {
            pushColour(ImPlotCol_AxisText, *style.axisColour);
            pushColour(ImPlotCol_AxisTick, *style.axisColour);
            pushColour(ImPlotCol_PlotBorder, *style.axisColour);
        }
        if (style.gridAlpha) {
            pushAlpha(ImPlotCol_AxisGrid, *style.gridAlpha);
        }
        if (style.axisAlpha) {
            pushAlpha(ImPlotCol_AxisText, *style.axisAlpha);
            pushAlpha(ImPlotCol_AxisTick, *style.axisAlpha);
        }
        if (style.legendAlpha) {
            pushAlpha(ImPlotCol_LegendBg, *style.legendAlpha);
        }
        if (legendAlphaScale < 1.f) {
            for (const ImPlotCol colourId : {ImPlotCol_LegendBg, ImPlotCol_LegendBorder, ImPlotCol_LegendText}) {
                pushAlpha(colourId, ImPlot::GetStyleColorVec4(colourId).w * legendAlphaScale);
            }
        }
        if (style.lineWidth) {
            ImPlot::PushStyleVar(ImPlotStyleVar_LineWeight, *style.lineWidth);
            ++_nVars;
        }
    }
    ~ScopedChartStyle() {
        ImPlot::PopStyleColor(_nColours);
        ImPlot::PopStyleVar(_nVars);
        if (_pushedFont) {
            ImGui::PopFont();
        }
    }
    ScopedChartStyle(const ScopedChartStyle&)            = delete;
    ScopedChartStyle& operator=(const ScopedChartStyle&) = delete;

    void pushColour(ImPlotCol colourId, ImVec4 colour) {
        ImPlot::PushStyleColor(colourId, colour);
        ++_nColours;
    }
    void pushAlpha(ImPlotCol colourId, float alpha) {
        ImVec4 colour = ImPlot::GetStyleColorVec4(colourId);
        colour.w      = alpha;
        pushColour(colourId, colour);
    }
};

inline void setupFinish() {
    // ImPlot keeps the legend location across frames: an unset one is reset
    ImPlot::SetupLegend(LookAndFeel::instance().chartStyle.legendLocation.value_or(ImPlotLocation_NorthWest));
    ImPlot::SetupFinish();
}

struct DrawPrologue {
    ImPlotFlags      plotFlags;
    ImVec2           plotSize;
    bool             showLegend;
    ChartMode        chartMode;
    bool             showGrid;
    ScopedChartStyle style;
};

namespace detail {

inline constexpr bool isExcludedFromAutoSettings(std::string_view name) {
    using namespace std::string_view_literals;
    constexpr std::array kExcluded = {
        "chart_name"sv,
        "chart_title"sv,
        "data_sinks"sv,
        "x_min"sv,
        "x_max"sv,
        "y_min"sv,
        "y_max"sv,
        "x_auto_scale"sv,
        "y_auto_scale"sv,
        "n_history"sv,
        "x_axis_mode"sv,
        "x_axis_scale"sv,
        "y_axis_scale"sv,
        "input_chunk_size"sv,
        "output_chunk_size"sv,
        "stride"sv,
        "disconnect_on_done"sv,
        "compute_domain"sv,
        "unique_name"sv,
        "name"sv,
        "ui_constraints"sv,
    };
    return std::ranges::contains(kExcluded, name);
}

/// the enum value after `current` for a wheel turned up, before it for one turned down; none past either end
template<typename E>
[[nodiscard]] std::optional<E> enumStepped(E current, float wheel) {
    const auto values = gr::meta::enumValues<E>();
    const auto it     = std::ranges::find(values, current);
    if (it == values.end() || wheel == 0.0f || (wheel > 0.0f ? std::next(it) == values.end() : it == values.begin())) {
        return std::nullopt;
    }
    return wheel > 0.0f ? *std::next(it) : *std::prev(it);
}

inline void onScrollWheel(auto&& apply) {
    if (ImGui::IsItemHovered()) {
        if (float wheel = ImGui::GetIO().MouseWheel; wheel != 0.0f) {
            apply(wheel);
        }
    }
}

} // namespace detail

template<typename TChart>
void registerChart(gr::BlockRegistry& registry) {
    chartTypes().insert_or_assign(registerWithIdPrefix<TChart>(registry, kOpendigitizerIdPrefix), TChart::kSupportedSignals);
}

/// sorted, those the global registry knows
inline std::vector<std::string> registeredChartTypes() { //
    return chartTypes() | std::views::keys | std::views::filter([](const auto& name) { return gr::globalBlockRegistry().contains(name); }) | std::ranges::to<std::vector<std::string>>();
}

template<typename TOnToggled, typename TOnFitOnce>
void drawAutoFitControls(bool& autoFit, TOnToggled&& onToggled, TOnFitOnce&& onFitOnce) {
    menu_icons::icon(menu_icons::kAutoFit);
    if (checkbox("##auto", &autoFit)) {
        onToggled();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Auto-fit axis range");
    }
    ImGui::SameLine();
    if (textButton("Fit once")) {
        onFitOnce();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Fit axis to data once, then return to manual mode");
    }
}

[[nodiscard]] inline double limitSpinnerIncrementForRange(double range) { return (range > 0.0 && range < 1e10) ? range * 0.01 : 0.1; }

/// a field for an axis limit which can be dragged, scrolled or typed into, between buttons which step it by @p increment. calls @p assign with each edited value
template<typename TAssign>
void drawLimitSpinner(const char* id, double value, double increment, TAssign&& assign) {
    const auto&       chartStyle = LookAndFeel::instance().chartStyle;
    const std::string decId      = std::format("\uf146##{}_dec", id);
    const std::string incId      = std::format("\uf0fe##{}_inc", id);
    const std::string dragId     = std::format("##{}", id);
    {
        imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
        if (button(decId.c_str())) {
            value -= increment;
            assign(value);
        }
    }
    ImGui::SameLine(0.0f, chartStyle.menuSpinnerSpacing);
    ImGui::SetNextItemWidth(chartStyle.menuAxisLimitDragWidth);
    if (ImGui::DragScalar(dragId.c_str(), ImGuiDataType_Double, &value, static_cast<float>(increment * 0.1), nullptr, nullptr, "%.4g")) {
        assign(value);
    }
    suppressSwipeGestureWhileItemActive();
    detail::onScrollWheel([&](float wheel) {
        value += static_cast<double>(wheel) * increment;
        assign(value);
    });
    ImGui::SameLine(0.0f, chartStyle.menuSpinnerSpacing);
    {
        imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
        if (button(incId.c_str())) {
            value += increment;
            assign(value);
        }
    }
}

template<typename TSetMin, typename TSetMax>
void drawLimitSpinners(bool disabled, double minVal, double maxVal, TSetMin&& setMin, TSetMax&& setMax) {
    imw::Disabled disabledGuard(disabled);
    const double  increment = limitSpinnerIncrementForRange(std::abs(maxVal - minVal));
    drawLimitSpinner("min", minVal, increment, setMin);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    menu_icons::iconText(menu_icons::kArrow, "");
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    drawLimitSpinner("max", maxVal, increment, setMax);
}

/// signal sink storage, drag and drop, axes and menus shared by the chart blocks;
/// the deriving chart inherits gr::Block<Derived> and defines kChartTypeName and data_sinks
struct Chart {
    static constexpr std::size_t kDefaultHistorySize             = 4096;
    static constexpr std::size_t kDefaultDataSetHistorySize      = 8;
    static constexpr double      kCapacityRefreshIntervalSeconds = 30.0; // refresh before 60s timeout
    static constexpr double      kCapacityDebounceSeconds        = 0.3;  // debounce resize to avoid discontinuities

    struct FrequencyMarkers { // the spectrum charts' range and f0 handles, shared by a chart's frequency panes
        static constexpr std::size_t         kPanes = 2UZ;
        std::optional<std::array<double, 2>> draggedRange; // override the inputs while follow_inputs is false
        std::optional<double>                draggedF0;
        std::array<bool, kPanes>             rangeHeld{};
        std::array<bool, kPanes>             f0Held{};
        std::optional<std::array<ImVec2, 3>> drawnHandles; // pane 0's last draw, screen points on low, high and f0, for tests
        std::vector<std::string>             drawnLabels;  // pane 0's last draw
    };

    std::vector<std::shared_ptr<SignalSink>> _signalSinks;
    components::AutoHide                     _legendAutoHide;
    FrequencyMarkers                         _markers;

    double                                  _lastCapacityRefreshTime = 0.0;
    double                                  _pendingResizeTime       = 0.0;             // 0 = no pending resize
    std::optional<dnd::Payload>             _pendingDrop;                               // applied by the next prologue
    std::atomic<bool>                       _renderResetPending{false};                 // GR4 runs reset() on a scheduler thread; GL and draw state belong to the render thread
    HistoryUnit                             _historyDisplayUnit = HistoryUnit::seconds; // UI-only, not persisted
    std::optional<ImAxis>                   _hoveredAxisForMenu;
    std::array<AxisPlacement, ImAxis_COUNT> _axisPlacements{};         // of the plot being drawn, by its axes' setup; updateInteractions draws the Canvas ones
    std::size_t                             _xDecorationEntryOffset{}; // SpectrumView's top pane reads its X axes' decoration from the next X entry
    AxisDecoration                          _x1DecorationFallback{};   // X1's decoration without an entry
    std::array<int, 3UZ>                    _fitOnceX            = {}; // per-axis: 0=idle, 2=auto-fit pending, 1=capture next frame
    std::array<int, 3UZ>                    _fitOnceY            = {};
    std::array<double, 3UZ>                 _prevXMin            = {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()};
    std::array<double, 3UZ>                 _prevXMax            = {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()};
    std::array<double, 3UZ>                 _prevYMin            = {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()};
    std::array<double, 3UZ>                 _prevYMax            = {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()};
    std::array<bool, 3UZ>                   _limitsForceAppliedX = {};
    std::array<bool, 3UZ>                   _limitsForceAppliedY = {};

    // the imgui id of the plot from the last time it was drawn. used so the plot can reference itself when asked to draw things outside of the main chart draw function
    ImGuiID _lastDrawnPlotId = 0;

    template<typename Field>
    static bool readAutoScale(const Field& field, std::size_t idx) {
        if constexpr (requires { field.value[0]; }) {
            return field.value[idx];
        } else {
            return idx == 0 ? static_cast<bool>(field.value) : true;
        }
    }
    template<typename Field>
    static void writeAxisField(Field& field, std::size_t idx, auto val) {
        if constexpr (requires { field.value[0]; }) {
            field.value[idx] = val;
        } else if (idx == 0) {
            field = val;
        }
    }
    template<typename Field>
    static double readLimit(const Field& field, std::size_t idx) {
        if constexpr (requires { field.value[0]; }) {
            return field.value[idx];
        } else {
            return idx == 0 ? static_cast<double>(field.value) : std::numeric_limits<double>::quiet_NaN();
        }
    }

    template<typename Self>
    void enableAxisAutoFit(this Self& self, AxisKind axis, std::size_t axisIndex = 0UZ) {
        if (axis == AxisKind::X) {
            writeAxisField(self.x_auto_scale, axisIndex, true);
        } else {
            writeAxisField(self.y_auto_scale, axisIndex, true);
        }

        if (axis == AxisKind::X && logFreqRange(parseAxisConfig(self.ui_constraints.value, axis, axisIndex))) {
            return;
        }

        const auto axes = self.ui_constraints.value.template get_if<gr::TensorView<gr::pmt::Value>>("axes");
        if (!axes) {
            return;
        }
        auto        updatedAxes  = axes->owned();
        std::size_t matchingAxes = 0UZ;
        for (auto& axisValue : updatedAxes) {
            const auto axisMapView = axisValue.template get_if<gr::property_map>();
            if (!axisMapView || axisKindOf(axisMapView->template value_or<std::string_view>("axis", std::string_view{})) != axis) {
                continue;
            }
            if (matchingAxes++ != axisIndex) {
                continue;
            }
            if (!axisMapView->contains("min") && !axisMapView->contains("max")) {
                return;
            }
            auto axisMap = axisMapView->owned();
            axisMap.erase("min");
            axisMap.erase("max");
            axisValue = gr::pmt::Value(std::move(axisMap));
            self.ui_constraints.value.insert_or_assign("axes", std::move(updatedAxes));
            self.setAndStage({{"ui_constraints", self.ui_constraints.value}});
            return;
        }
    }

    template<typename Self>
    void requestAxisFit(this Self& self, AxisKind axis, std::size_t axisIndex = 0UZ) {
        self.enableAxisAutoFit(axis, axisIndex);
        (axis == AxisKind::X ? self._fitOnceX : self._fitOnceY)[axisIndex] = 2;
    }

    /// this must be used in place of TouchHandler<>::endPlotZoomablePlot as it records additional info about the chart
    template<typename Self>
    void endPlotZoomablePlot(this Self& self) {
        self._lastDrawnPlotId = ImPlot::GetCurrentPlot()->ID;
        TouchHandler<>::endZoomablePlot();
    }

    /// the range shown on the given axis during this chart's most recent draw, or nothing if the chart has not been drawn yet.
    /// this is able to be called outside of the begin/end plot calls, which makes it usable when drawing the standalone context menu
    [[nodiscard]] std::optional<ImPlotRange> lastDrawnAxisRange(ImAxis axis) const {
        const ImPlotPlot* plot = ImPlot::GetCurrentContext()->Plots.GetByKey(_lastDrawnPlotId);
        if (plot == nullptr) {
            return std::nullopt;
        }
        return plot->Axes[axis].Range;
    }

    /// the indices of the axes of the given kind which the chart drew during its most recent draw, or only the first one if the chart has not been drawn yet.
    /// this is able to be called outside of the begin/end plot calls
    template<typename Self>
    [[nodiscard]] std::vector<std::size_t> lastDrawnAxisIndices(this const Self& self, AxisKind axis) {
        if constexpr (requires { self.plotAxisOf(axis); }) {
            return {0UZ};
        } else {
            const ImPlotPlot* plot = ImPlot::GetCurrentContext()->Plots.GetByKey(self._lastDrawnPlotId);
            if (plot == nullptr) {
                return {0UZ};
            }
            std::vector<std::size_t> axisIndices;
            for (std::size_t axisIndex = 0UZ; axisIndex < kMaxAxisCountOfKind; ++axisIndex) {
                if (plot->Axes[self.plotAxisOrDefaultOf(axis, axisIndex)].Enabled) {
                    axisIndices.push_back(axisIndex);
                }
            }
            return axisIndices;
        }
    }

    /// draws one submenu of axis-editing items per axis of the requested kind which the chart drew
    /// @returns true if the config indicates that this was indeed the menu to draw, in which case the chart should not draw itself as it is probably inside a context menu right now
    template<typename Self>
    bool drawRequestedAxisStandaloneMenu(this Self& self, const gr::property_map& config) {
        const std::optional<AxisKind> axis = axisMenuFrom(config);
        if (!axis) {
            return false;
        }
        const std::vector<std::size_t> axisIndices = self.lastDrawnAxisIndices(*axis);
        for (const std::size_t axisIndex : axisIndices) {
            if (auto axisMenu = ChoiceSubmenu(axisAdjustmentMenuLabel(*axis, axisIndex, axisIndices.size()).c_str(), ChoiceMenuItemLook{}, ChoiceMenuFlags::None)) {
                self.drawMinimalAxisStandaloneMenuItems(*axis, axisIndex);
            }
        }
        return true;
    }

    /// draws a simple axis-editing menu which can be drawn standalone (outside of plot begin/end calls)
    template<typename Self>
    void drawMinimalAxisStandaloneMenuItems(this Self& self, AxisKind axis, std::size_t axisIndex) {
        using enum AxisPlacement;
        if (bool showLabel = self.axisDecoration(axis, axisIndex).placement != None; checkbox("show label", &showLabel)) {
            self.setAxisPlacement(axis, showLabel ? Canvas : None, axisIndex);
        }
        if constexpr (requires {
                          self.x_min;
                          self.x_max;
                          self.y_min;
                          self.y_max;
                      }) {
            if (axis == AxisKind::X) {
                self.drawMinimalAxisControls(axis, axisIndex, self.x_min, self.x_max);
            } else {
                self.drawMinimalAxisControls(axis, axisIndex, self.y_min, self.y_max);
            }
        }
    }

    /// the ImPlot axis the chart draws the axis of the given kind and index on. a chart with a plotAxisOf() has only one axis of each kind, and the index does not apply to it
    template<typename Self>
    [[nodiscard]] ImAxis plotAxisOrDefaultOf(this const Self& self, AxisKind axis, std::size_t axisIndex) {
        if constexpr (requires { self.plotAxisOf(axis); }) {
            return self.plotAxisOf(axis);
        } else {
            return (axis == AxisKind::X ? ImAxis_X1 : ImAxis_Y1) + static_cast<int>(axisIndex);
        }
    }

    template<typename Self>
    void drawMinimalAxisControls(this Self& self, AxisKind axis, std::size_t axisIndex, auto& minField, auto& maxField) {
        const std::optional<ImPlotRange> range = self.lastDrawnAxisRange(self.plotAxisOrDefaultOf(axis, axisIndex));
        if (!range) {
            return;
        }
        if constexpr (requires {
                          self.x_auto_scale;
                          self.y_auto_scale;
                      }) {
            if (axis == AxisKind::X) {
                self.drawAxisAutoFitCheckboxAndRangeSpinners(axis, axisIndex, *range, self.x_auto_scale, minField, maxField);
            } else {
                self.drawAxisAutoFitCheckboxAndRangeSpinners(axis, axisIndex, *range, self.y_auto_scale, minField, maxField);
            }
        } else {
            drawAxisRangeSpinners(false, *range, axisIndex, minField, maxField);
        }
    }

    template<typename Self>
    void drawAxisAutoFitCheckboxAndRangeSpinners(this Self& self, AxisKind axis, std::size_t axisIndex, const ImPlotRange& range, auto& autoScaleField, auto& minField, auto& maxField) {
        bool autoFit = readAutoScale(autoScaleField, axisIndex);
        if (checkbox("auto-fit", &autoFit)) {
            if (autoFit) {
                self.enableAxisAutoFit(axis, axisIndex);
            } else {
                writeAxisField(autoScaleField, axisIndex, false);
                writeAxisField(minField, axisIndex, range.Min);
                writeAxisField(maxField, axisIndex, range.Max);
            }
        }
        drawAxisRangeSpinners(autoFit, range, axisIndex, minField, maxField);
    }

    /// @param range: the range shown on the axis during the last draw, which the spinners show while the axis is auto-fitted
    static void drawAxisRangeSpinners(bool autoFit, const ImPlotRange& range, std::size_t axisIndex, auto& minField, auto& maxField) {
        imw::Disabled withoutEffect(autoFit);
        const double  min       = autoFit ? range.Min : readLimit(minField, axisIndex);
        const double  width     = (autoFit ? range.Max : readLimit(maxField, axisIndex)) - min;
        const double  increment = limitSpinnerIncrementForRange(width);
        drawLimitSpinner("min", min, increment, [&](double editedMin) {
            writeAxisField(minField, axisIndex, editedMin);
            writeAxisField(maxField, axisIndex, editedMin + width);
        });
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::TextUnformatted("min");
        drawLimitSpinner("width", width, increment, [&](double editedWidth) { writeAxisField(maxField, axisIndex, min + editedWidth); });
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::TextUnformatted("width");
    }

    [[nodiscard]] float legendVisibility() const noexcept { return 1.f - _legendAutoHide.hidden; }

    template<typename Self>
    [[nodiscard]] std::array<double, 2> shownRange(this const Self& self) noexcept {
        return self._markers.draggedRange.value_or(std::array{self.range_min.value, self.range_max.value});
    }
    template<typename Self>
    [[nodiscard]] double shownF0(this const Self& self) noexcept {
        return self._markers.draggedF0.value_or(self.f0.value);
    }
    [[nodiscard]] std::optional<std::array<ImVec2, 3>> drawnHandles() const noexcept { return _markers.drawnHandles; }
    [[nodiscard]] std::span<const std::string>         drawnMarkerLabels() const noexcept { return _markers.drawnLabels; }

    /// calls `fn` with the first sink's newest DataSet frequency axis, under its data guard; false without one
    template<typename TFn>
    bool withNewestBins(TFn&& fn) const {
        for (const auto& sink : _signalSinks) {
            if (!sink || !sink->hasDataSets()) {
                continue;
            }
            const auto guard    = sink->dataGuard();
            const auto dataSets = sink->dataSets();
            if (dataSets.empty() || dataSets.back().axis_values.empty() || dataSets.back().axis_values[0].empty()) {
                continue;
            }
            fn(std::span<const float>(dataSets.back().axis_values[0]));
            return true;
        }
        return false;
    }

    [[nodiscard]] double nearestBin(double frequency, double atLeast = -std::numeric_limits<double>::infinity()) const {
        double nearest = frequency;
        withNewestBins([&](std::span<const float> bins) {
            auto       candidates = bins | std::views::filter([atLeast](float bin) { return static_cast<double>(bin) >= atLeast; });
            const auto closest    = std::ranges::min_element(candidates, {}, [frequency](float bin) { return std::abs(static_cast<double>(bin) - frequency); });
            if (closest != candidates.end()) {
                nearest = static_cast<double>(*closest);
            }
        });
        return nearest;
    }

    template<typename Self>
    void placeUnsetMarkers(this Self& self, const ImPlotRange& visible) {
        std::optional<std::array<double, 2>> spectrum;
        self.withNewestBins([&](std::span<const float> bins) {
            const auto [lowest, highest] = std::ranges::minmax(bins);
            spectrum                     = std::array{static_cast<double>(lowest), static_cast<double>(highest)};
        });
        if (!spectrum) {
            return;
        }
        const double low  = std::max(visible.Min, (*spectrum)[0]);
        const double high = std::min(visible.Max, (*spectrum)[1]);
        if (!(high > low)) { // the axis has not fitted the spectrum yet
            return;
        }
        const double     inset      = LookAndFeel::instance().chartStyle.markerInitialInset * (high - low);
        const bool       rangeShown = self.range_style.value != RangeStyle::hidden;
        gr::property_map placed;
        const auto       place = [&](auto& setting, double value, std::string_view key, std::string_view targets) {
            setting.value                 = value;
            placed[std::pmr::string(key)] = value;
            toolbar::sendToTargets(self.msgOut, targets, value);
        };
        if (rangeShown && std::isnan(self.range_min.value)) {
            place(self.range_min, low + inset, "range_min", self.range_min_targets.value);
        }
        if (rangeShown && std::isnan(self.range_max.value)) {
            place(self.range_max, high - inset, "range_max", self.range_max_targets.value);
        }
        if (self.f0_style.value != MarkerStyle::hidden && std::isnan(self.f0.value)) {
            const double centre = 0.5 * (self.range_min.value + self.range_max.value);
            place(self.f0, std::isfinite(centre) ? centre : 0.5 * (low + high), "f0", self.f0_targets.value);
        }
        if (!placed.empty()) {
            std::ignore = self.settings().set(placed);
        }
    }

    template<typename Self>
    void drawFrequencyMarkers(this Self& self, std::size_t pane, ImAxis frequencyAxis = ImAxis_X1) {
        const auto&       look     = LookAndFeel::instance().chartStyle;
        const bool        onY      = frequencyAxis != ImAxis_X1;
        const ImPlotRect  limits   = ImPlot::GetPlotLimits();
        const ImPlotRange other    = onY ? limits.X : limits.Y;
        const auto        toPixels = [&](double f, double across) { return onY ? ImPlot::PlotToPixels(across, f) : ImPlot::PlotToPixels(f, across); };
        const auto        point    = [&](double f) { return toPixels(f, 0.5 * (other.Min + other.Max)); };
        const auto        colour   = [](std::uint32_t rgb, ImVec4 fallback) { return rgb == 0U ? fallback : sinkColor(rgb); };
        const auto        drag     = [&](int id, double* f, ImVec4 col, float width, bool* held) { return onY ? ImPlot::DragLineY(id, f, col, width, ImPlotDragToolFlags_NoFit, nullptr, nullptr, held) : ImPlot::DragLineX(id, f, col, width, ImPlotDragToolFlags_NoFit, nullptr, nullptr, held); };
        const auto        label    = [&](std::string_view name, double f, ImVec4 col) {
            std::array<char, 32> text{};
            axis::formatMetric(f, text.data(), static_cast<int>(text.size()), const_cast<char*>("Hz"));
            std::string tag = std::format("{} {}", name, text.data());
            if (onY) {
                ImPlot::TagY(f, col, "%s", tag.c_str());
            } else {
                ImPlot::TagX(f, col, "%s", tag.c_str());
            }
            if (pane == 0UZ) {
                self._markers.drawnLabels.push_back(std::move(tag));
            }
        };
        auto& m = self._markers;
        if (pane == 0UZ) {
            m.drawnLabels.clear();
        }
        const bool rangeShown = self.range_style.value != RangeStyle::hidden;
        const bool f0Shown    = self.f0_style.value != MarkerStyle::hidden;
        const auto rangeUnset = [&] { return std::isnan(self.range_min.value) || std::isnan(self.range_max.value); };
        const auto f0Unset    = [&] { return std::isnan(self.f0.value); };
        if ((rangeShown && rangeUnset()) || (f0Shown && f0Unset())) {
            self.placeUnsetMarkers(onY ? limits.Y : limits.X);
        }
        std::array<ImVec2, 3> handles{ImVec2{-1.f, -1.f}, ImVec2{-1.f, -1.f}, ImVec2{-1.f, -1.f}};
        bool                  rangeHeld     = false;
        bool                  f0Held        = false;
        const auto            stopFollowing = [&] {
            if (self.follow_inputs.value) {
                self.follow_inputs.value = false;
                std::ignore              = self.settings().set({{"follow_inputs", false}});
            }
        };

        if (rangeShown && (m.draggedRange || !rangeUnset())) {
            const ImVec4 col    = colour(self.range_color.value, look.frequencyMarkerColour);
            const bool   lines  = self.range_style.value == RangeStyle::lines || self.range_style.value == RangeStyle::both;
            const bool   shaded = self.range_style.value == RangeStyle::shaded || self.range_style.value == RangeStyle::both;
            auto [low, high]    = self.shownRange();
            if (shaded) {
                const ImVec2 a = toPixels(low, other.Min);
                const ImVec2 b = toPixels(high, other.Max);
                ImPlot::PushPlotClipRect();
                ImPlot::GetPlotDrawList()->AddRectFilled(ImMin(a, b), ImMax(a, b), ImGui::GetColorU32(ImVec4(col.x, col.y, col.z, look.rangeFillAlpha)));
                ImPlot::PopPlotClipRect();
            }
            const ImVec4 edge      = lines ? col : ImVec4(col.x, col.y, col.z, look.rangeFillAlpha); // shaded only: faint, still draggable
            bool         lowHeld   = false;
            bool         highHeld  = false;
            const bool   lowMoved  = drag(0, &low, edge, look.rangeLineWidth, &lowHeld);
            const bool   highMoved = drag(1, &high, edge, look.rangeLineWidth, &highHeld);
            if (lowMoved || highMoved) {
                const double minWidth = std::max(0.0, self.range_min_width.value);
                if (high - low < minWidth) {
                    if (lowMoved) {
                        low = high - minWidth;
                    } else {
                        high = low + minWidth;
                    }
                }
                m.draggedRange = std::array{std::min(low, high), std::max(low, high)};
                stopFollowing();
            }
            rangeHeld  = lowHeld || highHeld;
            handles[0] = point(low);
            handles[1] = point(high);
            if (self.show_range_labels.value) {
                label("f\u208B", low, col);
                label("f\u208A", high, col);
            }
        }

        if (f0Shown && (m.draggedF0 || !f0Unset())) {
            const ImVec4 col    = colour(self.f0_color.value, look.frequencyMarkerColour);
            const bool   dashed = self.f0_style.value == MarkerStyle::dashed;
            double       f      = self.shownF0();
            bool         held   = false;
            const bool   moved  = drag(2, &f, dashed ? ImVec4(col.x, col.y, col.z, 0.f) : col, look.rangeLineWidth, &held); // dashed: drawn below
            if (dashed) {
                const ImVec2 from = ImMin(toPixels(f, other.Min), toPixels(f, other.Max));
                const ImVec2 to   = ImMax(toPixels(f, other.Min), toPixels(f, other.Max));
                const float  span = onY ? to.x - from.x : to.y - from.y;
                const float  dash = std::max(look.f0DashLength, 1.f);
                ImPlot::PushPlotClipRect();
                const auto nDashes = static_cast<std::size_t>(std::ceil(std::max(0.f, span / (2.f * dash))));
                for (std::size_t k = 0UZ; k < nDashes; ++k) {
                    const float  at  = static_cast<float>(k) * 2.f * dash;
                    const float  end = std::min(at + dash, span);
                    const ImVec2 a   = onY ? ImVec2(from.x + at, from.y) : ImVec2(from.x, from.y + at);
                    const ImVec2 b   = onY ? ImVec2(from.x + end, from.y) : ImVec2(from.x, from.y + end);
                    ImPlot::GetPlotDrawList()->AddLine(a, b, ImGui::GetColorU32(col), look.rangeLineWidth);
                }
                ImPlot::PopPlotClipRect();
            }
            if (moved) {
                m.draggedF0 = f;
                stopFollowing();
            }
            f0Held     = held;
            handles[2] = point(f);
            if (self.show_f0_labels.value) {
                label("f\u2080", f, col);
            }
        }

        if (pane == 0UZ) {
            m.drawnHandles = handles;
        }
        const std::size_t p = std::min(pane, FrequencyMarkers::kPanes - 1UZ);
        if (m.rangeHeld[p] && !rangeHeld && m.draggedRange) {
            if (self.snap_to_bins.value) {
                (*m.draggedRange)[0] = self.nearestBin((*m.draggedRange)[0]);
                (*m.draggedRange)[1] = self.nearestBin((*m.draggedRange)[1], (*m.draggedRange)[0] + std::max(0.0, self.range_min_width.value));
            }
            toolbar::sendToTargets(self.msgOut, self.range_min_targets.value, (*m.draggedRange)[0]);
            toolbar::sendToTargets(self.msgOut, self.range_max_targets.value, (*m.draggedRange)[1]);
        }
        if (m.f0Held[p] && !f0Held && m.draggedF0) {
            if (self.snap_to_bins.value) {
                *m.draggedF0 = self.nearestBin(*m.draggedF0);
            }
            toolbar::sendToTargets(self.msgOut, self.f0_targets.value, *m.draggedF0);
        }
        m.rangeHeld[p] = rangeHeld;
        m.f0Held[p]    = f0Held;
    }

    void plotLegendEntries() const { // enables the legend and its drag and drop on charts that plot no line per sink
        for (const auto& sink : _signalSinks) {
            ImPlot::SetNextLineStyle(sinkColor(sink->color()));
            ImPlot::PlotDummy(plotLabel(*sink).c_str());
        }
    }

    [[nodiscard]] auto enabledSinks() const {
        return _signalSinks | std::views::filter([](const auto& s) { return s && s->drawEnabled(); });
    }

    template<typename Self>
    [[nodiscard]] inline SignalKind displayedSignalKinds(this const Self& self) noexcept {
        auto result = SignalKind::None;
        for (const auto& signalSinkPtr : self._signalSinks) {
            if (signalSinkPtr) {
                result = result | signalSinkPtr->signalKind();
            }
        }
        return result;
    }

    template<typename Self>
    void setupSingleAxis(this Self& self, bool isX, ImAxis axisId, const ImVec2& plotSize, bool showGrid, LabelFormat defaultFormat = LabelFormat::Auto, bool foreground = false, std::optional<ImPlotCond> condOverride = std::nullopt) {
        const auto      dashCfg = parseAxisConfig(self.ui_constraints.value, isX);
        const AxisScale scale   = dashCfg ? dashCfg->scale.value_or(AxisScale::Linear) : AxisScale::Linear;
        const auto      format  = dashCfg ? dashCfg->format : defaultFormat;

        const bool isAutoScale          = isX ? static_cast<bool>(self.x_auto_scale) : static_cast<bool>(self.y_auto_scale);
        const auto [minLimit, maxLimit] = axisLimits(isAutoScale, isX ? static_cast<double>(self.x_min) : static_cast<double>(self.y_min), isX ? static_cast<double>(self.x_max) : static_cast<double>(self.y_max), dashCfg);

        auto [quantity, unit] = self.sinkAxisInfo(isX);
        AxisCategory cat{.quantity = quantity, .unit = unit};
        auto         cond = condOverride.value_or(self.trackLimitsCond(isX, minLimit, maxLimit));
        axis::setupAxis(axisId, cat, format, axisLabelWidthOrDefault(dashCfg, defaultAxisLabelWidthFor(axisId, plotSize)), minLimit, maxLimit, 1UZ, scale, self._unitStore, showGrid, foreground, cond, nullptr, self.decorated(axisId, isX ? AxisKind::X : AxisKind::Y));
    }

    ImPlotCond trackLimitsCond(bool isX, double newMin, double newMax, std::size_t axisIdx = 0UZ) {
        auto& prevMin   = isX ? _prevXMin[axisIdx] : _prevYMin[axisIdx];
        auto& prevMax   = isX ? _prevXMax[axisIdx] : _prevYMax[axisIdx];
        auto& forceFlag = isX ? _limitsForceAppliedX[axisIdx] : _limitsForceAppliedY[axisIdx];
        bool  changed   = (newMin != prevMin || newMax != prevMax);
        prevMin         = newMin;
        prevMax         = newMax;
        forceFlag       = changed;
        return changed ? ImPlotCond_Always : ImPlotCond_Once;
    }

    template<typename Self>
    void addSignalSink(this Self& self, std::shared_ptr<SignalSink> sink) {
        if (!sink) {
            return;
        }
        const auto requestedSinkCapacity = [&]() -> std::size_t {
            if (sink->signalKind() == SignalKind::Dataset1D) {
                if constexpr (requires { self.max_history_count.value; }) {
                    return std::max(kDefaultDataSetHistorySize, static_cast<std::size_t>(self.max_history_count.value));
                }
                return kDefaultDataSetHistorySize;
            }
            if constexpr (requires { self.n_history.value; }) {
                return static_cast<std::size_t>(self.n_history.value);
            }
            return kDefaultHistorySize;
        };
        sink->requestCapacity(std::string(self.unique_name), requestedSinkCapacity());
        if (!std::ranges::contains(self._signalSinks, sink)) {
            self._signalSinks.push_back(std::move(sink));
        }
    }

    void removeSignalSink(std::string_view name) {
        std::erase_if(_signalSinks, [&name](const auto& sink) { return sink && (sink->name() == name || sink->signalName() == name); });
    }

    void clearSignalSinks() { _signalSinks.clear(); }

    [[nodiscard]] std::size_t                                     signalSinkCount() const noexcept { return _signalSinks.size(); }
    [[nodiscard]] const std::vector<std::shared_ptr<SignalSink>>& signalSinks() const noexcept { return _signalSinks; }
    [[nodiscard]] std::vector<std::shared_ptr<SignalSink>>&       signalSinks() noexcept { return _signalSinks; }

    [[nodiscard]] std::pair<std::string, std::string> sinkAxisInfo(bool isX) const {
        for (const auto& sink : _signalSinks) {
            auto quantity = isX ? sink->abscissaQuantity() : sink->signalQuantity();
            auto unit     = isX ? sink->abscissaUnit() : sink->signalUnit();
            if (!quantity.empty() || !unit.empty()) {
                return {std::string(quantity), std::string(unit)};
            }
        }
        return isX ? std::pair{std::string("Frequency"), std::string("Hz")} : std::pair{std::string("magnitude"), std::string("dB")};
    }

    void syncSinksFromNames(const std::vector<std::string>& sinkNames) {
        std::set<std::string> desired(sinkNames.begin(), sinkNames.end());
        std::erase_if(_signalSinks, [&desired](const auto& sink) { return sink && !desired.contains(std::string(sink->name())) && !desired.contains(std::string(sink->signalName())); });

        std::set<std::string> current;
        for (const auto& sink : _signalSinks) {
            if (sink) {
                current.insert(std::string(sink->name()));
                current.insert(std::string(sink->signalName()));
            }
        }

        auto& registry = SinkRegistry::instance();
        for (const auto& name : sinkNames) {
            if (!current.contains(name)) {
                if (auto sink = registry.findSink([&name](const auto& s) { return s.signalName() == name || s.name() == name; })) {
                    _signalSinks.push_back(sink);
                }
            }
        }
    }

    [[nodiscard]] std::vector<std::string> getSinkNames() const {
        std::vector<std::string> names;
        names.reserve(_signalSinks.size());
        for (const auto& sink : _signalSinks) {
            if (sink) {
                names.push_back(std::string(sink->name()));
            }
        }
        return names;
    }

    template<typename Self>
    void onDataSinksChanged(this Self& self, const std::vector<std::string>& sinkNames) {
        self.syncSinksFromNames(sinkNames);
        for (auto& sink : self._signalSinks) {
            self.addSignalSink(sink);
        }
    }

    void syncSinksIfNeeded(const std::vector<std::string>& dataSinks) {
        const auto bound = [](const auto& sink, const std::string& name) { return sink && (sink->name() == name || sink->signalName() == name); };
        if (!std::ranges::equal(_signalSinks, dataSinks, bound)) {
            syncSinksFromNames(dataSinks);
        }
    }

    template<typename Self>
    void onSinkRemovedFromDnd(this Self& self, std::string_view sinkUniqueName) {
        const auto sink = std::ranges::find_if(self._signalSinks, [&sinkUniqueName](const auto& entry) { return entry && entry->uniqueName() == sinkUniqueName; });
        if (sink == self._signalSinks.end()) {
            return;
        }
        const auto matchesRemovedSink = [&](std::string_view name) { return name == (*sink)->name() || name == (*sink)->signalName(); };
        auto       remainingNames     = self.data_sinks.value;
        std::erase_if(remainingNames, matchesRemovedSink);
        for (const auto& other : self._signalSinks) {
            if (other && other != *sink && (matchesRemovedSink(other->name()) || matchesRemovedSink(other->signalName()))) {
                const std::string reference = findSinkReference(*other);
                if (reference.empty()) {
                    components::Notification::warning("Cannot remove this signal: give the other signals in the chart distinct block names first.");
                    return;
                }
                if (!std::ranges::contains(remainingNames, reference)) {
                    remainingNames.push_back(reference);
                }
            }
        }
        self.data_sinks.value = std::move(remainingNames);
        self._signalSinks.erase(sink);
        self.persistDataSinks();
    }

    template<typename Self>
    void setAndStage(this Self& self, const gr::property_map& parameters) {
        std::ignore = self.settings().set(parameters);
        std::ignore = self.settings().setStaged(parameters);
    }

    template<typename Self>
    void persistDataSinks(this Self& self) {
        gr::Tensor<gr::pmt::Value> sinks(gr::extents_from, {self.data_sinks.value.size()});
        for (std::size_t i = 0; i < self.data_sinks.value.size(); ++i) {
            sinks[i] = self.data_sinks.value[i];
        }
        self.setAndStage({{std::pmr::string("data_sinks"), std::move(sinks)}});
    }

    /// null for a sink the chart cannot draw or draws already
    template<typename Self>
    [[nodiscard]] std::shared_ptr<SignalSink> droppableSink(this const Self& self, const dnd::Payload& payload) {
        auto sink = SinkRegistry::instance().getSink(payload.sinkUniqueName);
        if (!sink || !detail::isCompatible(sink->signalKind(), Self::kSupportedSignals) || findSinkReference(*sink).empty() || std::ranges::contains(self._signalSinks, sink)) {
            return nullptr;
        }
        return sink;
    }

    template<typename Self>
    [[nodiscard]] bool onSinkAddedFromDnd(this Self& self, const dnd::Payload& payload) {
        auto sink = self.droppableSink(payload);
        if (!sink) {
            return false;
        }
        const std::string sinkName = findSinkReference(*sink);
        if (!std::ranges::contains(self.data_sinks.value, sinkName)) {
            self.data_sinks.value.push_back(sinkName);
            self.persistDataSinks();
        }
        self.addSignalSink(std::move(sink));
        const auto fitAutoAxes = [&](AxisKind axis, const auto& autoScaleField) {
            constexpr std::size_t kAxisCount = requires { autoScaleField.value[0]; } ? 3UZ : 1UZ;
            for (std::size_t i = 0UZ; i < kAxisCount; ++i) {
                if (readAutoScale(autoScaleField, i)) {
                    self.enableAxisAutoFit(axis, i);
                }
            }
        };
        if constexpr (requires {
                          self.x_auto_scale;
                          self.y_auto_scale;
                      }) {
            fitAutoAxes(AxisKind::X, self.x_auto_scale);
            fitAutoAxes(AxisKind::Y, self.y_auto_scale);
        }
        return true;
    }

    template<typename Self>
    void removeSinkDraggedAway(this Self& self) {
        if (dnd::gState.isAcceptedFrom(self.unique_name)) {
            self.onSinkRemovedFromDnd(dnd::gState.sinkUniqueName);
            dnd::gState.reset();
        }
    }

    template<typename Self>
    void setupLegendDragSources(this Self& self) {
        for (const auto& sink : self._signalSinks) {
            const auto label = plotLabel(*sink);
            if (ImPlot::BeginDragDropSourceItem(label.c_str())) {
                dnd::setupPayload(sink, self.unique_name);
                dnd::renderDragTooltip(sink);
                ImPlot::EndDragDropSource();
            }
        }
    }

    template<typename Self>
    bool acceptPlotDrop(this Self& self, const char* payloadType = dnd::kPayloadType) {
        static constexpr bool hasSupportedSignals = requires {
            { Self::kSupportedSignals };
        };
        static_assert(hasSupportedSignals, "Every chart type must define `static constexpr SignalKind kSupportedSignals = ...`");
        const auto payloadResult = dnd::getPayloadStatus(payloadType, Self::kSupportedSignals);
        if (payloadResult.payload && !payloadResult.isCompatible) {
            return false;
        }

        if (ImPlot::BeginDragDropTargetPlot()) {
            gr::on_scope_exit _([] { ImPlot::EndDragDropTarget(); });

            if (!ImGui::AcceptDragDropPayload(payloadType) || !payloadResult.payload || !payloadResult.payload->isValid() || !self.droppableSink(*payloadResult.payload)) {
                return false;
            }
            // a chart draws holding its sinks' locks, and adding a sink locks it: the next prologue adds it, holding none
            self._pendingDrop = *payloadResult.payload;

            if (payloadResult.payload->hasSource()) {
                dnd::gState.accepted = true;
            }
            return true;
        }
        return false;
    }

    template<typename Self>
    void drawChartTypeSubmenu(this Self& self) {
        if (auto menu = ChoiceSubmenu("Change Type", ChoiceMenuItemLook{.icon = menu_icons::kChangeType}, ChoiceMenuFlags::None)) {
            const auto minimumCompatibility = self.displayedSignalKinds();
            for (const auto& type : registeredChartTypes()) {
                bool disabled                     = false;
                auto otherSignalCompatibilityIter = chartTypes().find(type);
                if (otherSignalCompatibilityIter != chartTypes().end() && (otherSignalCompatibilityIter->second & minimumCompatibility) != minimumCompatibility) {
                    disabled = true;
                }

                imw::Disabled _(disabled);
                bool          isCurrent = type.ends_with(std::remove_cvref_t<Self>::kChartTypeName);
                if (menuItem(type.c_str(), nullptr, isCurrent)) {
                    if (!isCurrent && gChartRequests && gChartRequests->transmute) {
                        gChartRequests->transmute(self.unique_name, type);
                    }
                }
            }
        }
    }

    template<typename Self>
    void drawAxisSubmenuContent(this Self& self, AxisKind axis, std::size_t axisIndex = 0UZ) {
        const bool isX = (axis == AxisKind::X);

        const ImAxis targetXAxis = ImAxis_X1 + static_cast<int>(isX ? axisIndex : 0);
        const ImAxis targetYAxis = ImAxis_Y1 + static_cast<int>(isX ? 0 : axisIndex);
        const auto   plotLimits  = ImPlot::GetPlotLimits(targetXAxis, targetYAxis);
        const auto&  axisLimits  = isX ? plotLimits.X : plotLimits.Y;
        const double plotMin     = axisLimits.Min;
        const double plotMax     = axisLimits.Max;

        {
            std::string headerLabel;
            if constexpr (requires {
                              self._xCategories;
                              self._yCategories;
                          }) {
                const auto& cats = isX ? self._xCategories : self._yCategories;
                if (axisIndex < cats.size() && cats[axisIndex].has_value()) {
                    headerLabel = cats[axisIndex]->buildLabel();
                }
            }
            if (headerLabel.empty()) {
                auto [quantity, unit] = self.sinkAxisInfo(isX);
                headerLabel           = quantity.empty() ? std::format("{}{}", isX ? "X" : "Y", axisIndex + 1) : labelWithUnit(quantity, unit);
            }
            menu_icons::iconText(isX ? menu_icons::kXAxis : menu_icons::kYAxis, headerLabel.c_str());
            ImGui::Separator();
        }

        auto drawEnumCombo = [&]<typename E>(const char* icon, const char* text, const char* comboId, E current, auto&& setter) {
            menu_icons::iconText(icon, text);
            ImGui::SameLine();
            const float w = [] {
                float maxW = 0.0f;
                for (auto e : gr::meta::enumValues<E>()) {
                    maxW = std::max(maxW, ImGui::CalcTextSize(gr::meta::enumName(e).value_or("").data()).x);
                }
                return maxW + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetFrameHeight();
            }();
            ImGui::SetNextItemWidth(w);
            if (beginCombo(comboId, gr::meta::enumName(current).value_or("").data())) {
                for (auto e : gr::meta::enumValues<E>()) {
                    if (selectable(gr::meta::enumName(e).value_or("").data(), e == current)) {
                        setter(e);
                    }
                    if (e == current) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                endCombo();
            }
            detail::onScrollWheel([&](float wheel) {
                if (const auto next = detail::enumStepped(current, wheel)) {
                    setter(*next);
                }
            });
        };

        if constexpr (requires {
                          self.getAxisScale(AxisKind::X, 0UZ);
                          self.setAxisScale(AxisKind::X, AxisScale::Linear, 0UZ);
                      }) {
            drawEnumCombo(menu_icons::kScale, "scale:", "##scale", self.getAxisScale(axis, axisIndex).value_or(AxisScale::Linear), [&](AxisScale s) { self.setAxisScale(axis, s, axisIndex); });
        } else if constexpr (requires {
                                 self.getAxisScale(AxisKind::X);
                                 self.setAxisScale(AxisKind::X, AxisScale::Linear);
                             }) {
            drawEnumCombo(menu_icons::kScale, "scale:", "##scale", self.getAxisScale(axis).value_or(AxisScale::Linear), [&](AxisScale s) { self.setAxisScale(axis, s); });
        }
        if constexpr (requires {
                          self.getAxisFormat(AxisKind::X, 0UZ);
                          self.setAxisFormat(AxisKind::X, LabelFormat::Auto, 0UZ);
                      }) {
            drawEnumCombo(menu_icons::kFormat, "format:", "##format", self.getAxisFormat(axis, axisIndex), [&](LabelFormat f) { self.setAxisFormat(axis, f, axisIndex); });
        }
        {
            const AxisDecoration decoration = self.axisDecoration(axis, axisIndex);
            drawEnumCombo(menu_icons::kPlacement, "placement:", "##placement", decoration.placement, [&](AxisPlacement p) { self.setAxisPlacement(axis, p, axisIndex); });
            menu_icons::icon(menu_icons::kTitle);
            if (bool showTitle = decoration.showTitle; checkbox("show title", &showTitle)) {
                self.setAxisShowTitle(axis, showTitle, axisIndex);
            }
        }

        if constexpr (requires {
                          self.x_min;
                          self.x_max;
                          self.y_min;
                          self.y_max;
                          self.x_auto_scale;
                          self.y_auto_scale;
                      }) {
            auto drawAxisLimitControls = [&](auto& autoScaleField, auto& minField, auto& maxField) {
                bool autoFit = readAutoScale(autoScaleField, axisIndex);

                drawAutoFitControls(
                    autoFit,
                    [&] {
                        if (autoFit) {
                            self.enableAxisAutoFit(axis, axisIndex);
                        } else {
                            writeAxisField(autoScaleField, axisIndex, false);
                            writeAxisField(minField, axisIndex, plotMin);
                            writeAxisField(maxField, axisIndex, plotMax);
                        }
                    },
                    [&] { self.requestAxisFit(axis, axisIndex); });
                drawLimitSpinners(autoFit, autoFit ? plotMin : readLimit(minField, axisIndex), autoFit ? plotMax : readLimit(maxField, axisIndex), [&](double v) { writeAxisField(minField, axisIndex, v); }, [&](double v) { writeAxisField(maxField, axisIndex, v); });
            };

            if (isX) {
                drawAxisLimitControls(self.x_auto_scale, self.x_min, self.x_max);
            } else {
                drawAxisLimitControls(self.y_auto_scale, self.y_min, self.y_max);
            }
        }
    }

    template<typename Self>
    void drawHistoryDepthWidget(this Self& self) {
        const auto&          chartStyle  = LookAndFeel::instance().chartStyle;
        constexpr gr::Size_t kMinSamples = 4U;
        constexpr gr::Size_t kMaxSamples = 1'000'000U;

        constexpr std::array                   kTimeStops   = {0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 3.0, 4.0, 5.0, 10.0, 20.0, 30.0, 60.0, 120.0, 300.0, 600.0, 1800.0, 3600.0};
        constexpr std::array<gr::Size_t, 22UZ> kSampleStops = {4U, 10U, 20U, 50U, 100U, 200U, 500U, 1'000U, 2'000U, 5'000U, 10'000U, 20'000U, 50'000U, 100'000U, 200'000U, 500'000U, 1'000'000U, 2'000'000U, 5'000'000U, 10'000'000U, 50'000'000U, 100'000'000U};

        float sampleRate = 0.0f;
        for (const auto& sink : self._signalSinks) {
            if (sink) {
                sampleRate = sink->sampleRate();
                break;
            }
        }
        const bool rateKnown = sampleRate > 0.0f;
        const auto inSeconds = [&] { return self._historyDisplayUnit == HistoryUnit::seconds; };

        double displayValue = static_cast<double>(self.n_history.value);
        if (inSeconds() && rateKnown) {
            displayValue = static_cast<double>(self.n_history.value) / static_cast<double>(sampleRate);
        }

        const auto toSamples = [&](double val) -> gr::Size_t {
            if (inSeconds() && rateKnown) {
                double samples = std::ceil(std::max(val, 0.0) * static_cast<double>(sampleRate));
                return static_cast<gr::Size_t>(std::clamp(samples, static_cast<double>(kMinSamples), static_cast<double>(kMaxSamples)));
            }
            return static_cast<gr::Size_t>(std::clamp(std::max(val, 0.0), static_cast<double>(kMinSamples), static_cast<double>(kMaxSamples)));
        };
        const auto scheduleResize    = [&] { self._pendingResizeTime = ImGui::GetTime() + kCapacityDebounceSeconds; };
        const auto applyDisplayValue = [&] {
            self.n_history = toSamples(displayValue);
            scheduleResize();
        };
        const auto   step            = [&] { return std::max(inSeconds() ? 0.1 : 100.0, displayValue * 0.1); };
        const double minDisplayValue = inSeconds() ? 0.001 : static_cast<double>(kMinSamples);

        menu_icons::icon(menu_icons::kHistory);
        {
            imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
            if (button("\u{f146}##depthDec")) { // minus-square
                displayValue = std::max(displayValue - step(), minDisplayValue);
                applyDisplayValue();
            }
        }
        ImGui::SameLine(0.0f, chartStyle.menuSpinnerSpacing);

        ImGui::SetNextItemWidth(chartStyle.historyDepthDragWidth);
        float       dragSpeed = static_cast<float>(std::max(displayValue * 0.01, 0.001));
        const char* format    = inSeconds() ? "%.3g" : "%.0f";
        if (ImGui::DragScalar("##historyValue", ImGuiDataType_Double, &displayValue, dragSpeed, nullptr, nullptr, format)) {
            applyDisplayValue();
        }
        suppressSwipeGestureWhileItemActive();
        detail::onScrollWheel([&](float wheel) {
            displayValue += static_cast<double>(wheel) * step();
            displayValue = std::max(displayValue, minDisplayValue);
            applyDisplayValue();
        });

        ImGui::SameLine(0.0f, chartStyle.menuSpinnerSpacing);
        {
            imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
            if (button("\u{f0fe}##depthInc")) { // plus-square
                displayValue += step();
                applyDisplayValue();
            }
        }

        ImGui::SameLine();

        ImGui::SetNextItemWidth(chartStyle.historyDepthComboWidth);
        auto currentUnitName = gr::meta::enumName(self._historyDisplayUnit).value_or("");
        if (beginCombo("##historyUnit", currentUnitName.data())) {
            for (auto unit : gr::meta::enumValues<HistoryUnit>()) {
                const bool    selected = (unit == self._historyDisplayUnit);
                imw::Disabled disabledGuard(unit == HistoryUnit::seconds && !rateKnown);
                if (selectable(gr::meta::enumName(unit).value_or("").data(), selected)) {
                    self._historyDisplayUnit = unit;
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            endCombo();
        }
        detail::onScrollWheel([&](float wheel) {
            if (const auto next = detail::enumStepped(self._historyDisplayUnit, wheel)) {
                self._historyDisplayUnit = *next;
            }
        });

        const auto drawStopSlider = [&](const auto& stops, double current, auto&& formatStop, auto&& samplesAt) {
            const float sliderMin = 0.0f;
            const float sliderMax = static_cast<float>(stops.size() - 1);
            const auto  nearest   = std::ranges::min_element(stops, {}, [current](auto stop) { return std::abs(std::log(current) - std::log(static_cast<double>(stop))); });
            float       bestIdx   = static_cast<float>(std::distance(std::ranges::begin(stops), nearest));
            if (sliderScalar("##historySlider", {.dataType = ImGuiDataType_Float, .data = &bestIdx, .min = &sliderMin, .max = &sliderMax, .format = formatStop(stops[static_cast<std::size_t>(std::round(bestIdx))]).c_str(), .flags = ImGuiSliderFlags_NoInput}) != SliderAction::NotEdited) {
                self.n_history = samplesAt(stops[static_cast<std::size_t>(std::clamp(std::round(bestIdx), sliderMin, sliderMax))]);
                scheduleResize();
            }
            detail::onScrollWheel([&](float wheel) {
                bestIdx        = std::clamp(std::round(bestIdx) + ((wheel > 0.0f) ? 1.0f : -1.0f), sliderMin, sliderMax);
                self.n_history = samplesAt(stops[static_cast<std::size_t>(bestIdx)]);
                scheduleResize();
            });
        };
        const auto formatTimeStop = [](double seconds) {
            if (seconds >= 60.0) {
                return std::format("{:.0f} min", seconds / 60.0);
            }
            if (seconds >= 1.0) {
                return std::format("{:.0f} s", seconds);
            }
            if (seconds >= 0.01) {
                return std::format("{:.0f} ms", seconds * 1e3);
            }
            return std::format("{:.1f} ms", seconds * 1e3);
        };
        const auto formatSampleStop = [](gr::Size_t samples) -> std::string {
            if (samples >= 1'000'000U) {
                return std::format("{:.0f}M", static_cast<double>(samples) / 1e6);
            }
            if (samples >= 1'000U) {
                return std::format("{:.0f}k", static_cast<double>(samples) / 1e3);
            }
            return std::format("{}", samples);
        };

        ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x, 60.0f));
        if (inSeconds() && rateKnown) {
            drawStopSlider(kTimeStops, static_cast<double>(self.n_history.value) / static_cast<double>(sampleRate), formatTimeStop, [&](double seconds) { return std::clamp(static_cast<gr::Size_t>(std::ceil(seconds * static_cast<double>(sampleRate))), kMinSamples, kMaxSamples); });
        } else {
            drawStopSlider(kSampleStops, static_cast<double>(self.n_history.value), formatSampleStop, [&](gr::Size_t samples) { return std::clamp(samples, kMinSamples, kMaxSamples); });
        }

        const gr::Size_t nSamples = self.n_history.value;
        if (self._historyDisplayUnit == HistoryUnit::seconds) {
            if (rateKnown) {
                ImGui::TextDisabled("= %zu samples @ %.0f Hz", static_cast<std::size_t>(nSamples), static_cast<double>(sampleRate));
            } else {
                ImGui::TextDisabled("sample rate unknown");
            }
        } else {
            if (rateKnown) {
                double      durationSeconds = static_cast<double>(nSamples) / static_cast<double>(sampleRate);
                std::string durationStr;
                if (durationSeconds >= 1.0) {
                    durationStr = std::format("{:.2f} s", durationSeconds);
                } else if (durationSeconds >= 0.001) {
                    durationStr = std::format("{:.2f} ms", durationSeconds * 1000.0);
                } else {
                    durationStr = std::format("{:.2f} \xc2\xb5s", durationSeconds * 1'000'000.0); // µs
                }
                ImGui::TextDisabled("\xe2\x89\x88 %s @ %.0f Hz", durationStr.c_str(), static_cast<double>(sampleRate)); // ≈
            }
        }
    }

    template<typename Self>
    void updateAllSinksCapacity(this Self& self) {
        for (auto& sink : self._signalSinks) {
            self.addSignalSink(sink);
        }
        self._lastCapacityRefreshTime = ImGui::GetTime();
    }

    template<typename Self>
    void refreshCapacityIfNeeded(this Self& self) {
        const double now = ImGui::GetTime();

        if (self._pendingResizeTime > 0.0 && now >= self._pendingResizeTime) {
            self._pendingResizeTime = 0.0;
            self.updateAllSinksCapacity();
        }

        if ((now - self._lastCapacityRefreshTime) >= kCapacityRefreshIntervalSeconds) {
            self.updateAllSinksCapacity();
        }
        for (auto& sink : self._signalSinks) {
            if (sink) {
                sink->expireCapacityRequests();
            }
        }
    }

    void requestRenderReset() noexcept { _renderResetPending.store(true); }

    template<typename Self>
    void applyPendingRenderReset(this Self& self) {
        if (self._renderResetPending.exchange(false)) {
            self.resetRenderState();
        }
    }

    template<typename Self>
    DrawPrologue prepareDrawPrologue(this Self& self, const gr::property_map& config) {
        if constexpr (requires { self.resetRenderState(); }) {
            self.applyPendingRenderReset();
        }
        if (self.settings().changed()) {
            std::ignore = self.settings().applyStagedParameters();
        }
        self.removeSinkDraggedAway();
        if (const auto drop = std::exchange(self._pendingDrop, std::nullopt)) {
            std::ignore = self.onSinkAddedFromDnd(*drop);
        }
        self.syncSinksIfNeeded(self.data_sinks.value);
        self.refreshCapacityIfNeeded();

        const ChartMode chartMode  = chartModeFrom(config);
        const bool      layoutMode = chartMode == ChartMode::Layout;

        bool effectiveShowLegend = false;
        if constexpr (requires { self.show_legend; }) {
            effectiveShowLegend = chartMode == ChartMode::Interaction && self.show_legend.value;
        }

        float  layoutOffset = layoutMode ? LookAndFeel::instance().dashboardStyle.layoutModeChartInset : 0.f;
        ImVec2 plotSize     = chartSizeFrom(config).value_or(ImGui::GetContentRegionAvail()) - ImVec2(2 * layoutOffset, 2 * layoutOffset);
        float  legendShown  = 1.f;
        if (effectiveShowLegend && LookAndFeel::instance().autoHideLegends) {
            const ImGuiIO& io     = ImGui::GetIO();
            const ImVec2   corner = ImGui::GetCursorScreenPos();
            const bool     moving = ImRect(corner, corner + plotSize).Contains(io.MousePos) && (io.MouseDelta.x != 0.f || io.MouseDelta.y != 0.f);
            legendShown           = 1.f - self._legendAutoHide.advance(moving, io.DeltaTime);
            if (legendShown > 0.f) { // the countdown or the fade still running
                globalFramePacer().requestFrame();
            }
            effectiveShowLegend = legendShown > 0.f;
        }
        ImPlotFlags plotFlags = ImPlotFlags_NoMouseText | ImPlotFlags_NoTitle | ImPlotFlags_NoMenus | ImPlotFlags_NoFrame;
        if (!effectiveShowLegend) {
            plotFlags |= ImPlotFlags_NoLegend;
        }

        if (chartMode == ChartMode::Layout || chartNoInputsFrom(config)) {
            plotFlags |= ImPlotFlags_NoInputs | ImPlotFlags_NoBoxSelect;
        }

        bool effectiveShowGrid = true;
        if constexpr (requires { self.show_grid; }) {
            effectiveShowGrid = self.show_grid.value;
        }

        return DrawPrologue{.plotFlags = plotFlags, .plotSize = plotSize, .showLegend = effectiveShowLegend, .chartMode = chartMode, .showGrid = effectiveShowGrid, .style = ScopedChartStyle(LookAndFeel::instance().chartStyle, legendShown)};
    }

    template<typename Self>
    void applyChartSettings(this Self& self, const gr::property_map& newSettings) {
        if (newSettings.contains("data_sinks")) {
            self.onDataSinksChanged(self.data_sinks.value);
        }
        if constexpr (requires { self.follow_inputs; }) {
            if (self.follow_inputs.value) {
                self._markers.draggedRange.reset();
                self._markers.draggedF0.reset();
            }
        }
        if constexpr (requires { self.n_history; }) {
            if (newSettings.contains("n_history")) {
                self.updateAllSinksCapacity();
            }
        }
        if constexpr (requires { self.max_history_count; }) {
            if (newSettings.contains("max_history_count")) {
                self.updateAllSinksCapacity();
            }
        }
    }

    template<typename Self>
    [[nodiscard]] std::optional<AxisScale> getAxisScale(this const Self& self, AxisKind axis, std::size_t axisIndex = 0UZ) noexcept {
        if (auto cfg = parseAxisConfig(self.ui_constraints.value, axis, axisIndex)) {
            return cfg->scale;
        }
        return std::nullopt;
    }

    template<typename Self>
    [[nodiscard]] LabelFormat getAxisFormat(this const Self& self, AxisKind axis, std::size_t axisIndex = 0UZ) noexcept {
        if (auto cfg = parseAxisConfig(self.ui_constraints.value, axis, axisIndex)) {
            return cfg->format;
        }
        return LabelFormat::Auto;
    }

    template<typename Self, typename E>
    void setAxisConstraintField(this Self& self, AxisKind axis, std::size_t axisIndex, std::string_view key, E value) {
        static constexpr std::array kAxisNames  = {"X", "Y", "Z"};
        gr::property_map            constraints = self.ui_constraints.value;

        gr::Tensor<gr::pmt::Value> axesVec;
        if (const auto existing = constraints.get_if<gr::TensorView<gr::pmt::Value>>("axes")) {
            axesVec = existing->owned();
        }

        const std::string targetAxis = kAxisNames[static_cast<std::size_t>(axis)];
        const auto        stored     = [&value] { // an enum by its name, as the .grc spells it
            if constexpr (std::is_enum_v<E>) {
                return gr::pmt::Value(std::pmr::string(gr::meta::enumName(value).value_or("")));
            } else {
                return gr::pmt::Value(value);
            }
        };
        bool        found        = false;
        std::size_t matchingAxes = 0UZ;
        for (auto& axisPmt : axesVec) {
            const auto axisMapView = axisPmt.get_if<gr::property_map>();
            if (!axisMapView) {
                continue;
            }
            const auto parsedKind = axisKindOf(axisMapView->value_or<std::string_view>("axis", std::string_view{}));
            if (parsedKind && *parsedKind == axis) {
                if (matchingAxes++ != axisIndex) {
                    continue;
                }
                gr::property_map axisMap = axisMapView->owned();
                axisMap.insert_or_assign(key, stored());
                axisPmt = gr::pmt::Value(std::move(axisMap));
                found   = true;
                break;
            }
        }
        if (!found) {
            for (; matchingAxes < axisIndex; ++matchingAxes) {
                gr::property_map placeholder;
                placeholder.insert_or_assign("axis", targetAxis);
                axesVec.push_back(std::move(placeholder));
            }

            gr::property_map newAxis;
            newAxis.insert_or_assign("axis", targetAxis);
            newAxis.insert_or_assign(key, stored());
            axesVec.push_back(std::move(newAxis));
        }
        constraints.insert_or_assign("axes", std::move(axesVec));
        self.ui_constraints.value = std::move(constraints);
        self.setAndStage({{"ui_constraints", self.ui_constraints.value}});
    }

    template<typename Self>
    void setAxisScale(this Self& self, AxisKind axis, AxisScale scale, std::size_t axisIndex = 0UZ) {
        self.setAxisConstraintField(axis, axisIndex, "scale", scale);
    }

    template<typename Self>
    void setAxisFormat(this Self& self, AxisKind axis, LabelFormat format, std::size_t axisIndex = 0UZ) {
        self.setAxisConstraintField(axis, axisIndex, "format", format);
    }

    /// the `axes:` entry holding an axis' placement and title
    template<typename Self>
    [[nodiscard]] std::size_t decorationEntry(this const Self& self, AxisKind axis, std::size_t axisIndex) noexcept {
        return axis == AxisKind::X ? axisIndex + self._xDecorationEntryOffset : axisIndex;
    }

    template<typename Self>
    [[nodiscard]] AxisDecoration axisDecoration(this const Self& self, AxisKind axis, std::size_t axisIndex = 0UZ) noexcept {
        const AxisDecoration fallback = axis == AxisKind::X && axisIndex == 0UZ ? self._x1DecorationFallback : AxisDecoration{};
        return decorationOf(parseAxisConfig(self.ui_constraints.value, axis, self.decorationEntry(axis, axisIndex)), fallback);
    }

    /// `axisId`'s decoration for setupAxis, kept for updateInteractions, which draws the Canvas axes
    template<typename Self>
    AxisDecoration decorated(this Self& self, ImAxis axisId, AxisKind axis, std::size_t axisIndex = 0UZ) {
        const AxisDecoration decoration                        = self.axisDecoration(axis, axisIndex);
        self._axisPlacements[static_cast<std::size_t>(axisId)] = decoration.placement;
        return decoration;
    }

    template<typename Self>
    void setAxisPlacement(this Self& self, AxisKind axis, AxisPlacement placement, std::size_t axisIndex = 0UZ) {
        self.setAxisConstraintField(axis, self.decorationEntry(axis, axisIndex), "placement", placement);
    }

    template<typename Self>
    void setAxisShowTitle(this Self& self, AxisKind axis, bool showTitle, std::size_t axisIndex = 0UZ) {
        self.setAxisConstraintField(axis, self.decorationEntry(axis, axisIndex), "show_title", showTitle);
    }

    template<typename Self>
    void updateInteractions(this Self& self, ChartMode mode) {
        axis::drawCanvasAxes(self._axisPlacements);
        self._axisPlacements = {};
        if (mode == ChartMode::Layout) {
            return;
        }

        if constexpr (requires {
                          self.x_auto_scale;
                          self.y_auto_scale;
                          self.x_min;
                          self.x_max;
                          self.y_min;
                          self.y_max;
                      }) {
            auto detectUserZoom = [](bool autoScale, auto& autoScaleField, auto& minField, auto& maxField, std::size_t idx, double plotMin, double plotMax, double prevMin, double prevMax, bool forceApplied) {
                if (!autoScale || forceApplied || !std::isfinite(prevMin) || !std::isfinite(prevMax)) {
                    return;
                }
                const double range = std::abs(prevMax - prevMin);
                const double tol   = std::max(range * 1e-3, 1e-10);
                if (std::abs(plotMin - prevMin) > tol || std::abs(plotMax - prevMax) > tol) {
                    writeAxisField(autoScaleField, idx, false);
                    writeAxisField(minField, idx, plotMin);
                    writeAxisField(maxField, idx, plotMax);
                }
            };

            const auto captureFitOnce = [](auto& fitOnce, auto& autoScale, auto& min, auto& max, std::size_t i, const ImPlotRange& range) { // auto-fit needs one full frame to resolve, then its limits are kept
                if (fitOnce == 1) {
                    fitOnce = 0;
                    writeAxisField(autoScale, i, false);
                    writeAxisField(min, i, range.Min);
                    writeAxisField(max, i, range.Max);
                } else if (fitOnce > 1) {
                    --fitOnce;
                }
            };
            for (std::size_t i = 0UZ; i < 3UZ; ++i) {
                auto limits = ImPlot::GetPlotLimits(ImAxis_X1 + static_cast<int>(i), ImAxis_Y1 + static_cast<int>(i));

                captureFitOnce(self._fitOnceX[i], self.x_auto_scale, self.x_min, self.x_max, i, limits.X);
                captureFitOnce(self._fitOnceY[i], self.y_auto_scale, self.y_min, self.y_max, i, limits.Y);

                detectUserZoom(readAutoScale(self.x_auto_scale, i), self.x_auto_scale, self.x_min, self.x_max, i, limits.X.Min, limits.X.Max, self._prevXMin[i], self._prevXMax[i], self._limitsForceAppliedX[i]);
                detectUserZoom(readAutoScale(self.y_auto_scale, i), self.y_auto_scale, self.y_min, self.y_max, i, limits.Y.Min, limits.Y.Max, self._prevYMin[i], self._prevYMax[i], self._limitsForceAppliedY[i]);
            }
        }

        std::string popupId = std::string(std::remove_cvref_t<Self>::kChartTypeName) + "ContextMenu";
        self.drawContextMenu(mode, popupId.c_str());
        if (mode == ChartMode::Interaction) {
            self.setupLegendDragSources();
            self.acceptPlotDrop();
        }
    }

    template<typename Self>
    void drawEmptyPlot(this Self& self, const char* message, ImPlotFlags plotFlags, const ImVec2& size, ChartMode chartMode) {
        if (TouchHandler<>::beginZoomablePlot(self.chart_name.value, size, plotFlags)) {
            ImPlot::SetupAxis(ImAxis_X1, "X", ImPlotAxisFlags_None);
            ImPlot::SetupAxis(ImAxis_Y1, "Y", ImPlotAxisFlags_None);
            ImPlot::SetupAxisLimits(ImAxis_X1, -1.0, 1.0, ImPlotCond_Once);
            ImPlot::SetupAxisLimits(ImAxis_Y1, -1.0, 1.0, ImPlotCond_Once);
            setupFinish();
            auto limits = ImPlot::GetPlotLimits();
            ImPlot::PlotText(message, (limits.X.Min + limits.X.Max) / 2, (limits.Y.Min + limits.Y.Max) / 2);
            tooltip::showPlotMouseTooltip();
            self.updateInteractions(chartMode);
            TouchHandler<>::endZoomablePlot();
        }
    }

    template<typename FieldType>
    static void drawColorSettingWidget(FieldType& field, const char* label) {
        const ImVec4 color = sinkColor(field.value);
        float        rgb[3]{color.x, color.y, color.z};
        if (colorEdit3(label, rgb, ImGuiColorEditFlags_NoInputs)) {
            field = float3ToRGB(rgb);
        }
    }

    template<typename FieldType>
    static void drawAutoSettingWidget(FieldType& field, std::string_view fieldName) {
        using ValueType            = FieldType::value_type;
        using LimitType            = FieldType::LimitType;
        const float    widgetWidth = LookAndFeel::instance().chartStyle.menuSettingWidgetWidth;
        constexpr bool kHasLimits  = (LimitType::MinRange != LimitType::MaxRange);
        constexpr bool kUseLog     = kHasLimits && (static_cast<double>(LimitType::MaxRange) - static_cast<double>(LimitType::MinRange)) > 100'000.0;

        const auto             label       = std::format("##{}", fieldName);
        const ImGuiSliderFlags sliderFlags = kUseLog ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None;

        if constexpr (std::is_same_v<ValueType, bool>) {
            bool val = field.value;
            if (checkbox(label.c_str(), &val)) {
                field = val;
            }
        } else if constexpr (std::is_floating_point_v<ValueType>) {
            ImGui::SetNextItemWidth(widgetWidth);
            float val = static_cast<float>(field.value);
            if constexpr (kHasLimits) {
                constexpr float              kMin = static_cast<float>(LimitType::MinRange);
                constexpr float              kMax = static_cast<float>(LimitType::MaxRange);
                const SliderScalarParameters sliderParams{
                    .dataType = ImGuiDataType_Float,
                    .data     = &val,
                    .min      = &kMin,
                    .max      = &kMax,
                    .format   = "%.2f",
                    .flags    = sliderFlags,
                };
                if (sliderScalar(label.c_str(), sliderParams) != SliderAction::NotEdited) {
                    field = static_cast<ValueType>(val);
                }
                detail::onScrollWheel([&](float wheel) {
                    if constexpr (kUseLog) {
                        val *= std::pow(1.1f, wheel);
                    } else {
                        val += wheel * (kMax - kMin) * 0.01f;
                    }
                    field = static_cast<ValueType>(std::clamp(val, kMin, kMax));
                });
            } else {
                if (ImGui::DragFloat(label.c_str(), &val, 0.01f, 0.0f, 0.0f, "%.2f")) {
                    field = static_cast<ValueType>(val);
                }
                suppressSwipeGestureWhileItemActive();
                detail::onScrollWheel([&](float wheel) {
                    val += wheel * std::max(0.01f, std::abs(val) * 0.05f);
                    field = static_cast<ValueType>(val);
                });
            }
        } else if constexpr (std::is_integral_v<ValueType> && !std::is_same_v<ValueType, bool>) {
            bool isColourPicker = false;
            if constexpr (std::is_same_v<ValueType, std::uint32_t>) {
                if (isColorUnit(FieldType::unit())) {
                    isColourPicker = true;
                    drawColorSettingWidget(field, label.c_str());
                }
            }
            if (!isColourPicker) {
                ImGui::SetNextItemWidth(widgetWidth);
                int val = static_cast<int>(field.value);
                if constexpr (kHasLimits) {
                    constexpr int                kMin = static_cast<int>(LimitType::MinRange);
                    constexpr int                kMax = static_cast<int>(LimitType::MaxRange);
                    const SliderScalarParameters sliderParams{
                        .dataType = ImGuiDataType_S32,
                        .data     = &val,
                        .min      = &kMin,
                        .max      = &kMax,
                        .format   = "%d",
                        .flags    = sliderFlags,
                    };
                    if (sliderScalar(label.c_str(), sliderParams) != SliderAction::NotEdited) {
                        field = static_cast<ValueType>(val);
                    }
                    detail::onScrollWheel([&](float wheel) {
                        if constexpr (kUseLog) {
                            int newVal = static_cast<int>(std::round(static_cast<float>(val) * std::pow(1.1f, wheel)));
                            if (newVal == val) {
                                newVal += (wheel > 0.0f) ? 1 : -1;
                            }
                            val = std::clamp(newVal, kMin, kMax);
                        } else {
                            val = std::clamp(val + static_cast<int>(wheel) * std::max(1, (kMax - kMin) / 100), kMin, kMax);
                        }
                        field = static_cast<ValueType>(val);
                    });
                } else {
                    if (ImGui::DragInt(label.c_str(), &val, 1.0f)) {
                        field = static_cast<ValueType>(val);
                    }
                    suppressSwipeGestureWhileItemActive();
                    detail::onScrollWheel([&](float wheel) {
                        val += static_cast<int>(wheel) * std::max(1, std::abs(val) / 20);
                        field = static_cast<ValueType>(val);
                    });
                }
            }
        } else if constexpr (std::is_same_v<ValueType, ImPlotColormap_>) {
            ImGui::SetNextItemWidth(widgetWidth);
            auto current = static_cast<ImPlotColormap>(field.value);
            if (beginCombo(label.c_str(), ImPlot::GetColormapName(current))) {
                const float gradientWidth = ImGui::GetContentRegionAvail().x;
                const float lineHeight    = ImGui::GetTextLineHeight();
                for (int i = 0; i < ImPlot::GetColormapCount(); ++i) {
                    bool   selected = (i == current);
                    ImVec2 pos      = ImGui::GetCursorScreenPos();
                    if (selectable(std::format("##{}", i).c_str(), selected, 0, ImVec2(gradientWidth, lineHeight))) {
                        field = static_cast<ImPlotColormap_>(i);
                    }
                    auto*       drawList = ImGui::GetWindowDrawList();
                    const int   steps    = LookAndFeel::instance().chartStyle.colormapPreviewSteps;
                    const float step     = gradientWidth / static_cast<float>(steps);
                    for (int s = 0; s < steps; ++s) {
                        float  t0 = static_cast<float>(s) / static_cast<float>(steps);
                        float  t1 = static_cast<float>(s + 1) / static_cast<float>(steps);
                        ImVec4 c0 = ImPlot::SampleColormap(t0, i);
                        ImVec4 c1 = ImPlot::SampleColormap(t1, i);
                        drawList->AddRectFilledMultiColor(ImVec2(pos.x + step * static_cast<float>(s), pos.y), ImVec2(pos.x + step * static_cast<float>(s + 1), pos.y + lineHeight), ImGui::GetColorU32(c0), ImGui::GetColorU32(c1), ImGui::GetColorU32(c1), ImGui::GetColorU32(c0));
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s", ImPlot::GetColormapName(i));
                    }
                    if (selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                endCombo();
            }
        } else if constexpr (std::is_enum_v<ValueType>) {
            ImGui::SetNextItemWidth(widgetWidth);
            auto current = field.value;
            if (beginCombo(label.c_str(), gr::meta::enumName(current).value_or("").data())) {
                for (auto e : gr::meta::enumValues<ValueType>()) {
                    bool selected = (e == current);
                    if (selectable(gr::meta::enumName(e).value_or("").data(), selected)) {
                        field = e;
                    }
                    if (selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                endCombo();
            }
        } else if constexpr (std::is_same_v<ValueType, std::string>) {
            ImGui::SetNextItemWidth(widgetWidth);
            std::array<char, 256UZ> buf{};
            std::ranges::copy(field.value | std::views::take(buf.size() - 1), buf.begin());
            if (ImGui::InputText(label.c_str(), buf.data(), buf.size())) {
                field = std::string(buf.data());
            }
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(FieldType::description().data());
    }

    template<typename Self>
    void drawAutoGeneratedSettings(this Self& self, bool visibleOnly) {
        using SelfType = std::remove_cvref_t<Self>;
        gr::refl::for_each_data_member_index<SelfType>([&](auto index) {
            constexpr std::size_t kIndex = decltype(index)::value;
            using MemberType             = gr::refl::data_member_type<SelfType, kIndex>;
            using RawType                = std::remove_cvref_t<MemberType>;

            if constexpr (gr::AnnotatedType<RawType>) {
                constexpr std::string_view kName = gr::refl::data_member_name<SelfType, kIndex>;
                if constexpr (!detail::isExcludedFromAutoSettings(kName)) {
                    constexpr bool kIsVisible = RawType::visible();
                    if (kIsVisible == visibleOnly) {
                        auto& field = gr::refl::data_member<kIndex>(self);
                        drawAutoSettingWidget(field, kName);
                    }
                }
            }
        });
    }

    template<typename Self>
    void drawSettingsSubmenu(this Self& self) {
        if (auto menu = ChoiceSubmenu("Settings", ChoiceMenuItemLook{.icon = menu_icons::kSettings}, ChoiceMenuFlags::None)) {
            self.drawAutoGeneratedSettings(/*visibleOnly=*/false);
        }
    }

    template<typename Self>
    void drawCommonContextMenuItems(this Self& self, ChartMode mode) {
        if constexpr (requires { self.n_history; }) {
            self.drawHistoryDepthWidget();
        }
        ImGui::Separator();

        for (int id = 0; id < ImAxis_COUNT; ++id) { // also reaches an axis whose placement leaves nothing outside to right-click
            if (!ImPlot::GetCurrentPlot()->Axes[id].Enabled) {
                continue;
            }
            const bool        isX   = isXAxis(id);
            const std::size_t index = static_cast<std::size_t>(isX ? id - ImAxis_X1 : id - ImAxis_Y1);
            const std::string name  = index == 0UZ ? std::format("{} axis", isX ? 'X' : 'Y') : std::format("{} axis {}", isX ? 'X' : 'Y', index + 1UZ);
            if (auto menu = ChoiceSubmenu(name.c_str(), ChoiceMenuItemLook{.icon = isX ? menu_icons::kXAxis : menu_icons::kYAxis}, ChoiceMenuFlags::None)) {
                self.drawAxisSubmenuContent(isX ? AxisKind::X : AxisKind::Y, index);
            }
        }

        self.drawSettingsSubmenu();
        self.drawAutoGeneratedSettings(/*visibleOnly=*/true);

        if (mode == ChartMode::Interaction) {
            ImGui::Separator();
            self.drawChartTypeSubmenu();
            drawRemoveChartMenuItem(self.unique_name);
        }
    }

    template<typename Self>
    void drawContextMenu(this Self& self, ChartMode mode, const char* popupId) {
        if (mode == ChartMode::Layout) {
            return;
        }

        std::optional<ImAxis> hoveredAxis;
        for (int i = 0; i < 3; ++i) {
            if (ImPlot::IsAxisHovered(ImAxis_X1 + i)) {
                hoveredAxis = ImAxis_X1 + i;
                break;
            }
            if (ImPlot::IsAxisHovered(ImAxis_Y1 + i)) {
                hoveredAxis = ImAxis_Y1 + i;
                break;
            }
        }

        const bool rightClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Right);

        if (hoveredAxis && rightClicked) {
            self._hoveredAxisForMenu = hoveredAxis;
            ImGui::OpenPopup("AxisContextMenu");
        } else if (ImPlot::IsPlotHovered() && !hoveredAxis && rightClicked) {
            ImGui::OpenPopup(popupId);
        }

        if constexpr (requires {
                          self.x_auto_scale;
                          self.y_auto_scale;
                      }) {
            if (ImGui::IsMouseDoubleClicked(0)) {
                for (int i = 0; i < 3; ++i) {
                    auto idx = static_cast<std::size_t>(i);
                    if (ImPlot::IsAxisHovered(ImAxis_X1 + i) && self._fitOnceX[idx] == 0) {
                        self.requestAxisFit(AxisKind::X, idx);
                    }
                    if (ImPlot::IsAxisHovered(ImAxis_Y1 + i) && self._fitOnceY[idx] == 0) {
                        self.requestAxisFit(AxisKind::Y, idx);
                    }
                }
            }
        }

        if (auto popup = Popup("AxisContextMenu", PopupOptions{.flags = PopupFlags::None})) {
            if (self._hoveredAxisForMenu) {
                const ImAxis      axis      = *self._hoveredAxisForMenu;
                const bool        isX       = isXAxis(axis);
                const std::size_t axisIndex = static_cast<std::size_t>(isX ? (axis - ImAxis_X1) : (axis - ImAxis_Y1));
                self.drawAxisSubmenuContent(isX ? AxisKind::X : AxisKind::Y, axisIndex);
            }
        }

        if (auto menu = ChoiceMenu(popupId, ChoiceMenuFlags::None)) {
            self.drawCommonContextMenuItems(mode);
        }
    }
};

} // namespace gr::od::charts

#endif // OPENDIGITIZER_CHARTS_CHART_HPP
