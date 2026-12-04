#include "GraphPreview.hpp"

#include "Dashboard.hpp"
#include "charts/BlockTypes.hpp"
#include "charts/Chart.hpp"
#include "charts/SignalSink.hpp"
#include "charts/XYChart.hpp"
#include "common/Imw.hpp"
#include "components/DataTypeStyle.hpp"
#include "components/OverlayButton.hpp"

#include <gnuradio-4.0/PmtTypeHelpers.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/meta/utils.hpp>

#include <imgui_internal.h>

#include <algorithm>
#include <cassert>
#include <format>
#include <iterator>
#include <ranges>

namespace gr::od {

namespace {

[[nodiscard]] std::string plotSinkType(std::string_view valueType) { return std::format("{}ImPlotSink<{}>", kOpendigitizerIdPrefix, valueType); }

[[nodiscard]] gr::property_map hiddenBlockConstraints(std::uint64_t previewId, GraphPreviewBlockRole role, const UiGraphPort& source) {
    return gr::property_map{
        {std::pmr::string(kHiddenBlockUiConstraintsKey), true},
        {std::pmr::string(kGraphPreviewIdUiConstraintsKey), previewId},
        {std::pmr::string(kGraphPreviewRoleUiConstraintsKey), std::string(gr::meta::enumName(role).value_or(""))},
        {std::pmr::string(kGraphPreviewSourceBlockUiConstraintsKey), source.ownerBlock->blockUniqueName},
        {std::pmr::string(kGraphPreviewSourcePortUiConstraintsKey), source.portName},
    };
}

[[nodiscard]] bool wasHiddenBlockIntendedToPreviewPort(const UiGraphBlock& hiddenBlock, const UiGraphPort& source) {
    const auto sourceBlock = gr::getProperty<std::string>(hiddenBlock.blockSettings, "ui_constraints", kGraphPreviewSourceBlockUiConstraintsKey);
    const auto sourcePort  = gr::getProperty<std::string>(hiddenBlock.blockSettings, "ui_constraints", kGraphPreviewSourcePortUiConstraintsKey);
    return sourceBlock == source.ownerBlock->blockUniqueName && sourcePort == source.portName;
}

[[nodiscard]] gr::property_map makeUiConstraintsForGraphPreviewChart() {
    const auto makeAxisParameters = [](std::string_view axis) { return gr::pmt::Value(gr::property_map{{"axis", std::string(axis)}, {"placement", std::string(gr::meta::enumName(charts::AxisPlacement::None).value_or(""))}}); };
    return gr::property_map{{std::pmr::string("axes"), gr::Tensor<gr::pmt::Value>(gr::data_from, {makeAxisParameters("X"), makeAxisParameters("Y")})}};
}

[[nodiscard]] std::optional<GraphPreviewBlockRole> getGraphPreviewRoleForBlock(const UiGraphBlock& block) {
    const auto role = gr::getProperty<std::string>(block.blockSettings, "ui_constraints", kGraphPreviewRoleUiConstraintsKey);
    return role ? gr::meta::parseEnum<GraphPreviewBlockRole>(*role) : std::nullopt;
}

[[nodiscard]] bool isPortPreviewable(const UiGraphPort& port) {
    const UiGraphPort* source = findOutputPortForPreviewOfPort(port);
    return source && detail::GraphPreviewNeededBlockDescription::create(GraphPreviewChartKind::Time, source->portType).has_value();
}

/// graph previews have the block that was selected which is semantically what is being previewed, but if an input port is what is
/// being previewed then the port being fed into the preview blocks might be the upstream/parent of the previewed ("target") block
/// @returns a list of *output* ports which each need to be connected to a graph preview
[[nodiscard]] std::vector<const UiGraphPort*> getPreviewSourcePortsForGraphPreviewTarget(UiGraphModel& graphModel, std::string_view targetBlockUniqueName) {
    const UiGraphBlock* target = graphModel.recursiveFindBlockByUniqueName(targetBlockUniqueName).block;
    if (target == nullptr) {
        return {};
    }
    std::vector<const UiGraphPort*> sources;
    for (const UiGraphPort* port : findPortsForGraphPreview(*target)) {
        const UiGraphPort* source = findOutputPortForPreviewOfPort(*port);
        assert(source != nullptr);
        sources.push_back(source);
    }
    return sources;
}

/// @returns one description per source port, or null if the given chart kind cannot display the signals of the sources
[[nodiscard]] std::optional<std::vector<detail::GraphPreviewNeededBlockDescription>> blocksNeededForPreview(std::span<const UiGraphPort* const> sources, GraphPreviewChartKind chartKind) {
    if (sources.empty()) {
        return std::nullopt;
    }
    std::vector<detail::GraphPreviewNeededBlockDescription> descriptions;
    for (const UiGraphPort* source : sources) {
        auto description = detail::GraphPreviewNeededBlockDescription::create(chartKind, source->portType);
        if (!description) {
            return std::nullopt;
        }
        descriptions.push_back(std::move(*description));
    }
    return descriptions;
}

/// the name of the sink of the port with the given index in findPortsForGraphPreview()
[[nodiscard]] std::string sinkNameOfPreviewedPort(const UiGraphBlock& target, std::size_t previewedPortIndex) { //
    return previewedPortIndex == 0UZ ? std::format("{} preview", target.blockName) : std::format("{} input preview", target.blockName);
}

/// the graph preview blocks of one previewed port
struct GraphPreviewBlocksOfPort {
    const UiGraphBlock* sink;
    bool                hasImaginarySink;
};

/// @returns one entry per source port, in the same order, or null if a graph preview block that the chart kind needs has not arrived yet
[[nodiscard]] std::optional<std::vector<GraphPreviewBlocksOfPort>> findGraphPreviewBlocksForEveryPreviewedPort(std::span<const UiGraphBlock* const> hiddenBlocks, const GraphPreview& preview, std::span<const UiGraphPort* const> sources) {
    const auto descriptions = blocksNeededForPreview(sources, preview.chartKind);
    if (!descriptions) {
        return std::nullopt;
    }
    std::vector<GraphPreviewBlocksOfPort> blocksOfPorts;
    for (std::size_t i = 0UZ; i < sources.size(); ++i) {
        const UiGraphPort&                                source      = *sources[i];
        const detail::GraphPreviewNeededBlockDescription& description = (*descriptions)[i];
        const UiGraphBlock*                               sink        = findGraphPreviewBlock(hiddenBlocks, preview.id, GraphPreviewBlockRole::Sink, source);
        if (sink == nullptr || sink->parentBlock == nullptr) {
            return std::nullopt;
        }
        blocksOfPorts.push_back(GraphPreviewBlocksOfPort{.sink = sink, .hasImaginarySink = description.hasImaginarySink});
    }
    return blocksOfPorts;
}

[[nodiscard]] std::vector<std::string> chartSinkNamesForPreview(std::span<const GraphPreviewBlocksOfPort> blocksOfPorts) {
    std::vector<std::string> sinkNames;
    for (const GraphPreviewBlocksOfPort& blocksOfPort : blocksOfPorts) {
        sinkNames.push_back(blocksOfPort.sink->blockName);
        if (blocksOfPort.hasImaginarySink) {
            sinkNames.push_back(std::format("{}{}", blocksOfPort.sink->blockName, kImaginaryPartSuffix));
        }
    }
    return sinkNames;
}

/// @returns true if the preview has a sink of a port which it no longer previews, or, once its chart was made from all of its sinks, has no sink of a port which it now previews
[[nodiscard]] bool havePreviewablePortsChanged(std::span<const UiGraphBlock* const> hiddenBlocks, const GraphPreview& preview, std::span<const UiGraphPort* const> sources) {
    const std::vector<const UiGraphBlock*> sinks              = findGraphPreviewBlocks(hiddenBlocks, preview.id, GraphPreviewBlockRole::Sink);
    const auto                             isSinkOfAnySource  = [sources](const UiGraphBlock* sink) { return std::ranges::any_of(sources, [sink](const UiGraphPort* source) { return wasHiddenBlockIntendedToPreviewPort(*sink, *source); }); };
    const auto                             hasSinkOfSource    = [&sinks](const UiGraphPort* source) { return std::ranges::any_of(sinks, [source](const UiGraphBlock* sink) { return wasHiddenBlockIntendedToPreviewPort(*sink, *source); }); };
    const bool                             hasSinkOfNoSource  = !std::ranges::all_of(sinks, isSinkOfAnySource);
    const bool                             lacksSinkOfASource = preview.chart != nullptr && !std::ranges::all_of(sources, hasSinkOfSource); // before the chart is made, a missing sink may still arrive
    return hasSinkOfNoSource || lacksSinkOfASource;
}

void requestEdgesToGraphPreviewBlocksFromPort(UiGraphModel& graphModel, const UiGraphPort& source, const GraphPreviewBlocksOfPort& blocksOfPort) {
    const std::optional<SchedulerGraphPair> owners = ownersFor(*blocksOfPort.sink);
    assert(owners.has_value());
    graphModel.sendMessage(toScheduler(*owners, gr::scheduler::property::kEmplaceEdge, emplaceEdgeData(source.ownerBlock->blockUniqueName, source.portName, blocksOfPort.sink->blockUniqueName, "in")));
}

[[nodiscard]] std::shared_ptr<gr::BlockModel> makeGraphPreviewChart(gr::PluginLoader& pluginLoader, std::uint64_t previewId, GraphPreviewChartKind chartKind, const std::vector<std::string>& sinkNames) {
    gr::property_map properties;
    properties["chart_name"]              = std::format("graph preview {}", previewId);
    properties["data_sinks"]              = grc_compat::sinkNamesTensor(sinkNames);
    properties["ui_constraints"]          = makeUiConstraintsForGraphPreviewChart();
    std::shared_ptr<gr::BlockModel> chart = pluginLoader.instantiate(detail::chartTypeForPreviewChartKind(chartKind), properties);
    if (chart) {
        // in no graph: no emplacement calls init(), which applies the settings above
        chart->init(std::make_shared<gr::Sequence>(), gr::thread_pool::kDefaultIoPoolId);
    }
    return chart;
}

/// tries to request creation for the graph preview blocks
/// @returns null if the given port cannot display with the given chart type
[[nodiscard]] std::optional<GraphPreview> requestGraphPreview(UiGraphModel& graphModel, std::string_view targetBlockUniqueName, GraphPreviewChartKind chartKind, std::uint64_t previewId, std::chrono::steady_clock::time_point lastSelectedTime) {
    const UiGraphBlock*                   target       = graphModel.recursiveFindBlockByUniqueName(targetBlockUniqueName).block;
    const std::vector<const UiGraphPort*> sources      = getPreviewSourcePortsForGraphPreviewTarget(graphModel, targetBlockUniqueName);
    const auto                            descriptions = blocksNeededForPreview(sources, chartKind);
    if (!descriptions || !target->parentBlock) {
        return std::nullopt;
    }
    for (std::size_t i = 0UZ; i < sources.size(); ++i) {
        (*descriptions)[i].makeEmplaceRequests(graphModel, *target, *sources[i], previewId, sinkNameOfPreviewedPort(*target, i));
    }
    return GraphPreview{.targetBlockUniqueName = target->blockUniqueName, .chartKind = chartKind, .id = previewId, .lastSelectedTime = lastSelectedTime, .chart = nullptr};
}

void drawCenteredEllipsizedText(std::string_view text, float minX, float maxX, float rowTop) {
    const ImVec2 textSize = ImGui::CalcTextSize(text.data(), text.data() + text.size());
    const ImVec2 textMin{std::max(minX, (minX + maxX - textSize.x) * .5f), rowTop + ImGui::GetStyle().FramePadding.y};
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), textMin, ImVec2{maxX, textMin.y + textSize.y}, maxX, text.data(), text.data() + text.size(), &textSize);
}

