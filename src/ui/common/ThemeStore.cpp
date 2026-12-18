#include "ThemeStore.hpp"

#include <gnuradio-4.0/YamlPmt.hpp>

#include <algorithm>
#include <cassert>
#include <cctype>
#include <format>

namespace gr::od::theme {

std::string themeFileSlug(std::string_view name) {
    std::string slug;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) != 0) {
            slug.push_back(static_cast<char>(std::tolower(u)));
        } else if (!slug.empty() && slug.back() != '-') {
            slug.push_back('-');
        }
    }
    while (!slug.empty() && slug.back() == '-') {
        slug.pop_back();
    }
    return slug.empty() ? std::string("theme") : slug;
}

namespace {
[[nodiscard]] std::optional<ThemeSelection> parseSelection(std::string_view yaml) {
    const auto document = gr::pmt::yaml::deserialize(yaml);
    if (!document) {
        return std::nullopt;
    }
    const std::string name = document->value_or<std::string>("name", {});
    const std::string mode = document->value_or<std::string>("mode", {});
    if (name.empty() || (mode != modeName(Mode::Light) && mode != modeName(Mode::Dark))) {
        return std::nullopt;
    }
    return ThemeSelection{.name = name, .mode = mode == modeName(Mode::Dark) ? Mode::Dark : Mode::Light};
}
} // namespace

bool isThemeSource(std::string_view setting) { return setting.contains("://") || setting.ends_with(".yaml") || setting.ends_with(".yml"); }

ThemeStore::ThemeStore(std::unique_ptr<ThemeBackend> backend, const std::vector<std::string>& reservedNames, std::span<const KeyInfo> schema) : _backend(std::move(backend)), _schema(schema) {
    for (const auto& name : reservedNames) {
        _reserved.push_back(themeKey(name));
    }
}

void ThemeStore::refresh() {
    if (_pendingWrites > 0UZ) {
        _refreshRequested = true;
        return;
    }
    if (!_ready && !_expected.empty()) {
        return;
    }
    _ready = false;
    _loading.clear();
    _expected = _backend->listFiles();
    for (const auto& file : _expected) {
        _backend->beginRead(file.fileName);
    }
    if (_expected.empty()) {
        finishRefresh();
    }
}

std::optional<ParsedTheme> ThemeStore::parseRead(const ThemeBackend::ReadResult& read) {
    auto parsed = read.text ? parseNamedTheme(*read.text, _schema) : std::unexpected(std::format("cannot read: {}", read.text.error()));
    if (!parsed) {
        _messages.push_back(std::format("{}: {}", read.fileName, parsed.error()));
        return std::nullopt;
    }
    resolveLayoutPathsAgainstDocument(*parsed, _backend->uriOf(read.fileName));
    return std::move(*parsed);
}

void ThemeStore::update() {
    std::vector<ThemeBackend::ReadResult>  reads;
    std::vector<ThemeBackend::WriteResult> writes;
    _backend->poll(reads, writes);

    bool refreshRead = false;
    for (auto& read : reads) {
        if (read.fileName == kThemeSelectionFileName) {
            std::erase_if(_expected, [](const ThemeBackend::FileInfo& file) { return file.fileName == kThemeSelectionFileName; });
            refreshRead          = true;
            _rememberedSelection = read.text ? parseSelection(*read.text) : std::nullopt;
            if (!_rememberedSelection) {
                _messages.push_back(std::format("{}: not a theme selection (ignored)", read.fileName));
            }
            continue;
        }
        if (const auto pending = std::ranges::find(_externalPending, read.fileName); pending != _externalPending.end()) {
            _externalPending.erase(pending);
            if (auto parsed = parseRead(read)) {
                _external.push_back(UserTheme{.displayName = displayNameFor(parsed->name), .fileName = read.fileName, .modified = 0, .parsed = std::move(*parsed), .duplicateFiles = {}});
                ++_generation;
            }
            continue;
        }
        const auto info = std::ranges::find(_expected, read.fileName, &ThemeBackend::FileInfo::fileName);
        if (info == _expected.end()) {
            if (!read.text) {
                _messages.push_back(std::format("{}: {}", read.fileName, read.text.error()));
            }
            continue;
        }
        refreshRead                 = true;
        const std::int64_t modified = info->modified;
        _expected.erase(info);
        if (auto parsed = parseRead(read)) {
            _loading.push_back(UserTheme{.displayName = parsed->name, .fileName = read.fileName, .modified = modified, .parsed = std::move(*parsed), .duplicateFiles = {}});
        }
    }
    for (const auto& write : writes) {
        assert(_pendingWrites > 0UZ);
        --_pendingWrites;
        if (write.error) {
            _messages.push_back(std::format("{}: cannot write: {}", write.fileName, *write.error));
        }
    }
    if (!_ready && refreshRead && _expected.empty()) {
        finishRefresh();
    }
    if (_refreshRequested && _pendingWrites == 0UZ) {
        _refreshRequested = false;
        refresh();
    }
}

