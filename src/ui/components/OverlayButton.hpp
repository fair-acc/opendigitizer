#ifndef OPENDIGITIZER_UI_COMPONENTS_OVERLAY_BUTTON_HPP
#define OPENDIGITIZER_UI_COMPONENTS_OVERLAY_BUTTON_HPP

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"

#include <string_view>

namespace gr::od::components {

struct OverlayButtonState {
    bool hovered = false;
    bool held    = false;
    bool clicked = false;
};

/// This enables the size of an item to be accessed from tests, which is useful for making sure layouts behave correctly at different sizes
inline bool markItemRectForTesting(const char* label, const ImRect& rect) {
    ImGuiContext& g  = *ImGui::GetCurrentContext(); // IMGUI_TEST_ENGINE_ITEM_INFO macro uses this variable
    const ImGuiID id = ImGui::GetID(label);
    if (!ImGui::ItemAdd(rect, id, nullptr, ImGuiItemFlags_NoNav)) {
        return false;
    }
    IMGUI_TEST_ENGINE_ITEM_INFO(id, label, g.LastItemData.StatusFlags);
    return true;
}

/// a button that does not affect layout: unlike ImGui::InvisibleButton, it can sit outside a node or on top of a node's content without changing the node's size.
/// It only behaves, it does not draw; unlike ImGui::ButtonBehavior, it declares a clipping area test engine info for addressability in tests.
inline OverlayButtonState overlayButtonBehavior(const char* strId, const ImRect& rect) {
    OverlayButtonState state;
    if (markItemRectForTesting(strId, rect)) {
        state.clicked = ImGui::ButtonBehavior(rect, ImGui::GetID(strId), &state.hovered, &state.held);
    }
    return state;
}

/// relative to `nodeTopRight`: for drawing and for outline locations
inline ImRect nodeMenuButtonRect(ImVec2 nodeTopRight) {
    const float  sideLength = ImGui::GetTextLineHeight();
    const float  inset      = LookAndFeel::instance().flowgraph.menuButtonInset * sideLength;
    const ImVec2 topRight{nodeTopRight.x - inset, nodeTopRight.y + inset};
    return ImRect{ImVec2{topRight.x - sideLength, topRight.y}, ImVec2{topRight.x, topRight.y + sideLength}};
}

inline OverlayButtonState drawMenuButton(const char* strId, const ImRect& rect) {
    using namespace std::string_view_literals;
    static constexpr auto kVerticalEllipsisIcon = "\u{f142}"sv;

    const OverlayButtonState state = overlayButtonBehavior(strId, rect);

    const float fontSize = rect.GetHeight() * 0.6F;
    ImFont*     font     = LookAndFeel::instance().fontIconsSolid;

    const Palette& palette  = LookAndFeel::instance().palette();
    auto*          drawList = ImGui::GetWindowDrawList();
    if (state.hovered || state.held) {
        const ImVec4 backgroundColor = state.held ? palette.flowgraph.nodeMenuButtonActive : palette.flowgraph.nodeMenuButtonHovered;
        drawList->AddRectFilled(rect.Min, rect.Max, ImGui::GetColorU32(backgroundColor), LookAndFeel::instance().flowgraph.menuButtonRounding);
    }
    const ImVec4 iconColor = palette.header.mainWindowButtonIcon.value_or(ImGui::GetStyleColorVec4(ImGuiCol_Text));
    drawList->AddText(font, fontSize, rect.GetCenter() - imw::calcGlyphBounds(font, fontSize, kVerticalEllipsisIcon).GetCenter(), ImGui::GetColorU32(iconColor), kVerticalEllipsisIcon.data(), kVerticalEllipsisIcon.data() + kVerticalEllipsisIcon.size());
    return state;
}
} // namespace gr::od::components

#endif
