#ifndef OPENDIGITIZER_UI_COMPONENTS_APP_HEADER_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_APP_HEADER_HPP_

#include <array>
#include <optional>
#include <string>
#include <string_view>

#include <imgui.h>
#include <imgui_internal.h>

#include "../GraphSession.hpp"
#include "../StatusBarView.hpp"
#include "../ToolbarView.hpp"
#include "../common/AppState.hpp"
#include "../common/LookAndFeel.hpp"
#include "../common/ViewMode.hpp"
#include "../layout/SvgLayout.hpp"
#include "../utils/ShaderHelper.hpp"

#include "AutoHide.hpp"

namespace gr::od::components {

constexpr const char* kChartsPageIcon     = "\u{f201}";
constexpr const char* kFlowgraphPageIcon  = "\u{f542}";
constexpr const char* kDashboardsPageIcon = "\u{f802}";

struct ApplicationPageButton {
    const char*      icon;
    const char*      label;
    std::string_view tabWidget; // the widget id of the page's tab in app layouts
    const char*      tooltip;
    ViewMode         mode;
};

inline constexpr std::array kPageButtons{
    ApplicationPageButton{.icon = kChartsPageIcon, .label = "Charts", .tabWidget = "dashboardPageTab", .tooltip = "switch to chart view", .mode = ViewMode::INTERACTION},
    ApplicationPageButton{.icon = kFlowgraphPageIcon, .label = "Flowgraph", .tabWidget = "flowgraphPageTab", .tooltip = "click to edit flow-graph", .mode = ViewMode::FLOWGRAPH},
    ApplicationPageButton{.icon = kDashboardsPageIcon, .label = "Dashboards", .tabWidget = "openDashboardPageTab", .tooltip = "click to open/save new dashboards", .mode = ViewMode::OPEN_SAVE_DASHBOARD},
};

struct AppHeaderResult;

struct DeveloperMenuResult {
    std::optional<theme::Mode> themeMode        = std::nullopt;
    bool                       openThemes       = false;
    std::optional<WindowMode>  windowMode       = std::nullopt;
    std::optional<bool>        prototypeMode    = std::nullopt;
    std::optional<bool>        touchDiagnostics = std::nullopt;
    bool                       stop             = false;
};

struct AppHeader {
    /// all items of the header are submitted inside this ID scope
    static constexpr const char* kIdScope = "AppHeader";

    static constexpr const char* kMenuButtonLabel               = "\u{f0c9}##menu button"; // bars
    static constexpr const char* kPrototypeMenuButtonLabel      = "\u{f805}##menu button";
    static constexpr const char* kLogoLabel                     = "logo";
    static constexpr const char* kTitleLabel                    = "##title";
    static constexpr const char* kLocalClockLabel               = "##local clock";
    static constexpr const char* kUtcClockLabel                 = "##UTC clock";
    static constexpr const char* kDeveloperMenuButtonLabel      = "\u{f085}##developer menu button"; // gears
    static constexpr const char* kSwitchToDarkStyleButtonLabel  = "\u{f186}";                        // in the developer menu
    static constexpr const char* kSwitchToLightStyleButtonLabel = "\u{f185}";

    AutoHide menuAutoHide;
    AutoHide developerMenuAutoHide;

    ImVec2            logoSize{0.f, 0.f};
    shader::Texture2D imgFairLogo{shader::Texture2D::Options{.minFilter = GL_LINEAR, .magFilter = GL_LINEAR}};
    shader::Texture2D imgFairLogoDark{shader::Texture2D::Options{.minFilter = GL_LINEAR, .magFilter = GL_LINEAR}};
    struct MenuLogo {
        ImVec2            size{0.f, 0.f};
        shader::Texture2D texture{shader::Texture2D::Options{.minFilter = GL_LINEAR, .magFilter = GL_LINEAR}};
    };
    std::array<MenuLogo, 2UZ> menuLogos; // menu_logo.svg and menu_logo_dark.svg beside the page, by theme::Mode
    bool                      _menuLogosPending = false;

    void applyAutoHideOfResult(const AppHeaderResult& result);

    void loadAssets();
    void requestMenuLogos();
    void receiveMenuLogos();

    enum class ClockLines {
        LocalAndUtc,
        UtcOnly,
    };

    [[nodiscard]] float calculateLogoWidthPerHeight() const;
    void                drawLogo(const ImRect& region) const;

    [[nodiscard]] static ImVec2                  calculateMenuButtonPreferredSize();
    [[nodiscard]] static std::optional<ViewMode> drawMenuButtonAndMenu(const ImRect& region);
    [[nodiscard]] static ImVec2                  calculateTitlePreferredSize(std::string_view title);
    static void                                  drawTitle(std::string_view title, float minimumFontSize, const ImRect& region);
    [[nodiscard]] static ImVec2                  calculateClockTextPreferredSize(ClockLines lines);
    static void                                  drawClockText(ClockLines lines, const ImRect& region);
    [[nodiscard]] static ImVec2                  calculateDeveloperMenuButtonPreferredSize();
    [[nodiscard]] static DeveloperMenuResult     drawDeveloperMenuButtonAndMenu(const ImRect& region);

    /// may return nullptr if no custom logo has been provided
    [[nodiscard]] const MenuLogo* customMenuLogo() const;
};

struct AppHeaderResult {
    std::optional<ViewMode> pickedMode;
    DeveloperMenuResult     developerMenu;
    AutoHide                menuAutoHide;          // AppHeader::menuAutoHide for the next frame
    AutoHide                developerMenuAutoHide; // AppHeader::developerMenuAutoHide for the next frame
};

} // namespace gr::od::components

namespace gr::od {

struct AppLayoutContents {
    const components::AppHeader& header;
    ToolbarView&                 toolbar;
    StatusBarView&               statusBar;
    GraphSession*                session; // may be nullptr
    std::string_view             title;
    bool                         editable;
    ViewMode                     shownMode;
    bool                         showToolbar;
    bool                         schedulerControls; // should we include play/stop/pause in the toolbar?
};

struct AppLayoutResult {
    components::AppHeaderResult header;
    /// the region of the screen where the flowgraph/opendashboardpage/dashboardpage should be drawn
    ImRect pageRegion;
};

/// assets/layouts/App.svg
[[nodiscard]] const layout::SvgLayout& defaultAppLayout();
[[nodiscard]] const layout::SvgLayout& appLayoutOfTheme();

[[nodiscard]] AppLayoutResult drawAppLayout(const layout::SvgLayout& appLayout, const AppLayoutContents& contents);

} // namespace gr::od

#endif
