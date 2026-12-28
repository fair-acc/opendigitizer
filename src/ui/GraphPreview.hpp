#ifndef OPENDIGITIZER_UI_GRAPHPREVIEW_HPP
#define OPENDIGITIZER_UI_GRAPHPREVIEW_HPP

#include "GraphModel.hpp"
#include "common/AppState.hpp"
#include "common/LookAndFeel.hpp"
#include "components/SignalColours.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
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

inline constexpr std::string_view kGraphPreviewRoleUiConstraintsKey        = "graph_preview_role";
inline constexpr std::string_view kGraphPreviewSourceBlockUiConstraintsKey = "graph_preview_source_block";
inline constexpr std::string_view kGraphPreviewSourcePortUiConstraintsKey  = "graph_preview_source_port";

inline constexpr const char* kGraphPreviewContextMenuId = "graph_preview_ctx_menu";
inline constexpr const char* kGraphPreviewCloseMenuItem = "Close preview";
inline constexpr const char* kGraphPreviewDockWindowId  = "##graphPreviewDock";

namespace detail {

struct PreviewBlockTypes {
    std::optional<std::string> fftBlockType;
    std::string                sinkBlockType;
    bool                       hasImaginarySink = false;

    bool operator==(const PreviewBlockTypes&) const = default;

    void makeEmplaceRequests(UiGraphModel& graphModel, const UiGraphBlock& target, const UiGraphPort& source, std::uint64_t graphPreviewId, std::string_view sinkName, std::optional<SignalColours::Brightness> sinkColorBrightness) const;

    /// nullopt: the chart kind cannot display a signal of `sourcePortType`
    [[nodiscard]] static std::optional<PreviewBlockTypes> create(GraphPreviewChartKind chartKind, std::string_view sourcePortType);
};

[[nodiscard]] std::string_view chartTypeForPreviewChartKind(GraphPreviewChartKind chartKind);

[[nodiscard]] GraphPreviewChartKind defaultChartKindForPortType(std::string_view portType);

[[nodiscard]] std::string graphPreviewAreaLabel(std::uint64_t previewId);
[[nodiscard]] std::string graphPreviewCloseButtonLabel(std::uint64_t previewId);
[[nodiscard]] std::string graphPreviewPreviousChartKindButtonLabel(std::uint64_t previewId);
[[nodiscard]] std::string graphPreviewNextChartKindButtonLabel(std::uint64_t previewId);

struct GraphPreviewBlocksOfPort {
    const UiGraphBlock* fft; // null if the chart kind needs none
    const UiGraphBlock* sink;
    bool                hasImaginarySink;
};

/// a spectrogram shows a single signal, which is the one of the first previewed port
[[nodiscard]] std::vector<std::string> chartSinkNamesForPreview(std::span<const GraphPreviewBlocksOfPort> blocksOfPorts, GraphPreviewChartKind chartKind);
} // namespace detail

/// null: an unconnected input
[[nodiscard]] const UiGraphPort* findOutputPortForPreviewOfPort(const UiGraphPort& port);

[[nodiscard]] const UiGraphPort* findFirstValidPortForGraphPreview(const UiGraphBlock& block);

[[nodiscard]] std::vector<const UiGraphPort*> findPortsForGraphPreview(const UiGraphBlock& block);

[[nodiscard]] bool                             areGraphPreviewsEnabled();
[[nodiscard]] GraphPreviewStyle                effectiveGraphPreviewStyle();
[[nodiscard]] std::size_t                      effectiveGraphPreviewMaxCount(); // 1..kMaxGraphPreviewCount
[[nodiscard]] std::optional<std::uint64_t>     getGraphPreviewIdOfHiddenBlock(const UiGraphBlock& hiddenBlock);
[[nodiscard]] std::vector<const UiGraphBlock*> gatherAllGraphPreviewBlocks(UiGraphModel& graphModel);
[[nodiscard]] std::vector<const UiGraphBlock*> findGraphPreviewBlocks(std::span<const UiGraphBlock* const> hiddenBlocks, std::uint64_t previewId, GraphPreviewBlockRole role);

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
    std::vector<std::string>              portNames; // the target's output ports shown, as a peeked link's; empty: every previewable port
    GraphPreviewChartKind                 chartKind = GraphPreviewChartKind::Time;
    std::uint64_t                         id        = 0;
    std::chrono::steady_clock::time_point lastSelectedTime;
    std::shared_ptr<gr::BlockModel>       chart; // null: waiting for the emplacement of the requested blocks

    [[nodiscard]] GraphPreviewInteraction draw(UiGraphModel& graphModel, ImVec2 size, GraphPreviewStyle style) const;
};

