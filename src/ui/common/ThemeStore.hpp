#ifndef OPENDIGITIZER_UI_THEME_STORE_H
#define OPENDIGITIZER_UI_THEME_STORE_H

#include "Theme.hpp"

#include <cstdint>
#include <expected>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gr::od::theme {

/**
 * Where user themes are kept, one YAML document per theme and mode (`<slug>.<mode>.yaml`).
 * Reads and writes are asynchronous: begin*() starts the work, poll() hands back what has completed since the last call.
 * It never blocks, so it can be driven once per frame, also on the WASM main thread.
 */
class ThemeBackend {
public:
    struct FileInfo {
        std::string  fileName;
        std::int64_t modified = 0; ///< any monotonic stamp, larger is newer
    };
    struct ReadResult {
        std::string                             fileName;
        std::expected<std::string, std::string> text;
    };
    struct WriteResult {
        std::string                fileName;
        std::optional<std::string> error;
    };

    virtual ~ThemeBackend() = default;

    [[nodiscard]] virtual std::vector<FileInfo> listFiles() = 0;

    virtual void               beginRead(std::string_view fileName)                                   = 0;
    virtual void               beginWrite(std::string_view fileName, std::string_view text)           = 0;
    [[nodiscard]] virtual bool removeFile(std::string_view fileName)                                  = 0;
    virtual void               poll(std::vector<ReadResult>& reads, std::vector<WriteResult>& writes) = 0;
};

/**
 * The user's themes: a cache over a ThemeBackend, loaded by refresh() and completed by update() (call it every frame).
 *  - A theme is its `name:`; each file supplies one (name, mode) cell.
 *  - A name that is a bundled theme's name is listed as "<name> (user)", a bundled theme always wins.
 *  - Two files for the same cell: the newest one wins.
 *  - Nothing is ever fatal: unreadable or invalid files are reported in messages().
 */
class ThemeStore {
public:
    struct SaveResult {
        std::string displayName; ///< the name it is listed under
        bool        replaced = false;
    };

    /// `reservedNames`: the bundled themes' names
    ThemeStore(std::unique_ptr<ThemeBackend> backend, const std::vector<std::string>& reservedNames);

    void refresh();
    void update();

    [[nodiscard]] bool          isReady() const noexcept { return _ready; }
    [[nodiscard]] std::uint64_t generation() const noexcept { return _generation; }

    [[nodiscard]] std::vector<ThemeEntry> list() const;
    [[nodiscard]] const ParsedTheme*      find(std::string_view name, Mode mode) const;
    [[nodiscard]] std::string             displayNameFor(std::string_view name) const;
    [[nodiscard]] bool                    contains(std::string_view displayName, Mode mode) const { return find(displayName, mode) != nullptr; }

    [[nodiscard]] std::expected<SaveResult, std::string> save(std::string_view yaml);
    bool                                                 remove(std::string_view displayName);

    /// reads a theme document from a file path or URL; the theme is listed and found like a user theme but is never written or deleted.
    /// Complete once isLoadingExternal() is false: externalThemeName() then holds its name, or messages() the reason it failed.
    void                                     loadExternal(const std::string& source);
    [[nodiscard]] bool                       isLoadingExternal(std::string_view source) const;
    [[nodiscard]] std::optional<std::string> externalThemeName(std::string_view source) const;

    [[nodiscard]] const std::vector<std::string>& messages() const noexcept { return _messages; }

private:
    struct UserTheme {
        std::string              displayName;
        std::string              fileName;
        std::int64_t             modified = 0;
        ParsedTheme              parsed;
        std::vector<std::string> duplicateFiles;
    };

    void                       finishRefresh();
    std::optional<ParsedTheme> parseRead(const ThemeBackend::ReadResult& read); ///< the theme, or a message why not

    std::unique_ptr<ThemeBackend>       _backend;
    std::vector<std::string>            _reserved;
    std::list<UserTheme>                _themes;
    std::list<UserTheme>                _loading;
    std::list<UserTheme>                _external;
    std::vector<std::string>            _externalPending;
    std::vector<ThemeBackend::FileInfo> _expected;
    std::size_t                         _pendingWrites    = 0UZ;
    bool                                _refreshRequested = false;
    bool                                _ready            = false;
    std::uint64_t                       _generation       = 0U;
    std::vector<std::string>            _messages;
};

/// a theme setting that is a theme document (a file path or URL), not the name of a theme
[[nodiscard]] bool isThemeSource(std::string_view setting);

[[nodiscard]] std::string themeFileSlug(std::string_view name);

} // namespace gr::od::theme

#endif
