#ifndef OPENDIGITIZER_UI_COMPONENTS_THEMES_DIALOG_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_THEMES_DIALOG_HPP_

#include "../common/ThemeStore.hpp"
#include "SaveToFile.hpp"

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace gr::od::components {

/**
 * A modal dialogue to browse, apply, save and delete themes. Themes are listed with the bundled ones marked "(Builtin)";
 * a theme is edited as YAML or in a form of its keys, validated as it is edited, previewed and saved with what differs from
 * Default. Applying is the caller's business (requestApplyTheme, requestPreviewTheme), because it must not happen in the
 * middle of drawing.
 */
class ThemesDialog {
public:
    std::function<void(const std::string&, theme::Mode)> requestApplyTheme;
    std::function<void(const theme::ResolvedTheme&)>     requestPreviewTheme; ///< the theme being edited, until a theme is applied

    void setCurrentTheme(const std::string& theme, theme::Mode mode);

    void open() { _openRequested = true; }
    void draw(theme::ThemeStore& store);

    [[nodiscard]] const std::string& selectedTheme() const noexcept { return _selectedTheme; }
    [[nodiscard]] theme::Mode        selectedMode() const noexcept { return _selectedMode; }
    [[nodiscard]] const std::string& pasteText() const noexcept { return _pasteText; }

private:
    struct ModeSwatch {
        std::uint32_t background;
        std::uint32_t border;
    };

    /// the entry's documents belong to the store or the bundled themes, and are valid until the rows are rebuilt
    struct Row : theme::ThemeEntry {
        bool       builtin = false;
        ModeSwatch lightSwatch{};
        ModeSwatch darkSwatch{};
    };

    struct PasteStatus {
        bool                              valid = false;
        std::string                       error;
        std::string                       displayName;
        theme::Mode                       mode = theme::Mode::Light;
        std::vector<theme::ThemeWarning>  warnings;
        std::optional<theme::ParsedTheme> parsed;
        theme::ResolvedTheme              resolvedOverDefault;
    };

    void rebuildRows(const theme::ThemeStore& store);
    void drawList(const theme::ThemeStore& store);
    void drawDetails();
    void drawPaste(theme::ThemeStore& store);
    void drawForm(const theme::ThemeStore& store);
    void edit(std::string_view path, const theme::ThemeEdit& value, const theme::ThemeStore& store);
    void drawDeleteConfirmation(theme::ThemeStore& store);
    void drawOverwriteConfirmation(theme::ThemeStore& store);
    void showSelectedSource();
    void evaluatePaste(const theme::ThemeStore& store);
    void save(theme::ThemeStore& store);

    [[nodiscard]] const Row*                              selectedRow() const;
    [[nodiscard]] static std::vector<theme::ThemeWarning> warningsOf(const Row& row);

    bool             _openRequested      = false;
    bool             _confirmOpen        = false;
    bool             _openDeletePopup    = false;
    bool             _openOverwritePopup = false;
    std::string      _selectedTheme;
    theme::Mode      _selectedMode = theme::Mode::Light;
    std::string      _pasteText;
    std::string      _formFilter;
    bool             _previewing           = false;
    bool             _pasteNeedsEvaluation = false;
    PasteStatus      _paste;
    std::vector<Row> _rows;
    std::uint64_t    _builtGeneration = 0U;
    bool             _built           = false;
    std::string      _deleteTitle;
    SaveToFile       _export{"theme", "themeExport"};
};

} // namespace gr::od::components

#endif
