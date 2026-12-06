#ifndef OPENDIGITIZER_UI_FILEIO_THEME_BACKEND_H
#define OPENDIGITIZER_UI_FILEIO_THEME_BACKEND_H

#include "ThemeStore.hpp"

#include <gnuradio-4.0/algorithm/fileio/FileIo.hpp>

#include <filesystem>
#include <vector>

namespace gr::od::theme {

class FileIoThemeBackend final : public ThemeBackend {
public:
    // native: $XDG_CONFIG_HOME/opendigitizer/themes, else $HOME/.config/opendigitizer/themes; WASM: /themes. Empty when there is none.
    [[nodiscard]] static std::filesystem::path defaultDirectory();

    explicit FileIoThemeBackend(std::filesystem::path directory) : _directory(std::move(directory)) {}

    [[nodiscard]] std::vector<FileInfo> listFiles() override;
    void                                beginRead(std::string_view fileName) override;
    void                                beginWrite(std::string_view fileName, std::string_view text) override;
    [[nodiscard]] bool                  removeFile(std::string_view fileName) override;
    void                                poll(std::vector<ReadResult>& reads, std::vector<WriteResult>& writes) override;

private:
    struct PendingRead {
        std::string                   fileName;
        gr::algorithm::fileio::Reader reader;
        std::string                   text;
        std::optional<std::string>    error;
    };
    struct PendingWrite {
        std::string                   fileName;
        std::vector<std::uint8_t>     bytes;
        gr::algorithm::fileio::Writer writer;
    };

    [[nodiscard]] std::string uriOf(std::string_view fileName) const;

    std::filesystem::path     _directory;
    std::vector<PendingRead>  _reads;
    std::vector<PendingWrite> _writes;
    std::vector<ReadResult>   _failedToStart;
    std::vector<WriteResult>  _failedWrites;
};

} // namespace gr::od::theme

#endif
