#include "FileIoThemeBackend.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <format>

namespace gr::od::theme {

namespace {
constexpr std::size_t kChunkBytes = 64UZ * 1024UZ;

[[nodiscard]] bool isThemeFile(const std::filesystem::path& path) {
    const std::string extension = path.extension().string();
    return extension == ".yaml" || extension == ".yml";
}
} // namespace

std::filesystem::path FileIoThemeBackend::defaultDirectory() {
#ifdef __EMSCRIPTEN__
    return "/themes";
#else
    if (const char* config = std::getenv("XDG_CONFIG_HOME"); config != nullptr && *config != '\0') {
        return std::filesystem::path(config) / "opendigitizer" / "themes";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        return std::filesystem::path(home) / ".config" / "opendigitizer" / "themes";
    }
    return {};
#endif
}

std::string FileIoThemeBackend::uriOf(std::string_view fileName) const { return std::format("file:{}", (_directory / fileName).generic_string()); }

std::vector<ThemeBackend::FileInfo> FileIoThemeBackend::listFiles() {
    std::vector<FileInfo> result;
    std::error_code       error;
    if (_directory.empty() || !std::filesystem::is_directory(_directory, error)) {
        return result;
    }
    for (std::filesystem::directory_iterator it(_directory, error), end; !error && it != end; it.increment(error)) {
        if (!it->is_regular_file(error) || !isThemeFile(it->path())) {
            continue;
        }
        const auto modified = std::filesystem::last_write_time(it->path(), error);
        result.push_back(FileInfo{.fileName = it->path().filename().string(), .modified = error ? 0 : std::chrono::duration_cast<std::chrono::milliseconds>(modified.time_since_epoch()).count()});
        error.clear();
    }
    return result;
}

void FileIoThemeBackend::beginRead(std::string_view fileName) {
    gr::algorithm::fileio::ReaderConfig config;
    config.chunkBytes = kChunkBytes;
    if (auto reader = gr::algorithm::fileio::readAsync(uriOf(fileName), config); !reader) {
        _failedToStart.push_back(ReadResult{.fileName = std::string(fileName), .text = std::unexpected(reader.error().message)});
        return;
    } else {
        _reads.push_back(PendingRead{.fileName = std::string(fileName), .reader = std::move(*reader), .text = {}, .error = std::nullopt});
    }
}

void FileIoThemeBackend::beginWrite(std::string_view fileName, std::string_view text) {
    PendingWrite pending{.fileName = std::string(fileName), .bytes = std::vector<std::uint8_t>(text.begin(), text.end()), .writer = {}};
    if (auto writer = gr::algorithm::fileio::writeAsync(uriOf(fileName), pending.bytes); !writer) {
        _failedWrites.push_back(WriteResult{.fileName = std::string(fileName), .error = writer.error().message});
        return;
    } else {
        pending.writer = std::move(*writer);
        _writes.push_back(std::move(pending));
    }
}

bool FileIoThemeBackend::removeFile(std::string_view fileName) {
    std::error_code error;
    std::filesystem::remove(_directory / fileName, error);
    return !error;
}

void FileIoThemeBackend::poll(std::vector<ReadResult>& reads, std::vector<WriteResult>& writes) {
    for (auto& failed : _failedToStart) {
        reads.push_back(std::move(failed));
    }
    _failedToStart.clear();
    for (auto& failed : _failedWrites) {
        writes.push_back(std::move(failed));
    }
    _failedWrites.clear();

    for (auto it = _reads.begin(); it != _reads.end();) {
        bool finished = false;
        bool received = true;
        while (received && !finished) {
            received = false;
            it->reader.poll(
                [&](const gr::algorithm::fileio::Reader::PollResult& result) {
                    received = true;
                    finished = result.isFinal;
                    if (!result.data) {
                        it->error = result.data.error().message;
                    } else {
                        it->text.append(reinterpret_cast<const char*>(result.data->data()), result.data->size());
                    }
                },
                kChunkBytes, false);
        }
        if (!finished) {
            ++it;
            continue;
        }
        reads.push_back(ReadResult{.fileName = it->fileName, .text = it->error ? std::expected<std::string, std::string>(std::unexpected(*it->error)) : std::expected<std::string, std::string>(std::move(it->text))});
        it = _reads.erase(it);
    }

    for (auto it = _writes.begin(); it != _writes.end();) {
        if (!it->writer.finished()) {
            ++it;
            continue;
        }
        const auto result = it->writer.result();
        writes.push_back(WriteResult{.fileName = it->fileName, .error = result ? std::nullopt : std::optional<std::string>(result.error().message)});
        it = _writes.erase(it);
    }
}

} // namespace gr::od::theme