constexpr std::string_view kXmarkIcon = "\u{f00d}";

/// a square button, as tall as a frame, with its top right corner inset into the top right corner of @p previewRect
[[nodiscard]] bool drawGraphPreviewCloseButton(std::uint64_t previewId, const ImRect& previewRect) {
    const Palette& palette = LookAndFeel::instance().palette();
    const float    side    = ImGui::GetFrameHeight(); // of the text font, before pushing the icon font
    const float    inset   = ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetCursorScreenPos(ImVec2{previewRect.Max.x - inset - side, previewRect.Min.y + inset});

    const imw::Font       iconFont(LookAndFeel::instance().fontIconsSolid);
    const imw::StyleColor buttonColor(ImGuiCol_Button, palette.flowgraphGraphPreviewCloseButton);
    const imw::StyleColor buttonHoveredColor(ImGuiCol_ButtonHovered, palette.flowgraphGraphPreviewCloseButtonHovered);
    const imw::StyleColor buttonActiveColor(ImGuiCol_ButtonActive, palette.flowgraphGraphPreviewCloseButtonActive);
    const imw::StyleColor iconColor(ImGuiCol_Text, palette.flowgraphGraphPreviewCloseButtonIcon);
    return ImGui::Button(detail::graphPreviewCloseButtonLabel(previewId).c_str(), ImVec2{side, side});
}

} // namespace

