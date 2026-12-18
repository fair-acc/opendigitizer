#ifndef OPENDIGITIZER_UI_COMPONENTS_AUTOHIDE_HPP
#define OPENDIGITIZER_UI_COMPONENTS_AUTOHIDE_HPP

#include "../common/FramePacer.hpp"
#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>

namespace gr::od::components {

/// controls that slide out of sight once the pointer has stayed away from them for LookAndFeel::autoHideDelaySeconds and
/// slide back when it comes within autoHideRevealDistance of where they belong (a tap there on touch screens)
struct AutoHide {
    float awaySeconds        = 0.f;
    float hidden             = 0.f;   // 0: in place, 1: out of sight
    bool  stillPointerIsAway = false; // a pointer near the controls holds them only while it moves, or a mouse hovers an item

    float advance(bool engaged, float dt) noexcept {
        const auto& look   = LookAndFeel::instance();
        awaySeconds        = engaged ? 0.f : awaySeconds + dt;
        const float target = awaySeconds >= look.autoHideDelaySeconds ? 1.f : 0.f;
        const float step   = dt / std::max(look.autoHideSlideSeconds, 1e-3f);
        hidden             = target > hidden ? std::min(target, hidden + step) : std::max(target, hidden - step);
        return hidden;
    }

    /// `home`: the screen rectangle of the controls in place (empty: not drawn, unchanged); `held`: in place regardless of the pointer
    float update(const ImRect& home, bool held = false) {
        if (home.GetWidth() <= 0.f || home.GetHeight() <= 0.f) {
            return hidden;
        }
        ImRect zone = home;
        zone.Expand(LookAndFeel::instance().autoHideRevealDistance);
        const ImGuiIO& io               = ImGui::GetIO();
        const bool     pointerActive    = !stillPointerIsAway || io.MouseDelta.x != 0.f || io.MouseDelta.y != 0.f || ImGui::IsAnyMouseDown() || (io.MouseSource == ImGuiMouseSource_Mouse && ImGui::IsAnyItemHovered());
        const float    result           = advance(held || (pointerActive && zone.Contains(io.MousePos)), io.DeltaTime);
        const bool     countdownOrSlide = hidden < 1.f && (hidden > 0.f || awaySeconds > 0.f);
        if (countdownOrSlide) {
            globalFramePacer().requestFrame();
        }
        return result;
    }
};

/// Call @param draw with offset specified by @param hiddenAmount
/// Styles and disables hidden items
template<typename DrawFunction>
requires std::invocable<DrawFunction>
auto drawSlidOutOfSight(float hiddenAmount, DrawFunction&& draw) {
    const float        homeY    = ImGui::GetCursorScreenPos().y;
    ImDrawList*        drawList = ImGui::GetWindowDrawList();
    const int          first    = drawList->VtxBuffer.Size;
    const float        shift    = hiddenAmount * std::max(0.f, ImGui::GetCurrentWindow()->ClipRect.Max.y - homeY);
    imw::StyleFloatVar opaque(ImGuiStyleVar_DisabledAlpha, 1.f);
    imw::Disabled      inert(hiddenAmount >= 1.f);
    auto               result = std::forward<DrawFunction>(draw)();
    for (int i = first; i < drawList->VtxBuffer.Size; ++i) {
        drawList->VtxBuffer[i].pos.y += shift;
    }
    return result;
}

} // namespace gr::od::components

#endif // OPENDIGITIZER_UI_COMPONENTS_AUTOHIDE_HPP
