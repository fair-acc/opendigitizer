#include "GraphPreview.hpp"

#include "Dashboard.hpp"
#include "charts/BlockTypes.hpp"
#include "charts/Chart.hpp"
#include "charts/SignalSink.hpp"
#include "charts/XYChart.hpp"
#include "common/Imw.hpp"
#include "components/DataTypeStyle.hpp"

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

struct BlockOwners {
    std::string schedulerUniqueName;
    std::string graphUniqueName;
};

[[nodiscard]] BlockOwners graphAsGraphOwners(const UiGraphBlock& graph) { //
    return {.schedulerUniqueName = graph.ownerSchedulerUniqueName(), .graphUniqueName = graph.blockUniqueName};
}

void sendToScheduler(UiGraphModel& graphModel, const BlockOwners& owners, std::string endpoint, gr::property_map data) {
    data.insert_or_assign(std::pmr::string("_targetGraph"), owners.graphUniqueName);
    graphModel.sendMessage(makeMessage(gr::message::Command::Set, owners.schedulerUniqueName, std::move(endpoint), std::move(data)));
}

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

/// graph previews have the block that was selected which is semantically what is being previewed, but if an input port is what is
/// being previewed then the port being fed into the preview blocks might be the upstream/parent of the previewed ("target") block
[[nodiscard]] const UiGraphPort* getPreviewSourcePortForGraphPreviewTarget(UiGraphModel& graphModel, std::string_view targetBlockUniqueName) {
    const UiGraphBlock* target = graphModel.recursiveFindBlockByUniqueName(targetBlockUniqueName).block;
    const UiGraphPort*  port   = target ? findFirstValidPortForGraphPreview(*target) : nullptr;
    return port ? findOutputPortForPreviewOfPort(*port) : nullptr;
}

[[nodiscard]] std::shared_ptr<gr::BlockModel> makeGraphPreviewChart(gr::PluginLoader& pluginLoader, std::uint64_t previewId, GraphPreviewChartKind mode, const std::string& sinkName, bool hasImaginarySink) {
    std::vector<std::string> sinkNames{sinkName};
    if (hasImaginarySink) {
        sinkNames.push_back(std::format("{}{}", sinkName, kImaginaryPartSuffix));
    }
    gr::property_map properties;
    properties["chart_name"]              = std::format("graph preview {}", previewId);
    properties["data_sinks"]              = grc_compat::sinkNamesTensor(sinkNames);
    properties["ui_constraints"]          = makeUiConstraintsForGraphPreviewChart();
    std::shared_ptr<gr::BlockModel> chart = pluginLoader.instantiate(detail::chartTypeForPreviewChartKind(mode), properties);
    if (chart) {
        // in no graph: no emplacement calls init(), which applies the settings above
        chart->init(std::make_shared<gr::Sequence>(), gr::thread_pool::kDefaultIoPoolId);
    }
    return chart;
}

/// tries to request creation for the graph preview blocks
/// @returns null if the given port cannot display with the given chart type
[[nodiscard]] std::optional<GraphPreview> requestGraphPreview(UiGraphModel& graphModel, std::string_view targetBlockUniqueName, GraphPreviewChartKind mode, std::uint64_t previewId, std::chrono::steady_clock::time_point lastSelectedTime) {
    const UiGraphBlock* target      = graphModel.recursiveFindBlockByUniqueName(targetBlockUniqueName).block;
    const UiGraphPort*  source      = getPreviewSourcePortForGraphPreviewTarget(graphModel, targetBlockUniqueName);
    const auto          description = source ? detail::GraphPreviewNeededBlockDescription::create(mode, source->portType) : std::nullopt;
    if (!description || !target->parentBlock) {
        return std::nullopt;
    }
    const std::string sinkName = graphModel.nameRegistry.ensureNameIsUnique(std::format("{} preview", target->blockName));
    description->makeEmplaceRequests(graphModel, *target, *source, previewId, sinkName);
    return GraphPreview{.targetBlockUniqueName = target->blockUniqueName, .chartKind = mode, .id = previewId, .lastSelectedTime = lastSelectedTime, .chart = nullptr};
}