std::string detail::graphPreviewAreaLabel(std::uint64_t previewId) { return std::format("graphPreview##{}", previewId); }

std::string detail::graphPreviewCloseButtonLabel(std::uint64_t previewId) { return std::format("{}##closeGraphPreview{}", kXmarkIcon, previewId); }

void detail::GraphPreviewNeededBlockDescription::makeEmplaceRequests(UiGraphModel& graphModel, const UiGraphBlock& target, const UiGraphPort& source, std::uint64_t graphPreviewId, std::string_view sinkName) const {
    const std::optional<SchedulerGraphPair> targetOwners = ownersFor(target);
    assert(targetOwners.has_value());
    const std::string uniqueSinkName = graphModel.nameRegistry.ensureNameIsUnique(sinkName);
    graphModel.sendMessage(toScheduler(*targetOwners, gr::scheduler::property::kEmplaceBlock, //
        {{"type", sinkBlockType}, {"properties", gr::property_map{{"name", uniqueSinkName}, {"signal_name", uniqueSinkName}, {"ui_constraints", hiddenBlockConstraints(graphPreviewId, GraphPreviewBlockRole::Sink, source)}}}}));
}

std::optional<detail::GraphPreviewNeededBlockDescription> detail::GraphPreviewNeededBlockDescription::create(GraphPreviewChartKind chartKind, std::string_view sourcePortType) {
    const std::string sinkType        = plotSinkType(sourcePortType);
    const bool        isComplexStream = sourcePortType.starts_with("complex<");
    // tensors use image display
    if (!plotSinkTypes().contains(sinkType) || sourcePortType.starts_with("gr::Tensor<") || isEventDataType(sourcePortType)) {
        return std::nullopt;
    }

    using enum GraphPreviewChartKind;
    switch (chartKind) {
    case Time: return GraphPreviewNeededBlockDescription{.sinkBlockType = sinkType, .hasImaginarySink = isComplexStream};
    }
    std::unreachable();
}

