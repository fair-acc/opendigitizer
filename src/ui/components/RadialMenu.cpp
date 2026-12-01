#include "RadialMenu.hpp"

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "StyledWidgets.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <cassert>
#include <cfloat>
#include <cmath>
#include <numbers>
#include <optional>
#include <vector>

namespace gr::od {
namespace {

constexpr const char* kMissingIconIcon   = "\u{f128}"; // question
constexpr const char* kLeaveSubmenuIcon  = "\u{f08b}"; // arrow-right-from-bracket
constexpr const char* kLeaveSubmenuLabel = "Back";
constexpr float       kFirstItemAngle    = -.5f * std::numbers::pi_v<float>; // straight above the center

/// How a level of the menu, which is the menu itself or one of its submenus, is drawn in this frame
struct RadialMenuLevelAppearance {
    float scale; // of the distance of the items from the center, and of their size
    float alpha;
    bool  isInteractive; // whether its items can be hovered and clicked
};

struct RadialMenuLevel {
    ImVec2                                   center;
    float                                    ringRadius; // from the center to the center of an item, before scaling
    std::size_t                              itemCount;  // number of items drawn in the previous frame. zero indicates that the menu just opened
    std::optional<RadialMenuLevelAppearance> appearance; // nothing while the level is not drawn and its items are only counted
    std::size_t                              drawnItemCount = 0UZ;
};

/// A circle drawn for an item or for the button that leaves a submenu
struct DrawnCircleButton {
    bool                     isClicked;
    ChoiceMenuIconParameters iconParameters;
    float                    maxIconWidth; // that the default icon is shrunk to
};

/// An action or a toggle between its begin and end function
struct RadialItemInProgress {
    DrawnCircleButton button;
    const char*       icon;      // of its look
    bool*             isChecked; // nullptr for an action
};

/// The radial menu whose items are being drawn in this frame
struct RadialMenuInProgress {
    ImGuiStorage*                       callerStorage;
    ImGuiID                             popupId;
    ImVec2                              openPosition;
    float                               alpha;  // of the whole menu while it fades in
    std::vector<RadialMenuLevel>        levels; // the menu, then each open submenu whose items are being drawn, from the outermost to the innermost
    std::size_t                         deepestOpenSubmenuDepth = 0UZ;
    bool                                isMouseOverMenu         = false; // over the square around a level that is drawn
    bool                                isAnyItemHovered        = false;
    std::optional<RadialItemInProgress> item                    = std::nullopt;
};

[[nodiscard]] std::optional<RadialMenuInProgress>& radialMenuInProgress() {
    static std::optional<RadialMenuInProgress> menu;
    return menu;
}

[[nodiscard]] RadialMenuInProgress& currentRadialMenu() {
    assert(radialMenuInProgress().has_value() && "items must be drawn between beginRadialMenu() and endRadialMenu()");
    return *radialMenuInProgress();
}

/// An ID in the ID space of the popup, so it is the same from the window that draws the menu and from inside the menu.
/// `depth` is 0 for the menu, 1 for the submenu opened from it, 2 for the submenu opened from that submenu, and so on
[[nodiscard]] ImGuiID radialMenuStateId(ImGuiID popupId, const char* name, std::size_t depth = 0UZ) {
    imw::OverrideId  popupScope(popupId);
    imw::ChangeStrId nameScope(name);
    return ImGui::GetID(static_cast<int>(depth));
}

[[nodiscard]] ImGuiID itemCountKey(ImGuiID popupId, std::size_t depth) { return radialMenuStateId(popupId, "itemCount", depth); }
[[nodiscard]] ImGuiID fadeInProgressKey(ImGuiID popupId) { return radialMenuStateId(popupId, "fadeInProgress"); }
[[nodiscard]] ImGuiID openSubmenuKey(ImGuiID popupId, std::size_t depth) { return radialMenuStateId(popupId, "openSubmenu", depth); }
[[nodiscard]] ImGuiID shownDepthKey(ImGuiID popupId) { return radialMenuStateId(popupId, "shownDepth"); }
[[nodiscard]] ImGuiID transitionFromDepthKey(ImGuiID popupId) { return radialMenuStateId(popupId, "transitionFromDepth"); }
[[nodiscard]] ImGuiID transitionSecondsKey(ImGuiID popupId) { return radialMenuStateId(popupId, "transitionSeconds"); }

/// The ID of the item of the submenu that is open at `depth`, or 0 if no submenu is open there
[[nodiscard]] ImGuiID openSubmenuId(const ImGuiStorage& storage, ImGuiID popupId, std::size_t depth) { return static_cast<ImGuiID>(storage.GetInt(openSubmenuKey(popupId, depth), 0)); }

/// Closes the submenu that is open at `depth`, and the submenus that are open inside of it
void closeSubmenusFrom(ImGuiStorage& storage, ImGuiID popupId, std::size_t depth) {
    for (; openSubmenuId(storage, popupId, depth) != 0U; ++depth) {
        storage.SetInt(openSubmenuKey(popupId, depth), 0);
    }
}

void openSubmenu(ImGuiStorage& storage, ImGuiID popupId, std::size_t depth, ImGuiID submenuId) {
    closeSubmenusFrom(storage, popupId, depth);
    storage.SetInt(openSubmenuKey(popupId, depth), static_cast<int>(submenuId));
    storage.SetInt(itemCountKey(popupId, depth), 0);
}

/// The change from the level at `fromDepth` to the level at `toDepth`, which is one deeper when a submenu is entered, and
/// one shallower when it is left. While entering, the level that is left shrinks into its center, and then the submenu
/// fades in. While leaving, the submenu fades out, and then the level it was opened from grows out of its center.
/// `fromDepth == toDepth` once the change has finished
struct RadialMenuTransition {
    std::size_t fromDepth;
    std::size_t toDepth;
    float       elapsedSeconds;
};

[[nodiscard]] RadialMenuTransition currentTransition(const ImGuiStorage& storage, ImGuiID popupId) {
    return RadialMenuTransition{
        .fromDepth      = static_cast<std::size_t>(storage.GetInt(transitionFromDepthKey(popupId), 0)),
        .toDepth        = static_cast<std::size_t>(storage.GetInt(shownDepthKey(popupId), 0)),
        .elapsedSeconds = storage.GetFloat(transitionSecondsKey(popupId), 0.f),
    };
}

void storeTransition(ImGuiStorage& storage, ImGuiID popupId, const RadialMenuTransition& transition) {
    storage.SetInt(transitionFromDepthKey(popupId), static_cast<int>(transition.fromDepth));
    storage.SetInt(shownDepthKey(popupId), static_cast<int>(transition.toDepth));
    storage.SetFloat(transitionSecondsKey(popupId), transition.elapsedSeconds);
}

void startTransition(ImGuiStorage& storage, ImGuiID popupId, std::size_t fromDepth, std::size_t toDepth) { storeTransition(storage, popupId, RadialMenuTransition{.fromDepth = fromDepth, .toDepth = toDepth, .elapsedSeconds = 0.f}); }

[[nodiscard]] bool isEnteringSubmenu(const RadialMenuTransition& transition) { return transition.toDepth > transition.fromDepth; }

[[nodiscard]] float disappearSeconds(const RadialMenuTransition& transition) {
    const LookAndFeel& lookAndFeel = LookAndFeel::instance();
    return isEnteringSubmenu(transition) ? lookAndFeel.radialMenuScaleSeconds : lookAndFeel.radialMenuFadeSeconds;
}

[[nodiscard]] float appearSeconds(const RadialMenuTransition& transition) {
    const LookAndFeel& lookAndFeel = LookAndFeel::instance();
    return isEnteringSubmenu(transition) ? lookAndFeel.radialMenuFadeSeconds : lookAndFeel.radialMenuScaleSeconds;
}

[[nodiscard]] bool isFinished(const RadialMenuTransition& transition) { return transition.fromDepth == transition.toDepth || transition.elapsedSeconds >= disappearSeconds(transition) + appearSeconds(transition); }

/// How the level at `depth` is drawn during `transition`. Only the level that is shown once the transition has finished
/// is interactive, and only then
[[nodiscard]] std::optional<RadialMenuLevelAppearance> levelAppearance(const RadialMenuTransition& transition, std::size_t depth) {
    if (isFinished(transition)) {
        if (depth != transition.toDepth) {
            return std::nullopt;
        }
        return RadialMenuLevelAppearance{.scale = 1.f, .alpha = 1.f, .isInteractive = true};
    }
    const bool  isEntering = isEnteringSubmenu(transition);
    const float disappear  = disappearSeconds(transition);
    if (depth == transition.fromDepth && transition.elapsedSeconds < disappear) {
        const float remaining = 1.f - transition.elapsedSeconds / disappear;
        return RadialMenuLevelAppearance{.scale = isEntering ? remaining : 1.f, .alpha = isEntering ? 1.f : remaining, .isInteractive = false};
    }
    if (depth == transition.toDepth && transition.elapsedSeconds >= disappear) {
        const float progress = std::min(1.f, (transition.elapsedSeconds - disappear) / appearSeconds(transition));
        return RadialMenuLevelAppearance{.scale = isEntering ? 1.f : progress, .alpha = isEntering ? progress : 1.f, .isInteractive = false};
    }
    return std::nullopt;
}

/// Lets the transition progress by the time of this frame. A transition into or out of a submenu that was not drawn in
/// this frame, for example because the items changed, is finished at the deepest submenu that was drawn
void advanceTransition(ImGuiStorage& storage, ImGuiID popupId, std::size_t deepestOpenSubmenuDepth) {
    closeSubmenusFrom(storage, popupId, deepestOpenSubmenuDepth + 1UZ);
    RadialMenuTransition transition = currentTransition(storage, popupId);
    if (transition.fromDepth > deepestOpenSubmenuDepth || transition.toDepth > deepestOpenSubmenuDepth) {
        const std::size_t depth = std::min(transition.toDepth, deepestOpenSubmenuDepth);
        storeTransition(storage, popupId, RadialMenuTransition{.fromDepth = depth, .toDepth = depth, .elapsedSeconds = 0.f});
        return;
    }
    if (isFinished(transition)) {
        return;
    }
    transition.elapsedSeconds += ImGui::GetIO().DeltaTime;
    if (isFinished(transition)) {
        transition.fromDepth = transition.toDepth;
        closeSubmenusFrom(storage, popupId, transition.toDepth + 1UZ); // the submenu that was left
    }
    storeTransition(storage, popupId, transition);
}

[[nodiscard]] float itemRadius() { return .5f * ImGui::GetFrameHeight() * LookAndFeel::instance().radialMenuItemDiameterFrameHeightRatio; }

[[nodiscard]] float hoveredItemRadius() { return itemRadius() * LookAndFeel::instance().radialMenuHoveredScale; }

[[nodiscard]] float minRingRadius() { return 2.f * itemRadius() * LookAndFeel::instance().radialMenuRingMinRadiusItemDiameterRatio; }

/// Half the shortest distance between the centers of two items at which they do not overlap while both are hovered
[[nodiscard]] float halfDistanceBetweenHoveredItems() { return hoveredItemRadius() + .5f * ImGui::GetStyle().ItemSpacing.x; }

/// The smallest radius of a ring of `itemCount` items at which neighbouring items do not overlap while both are hovered.
/// The ring of a submenu also leaves room for the button in its center that leaves the submenu
[[nodiscard]] float ringRadius(std::size_t itemCount, std::size_t depth) {
    const float minRadius = depth == 0UZ ? minRingRadius() : std::max(minRingRadius(), 2.f * halfDistanceBetweenHoveredItems());
    if (itemCount < 2UZ) {
        return minRadius;
    }
    // the centers of neighbouring items are 2 * radius * sin(pi / itemCount) apart
    return std::max(minRadius, halfDistanceBetweenHoveredItems() / std::sin(std::numbers::pi_v<float> / static_cast<float>(itemCount)));
}

/// Half the side length of the square around the center of a level that contains its items, at any size
[[nodiscard]] float levelExtent(float ringRadius) { return ringRadius + hoveredItemRadius(); }

[[nodiscard]] ImVec2 itemCenter(const RadialMenuLevel& level, std::size_t index) {
    const float angle = kFirstItemAngle + 2.f * std::numbers::pi_v<float> * static_cast<float>(index) / static_cast<float>(level.itemCount);
    return level.center + ImVec2{std::cos(angle), std::sin(angle)} * (level.ringRadius * level.appearance->scale);
}

[[nodiscard]] bool isMouseInRect(const ImRect& rect) { return ImGui::IsMouseHoveringRect(rect.Min, rect.Max, false); }

/// The position the popup that is opened at the level of the next ImGui::BeginPopup() call was opened at. ImGui has no
/// public API for it outside of the popup
[[nodiscard]] ImVec2 nextPopupOpenPosition() {
    const ImGuiContext& context = *ImGui::GetCurrentContext();
    return context.OpenPopupStack[context.BeginPopupStack.Size].OpenPopupPos;
}

/// `position` moved as little as possible so that a square with half the side length `extent` around it is inside of the
/// main viewport. On an axis along which the viewport is smaller than the square, it is moved so the square starts at
/// the start of the viewport
[[nodiscard]] ImVec2 clampedIntoViewport(ImVec2 position, float extent) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2         min      = viewport->Pos + ImVec2{extent, extent};
    const ImVec2         max      = viewport->Pos + viewport->Size - ImVec2{extent, extent};
    return ImVec2{std::max(min.x, std::min(position.x, max.x)), std::max(min.y, std::min(position.y, max.y))};
}

/// Begins drawing the items of the level at `depth`, around the position the menu was opened at, as far from it as the
/// viewport allows
void pushLevel(RadialMenuInProgress& menu, std::size_t depth) {
    const auto            itemCount = static_cast<std::size_t>(menu.callerStorage->GetInt(itemCountKey(menu.popupId, depth), 0));
    const float           radius    = ringRadius(itemCount, depth);
    const float           extent    = levelExtent(radius);
    const RadialMenuLevel level{
        .center     = clampedIntoViewport(menu.openPosition, extent),
        .ringRadius = radius,
        .itemCount  = itemCount,
        .appearance = levelAppearance(currentTransition(*menu.callerStorage, menu.popupId), depth),
    };
    if (level.appearance.has_value()) {
        menu.isMouseOverMenu = menu.isMouseOverMenu || isMouseInRect(ImRect(level.center - ImVec2{extent, extent}, level.center + ImVec2{extent, extent}));
    }
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, menu.alpha * (level.appearance.has_value() ? level.appearance->alpha : 0.f));
    menu.levels.push_back(level);
}

