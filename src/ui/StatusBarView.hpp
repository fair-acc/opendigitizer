#ifndef OPENDIGITIZER_UI_STATUSBARVIEW_HPP
#define OPENDIGITIZER_UI_STATUSBARVIEW_HPP

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <gnuradio-4.0/BlockModel.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include "GraphSession.hpp"
#include "PaneBlocks.hpp"
#include "components/AutoHide.hpp"
#include "components/SaveToFile.hpp"

namespace gr::od {

struct StatusBarView {
    std::string version = "app/grc version";
    std::string versionDetails;

    PaneBlocks                 _blocks{gr::UICategory::StatusBar};
    float                      _blocksWidth = 0.f; // last frame's
    ImGuiSelectionBasicStorage _selectedRecords;

    std::optional<gr::log::Level> _levelFilter;
    std::string                   _messageFilter;
    int                           _selectionId = 0;

    components::SaveToFile _save{"log", "saveLog"};
    bool                   _logOpen = false;
    components::AutoHide   _autoHide;

    /// slides out of sight like the header's menus unless the log holds a warning or worse, its log is open, the pointer
    /// is near `hostBottom`, or `isAtHostBottom` is false; always shown without a call
    void updateShown(float hostBottom, bool isAtHostBottom);

    [[nodiscard]] float       hiddenFraction() const noexcept { return _autoHide.hidden; } // 0: in place, 1: out of sight
    [[nodiscard]] static bool isInfoDotLit(std::uint64_t latestInfoOrDebugNanos, std::uint64_t nowNanos) noexcept;

    [[nodiscard]] static ImVec2 calculateTrafficLightsPreferredSize();
    static void                 drawTrafficLights(ImVec2 screenPosition);
    [[nodiscard]] static ImVec2 calculateLogPreviewPreferredSize();
    /// @param region: area where the preview text is drawn and also the clip rect
    static void          drawLogPreview(const ImRect& region);
    [[nodiscard]] bool   hasBlocksForSession(const GraphSession& session) { return !_blocks.of(session).empty(); }
    [[nodiscard]] ImVec2 calculateBlocksPreferredSize() const noexcept;
    /// @returns the width used by the widgets drawn for the statusbar blocks
    float                drawBlocks(GraphSession* session, ImVec2 screenPosition);
    [[nodiscard]] ImVec2 calculateVersionTextPreferredSize() const;
    void                 drawVersionText(ImVec2 screenPosition) const;

    /// @param anchorRegion: intended to be the rect containing all the statusbar-related items in
    /// the application layout. the popup will open directly above this rect
    void drawLogPopup(const ImRect& anchorRegion);

    [[nodiscard]] std::string selectedOrAllAsText(const std::vector<gr::log::LogRecord>& records, bool selectedOnly) const;
};

} // namespace gr::od

#endif
