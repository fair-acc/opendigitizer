#ifndef OPENDIGITIZER_UI_GRAPHPREVIEW_HPP
#define OPENDIGITIZER_UI_GRAPHPREVIEW_HPP

#include "GraphModel.hpp"
#include "common/LookAndFeel.hpp"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gr {
class PluginLoader;
}

namespace gr::od {

/// this describes the ways graph previews can display signals. this should not be confused with a chart *type* which refers to things like XYChart, SpectrumPlot, etc.
enum class GraphPreviewChartKind { Time, Frequency, Spectrogram, Complex };

enum class GraphPreviewBlockRole { Fft, Sink };

inline constexpr std::string_view kGraphPreviewIdUiConstraintsKey          = "graph_preview";
inline constexpr std::string_view kGraphPreviewRoleUiConstraintsKey        = "graph_preview_role";
inline constexpr std::string_view kGraphPreviewSourceBlockUiConstraintsKey = "graph_preview_source_block";
inline constexpr std::string_view kGraphPreviewSourcePortUiConstraintsKey  = "graph_preview_source_port";

inline constexpr const char* kGraphPreviewContextMenuId = "graph_preview_ctx_menu";
inline constexpr const char* kGraphPreviewCloseMenuItem = "Close preview";
inline constexpr const char* kGraphPreviewDockWindowId  = "##graphPreviewDock";

namespace detail {

/// this struct describes the hidden blocks and edges which need to exist to display a graph preview
struct GraphPreviewNeededBlockDescription {
    std::optional<std::string> fftBlockType; // between the previewed port and the sink
    std::string                sinkBlockType;
    bool                       hasImaginarySink = false;

    bool operator==(const GraphPreviewNeededBlockDescription&) const = default;

    /// @param sinkName: the fft is named after it with a suffix, and both names are made unique
    void makeEmplaceRequests(UiGraphModel& graphModel, const UiGraphBlock& target, const UiGraphPort& source, std::uint64_t graphPreviewId, std::string_view sinkName) const;

    /// figure out what blocks and edgees need to exist for a given chart kind on the given port
    /// @returns null if the given chart mode cannot display the output signal type of the given source port
    [[nodiscard]] static std::optional<GraphPreviewNeededBlockDescription> create(GraphPreviewChartKind kind, std::string_view sourcePortType);
};

[[nodiscard]] std::string_view chartTypeForPreviewChartKind(GraphPreviewChartKind kind);

/// the chart kind a new preview of a port of the given type starts with
[[nodiscard]] GraphPreviewChartKind defaultChartKindForPortType(std::string_view portType);

[[nodiscard]] std::string graphPreviewAreaLabel(std::uint64_t previewId);
[[nodiscard]] std::string graphPreviewCloseButtonLabel(std::uint64_t previewId);
[[nodiscard]] std::string graphPreviewPreviousChartKindButtonLabel(std::uint64_t previewId);
[[nodiscard]] std::string graphPreviewNextChartKindButtonLabel(std::uint64_t previewId);
} // namespace detail

/// tries to get the output port
/// @returns nullptr if no such port is found (it may have no connections)
[[nodiscard]] const UiGraphPort* findOutputPortForPreviewOfPort(const UiGraphPort& port);

/// find the first port of the given block which can be previewed (it should have a preview-able datatype)
[[nodiscard]] const UiGraphPort* findFirstValidPortForGraphPreview(const UiGraphBlock& block);

/// the ports of the given block whose signals its preview shows together: the first port which can be previewed and, if that
/// is an output port, the first input port of the same type which can be previewed
/// @returns an empty vector if no port of the block can be previewed
[[nodiscard]] std::vector<const UiGraphPort*> findPortsForGraphPreview(const UiGraphBlock& block);

[[nodiscard]] bool                             areGraphPreviewsEnabled();
[[nodiscard]] GraphPreviewStyle                effectiveGraphPreviewStyle(); // disable bottom dock display when in compact mode
[[nodiscard]] std::optional<std::uint64_t>     getGraphPreviewIdOfHiddenBlock(const UiGraphBlock& hiddenBlock);
[[nodiscard]] std::vector<const UiGraphBlock*> gatherAllGraphPreviewBlocks(UiGraphModel& graphModel);

/// the hidden blocks with the given role of every port the given preview shows
[[nodiscard]] std::vector<const UiGraphBlock*> findGraphPreviewBlocks(std::span<const UiGraphBlock* const> hiddenBlocks, std::uint64_t previewId, GraphPreviewBlockRole role);

/// @param source: the output port which feeds the hidden blocks, which is not the previewed port if that is an input port
[[nodiscard]] const UiGraphBlock* findGraphPreviewBlock(std::span<const UiGraphBlock* const> hiddenBlocks, std::uint64_t previewId, GraphPreviewBlockRole role, const UiGraphPort& source);

struct GraphPreview {
    std::string                           targetBlockUniqueName;
    GraphPreviewChartKind                 chartKind = GraphPreviewChartKind::Time;
    std::uint64_t                         id        = 0;
    std::chrono::steady_clock::time_point lastSelectedTime;
    std::shared_ptr<gr::BlockModel>       chart; // if this his nullptr it indicates that we are waiting for the graph blocks we requested to be emplaced
};

namespace detail {
[[nodiscard]] inline auto occupiedGraphPreviews(auto& previewSlots) {
    return previewSlots | std::views::filter([](const std::optional<GraphPreview>& slot) { return slot.has_value(); }) | std::views::transform([](auto& slot) -> auto& { return *slot; });
}
} // namespace detail

struct GraphPreviews {
    /// one slot per preview that can exist at once, a preview keeps its slot until it is closed or replaced
    std::vector<std::optional<GraphPreview>> previews;
    std::set<std::string, std::less<>>       requestedRemovals; // list of things we have requested to remove, used to prevent spamming kRemoveBlock requests
    std::uint64_t                            lastPreviewId = 0;

