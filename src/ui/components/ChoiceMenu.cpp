#include "ChoiceMenu.hpp"

#include "RadialMenu.hpp"
#include "SheetPopup.hpp"
#include "StyledWidgets.hpp"

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"

#include <imgui_internal.h>

#include <cassert>
#include <cfloat>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace gr::od {
namespace {

enum class ChoiceMenuKind { Desktop, Sheet, Radial };

/// Data stored between beginChoiceMenu(Toggle|Action) and endChoiceMenu(Toggle|Action)
struct NonRadialChoiceInProgress {
    std::string        label;
    ChoiceMenuItemLook look;
    bool*              isChecked; // nullptr for an action
    ImVec2             rowStart;
    ImDrawList*        drawList;
    bool               hasIcon = false; // whether choiceMenuIconParameters() was called
};

/// Every frame the items will Begin and push this to a stack and then pop it when it Ends
struct ChoiceMenuFrameState {
    ChoiceMenuKind kind;
    // in Sheet mode we put a gap this big instead of ImGui::Separator, it looks better
    // (this has to be stored because it's derived from a style var that we push to/override during the sheet drawing)
    float                                    sheetSeparatorHeight  = 0.f;
    std::optional<NonRadialChoiceInProgress> nonRadialChoice       = std::nullopt;
    bool                                     isSubmenuOfRadialMenu = false; // a submenu of a radial menu, opened as its own menu over it
};

[[nodiscard]] std::vector<ChoiceMenuFrameState>& choiceMenusInProgress() {
    static std::vector<ChoiceMenuFrameState> menus;
    return menus;
}

[[nodiscard]] ChoiceMenuFrameState& innermostChoiceMenu() {
    assert(!choiceMenusInProgress().empty() && "choices must be drawn between beginChoiceMenu() and endChoiceMenu()");
    return choiceMenusInProgress().back();
}

[[nodiscard]] ChoiceMenuKind choiceMenuKind(ChoiceMenuFlags flags) {
    const LookAndFeel& lookAndFeel = LookAndFeel::instance();
    if (lookAndFeel.choiceMenuStyle == ChoiceMenuStyle::Radial && hasFlag(flags, ChoiceMenuFlags::SupportsRadialMenu)) {
        return ChoiceMenuKind::Radial;
    }
    return lookAndFeel.usesSheetPopups() ? ChoiceMenuKind::Sheet : ChoiceMenuKind::Desktop;
}

bool beginNonRadialMenu(const char* popupID, ChoiceMenuFlags flags, ChoiceMenuFrameState& menu) {
    const PopupFlags popupFlags = hasFlag(flags, ChoiceMenuFlags::WantsExclusiveFocus) ? PopupFlags::WantsExclusiveFocus : PopupFlags::None;
    if (!beginPopup(popupID, PopupOptions{.flags = popupFlags})) {
        return false;
    }
    if (menu.kind == ChoiceMenuKind::Sheet) {
        menu.sheetSeparatorHeight = ImGui::GetStyle().ItemSpacing.y;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2{ImGui::GetStyle().ItemSpacing.x, 0.f});
        ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2{0.f, .5f}); // vertically centred labels
    }
    return true;
}

[[nodiscard]] ImVec4 lookTextColor(const ChoiceMenuItemLook& look) { //
    return look.color.value_or(ImGui::GetStyleColorVec4(ImGuiCol_Text));
}

[[nodiscard]] float nonRadialChoiceRowHeight(ChoiceMenuKind kind) { //
    return kind == ChoiceMenuKind::Sheet ? sheetRowHeight() : ImGui::GetFontSize();
}

[[nodiscard]] float nonRadialIconSize() { return ImGui::GetFontSize(); }

[[nodiscard]] ImDrawListSplitter& nonRadialIconSplitter() {
    static ImDrawListSplitter splitter;
    return splitter;
}

constexpr int kNonRadialChoiceChannel = 0;
constexpr int kNonRadialIconChannel   = 1;

bool beginNonRadialChoice(ChoiceMenuFrameState& menu, const char* label, bool* isChecked, const ChoiceMenuItemLook& look) {
    assert(!menu.nonRadialChoice.has_value() && "the previous choice must be ended before the next one begins");
    ImDrawList* const drawList = ImGui::GetWindowDrawList();
    menu.nonRadialChoice.emplace(NonRadialChoiceInProgress{
        .label     = label,
        .look      = look,
        .isChecked = isChecked,
        .rowStart  = ImGui::GetCursorScreenPos(),
        .drawList  = drawList,
    });
    // this draw list splitter is necessary because the icon is drawn first, so the highlight for a hovered action/toggle
    // would draw above it if it were on the same layer
    nonRadialIconSplitter().Split(drawList, 2);
    nonRadialIconSplitter().SetCurrentChannel(drawList, kNonRadialIconChannel);
    return true;
}

