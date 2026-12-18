#ifndef OPENDIGITIZER_UI_COMPONENTS_TOUCHSCROLL_HPP
#define OPENDIGITIZER_UI_COMPONENTS_TOUCHSCROLL_HPP

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <optional>

#include <imgui.h>
#include <imgui_internal.h>

#include "../common/TouchHandler.hpp"

namespace gr::od::components {

struct OneFingerScroll {
    ImGuiID window = 0;
    ImVec2  pressedAt;
    float   scrollYAtPress = 0.f;
    bool    dragging       = false;
    bool    declined       = false; // moved sideways first: a slider's drag, not a scroll
};

inline std::optional<OneFingerScroll> gOneFingerScroll;

/// scrolls the current window vertically while one finger drags it up or down, so a list is scrolled without its scrollbar
inline void scrollCurrentWindowWithOneFinger() {
    using Touch          = TouchHandler<>;
    ImGuiWindow* window  = ImGui::GetCurrentWindow();
    const auto   pressed = std::ranges::find(Touch::fingerPressed, true);
    if (Touch::nFingers != 1UZ || pressed == Touch::fingerPressed.end()) {
        gOneFingerScroll.reset();
        return;
    }
    const ImVec2 finger = Touch::fingerPos[static_cast<std::size_t>(std::distance(Touch::fingerPressed.begin(), pressed))];
    if (!gOneFingerScroll) {
        if (window->InnerRect.Contains(finger)) {
            gOneFingerScroll = OneFingerScroll{.window = window->ID, .pressedAt = finger, .scrollYAtPress = window->Scroll.y};
        }
        return;
    }
    OneFingerScroll& scroll = *gOneFingerScroll;
    if (scroll.window != window->ID || scroll.declined) {
        return;
    }
    if (!scroll.dragging) {
        const ImVec2 moved = finger - scroll.pressedAt;
        if (std::hypot(moved.x, moved.y) <= ImGui::GetIO().MouseDragThreshold) {
            return;
        }
        if (std::abs(moved.x) >= std::abs(moved.y)) {
            scroll.declined = true;
            return;
        }
        scroll.dragging          = true;
        Touch::gestureDragActive = true;
        ImGui::ClearActiveID(); // the release below must not click the item under the finger
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    }
    ImGui::SetScrollY(window, std::clamp(scroll.scrollYAtPress - (finger.y - scroll.pressedAt.y), 0.f, window->ScrollMax.y));
}

} // namespace gr::od::components

#endif // OPENDIGITIZER_UI_COMPONENTS_TOUCHSCROLL_HPP
