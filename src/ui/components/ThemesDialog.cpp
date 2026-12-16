#include "ThemesDialog.hpp"

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "ImGuiNotify.hpp"
#include "StyledWidgets.hpp"
#include "YesNoPopup.hpp"

#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <memory>
#include <tuple>
#include <utility>

namespace gr::od::components {

namespace {
constexpr const char* kPopupId          = "Themes##themesDialog";
constexpr const char* kDeletePopupId    = "Delete theme##themesDelete";
constexpr const char* kOverwritePopupId = "Replace theme##themesOverwrite";

constexpr const char* kGlyphSelectedWithPadding = "\u{2713} ";

constexpr const char* kGlyphDelete = "\u{f2ed}###themeDelete"; // trash-can
#ifdef __EMSCRIPTEN__
constexpr const char* kGlyphExport = "\u{f019}###themeExport"; // download: the browser downloads it
#else
constexpr const char* kGlyphExport = "\u{f0c7}###themeExport"; // floppy-disk
#endif

[[nodiscard]] std::uint32_t swatchColour(const theme::ResolvedTheme& resolved, std::string_view path) {
    const auto colour = resolved.colour(path);
    const auto rgba   = colour ? colour->rgba : theme::Rgba{};
    return rgbToImGuiABGR((static_cast<std::uint32_t>(rgba.r) << 16) | (static_cast<std::uint32_t>(rgba.g) << 8) | rgba.b, rgba.a);
}

[[nodiscard]] bool isActive(std::string_view name) { return theme::themeKey(name) == theme::themeKey(LookAndFeel::instance().themeName); }

void drawGraphPreviewStyleButtons() {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Graph previews:");
    using enum GraphPreviewStyle;
    for (const auto& [style, label, toolTip] : {std::tuple{Disabled, "Disabled", "disable graph previews"}, std::tuple{Inline, "Inline", "show graph previews inline"}, std::tuple{BottomDock, "Dock", "show graph previews in a dock"}}) {
        ImGui::SameLine();
        GraphPreviewStyle& configuredStyle = LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle;
        const bool         selected        = style == configuredStyle;
        const ImVec4       background      = ImGui::GetStyleColorVec4(selected ? ImGuiCol_ButtonActive : ImGuiCol_Button);
        imw::StyleColor    buttonBackground(ImGuiCol_Button, background);
        const std::string  buttonLabel = std::format("{}{}###graphPreviewStyle{}", selected ? kGlyphSelectedWithPadding : "", label, label);
        if (textButton(buttonLabel.c_str())) {
            configuredStyle = style;
        }
        ImGui::SetItemTooltip("%s", toolTip);
    }
}

void drawGraphPreviewMaxCountInput() {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Maximum graph previews:");
    ImGui::SameLine();
    std::size_t& graphPreviewMaxCount = LookAndFeel::mutableInstance().flowgraph.graphPreviewMaxCount;
    int          shownCount           = static_cast<int>(graphPreviewMaxCount);
    ImGui::SetNextItemWidth(LookAndFeel::instance().chartStyle.menuSettingWidgetWidth);
    if (ImGui::InputInt("##graphPreviewMaxCount", &shownCount)) {
        graphPreviewMaxCount = static_cast<std::size_t>(std::max(0, shownCount));
    }
}
} // namespace

void ThemesDialog::setCurrentTheme(const std::string& theme, theme::Mode mode) {
    theme::Mode appliedMode = mode;
    const auto  row         = std::ranges::find_if(_rows, [&theme](const Row& candidate) { return theme::themeKey(candidate.name) == theme::themeKey(theme); });
    const auto  parsedFor   = [&row](theme::Mode wanted) { return wanted == theme::Mode::Light ? row->light : row->dark; };
    if (row != _rows.end() && parsedFor(mode) == nullptr) {
        appliedMode = mode == theme::Mode::Dark ? theme::Mode::Light : theme::Mode::Dark; // the theme has only the other one
    }

    if (_selectedTheme == theme && _selectedMode == appliedMode) {
        return;
    }
    _selectedTheme = theme;
    _selectedMode  = appliedMode;
    showSelectedSource();
    if (requestApplyTheme) {
        requestApplyTheme(theme, appliedMode);
    }
}

void ThemesDialog::showSelectedSource() {
    const Row* row = selectedRow();
    if (row == nullptr) {
        return;
    }
    const theme::ParsedTheme* chosen = _selectedMode == theme::Mode::Light ? row->light : row->dark;
    if (chosen == nullptr) {
        chosen = row->light != nullptr ? row->light : row->dark; // the theme has only the other mode
    }
    if (chosen != nullptr) {
        _pasteText            = chosen->source; // the Create theme tab starts from the selected theme
        _pasteNeedsEvaluation = true;
    }
}

void ThemesDialog::rebuildRows(const theme::ThemeStore& store) {
    _rows.clear();

    const auto addRows = [this](const std::vector<theme::ThemeEntry>& entries, bool builtin) {
        for (const theme::ThemeEntry& entry : entries) {
            Row row;
            static_cast<theme::ThemeEntry&>(row) = entry;
            row.builtin                          = builtin;
            for (const auto& [source, swatch] : {std::pair{entry.light, &row.lightSwatch}, std::pair{entry.dark, &row.darkSwatch}}) {
                if (source != nullptr) {
                    const auto resolved = theme::resolveTheme(*source, LookAndFeel::findBundledTheme("Default", source->mode));
                    *swatch             = ModeSwatch{swatchColour(resolved, "colors.imgui.WindowBg"), swatchColour(resolved, "colors.imgui.Text")};
                }
            }
            _rows.push_back(std::move(row));
        }
    };
    addRows(LookAndFeel::bundledThemeEntries(), true);
    addRows(store.list(), false);
    _builtGeneration = store.generation();
    _built           = true;
}

const ThemesDialog::Row* ThemesDialog::selectedRow() const {
    const auto it = std::ranges::find_if(_rows, [this](const Row& row) { return theme::themeKey(row.name) == theme::themeKey(_selectedTheme); });
    return it == _rows.end() ? nullptr : std::to_address(it);
}

std::vector<theme::ThemeWarning> ThemesDialog::warningsOf(const Row& row) {
    std::vector<theme::ThemeWarning> result;
    for (const theme::ParsedTheme* parsed : {row.light, row.dark}) {
        if (parsed != nullptr) {
            for (const auto& warning : parsed->warnings) {
                result.push_back({warning.path, std::format("{}: {}", theme::modeName(parsed->mode), warning.message)});
            }
        }
    }
    return result;
}

void ThemesDialog::evaluatePaste(const theme::ThemeStore& store) {
    _paste = {};
    if (_pasteText.empty()) {
        return;
    }
    const auto parsed = theme::parseNamedTheme(_pasteText);
    if (!parsed) {
        _paste.error = parsed.error();
        return;
    }
    _paste.valid       = true;
    _paste.displayName = store.displayNameFor(parsed->name);
    _paste.mode        = parsed->mode;
    _paste.warnings    = parsed->warnings;
}

void ThemesDialog::save(theme::ThemeStore& store) {
    const auto saved = store.save(_pasteText);
    if (!saved) {
        Notification::error(std::format("Cannot save the theme: {}", saved.error()));
        return;
    }
    Notification::info(std::format("Saving theme '{}'", saved->displayName));
    _selectedTheme = saved->displayName;
    _pasteText.clear();
    _paste = {};
}

void ThemesDialog::drawList(const theme::ThemeStore& store) {
    const auto& look = LookAndFeel::instance().themesDialogStyle;
    for (const Row& row : _rows) {
        const bool        selected = theme::themeKey(row.name) == theme::themeKey(_selectedTheme);
        const std::string text     = std::format("{}{}{}", row.name, row.builtin ? " (Builtin)" : "", isActive(row.name) ? "  [active]" : "");
        const std::string label    = std::format("###theme{}", theme::themeKey(row.name)); // the text is drawn below, clipped to what the swatches leave
        if (selectable(label.c_str(), selected)) {
            if (_selectedTheme != row.name) {
                setCurrentTheme(row.name, _selectedMode);
            }
        }
        const ImVec2 min      = ImGui::GetItemRectMin();
        const ImVec2 max      = ImGui::GetItemRectMax();
        ImDrawList*  drawList = ImGui::GetWindowDrawList();
        const float  padding  = ImGui::GetStyle().FramePadding.x;
        const float  radius   = std::min(look.modeSwatchDiameter, max.y - min.y) / 2.f;
        float        x        = max.x - padding;
        for (const auto& [source, swatch] : {std::pair{row.dark, row.darkSwatch}, std::pair{row.light, row.lightSwatch}}) {
            if (source == nullptr) {
                continue;
            }
            const ImVec2 center{x - radius, (min.y + max.y) / 2.f};
            drawList->AddCircleFilled(center, radius, swatch.background);
            drawList->AddCircle(center, std::max(0.f, radius - look.modeSwatchBorderThickness / 2.f), swatch.border, 0, look.modeSwatchBorderThickness);
            x -= radius * 2.f + look.modeSwatchGap;
        }
        const float textY = min.y + ((max.y - min.y - ImGui::GetTextLineHeight()) / 2.f);
        ImGui::RenderTextEllipsis(drawList, ImVec2{min.x + padding, textY}, ImVec2{x, textY + ImGui::GetTextLineHeight()}, x, text.c_str(), nullptr, nullptr);
    }

    if (const auto& messages = store.messages(); !messages.empty()) {
        ImGui::Spacing();
        if (ImGui::CollapsingHeader(std::format("Problems loading themes ({})###themeLoadProblems", messages.size()).c_str())) {
            for (const std::string& message : messages) {
                ImGui::PushStyleColor(ImGuiCol_Text, LookAndFeel::instance().palette().warningColor);
                ImGui::TextWrapped("%s", message.c_str());
                ImGui::PopStyleColor();
            }
        }
    }
}

void ThemesDialog::drawDetails() {
    const Row* row = selectedRow();
    if (row == nullptr) {
        ImGui::TextDisabled("Select a theme");
        return;
    }
    {
        imw::Font font(LookAndFeel::instance().fontBig());
        ImGui::TextUnformatted(row->builtin ? std::format("{} (Builtin)", row->name).c_str() : row->name.c_str());
    }
    ImGui::TextDisabled("%s", row->builtin ? "Bundled with the application" : "Your theme");
    if (_selectedMode == theme::Mode::Light && row->light == nullptr) {
        _selectedMode = theme::Mode::Dark;
    } else if (_selectedMode == theme::Mode::Dark && row->dark == nullptr) {
        _selectedMode = theme::Mode::Light;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Modes:");
    for (const auto& [mode, label, available] : {std::tuple{theme::Mode::Light, "Light", row->light != nullptr}, std::tuple{theme::Mode::Dark, "Dark", row->dark != nullptr}}) {
        if (!available) {
            continue;
        }
        ImGui::SameLine();
        const bool        selected   = mode == _selectedMode;
        const ImVec4      background = ImGui::GetStyleColorVec4(selected ? ImGuiCol_ButtonActive : ImGuiCol_Button);
        imw::StyleColor   buttonBackground(ImGuiCol_Button, background);
        const std::string buttonLabel = std::format("{}{}###themeMode{}", selected ? kGlyphSelectedWithPadding : "", label, label);
        if (textButton(buttonLabel.c_str())) {
            setCurrentTheme(_selectedTheme, mode);
        }
    }

    // export and delete: glyph buttons at the right end of the row of the mode buttons
    const ImVec2 glyphButtonSize{ImGui::GetFrameHeight(), ImGui::GetFrameHeight()};
    const auto   glyphButton = [&glyphButtonSize](const char* label) {
        imw::Font glyphs(LookAndFeel::instance().fontIconsSolid);
        return button(label, glyphButtonSize);
    };
    ImGui::SameLine(0.f, 0.f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - (2.f * glyphButtonSize.x + ImGui::GetStyle().ItemSpacing.x)));
    if (const theme::ParsedTheme* shown = _selectedMode == theme::Mode::Light ? row->light : row->dark; glyphButton(kGlyphExport) && shown != nullptr) {
        _export.open(shown->source, std::format("{}.{}.yaml", theme::themeFileSlug(row->name), theme::modeName(_selectedMode)));
    }
    ImGui::SetItemTooltip("Export the theme to a file");
    ImGui::SameLine();
    {
        imw::Disabled disabled(row->builtin);
        if (glyphButton(kGlyphDelete)) {
            _deleteTitle     = std::format("Delete the theme '{}'?", row->name);
            _openDeletePopup = true; // opened from draw(): the popup's id must come from the dialogue's own id stack, not a child's
        }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", row->builtin ? "Built-in themes cannot be deleted" : "Delete the theme");
    }

    // TODO: these probably belong in a general settings page
    drawGraphPreviewStyleButtons();
    drawGraphPreviewMaxCountInput();

    if (const auto warnings = warningsOf(*row); !warnings.empty()) {
        if (ImGui::CollapsingHeader(std::format("Warnings ({})###themeWarnings", warnings.size()).c_str())) {
            for (const auto& warning : warnings) {
                ImGui::TextWrapped("%s: %s", warning.path.c_str(), warning.message.c_str());
            }
        }
    }
}

void ThemesDialog::drawPaste(theme::ThemeStore& store) {
    const auto& look = LookAndFeel::instance().themesDialogStyle;
    ImGui::TextUnformatted("Paste a theme (YAML)");
    const float  statusHeight = ImGui::GetFrameHeightWithSpacing() * 2.f;
    const ImVec2 size{ImGui::GetContentRegionAvail().x, std::max(look.pasteBoxMinHeight, ImGui::GetContentRegionAvail().y - statusHeight)};
    if (ImGui::InputTextMultiline("##themePaste", &_pasteText, size)) {
        evaluatePaste(store);
    }

    if (_pasteText.empty()) {
        ImGui::TextDisabled("A document with schema, name and mode, as exported or written by hand.");
    } else if (_paste.valid) {
        ImGui::PushStyleColor(ImGuiCol_Text, LookAndFeel::instance().palette().successColor);
        ImGui::Text("Valid: '%s' (%s)", _paste.displayName.c_str(), theme::modeName(_paste.mode).data());
        ImGui::PopStyleColor();
        if (!_paste.warnings.empty() && ImGui::CollapsingHeader(std::format("Warnings ({})###themePasteWarnings", _paste.warnings.size()).c_str())) {
            for (const auto& warning : _paste.warnings) {
                ImGui::TextWrapped("%s: %s", warning.path.c_str(), warning.message.c_str());
            }
        }
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, LookAndFeel::instance().palette().errorColor);
        ImGui::TextWrapped("%s", _paste.error.c_str());
        ImGui::PopStyleColor();
    }