void addItemNoBehavior(const std::string& label, const ImRect& rect) {
    const ImGuiID id = ImGui::GetID(label.c_str());
    if (ImGui::ItemAdd(rect, id, nullptr, ImGuiItemFlags_NoNav)) {
        ImGuiContext& g = *GImGui; // NOSONAR this variable is not unused, the test engine macro uses it
        IMGUI_TEST_ENGINE_ITEM_INFO(id, label.c_str(), g.LastItemData.StatusFlags);
    }
}

constexpr std::string_view kXmarkIcon = "\u{f00d}";

/// draw a square close button in the top right of @param previewRect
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

void detail::GraphPreviewNeededBlockDescription::makeEmplaceRequests(UiGraphModel& graphModel, const UiGraphBlock& target, const UiGraphPort& source, std::uint64_t graphPreviewId, const std::string& sinkName) const {
    assert(target.parentBlock != nullptr);
    const BlockOwners targetOwners = graphAsGraphOwners(*target.parentBlock);
    sendToScheduler(graphModel, targetOwners, std::string(gr::scheduler::property::kEmplaceBlock), //
        {{"type", sinkBlockType}, {"properties", gr::property_map{{"name", sinkName}, {"signal_name", sinkName}, {"ui_constraints", hiddenBlockConstraints(graphPreviewId, GraphPreviewBlockRole::Sink, source)}}}});
}

std::optional<detail::GraphPreviewNeededBlockDescription> detail::GraphPreviewNeededBlockDescription::create(GraphPreviewChartKind mode, std::string_view sourcePortType) {
    const std::string sinkType        = plotSinkType(sourcePortType);
    const bool        isComplexStream = sourcePortType.starts_with("complex<");
    // tensors use image display
    if (!plotSinkTypes().contains(sinkType) || sourcePortType.starts_with("gr::Tensor<") || isEventDataType(sourcePortType)) {
        return std::nullopt;
    }

    switch (mode) {
    case GraphPreviewChartKind::Time: return GraphPreviewNeededBlockDescription{.sinkBlockType = sinkType, .hasImaginarySink = isComplexStream};
    }
    std::unreachable();
}

