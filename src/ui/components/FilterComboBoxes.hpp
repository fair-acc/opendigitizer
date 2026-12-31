#ifndef OPENDIGITIZER_UI_COMPONENTS_FILTER_COMBO_BOXES_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_FILTER_COMBO_BOXES_HPP_

#include <algorithm>
#include <concepts>
#include <optional>
#include <span>
#include <string>

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "StyledWidgets.hpp"

namespace gr::od {

inline auto colorComboBoxExpectedWidth(const char* label) {
    const auto padding  = GImGui->Style.FramePadding.x;
    ImVec2     textSize = ImGui::CalcTextSize(label, nullptr, true);

    auto comboWidth = LookAndFeel::instance().filterComboTextWidthScale * textSize.x + textSize.y + 3 * padding;
    return comboWidth;
}

/// a combo box of any number of selected options, in `color` while there are any
/// @returns the clicked option, whether or not it is selected already
[[nodiscard]] std::optional<std::string> drawColorCombo(const char* id, const char* label, ImColor color, std::span<const std::string> options, std::predicate<const std::string&> auto isSelected) {
    std::optional<std::string> clicked;

    ImGui::SetNextItemWidth(colorComboBoxExpectedWidth(label));

    if (std::ranges::none_of(options, isSelected)) {
        color = ImGuiCol_FrameBg;
    }

    imw::StyleColor frameBg(ImGuiCol_FrameBg, color);
    imw::StyleColor frameBgHovered(ImGuiCol_FrameBgHovered, color);
    imw::StyleColor frameBgActive(ImGuiCol_FrameBgActive, color);
    imw::StyleColor button(ImGuiCol_Button, color);
    imw::StyleColor buttonHovered(ImGuiCol_ButtonHovered, color);
    imw::StyleColor buttonActive(ImGuiCol_ButtonActive, color);

    if (auto combo = ComboBox(id, label, 0)) {
        for (const std::string& option : options) {
            imw::StyleColor itemBg(ImGuiCol_Header, color);
            if (selectable(option.c_str(), isSelected(option))) {
                clicked = option;
            }
        }
    }

    return clicked;
}

} // namespace gr::od

#endif