void popLevel(RadialMenuInProgress& menu, std::size_t depth) {
    menu.callerStorage->SetInt(itemCountKey(menu.popupId, depth), static_cast<int>(menu.levels.back().drawnItemCount));
    menu.levels.pop_back();
    ImGui::PopStyleVar(); // ImGuiStyleVar_Alpha
}

/// Draws a circle in `circleColor` around `center`, which grows while it is hovered. While the level is interactive it
/// is also a button that shows `label` as a tooltip
/// @returns the drawn circle, with where to draw its icon in `iconColor`, or nothing if it is too small to be drawn
std::optional<DrawnCircleButton> drawCircleButton(RadialMenuInProgress& menu, const RadialMenuLevelAppearance& appearance, ImVec2 center, const char* label, ImVec4 circleColor, ImVec4 iconColor) {
    const LookAndFeel& lookAndFeel      = LookAndFeel::instance();
    ImGuiStorage&      storage          = *ImGui::GetStateStorage();
    const ImGuiID      hoverProgressKey = ImHashStr("##hoverProgress", 0, ImGui::GetID(label));
    const float        hoverProgress    = storage.GetFloat(hoverProgressKey, 0.f);
    const float        scale            = std::lerp(1.f, lookAndFeel.radialMenuHoveredScale, hoverProgress) * appearance.scale;
    const float        circleRadius     = itemRadius() * scale;
    if (circleRadius <= 0.f) {
        return std::nullopt;
    }

    bool isClicked = false;
    if (appearance.isInteractive) {
        ImGui::SetCursorScreenPos(center - ImVec2{circleRadius, circleRadius});
        isClicked             = ImGui::InvisibleButton(label, ImVec2{2.f * circleRadius, 2.f * circleRadius});
        const float hoverStep = ImGui::GetIO().DeltaTime / lookAndFeel.radialMenuHoverAnimationSeconds;
        storage.SetFloat(hoverProgressKey, ImGui::IsItemHovered() ? std::min(1.f, hoverProgress + hoverStep) : std::max(0.f, hoverProgress - hoverStep));
        if (const char* labelEnd = ImGui::FindRenderedTextEnd(label); labelEnd != label) {
            ImGui::SetItemTooltip("%.*s", static_cast<int>(labelEnd - label), label);
        }
        menu.isAnyItemHovered = menu.isAnyItemHovered || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    }
    ImGui::GetWindowDrawList()->AddCircleFilled(center, circleRadius, ImGui::GetColorU32(circleColor));

    const float  iconSize = ImGui::GetFontSize() * scale;
    const ImVec2 halfIconSize{.5f * iconSize, .5f * iconSize};
    return DrawnCircleButton{
        .isClicked      = isClicked,
        .iconParameters = ChoiceMenuIconParameters{.min = center - halfIconSize, .max = center + halfIconSize, .color = ImGui::GetColorU32(iconColor)},
        .maxIconWidth   = 2.f * circleRadius * lookAndFeel.radialMenuIconMaxWidthItemDiameterRatio,
    };
}