    {
        imw::Disabled disabled(!_paste.valid);
        if (textButton("Save as a new theme")) {
            if (store.contains(_paste.displayName, _paste.mode)) {
                _deleteTitle        = std::format("Replace the {} variant of '{}'?", theme::modeName(_paste.mode), _paste.displayName);
                _openOverwritePopup = true;
            } else {
                save(store);
            }
        }
    }
}

void ThemesDialog::drawDeleteConfirmation(theme::ThemeStore& store) {
    const auto popup = beginYesNoPopup(kDeletePopupId, {.yesText = "Delete", .noText = "Cancel", .titleText = _deleteTitle.c_str()});
    if (!isPopupOpen(popup)) {
        return;
    }
    _confirmOpen = true;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        closeCurrentPopup();
    }
    if (isPopupConfirmed(popup)) {
        if (store.remove(_selectedTheme)) {
            Notification::info(std::format("Deleted theme '{}'", _selectedTheme));
            setCurrentTheme("Default", _selectedMode);
        }
    }
    endPopup();
}

void ThemesDialog::drawOverwriteConfirmation(theme::ThemeStore& store) {
    const auto popup = beginYesNoPopup(kOverwritePopupId, {.yesText = "Replace", .noText = "Cancel", .titleText = _deleteTitle.c_str()});
    if (!isPopupOpen(popup)) {
        return;
    }
    _confirmOpen = true;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        closeCurrentPopup();
    }
    if (isPopupConfirmed(popup)) {
        save(store);
    }
    endPopup();
}

