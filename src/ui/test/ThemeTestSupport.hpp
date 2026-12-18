#ifndef OPENDIGITIZER_TEST_THEME_TEST_SUPPORT_HPP
#define OPENDIGITIZER_TEST_THEME_TEST_SUPPORT_HPP

#include "common/ThemeStore.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace gr::od::test {

struct TemporaryDirectory {
    std::filesystem::path path;

    TemporaryDirectory() {
        // NOSONAR: mkdtemp atomically creates a private directory with mode 0700.
        std::string pattern = (std::filesystem::temp_directory_path() / "opendigitizer-theme-XXXXXX").string();
        if (const char* directory = ::mkdtemp(pattern.data()); directory != nullptr) {
            path = directory;
        } else {
            std::perror("cannot create private test directory");
            std::abort();
        }
    }
    TemporaryDirectory(const TemporaryDirectory&)            = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    ~TemporaryDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

/// a ThemeBackend over a map. Reads and writes complete when poll() is called, or only on release() with `hold` set.
class MemoryThemeBackend final : public gr::od::theme::ThemeBackend {
public:
    std::map<std::string, std::string, std::less<>>  files;
    std::map<std::string, std::int64_t, std::less<>> modified;
    std::map<std::string, std::string, std::less<>>  external; ///< readable, but not listed: documents outside the themes directory

    bool                    failWrites  = false;
    bool                    failRemoves = false;
    bool                    hold        = false; ///< completed reads and writes are delivered only after release()
    std::size_t             readLimit   = std::numeric_limits<std::size_t>::max();
    std::vector<ReadResult> notices;

    void put(const std::string& fileName, std::string text) {
        files[fileName]    = std::move(text);
        modified[fileName] = ++_clock;
    }
    void release() { hold = false; }

    [[nodiscard]] std::vector<FileInfo> listFiles() override {
        std::vector<FileInfo> result;
        for (const auto& [name, text] : files) {
            result.emplace_back(name, modified[name]);
        }
        return result;
    }
    void beginRead(std::string_view fileName) override {
        const std::string name(fileName);
        ReadResult        result{.fileName = name, .text = std::unexpected("no such file")};
        if (const auto listed = files.find(name); listed != files.end()) {
            result.text = listed->second;
        } else if (const auto outside = external.find(name); outside != external.end()) {
            result.text = outside->second;
        }
        _reads.push_back(std::move(result));
    }
    void beginWrite(std::string_view fileName, std::string_view text) override {
        if (failWrites) {
            _writes.push_back(WriteResult{.fileName = std::string(fileName), .error = "disk full"});
            return;
        }
        _pendingWrites.emplace_back(fileName, text);
        _writes.push_back(WriteResult{.fileName = std::string(fileName), .error = std::nullopt});
    }
    [[nodiscard]] bool removeFile(std::string_view fileName) override {
        if (failRemoves || std::ranges::any_of(_pendingWrites, [fileName](const auto& write) { return write.first == fileName; })) {
            return false;
        }
        modified.erase(std::string(fileName));
        return files.erase(std::string(fileName)) > 0UZ;
    }
    void poll(std::vector<ReadResult>& reads, std::vector<WriteResult>& writes) override {
        for (auto& notice : notices) {
            reads.push_back(std::move(notice));
        }
        notices.clear();
        if (hold) {
            return;
        }
        const std::size_t count = std::min(readLimit, _reads.size());
        for (std::size_t i = 0UZ; i < count; ++i) {
            reads.push_back(std::move(_reads[i]));
        }
        _reads.erase(_reads.begin(), _reads.begin() + static_cast<std::ptrdiff_t>(count));
        for (auto& [fileName, text] : _pendingWrites) {
            put(fileName, std::move(text));
        }
        _pendingWrites.clear();
        for (auto& write : _writes) {
            writes.push_back(std::move(write));
        }
        _writes.clear();
    }

private:
    std::vector<ReadResult>                          _reads;
    std::vector<WriteResult>                         _writes;
    std::vector<std::pair<std::string, std::string>> _pendingWrites;
    std::int64_t                                     _clock = 0;
};

constexpr const char* kSampleLight = R"(schema: 1
name: Sample
mode: light
palette:
  window:
    clear: "#112233"
)";

constexpr const char* kSampleDark = R"(schema: 1
name: Sample
mode: dark
palette:
  window:
    clear: "#445566"
)";

} // namespace gr::od::test

#endif