std::string_view detail::chartTypeForPreviewChartKind(GraphPreviewChartKind chartKind) {
    using enum GraphPreviewChartKind;
    switch (chartKind) {
    case Time: return registeredId<charts::XYChart>();
    }
    std::unreachable();
}

const UiGraphPort* findOutputPortForPreviewOfPort(const UiGraphPort& port) {
    if (port.portDirection == gr::PortDirection::OUTPUT) {
        return &port;
    }
    const UiGraphBlock* graph = port.ownerBlock ? port.ownerBlock->parentBlock : nullptr;
    if (!graph) {
        return nullptr;
    }
    const auto edge = std::ranges::find(graph->childEdges, &port, &UiGraphEdge::edgeDestinationPort);
    return edge == graph->childEdges.end() ? nullptr : edge->edgeSourcePort;
}

const UiGraphPort* findFirstValidPortForGraphPreview(const UiGraphBlock& block) {
    if (const auto output = std::ranges::find_if(block._outputPorts, isPortPreviewable); output != block._outputPorts.end()) {
        return std::to_address(output);
    }
    const auto input = std::ranges::find_if(block._inputPorts, isPortPreviewable);
    return input == block._inputPorts.end() ? nullptr : std::to_address(input);
}

std::vector<const UiGraphPort*> findPortsForGraphPreview(const UiGraphBlock& block) {
    const UiGraphPort* first = findFirstValidPortForGraphPreview(block);
    if (first == nullptr) {
        return {};
    }
    if (first->portDirection != gr::PortDirection::OUTPUT) {
        return {first};
    }
    const auto isPreviewableInputOfSameType = [first](const UiGraphPort& input) { return input.portType == first->portType && isPortPreviewable(input); };
    const auto input                        = std::ranges::find_if(block._inputPorts, isPreviewableInputOfSameType);
    if (input == block._inputPorts.end()) {
        return {first};
    }
    return {first, std::to_address(input)};
}

bool areGraphPreviewsEnabled() { return effectiveGraphPreviewStyle() != GraphPreviewStyle::Disabled; }

GraphPreviewStyle effectiveGraphPreviewStyle() {
    const GraphPreviewStyle configuredStyle = LookAndFeel::instance().flowgraph.graphPreviewStyle;
    return gAppState.compact && configuredStyle == GraphPreviewStyle::BottomDock ? GraphPreviewStyle::Inline : configuredStyle;
}

