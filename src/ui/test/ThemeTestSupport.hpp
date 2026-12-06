#ifndef OPENDIGITIZER_TEST_THEME_TEST_SUPPORT_HPP
#define OPENDIGITIZER_TEST_THEME_TEST_SUPPORT_HPP

#include "common/ThemeStore.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace gr::od::test {

/// a ThemeBackend over a map. Reads and writes complete when poll() is called, or only on release() with `hold` set.
class MemoryThemeBackend final : public gr::od::theme::ThemeBackend {
public:
    std::map<std::string, std::string, std::less<>> files;
    std::map<std::string, std::int64_t>             modified;

    bool failWrites  = false;
    bool failRemoves = false;
    bool hold        = false; ///< completed reads and writes are delivered only after release()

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
        const auto it = files.find(std::string(fileName));
        _reads.push_back(ReadResult{.fileName = std::string(fileName), .text = it == files.end() ? std::expected<std::string, std::string>(std::unexpected("no such file")) : std::expected<std::string, std::string>(it->second)});
    }
    void beginWrite(std::string_view fileName, std::string_view text) override {
        if (failWrites) {
            _writes.push_back(WriteResult{.fileName = std::string(fileName), .error = "disk full"});
            return;
        }
        put(std::string(fileName), std::string(text));
        _writes.push_back(WriteResult{.fileName = std::string(fileName), .error = std::nullopt});
    }
    [[nodiscard]] bool removeFile(std::string_view fileName) override {
        if (failRemoves) {
            return false;
        }
        modified.erase(std::string(fileName));
        return files.erase(std::string(fileName)) > 0UZ;
    }
    void poll(std::vector<ReadResult>& reads, std::vector<WriteResult>& writes) override {
        if (hold) {
            return;
        }
        for (auto& read : _reads) {
            reads.push_back(std::move(read));
        }
        _reads.clear();
        for (auto& write : _writes) {
            writes.push_back(std::move(write));
        }
        _writes.clear();
    }

private:
    std::vector<ReadResult>  _reads;
    std::vector<WriteResult> _writes;
    std::int64_t             _clock = 0;
};

constexpr const char* kSampleLight = R"(schema: 1
name: Sample
mode: light
colors:
  window:
    clear: "#112233"
)";

constexpr const char* kSampleDark = R"(schema: 1
name: Sample
mode: dark
colors:
  window:
    clear: "#445566"
)";

} // namespace gr::od::test

#endif