[[nodiscard]] GraphPreviewInteraction drawDockedGraphPreview(UiGraphModel& graphModel, const GraphPreview& preview, const ImRect& slot, bool highlighted);

struct GraphPreviews {
    std::vector<std::optional<GraphPreview>> previewPool;
    std::vector<std::optional<GraphPreview>> peeks; // shown in the editor's loupe while Space is held, not in the pool; one per signal of a peeked bus
    std::set<std::string, std::less<>>       _blocksWithPendingRemoveRequest;

    void select(UiGraphModel& graphModel, std::string_view targetBlockUniqueName, std::chrono::steady_clock::time_point now);

    void close(std::uint64_t previewId) {
        std::ranges::replace_if(previewPool, [previewId](const std::optional<GraphPreview>& slot) { return slot && slot->id == previewId; }, std::nullopt);
    }

    void closeAll() {
        std::ranges::fill(previewPool, std::nullopt);
        peeks.clear();
    }
    void peekAt(UiGraphModel& graphModel, std::string_view targetBlockUniqueName, std::span<const std::string> portNames, std::chrono::steady_clock::time_point now);
    /// the pool's preview of a whole block, else the peeks
    [[nodiscard]] std::vector<const GraphPreview*> peeked(std::string_view targetBlockUniqueName, std::span<const std::string> portNames) const;

    [[nodiscard]] auto previewsView(this auto& self) {
        return self.previewPool | std::views::filter([](const std::optional<GraphPreview>& slot) { return slot.has_value(); }) | std::views::transform([](auto& slot) -> auto& { return *slot; });
    }

    [[nodiscard]] auto slotsView(this auto& self) { return std::array{std::span(self.previewPool), std::span(self.peeks)} | std::views::join; } // the pool's and the peeks'
    [[nodiscard]] auto shownPreviewsView(this auto& self) {
        return self.slotsView() | std::views::filter([](const std::optional<GraphPreview>& slot) { return slot.has_value(); }) | std::views::transform([](auto& slot) -> auto& { return *slot; });
    }
    [[nodiscard]] std::size_t previewCount() const { return static_cast<std::size_t>(std::ranges::distance(previewsView())); }

    void setChartKind(UiGraphModel& graphModel, std::uint64_t previewId, GraphPreviewChartKind chartKind);

    void update(UiGraphModel& graphModel, const gr::BlockRegistry& registry) {
        if (graphModel.requestedFullUpdate || graphModel.rootBlock.blockUniqueName.empty()) {
            return;
        }

        for (std::optional<GraphPreview>& slot : slotsView()) {
            if (slot && !graphModel.recursiveFindBlockByUniqueName(slot->targetBlockUniqueName)) {
                slot.reset();
            }
        }

        const std::vector<const UiGraphBlock*> hiddenBlocks = gatherAllGraphPreviewBlocks(graphModel);
        recreatePreviewsWithChangedPorts(graphModel, hiddenBlocks);
        makeChartsOfEmplacedPreviews(graphModel, registry, hiddenBlocks);
        remakeChartsOfChangedKind(graphModel, registry, hiddenBlocks);
        removeBlocksOfClosedPreviews(graphModel, hiddenBlocks);
    }

    void recreatePreviewsWithChangedPorts(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks);
    void makeChartsOfEmplacedPreviews(UiGraphModel& graphModel, const gr::BlockRegistry& registry, std::span<const UiGraphBlock* const> hiddenBlocks);
    void remakeChartsOfChangedKind(UiGraphModel& graphModel, const gr::BlockRegistry& registry, std::span<const UiGraphBlock* const> hiddenBlocks);
    void removeBlocksOfClosedPreviews(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks);

    [[nodiscard]] auto* findPreviewOfBlock(this auto& self, std::string_view targetBlockUniqueName) {
        auto       previews = self.previewsView();
        const auto found    = std::ranges::find(previews, targetBlockUniqueName, &GraphPreview::targetBlockUniqueName);
        return found == previews.end() ? nullptr : std::addressof(*found);
    }

    [[nodiscard]] auto* findPreviewWithId(this auto& self, std::uint64_t previewId) {
        auto       previews = self.shownPreviewsView();
        const auto found    = std::ranges::find(previews, previewId, &GraphPreview::id);
        return found == previews.end() ? nullptr : std::addressof(*found);
    }
};

/// true: the user chose to close the preview
[[nodiscard]] bool drawGraphPreviewChoiceMenuItems(const GraphPreview& preview);

} // namespace gr::od

#endif