void ThemeStore::finishRefresh() {
    for (auto& candidate : _loading) {
        candidate.displayName = displayNameFor(candidate.parsed.name);
        if (candidate.displayName != candidate.parsed.name) {
            _messages.push_back(std::format("{}: '{}' is a bundled theme, listed as '{}'", candidate.fileName, candidate.parsed.name, candidate.displayName));
        }
    }
    // newest file wins when several supply the same cell
    _loading.sort([](const UserTheme& a, const UserTheme& b) { return a.modified != b.modified ? a.modified > b.modified : a.fileName > b.fileName; });
    std::list<UserTheme> accepted;
    for (auto& candidate : _loading) {
        const auto existing = std::ranges::find_if(accepted, [&](const UserTheme& other) { return other.parsed.mode == candidate.parsed.mode && themeKey(other.displayName) == themeKey(candidate.displayName); });
        if (existing != accepted.end()) {
            existing->duplicateFiles.push_back(candidate.fileName);
            _messages.push_back(std::format("{}: ignored, a newer file already supplies the {} mode of '{}'", candidate.fileName, modeName(candidate.parsed.mode), candidate.displayName));
        } else {
            accepted.push_back(std::move(candidate));
        }
    }
    _loading.clear();
    _themes = std::move(accepted);
    _ready  = true;
    ++_generation;
}

void ThemeStore::loadExternal(const std::string& source) {
    _externalPending.push_back(source);
    _backend->beginRead(source);
}

bool ThemeStore::isLoadingExternal(std::string_view source) const { return std::ranges::find(_externalPending, source) != _externalPending.end(); }

std::optional<std::string> ThemeStore::externalThemeName(std::string_view source) const {
    const auto it = std::ranges::find(_external, source, &UserTheme::fileName);
    return it == _external.end() ? std::nullopt : std::optional<std::string>(it->displayName);
}

std::vector<ThemeEntry> ThemeStore::list() const {
    std::vector<ThemeEntry> result;
    const auto              add = [&result](const UserTheme& theme) {
        auto it = std::ranges::find_if(result, [&](const ThemeEntry& entry) { return themeKey(entry.name) == themeKey(theme.displayName); });
        if (it == result.end()) {
            result.push_back(ThemeEntry{.name = theme.displayName});
            it = std::prev(result.end());
        }
        (theme.parsed.mode == Mode::Dark ? it->dark : it->light) = &theme.parsed;
    };
    std::ranges::for_each(_themes, add);
    std::ranges::for_each(_external, add);
    std::ranges::sort(result, [](const ThemeEntry& a, const ThemeEntry& b) { return themeKey(a.name) < themeKey(b.name); });
    return result;
}

const ParsedTheme* ThemeStore::find(std::string_view name, Mode mode) const {
    const std::string wanted  = themeKey(name);
    const auto        matches = [&](const UserTheme& theme) { return theme.parsed.mode == mode && themeKey(theme.displayName) == wanted; };
    if (const auto it = std::ranges::find_if(_themes, matches); it != _themes.end()) {
        return &it->parsed;
    }
    const auto external = std::ranges::find_if(_external, matches);
    return external == _external.end() ? nullptr : &external->parsed;
}

