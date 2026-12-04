#ifndef OPENDIGITIZER_UI_GRAPHPREVIEW_HPP
#define OPENDIGITIZER_UI_GRAPHPREVIEW_HPP

#include "GraphModel.hpp"
#include "common/LookAndFeel.hpp"

#include <imgui.h>

#include <cstdint>
#include <memory>
#include <optional>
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

inline constexpr const char* kGraphPreviewContextMenuId   = "graph_preview_ctx_menu";
inline constexpr const char* kGraphPreviewCloseMenuItem   = "Close preview";
inline constexpr const char* kGraphPreviewAdjustXAxisMenu = "Adjust X Axis";
inline constexpr const char* kGraphPreviewAdjustYAxisMenu = "Adjust Y Axis";
inline constexpr const char* kGraphPreviewDockWindowId    = "##graphPreviewDock";

namespace detail {

/// this struct describes the hidden blocks and edges which need to exist to display a graph preview
struct GraphPreviewNeededBlockDescription {
    std::optional<std::string> fftBlockType; // between the previewed port and the sink
    std::string                sinkBlockType;
    bool                       hasImaginarySink = false;

    bool operator==(const GraphPreviewNeededBlockDescription&) const = default;

    void makeEmplaceRequests(UiGraphModel& graphModel, const UiGraphBlock& target, const UiGraphPort& source, std::uint64_t graphPreviewId, const std::string& sinkName) const;

    /// figure out what blocks and edgees need to exist for a given chart kind on the given port
    /// @returns null if the given chart mode cannot display the output signal type of the given source port
    [[nodiscard]] static std::optional<GraphPreviewNeededBlockDescription> create(GraphPreviewChartKind kind, std::string_view sourcePortType);
};

[[nodiscard]] std::string_view chartTypeForPreviewChartKind(GraphPreviewChartKind kind);

[[nodiscard]] std::string graphPreviewAreaLabel(std::uint64_t previewId);
[[nodiscard]] std::string graphPreviewCloseButtonLabel(std::uint64_t previewId);
} // namespace detail

/// tries to get the output port
/// @returns nullptr if no such port is found (it may have no connections)
[[nodiscard]] const UiGraphPort* findOutputPortForPreviewOfPort(const UiGraphPort& port);

/// find the first port of the given block which can be previewed (it should have a preview-able datatype)
[[nodiscard]] const UiGraphPort*               findFirstValidPortForGraphPreview(const UiGraphBlock& block);
[[nodiscard]] bool                             areGraphPreviewsEnabled();
[[nodiscard]] AdvancedModeGraphPreviewStyle    effectiveGraphPreviewStyle(); // disable bottom dock display when in compact mode
[[nodiscard]] std::optional<std::uint64_t>     getGraphPreviewIdOfHiddenBlock(const UiGraphBlock& hiddenBlock);
[[nodiscard]] std::vector<const UiGraphBlock*> gatherAllGraphPreviewBlocks(UiGraphModel& graphModel);
[[nodiscard]] const UiGraphBlock*              findGraphPreviewBlock(std::span<const UiGraphBlock* const> hiddenBlocks, std::uint64_t previewId, GraphPreviewBlockRole role);

struct GraphPreview {
    std::string                     targetBlockUniqueName;
    GraphPreviewChartKind           chartKind = GraphPreviewChartKind::Time;
    std::uint64_t                   id        = 0;
    std::shared_ptr<gr::BlockModel> chart; // if this his nullptr it indicates that we are waiting for the graph blocks we requested to be emplaced
};

struct GraphPreviews {
    std::vector<GraphPreview>          previews;
    std::set<std::string, std::less<>> requestedRemovals; // list of things we have requested to remove, used to prevent spamming kRemoveBlock requests
    std::uint64_t                      lastPreviewId = 0;

    /// @returns true on success or false if the given block is not being previewed
    bool sendToFront(std::string_view targetBlockUniqueName);
    /// requests the hidden preview blocks of a new preview in front, dropping the oldest beyond the maximum count. does nothing if the block does not have any port that can be previewed
    void pushNewPreview(UiGraphModel& graphModel, std::string_view targetBlockUniqueName);

    void close(std::uint64_t previewId) {
        std::erase_if(previews, [previewId](const GraphPreview& preview) { return preview.id == previewId; });
    }

    void setChartKind(UiGraphModel& graphModel, std::uint64_t previewId, GraphPreviewChartKind chartKind);

    void update(UiGraphModel& graphModel, gr::PluginLoader& pluginLoader) {
        if (graphModel.requestedFullUpdate || graphModel.rootBlock.blockUniqueName.empty()) {
            // we don't have complete information about the graph in this case
            return;
        }

        std::erase_if(previews, [&graphModel](const GraphPreview& preview) { return !graphModel.recursiveFindBlockByUniqueName(preview.targetBlockUniqueName); });

        const std::vector<const UiGraphBlock*> hiddenBlocks = gatherAllGraphPreviewBlocks(graphModel);
        createAndDestroyPreviewBlocksIfPreviewablePortChanged(graphModel, hiddenBlocks);
        updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(graphModel, pluginLoader, hiddenBlocks);
        replaceChartsIfChartKindChanged(pluginLoader);
        removeUnusedGraphPreviewBlocks(graphModel, hiddenBlocks);
    }

    void createAndDestroyPreviewBlocksIfPreviewablePortChanged(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks);
    void updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(UiGraphModel& graphModel, gr::PluginLoader& pluginLoader, std::span<const UiGraphBlock* const> hiddenBlocks);
    void replaceChartsIfChartKindChanged(gr::PluginLoader& pluginLoader);
    void removeUnusedGraphPreviewBlocks(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks);

    [[nodiscard]] const GraphPreview* findByTarget(std::string_view targetBlockUniqueName) const;
    [[nodiscard]] const GraphPreview* findById(std::uint64_t previewId) const;
};

struct GraphPreviewInteraction {
    bool hovered              = false;
    bool doubleClicked        = false;
    bool contextMenuRequested = false;
    bool closeClicked         = false;

    [[nodiscard]] bool requestsAction() const { return doubleClicked || contextMenuRequested || closeClicked; }
};

/// @param withCloseButton: if true then hovering the graph will show a close button in the top right
/// @param highlighted: if true then the graph is outlined in the same way as its target block when the graph is hovered
[[nodiscard]] GraphPreviewInteraction drawGraphPreview(const GraphPreview& preview, ImVec2 size, bool highlighted, bool withCloseButton);

struct GraphPreviewMenuChoice {
    std::optional<GraphPreviewChartKind> chartKind;
    bool                                 close = false;
};

[[nodiscard]] GraphPreviewMenuChoice drawGraphPreviewChoiceMenuItems(UiGraphModel& graphModel, const GraphPreview& preview);

} // namespace gr::od

#endif