/// ImGui rounds font sizes to whole pixels and asserts that the rounded size is positive. The icon of an item reaches
/// smaller sizes while its ring shrinks into or grows out of its center
[[nodiscard]] bool isDrawableFontSize(float size) { return ImGui::GetRoundedFontSize(size) > 0.f; }

/// Draws `icon` from the icon font at the height of the icon parameters of `button`, or narrower if it is wider than
/// the circle allows. Draws nothing while the icon is smaller than half a pixel
void drawIconText(const DrawnCircleButton& button, const char* icon) {
    ImFont* const iconFont         = LookAndFeel::instance().fontIconsSolid;
    const ImVec2  center           = (button.iconParameters.min + button.iconParameters.max) * .5f;
    const float   unscaledIconSize = button.iconParameters.max.y - button.iconParameters.min.y;
    if (!isDrawableFontSize(unscaledIconSize)) {
        return;
    }
    const float unscaledIconWidth = iconFont->CalcTextSizeA(unscaledIconSize, FLT_MAX, 0.f, icon).x;
    const float iconSize          = unscaledIconWidth > button.maxIconWidth ? unscaledIconSize * button.maxIconWidth / unscaledIconWidth : unscaledIconSize;
    if (!isDrawableFontSize(iconSize)) {
        return;
    }
    const ImVec2 iconMin = center - iconFont->CalcTextSizeA(iconSize, FLT_MAX, 0.f, icon) * .5f;
    ImGui::GetWindowDrawList()->AddText(iconFont, iconSize, ImVec2{std::floor(iconMin.x), std::floor(iconMin.y)}, button.iconParameters.color, icon);
}

