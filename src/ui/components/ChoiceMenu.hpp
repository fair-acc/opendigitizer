#ifndef OPENDIGITIZER_UI_COMPONENTS_CHOICE_MENU_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_CHOICE_MENU_HPP_

#include <stdex/c_resource.hpp>

#include <imgui.h>

#include <cstdint>
#include <optional>
#include <utility>

namespace gr::od {

struct ChoiceMenuItemLook {
    const char*           icon  = nullptr;
    std::optional<ImVec4> color = std::nullopt; // ImGuiCol_Button by default
};

enum class ChoiceMenuFlags : std::uint32_t {
    None = 0,
    /// darken the background outside of the choice menu if true (only applies for sheet popups ATM)
    WantsExclusiveFocus = 1 << 0,
    /// This should be specified if the menu is only going to have actions, toggles and choice submenus,
    /// it enables radial menu in the event that that is the global popup style. By default a popup
    /// assumes that it doesn't work as a radial menu and just automatically picks based on whether a
    /// touchscreen is in use
    SupportsRadialMenu = 1 << 1,
};
[[nodiscard]] constexpr ChoiceMenuFlags operator|(ChoiceMenuFlags lhs, ChoiceMenuFlags rhs) { return static_cast<ChoiceMenuFlags>(std::to_underlying(lhs) | std::to_underlying(rhs)); }
[[nodiscard]] constexpr bool            hasFlag(ChoiceMenuFlags flags, ChoiceMenuFlags flag) { return (std::to_underlying(flags) & std::to_underlying(flag)) != 0; }

/// A choice menu is a generic version of a context menu. On desktop it appears as a normal context menu
/// popup, and when using a touchscreen it appears as a sheet popup. It also supports using radial menus
/// for some subsets of the choice menu. closePopup(popupID) closes it in any of these styles.
/// @returns whether the contents of the menu should be drawn
bool beginChoiceMenu(const char* popupID, ChoiceMenuFlags flags = ChoiceMenuFlags::WantsExclusiveFocus);
void endChoiceMenu();
using ChoiceMenu = stdex::c_resource<bool, &beginChoiceMenu, &endChoiceMenu>;

struct ChoiceMenuIconParameters {
    ImVec2 min;
    ImVec2 max;
    ImU32  color;
};

/// Should be paired with endChoiceMenuAction() after returning true
/// @returns true if the choice button should be drawn, false otherwise
bool beginChoiceMenuAction(const char* label, const ChoiceMenuItemLook& look = {});
/// @returns true if it was clicked
bool endChoiceMenuAction();

/// Should be paired with endChoiceMenuToggle() after returning true
/// @returns true if the choice button should be drawn, false otherwise
bool beginChoiceMenuToggle(const char* label, bool* isChecked, const ChoiceMenuItemLook& look = {});
/// @returns true if it wrote to isChecked
bool endChoiceMenuToggle();

/// While within begin/end calls for a choice menu action or toggle item, this function can be used
/// to query where to draw the icon for that button.
[[nodiscard]] ChoiceMenuIconParameters choiceMenuIconParameters();

/// Draw the icon specified by ChoiceMenuItemLook parameter. This only makes sense to call while
/// within the begin/end pair of a choice menu toggle or a choice menu action
void drawDefaultChoiceMenuIcon();

/// @returns icon that should be passed to ChoiceMenuItemLook::icon to indicate whether a given menu item is selected
const char* choiceMenuSelectableIcon(bool isSelected);

/// @returns true if it was clicked
inline bool choiceMenuAction(const char* label, const ChoiceMenuItemLook& look = {}) {
    if (!beginChoiceMenuAction(label, look)) {
        return false;
    }
    drawDefaultChoiceMenuIcon();
    return endChoiceMenuAction();
}

/// @returns true if it wrote to isChecked
inline bool choiceMenuToggle(const char* label, bool* isChecked, const ChoiceMenuItemLook& look = {}) {
    if (!beginChoiceMenuToggle(label, isChecked, look)) {
        return false;
    }
    drawDefaultChoiceMenuIcon();
    return endChoiceMenuToggle();
}

/// Open a submenu which is just a nested version of beginChoiceMenu(). This
/// must be used instead of nesting calls to beginChoiceMenu()
///
/// @returns whether the choices of the submenu should be drawn
bool beginChoiceSubmenu(const char* label, const ChoiceMenuItemLook& look, ChoiceMenuFlags flags);
void endChoiceSubmenu();
using ChoiceSubmenu = stdex::c_resource<bool, &beginChoiceSubmenu, &endChoiceSubmenu>;
void choiceMenuSeparator();

namespace detail {
/// Whether the menu is doing some open/close animation, useful for testing
[[nodiscard]] bool isChoiceMenuAnimating(const char* popupID);
} // namespace detail

} // namespace gr::od

#endif
