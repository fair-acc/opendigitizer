#ifndef OPENDIGITIZER_UI_COMPONENTS_REMOVABLE_LABELS_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_REMOVABLE_LABELS_HPP_

#include <cstddef>
#include <optional>
#include <span>
#include <string>

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"

#include <imgui.h>
#include <imgui_internal.h>

namespace gr::od::components {

struct RemovableLabel {
    std::string text;
    ImColor     color;
};

namespace detail {
inline constexpr const char* kRemovableLabelButtonId = "##label"; // inside the ID scopes of the row and of the index of the label

[[nodiscard]] inline ImVec2 removableLabelSize(const RemovableLabel& label) {
    const ImVec2 padding  = ImGui::GetStyle().FramePadding;
    const ImVec2 textSize = ImGui::CalcTextSize(label.text.c_str());
    return ImVec2{textSize.x + textSize.y + 4.f * padding.x, textSize.y + 2.f * padding.y};
}

/// @returns whether the label was clicked, anywhere on it
[[nodiscard]] inline bool drawRemovableLabel(int labelId, const RemovableLabel& label) {
    constexpr const char* kCrossIcon = "\u{f057}";

    const ImVec2 size    = removableLabelSize(label);
    const ImVec2 min     = ImGui::GetCursorScreenPos();
    const ImVec2 max     = min + size;
    const ImVec2 padding = ImGui::GetStyle().FramePadding;

    bool isClicked = false;
    {
        imw::ChangeId idScope(labelId);
        isClicked = ImGui::InvisibleButton(kRemovableLabelButtonId, size);
    }
    if (!ImGui::IsItemVisible()) {
        return isClicked;
    }

    const float textHeight = ImGui::GetTextLineHeight();
    ImGui::RenderFrame(min, max, label.color, true, LookAndFeel::instance().widget.selectedLabelRoundingFraction * textHeight);
    ImGui::RenderText(min + ImVec2{2.f * padding.x, padding.y}, label.text.c_str(), nullptr, false);

    imw::Font    iconFont(ImGui::IsItemHovered() ? LookAndFeel::instance().fontIconsSolid : LookAndFeel::instance().fontIcons);
    const ImVec2 iconSize   = ImGui::CalcTextSize(kCrossIcon);
    const ImVec2 iconCenter = {max.x - padding.x - textHeight / 2.f, (min.y + max.y) / 2.f};
    ImGui::RenderText(iconCenter - iconSize / 2.f, kCrossIcon);
    return isClicked;
}
} // namespace detail

/// a row of labels with a cross, which continues on the next line where there is no more room
/// @returns the index of the clicked label, which the caller is expected to remove
[[nodiscard]] inline std::optional<std::size_t> drawRemovableLabels(const char* strId, std::span<const RemovableLabel> labels) {
    imw::ChangeStrId idScope(strId);
    const float      rightLimit = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;

    std::optional<std::size_t> clicked;
    for (std::size_t index = 0UZ; index < labels.size(); ++index) {
        if (index > 0UZ && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + detail::removableLabelSize(labels[index]).x <= rightLimit) {
            ImGui::SameLine();
        }
        if (detail::drawRemovableLabel(static_cast<int>(index), labels[index])) {
            clicked = index;
        }
    }
    return clicked;
}

} // namespace gr::od::components

#endif
