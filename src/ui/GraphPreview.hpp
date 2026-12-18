#ifndef OPENDIGITIZER_UI_GRAPHPREVIEW_HPP
#define OPENDIGITIZER_UI_GRAPHPREVIEW_HPP

#include "GraphModel.hpp"
#include "common/LookAndFeel.hpp"
#include "components/SignalColours.hpp"

#include <imgui.h>
#include <imgui_internal.h>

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
class BlockRegistry;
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

    /// @param sinkName: the block name (not the uniqueName) of the block which is getting previewed. used to create unique names for the blocks
    void makeEmplaceRequests(UiGraphModel& graphModel, const UiGraphBlock& target, const UiGraphPort& source, std::uint64_t graphPreviewId, std::string_view sinkName, std::optional<SignalColours::Brightness> sinkColorBrightness) const;

    /// figure out what blocks and edges need to exist for a given chart kind on the given port
    /// @returns null if the given chart kind cannot display the output signal type of the given source port
    [[nodiscard]] static std::optional<GraphPreviewNeededBlockDescription> create(GraphPreviewChartKind chartKind, std::string_view sourcePortType);
};

[[nodiscard]] std::string_view chartTypeForPreviewChartKind(GraphPreviewChartKind chartKind);

/// the chart kind a new preview of a port of the given type starts with
[[nodiscard]] GraphPreviewChartKind defaultChartKindForPortType(std::string_view portType);

[[nodiscard]] std::string graphPreviewAreaLabel(std::uint64_t previewId);
[[nodiscard]] std::string graphPreviewCloseButtonLabel(std::uint64_t previewId);
[[nodiscard]] std::string graphPreviewPreviousChartKindButtonLabel(std::uint64_t previewId);
[[nodiscard]] std::string graphPreviewNextChartKindButtonLabel(std::uint64_t previewId);

/// the graph preview blocks of one previewed port
struct GraphPreviewBlocksOfPort {
    const UiGraphBlock* fft; // null if the chart kind needs none
    const UiGraphBlock* sink;
    bool                hasImaginarySink;
};

/// a spectrogram shows a single signal, which is the one of the first previewed port
[[nodiscard]] std::vector<std::string> chartSinkNamesForPreview(std::span<const GraphPreviewBlocksOfPort> blocksOfPorts, GraphPreviewChartKind chartKind);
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
    enum class Action { None, DoubleClicked, ContextMenuRequested, CloseClicked, ChartKindRequested };

    bool                  hovered            = false;
    Action                action             = Action::None;
    GraphPreviewChartKind requestedChartKind = GraphPreviewChartKind::Time; // used if action == ChartKindRequested

    [[nodiscard]] bool pressedButton() const { return action == Action::CloseClicked || action == Action::ChartKindRequested; }
    [[nodiscard]] bool requestsAction() const { return action != Action::None; }
};

struct GraphPreview {
    std::string                           targetBlockUniqueName;
    GraphPreviewChartKind                 chartKind = GraphPreviewChartKind::Time;
    std::uint64_t                         id        = 0;
    std::chrono::steady_clock::time_point lastSelectedTime;
    std::shared_ptr<gr::BlockModel>       chart; // if this is nullptr it indicates that we are waiting for the graph blocks we requested to be emplaced

    [[nodiscard]] GraphPreviewInteraction draw(UiGraphModel& graphModel, ImVec2 size, GraphPreviewStyle style) const;
};

/// a graph preview in the dock, filling `slot`, with the highlight of `highlighted`; in the LCARS theme inside an outline
[[nodiscard]] GraphPreviewInteraction drawDockedGraphPreview(UiGraphModel& graphModel, const GraphPreview& preview, const ImRect& slot, bool highlighted);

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

    void setChartKind(UiGraphModel& graphModel, std::uint64_t previewId, GraphPreviewChartKind chartKind);

    void update(UiGraphModel& graphModel, const gr::BlockRegistry& registry) {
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
        updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(graphModel, registry, hiddenBlocks);
        replaceChartsIfChartKindChanged(graphModel, registry, hiddenBlocks);
        removeUnusedGraphPreviewBlocks(graphModel, hiddenBlocks);
    }

    void createAndDestroyPreviewBlocksIfPreviewablePortsChanged(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks);
    void updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(UiGraphModel& graphModel, const gr::BlockRegistry& registry, std::span<const UiGraphBlock* const> hiddenBlocks);
    void replaceChartsIfChartKindChanged(UiGraphModel& graphModel, const gr::BlockRegistry& registry, std::span<const UiGraphBlock* const> hiddenBlocks);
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

/// @returns true if the user chose to close the preview
[[nodiscard]] bool drawGraphPreviewChoiceMenuItems(const GraphPreview& preview);

} // namespace gr::od

#endif
