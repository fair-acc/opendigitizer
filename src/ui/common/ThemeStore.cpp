#include "ThemeStore.hpp"

#include <algorithm>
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

ThemeStore::ThemeStore(std::unique_ptr<ThemeBackend> backend, std::vector<std::string> reservedNames) : _backend(std::move(backend)) {
    for (const auto& name : reservedNames) {
        _reserved.push_back(themeKey(name));
    }
}

void ThemeStore::refresh() {
    _ready = false;
    _loading.clear();
    _expected     = _backend->listFiles();
    _pendingReads = _expected.size();
    for (const auto& file : _expected) {
        _backend->beginRead(file.fileName);
    }
    if (_pendingReads == 0UZ) {
        finishRefresh();
    }
}

void ThemeStore::update() {
    std::vector<ThemeBackend::ReadResult>  reads;
    std::vector<ThemeBackend::WriteResult> writes;
    _backend->poll(reads, writes);

    for (auto& read : reads) {
        if (_pendingReads > 0UZ) {
            --_pendingReads;
        }
        if (!read.text) {
            _messages.push_back(std::format("{}: cannot read: {}", read.fileName, read.text.error()));
        } else if (auto parsed = parseTheme(*read.text); !parsed) {
            _messages.push_back(std::format("{}: {}", read.fileName, parsed.error().line > 0UZ ? std::format("line {}: {}", parsed.error().line, parsed.error().message) : parsed.error().message));
        } else if (parsed->name.empty()) {
            _messages.push_back(std::format("{}: the theme has no name", read.fileName));
        } else {
            const auto info = std::ranges::find(_expected, read.fileName, &ThemeBackend::FileInfo::fileName);
            _loading.push_back(UserTheme{.displayName = parsed->name, .fileName = read.fileName, .modified = info == _expected.end() ? 0 : info->modified, .parsed = std::move(*parsed)});
        }
    }
    for (const auto& write : writes) {
        if (_pendingWrites > 0UZ) {
            --_pendingWrites;
        }
        if (write.error) {
            _messages.push_back(std::format("{}: cannot write: {}", write.fileName, *write.error));
        }
    }
    if (!_ready && !reads.empty() && _pendingReads == 0UZ) {
        finishRefresh();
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
        const bool taken = std::ranges::any_of(accepted, [&](const UserTheme& other) { return other.parsed.mode == candidate.parsed.mode && themeKey(other.displayName) == themeKey(candidate.displayName); });
        if (taken) {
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

std::vector<ThemeStore::Summary> ThemeStore::list() const {
    std::vector<Summary> result;
    for (const auto& theme : _themes) {
        auto it = std::ranges::find_if(result, [&](const Summary& summary) { return themeKey(summary.displayName) == themeKey(theme.displayName); });
        if (it == result.end()) {
            result.push_back(Summary{.displayName = theme.displayName});
            it = std::prev(result.end());
        }
        (theme.parsed.mode == Mode::dark ? it->hasDark : it->hasLight) = true;
        it->warningCount += theme.parsed.warnings.size();
    }
    std::ranges::sort(result, [](const Summary& a, const Summary& b) { return themeKey(a.displayName) < themeKey(b.displayName); });
    return result;
}

const ParsedTheme* ThemeStore::find(std::string_view name, Mode mode) const {
    const std::string wanted = themeKey(name);
    const auto        it     = std::ranges::find_if(_themes, [&](const UserTheme& theme) { return theme.parsed.mode == mode && themeKey(theme.displayName) == wanted; });
    return it == _themes.end() ? nullptr : &it->parsed;
}

std::string ThemeStore::displayNameFor(std::string_view name) const { return std::ranges::find(_reserved, themeKey(name)) != _reserved.end() ? std::format("{} (user)", name) : std::string(name); }

std::expected<ThemeStore::SaveResult, std::string> ThemeStore::save(std::string_view yaml) {
    auto parsed = parseTheme(yaml);
    if (!parsed) {
        return std::unexpected(parsed.error().line > 0UZ ? std::format("line {}: {}", parsed.error().line, parsed.error().message) : parsed.error().message);
    }
    if (parsed->name.empty()) {
        return std::unexpected("the theme needs a name: it is what the theme is listed under");
    }
    const std::string displayName = displayNameFor(parsed->name);
    const std::string fileName    = std::format("{}.{}.yaml", themeFileSlug(displayName), modeName(parsed->mode));
    const Mode        mode        = parsed->mode;

    const bool replaced = contains(displayName, mode);
    _themes.remove_if([&displayName, &mode](const UserTheme& theme) { return theme.parsed.mode == mode && themeKey(theme.displayName) == themeKey(displayName); });
    _themes.push_back(UserTheme{.displayName = displayName, .fileName = fileName, .modified = 0, .parsed = std::move(*parsed)});
    _backend->beginWrite(fileName, yaml);
    ++_pendingWrites;
    ++_generation;
    return SaveResult{.displayName = displayName, .replaced = replaced};
}

bool ThemeStore::remove(std::string_view displayName) {
    const std::string wanted  = themeKey(displayName);
    bool              removed = false;
    for (auto it = _themes.begin(); it != _themes.end();) {
        if (themeKey(it->displayName) != wanted) {
            ++it;
            continue;
        }
        if (!_backend->removeFile(it->fileName)) {
            _messages.push_back(std::format("{}: cannot delete the file", it->fileName));
        }
        it      = _themes.erase(it);
        removed = true;
    }
    if (removed) {
        ++_generation;
    }
    return removed;
}

} // namespace gr::od::theme