std::string_view detail::chartTypeForPreviewChartKind(GraphPreviewChartKind mode) {
    switch (mode) {
    case GraphPreviewChartKind::Time: return registeredId<charts::XYChart>();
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
    const auto isPreviewable = [](const UiGraphPort& port) {
        const UiGraphPort* source = findOutputPortForPreviewOfPort(port);
        return source && detail::GraphPreviewNeededBlockDescription::create(GraphPreviewChartKind::Time, source->portType).has_value();
    };
    if (const auto output = std::ranges::find_if(block._outputPorts, isPreviewable); output != block._outputPorts.end()) {
        return std::to_address(output);
    }
    const auto input = std::ranges::find_if(block._inputPorts, isPreviewable);
    return input == block._inputPorts.end() ? nullptr : std::to_address(input);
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

const UiGraphBlock* findGraphPreviewBlock(std::span<const UiGraphBlock* const> hiddenBlocks, std::uint64_t previewId, GraphPreviewBlockRole role) {
    const auto found = std::ranges::find_if(hiddenBlocks, [previewId, role](const UiGraphBlock* block) { return getGraphPreviewIdOfHiddenBlock(*block) == previewId && getGraphPreviewRoleForBlock(*block) == role; });
    return found == hiddenBlocks.end() ? nullptr : *found;
}

void GraphPreviews::select(UiGraphModel& graphModel, std::string_view targetBlockUniqueName) {
    assert(areGraphPreviewsEnabled());
    const auto now = std::chrono::steady_clock::now();
    previews.resize(LookAndFeel::instance().flowgraph.graphPreviewMaxCount); // update() removes the hidden blocks of the previews which no longer fit
    if (previews.empty()) {
        return;
    }

    const auto existing = std::ranges::find_if(previews, [targetBlockUniqueName](const std::optional<GraphPreview>& slot) { return slot && slot->targetBlockUniqueName == targetBlockUniqueName; });
    if (existing != previews.end()) {
        (*existing)->lastSelectedTime = now;
        return;
    }

    auto preview = requestGraphPreview(graphModel, targetBlockUniqueName, GraphPreviewChartKind::Time, lastPreviewId + 1UZ, now);
    if (!preview) {
        return;
    }
    lastPreviewId         = preview->id;
    const auto emptySlot  = std::ranges::find_if(previews, [](const std::optional<GraphPreview>& slot) { return !slot.has_value(); });
    const auto targetSlot = emptySlot != previews.end() ? emptySlot : std::ranges::min_element(previews, std::less{}, [](const std::optional<GraphPreview>& slot) { return slot->lastSelectedTime; });
    *targetSlot           = std::move(preview); // update() removes the hidden blocks of a replaced preview
}

void GraphPreviews::createAndDestroyPreviewBlocksIfPreviewablePortChanged(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (std::optional<GraphPreview>& slot : previews) {
        if (!slot) {
            continue;
        }
        const GraphPreview& preview = *slot;
        const UiGraphBlock* sink    = findGraphPreviewBlock(hiddenBlocks, preview.id, GraphPreviewBlockRole::Sink);
        const UiGraphPort*  source  = getPreviewSourcePortForGraphPreviewTarget(graphModel, preview.targetBlockUniqueName);
        if (sink == nullptr || (source != nullptr && wasHiddenBlockIntendedToPreviewPort(*sink, *source))) {
            continue;
        }
        auto recreated = requestGraphPreview(graphModel, preview.targetBlockUniqueName, preview.chartKind, lastPreviewId + 1UZ, preview.lastSelectedTime);
        if (recreated) {
            lastPreviewId = recreated->id;
        }
        slot = std::move(recreated); // we can just overwrite the preview here since it is considered closed and will be cleaned up by removeUnusedGraphPreviewBlocks()
    }
}

void GraphPreviews::updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(UiGraphModel& graphModel, gr::PluginLoader& pluginLoader, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (GraphPreview& preview : occupiedPreviews() | std::views::filter([](const GraphPreview& preview) { return preview.chart == nullptr; })) {
        const UiGraphBlock* sink        = findGraphPreviewBlock(hiddenBlocks, preview.id, GraphPreviewBlockRole::Sink);
        const UiGraphPort*  source      = getPreviewSourcePortForGraphPreviewTarget(graphModel, preview.targetBlockUniqueName);
        const auto          description = source ? detail::GraphPreviewNeededBlockDescription::create(preview.chartKind, source->portType) : std::nullopt;
        if (!sink || !sink->parentBlock || !description) {
            continue;
        }
        sendToScheduler(graphModel, graphAsGraphOwners(*sink->parentBlock), std::string(gr::scheduler::property::kEmplaceEdge), emplaceEdgeData(source->ownerBlock->blockUniqueName, source->portName, sink->blockUniqueName, "in"));
        preview.chart = makeGraphPreviewChart(pluginLoader, preview.id, preview.chartKind, sink->blockName, description->hasImaginarySink);
    }
}

void GraphPreviews::removeUnusedGraphPreviewBlocks(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (const UiGraphBlock* block : hiddenBlocks) {
        const std::optional<std::uint64_t> previewId = getGraphPreviewIdOfHiddenBlock(*block);
        if (previewId && !findById(*previewId) && !requestedRemovals.contains(block->blockUniqueName) && block->parentBlock) {
            sendToScheduler(graphModel, graphAsGraphOwners(*block->parentBlock), std::string(gr::scheduler::property::kRemoveBlock), {{"uniqueName", block->blockUniqueName}});
            requestedRemovals.insert(block->blockUniqueName);
        }
    }
    std::erase_if(requestedRemovals, [&graphModel](const std::string& uniqueName) { return !graphModel.recursiveFindBlockByUniqueName(uniqueName); });
}

const GraphPreview* GraphPreviews::findByTarget(std::string_view targetBlockUniqueName) const {
    auto       occupied = occupiedPreviews();
    const auto found    = std::ranges::find(occupied, targetBlockUniqueName, &GraphPreview::targetBlockUniqueName);
    return found == occupied.end() ? nullptr : std::addressof(*found);
}

const GraphPreview* GraphPreviews::findById(std::uint64_t previewId) const {
    auto       occupied = occupiedPreviews();
    const auto found    = std::ranges::find(occupied, previewId, &GraphPreview::id);
    return found == occupied.end() ? nullptr : std::addressof(*found);
}

std::vector<std::optional<GraphPreview>>::iterator GraphPreviews::findSlotById(std::uint64_t previewId) { //
    return std::ranges::find_if(previews, [previewId](const std::optional<GraphPreview>& slot) { return slot && slot->id == previewId; });
}

GraphPreviewInteraction drawGraphPreview(const GraphPreview& preview, ImVec2 size, bool highlighted) {
    const auto&  lookAndFeel = LookAndFeel::instance();
    const auto&  palette     = lookAndFeel.palette();
    const float  rounding    = lookAndFeel.flowgraph.graphPreviewRounding;
    const ImRect rect(ImGui::GetCursorScreenPos(), ImGui::GetCursorScreenPos() + size);
    auto*        drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(rect.Min, rect.Max, ImGui::GetColorU32(palette.flowgraphGraphPreviewBg), rounding);

    if (preview.chart) {
        const ImVec2 inset{rounding, rounding};
        ImGui::SetCursorScreenPos(rect.Min + inset);
        ImGui::PushClipRect(rect.Min, rect.Max, true);
        std::ignore = preview.chart->draw(charts::makeChartDrawConfigMap(charts::ChartMode::View, size - inset * 2.f));
        ImGui::PopClipRect();
    }
    addItemNoBehavior(gr::od::detail::graphPreviewAreaLabel(preview.id), rect);

    if (highlighted) {
        drawList->AddRect(rect.Min, rect.Max, ImGui::GetColorU32(palette.flowgraphGraphPreviewTarget), rounding, ImDrawFlags_None, lookAndFeel.flowgraph.highlightThickness);
    }

    const bool windowHovered  = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const bool previewHovered = windowHovered && ImGui::IsMouseHoveringRect(rect.Min, rect.Max);

    GraphPreviewInteraction interaction;
    bool                    closeButtonHovered = false;
    if (previewHovered) {
        interaction.closeClicked = drawGraphPreviewCloseButton(preview.id, rect);
        closeButtonHovered       = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    }
    ImGui::SetCursorScreenPos(rect.Min);
    ImGui::Dummy(size);

    interaction.hovered       = !interaction.closeClicked && previewHovered;
    interaction.doubleClicked = !closeButtonHovered && previewHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    return interaction;
}

void drawGraphPreviewTitle(UiGraphModel& graphModel, const GraphPreview& preview, float width) {
    const UiGraphBlock* target = graphModel.recursiveFindBlockByUniqueName(preview.targetBlockUniqueName).block;
    if (target == nullptr) {
        return;
    }
    const ImVec2 topLeft   = ImGui::GetCursorScreenPos();
    const float  textWidth = ImGui::CalcTextSize(target->blockName.c_str()).x;
    ImGui::PushClipRect(topLeft, topLeft + ImVec2{width, ImGui::GetTextLineHeight()}, true);
    ImGui::SetCursorScreenPos(ImVec2{topLeft.x + std::max(0.f, (width - textWidth) * .5f), topLeft.y});
    ImGui::TextUnformatted(target->blockName.c_str());
    ImGui::PopClipRect();
}

} // namespace gr::od
