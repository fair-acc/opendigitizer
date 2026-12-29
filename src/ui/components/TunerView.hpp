#ifndef OPENDIGITIZER_UI_COMPONENTS_TUNERVIEW_HPP
#define OPENDIGITIZER_UI_COMPONENTS_TUNERVIEW_HPP

#include "../blocks/ToolbarBlock.hpp"
#include "../charts/BlockTypes.hpp"
#include "../charts/Chart.hpp"
#include "SliderAndSpinner.hpp"
#include "StyledWidgets.hpp"
#include "SwipeGesture.hpp"

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/Logger.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace gr::od::charts {

struct TunerView : gr::Block<TunerView, gr::Drawable<gr::UICategory::Content, "ImGui">> {
    using Description = gr::Doc<"Tunes a receiver through a scalar centre-frequency setting in Hz using a configurable band, step and channel offset.">;

    template<typename T, gr::meta::fixed_string description = "", typename... Arguments>
    using A = gr::Annotated<T, description, Arguments...>;

    struct Band {
        double minHz;
        double maxHz;
        double stepHz;

        bool               operator==(const Band&) const = default;
        [[nodiscard]] bool valid() const { return minHz > 0.0 && minHz < maxHz && std::isfinite(maxHz) && stepHz > 0.0 && std::isfinite(stepHz); }
    };

    static constexpr SignalKind  kSupportedSignals = SignalKind::None;
    static constexpr const char* kStepDownIcon     = "\u{f053}";
    static constexpr const char* kStepUpIcon       = "\u{f054}";

    A<std::string, "chart name", gr::Visible>                                                                                  chart_name;
    A<std::vector<std::string>, "data sinks">                                                                                  data_sinks = {};
    A<std::string, "tuner", gr::Visible, gr::Doc<"'block:setting' receiving station_frequency minus channel_frequency in Hz">> tuner;
    A<std::string, "station targets", gr::Doc<"optional 'block:setting' targets receiving station_frequency in Hz">>           station_targets;
    A<double, "station frequency", gr::Unit<"Hz">, gr::Visible, gr::Doc<"requested station frequency, 0 until tuned">>         station_frequency = 0.0;
    A<double, "channel frequency", gr::Unit<"Hz">, gr::Doc<"signed offset from the receiver centre to the station">>           channel_frequency = 0.0;
    A<double, "band min", gr::Unit<"Hz">, gr::Visible, gr::Doc<"low end of the band dial">>                                    band_min          = 87.5e6;
    A<double, "band max", gr::Unit<"Hz">, gr::Visible, gr::Doc<"high end of the band dial">>                                   band_max          = 108e6;
    A<double, "tuning step", gr::Unit<"Hz">, gr::Doc<"step of the tuning buttons and the band dial">>                          tuning_step       = 100'000.0;

    GR_MAKE_REFLECTABLE(TunerView, chart_name, data_sinks, tuner, station_targets, station_frequency, channel_frequency, band_min, band_max, tuning_step);

    double              _sentCentre  = std::numeric_limits<double>::quiet_NaN();
    double              _sentStation = std::numeric_limits<double>::quiet_NaN();
    std::optional<Band> _bandEdit;

    gr::work::Result work(std::size_t = std::numeric_limits<std::size_t>::max(), gr::device::DeviceContext& = gr::device::hostBackend()) noexcept { return {0UZ, 0UZ, gr::work::Status::OK}; }

    void settingsChanged(const gr::property_map& oldSettings, const gr::property_map& newSettings) {
        const auto restore = [&oldSettings](std::string_view key, double& field) { field = oldSettings.value_or<double>(key, field); };
        if (!std::isfinite(station_frequency.value) || !std::isfinite(channel_frequency.value)) {
            restore("station_frequency", station_frequency.value);
            restore("channel_frequency", channel_frequency.value);
        }
        if (!band().valid()) {
            gr::log::warning("[TunerView] Rejected band {} to {} Hz with step {} Hz. The limits must be positive and increasing and the step must be positive.", band_min.value, band_max.value, tuning_step.value);
            restore("band_min", band_min.value);
            restore("band_max", band_max.value);
            restore("tuning_step", tuning_step.value);
        }
        if (station_frequency.value > 0.0) {
            if (newSettings.contains("channel_frequency") && !newSettings.contains("station_frequency")) {
                station_frequency.value += channel_frequency.value - oldSettings.value_or<double>("channel_frequency", channel_frequency.value);
            }
            station_frequency.value = std::clamp(station_frequency.value, band_min.value, band_max.value);
        }
        if (newSettings.contains("tuner")) {
            _sentCentre = std::numeric_limits<double>::quiet_NaN();
        }
        if (newSettings.contains("station_targets")) {
            _sentStation = std::numeric_limits<double>::quiet_NaN();
        }
    }

    gr::work::Status draw(const gr::property_map& config = {}) {
        const auto frame = prepareChartFrame(this->settings(), config);
        sendFrequencies();

        imw::Child    panel("##tuner", frame.size, false, ImGuiWindowFlags_NoScrollbar);
        const float   left = ImGui::GetCursorScreenPos().x;
        imw::Disabled locked(frame.mode == ChartMode::Layout);
        {
            const auto&       look = LookAndFeel::instance();
            imw::FontWithSize fontScope(look.fontBigger(), look.relativeFontSize(look.fontBigger()));
            imw::StyleVar     padding(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, std::max(ImGui::GetStyle().FramePadding.y, (touchSize() - ImGui::GetFontSize()) * .5f)));
            const float       spacing = ImGui::GetStyle().ItemSpacing.x;
            const int         digits  = readoutDigits();
            const float       width   = ImGui::CalcTextSize(std::format("{:.{}f}", band_max.value / 1e6, digits).c_str()).x + 2.f * ImGui::GetStyle().FramePadding.x;
            const float       row     = 2.f * (stepButtonSize().x + spacing) + width + spacing + ImGui::CalcTextSize("MHz").x;
            ImGui::SetCursorScreenPos(ImVec2(left + std::max(0.f, .5f * (ImGui::GetContentRegionAvail().x - row)), ImGui::GetCursorScreenPos().y));
            stepButton(kStepDownIcon, -1.0);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(width);
            drawReadout(digits);
            ImGui::SameLine();
            stepButton(kStepUpIcon, 1.0);
        }
        drawDial();
        if (auto popup = Popup("##band", PopupOptions{.flags = PopupFlags::None})) {
            drawBandLimits();
        } else {
            _bandEdit.reset();
        }
        return gr::work::Status::OK;
    }

    [[nodiscard]] double snapped(double frequency) const {
        const double step = tuning_step.value;
        const double low  = band_min.value;
        return std::clamp(step > 0.0 ? low + std::round((frequency - low) / step) * step : frequency, low, std::max(low, band_max.value));
    }

    [[nodiscard]] Band band() const { return {band_min.value, band_max.value, tuning_step.value}; }

    [[nodiscard]] static float touchSize() { return gAppState.compact ? LookAndFeel::instance().chartStyle.tunerTouchSize : 0.f; }

    [[nodiscard]] static int megahertzDigits(double frequency) {
        int digits = 1;
        for (double scaled = frequency / 1e5; digits < 6 && std::abs(scaled - std::round(scaled)) > 1e-6; scaled *= 10.0) {
            ++digits;
        }
        return digits;
    }

    [[nodiscard]] int readoutDigits() const { return std::max({megahertzDigits(tuning_step.value), megahertzDigits(station_frequency.value), megahertzDigits(band_min.value), megahertzDigits(band_max.value)}); }

    [[nodiscard]] static std::pair<double, int> tickSpacing(double span, float width) {
        const double wanted = span * static_cast<double>(LookAndFeel::instance().chartStyle.tunerLabelSpacing / std::max(1.f, width));
        const double decade = std::pow(10.0, std::floor(std::log10(std::max(wanted, 1.0))));
        for (const int mantissa : {1, 2, 5}) {
            if (mantissa * decade >= wanted) {
                return {mantissa * decade, mantissa == 2 ? 4 : 5};
            }
        }
        return {10.0 * decade, 5};
    }

    [[nodiscard]] static ImVec2 stepButtonSize() {
        imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
        return ImMax(imw::calcButtonSize("\uf146"), ImVec2(touchSize(), touchSize()));
    }

    void stepButton(const char* icon, double steps) {
        ImFont*           icons  = LookAndFeel::instance().fontIconsSolid;
        const ImVec2      size   = stepButtonSize();
        const float       offset = .5f * (ImGui::GetFrameHeight() - size.y);
        imw::Group        centred;
        imw::FontWithSize iconScope(icons, icons && !gAppState.compact ? icons->LegacySize : 0.f);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + offset);
        ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, ImGui::GetIO().MouseSource != ImGuiMouseSource_TouchScreen);
        if (glyphButton(icon, size)) {
            tune(station_frequency.value + steps * tuning_step.value);
        }
        ImGui::PopItemFlag();
    }

    void drawReadout(int digits) {
        double typedMHz = station_frequency.value / 1e6;
        {
            imw::StyleNamedColor background(ImGuiCol_FrameBg, IM_COL32_BLACK_TRANS);
            ImGui::InputDouble("##typed", &typedMHz, 0.0, 0.0, std::format("%.{}f", digits).c_str());
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                tune(typedMHz * 1e6);
            }
        }
        if (!(ImGui::GetItemFlags() & ImGuiItemFlags_Disabled)) {
            setItemTooltip("Enter a frequency in MHz");
        }
        ImGui::SameLine();
        ImGui::TextDisabled("MHz");
    }

    void drawBandLimits() {
        const auto& look    = LookAndFeel::instance();
        const Band  current = band();
        Band        edit    = _bandEdit.value_or(current);
        {
            imw::Group limits;
            drawLimitSpinners(false, edit.minHz / 1e6, edit.maxHz / 1e6, [&](double value) { edit.minHz = value * 1e6; }, [&](double value) { edit.maxHz = value * 1e6; });
            ImGui::SameLine();
            ImGui::TextUnformatted("MHz");
            {
                imw::Font iconFont(look.fontIconsSolid);
                if (glyphButton("\uf146##stepDec")) {
                    edit.stepHz *= .5;
                }
            }
            ImGui::SameLine(0.f, look.chartStyle.menuSpinnerSpacing);
            ImGui::SetNextItemWidth(look.chartStyle.menuAxisLimitDragWidth);
            double stepKHz = edit.stepHz / 1e3;
            if (ImGui::DragScalar("##step", ImGuiDataType_Double, &stepKHz, static_cast<float>(.01 * current.stepHz / 1e3), nullptr, nullptr, "%.4g")) {
                edit.stepHz = stepKHz * 1e3;
            }
            suppressSwipeGestureWhileItemActive();
            ImGui::SameLine(0.f, look.chartStyle.menuSpinnerSpacing);
            {
                imw::Font iconFont(look.fontIconsSolid);
                if (glyphButton("\uf0fe##stepInc")) {
                    edit.stepHz *= 2.;
                }
            }
            ImGui::SameLine();
            ImGui::TextUnformatted("kHz step");
        }
        if (edit == current || !ImGui::TestKeyOwner(ImGuiKey_MouseLeft, ImGuiKeyOwner_Any)) {
            _bandEdit.reset();
            return;
        }
        const bool valid = edit.valid();
        if (ImGui::IsItemActive() || !valid) {
            _bandEdit = edit;
            if (!valid) {
                ImGui::TextColored(look.palette().status.warning, "Use 0 < min < max and a positive step.");
            }
            return;
        }
        _bandEdit.reset();
        band_min.value    = edit.minHz;
        band_max.value    = edit.maxHz;
        tuning_step.value = edit.stepHz;
        setAndStage(this->settings(), {{"band_min", edit.minHz}, {"band_max", edit.maxHz}, {"tuning_step", edit.stepHz}});
        if (const double station = station_frequency.value; station > 0.0 && (station < edit.minHz || station > edit.maxHz)) {
            tune(station);
        }
    }

    void tune(double frequency) {
        if (!std::isfinite(frequency)) {
            return;
        }
        station_frequency.value = std::clamp(frequency, band_min.value, std::max(band_min.value, band_max.value));
        setAndStage(this->settings(), {{"station_frequency", station_frequency.value}});
    }

    void sendFrequencies() {
        const double centre = station_frequency.value - channel_frequency.value;
        if (station_frequency.value <= 0.0 || !std::isfinite(centre) || !this->msgOut.isConnected()) {
            return;
        }
        if (centre != _sentCentre) {
            toolbar::sendToTargets(this->msgOut, tuner.value, centre);
            _sentCentre = centre;
        }
        if (station_frequency.value != _sentStation) {
            toolbar::sendToTargets(this->msgOut, station_targets.value, station_frequency.value);
            _sentStation = station_frequency.value;
        }
    }

    void drawDial() {
        const auto&       look      = LookAndFeel::instance();
        ImFont*           labelFont = gAppState.compact ? look.fontSmall() : look.fontTiny();
        imw::FontWithSize fontScope(labelFont, look.relativeFontSize(labelFont));
        const ImU32       tickColour     = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        const ImU32       needleColour   = ImGui::GetColorU32(ImGuiCol_CheckMark);
        ImDrawList*       drawList       = ImGui::GetWindowDrawList();
        const float       line           = ImGui::GetTextLineHeight();
        const float       gap            = ImGui::GetStyle().ItemInnerSpacing.y;
        const float       pointer        = look.chartStyle.tunerNeedleRadius;
        const ImVec2      top            = ImGui::GetCursorScreenPos();
        const float       width          = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const float       height         = std::clamp(ImGui::GetContentRegionAvail().y - gap - line, line, look.chartStyle.tunerDialMaxLines * line);
        const float       axisY          = top.y + height;
        const double      low            = band_min.value;
        const double      high           = band_max.value;
        const auto        labelOf        = [](double frequency) { return std::format("{:g}", frequency / 1e6); };
        const auto        halfLabelWidth = [&](double frequency) { return .5f * ImGui::CalcTextSize(labelOf(frequency).c_str()).x; };
        const float       left           = top.x + std::max(pointer, halfLabelWidth(low));
        const float       right          = std::max(left + 1.f, top.x + width - std::max(pointer, halfLabelWidth(high)));
        const auto        xOf            = [left, right, low, high](double frequency) { return left + static_cast<float>((frequency - low) / (high - low)) * (right - left); };

        const bool   released = ImGui::InvisibleButton("##dial", ImVec2(width, height + gap + line), ImGuiButtonFlags_PressedOnClickReleaseAnywhere);
        const bool   hovered  = ImGui::IsItemHovered();
        const bool   active   = ImGui::IsItemActive();
        const float  wheel    = ImGui::GetIO().MouseWheel;
        const double pointed  = snapped(low + static_cast<double>((ImGui::GetIO().MousePos.x - left) / (right - left)) * (high - low));
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            ImGui::OpenPopup("##band");
        } else if (released) {
            tune(pointed);
        } else if (hovered && wheel != 0.f) {
            tune(station_frequency.value + (wheel > 0.f ? tuning_step.value : -tuning_step.value));
        }

        drawList->AddLine(ImVec2(left, axisY), ImVec2(right, axisY), tickColour);
        const auto tick = [&](double frequency, bool labelled) {
            const float x = xOf(frequency);
            drawList->AddLine(ImVec2(x, axisY), ImVec2(x, axisY - (labelled ? 1.f : .5f) * look.chartStyle.tunerMajorTick * height), tickColour);
            if (labelled) {
                const std::string value      = labelOf(frequency);
                const float       labelWidth = ImGui::CalcTextSize(value.c_str()).x;
                drawList->AddText(ImVec2(std::clamp(x - .5f * labelWidth, top.x, top.x + std::max(0.f, width - labelWidth)), axisY + gap), ImGui::GetColorU32(ImGuiCol_Text), value.c_str());
            }
        };
        const auto [labelStep, divisions] = tickSpacing(high - low, right - left);
        const double tickStep             = labelStep / divisions;
        for (auto index = static_cast<std::int64_t>(std::ceil(low / tickStep)); index <= static_cast<std::int64_t>(std::floor(high / tickStep)); ++index) {
            tick(static_cast<double>(index) * tickStep, index % divisions == 0);
        }
        const auto clearOf = [&](double edge, double major) { return major < low || major > high || std::abs(xOf(edge) - xOf(major)) >= halfLabelWidth(edge) + halfLabelWidth(major) + line; };
        tick(low, clearOf(low, std::ceil(low / labelStep) * labelStep));
        tick(high, clearOf(high, std::floor(high / labelStep) * labelStep));

        if (hovered && !active) {
            const float x = xOf(pointed);
            drawList->AddLine(ImVec2(x, top.y), ImVec2(x, axisY), tickColour);
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        const float needle = xOf(active ? pointed : station_frequency.value);
        drawList->AddTriangleFilled(ImVec2(needle - pointer, top.y), ImVec2(needle + pointer, top.y), ImVec2(needle, top.y + pointer), needleColour);
        drawList->AddLine(ImVec2(needle, top.y + pointer), ImVec2(needle, axisY), needleColour, look.chartStyle.tunerNeedleWidth);
        if (hovered || active) {
            const bool  touch = ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen || look.touchscreenIsPrimaryPointer();
            const char* hint  = touch ? "\ntap or drag to tune\nlong press for the band" : "\nclick, drag or scroll to tune\nright-click for the band";
            setTooltip("%.*f MHz%s", readoutDigits(), pointed / 1e6, active ? "" : hint);
        }
    }
};

} // namespace gr::od::charts

#endif // OPENDIGITIZER_UI_COMPONENTS_TUNERVIEW_HPP