std::optional<std::uint64_t> getGraphPreviewIdOfHiddenBlock(const UiGraphBlock& hiddenBlock) {
    const auto id = gr::getProperty<std::uint64_t>(hiddenBlock.blockSettings, "ui_constraints", kGraphPreviewIdUiConstraintsKey);
    return id ? std::optional(*id) : std::nullopt;
}

std::vector<const UiGraphBlock*> gatherAllGraphPreviewBlocks(UiGraphModel& graphModel) {
    std::vector<const UiGraphBlock*> hiddenBlocks;
    graphModel.recursiveForEachBlock([&hiddenBlocks](const UiGraphModel::FindBlockResult& element) {
        if (element.block->isHidden() && getGraphPreviewIdOfHiddenBlock(*element.block).has_value()) {
            hiddenBlocks.push_back(element.block);
        }
    });
    return hiddenBlocks;
}

std::vector<const UiGraphBlock*> findGraphPreviewBlocks(std::span<const UiGraphBlock* const> hiddenBlocks, std::uint64_t previewId, GraphPreviewBlockRole role) {
    return hiddenBlocks | std::views::filter([previewId, role](const UiGraphBlock* block) { return getGraphPreviewIdOfHiddenBlock(*block) == previewId && getGraphPreviewRoleForBlock(*block) == role; }) | std::ranges::to<std::vector>();
}

const UiGraphBlock* findGraphPreviewBlock(std::span<const UiGraphBlock* const> hiddenBlocks, std::uint64_t previewId, GraphPreviewBlockRole role, const UiGraphPort& source) {
    const std::vector<const UiGraphBlock*> blocksOfPreview = findGraphPreviewBlocks(hiddenBlocks, previewId, role);
    const auto                             found           = std::ranges::find_if(blocksOfPreview, [&source](const UiGraphBlock* block) { return wasHiddenBlockIntendedToPreviewPort(*block, source); });
    return found == blocksOfPreview.end() ? nullptr : *found;
}

void GraphPreviews::select(UiGraphModel& graphModel, std::string_view targetBlockUniqueName) {
    assert(areGraphPreviewsEnabled());
    const auto now = std::chrono::steady_clock::now();
    previewPool.resize(LookAndFeel::instance().flowgraph.graphPreviewMaxCount); // update() removes the hidden blocks of the previews which no longer fit
    if (previewPool.empty()) {
        return;
    }

    if (GraphPreview* existing = findPreviewOfBlock(targetBlockUniqueName)) {
        existing->lastSelectedTime = now;
        return;
    }

    auto preview = requestGraphPreview(graphModel, targetBlockUniqueName, GraphPreviewChartKind::Time, _lastPreviewId + 1UZ, now);
    if (!preview) {
        return;
    }
    _lastPreviewId        = preview->id;
    const auto emptySlot  = std::ranges::find_if(previewPool, [](const std::optional<GraphPreview>& slot) { return !slot.has_value(); });
    const auto targetSlot = emptySlot != previewPool.end() ? emptySlot : std::ranges::min_element(previewPool, std::less{}, [](const std::optional<GraphPreview>& slot) { return slot->lastSelectedTime; });
    *targetSlot           = std::move(preview); // update() removes the hidden blocks of a replaced preview
}

void GraphPreviews::createAndDestroyPreviewBlocksIfPreviewablePortsChanged(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (std::optional<GraphPreview>& slot : previewPool) {
        if (!slot) {
            continue;
        }
        const GraphPreview&                   preview = *slot;
        const std::vector<const UiGraphPort*> sources = getPreviewSourcePortsForGraphPreviewTarget(graphModel, preview.targetBlockUniqueName);
        if (!havePreviewablePortsChanged(hiddenBlocks, preview, sources)) {
            continue;
        }
        auto recreated = requestGraphPreview(graphModel, preview.targetBlockUniqueName, preview.chartKind, _lastPreviewId + 1UZ, preview.lastSelectedTime);
        if (recreated) {
            assert(recreated->id >= _lastPreviewId);
            _lastPreviewId = recreated->id;
        }
        slot = std::move(recreated); // we can just overwrite the preview here since it is considered closed and will be cleaned up by removeUnusedGraphPreviewBlocks()
    }
}

