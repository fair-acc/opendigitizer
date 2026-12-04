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
enum class GraphPreviewChartKind { Time };

enum class GraphPreviewBlockRole { Sink };

inline constexpr std::string_view kGraphPreviewIdUiConstraintsKey          = "graph_preview";
inline constexpr std::string_view kGraphPreviewRoleUiConstraintsKey        = "graph_preview_role";
inline constexpr std::string_view kGraphPreviewSourceBlockUiConstraintsKey = "graph_preview_source_block";
inline constexpr std::string_view kGraphPreviewSourcePortUiConstraintsKey  = "graph_preview_source_port";

inline constexpr const char* kGraphPreviewDockWindowId = "##graphPreviewDock";

namespace detail {

/// this struct describes the hidden blocks and edges which need to exist to display a graph preview
struct GraphPreviewNeededBlockDescription {
    std::string sinkBlockType;
    bool        hasImaginarySink = false;

    /// @param sinkName: made unique before it is used
    void makeEmplaceRequests(UiGraphModel& graphModel, const UiGraphBlock& target, const UiGraphPort& source, std::uint64_t graphPreviewId, std::string_view sinkName) const;

    /// figure out what blocks and edges need to exist for a given chart kind on the given port
    /// @returns null if the given chart kind cannot display the output signal type of the given source port
    [[nodiscard]] static std::optional<GraphPreviewNeededBlockDescription> create(GraphPreviewChartKind chartKind, std::string_view sourcePortType);
};

[[nodiscard]] std::string_view chartTypeForPreviewChartKind(GraphPreviewChartKind chartKind);

[[nodiscard]] std::string graphPreviewAreaLabel(std::uint64_t previewId);
[[nodiscard]] std::string graphPreviewCloseButtonLabel(std::uint64_t previewId);
} // namespace detail

/// tries to get the output port
/// @returns nullptr if no such port is found (it may have no connections)
[[nodiscard]] const UiGraphPort* findOutputPortForPreviewOfPort(const UiGraphPort& port);

/// find the first port of the given block which can be previewed (it should have a preview-able datatype)
[[nodiscard]] const UiGraphPort* findFirstValidPortForGraphPreview(const UiGraphBlock& block);

/// get the ports on the given block which should show in a graph preview. ATM there is no UX to select specific ones, they are auto-selected by this function
/// @returns a two-element vector in the best case, with an input and output port. failing that, it returns a one-element vector with the first port which is
/// valid for preview. otherwise, an empty vector
[[nodiscard]] std::vector<const UiGraphPort*> findPortsForGraphPreview(const UiGraphBlock& block);

[[nodiscard]] bool                             areGraphPreviewsEnabled();
[[nodiscard]] GraphPreviewStyle                effectiveGraphPreviewStyle();
[[nodiscard]] std::optional<std::uint64_t>     getGraphPreviewIdOfHiddenBlock(const UiGraphBlock& hiddenBlock);
[[nodiscard]] std::vector<const UiGraphBlock*> gatherAllGraphPreviewBlocks(UiGraphModel& graphModel);
[[nodiscard]] std::vector<const UiGraphBlock*> findGraphPreviewBlocks(std::span<const UiGraphBlock* const> hiddenBlocks, std::uint64_t previewId, GraphPreviewBlockRole role);

/// @param source: the output port which is being previewed (this may not be a port of the target block). used to distinguish betweem signals, since a graph preview may preview multiple ports at once
[[nodiscard]] const UiGraphBlock* findGraphPreviewBlock(std::span<const UiGraphBlock* const> hiddenBlocks, std::uint64_t previewId, GraphPreviewBlockRole role, const UiGraphPort& source);

struct GraphPreviewInteraction {
    enum class Action { None, DoubleClicked, CloseClicked };

    bool   hovered = false;
    Action action  = Action::None;

