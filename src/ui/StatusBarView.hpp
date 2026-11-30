#ifndef OPENDIGITIZER_UI_STATUSBARVIEW_HPP
#define OPENDIGITIZER_UI_STATUSBARVIEW_HPP

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <gnuradio-4.0/BlockModel.hpp>
#include <gnuradio-4.0/algorithm/fileio/FileIo.hpp>

#include <imgui.h>

#include "GraphSession.hpp"
#include "PaneBlocks.hpp"
#include "components/AutoHide.hpp"

namespace gr::od {

struct StatusBarView {
    struct SaveData {
        std::string                                  pendingText;
        std::string                                  path;
        std::string                                  writerPath;
        std::optional<gr::algorithm::fileio::Writer> writer;
    };

    std::string version = "app/grc version";
    std::string versionDetails;

    PaneBlocks                 _blocks{gr::UICategory::StatusBar};
    float                      _blocksWidth = 0.f; // last frame's
    ImGuiSelectionBasicStorage _selectedRecords;

    std::optional<gr::log::Level> _levelFilter;
    std::string                   _messageFilter;
    int                           _selectionId = 0;

    std::optional<SaveData> _saving;
    bool                    _logOpen = false;
    components::AutoHide    _autoHide;

    /// slides out of sight like the header's menus unless the log holds a warning or worse, its log is open, or the pointer
    /// is near `hostBottom`; always shown without a call
    void updateShown(float hostBottom);
    void draw(GraphSession* session); // nullptr: log only

    [[nodiscard]] float       height() const noexcept; // the bar and the item spacing above it, for the host to reserve
    [[nodiscard]] static bool isInfoDotLit(std::uint64_t latestInfoOrDebugNanos, std::uint64_t nowNanos) noexcept;

    void drawLogLine(float width);
    void drawLogPopup();
    void drawSavePopup();
    void openSavePopup(std::string text);
    void pollSaveResult();

    [[nodiscard]] bool        startSavePendingTextToFile();
    [[nodiscard]] std::string selectedOrAllAsText(const std::vector<gr::log::LogRecord>& records, bool selectedOnly) const;
};

} // namespace gr::od

#endif