void GraphPreviews::updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(UiGraphModel& graphModel, gr::PluginLoader& pluginLoader, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (GraphPreview& preview : previewsView() | std::views::filter([](const GraphPreview& preview) { return preview.chart == nullptr; })) {
        const std::vector<const UiGraphPort*> sources       = getPreviewSourcePortsForGraphPreviewTarget(graphModel, preview.targetBlockUniqueName);
        const auto                            blocksOfPorts = findGraphPreviewBlocksForEveryPreviewedPort(hiddenBlocks, preview, sources);
        if (!blocksOfPorts) {
            continue;
        }
        for (std::size_t i = 0UZ; i < sources.size(); ++i) {
            requestEdgesToGraphPreviewBlocksFromPort(graphModel, *sources[i], (*blocksOfPorts)[i]);
        }
        preview.chart = makeGraphPreviewChart(pluginLoader, preview.id, preview.chartKind, chartSinkNamesForPreview(*blocksOfPorts));
    }
}

void GraphPreviews::removeUnusedGraphPreviewBlocks(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (const UiGraphBlock* block : hiddenBlocks) {
        const std::optional<std::uint64_t>      previewId = getGraphPreviewIdOfHiddenBlock(*block);
        const std::optional<SchedulerGraphPair> owners    = ownersFor(*block);
        if (previewId && !findPreviewWithId(*previewId) && !_requestedRemovals.contains(block->blockUniqueName) && owners) {
            graphModel.sendMessage(toScheduler(*owners, gr::scheduler::property::kRemoveBlock, {{"uniqueName", block->blockUniqueName}}));
            _requestedRemovals.insert(block->blockUniqueName);
        }
    }
    std::erase_if(_requestedRemovals, [&graphModel](const std::string& uniqueName) { return !graphModel.recursiveFindBlockByUniqueName(uniqueName); });
}

GraphPreviewInteraction GraphPreview::draw(UiGraphModel& graphModel, ImVec2 size, GraphPreviewStyle style) const {
    const auto&  lookAndFeel    = LookAndFeel::instance();
    const auto&  palette        = lookAndFeel.palette();
    const float  rounding       = lookAndFeel.flowgraph.graphPreviewRounding;
    const ImVec2 topLeft        = ImGui::GetCursorScreenPos();
    const float  titleRowHeight = style == GraphPreviewStyle::Inline ? 0.f : ImGui::GetFrameHeight(); // an inline preview is drawn inside the node of its block, which already shows the block name
    const ImRect rect(topLeft, topLeft + ImVec2{size.x, std::max(0.f, size.y - titleRowHeight)});
    const ImVec2 inset{rounding, rounding};
    const ImRect chartRect(rect.Min + inset, rect.Max - inset);
    auto*        drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(rect.Min, rect.Max, ImGui::GetColorU32(palette.flowgraphGraphPreviewBg), rounding);

    if (chart) {
        ImGui::SetCursorScreenPos(chartRect.Min);
        ImGui::PushClipRect(rect.Min, rect.Max, true);
        std::ignore = chart->draw(charts::makeChartDrawConfig(charts::ChartMode::View, chartRect.GetSize()));
        ImGui::PopClipRect();
    }
    std::ignore = components::markItemRectForTesting(gr::od::detail::graphPreviewAreaLabel(id).c_str(), rect);

    const bool windowHovered  = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const bool chartHovered   = windowHovered && ImGui::IsMouseHoveringRect(rect.Min, rect.Max);
    const bool previewHovered = windowHovered && ImGui::IsMouseHoveringRect(topLeft, topLeft + size);

    bool closeClicked       = false;
    bool closeButtonHovered = false;
    if (previewHovered) {
        closeClicked       = drawGraphPreviewCloseButton(id, rect);
        closeButtonHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    }
    if (const UiGraphBlock* target = style == GraphPreviewStyle::Inline ? nullptr : graphModel.recursiveFindBlockByUniqueName(targetBlockUniqueName).block) {
        drawCenteredEllipsizedText(target->blockName, chartRect.Min.x, chartRect.Max.x, rect.Max.y);
    }
    ImGui::SetCursorScreenPos(topLeft);
    ImGui::Dummy(size);

    using enum GraphPreviewInteraction::Action;
    const bool hovered = !closeClicked && previewHovered;
    const auto action  = [&] {
        if (closeClicked) {
            return CloseClicked;
        }
        if (!closeButtonHovered && chartHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            return DoubleClicked;
        }
        return None;
    }();
    return GraphPreviewInteraction{.hovered = hovered, .action = action};
}

} // namespace gr::od