[[nodiscard]] const char* iconOrMissingIcon(const char* icon) { return icon != nullptr ? icon : kMissingIconIcon; }

/// The menu has no background, so a translucent circle would show what is behind the menu through it
[[nodiscard]] ImVec4 opaqueCircleColor(const std::optional<ImVec4>& color) {
    ImVec4 circleColor = color.value_or(ImGui::GetStyleColorVec4(ImGuiCol_Button));
    circleColor.w      = 1.f;
    return circleColor;
}

/// Draws the circle of the next item of the innermost level, with the colours of the circle and of its icon swapped while
/// `isHighlighted`, like a checked toggle. Only counts the item while the level has no layout for it or is not drawn
/// @returns the drawn circle, or nothing if the item was only counted
std::optional<DrawnCircleButton> drawItem(RadialMenuInProgress& menu, const char* label, const RadialMenuItemLook& look, bool isHighlighted) {
    RadialMenuLevel&  level = menu.levels.back();
    const std::size_t index = level.drawnItemCount++;
    if (index >= level.itemCount || !level.appearance.has_value()) {
        return std::nullopt;
    }
    const ImVec4 circleColor = opaqueCircleColor(look.color);
    const ImVec4 iconColor   = LookAndFeel::instance().radialMenuIconColor;
    const ImVec2 center      = itemCenter(level, index);
    return isHighlighted ? drawCircleButton(menu, *level.appearance, center, label, iconColor, circleColor) : drawCircleButton(menu, *level.appearance, center, label, circleColor, iconColor);
}

