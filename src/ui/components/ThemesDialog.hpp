#ifndef OPENDIGITIZER_UI_COMPONENTS_THEMES_DIALOG_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_THEMES_DIALOG_HPP_

#include "../common/ThemeStore.hpp"

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace gr::od::components {

/**
 * A modal dialogue to browse, apply, save and delete themes. Themes are listed with the bundled ones marked "(Builtin)";
 * a pasted YAML document is validated as it is edited and can be saved as a new theme. Applying is the caller's business
 * (requestApplyTheme), because it must not happen in the middle of drawing.
 */
class ThemesDialog {
public:
    std::function<void(const std::string& themeName, theme::Mode mode)> requestApplyTheme;

    void open() { _openRequested = true; }
    void draw(theme::ThemeStore& store);

    /// the name of the selected row, for tests and hosts
    [[nodiscard]] const std::string& selected() const noexcept { return _selected; }
    [[nodiscard]] theme::Mode        selectedMode() const noexcept { return _selectedMode; }

private:
    struct ModeSwatch {
        std::uint32_t background;
        std::uint32_t border;
    };

    struct Row {
        std::string               name;
        bool                      builtin = false;
        std::optional<ModeSwatch> lightSwatch;
        std::optional<ModeSwatch> darkSwatch;
    };

    struct PasteStatus {
        bool                             valid = false;
        std::string                      error;
        std::string                      displayName;
        theme::Mode                      mode = theme::Mode::light;
        std::vector<theme::ThemeWarning> warnings;
    };

    void rebuildRows(const theme::ThemeStore& store);
    void drawList(const theme::ThemeStore& store);
    void drawDetails(theme::ThemeStore& store);
    void drawPaste(theme::ThemeStore& store);
    void drawDeleteConfirmation(theme::ThemeStore& store);
    void drawOverwriteConfirmation(theme::ThemeStore& store);
    void evaluatePaste(const theme::ThemeStore& store);
    void save(theme::ThemeStore& store);

    [[nodiscard]] const Row*                       selectedRow() const;
    [[nodiscard]] std::vector<theme::ThemeWarning> warningsOf(const theme::ThemeStore& store, const Row& row) const;

    bool             _openRequested      = false;
    bool             _confirmOpen        = false;
    bool             _openDeletePopup    = false;
    bool             _openOverwritePopup = false;
    std::string      _selected;
    theme::Mode      _selectedMode = theme::Mode::light;
    std::string      _pasteText;
    PasteStatus      _paste;
    std::vector<Row> _rows;
    std::uint64_t    _builtGeneration = 0U;
    bool             _built           = false;
    std::string      _deleteTitle;
};

} // namespace gr::od::components

#endif