[[nodiscard]] NonRadialChoiceInProgress& currentNonRadialChoice(ChoiceMenuFrameState& menu) {
    assert(menu.nonRadialChoice.has_value() && "the icon of a choice must be drawn between its begin and end function");
    return *menu.nonRadialChoice;
}

[[nodiscard]] ChoiceMenuIconParameters nonRadialIconParametersForRow(ChoiceMenuKind kind, ImVec2 rowStart, const ChoiceMenuItemLook& look) {
    const float  iconSize = nonRadialIconSize();
    const ImVec2 min      = rowStart + ImVec2{0.f, .5f * (nonRadialChoiceRowHeight(kind) - iconSize)};
    return ChoiceMenuIconParameters{.min = min, .max = min + ImVec2{iconSize, iconSize}, .color = ImGui::GetColorU32(lookTextColor(look))};
}

ChoiceMenuIconParameters nonRadialIconParameters(ChoiceMenuFrameState& menu) {
    NonRadialChoiceInProgress& choice = currentNonRadialChoice(menu);
    choice.hasIcon                    = true;
    return nonRadialIconParametersForRow(menu.kind, choice.rowStart, choice.look);
}

[[nodiscard]] float nonRadialLabelIndent() { return nonRadialIconSize() + ImGui::GetStyle().ItemSpacing.x; }

void drawNonRadialIconGlyph(ImDrawList& drawList, const ChoiceMenuIconParameters& parameters, const char* icon) {
    ImFont* const iconFont = LookAndFeel::instance().fontIconsSolid;
    const float   fontSize = parameters.max.y - parameters.min.y;
    const ImVec2  glyphMin = (parameters.min + parameters.max - iconFont->CalcTextSizeA(fontSize, FLT_MAX, 0.f, icon)) * .5f;
    drawList.AddText(iconFont, fontSize, ImVec2{std::floor(glyphMin.x), std::floor(glyphMin.y)}, parameters.color, icon);
}

void drawDefaultNonRadialIcon(ChoiceMenuFrameState& menu) {
    if (const char* const icon = currentNonRadialChoice(menu).look.icon; icon != nullptr) {
        drawNonRadialIconGlyph(*currentNonRadialChoice(menu).drawList, nonRadialIconParameters(menu), icon);
    }
}

/// Reserve the given width as a column which creates offset at the front of imgui MenuItems
/// (imgui will add ItemSpacing.x to this value, as well, as it expects the column to have content)
void reserveMenuItemIconColumn(float width) { //
    ImGui::GetCurrentWindow()->DC.MenuColumns.DeclColumns(width, 0.f, 0.f, 0.f);
}

/// finishes drawing the action/toggle based on whether or not an icon was drawn
/// @returns the result of the submitChoice() function
template<std::invocable<const NonRadialChoiceInProgress&> SubmitChoice>
bool endNonRadialChoice(ChoiceMenuFrameState& menu, SubmitChoice submitChoice) {
    const NonRadialChoiceInProgress choice = std::move(currentNonRadialChoice(menu));
    menu.nonRadialChoice.reset();
    nonRadialIconSplitter().SetCurrentChannel(choice.drawList, kNonRadialChoiceChannel);
    ImGui::SetCursorScreenPos(choice.rowStart);
    bool result = false;
    if (choice.hasIcon && menu.kind == ChoiceMenuKind::Desktop) {
        reserveMenuItemIconColumn(nonRadialIconSize());
        result = submitChoice(choice);
    } else {
        const float indent = nonRadialLabelIndent();
        if (choice.hasIcon) {
            ImGui::Indent(indent);
        }
        result = submitChoice(choice);
        if (choice.hasIcon) {
            ImGui::Unindent(indent);
        }
    }
    nonRadialIconSplitter().Merge(choice.drawList);
    return result;
}

