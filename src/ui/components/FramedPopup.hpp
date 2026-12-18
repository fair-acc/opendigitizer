#ifndef OPENDIGITIZER_UI_COMPONENTS_FRAMED_POPUP_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_FRAMED_POPUP_HPP_

#include <imgui.h>

#include <functional>

#include "../layout/SvgLayout.hpp"

#include <stdex/c_resource.hpp>

namespace gr::od {

[[nodiscard]] const layout::SvgLayout* popupFrameLayoutOfTheme();

[[nodiscard]] bool beginFramedPopup(const std::function<bool(ImGuiWindowFlags)>& beginPopup);
void               endFramedPopup();
void               endFramedMenu();

using FramedPopup = stdex::c_resource<bool, &beginFramedPopup, &endFramedPopup>;

} // namespace gr::od

#endif