bool beginItem(const char* label, const RadialMenuItemLook& look, bool* isChecked) {
    RadialMenuInProgress& menu = currentRadialMenu();
    assert(!menu.item.has_value() && "the previous item must be ended before the next one begins");
    const std::optional<DrawnCircleButton> button = drawItem(menu, label, look, isChecked != nullptr && *isChecked);
    if (!button.has_value()) {
        return false;
    }
    menu.item.emplace(RadialItemInProgress{.button = *button, .icon = look.icon, .isChecked = isChecked});
    return true;
}

[[nodiscard]] const RadialItemInProgress& currentItem() {
    const RadialMenuInProgress& menu = currentRadialMenu();
    assert(menu.item.has_value() && "the icon of an item must be drawn between its begin and end function");
    return *menu.item;
}

[[nodiscard]] RadialItemInProgress takeCurrentItem() {
    const RadialItemInProgress item = currentItem();
    currentRadialMenu().item.reset();
    return item;
}

} // namespace

bool beginRadialMenu(const char* popupID) {
    assert(!radialMenuInProgress().has_value() && "radial menus cannot be nested");
    const ImGuiID popupId          = ImGui::GetID(popupID);
    const bool    isCloseRequested = detail::takePopupCloseRequest(popupId);
    if (!ImGui::IsPopupOpen(popupID)) {
        return false;
    }
    ImGuiStorage* const callerStorage = ImGui::GetStateStorage();
    const ImVec2        openPosition  = nextPopupOpenPosition();

    // the window covers the viewport, so the menu can be drawn wherever it fits
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    const bool isOpen = [popupID] {
        imw::StyleVar      noPadding(ImGuiStyleVar_WindowPadding, ImVec2{0.f, 0.f});
        imw::StyleFloatVar noBorder(ImGuiStyleVar_PopupBorderSize, 0.f);
        return ImGui::BeginPopup(popupID, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav);
    }();
    if (!isOpen) {
        return false;
    }
    detail::resetFontScale();
    if (isCloseRequested) {
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsWindowAppearing()) {
        // the count of a previous opening may be wrong, so in the frame the menu opens in the items are only counted
        callerStorage->SetInt(itemCountKey(popupId, 0UZ), 0);
        closeSubmenusFrom(*callerStorage, popupId, 1UZ);
        startTransition(*callerStorage, popupId, 0UZ, 0UZ);
    }

    const bool    isCounting     = callerStorage->GetInt(itemCountKey(popupId, 0UZ), 0) == 0;
    const ImGuiID fadeKey        = fadeInProgressKey(popupId);
    const float   fadeInProgress = isCounting ? 0.f : std::min(1.f, callerStorage->GetFloat(fadeKey, 0.f) + ImGui::GetIO().DeltaTime / LookAndFeel::instance().radialMenuFadeSeconds);
    callerStorage->SetFloat(fadeKey, fadeInProgress);

    RadialMenuInProgress& menu = radialMenuInProgress().emplace(RadialMenuInProgress{
        .callerStorage = callerStorage,
        .popupId       = popupId,
        .openPosition  = openPosition,
        .alpha         = ImGui::GetStyle().Alpha * fadeInProgress,
        .levels        = {},
    });
    pushLevel(menu, 0UZ);
    return true;
}

