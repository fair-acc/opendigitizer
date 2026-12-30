#ifndef OPENDIGITIZER_UI_COMPONENTS_SLIDER_AND_SPINNER_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_SLIDER_AND_SPINNER_HPP_

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "StyledWidgets.hpp"
#include "SwipeGesture.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <string>
#include <type_traits>

namespace gr::od {

template<typename T>
requires std::is_arithmetic_v<T>
[[nodiscard]] T clampedTo(double number) {
    if constexpr (std::is_floating_point_v<T>) {
        return static_cast<T>(std::clamp(number, static_cast<double>(std::numeric_limits<T>::lowest()), static_cast<double>(std::numeric_limits<T>::max())));
    } else {
        if (std::isnan(number) || number <= static_cast<double>(std::numeric_limits<T>::lowest())) {
            return std::numeric_limits<T>::lowest();
        }
        if (number >= static_cast<double>(std::numeric_limits<T>::max())) {
            return std::numeric_limits<T>::max();
        }
        return static_cast<T>(number);
    }
}

template<ImGuiNumber T>
[[nodiscard]] T roundDoubleToMultipleOfNumber(double toRound, T number) {
    return clampedTo<T>(std::is_floating_point_v<T> ? std::round(toRound / static_cast<double>(number)) * static_cast<double>(number) : toRound);
}

[[nodiscard]] inline float calculateSpinnerWidth() { return 2.f * (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x); }

/// whether the - or + button changed the value
template<ImGuiNumber T>
bool drawSpinnerButtons(const char* label, T* value, T lower, T upper, T stepSize) {
    imw::ChangeStrId spinnerScope(label);
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    const ImVec2 buttonSize(ImGui::GetFrameHeight(), ImGui::GetFrameHeight());
    bool         changed = false;
    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
    if (button("-", buttonSize)) {
        *value  = std::clamp(roundDoubleToMultipleOfNumber(static_cast<double>(*value) - static_cast<double>(stepSize), stepSize), lower, upper);
        changed = true;
    }
    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
    if (button("+", buttonSize)) {
        *value  = std::clamp(roundDoubleToMultipleOfNumber(static_cast<double>(*value) + static_cast<double>(stepSize), stepSize), lower, upper);
        changed = true;
    }
    ImGui::PopItemFlag();
    return changed;
}

template<ImGuiNumber T>
[[nodiscard]] int decimalPlacesOfStep(T stepSize) {
    if constexpr (std::is_integral_v<T>) {
        return 0;
    } else {
        const double tolerance     = 4. * static_cast<double>(std::numeric_limits<T>::epsilon());
        double       scaledStep    = static_cast<double>(stepSize);
        int          decimalPlaces = 0;
        while (decimalPlaces < std::numeric_limits<T>::digits10 && std::abs(scaledStep - std::round(scaledStep)) > tolerance * std::abs(scaledStep)) {
            scaledStep *= 10.;
            ++decimalPlaces;
        }
        return decimalPlaces;
    }
}

/// the space for a slider's number label: `min`, `max` and `step` give the significant digits, `format` any truncation and the unit
template<ImGuiNumber T>
[[nodiscard]] float calculateNumberLabelWidthForRange(T min, T max, T stepSize, const char* format) {
    const char*       numberStart      = ImParseFormatFindStart(format);
    const char*       numberEnd        = ImParseFormatFindEnd(numberStart);
    const std::string fixedPointFormat = std::is_integral_v<T> ? std::string(format) : std::format("{}%.{}f{}", std::string_view(format, static_cast<std::size_t>(numberStart - format)), decimalPlacesOfStep(stepSize), numberEnd);
    const auto        textWidth        = [&fixedPointFormat](T number) {
        char text[64];
        ImGui::DataTypeFormatString(text, IM_COUNTOF(text), imguiDataType<T>(), &number, fixedPointFormat.c_str());
        return ImGui::CalcTextSize(text).x;
    };
    return std::min(std::max(textWidth(min), textWidth(max)), sliderNumberLabelMaxWidth());
}

template<ImGuiNumber T>
struct SliderAndSpinnerParameters {
    T           min;
    T           max;
    T           stepSize;
    const char* format      = nullptr;
    bool        showSpinner = true;
};

template<ImGuiNumber T>
SliderAction sliderAndSpinner(const char* label, T* value, const SliderAndSpinnerParameters<T>& parameters) {
    if (ImGui::GetCurrentWindow()->SkipItems) {
        return SliderAction::NotEdited;
    }
    const char* format = parameters.format != nullptr ? parameters.format : ImGui::DataTypeGetInfo(imguiDataType<T>())->PrintFmt;
    T           lower  = parameters.min;
    T           upper  = std::max(parameters.min, parameters.max);

    imw::Group group;
    ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - (parameters.showSpinner ? calculateSpinnerWidth() : 0.f));
    const SliderScalarParameters sliderParameters{
        .dataType         = imguiDataType<T>(),
        .data             = value,
        .min              = &lower,
        .max              = &upper,
        .format           = format,
        .numberLabelWidth = calculateNumberLabelWidthForRange(lower, upper, parameters.stepSize, format),
    };
    SliderAction action = sliderScalar(label, sliderParameters);
    if (action == SliderAction::DraggedSlider) {
        *value = std::clamp(roundDoubleToMultipleOfNumber(static_cast<double>(*value), parameters.stepSize), lower, upper);
    }
    if (parameters.showSpinner && drawSpinnerButtons(label, value, lower, upper, parameters.stepSize)) {
        action = SliderAction::SteppedWithSpinner;
    }
    return action;
}

inline void onScrollWheel(auto&& apply) {
    if (ImGui::IsItemHovered()) {
        if (float wheel = ImGui::GetIO().MouseWheel; wheel != 0.0f) {
            apply(wheel);
        }
    }
}

[[nodiscard]] inline double limitSpinnerIncrementForRange(double range) { return (range > 0.0 && range < 1e10) ? range * 0.01 : 0.1; }

namespace detail {
inline constexpr const char* kMinimumSpinnerId = "min";
inline constexpr const char* kMaximumSpinnerId = "max";

[[nodiscard]] inline std::string decreaseLimitButtonLabel(std::string_view spinnerId) { return std::format("\u{f146}##{}_dec", spinnerId); }
[[nodiscard]] inline std::string increaseLimitButtonLabel(std::string_view spinnerId) { return std::format("\u{f0fe}##{}_inc", spinnerId); }
} // namespace detail

template<typename TAssign>
void drawLimitSpinner(const char* id, double value, double increment, TAssign&& assign) {
    const auto&       chartStyle = LookAndFeel::instance().chartStyle;
    const std::string decId      = detail::decreaseLimitButtonLabel(id);
    const std::string incId      = detail::increaseLimitButtonLabel(id);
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
    onScrollWheel([&](float wheel) {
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
    drawLimitSpinner(detail::kMinimumSpinnerId, minVal, increment, setMin);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    {
        imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
        ImGui::TextUnformatted("\uf061");
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    drawLimitSpinner(detail::kMaximumSpinnerId, maxVal, increment, setMax);
}

} // namespace gr::od

#endif // OPENDIGITIZER_UI_COMPONENTS_SLIDER_AND_SPINNER_HPP_
