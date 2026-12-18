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

    /// held in place by a pending warning, the open log, the pointer near `hostBottom`, or `isAtHostBottom` false
    void updateShown(float hostBottom, bool isAtHostBottom);

    [[nodiscard]] float       hiddenFraction() const noexcept { return _autoHide.hidden; } // 0: in place, 1: out of sight
    [[nodiscard]] static bool isInfoDotLit(std::uint64_t latestInfoOrDebugNanos, std::uint64_t nowNanos) noexcept;
    [[nodiscard]] static bool isWarningPending(std::uint64_t warningNanos, std::uint64_t nowNanos) noexcept;

    [[nodiscard]] static ImVec2 calculateTrafficLightsPreferredSize();
    static void                 drawTrafficLights(ImVec2 screenPosition);
    [[nodiscard]] static ImVec2 calculateLogPreviewPreferredSize();
    static void                 drawLogPreview(const ImRect& region);
    [[nodiscard]] bool          hasBlocksForSession(const GraphSession& session) { return !_blocks.of(session).empty(); }
    [[nodiscard]] ImVec2        calculateBlocksPreferredSize() const noexcept;
    float                       drawBlocks(GraphSession* session, ImVec2 screenPosition);
    [[nodiscard]] ImVec2        calculateVersionTextPreferredSize() const;
    void                        drawVersionText(ImVec2 screenPosition) const;

    void drawLogPopup(const ImRect& anchorRegion);

    [[nodiscard]] std::string selectedOrAllAsText(const std::vector<gr::log::LogRecord>& records, bool selectedOnly) const;
};

} // namespace gr::od

#endif