    /// marks the preview of the given block as the most recently selected one. if the block has no preview yet then this requests the hidden blocks of a new preview, placed in an empty slot or else in the slot of the least recently selected preview.
    /// does nothing if the block does not have any port that can be previewed
    void select(UiGraphModel& graphModel, std::string_view targetBlockUniqueName);

    void close(std::uint64_t previewId) {
        if (const auto slot = findSlotById(previewId); slot != previews.end()) {
            slot->reset();
        }
    }

    void closeAll() { std::ranges::fill(previews, std::nullopt); }

    [[nodiscard]] auto occupiedPreviews() { return detail::occupiedGraphPreviews(previews); }
    [[nodiscard]] auto occupiedPreviews() const { return detail::occupiedGraphPreviews(previews); }

    [[nodiscard]] std::size_t occupiedCount() const { return static_cast<std::size_t>(std::ranges::distance(occupiedPreviews())); }

    void setChartKind(UiGraphModel& graphModel, std::uint64_t previewId, GraphPreviewChartKind chartKind);

    void update(UiGraphModel& graphModel, gr::PluginLoader& pluginLoader) {
        if (graphModel.requestedFullUpdate || graphModel.rootBlock.blockUniqueName.empty()) {
            // we don't have complete information about the graph in this case
            return;
        }

        for (std::optional<GraphPreview>& slot : previews) {
            if (slot && !graphModel.recursiveFindBlockByUniqueName(slot->targetBlockUniqueName)) {
                slot.reset();
            }
        }

        const std::vector<const UiGraphBlock*> hiddenBlocks = gatherAllGraphPreviewBlocks(graphModel);
        createAndDestroyPreviewBlocksIfPreviewablePortsChanged(graphModel, hiddenBlocks);
        updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(graphModel, pluginLoader, hiddenBlocks);
        replaceChartsIfChartKindChanged(graphModel, pluginLoader, hiddenBlocks);
        removeUnusedGraphPreviewBlocks(graphModel, hiddenBlocks);
    }

    void createAndDestroyPreviewBlocksIfPreviewablePortsChanged(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks);
    void updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(UiGraphModel& graphModel, gr::PluginLoader& pluginLoader, std::span<const UiGraphBlock* const> hiddenBlocks);
    void replaceChartsIfChartKindChanged(UiGraphModel& graphModel, gr::PluginLoader& pluginLoader, std::span<const UiGraphBlock* const> hiddenBlocks);
    void removeUnusedGraphPreviewBlocks(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks);

    [[nodiscard]] const GraphPreview* findByTarget(std::string_view targetBlockUniqueName) const;
    [[nodiscard]] const GraphPreview* findById(std::uint64_t previewId) const;

private:
    [[nodiscard]] std::vector<std::optional<GraphPreview>>::iterator findSlotById(std::uint64_t previewId);
};

struct GraphPreviewInteraction {
    bool                                 hovered              = false;
    bool                                 doubleClicked        = false;
    bool                                 contextMenuRequested = false;
    bool                                 closeClicked         = false;
    std::optional<GraphPreviewChartKind> requestedChartKind;

    [[nodiscard]] bool pressedButton() const { return closeClicked || requestedChartKind.has_value(); }
    [[nodiscard]] bool requestsAction() const { return doubleClicked || contextMenuRequested || pressedButton(); }
};

/// draws the chart above a row with buttons which cycle through the chart kinds that can display the previewed port.
/// unless the preview is inline, the text between the buttons includes the name of the previewed block.
/// hovering the preview shows a close button in the top right corner of the chart.
/// the chart of an inline preview cannot be panned or zoomed
[[nodiscard]] GraphPreviewInteraction drawGraphPreview(UiGraphModel& graphModel, const GraphPreview& preview, ImVec2 size, GraphPreviewStyle style);

struct GraphPreviewMenuChoice {
    bool close = false;
};

[[nodiscard]] GraphPreviewMenuChoice drawGraphPreviewChoiceMenuItems(const GraphPreview& preview);

} // namespace gr::od

#endif