void endRadialMenu() {
    RadialMenuInProgress& menu = currentRadialMenu();
    assert(menu.levels.size() == 1UZ && "every submenu must be ended before the menu");
    ImGuiStorage& storage             = *menu.callerStorage;
    const bool    isPopupOpenOverMenu = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    if (menu.levels.front().itemCount > 0UZ && !isPopupOpenOverMenu) {
        const bool isMouseClicked        = ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        const bool isClickedBetweenItems = isMouseClicked && ImGui::IsWindowHovered() && !menu.isAnyItemHovered;
        const bool isLeftByMouse         = !LookAndFeel::instance().touchscreenIsPrimaryPointer() && !menu.isMouseOverMenu;
        if (isClickedBetweenItems || isLeftByMouse) {
            ImGui::CloseCurrentPopup();
        }
    }
    popLevel(menu, 0UZ);
    advanceTransition(storage, menu.popupId, menu.deepestOpenSubmenuDepth);
    radialMenuInProgress().reset();
    ImGui::EndPopup();
    detail::resetFontScale();
}

bool beginRadialMenuAction(const char* label, const RadialMenuItemLook& look) { return beginItem(label, look, nullptr); }

bool endRadialMenuAction() {
    const bool isClicked = takeCurrentItem().button.isClicked;
    if (isClicked) {
        ImGui::CloseCurrentPopup();
    }
    return isClicked;
}

