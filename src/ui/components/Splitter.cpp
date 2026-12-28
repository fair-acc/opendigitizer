#include "Splitter.hpp"

#include "StyledWidgets.hpp"

namespace gr::od::components {

float splitter(SplitterState& state, ImVec2 space, bool vertical, float size, float defaultRatio, bool reset) {
    imw::PushCursorPosition _;

    float startRatio = state.startRatio;

    state.move(defaultRatio, !reset);
    if (state.isHidden() || reset) { // a closing pane has no handle to drag
        return state.ratio;
    }

    float s = vertical ? space.x : space.y;
    auto  w = s * state.ratio;
    if (vertical) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + s - w - size / 2.f);
    } else {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + s - w - size / 2.f);
    }

    {
        const ImVec2 handleSize = vertical ? ImVec2{size, space.y} : ImVec2{space.x, size};
        imw::Child   child("##c", handleSize, 0, 0);
        button("##sep", handleSize);

        const auto cursor = vertical ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS;
        if (ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(cursor);
        }

        if (ImGui::IsItemActive()) {
            ImGui::SetMouseCursor(cursor);
            const auto delta = ImGui::GetMouseDragDelta();
            state.ratio      = startRatio - (vertical ? delta.x : delta.y) / s;
        } else {
            state.startRatio = state.ratio;
        }
    }

    return state.ratio;
}

} // namespace gr::od::components
