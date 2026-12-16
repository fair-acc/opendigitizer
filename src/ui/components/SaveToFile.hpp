#ifndef OPENDIGITIZER_UI_COMPONENTS_SAVE_TO_FILE_HPP
#define OPENDIGITIZER_UI_COMPONENTS_SAVE_TO_FILE_HPP

#include <optional>
#include <string>

#include <gnuradio-4.0/algorithm/fileio/FileIo.hpp>

namespace gr::od::components {

/**
 * Saves a text to a file. In the browser it is downloaded; natively a popup asks for the path and, when the file exists, for confirmation.
 * open() requests it; draw() runs every frame, from the ID scope that holds the popup, and reports the outcome as a notification.
 */
class SaveToFile {
public:
    /// `what`: what is saved, as the notification says it ("theme"); `id`: unique among the popups of one ID scope
    SaveToFile(std::string what, std::string id);

    void open(std::string text, std::string fileName);
    void draw();
    /// completes a finished write and reports it; draw() does so too, but a host that stops drawing while a save runs polls
    void poll();

    /// whether a popup of this saver is open, so that the host does not also handle the Escape that cancels it
    [[nodiscard]] bool isOpen() const;
    /// a save is asked for or running: its popup is open, or its file is being written
    [[nodiscard]] bool isActive() const { return _saving.has_value(); }
    [[nodiscard]] bool isSaving() const { return _saving && _saving->writer.has_value(); }

private:
    struct Pending {
        std::string                                  text;
        std::string                                  path;
        std::optional<gr::algorithm::fileio::Writer> writer;
    };

    [[nodiscard]] bool start();

    std::string            _what;
    std::string            _id;
    std::string            _popupId;
    std::string            _overwritePopupId;
    std::string            _pathInputId;
    std::optional<Pending> _saving;
    [[maybe_unused]] bool  _openRequested = false;
};

} // namespace gr::od::components

#endif
