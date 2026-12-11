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
#include "components/StyledWidgets.hpp"

#include <gnuradio-4.0/PmtTypeHelpers.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/meta/utils.hpp>

#include <imgui_internal.h>
#include <magic_enum.hpp>
#include <magic_enum_utility.hpp>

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

[[nodiscard]] bool isComplexPortType(std::string_view portType) { return portType.starts_with("complex<"); }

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
    using enum charts::AxisPlacement;
    const auto makeAxisParameters = [](std::string_view axis, charts::AxisPlacement placement) { return gr::pmt::Value(gr::property_map{{"axis", std::string(axis)}, {"placement", std::string(gr::meta::enumName(placement).value_or(""))}}); };
    return gr::property_map{{std::pmr::string("axes"), gr::Tensor<gr::pmt::Value>(gr::data_from, {makeAxisParameters("X", Canvas), makeAxisParameters("Y", None)})}};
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

[[nodiscard]] std::string chartKindName(GraphPreviewChartKind chartKind) { return std::string(gr::meta::enumName(chartKind).value_or("")); }

constexpr std::string_view kArrowLeftIcon               = "\u{f060}";
constexpr std::string_view kArrowRightIcon              = "\u{f061}";
constexpr std::string_view kPreviousChartKindButtonIcon = kArrowLeftIcon;
constexpr std::string_view kNextChartKindButtonIcon     = kArrowRightIcon;

constexpr std::ptrdiff_t kPreviousChartKindDirection = -1;
constexpr std::ptrdiff_t kNextChartKindDirection     = 1;

/// cycle the chart kind enum from the preview's current chart kind, skipping chart kinds which cannot display the previewed port
/// @returns null if no other chart kind can display the previewed port
[[nodiscard]] std::optional<GraphPreviewChartKind> cycleChartKindEnum(UiGraphModel& graphModel, const GraphPreview& preview, std::ptrdiff_t direction) {
    for (GraphPreviewChartKind chartKind = magic_enum::enum_next_value_circular(preview.chartKind, direction); chartKind != preview.chartKind; chartKind = magic_enum::enum_next_value_circular(chartKind, direction)) {
        if (blocksNeededForPreview(graphModel, preview.targetBlockUniqueName, chartKind).has_value()) {
            return chartKind;
        }
    }
    return std::nullopt;
}

[[nodiscard]] float widestChartKindNameWidth() {
    return std::ranges::max(magic_enum::enum_values<GraphPreviewChartKind>() | std::views::transform([](GraphPreviewChartKind chartKind) { return ImGui::CalcTextSize(chartKindName(chartKind).c_str()).x; }));
}

/// Draw a button showing the name of @p chartKind followed by @p icon, with the name ellipsized if it does not fit
bool drawChartKindButton(const std::string& label, GraphPreviewChartKind chartKind, std::string_view icon, ImVec2 size) {
    const bool        pressed = button(label.c_str(), size);
    const ImRect      buttonRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    const ImGuiStyle& style = ImGui::GetStyle();

    ImFont*     iconFont  = LookAndFeel::instance().fontIconsSolid;
    const float fontSize  = ImGui::GetFontSize();
    const float iconWidth = iconFont->CalcTextSizeA(fontSize, FLT_MAX, 0.f, icon.data(), icon.data() + icon.size()).x;
    const float iconLeft  = buttonRect.Max.x - style.FramePadding.x - iconWidth;
    const float iconTop   = buttonRect.GetCenter().y - imw::calcGlyphBounds(iconFont, fontSize, icon).GetCenter().y;
    const float nameMaxX  = iconLeft - style.ItemInnerSpacing.x;
    const auto  clipRect  = ImVec4{buttonRect.Min.x, buttonRect.Min.y, buttonRect.Max.x, buttonRect.Max.y};
    auto*       drawList  = ImGui::GetWindowDrawList();

    const imw::StyleColor nameColor(ImGuiCol_Text, buttonContentsColor());
    const std::string     name = chartKindName(chartKind);
    ImGui::RenderTextEllipsis(drawList, buttonRect.Min + style.FramePadding, ImVec2{nameMaxX, buttonRect.Max.y}, nameMaxX, name.c_str(), nullptr, nullptr);
    drawList->AddText(iconFont, fontSize, ImVec2{iconLeft, iconTop}, ImGui::GetColorU32(ImGuiCol_Text), icon.data(), icon.data() + icon.size(), 0.f, &clipRect);
    return pressed;
}

