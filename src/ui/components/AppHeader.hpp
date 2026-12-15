#ifndef OPENDIGITIZER_UI_COMPONENTS_APP_HEADER_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_APP_HEADER_HPP_

#include <array>
#include <functional>
#include <string_view>

#include <imgui.h>
#include <imgui_internal.h>

#include "../common/AppState.hpp"
#include "../common/LookAndFeel.hpp"
#include "../common/ViewMode.hpp"
#include "../utils/ShaderHelper.hpp"

#include "AutoHide.hpp"

namespace gr::od::components {

struct AppHeader {
    /// all items of the header are submitted inside this ID scope
    static constexpr const char* kIdScope = "AppHeader";

    static constexpr const char* kMenuButtonLabel          = "\u{f0c9}##menu button"; // bars
    static constexpr const char* kPrototypeMenuButtonLabel = "\u{f805}##menu button";
    static constexpr const char* kLogoLabel                = "logo";
    static constexpr const char* kTitleLabel               = "##title";
    static constexpr const char* kLocalClockLabel          = "##local clock";
    static constexpr const char* kUtcClockLabel            = "##UTC clock";
    static constexpr const char* kDeveloperMenuButtonLabel = "\u{f085}##developer menu button"; // gears

    std::function<void()>            requestApplicationStop;
    std::function<void(ViewMode)>    requestApplicationSwitchMode;
    std::function<void(theme::Mode)> requestApplicationSwitchThemeMode;
    std::function<void()>            requestOpenThemes;

    bool     editable = true; // false: the dashboard is locked, without menu and developer button
    AutoHide menuAutoHide;
    AutoHide devMenuAutoHide;

    ImVec2            logoSize{0.f, 0.f};
    shader::Texture2D imgFairLogo{shader::Texture2D::Options{.minFilter = GL_LINEAR, .magFilter = GL_LINEAR}};
    shader::Texture2D imgFairLogoDark{shader::Texture2D::Options{.minFilter = GL_LINEAR, .magFilter = GL_LINEAR}};
    struct MenuLogo {
        ImVec2            size{0.f, 0.f};
        shader::Texture2D texture{shader::Texture2D::Options{.minFilter = GL_LINEAR, .magFilter = GL_LINEAR}};
    };
    std::array<MenuLogo, 2UZ> menuLogos; // menu_logo.svg and menu_logo_dark.svg beside the page, by theme::Mode
    bool                      _menuLogosPending = false;

    void loadAssets();
    void requestMenuLogos();
    void receiveMenuLogos();

    void draw(std::string_view title, ImFont* titleFont, theme::Mode style);
};

} // namespace gr::od::components

#endif
