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
#include <cmath>
#include <cstddef>
#include <format>
#include <memory>
#include <ranges>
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
    return rgbToImGuiABGR(theme::packedRgb(rgba), rgba.a);
}

[[nodiscard]] std::string hexOf(theme::Rgba colour) { return colour.a == 0xFFU ? std::format("#{:02X}{:02X}{:02X}", colour.r, colour.g, colour.b) : std::format("#{:02X}{:02X}{:02X}{:02X}", colour.r, colour.g, colour.b, colour.a); }

[[nodiscard]] bool editColour(const char* label, theme::Rgba& colour) {
    std::array<float, 3UZ> rgb{colour.r / 255.f, colour.g / 255.f, colour.b / 255.f};
    if (!colorEdit3(label, rgb.data(), ImGuiColorEditFlags_NoInputs)) {
        return false;
    }
    const auto byte = [](float channel) { return static_cast<std::uint8_t>(std::lround(std::clamp(channel, 0.f, 1.f) * 255.f)); };
    colour          = {byte(rgb[0]), byte(rgb[1]), byte(rgb[2]), colour.a};
    return true;
}

[[nodiscard]] std::optional<theme::ThemeEdit> editedThemeValue(const theme::KeyInfo& key, const theme::ResolvedTheme& resolved, float width) {
    using enum theme::ValueKind;
    ImGui::SetNextItemWidth(width);
    switch (key.kind) {
    case colour:
    case colourOrText:
    case colourOrAuto:
    case rampColour: {
        auto value = resolved.colour(key.path);
        if (!value || value->kind != theme::ResolvedColour::Kind::value) {
            ImGui::TextDisabled("%s", value && value->kind == theme::ResolvedColour::Kind::automatic ? "auto" : "text");
            return std::nullopt;
        }
        return editColour("##colour", value->rgba) ? std::optional<theme::ThemeEdit>(hexOf(value->rgba)) : std::nullopt;
    }
    case colourList: {
        std::vector<theme::Rgba> items   = resolved.colourList(key.path);
        bool                     changed = false;
        for (std::size_t index = 0UZ; index < items.size(); ++index) {
            imw::ChangeId id(static_cast<int>(index));
            changed |= editColour("##item", items[index]);
            ImGui::SameLine(0.f, 2.f);
        }
        if (textButton("+") && items.size() < theme::kMaxThemeListItems) {
            items.push_back(items.empty() ? theme::Rgba{} : items.back());
            changed = true;
        }
        ImGui::SameLine(0.f, 2.f);
        if (textButton("-") && items.size() > 1UZ) {
            items.pop_back();
            changed = true;
        }
        return changed ? std::optional<theme::ThemeEdit>(items | std::views::transform(hexOf) | std::ranges::to<std::vector>()) : std::nullopt;
    }
    case number: {
        float      value  = resolved.number(key.path).value_or(key.min);
        const bool edited = key.max <= 1.f ? ImGui::SliderFloat("##number", &value, key.min, key.max, "%.2f") : ImGui::DragFloat("##number", &value, .1f, key.min, key.max, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        return edited ? std::optional<theme::ThemeEdit>(static_cast<double>(value)) : std::nullopt;
    }
    case size2: {
        auto value = resolved.vector(key.path).value_or(std::array<float, 2UZ>{key.min, key.min});
        return ImGui::DragFloat2("##vector", value.data(), .05f, key.min, key.max, "%.2f", ImGuiSliderFlags_AlwaysClamp) ? std::optional<theme::ThemeEdit>(value) : std::nullopt;
    }
    case boolean: {
        bool value = resolved.boolean(key.path).value_or(false);
        return checkbox("##boolean", &value) ? std::optional<theme::ThemeEdit>(value) : std::nullopt;
    }
    case choice: {
        const std::string               current = resolved.text(key.path).value_or(std::string{});
        std::optional<theme::ThemeEdit> picked;
        if (beginCombo("##choice", current.c_str())) {
            for (const auto option : std::views::split(key.choices, '|')) {
                const std::string text(option.begin(), option.end());
                if (selectable(text.c_str(), text == current)) {
                    picked = text;
                }
            }
            endCombo();
        }
        return picked;
    }
    case text:
    case file: {
        std::string value = resolved.text(key.path).value_or(std::string{});
        return ImGui::InputText("##text", &value) ? std::optional<theme::ThemeEdit>(value) : std::nullopt;
    }
    }
    return std::nullopt;
}

[[nodiscard]] bool isActive(std::string_view name) { return theme::themeKey(name) == theme::themeKey(LookAndFeel::instance().themeName); }

[[nodiscard]] bool checkedTextButton(std::string_view label, std::string_view idPrefix, bool checked) {
    imw::StyleColor   buttonBackground(ImGuiCol_Button, ImGui::GetStyleColorVec4(checked ? ImGuiCol_ButtonActive : ImGuiCol_Button));
    const std::string buttonLabel = std::format("{}{}###{}{}", checked ? kGlyphSelectedWithPadding : "", label, idPrefix, label);
    return textButton(buttonLabel.c_str());
}

void drawGraphPreviewStyleButtons() {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Graph previews:");
    using enum GraphPreviewStyle;
    const GraphPreviewStyle shownStyle = gAppState.graphPreviewStyle.value_or(LookAndFeel::instance().flowgraph.graphPreviewStyle);
    for (const auto& [style, label, toolTip] : {std::tuple{Disabled, "Disabled", "disable graph previews"}, std::tuple{Inline, "Inline", "show graph previews inline"}, std::tuple{BottomDock, "Dock", "show graph previews in a dock"}}) {
        ImGui::SameLine();
        if (checkedTextButton(label, "graphPreviewStyle", style == shownStyle)) {
            gAppState.graphPreviewStyle = style;
        }
        setItemTooltip("%s", toolTip);
    }
}

void drawOneOfStackedEditButtons() {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Moving a block of stacked branches:");
    using enum OneOfStackedEdit;
    for (const auto& [choice, label, toolTip] : {std::tuple{ShownBranch, "Shown branch", "changes the branch drawn, which leaves its stack"}, std::tuple{Refuse, "Refuse", "refused: unstack the case to change one branch"}, std::tuple{Ask, "Ask", "asks each time whether to change the branch drawn"}}) {
        ImGui::SameLine();
        if (checkedTextButton(label, "oneOfStackedEdit", choice == gAppState.oneOfStackedEdit)) {
            gAppState.oneOfStackedEdit = choice;
        }
        setItemTooltip("%s", toolTip);
    }
}

void drawGraphPreviewMaxCountInput() {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Maximum graph previews:");
    ImGui::SameLine();
    int shownCount = static_cast<int>(gAppState.graphPreviewMaxCount.value_or(LookAndFeel::instance().flowgraph.graphPreviewMaxCount));
    ImGui::SetNextItemWidth(LookAndFeel::instance().chartStyle.menuSettingWidgetWidth);
    if (ImGui::InputInt("##graphPreviewMaxCount", &shownCount)) {
        gAppState.graphPreviewMaxCount = static_cast<std::size_t>(std::clamp(shownCount, 1, static_cast<int>(kMaxGraphPreviewCount)));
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
        _previewing = false;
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
        _pasteText            = chosen->source; // the Edit theme tab starts from the selected theme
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
    auto parsed = theme::parseNamedTheme(_pasteText, LookAndFeel::themeSchema());
    if (!parsed) {
        _paste.error = parsed.error();
        return;
    }
    _paste.valid                       = true;
    _paste.displayName                 = store.displayNameFor(parsed->name);
    _paste.mode                        = parsed->mode;
    theme::ParsedTheme withoutDocument = *parsed;
    theme::resolveLayoutPathsAgainstDocument(withoutDocument, {});
    _paste.warnings            = withoutDocument.warnings;
    _paste.resolvedOverDefault = theme::resolveTheme(withoutDocument, LookAndFeel::findBundledTheme("Default", parsed->mode));
    _paste.parsed              = std::move(*parsed);
}

void ThemesDialog::edit(std::string_view path, const theme::ThemeEdit& value, const theme::ThemeStore& store) {
    auto       yaml   = theme::withThemeValue(_pasteText, path, value);
    const auto parsed = yaml.and_then([](const std::string& text) { return theme::parseNamedTheme(text, LookAndFeel::themeSchema()); });
    if (!parsed) {
        Notification::error(std::format("Cannot edit the theme: {}", parsed.error()));
        return;
    }
    _pasteText = std::move(*yaml);
    evaluatePaste(store);
    if (_paste.valid && requestPreviewTheme) {
        requestPreviewTheme(_paste.resolvedOverDefault);
        _previewing = true;
    }
}

void ThemesDialog::drawForm(const theme::ThemeStore& store) {
    if (!_paste.parsed) {
        ImGui::TextDisabled("Select a theme under Available themes, or paste one on the YAML tab");
        return;
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##themeFormFilter", "filter the keys, e.g. chart.signals", &_formFilter);
    const float width = LookAndFeel::instance().chartStyle.menuSettingWidgetWidth;
    std::string group;
    bool        open = false;
    for (const theme::KeyInfo& key : LookAndFeel::themeSchema()) {
        if (!key.path.contains(_formFilter)) {
            continue;
        }
        if (std::string top = key.path.substr(0UZ, key.path.find('.')); top != group) {
            group = std::move(top);
            open  = ImGui::CollapsingHeader(group.c_str(), _formFilter.empty() ? 0 : ImGuiTreeNodeFlags_DefaultOpen);
        }
        if (!open) {
            continue;
        }
        imw::ChangeStrId id(key.path.c_str());
        if (const auto value = editedThemeValue(key, _paste.resolvedOverDefault, width)) {
            edit(key.path, *value, store);
        }
        ImGui::SameLine();
        if (_paste.parsed->values.contains(key.path) || _paste.parsed->colourListPaths.contains(key.path)) {
            ImGui::TextUnformatted(key.path.c_str());
            ImGui::SameLine();
            if (textButton("\u{2716}##themeKeyReset")) {
                edit(key.path, std::monostate{}, store);
            }
        } else {
            ImGui::TextDisabled("%s", key.path.c_str());
        }
    }
}

void ThemesDialog::save(theme::ThemeStore& store) {
    std::string yaml = _pasteText;
    if (const auto parsed = theme::parseTheme(_pasteText, LookAndFeel::themeSchema())) {
        if (const theme::ParsedTheme* defaults = LookAndFeel::findBundledTheme("Default", parsed->mode)) {
            yaml = theme::differingYaml(*parsed, *defaults); // a theme keeps only what it changes, so it follows later Default changes
        }
    }
    const auto saved = store.save(yaml);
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
            imw::StyleColor warning(ImGuiCol_Text, LookAndFeel::instance().palette().status.warning);
            for (const std::string& message : messages) {
                ImGui::TextWrapped("%s", message.c_str());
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
        if (checkedTextButton(label, "themeMode", mode == _selectedMode)) {
            setCurrentTheme(_selectedTheme, mode);
        }
    }

    // export and delete: glyph buttons at the right end of the row of the mode buttons
    const ImVec2 glyphButtonSize{ImGui::GetFrameHeight(), ImGui::GetFrameHeight()};
    const auto   glyphButton = [&glyphButtonSize](const char* label) { return gr::od::glyphButton(label, glyphButtonSize); };
    ImGui::SameLine(0.f, 0.f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - (2.f * glyphButtonSize.x + ImGui::GetStyle().ItemSpacing.x)));
    if (const theme::ParsedTheme* shown = _selectedMode == theme::Mode::Light ? row->light : row->dark; glyphButton(kGlyphExport) && shown != nullptr) {
        _export.open(shown->source, std::format("{}.{}.yaml", theme::themeFileSlug(row->name), theme::modeName(_selectedMode)));
    }
    setItemTooltip("Export the theme to a file");
    ImGui::SameLine();
    {
        imw::Disabled disabled(row->builtin);
        if (glyphButton(kGlyphDelete)) {
            _deleteTitle     = std::format("Delete the theme '{}'?", row->name);
            _openDeletePopup = true; // opened from draw(): the popup's id must come from the dialogue's own id stack, not a child's
        }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        setTooltip("%s", row->builtin ? "Built-in themes cannot be deleted" : "Delete the theme");
    }

    drawGraphPreviewStyleButtons();
    drawGraphPreviewMaxCountInput();
    drawOneOfStackedEditButtons();
    ImGui::Checkbox("Zoom into groups", &gAppState.zoomIntoGroups);
    setItemTooltip("%s", "zooming in past the closest view enters the group under the pointer, zooming out past the farthest leaves it");

    if (const auto warnings = warningsOf(*row); !warnings.empty()) {
        if (ImGui::CollapsingHeader(std::format("Warnings ({})###themeWarnings", warnings.size()).c_str())) {
            for (const auto& warning : warnings) {
                ImGui::TextWrapped("%s: %s", warning.path.c_str(), warning.message.c_str());
            }
        }
    }
}

void ThemesDialog::drawPaste(theme::ThemeStore& store) {
    const auto& look         = LookAndFeel::instance().themesDialogStyle;
    const float statusHeight = ImGui::GetFrameHeightWithSpacing() * 2.f;
    if (auto tabs = imw::TabBar("##themeEditTabs", ImGuiTabBarFlags_None)) {
        if (auto tab = imw::TabItem("Form", nullptr, ImGuiTabItemFlags_None)) {
            imw::Child form("##themeForm", ImVec2{0.f, std::max(look.pasteBoxMinHeight, ImGui::GetContentRegionAvail().y - statusHeight)}, false, 0);
            drawForm(store);
        }
        if (auto tab = imw::TabItem("YAML", nullptr, ImGuiTabItemFlags_None)) {
            const ImVec2 size{ImGui::GetContentRegionAvail().x, std::max(look.pasteBoxMinHeight, ImGui::GetContentRegionAvail().y - statusHeight)};
            if (ImGui::InputTextMultiline("##themePaste", &_pasteText, size)) {
                evaluatePaste(store);
            }
        }
    }

    if (_pasteText.empty()) {
        ImGui::TextDisabled("A document with schema, name and mode, as exported or written by hand.");
    } else if (_paste.valid) {
        {
            imw::StyleColor success(ImGuiCol_Text, LookAndFeel::instance().palette().status.success);
            ImGui::Text("Valid: '%s' (%s)", _paste.displayName.c_str(), theme::modeName(_paste.mode).data());
        }
        if (!_paste.warnings.empty() && ImGui::CollapsingHeader(std::format("Warnings ({})###themePasteWarnings", _paste.warnings.size()).c_str())) {
            for (const auto& warning : _paste.warnings) {
                ImGui::TextWrapped("%s: %s", warning.path.c_str(), warning.message.c_str());
            }
        }
    } else {
        imw::StyleColor error(ImGuiCol_Text, LookAndFeel::instance().palette().status.error);
        ImGui::TextWrapped("%s", _paste.error.c_str());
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
            if (auto tab = imw::TabItem("Edit theme", nullptr, ImGuiTabItemFlags_None)) {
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
        if (std::exchange(_previewing, false) && requestApplyTheme) {
            requestApplyTheme(LookAndFeel::instance().themeName, LookAndFeel::instance().themeMode);
        }
    }
}

} // namespace gr::od::components
