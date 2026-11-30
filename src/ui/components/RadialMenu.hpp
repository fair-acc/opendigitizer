#ifndef OPENDIGITIZER_UI_COMPONENTS_RADIAL_MENU_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_RADIAL_MENU_HPP_

#include "ChoiceMenu.hpp"

#include <stdex/c_resource.hpp>

#include <imgui.h>

namespace gr::od {

/*
 * The contents of this file are generally not meant to be used directly.
 * Instead, ChoiceMenu can dispatch to this correctly if SupportsRadialMenu is
 * specified.
 */

using RadialMenuItemLook = ChoiceMenuItemLook;

/// End it with endRadialMenu() when it returns true
/// @returns whether the items of the menu should be drawn
bool beginRadialMenu(const char* popupID);
void endRadialMenu();
using RadialMenu = stdex::c_resource<bool, &beginRadialMenu, &endRadialMenu>;

/// Begins an item that closes the menu when it is clicked. Between
/// beginRadialMenuAction() and endRadialMenuAction() draw its icon, either
/// with drawDefaultRadialMenuIcon() or inside of radialMenuIconParameters()
///
/// End it with endRadialMenuAction() when it returns true @returns whether the
/// item should be drawn
bool beginRadialMenuAction(const char* label, const RadialMenuItemLook& look = {});
/// @returns whether it was clicked
bool endRadialMenuAction();

/// Begins an item that flips `*isChecked` when it is clicked, and keeps the
/// menu open. Between beginRadialMenuToggle() and endRadialMenuToggle() draw
/// its icon, either with drawDefaultRadialMenuIcon() or inside of
/// radialMenuIconParameters()
///
/// End it with endRadialMenuToggle() when it returns true
/// @returns whether the item should be drawn
bool beginRadialMenuToggle(const char* label, bool* isChecked, const RadialMenuItemLook& look = {});
/// @returns whether `*isChecked` was flipped
bool endRadialMenuToggle();

/// Where and in which colour to draw a custom icon of the item that is begun.
/// It is centered on the circle of the item, and grows with it while the item
/// is hovered
[[nodiscard]] ChoiceMenuIconParameters radialMenuIconParameters();

/// Draws the icon of the look of the item that is begun from the icon font, or
/// a question mark if the look has none
void drawDefaultRadialMenuIcon();

/// An item with the icon of `look` that keeps the menu open when it is
/// clicked, for example to open another popup over the menu
/// @returns whether it was clicked
bool radialMenuButton(const char* label, const RadialMenuItemLook& look);

/// End it with endRadialSubmenu() when it returns true
/// @returns whether the items of the submenu should be drawn
bool beginRadialSubmenu(const char* label, const RadialMenuItemLook& look);
void endRadialSubmenu();
using RadialSubmenu = stdex::c_resource<bool, &beginRadialSubmenu, &endRadialSubmenu>;

/// Whether the radial menu that beginRadialMenu(popupID) draws from the
/// current window is open and has not faded in yet, or is changing between a
/// submenu and the ring it was opened from. A menu or submenu without items
/// is considered to always be animating
[[nodiscard]] bool isRadialMenuAnimating(const char* popupID);

} // namespace gr::od

#endif