std::string ThemeStore::displayNameFor(std::string_view name) const {
    const std::string key = themeKey(name);
    for (const auto& reserved : _reserved) {
        if (!key.starts_with(reserved)) {
            continue;
        }
        std::string_view suffix = std::string_view(key).substr(reserved.size());
        while (suffix.starts_with("(user)")) {
            suffix.remove_prefix(std::string_view("(user)").size());
        }
        if (suffix.empty()) {
            return std::format("{} (user)", name);
        }
    }
    return std::string(name);
}

std::expected<ThemeStore::SaveResult, std::string> ThemeStore::save(std::string_view yaml) {
    if (!_ready) {
        return std::unexpected("themes are still loading; try saving again once they are ready");
    }
    auto parsed = parseNamedTheme(yaml, _schema);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    const std::string displayName = displayNameFor(parsed->name);
    const Mode        mode        = parsed->mode;
    const auto        existing    = std::ranges::find_if(_themes, [&](const UserTheme& theme) { return theme.parsed.mode == mode && themeKey(theme.displayName) == themeKey(displayName); });
    std::string       fileName;
    if (existing != _themes.end()) {
        fileName = existing->fileName;
    } else {
        constexpr std::size_t kMaxSlugBytes = 64UZ;
        const std::string     slug          = themeFileSlug(displayName).substr(0UZ, kMaxSlugBytes);
        const auto            files         = _backend->listFiles();
        const auto            occupied      = [&](std::string_view candidate) {
            const bool onDisk = std::ranges::find(files, candidate, &ThemeBackend::FileInfo::fileName) != files.end();
            const bool queued = std::ranges::find(_themes, candidate, &UserTheme::fileName) != _themes.end();
            return onDisk || queued;
        };
        fileName = std::format("{}.{}.yaml", slug, modeName(mode));
        for (std::size_t suffix = 2UZ; occupied(fileName); ++suffix) {
            fileName = std::format("{}-{}.{}.yaml", slug, suffix, modeName(mode));
        }
    }
    resolveLayoutPathsAgainstDocument(*parsed, _backend->uriOf(fileName));
    const bool replaced = contains(displayName, mode);
    if (existing != _themes.end()) {
        existing->displayName = displayName;
        existing->parsed      = std::move(*parsed);
    } else {
        _themes.push_back(UserTheme{.displayName = displayName, .fileName = fileName, .modified = 0, .parsed = std::move(*parsed), .duplicateFiles = {}});
    }
    ++_pendingWrites;
    _backend->beginWrite(fileName, yaml);
    ++_generation;
    return SaveResult{.displayName = displayName, .replaced = replaced};
}

void ThemeStore::rememberSelection(const ThemeSelection& selection) {
    if (_rememberedSelection == selection) {
        return;
    }
    _rememberedSelection = selection;
    gr::property_map document;
    std::ignore = document.insert_or_assign("name", selection.name);
    std::ignore = document.insert_or_assign("mode", std::string(modeName(selection.mode)));
    ++_pendingWrites;
    _backend->beginWrite(kThemeSelectionFileName, gr::pmt::yaml::serialize(document));
}

bool ThemeStore::remove(std::string_view displayName) {
    const std::string wanted  = themeKey(displayName);
    bool              removed = false;
    bool              failed  = false;
    for (auto it = _themes.begin(); it != _themes.end();) {
        if (themeKey(it->displayName) != wanted) {
            ++it;
            continue;
        }
        std::erase_if(it->duplicateFiles, [this](const std::string& fileName) {
            if (_backend->removeFile(fileName)) {
                return true;
            }
            _messages.push_back(std::format("{}: cannot delete the file", fileName));
            return false;
        });
        if (!it->duplicateFiles.empty() || !_backend->removeFile(it->fileName)) {
            _messages.push_back(std::format("{}: cannot delete the theme", it->fileName));
            failed = true;
            ++it;
            continue;
        }
        it      = _themes.erase(it);
        removed = true;
    }
    if (removed) {
        ++_generation;
    }
    return removed && !failed;
}

} // namespace gr::od::theme