    [[nodiscard]] bool pressedButton() const { return action == Action::CloseClicked; }
    [[nodiscard]] bool requestsAction() const { return action != Action::None; }
};

struct GraphPreview {
    std::string                           targetBlockUniqueName;
    GraphPreviewChartKind                 chartKind = GraphPreviewChartKind::Time;
    std::uint64_t                         id        = 0;
    std::chrono::steady_clock::time_point lastSelectedTime;
    std::shared_ptr<gr::BlockModel>       chart; // if this is nullptr it indicates that we are waiting for the graph blocks we requested to be emplaced

    /// draws the chart, above a row with the name of the previewed block unless the preview is inline.
    /// hovering the preview shows a close button in the top right corner of the chart
    [[nodiscard]] GraphPreviewInteraction draw(UiGraphModel& graphModel, ImVec2 size, GraphPreviewStyle style) const;
};

struct GraphPreviews {
    std::vector<std::optional<GraphPreview>> previewPool;
    std::set<std::string, std::less<>>       _requestedRemovals; // list of things we have requested to remove, used to prevent spamming kRemoveBlock requests
    std::uint64_t                            _lastPreviewId = 0;

    /// updates the last selected time of the given block. if it does not currently have a preview then it comes in and replaces the least-recently-selected one
    /// does nothing if the block does not have any port that can be previewed
    void select(UiGraphModel& graphModel, std::string_view targetBlockUniqueName);

    void close(std::uint64_t previewId) {
        std::ranges::replace_if(previewPool, [previewId](const std::optional<GraphPreview>& slot) { return slot && slot->id == previewId; }, std::nullopt);
    }

    void closeAll() { std::ranges::fill(previewPool, std::nullopt); }

    [[nodiscard]] auto previewsView(this auto& self) {
        return self.previewPool | std::views::filter([](const std::optional<GraphPreview>& slot) { return slot.has_value(); }) | std::views::transform([](auto& slot) -> auto& { return *slot; });
    }

    [[nodiscard]] std::size_t previewCount() const { return static_cast<std::size_t>(std::ranges::distance(previewsView())); }

    void update(UiGraphModel& graphModel, gr::PluginLoader& pluginLoader) {
        if (graphModel.requestedFullUpdate || graphModel.rootBlock.blockUniqueName.empty()) {
            // we don't have complete information about the graph in this case
            return;
        }

        for (std::optional<GraphPreview>& slot : previewPool) {
            if (slot && !graphModel.recursiveFindBlockByUniqueName(slot->targetBlockUniqueName)) {
                slot.reset();
            }
        }

        const std::vector<const UiGraphBlock*> hiddenBlocks = gatherAllGraphPreviewBlocks(graphModel);
        createAndDestroyPreviewBlocksIfPreviewablePortsChanged(graphModel, hiddenBlocks);
        updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(graphModel, pluginLoader, hiddenBlocks);
        removeUnusedGraphPreviewBlocks(graphModel, hiddenBlocks);
    }

    void createAndDestroyPreviewBlocksIfPreviewablePortsChanged(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks);
    void updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(UiGraphModel& graphModel, gr::PluginLoader& pluginLoader, std::span<const UiGraphBlock* const> hiddenBlocks);
    void removeUnusedGraphPreviewBlocks(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks);

    [[nodiscard]] auto* findPreviewOfBlock(this auto& self, std::string_view targetBlockUniqueName) {
        auto       previews = self.previewsView();
        const auto found    = std::ranges::find(previews, targetBlockUniqueName, &GraphPreview::targetBlockUniqueName);
        return found == previews.end() ? nullptr : std::addressof(*found);
    }

    [[nodiscard]] auto* findPreviewWithId(this auto& self, std::uint64_t previewId) {
        auto       previews = self.previewsView();
        const auto found    = std::ranges::find(previews, previewId, &GraphPreview::id);
        return found == previews.end() ? nullptr : std::addressof(*found);
    }
};

} // namespace gr::od

#endif