bool beginNonRadialSubmenu(ChoiceMenuKind kind, const char* label, const ChoiceMenuItemLook& look) {
    if (look.icon == nullptr) {
        return beginMenu(label);
    }
    const ImVec2                   rowStart       = ImGui::GetCursorScreenPos();
    ImDrawList&                    drawList       = *ImGui::GetWindowDrawList();
    const ChoiceMenuIconParameters iconParameters = nonRadialIconParametersForRow(kind, rowStart, look);
    if (kind == ChoiceMenuKind::Desktop) {
        reserveMenuItemIconColumn(nonRadialIconSize());
        const bool isOpen = beginMenu(label);
        drawNonRadialIconGlyph(drawList, iconParameters, look.icon);
        return isOpen;
    }
    // put the icon before beginMenu and in the correct splitter layer so that it behaves correctly wrt. the clip
    // rect used when drawing sheet popup subpages.
    nonRadialIconSplitter().Split(&drawList, 2);
    nonRadialIconSplitter().SetCurrentChannel(&drawList, kNonRadialIconChannel);
    drawNonRadialIconGlyph(drawList, iconParameters, look.icon);
    nonRadialIconSplitter().SetCurrentChannel(&drawList, kNonRadialChoiceChannel);

    // using SetPos here instead of Indent because Indent/Unindent would need to happen inside the correct windows,
    // and with submenus opening their own windows that is complicated
    ImGui::SetCursorScreenPos(rowStart + ImVec2{nonRadialLabelIndent(), 0.f});
    const bool isOpen = beginMenu(label);

    nonRadialIconSplitter().Merge(&drawList);
    return isOpen;
}

bool submitDesktopAction(const NonRadialChoiceInProgress& choice) {
    imw::StyleColor textColor(ImGuiCol_Text, lookTextColor(choice.look));
    return menuItem(choice.label.c_str());
}

bool submitSheetAction(const NonRadialChoiceInProgress& choice) {
    imw::StyleColor textColor(ImGuiCol_Text, lookTextColor(choice.look));
    // SpanAllColumns here is used to make the highlight cover everything in the selectable including the icon
    return selectable(choice.label.c_str(), false, ImGuiSelectableFlags_SpanAllColumns, ImVec2{0.f, sheetRowHeight()});
}

bool submitDesktopToggle(const NonRadialChoiceInProgress& choice) {
    imw::StyleColor textColor(ImGuiCol_Text, lookTextColor(choice.look));
    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
    const bool isClicked = menuItem(choice.label.c_str(), nullptr, *choice.isChecked);
    ImGui::PopItemFlag();
    if (isClicked) {
        *choice.isChecked = !*choice.isChecked;
    }
    return isClicked;
}

bool submitSheetToggle(const NonRadialChoiceInProgress& choice) {
    imw::StyleColor textColor(ImGuiCol_Text, lookTextColor(choice.look));
    const float     rowHeight        = sheetRowHeight();
    const float     frameHeight      = ImGui::GetFrameHeight();
    const float     spaceAboveToggle = .5f * (rowHeight - frameHeight);
    ImGui::Dummy(ImVec2{0.f, spaceAboveToggle});
    const bool isClicked = checkbox(choice.label.c_str(), choice.isChecked);
    ImGui::Dummy(ImVec2{0.f, rowHeight - frameHeight - spaceAboveToggle});
    return isClicked;
}

} // namespace

bool beginChoiceMenu(const char* popupID, ChoiceMenuFlags flags) {
    ChoiceMenuFrameState menu{.kind = choiceMenuKind(flags)};
    if (const bool isOpen = menu.kind == ChoiceMenuKind::Radial ? beginRadialMenu(popupID) : beginNonRadialMenu(popupID, flags, menu); !isOpen) {
        return false;
    }
    choiceMenusInProgress().push_back(menu);
    return true;
}

void endChoiceMenu() {
    using enum ChoiceMenuKind;
    const ChoiceMenuKind kind = innermostChoiceMenu().kind;
    choiceMenusInProgress().pop_back();
    switch (kind) {
    case Radial: endRadialMenu(); return;
    case Sheet: ImGui::PopStyleVar(2); break;
    case Desktop: break;
    }
    endPopup();
}

bool beginChoiceMenuAction(const char* label, const ChoiceMenuItemLook& look) {
    using enum ChoiceMenuKind;
    switch (ChoiceMenuFrameState& menu = innermostChoiceMenu(); menu.kind) {
    case Desktop:
    case Sheet: return beginNonRadialChoice(menu, label, nullptr, look);
    case Radial: return beginRadialMenuAction(label, look);
    }
    std::unreachable();
}