void drawCenteredText(std::string_view text, float minX, float maxX, float top) {
    ImGui::SetCursorScreenPos(ImVec2{(minX + maxX - ImGui::CalcTextSize(text.data(), text.data() + text.size()).x) * .5f, top});
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
}

/// draw the name of the current chart type plus two buttons to go to the next and the previous type
/// @returns the chart kind the user switched to, if any
[[nodiscard]] std::optional<GraphPreviewChartKind> drawChartKindCarousel(UiGraphModel& graphModel, const GraphPreview& preview, ImVec2 topLeft, float maxX) {
    const float nameAreaWidth = widestChartKindNameWidth() + 2.f * ImGui::GetStyle().ItemSpacing.x;
    const auto  buttonSize    = ImVec2{std::max(0.f, (maxX - topLeft.x - nameAreaWidth) * .5f), ImGui::GetFrameHeight()};

    drawCenteredText(chartKindName(preview.chartKind), topLeft.x, maxX, topLeft.y);

    std::optional<GraphPreviewChartKind> requestedChartKind;
    if (const auto previous = cycleChartKindEnum(graphModel, preview, kPreviousChartKindDirection)) {
        ImGui::SetCursorScreenPos(topLeft);
        if (drawChartKindButton(detail::graphPreviewPreviousChartKindButtonLabel(preview.id), *previous, kPreviousChartKindButtonIcon, buttonSize)) {
            requestedChartKind = previous;
        }
    }
    if (const auto next = cycleChartKindEnum(graphModel, preview, kNextChartKindDirection)) {
        ImGui::SetCursorScreenPos(ImVec2{maxX - buttonSize.x, topLeft.y});
        if (drawChartKindButton(detail::graphPreviewNextChartKindButtonLabel(preview.id), *next, kNextChartKindButtonIcon, buttonSize)) {
            requestedChartKind = next;
        }
    }
    return requestedChartKind;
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

std::string detail::graphPreviewPreviousChartKindButtonLabel(std::uint64_t previewId) { return std::format("##previousGraphPreviewChartKind{}", previewId); }

std::string detail::graphPreviewNextChartKindButtonLabel(std::uint64_t previewId) { return std::format("##nextGraphPreviewChartKind{}", previewId); }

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
    const bool        isComplexStream = isComplexPortType(sourcePortType);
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

GraphPreviewChartKind detail::defaultChartKindForPortType(std::string_view portType) { //
    return isComplexPortType(portType) ? GraphPreviewChartKind::Complex : GraphPreviewChartKind::Time;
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

    const UiGraphPort* source  = getPreviewSourcePortForGraphPreviewTarget(graphModel, targetBlockUniqueName);
    auto               preview = source != nullptr ? requestGraphPreview(graphModel, targetBlockUniqueName, detail::defaultChartKindForPortType(source->portType), lastPreviewId + 1UZ, now) : std::nullopt;
    if (!preview) {
        return;
    }
    lastPreviewId         = preview->id;
    const auto emptySlot  = std::ranges::find_if(previews, [](const std::optional<GraphPreview>& slot) { return !slot.has_value(); });
    const auto targetSlot = emptySlot != previews.end() ? emptySlot : std::ranges::min_element(previews, std::less{}, [](const std::optional<GraphPreview>& slot) { return slot->lastSelectedTime; });
    *targetSlot           = std::move(preview); // update() removes the hidden blocks of a replaced preview
}

void GraphPreviews::setChartKind(UiGraphModel& graphModel, std::uint64_t previewId, GraphPreviewChartKind desiredChartKind) {
    const auto slot = findSlotById(previewId);
    if (slot == previews.end() || (*slot)->chartKind == desiredChartKind) {
        return;
    }
    GraphPreview& preview                         = **slot;
    const auto    blocksNeededForDesiredChartKind = blocksNeededForPreview(graphModel, preview.targetBlockUniqueName, desiredChartKind);
    if (!blocksNeededForDesiredChartKind) {
        return;
    }
    if (blocksNeededForDesiredChartKind == blocksNeededForPreview(graphModel, preview.targetBlockUniqueName, preview.chartKind)) {
        preview.chartKind = desiredChartKind; // we get this later with replaceChartsIfChartKindChanged()
        return;
    }
    auto recreated = requestGraphPreview(graphModel, preview.targetBlockUniqueName, desiredChartKind, lastPreviewId + 1UZ, preview.lastSelectedTime);
    if (!recreated) {
        return;
    }
    lastPreviewId = recreated->id;
    preview       = std::move(*recreated); // we can just overwrite the preview here since it is considered closed and will be cleaned up by removeUnusedGraphPreviewBlocks()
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
        const GraphPreviewChartKind chartKind = source != nullptr && detail::GraphPreviewNeededBlockDescription::create(preview.chartKind, source->portType) ? preview.chartKind : GraphPreviewChartKind::Time;
        auto                        recreated = requestGraphPreview(graphModel, preview.targetBlockUniqueName, chartKind, lastPreviewId + 1UZ, preview.lastSelectedTime);
        if (recreated) {
            assert(recreated->id >= lastPreviewId);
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
    for (GraphPreview& preview : occupiedPreviews()) {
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

GraphPreviewInteraction drawGraphPreview(UiGraphModel& graphModel, const GraphPreview& preview, ImVec2 size) {
    const auto&  lookAndFeel    = LookAndFeel::instance();
    const auto&  palette        = lookAndFeel.palette();
    const float  rounding       = lookAndFeel.flowgraph.graphPreviewRounding;
    const ImVec2 topLeft        = ImGui::GetCursorScreenPos();
    const float  carouselHeight = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
    const ImRect previewRect(topLeft, topLeft + size);
    const ImRect chartBackgroundRect(topLeft, topLeft + ImVec2{size.x, std::max(0.f, size.y - carouselHeight)});
    const ImVec2 inset{rounding, rounding};
    const ImRect chartRect(chartBackgroundRect.Min + inset, chartBackgroundRect.Max - inset);
    auto*        drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(chartBackgroundRect.Min, chartBackgroundRect.Max, ImGui::GetColorU32(palette.flowgraphGraphPreviewBg), rounding);

    if (preview.chart) {
        ImGui::SetCursorScreenPos(chartRect.Min);
        ImGui::PushClipRect(chartBackgroundRect.Min, chartBackgroundRect.Max, true);
        std::ignore = preview.chart->draw(charts::makeChartDrawConfigMap(charts::ChartMode::View, chartRect.GetSize()));
        ImGui::PopClipRect();
    }
    addItemNoBehavior(gr::od::detail::graphPreviewAreaLabel(preview.id), chartBackgroundRect);

    const bool windowHovered  = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const bool chartHovered   = windowHovered && ImGui::IsMouseHoveringRect(chartBackgroundRect.Min, chartBackgroundRect.Max);
    const bool previewHovered = windowHovered && ImGui::IsMouseHoveringRect(previewRect.Min, previewRect.Max);

    GraphPreviewInteraction interaction;
    bool                    closeButtonHovered = false;
    if (previewHovered) {
        interaction.closeClicked = drawGraphPreviewCloseButton(preview.id, chartBackgroundRect);
        closeButtonHovered       = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    }
    interaction.requestedChartKind = drawChartKindCarousel(graphModel, preview, ImVec2{chartRect.Min.x, chartBackgroundRect.Max.y + ImGui::GetStyle().ItemSpacing.y}, chartRect.Max.x);
    ImGui::SetCursorScreenPos(previewRect.Min);
    ImGui::Dummy(previewRect.GetSize());

    interaction.hovered              = !interaction.closeClicked && previewHovered;
    interaction.doubleClicked        = !closeButtonHovered && chartHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    interaction.contextMenuRequested = interaction.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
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

bool drawGraphPreviewChoiceMenuItems(const GraphPreview& preview) {
    for (const auto& [label, axis] : {std::pair{kGraphPreviewAdjustXAxisMenu, charts::AxisKind::X}, std::pair{kGraphPreviewAdjustYAxisMenu, charts::AxisKind::Y}}) {
        auto disabled = imw::Disabled(preview.chart == nullptr);
        if (auto axisMenu = ChoiceSubmenu(label, ChoiceMenuItemLook{}, ChoiceMenuFlags::None)) {
            std::ignore = preview.chart->draw(charts::chartAxisMenuConfig(axis));
        }
    }
    choiceMenuSeparator();
    return choiceMenuAction(kGraphPreviewCloseMenuItem);
}

} // namespace gr::od
