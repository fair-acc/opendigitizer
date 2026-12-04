#ifndef OPENDIGITIZER_UI_STATUSBARVIEW_HPP
#define OPENDIGITIZER_UI_STATUSBARVIEW_HPP

#include <array>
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
    float                      _blocksWidth = 0.f; // last frame's, of drawBlocks()
    ImGuiSelectionBasicStorage _selectedRecords;

    std::optional<gr::log::Level> _levelFilter;
    std::string                   _messageFilter;
    int                           _selectionId = 0;

    std::optional<SaveData> _saving;
    bool                    _logOpen = false;
    components::AutoHide    _autoHide;

    /// one of the dots which light up while the log holds records of their level
    struct LogLevelDot {
        const char*   id;
        bool          isLit;
        ImVec4        colour;
        std::uint64_t count;
    };

    /// slides out of sight like the header's menus unless the log holds a warning or worse, its log is open, or the pointer
    /// is near `hostBottom`; always shown without a call and in the LCARS theme
    void updateShown(float hostBottom);
    void draw(GraphSession* session); // nullptr: log only

    [[nodiscard]] float       height() const noexcept; // the bar and the item spacing above it, for the host to reserve
    [[nodiscard]] static bool isInfoDotLit(std::uint64_t latestInfoOrDebugNanos, std::uint64_t nowNanos) noexcept;

    /// errors, warnings and the other levels, in this order
    [[nodiscard]] static std::array<LogLevelDot, 3UZ>      logLevelDots();
    [[nodiscard]] static float                             logLevelDotRadius();
    static void                                            drawLogLevelDot(ImDrawList* drawList, ImVec2 centre, const LogLevelDot& dot);
    [[nodiscard]] static std::optional<gr::log::LogRecord> logPreviewRecord(); // the record the bar shows: the latest warning or worse
    [[nodiscard]] static std::string                       logPreviewText(const gr::log::LogRecord& record);

    /// opens the log popup, which drawLogPopup() then draws: both must be called inside the same ID scope
    static void        openLogPopup();
    void               drawLogPopup(ImVec2 barTopLeft, float barWidth); // above the bar
    void               drawBlocks(GraphSession* session);               // nullptr: none
    [[nodiscard]] bool hasBlocks(GraphSession& session);
    void               drawVersion();

    void drawLogLine(float width);
    void drawSavePopup();
    void openSavePopup(std::string text);
    void pollSaveResult();

    [[nodiscard]] bool        startSavePendingTextToFile();
    [[nodiscard]] std::string selectedOrAllAsText(const std::vector<gr::log::LogRecord>& records, bool selectedOnly) const;
};

} // namespace gr::od

#endif