bool endChoiceMenuAction() {
    using enum ChoiceMenuKind;
    switch (ChoiceMenuFrameState& menu = innermostChoiceMenu(); menu.kind) {
    case Desktop: return endNonRadialChoice(menu, submitDesktopAction);
    case Sheet: return endNonRadialChoice(menu, submitSheetAction);
    case Radial: return endRadialMenuAction();
    }
    std::unreachable();
}

bool beginChoiceMenuToggle(const char* label, bool* isChecked, const ChoiceMenuItemLook& look) {
    using enum ChoiceMenuKind;
    switch (ChoiceMenuFrameState& menu = innermostChoiceMenu(); menu.kind) {
    case Desktop:
    case Sheet: return beginNonRadialChoice(menu, label, isChecked, look);
    case Radial: return beginRadialMenuToggle(label, isChecked, look);
    }
    std::unreachable();
}

bool endChoiceMenuToggle() {
    using enum ChoiceMenuKind;
    switch (ChoiceMenuFrameState& menu = innermostChoiceMenu(); menu.kind) {
    case Desktop: return endNonRadialChoice(menu, submitDesktopToggle);
    case Sheet: return endNonRadialChoice(menu, submitSheetToggle);
    case Radial: return endRadialMenuToggle();
    }
    std::unreachable();
}

ChoiceMenuIconParameters choiceMenuIconParameters() {
    using enum ChoiceMenuKind;
    switch (ChoiceMenuFrameState& menu = innermostChoiceMenu(); menu.kind) {
    case Desktop:
    case Sheet: return nonRadialIconParameters(menu);
    case Radial: return radialMenuIconParameters();
    }
    std::unreachable();
}

void drawDefaultChoiceMenuIcon() {
    using enum ChoiceMenuKind;
    switch (ChoiceMenuFrameState& menu = innermostChoiceMenu(); menu.kind) {
    case Desktop:
    case Sheet: drawDefaultNonRadialIcon(menu); return;
    case Radial: drawDefaultRadialMenuIcon(); return;
    }
}

const char* choiceMenuSelectableIcon(bool isSelected) {
    auto& lookAndFeel = LookAndFeel::instance();
    return isSelected ? lookAndFeel.selectedMenuItemIcon : lookAndFeel.deselectedMenuItemIcon;
}

bool beginChoiceSubmenu(const char* label, const ChoiceMenuItemLook& look, ChoiceMenuFlags flags) {
    if (const ChoiceMenuKind kind = innermostChoiceMenu().kind; kind != ChoiceMenuKind::Radial) {
        return beginNonRadialSubmenu(kind, label, look);
    }
    if (hasFlag(flags, ChoiceMenuFlags::SupportsRadialMenu)) {
        return beginRadialSubmenu(label, look);
    }
    if (radialMenuButton(label, look)) {
        ImGui::OpenPopup(label);
    }
    if (!beginChoiceMenu(label, flags)) {
        return false;
    }
    innermostChoiceMenu().isSubmenuOfRadialMenu = true;
    return true;
}

void endChoiceSubmenu() {
    const ChoiceMenuFrameState& menu = innermostChoiceMenu();
    if (menu.isSubmenuOfRadialMenu) {
        endChoiceMenu();
    } else if (menu.kind == ChoiceMenuKind::Radial) {
        endRadialSubmenu();
    } else {
        endMenu();
    }
}

void choiceMenuSeparator() {
    using enum ChoiceMenuKind;
    switch (const ChoiceMenuFrameState& menu = innermostChoiceMenu(); menu.kind) {
    case Desktop: ImGui::Separator(); return;
    case Sheet: {
        const ImVec2 rowStart = ImGui::GetCursorScreenPos();
        const float  width    = ImGui::GetContentRegionAvail().x;
        ImGui::Dummy(ImVec2{0.f, menu.sheetSeparatorHeight});
        const float lineY = rowStart.y + .5f * menu.sheetSeparatorHeight;
        ImGui::GetWindowDrawList()->AddLine(ImVec2{rowStart.x, lineY}, ImVec2{rowStart.x + width, lineY}, ImGui::GetColorU32(ImGuiCol_Separator));
        return;
    }
    case Radial: return; // separators aren't supported by the radial menu
    }
}

namespace detail {
bool isChoiceMenuAnimating(const char* popupID) { return isPopupAnimating(popupID) || isRadialMenuAnimating(popupID); }
} // namespace detail

} // namespace gr::od