bool beginRadialMenuToggle(const char* label, bool* isChecked, const RadialMenuItemLook& look) { return beginItem(label, look, isChecked); }

bool endRadialMenuToggle() {
    const RadialItemInProgress item = takeCurrentItem();
    if (item.button.isClicked) {
        *item.isChecked = !*item.isChecked;
    }
    return item.button.isClicked;
}

ChoiceMenuIconParameters radialMenuIconParameters() { return currentItem().button.iconParameters; }

void drawDefaultRadialMenuIcon() {
    const RadialItemInProgress& item = currentItem();
    drawIconText(item.button, iconOrMissingIcon(item.icon));
}

bool radialMenuButton(const char* label, const RadialMenuItemLook& look) {
    const std::optional<DrawnCircleButton> button = drawItem(currentRadialMenu(), label, look, false);
    if (!button.has_value()) {
        return false;
    }
    drawIconText(*button, iconOrMissingIcon(look.icon));
    return button->isClicked;
}

bool beginRadialSubmenu(const char* label, const RadialMenuItemLook& look) {
    RadialMenuInProgress& menu      = currentRadialMenu();
    ImGuiStorage&         storage   = *menu.callerStorage;
    const std::size_t     depth     = menu.levels.size();
    const ImGuiID         submenuId = ImGui::GetID(label);
    if (radialMenuButton(label, look)) {
        openSubmenu(storage, menu.popupId, depth, submenuId);
        startTransition(storage, menu.popupId, depth - 1UZ, depth);
    }
    if (openSubmenuId(storage, menu.popupId, depth) != submenuId) {
        return false;
    }

    menu.deepestOpenSubmenuDepth = std::max(menu.deepestOpenSubmenuDepth, depth);
    pushLevel(menu, depth);
    const RadialMenuLevel& level = menu.levels.back();
    if (!level.appearance.has_value()) {
        return true;
    }
    if (const std::optional<DrawnCircleButton> leaveButton = drawCircleButton(menu, *level.appearance, level.center, kLeaveSubmenuLabel, opaqueCircleColor(std::nullopt), LookAndFeel::instance().radialMenuIconColor)) {
        drawIconText(*leaveButton, kLeaveSubmenuIcon);
        if (leaveButton->isClicked) {
            startTransition(storage, menu.popupId, depth, depth - 1UZ);
        }
    }
    return true;
}

void endRadialSubmenu() {
    RadialMenuInProgress& menu = currentRadialMenu();
    assert(menu.levels.size() > 1UZ && "endRadialSubmenu() must follow a beginRadialSubmenu() that returned true");
    popLevel(menu, menu.levels.size() - 1UZ);
}

bool isRadialMenuAnimating(const char* popupID) {
    if (!ImGui::IsPopupOpen(popupID)) {
        return false;
    }
    const ImGuiStorage&        storage    = *ImGui::GetStateStorage();
    const ImGuiID              popupId    = ImGui::GetID(popupID);
    const RadialMenuTransition transition = currentTransition(storage, popupId);
    // the menu itself fades in only once it has items. A submenu does not fade, so it counts as animating while it is empty.
    // Only radial menus open submenus, so a popup that is no radial menu is never animating
    const bool isEmptySubmenu = transition.toDepth > 0UZ && storage.GetInt(itemCountKey(popupId, transition.toDepth), 0) == 0;
    return storage.GetFloat(fadeInProgressKey(popupId), 1.f) < 1.f || !isFinished(transition) || isEmptySubmenu;
}

} // namespace gr::od
