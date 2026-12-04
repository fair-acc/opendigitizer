#include "GraphPreview.hpp"

#include "Dashboard.hpp"
#include "charts/BlockTypes.hpp"
#include "charts/Chart.hpp"
#include "charts/SignalSink.hpp"
#include "charts/WaterfallPlot.hpp"
#include "charts/XYChart.hpp"
#include "charts/YYChart.hpp"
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

/// @returns the value type of the type of the output port of the spectrum FFT block depending on the type of the input port
/// (so the output port of the spectrum is std::format("gr::DataSet<{}>", getSpectrumFFTOutputDatasetValueType(...))
[[nodiscard]] std::optional<std::string_view> getSpectrumFFTOutputDatasetValueType(std::string_view portType) {
    if (portType == "float32" || portType == "complex<float32>") {
        return "float32";
    }
    if (portType == "float64" || portType == "complex<float64>") {
        return "float64";
    }
    return std::nullopt;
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

[[nodiscard]] gr::property_map chartSettingsForPreview(GraphPreviewChartKind chartKind) {
    if (chartKind == GraphPreviewChartKind::Complex) {
        return gr::property_map{{"scatter", true}};
    }
    return gr::property_map{};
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

[[nodiscard]] std::optional<detail::GraphPreviewNeededBlockDescription> blocksNeededForPreview(UiGraphModel& graphModel, std::string_view targetBlockUniqueName, GraphPreviewChartKind chartKind) {
    const UiGraphPort* source = getPreviewSourcePortForGraphPreviewTarget(graphModel, targetBlockUniqueName);
    return source ? detail::GraphPreviewNeededBlockDescription::create(chartKind, source->portType) : std::nullopt;
}

[[nodiscard]] std::shared_ptr<gr::BlockModel> makeGraphPreviewChart(gr::PluginLoader& pluginLoader, std::uint64_t previewId, GraphPreviewChartKind mode, const std::vector<std::string>& sinkNames) {
    gr::property_map properties           = chartSettingsForPreview(mode);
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
[[nodiscard]] std::optional<GraphPreview> requestGraphPreview(UiGraphModel& graphModel, std::string_view targetBlockUniqueName, GraphPreviewChartKind mode, std::uint64_t previewId) {
    const UiGraphBlock* target      = graphModel.recursiveFindBlockByUniqueName(targetBlockUniqueName).block;
    const UiGraphPort*  source      = getPreviewSourcePortForGraphPreviewTarget(graphModel, targetBlockUniqueName);
    const auto          description = source ? detail::GraphPreviewNeededBlockDescription::create(mode, source->portType) : std::nullopt;
    if (!description || !target->parentBlock) {
        return std::nullopt;
    }
    const std::string sinkName = graphModel.nameRegistry.ensureNameIsUnique(std::format("{} preview", target->blockName));
    description->makeEmplaceRequests(graphModel, *target, *source, previewId, sinkName);
    return GraphPreview{.targetBlockUniqueName = target->blockUniqueName, .chartKind = mode, .id = previewId, .chart = nullptr};
}

void addItemNoBehavior(const std::string& label, const ImRect& rect) {
    const ImGuiID id = ImGui::GetID(label.c_str());
    if (ImGui::ItemAdd(rect, id, nullptr, ImGuiItemFlags_NoNav)) {
        ImGuiContext& g = *GImGui; // NOSONAR this variable is not unused, the test engine macro uses it
        IMGUI_TEST_ENGINE_ITEM_INFO(id, label.c_str(), g.LastItemData.StatusFlags);
    }
}

[[nodiscard]] ImRect graphPreviewCloseButtonRect(ImVec2 previewTopRight) {
    const float diameter = ImGui::GetFrameHeight() * LookAndFeel::instance().flowgraph.graphPreviewCloseButtonFrameHeightRatio;
    return ImRect(previewTopRight - ImVec2{diameter, diameter} * .5f, previewTopRight + ImVec2{diameter, diameter} * .5f);
}

[[nodiscard]] components::OverlayButtonState drawGraphPreviewCloseButton(std::uint64_t previewId, const ImRect& rect) {
    const auto& lookAndFeel = LookAndFeel::instance();
    const auto& palette     = lookAndFeel.palette();
    const float diameter    = rect.GetWidth();

    const auto state = components::overlayButtonBehavior(gr::od::detail::graphPreviewCloseButtonLabel(previewId).c_str(), rect);

    constexpr std::string_view kXmarkIcon = "\u{f00d}";
    ImFont*                    font       = lookAndFeel.fontIconsSolid;
    const float                fontSize   = diameter * .6f;
    auto*                      drawList   = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(rect.Min, rect.Max, ImGui::GetColorU32(state.hovered || state.held ? palette.flowgraphGraphPreviewCloseButtonHovered : palette.flowgraphGraphPreviewCloseButton), diameter * lookAndFeel.flowgraph.graphPreviewCloseButtonRoundingPercentage);
    drawList->AddText(font, fontSize, rect.GetCenter() - imw::calcGlyphBounds(font, fontSize, kXmarkIcon).GetCenter(), ImGui::GetColorU32(palette.flowgraphGraphPreviewCloseButtonIcon), kXmarkIcon.data(), kXmarkIcon.data() + kXmarkIcon.size());
    return state;
}

} // namespace

std::string detail::graphPreviewAreaLabel(std::uint64_t previewId) { return std::format("graphPreview##{}", previewId); }

std::string detail::graphPreviewCloseButtonLabel(std::uint64_t previewId) { return std::format("closeGraphPreview##{}", previewId); }

void detail::GraphPreviewNeededBlockDescription::makeEmplaceRequests(UiGraphModel& graphModel, const UiGraphBlock& target, const UiGraphPort& source, std::uint64_t graphPreviewId, const std::string& sinkName) const {
    assert(target.parentBlock != nullptr);
    const BlockOwners targetOwners = graphAsGraphOwners(*target.parentBlock);
    if (fftBlockType) {
        const gr::property_map fftProperties{
            {"name", graphModel.nameRegistry.ensureNameIsUnique(std::format("{} preview fft", target.blockName))},
            {"disconnect_on_done", false},
            {"ui_constraints", hiddenBlockConstraints(graphPreviewId, GraphPreviewBlockRole::Fft, source)},
        };
        sendToScheduler(graphModel, targetOwners, std::string(gr::scheduler::property::kEmplaceBlock), {{"type", *fftBlockType}, {"properties", fftProperties}});
    }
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

    using enum GraphPreviewChartKind;
    switch (mode) {
    case Time: return GraphPreviewNeededBlockDescription{.fftBlockType = std::nullopt, .sinkBlockType = sinkType, .hasImaginarySink = isComplexStream};
    case Frequency:
    case Spectrogram: {
        const auto spectrumType = getSpectrumFFTOutputDatasetValueType(sourcePortType);
        if (!spectrumType) {
            return std::nullopt;
        }
        return GraphPreviewNeededBlockDescription{
            .fftBlockType     = std::format("gr::blocks::fft::FFT<{}, gr::DataSet<{}>>", sourcePortType, *spectrumType),
            .sinkBlockType    = plotSinkType(std::format("gr::DataSet<{}>", *spectrumType)),
            .hasImaginarySink = false,
        };
    }
    case Complex:
        if (!isComplexStream) {
            return std::nullopt;
        }
        return GraphPreviewNeededBlockDescription{.fftBlockType = std::nullopt, .sinkBlockType = sinkType, .hasImaginarySink = true};
    }
    std::unreachable();
}

std::string_view detail::chartTypeForPreviewChartKind(GraphPreviewChartKind mode) {
    using enum GraphPreviewChartKind;
    switch (mode) {
    case Time:
    case Frequency: return registeredId<charts::XYChart>();
    case Spectrogram: return registeredId<charts::WaterfallPlot>();
    case Complex: return registeredId<charts::YYChart>();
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

bool areGraphPreviewsEnabled() { return LookAndFeel::instance().theme == LookAndFeel::Theme::Advanced; }

AdvancedModeGraphPreviewStyle effectiveGraphPreviewStyle() { return gAppState.compact ? AdvancedModeGraphPreviewStyle::Inline : LookAndFeel::instance().flowgraph.advancedModeGraphPreviewStyle; }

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

bool GraphPreviews::sendToFront(std::string_view targetBlockUniqueName) {
    const auto existing = std::ranges::find(previews, targetBlockUniqueName, &GraphPreview::targetBlockUniqueName);
    if (existing == previews.end()) {
        return false;
    }
    std::rotate(previews.begin(), existing, std::next(existing));
    return true;
}

void GraphPreviews::pushNewPreview(UiGraphModel& graphModel, std::string_view targetBlockUniqueName) {
    assert(areGraphPreviewsEnabled());
    const std::size_t maxCount = LookAndFeel::instance().flowgraph.graphPreviewMaxCount;
    auto              preview  = maxCount > 0UZ ? requestGraphPreview(graphModel, targetBlockUniqueName, GraphPreviewChartKind::Time, lastPreviewId + 1UZ) : std::nullopt;
    if (!preview) {
        return;
    }
    lastPreviewId = preview->id;
    previews.insert(previews.begin(), std::move(*preview));
    if (previews.size() > maxCount) {
        previews.erase(std::next(previews.begin(), static_cast<std::ptrdiff_t>(maxCount)), previews.end()); // update() removes their hidden blocks
    }
}

void GraphPreviews::setChartKind(UiGraphModel& graphModel, std::uint64_t previewId, GraphPreviewChartKind desiredChartKind) {
    const auto preview = std::ranges::find(previews, previewId, &GraphPreview::id);
    if (preview == previews.end() || preview->chartKind == desiredChartKind) {
        return;
    }
    const auto blocksNeededForDesiredChartKind = blocksNeededForPreview(graphModel, preview->targetBlockUniqueName, desiredChartKind);
    if (!blocksNeededForDesiredChartKind) {
        return;
    }
    if (blocksNeededForDesiredChartKind == blocksNeededForPreview(graphModel, preview->targetBlockUniqueName, preview->chartKind)) {
        preview->chartKind = desiredChartKind; // we get this later with replaceChartsIfChartKindChanged()
        return;
    }
    auto recreated = requestGraphPreview(graphModel, preview->targetBlockUniqueName, desiredChartKind, lastPreviewId + 1UZ);
    if (!recreated) {
        return;
    }
    lastPreviewId = recreated->id;
    *preview      = std::move(*recreated); // we can just overwrite the preview here since it is considered closed and will be cleaned up by removeUnusedGraphPreviewBlocks()
}

void GraphPreviews::createAndDestroyPreviewBlocksIfPreviewablePortChanged(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks) {
    std::vector<std::uint64_t> noLongerUsedPreviews;
    for (GraphPreview& preview : previews) {
        const UiGraphBlock* sink   = findGraphPreviewBlock(hiddenBlocks, preview.id, GraphPreviewBlockRole::Sink);
        const UiGraphPort*  source = getPreviewSourcePortForGraphPreviewTarget(graphModel, preview.targetBlockUniqueName);
        if (sink == nullptr || (source != nullptr && wasHiddenBlockIntendedToPreviewPort(*sink, *source))) {
            continue;
        }
        const GraphPreviewChartKind chartKind = source != nullptr && detail::GraphPreviewNeededBlockDescription::create(preview.chartKind, source->portType) ? preview.chartKind : GraphPreviewChartKind::Time;
        auto                        recreated = requestGraphPreview(graphModel, preview.targetBlockUniqueName, chartKind, lastPreviewId + 1UZ);
        if (!recreated) {
            noLongerUsedPreviews.push_back(preview.id);
            continue;
        }
        assert(recreated->id >= lastPreviewId);
        lastPreviewId = recreated->id;
        preview       = std::move(*recreated); // we can just overwrite the preview here since it is considered closed and will be cleaned up by removeUnusedGraphPreviewBlocks()
    }
    std::erase_if(previews, [&noLongerUsedPreviews](const GraphPreview& preview) { return std::ranges::contains(noLongerUsedPreviews, preview.id); });
}

void GraphPreviews::updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(UiGraphModel& graphModel, gr::PluginLoader& pluginLoader, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (GraphPreview& preview : previews | std::views::filter([](const GraphPreview& preview) { return preview.chart == nullptr; })) {
        const UiGraphBlock* sink        = findGraphPreviewBlock(hiddenBlocks, preview.id, GraphPreviewBlockRole::Sink);
        const UiGraphPort*  source      = getPreviewSourcePortForGraphPreviewTarget(graphModel, preview.targetBlockUniqueName);
        const auto          description = source ? detail::GraphPreviewNeededBlockDescription::create(preview.chartKind, source->portType) : std::nullopt;
        if (!sink || !sink->parentBlock || !description) {
            continue;
        }
        const UiGraphBlock* fft = description->fftBlockType ? findGraphPreviewBlock(hiddenBlocks, preview.id, GraphPreviewBlockRole::Fft) : nullptr;
        if (description->fftBlockType && !fft) {
            continue;
        }
        const BlockOwners owners = graphAsGraphOwners(*sink->parentBlock);
        if (fft) {
            sendToScheduler(graphModel, owners, std::string(gr::scheduler::property::kEmplaceEdge), emplaceEdgeData(source->ownerBlock->blockUniqueName, source->portName, fft->blockUniqueName, "in"));
            sendToScheduler(graphModel, owners, std::string(gr::scheduler::property::kEmplaceEdge), emplaceEdgeData(fft->blockUniqueName, "out", sink->blockUniqueName, "in"));
        } else {
            sendToScheduler(graphModel, owners, std::string(gr::scheduler::property::kEmplaceEdge), emplaceEdgeData(source->ownerBlock->blockUniqueName, source->portName, sink->blockUniqueName, "in"));
        }
        std::vector<std::string> sinkNames{sink->blockName};
        if (description->hasImaginarySink) {
            sinkNames.push_back(std::format("{}{}", sink->blockName, kImaginaryPartSuffix));
        }
        preview.chart = makeGraphPreviewChart(pluginLoader, preview.id, preview.chartKind, sinkNames);
    }
}

void GraphPreviews::replaceChartsIfChartKindChanged(gr::PluginLoader& pluginLoader) {
    for (GraphPreview& preview : previews) {
        if (preview.chart && registeredId(preview.chart->typeName()) != detail::chartTypeForPreviewChartKind(preview.chartKind)) {
            preview.chart = makeGraphPreviewChart(pluginLoader, preview.id, preview.chartKind, grc_compat::getBlockSinkNames(preview.chart.get()));
        }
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
    const auto found = std::ranges::find(previews, targetBlockUniqueName, &GraphPreview::targetBlockUniqueName);
    return found == previews.end() ? nullptr : std::to_address(found);
}

const GraphPreview* GraphPreviews::findById(std::uint64_t previewId) const {
    const auto found = std::ranges::find(previews, previewId, &GraphPreview::id);
    return found == previews.end() ? nullptr : std::to_address(found);
}

GraphPreviewInteraction drawGraphPreview(const GraphPreview& preview, ImVec2 size, bool highlighted, bool withCloseButton) {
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
    ImGui::SetCursorScreenPos(rect.Min);
    ImGui::Dummy(size);
    addItemNoBehavior(gr::od::detail::graphPreviewAreaLabel(preview.id), rect);

    if (highlighted) {
        drawList->AddRect(rect.Min, rect.Max, ImGui::GetColorU32(palette.flowgraphGraphPreviewTarget), rounding, ImDrawFlags_None, lookAndFeel.flowgraph.highlightThickness);
    }

    const ImRect closeButtonRect = graphPreviewCloseButtonRect(ImVec2{rect.Max.x, rect.Min.y});
    const bool   windowHovered   = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const bool   previewHovered  = windowHovered && ImGui::IsMouseHoveringRect(rect.Min, rect.Max);
    const bool   showCloseButton = withCloseButton && (previewHovered || (windowHovered && ImGui::IsMouseHoveringRect(closeButtonRect.Min, closeButtonRect.Max)));

    GraphPreviewInteraction interaction;
    bool                    closeButtonHovered = false;
    if (showCloseButton) {
        const auto closeButton   = drawGraphPreviewCloseButton(preview.id, closeButtonRect);
        interaction.closeClicked = closeButton.clicked;
        closeButtonHovered       = closeButton.hovered || closeButton.held;
    }
    interaction.hovered              = !interaction.closeClicked && (closeButtonHovered || previewHovered);
    interaction.doubleClicked        = interaction.hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    interaction.contextMenuRequested = interaction.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    return interaction;
}

GraphPreviewMenuChoice drawGraphPreviewChoiceMenuItems(UiGraphModel& graphModel, const GraphPreview& preview) {
    using enum GraphPreviewChartKind;
    GraphPreviewMenuChoice choice;
    for (const GraphPreviewChartKind chartKind : {Time, Frequency, Spectrogram, Complex}) {
        const bool               available = blocksNeededForPreview(graphModel, preview.targetBlockUniqueName, chartKind).has_value();
        const auto               disabled  = imw::Disabled(!available);
        const ChoiceMenuItemLook selectableLook{.icon = choiceMenuSelectableIcon(chartKind == preview.chartKind), .color = std::nullopt};
        if (choiceMenuAction(std::string(gr::meta::enumName(chartKind).value_or("")).c_str(), selectableLook)) {
            choice.chartKind = chartKind;
        }
    }
    choiceMenuSeparator();
    for (const auto& [label, axis] : {std::pair{kGraphPreviewAdjustXAxisMenu, charts::AxisKind::X}, std::pair{kGraphPreviewAdjustYAxisMenu, charts::AxisKind::Y}}) {
        auto disabled = imw::Disabled(preview.chart == nullptr);
        if (auto axisMenu = ChoiceSubmenu(label, ChoiceMenuItemLook{}, ChoiceMenuFlags::None)) {
            std::ignore = preview.chart->draw(charts::chartAxisMenuConfig(axis));
        }
    }
    choiceMenuSeparator();
    if (choiceMenuAction(kGraphPreviewCloseMenuItem)) {
        choice.close = true;
    }
    return choice;
}

} // namespace gr::od