void ThemesDialog::draw(theme::ThemeStore& store) {
    const bool opening = std::exchange(_openRequested, false);
    if (opening) {
        store.refresh();
        _selectedTheme = LookAndFeel::instance().themeName;
        _selectedMode  = LookAndFeel::instance().themeMode;
        _built         = false;
        ImGui::OpenPopup(kPopupId);
    }

    const auto&  look     = LookAndFeel::instance().themesDialogStyle;
    const bool   stacked  = gAppState.compact || gAppState.portrait;
    const auto*  viewport = ImGui::GetMainViewport();
    const ImVec2 size     = stacked ? viewport->WorkSize : ImVec2{std::min(look.size.x, viewport->WorkSize.x * .95f), std::min(look.size.y, viewport->WorkSize.y * .95f)};
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2{.5f, .5f});
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);

    auto popup = imw::ModalPopup(kPopupId, nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    if (!popup) {
        return;
    }

    store.update();
    if (!_built || _builtGeneration != store.generation()) {
        rebuildRows(store);
    }
    if (opening) {
        showSelectedSource(); // needs the rows
    }
    if (std::exchange(_pasteNeedsEvaluation, false)) {
        evaluatePaste(store);
    }

    constexpr static std::string kCloseText = "✖";

    enum class Page { None, AvailableThemes, CreateTheme };
    Page         page        = Page::None;
    const ImVec2 closeSize   = calcTextButtonSize(kCloseText.c_str());
    const float  headerWidth = ImGui::GetContentRegionAvail().x - closeSize.x - ImGui::GetStyle().ItemSpacing.x;
    {
        imw::Child header("##themeHeader", ImVec2{headerWidth, ImGui::GetFrameHeightWithSpacing()}, false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        if (auto tabs = imw::TabBar("##themeTabs", ImGuiTabBarFlags_None)) {
            const ImGuiTabItemFlags availableFlags = opening ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            if (auto tab = imw::TabItem("Available themes", nullptr, availableFlags)) {
                page = Page::AvailableThemes;
            }
            if (auto tab = imw::TabItem("Create theme", nullptr, ImGuiTabItemFlags_None)) {
                page = Page::CreateTheme;
            }
        }
    }
    ImGui::SameLine();
    const bool close = textButton(kCloseText.c_str(), closeSize);

    if (page == Page::AvailableThemes) {
        const ImVec2 listSize = stacked ? ImVec2{0.f, look.compactListHeight} : ImVec2{ImGui::GetContentRegionAvail().x * look.listWidthRatio, 0.f};
        {
            imw::Child list("##themeList", listSize, true, 0);
            drawList(store);
        }
        if (!stacked) {
            ImGui::SameLine();
        }
        imw::Child details("##themeDetails", ImVec2(0.f, 0.f), false, 0);
        drawDetails();
    } else if (page == Page::CreateTheme) {
        imw::Child create("##themeCreate", ImVec2(0.f, 0.f), false, 0);
        drawPaste(store);
    }

    _confirmOpen = false;
    if (std::exchange(_openDeletePopup, false)) {
        ImGui::OpenPopup(kDeletePopupId);
    }
    if (std::exchange(_openOverwritePopup, false)) {
        ImGui::OpenPopup(kOverwritePopupId);
    }
    drawDeleteConfirmation(store);
    drawOverwriteConfirmation(store);
    const bool exportOpen = _export.isOpen(); // before draw(): the Escape that cancels it must not also close this dialogue
    _export.draw();

    if (close || (ImGui::IsKeyPressed(ImGuiKey_Escape) && !_confirmOpen && !exportOpen)) {
        ImGui::CloseCurrentPopup();
    }
}

} // namespace gr::od::components
