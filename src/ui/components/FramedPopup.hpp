#ifndef OPENDIGITIZER_UI_COMPONENTS_FRAMED_POPUP_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_FRAMED_POPUP_HPP_

#include <imgui.h>

#include <functional>

#include "../layout/SvgLayout.hpp"

namespace gr::od {

[[nodiscard]] const layout::SvgLayout* popupFrameLayoutOfTheme();

[[nodiscard]] bool beginFramedPopup(const std::function<bool(ImGuiWindowFlags)>& beginPopup);
void               endFramedPopup(void (*endPopup)() = &ImGui::EndPopup);

} // namespace gr::od

#endif
