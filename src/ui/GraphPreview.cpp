#include "GraphPreview.hpp"

#include "Dashboard.hpp"
#include "charts/BlockTypes.hpp"
#include "charts/Chart.hpp"
#include "charts/SignalSink.hpp"
#include "charts/WaterfallPlot.hpp"
#include "charts/XYChart.hpp"
#include "charts/YYChart.hpp"
#include "common/AppState.hpp"
#include "common/Imw.hpp"
#include "components/DataTypeStyle.hpp"
#include "components/LcarsOutline.hpp"
#include "components/OverlayButton.hpp"
#include "components/StyledWidgets.hpp"

#include <gnuradio-4.0/PmtTypeHelpers.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/meta/utils.hpp>

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <format>
#include <iterator>
#include <numbers>
#include <ranges>

namespace gr::od {

namespace {

[[nodiscard]] std::optional<std::string_view> spectrumValueTypeOfPortType(std::string_view portType) {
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
    const auto                  makeAxisParameters = [](std::string_view axis, charts::AxisPlacement placement) { return gr::pmt::Value(gr::property_map{{"axis", std::string(axis)}, {"placement", std::string(gr::meta::enumName(placement).value_or(""))}}); };
    std::vector<gr::pmt::Value> axes;
    for (std::size_t axisIndex = 0UZ; axisIndex < charts::kMaxAxisCountOfKind; ++axisIndex) {
        axes.push_back(makeAxisParameters("X", Canvas));
        axes.push_back(makeAxisParameters("Y", None));
    }
    return gr::property_map{{std::pmr::string("axes"), gr::Tensor<gr::pmt::Value>(gr::data_from, axes)}};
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

[[nodiscard]] bool isPortPreviewable(const UiGraphPort& port) {
    const UiGraphPort* source = findOutputPortForPreviewOfPort(port);
    return source && detail::PreviewBlockTypes::create(GraphPreviewChartKind::Time, source->portType).has_value();
}

[[nodiscard]] std::vector<const UiGraphPort*> previewSourcePorts(UiGraphModel& graphModel, std::string_view targetBlockUniqueName, std::span<const std::string> portNames) {
    UiGraphBlock* target = graphModel.recursiveFindBlockByUniqueName(targetBlockUniqueName).block;
    if (target == nullptr) {
        return {};
    }
    if (!portNames.empty()) {
        return target->outputPorts() | std::views::filter([&](const UiGraphPort& port) { return std::ranges::contains(portNames, port.portName) && isPortPreviewable(port); }) | std::views::transform([](const UiGraphPort& port) { return &port; }) | std::ranges::to<std::vector>();
    }
    return findPortsForGraphPreview(*target) | std::views::transform([](const UiGraphPort* port) { return findOutputPortForPreviewOfPort(*port); }) | std::ranges::to<std::vector>();
}

/// nullopt: the chart kind cannot display the signal of a source
[[nodiscard]] std::optional<std::vector<detail::PreviewBlockTypes>> blocksNeededForPreview(std::span<const UiGraphPort* const> sources, GraphPreviewChartKind chartKind) {
    if (sources.empty()) {
        return std::nullopt;
    }
    std::vector<detail::PreviewBlockTypes> descriptions;
    for (const UiGraphPort* source : sources) {
        auto description = detail::PreviewBlockTypes::create(chartKind, source->portType);
        if (!description) {
            return std::nullopt;
        }
        descriptions.push_back(std::move(*description));
    }
    return descriptions;
}

[[nodiscard]] std::optional<std::vector<detail::PreviewBlockTypes>> blocksNeededForPreview(UiGraphModel& graphModel, const GraphPreview& preview, GraphPreviewChartKind chartKind) { //
    return blocksNeededForPreview(previewSourcePorts(graphModel, preview.targetBlockUniqueName, preview.portNames), chartKind);
}

[[nodiscard]] std::string sinkNameOfPreviewedPort(const UiGraphBlock& target, const UiGraphPort& source, std::size_t previewedPortIndex, bool isPortPeek) { // a port's peek beside the block's own preview
    if (isPortPeek) {
        return std::format("{}.{} preview", target.blockName, source.portName);
    }
    return previewedPortIndex == 0UZ ? std::format("{} preview", target.blockName) : std::format("{} input preview", target.blockName);
}

[[nodiscard]] std::optional<SignalColours::Brightness> sinkColorBrightnessForPreviewedPortIndex(std::size_t previewedPortIndex, std::size_t previewedPortCount) {
    if (previewedPortCount < 2UZ) {
        return std::nullopt;
    }
    // try to visually distinguish input vs. output signals
    using enum SignalColours::Brightness;
    return previewedPortIndex == 0UZ ? Bright : Dark;
}

/// nullopt: a block the chart kind needs has not arrived yet
[[nodiscard]] std::optional<std::vector<detail::GraphPreviewBlocksOfPort>> findPreviewBlocksOfSources(std::span<const UiGraphBlock* const> hiddenBlocks, const GraphPreview& preview, std::span<const UiGraphPort* const> sources) {
    const auto descriptions = blocksNeededForPreview(sources, preview.chartKind);
    if (!descriptions) {
        return std::nullopt;
    }
    using enum GraphPreviewBlockRole;
    std::vector<detail::GraphPreviewBlocksOfPort> blocksOfPorts;
    for (std::size_t i = 0UZ; i < sources.size(); ++i) {
        const UiGraphPort&               source      = *sources[i];
        const detail::PreviewBlockTypes& description = (*descriptions)[i];
        const UiGraphBlock*              sink        = findGraphPreviewBlock(hiddenBlocks, preview.id, Sink, source);
        const UiGraphBlock*              fft         = description.fftBlockType ? findGraphPreviewBlock(hiddenBlocks, preview.id, Fft, source) : nullptr;
        if (sink == nullptr || sink->parentBlock == nullptr || (description.fftBlockType && fft == nullptr)) {
            return std::nullopt;
        }
        blocksOfPorts.push_back(detail::GraphPreviewBlocksOfPort{.fft = fft, .sink = sink, .hasImaginarySink = description.hasImaginarySink});
    }
    return blocksOfPorts;
}

[[nodiscard]] bool havePreviewablePortsChanged(std::span<const UiGraphBlock* const> hiddenBlocks, const GraphPreview& preview, std::span<const UiGraphPort* const> sources) {
    const std::vector<const UiGraphBlock*> sinks              = findGraphPreviewBlocks(hiddenBlocks, preview.id, GraphPreviewBlockRole::Sink);
    const auto                             isSinkOfAnySource  = [sources](const UiGraphBlock* sink) { return std::ranges::any_of(sources, [sink](const UiGraphPort* source) { return wasHiddenBlockIntendedToPreviewPort(*sink, *source); }); };
    const auto                             hasSinkOfSource    = [&sinks](const UiGraphPort* source) { return std::ranges::any_of(sinks, [source](const UiGraphBlock* sink) { return wasHiddenBlockIntendedToPreviewPort(*sink, *source); }); };
    const bool                             hasSinkOfNoSource  = !std::ranges::all_of(sinks, isSinkOfAnySource);
    const bool                             lacksSinkOfASource = preview.chart != nullptr && !std::ranges::all_of(sources, hasSinkOfSource); // before the chart is made, a missing sink may still arrive
    return hasSinkOfNoSource || lacksSinkOfASource;
}

void requestEdgesToGraphPreviewBlocksFromPort(UiGraphModel& graphModel, const UiGraphPort& source, const detail::GraphPreviewBlocksOfPort& blocksOfPort) {
    const std::optional<SchedulerGraphPair> owners = ownersFor(*blocksOfPort.sink);
    assert(owners.has_value());
    if (blocksOfPort.fft) {
        graphModel.sendMessage(toScheduler(*owners, gr::scheduler::property::kEmplaceEdge, emplaceEdgeData(source.ownerBlock->blockUniqueName, source.portName, blocksOfPort.fft->blockUniqueName, "in")));
        graphModel.sendMessage(toScheduler(*owners, gr::scheduler::property::kEmplaceEdge, emplaceEdgeData(blocksOfPort.fft->blockUniqueName, "out", blocksOfPort.sink->blockUniqueName, "in")));
    } else {
        graphModel.sendMessage(toScheduler(*owners, gr::scheduler::property::kEmplaceEdge, emplaceEdgeData(source.ownerBlock->blockUniqueName, source.portName, blocksOfPort.sink->blockUniqueName, "in")));
    }
}

[[nodiscard]] std::vector<GraphPreviewChartKind> chartKindsAvailableForPreview(UiGraphModel& graphModel, const GraphPreview& preview) {
    const auto isAvailable = [&](GraphPreviewChartKind chartKind) { return blocksNeededForPreview(graphModel, preview, chartKind).has_value(); };
    return gr::meta::enumValues<GraphPreviewChartKind>() | std::views::filter(isAvailable) | std::ranges::to<std::vector>();
}

[[nodiscard]] std::shared_ptr<gr::BlockModel> makeGraphPreviewChart(const gr::BlockRegistry& registry, std::uint64_t previewId, GraphPreviewChartKind chartKind, const std::vector<std::string>& sinkNames) {
    gr::property_map properties  = chartSettingsForPreview(chartKind);
    properties["chart_name"]     = std::format("graph preview {}", previewId);
    properties["data_sinks"]     = grc_compat::sinkNamesTensor(sinkNames);
    properties["ui_constraints"] = makeUiConstraintsForGraphPreviewChart();
    auto created                 = registry.create(detail::chartTypeForPreviewChartKind(chartKind), properties);
    if (!created) {
        return nullptr;
    }
    std::shared_ptr<gr::BlockModel> chart = std::move(*created);
    if (chart) {
        // in no graph: no emplacement calls init(), which applies the settings above
        chart->init(std::make_shared<gr::Sequence>(), gr::thread_pool::kDefaultIoPoolId);
    }
    return chart;
}

/// nullopt: the chart kind cannot display the target's previewed ports
[[nodiscard]] std::optional<GraphPreview> requestGraphPreview(UiGraphModel& graphModel, std::string_view targetBlockUniqueName, std::span<const std::string> portNames, GraphPreviewChartKind chartKind, std::chrono::steady_clock::time_point lastSelectedTime) {
    const UiGraphBlock*                   target       = graphModel.recursiveFindBlockByUniqueName(targetBlockUniqueName).block;
    const std::vector<const UiGraphPort*> sources      = previewSourcePorts(graphModel, targetBlockUniqueName, portNames);
    const auto                            descriptions = blocksNeededForPreview(sources, chartKind);
    if (!descriptions || !target->parentBlock) {
        return std::nullopt;
    }
    const std::uint64_t previewId = graphModel.issueGraphPreviewId();
    for (std::size_t i = 0UZ; i < sources.size(); ++i) {
        (*descriptions)[i].makeEmplaceRequests(graphModel, *target, *sources[i], previewId, sinkNameOfPreviewedPort(*target, *sources[i], i, !portNames.empty()), sinkColorBrightnessForPreviewedPortIndex(i, sources.size()));
    }
    return GraphPreview{.targetBlockUniqueName = target->blockUniqueName, .portNames = portNames | std::ranges::to<std::vector<std::string>>(), .chartKind = chartKind, .id = previewId, .lastSelectedTime = lastSelectedTime, .chart = nullptr};
}

[[nodiscard]] std::string chartKindName(GraphPreviewChartKind chartKind) { return std::string(gr::meta::enumName(chartKind).value_or("")); }

struct ChartKindCarouselNeighbors {
    GraphPreviewChartKind previous;
    GraphPreviewChartKind next;
};

/// wrapping around at the ends; nullopt: no other chart kind to switch to
[[nodiscard]] std::optional<ChartKindCarouselNeighbors> chartKindCarouselNeighbors(std::span<const GraphPreviewChartKind> availableChartKinds, GraphPreviewChartKind current) {
    if (availableChartKinds.size() < 2UZ) {
        return std::nullopt;
    }
    const auto found = std::ranges::find(availableChartKinds, current);
    if (found == availableChartKinds.end()) {
        return ChartKindCarouselNeighbors{.previous = availableChartKinds.back(), .next = availableChartKinds.front()};
    }
    const auto        index = static_cast<std::size_t>(std::distance(availableChartKinds.begin(), found));
    const std::size_t count = availableChartKinds.size();
    return ChartKindCarouselNeighbors{.previous = availableChartKinds[(index + count - 1UZ) % count], .next = availableChartKinds[(index + 1UZ) % count]};
}

constexpr std::string_view kPreviousChartKindIcon = "\u{f04a}"; // backward
constexpr std::string_view kNextChartKindIcon     = "\u{f04e}"; // forward

[[nodiscard]] float carouselButtonSide() { return ImGui::GetFrameHeight(); }

[[nodiscard]] bool drawCarouselButton(const std::string& label, GraphPreviewChartKind target) {
    const float side    = carouselButtonSide(); // of the text font, before pushing the icon font
    bool        pressed = false;
    {
        const imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
        pressed = button(label.c_str(), ImVec2{side, side});
    }
    setItemTooltip("%s", chartKindName(target).c_str());
    return pressed;
}

void drawCenteredEllipsizedText(std::string_view text, float minX, float maxX, float rowTop) {
    const ImVec2 textSize = ImGui::CalcTextSize(text.data(), text.data() + text.size());
    const ImVec2 textMin{std::max(minX, (minX + maxX - textSize.x) * .5f), rowTop + ImGui::GetStyle().FramePadding.y};
    const ImVec2 backdropPadding{ImGui::GetStyle().FramePadding.x / 2.f, ImGui::GetStyle().FramePadding.y / 2.f};
    ImVec4       backdrop = LookAndFeel::instance().palette().flowgraph.graphPreviewBackground;
    backdrop.w *= LookAndFeel::instance().flowgraph.graphPreviewTitleBackdropAlpha;
    ImGui::GetWindowDrawList()->AddRectFilled(textMin - backdropPadding, ImVec2{std::min(maxX, textMin.x + textSize.x), textMin.y + textSize.y} + backdropPadding, ImGui::GetColorU32(backdrop), backdropPadding.y);
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), textMin, ImVec2{maxX, textMin.y + textSize.y}, maxX, text.data(), text.data() + text.size(), &textSize);
}

[[nodiscard]] std::string chartKindCarouselText(UiGraphModel& graphModel, const GraphPreview& preview, GraphPreviewStyle style) {
    const std::string chartKind = chartKindName(preview.chartKind);
    // an inline preview is drawn next to its block, which shows the block name
    const UiGraphBlock* target = style == GraphPreviewStyle::Inline ? nullptr : graphModel.recursiveFindBlockByUniqueName(preview.targetBlockUniqueName).block;
    return target == nullptr ? chartKind : std::format("{} - {}", target->blockName, chartKind);
}

[[nodiscard]] std::optional<GraphPreviewChartKind> drawChartKindCarousel(UiGraphModel& graphModel, const GraphPreview& preview, GraphPreviewStyle style, ImVec2 topLeft, float maxX) {
    const std::vector<GraphPreviewChartKind>        availableChartKinds = chartKindsAvailableForPreview(graphModel, preview);
    const std::optional<ChartKindCarouselNeighbors> neighbors           = chartKindCarouselNeighbors(availableChartKinds, preview.chartKind);
    const std::string                               text                = chartKindCarouselText(graphModel, preview, style);
    if (!neighbors) {
        drawCenteredEllipsizedText(text, topLeft.x, maxX, topLeft.y);
        return {};
    }

    const float buttonSide = carouselButtonSide();
    drawCenteredEllipsizedText(text, topLeft.x + buttonSide, maxX - buttonSide, topLeft.y);

    std::optional<GraphPreviewChartKind> requested;
    const auto                           carouselButton = [&requested](const std::string& label, GraphPreviewChartKind target) {
        if (drawCarouselButton(label, target)) {
            requested = target;
        }
    };
    ImGui::SetCursorScreenPos(topLeft);
    carouselButton(detail::graphPreviewPreviousChartKindButtonLabel(preview.id), neighbors->previous);
    ImGui::SetCursorScreenPos(ImVec2{maxX - buttonSide, topLeft.y});
    carouselButton(detail::graphPreviewNextChartKindButtonLabel(preview.id), neighbors->next);
    return requested;
}

constexpr std::string_view kXmarkIcon = "\u{f00d}";

[[nodiscard]] bool drawGraphPreviewCloseButton(std::uint64_t previewId, const ImRect& previewRect) {
    const Palette& palette = LookAndFeel::instance().palette();
    const float    side    = ImGui::GetFrameHeight(); // of the text font, before pushing the icon font
    const float    inset   = ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetCursorScreenPos(ImVec2{previewRect.Max.x - inset - side, previewRect.Min.y + inset});

    const imw::StyleColor buttonColor(ImGuiCol_Button, palette.flowgraph.graphPreviewCloseButton);
    const imw::StyleColor buttonHoveredColor(ImGuiCol_ButtonHovered, palette.flowgraph.graphPreviewCloseButtonHovered);
    const imw::StyleColor buttonActiveColor(ImGuiCol_ButtonActive, palette.flowgraph.graphPreviewCloseButtonActive);
    return glyphButton(detail::graphPreviewCloseButtonLabel(previewId).c_str(), ImVec2{side, side}, palette.flowgraph.graphPreviewCloseButtonIcon);
}

} // namespace

std::vector<std::string> detail::chartSinkNamesForPreview(std::span<const GraphPreviewBlocksOfPort> blocksOfPorts, GraphPreviewChartKind chartKind) {
    const std::size_t        shownPortCount = chartKind == GraphPreviewChartKind::Spectrogram ? std::min(blocksOfPorts.size(), 1UZ) : blocksOfPorts.size();
    std::vector<std::string> sinkNames;
    for (const GraphPreviewBlocksOfPort& blocksOfPort : blocksOfPorts.first(shownPortCount)) {
        sinkNames.push_back(blocksOfPort.sink->blockName);
        if (blocksOfPort.hasImaginarySink) {
            sinkNames.push_back(std::format("{}{}", blocksOfPort.sink->blockName, kImaginaryPartSuffix));
        }
    }
    return sinkNames;
}

std::string detail::graphPreviewAreaLabel(std::uint64_t previewId) { return std::format("graphPreview##{}", previewId); }

std::string detail::graphPreviewCloseButtonLabel(std::uint64_t previewId) { return std::format("{}##closeGraphPreview{}", kXmarkIcon, previewId); }

std::string detail::graphPreviewPreviousChartKindButtonLabel(std::uint64_t previewId) { return std::format("{}##previousGraphPreviewChartKind{}", kPreviousChartKindIcon, previewId); }

std::string detail::graphPreviewNextChartKindButtonLabel(std::uint64_t previewId) { return std::format("{}##nextGraphPreviewChartKind{}", kNextChartKindIcon, previewId); }

void detail::PreviewBlockTypes::makeEmplaceRequests(UiGraphModel& graphModel, const UiGraphBlock& target, const UiGraphPort& source, std::uint64_t graphPreviewId, std::string_view sinkName, std::optional<SignalColours::Brightness> sinkColorBrightness) const {
    const std::optional<SchedulerGraphPair> targetOwners = ownersFor(target);
    assert(targetOwners.has_value());
    const std::string uniqueSinkName = graphModel.nameRegistry.ensureNameIsUnique(sinkName);
    if (fftBlockType) {
        const gr::property_map fftProperties{
            {"name", graphModel.nameRegistry.ensureNameIsUnique(std::format("{} fft", sinkName))},
            {"disconnect_on_done", false},
            {"ui_constraints", hiddenBlockConstraints(graphPreviewId, GraphPreviewBlockRole::Fft, source)},
        };
        graphModel.sendMessage(toScheduler(*targetOwners, gr::scheduler::property::kEmplaceBlock, {{gr::message::key::kType, *fftBlockType}, {gr::message::key::kProperties, fftProperties}}));
    }
    gr::property_map sinkConstraints = hiddenBlockConstraints(graphPreviewId, GraphPreviewBlockRole::Sink, source);
    if (sinkColorBrightness) {
        sinkConstraints[std::pmr::string(SignalColours::kBrightnessUiConstraintsKey)] = std::string(gr::meta::enumName(*sinkColorBrightness).value_or(""));
    }
    graphModel.sendMessage(toScheduler(*targetOwners, gr::scheduler::property::kEmplaceBlock, //
        {{gr::message::key::kType, sinkBlockType}, {gr::message::key::kProperties, gr::property_map{{"name", uniqueSinkName}, {"signal_name", uniqueSinkName}, {"ui_constraints", std::move(sinkConstraints)}}}}));
}

std::optional<detail::PreviewBlockTypes> detail::PreviewBlockTypes::create(GraphPreviewChartKind chartKind, std::string_view sourcePortType) {
    const std::string sinkType        = plotSinkType(sourcePortType);
    const bool        isComplexStream = isComplexPortType(sourcePortType);
    if (!plotSinkTypes().contains(sinkType) || sourcePortType.starts_with("gr::Tensor<") || isEventDataType(sourcePortType)) {
        return std::nullopt;
    }

    using enum GraphPreviewChartKind;
    switch (chartKind) {
    case Time: return PreviewBlockTypes{.fftBlockType = std::nullopt, .sinkBlockType = sinkType, .hasImaginarySink = isComplexStream};
    case Frequency:
    case Spectrogram: {
        const auto spectrumType = spectrumValueTypeOfPortType(sourcePortType);
        if (!spectrumType) {
            return std::nullopt;
        }
        return PreviewBlockTypes{
            .fftBlockType     = std::format("gr::blocks::fft::FFT<{}, gr::DataSet<{}>>", sourcePortType, *spectrumType),
            .sinkBlockType    = plotSinkType(std::format("gr::DataSet<{}>", *spectrumType)),
            .hasImaginarySink = false,
        };
    }
    case Complex:
        if (!isComplexStream) {
            return std::nullopt;
        }
        return PreviewBlockTypes{.fftBlockType = std::nullopt, .sinkBlockType = sinkType, .hasImaginarySink = true};
    }
    std::unreachable();
}

std::string_view detail::chartTypeForPreviewChartKind(GraphPreviewChartKind chartKind) {
    using enum GraphPreviewChartKind;
    switch (chartKind) {
    case Time:
    case Frequency: return registeredId<charts::XYChart>();
    case Spectrogram: return registeredId<charts::WaterfallPlot>();
    case Complex: return registeredId<charts::YYChart>();
    }
    std::unreachable();
}

GraphPreviewChartKind detail::defaultChartKindForPortType(std::string_view portType) { return isComplexPortType(portType) ? GraphPreviewChartKind::Complex : GraphPreviewChartKind::Time; }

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

GraphPreviewStyle effectiveGraphPreviewStyle() { return gAppState.graphPreviewStyle.value_or(LookAndFeel::instance().flowgraph.graphPreviewStyle); }

std::size_t effectiveGraphPreviewMaxCount() { return std::clamp(gAppState.graphPreviewMaxCount.value_or(LookAndFeel::instance().flowgraph.graphPreviewMaxCount), 1UZ, kMaxGraphPreviewCount); }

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

void GraphPreviews::select(UiGraphModel& graphModel, std::string_view targetBlockUniqueName, std::chrono::steady_clock::time_point now) {
    assert(areGraphPreviewsEnabled());
    previewPool.resize(effectiveGraphPreviewMaxCount()); // update() removes the hidden blocks of the previews which no longer fit

    if (GraphPreview* existing = findPreviewOfBlock(targetBlockUniqueName)) {
        existing->lastSelectedTime = now;
        return;
    }

    const std::vector<const UiGraphPort*> sources     = previewSourcePorts(graphModel, targetBlockUniqueName, {});
    const bool                            isPeekedNow = peeks.size() == 1UZ && peeks.front() && peeks.front()->targetBlockUniqueName == targetBlockUniqueName && peeks.front()->portNames.empty();
    auto                                  preview     = isPeekedNow ? std::exchange(peeks.front(), std::nullopt) : sources.empty() ? std::nullopt : requestGraphPreview(graphModel, targetBlockUniqueName, {}, detail::defaultChartKindForPortType(sources.front()->portType), now);
    if (!preview) {
        return;
    }
    const auto emptySlot  = std::ranges::find_if(previewPool, [](const std::optional<GraphPreview>& slot) { return !slot.has_value(); });
    const auto targetSlot = emptySlot != previewPool.end() ? emptySlot : std::ranges::min_element(previewPool, std::less{}, [](const std::optional<GraphPreview>& slot) { return slot->lastSelectedTime; });
    *targetSlot           = std::move(preview); // update() removes the hidden blocks of a replaced preview
}

void GraphPreviews::setChartKind(UiGraphModel& graphModel, std::uint64_t previewId, GraphPreviewChartKind desiredChartKind) {
    GraphPreview* found = findPreviewWithId(previewId);
    if (found == nullptr || found->chartKind == desiredChartKind) {
        return;
    }
    GraphPreview& preview                         = *found;
    const auto    blocksNeededForDesiredChartKind = blocksNeededForPreview(graphModel, preview, desiredChartKind);
    if (!blocksNeededForDesiredChartKind) {
        return;
    }
    if (blocksNeededForDesiredChartKind == blocksNeededForPreview(graphModel, preview, preview.chartKind)) {
        preview.chartKind = desiredChartKind; // remakeChartsOfChangedKind() makes its chart
        return;
    }
    auto recreated = requestGraphPreview(graphModel, preview.targetBlockUniqueName, preview.portNames, desiredChartKind, preview.lastSelectedTime);
    if (!recreated) {
        return;
    }
    preview = std::move(*recreated); // removeBlocksOfClosedPreviews() removes the blocks of the replaced one
}

void GraphPreviews::recreatePreviewsWithChangedPorts(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (std::optional<GraphPreview>& slot : slotsView()) {
        if (!slot) {
            continue;
        }
        const GraphPreview&                   preview = *slot;
        const std::vector<const UiGraphPort*> sources = previewSourcePorts(graphModel, preview.targetBlockUniqueName, preview.portNames);
        if (!havePreviewablePortsChanged(hiddenBlocks, preview, sources)) {
            continue;
        }
        const GraphPreviewChartKind chartKind = blocksNeededForPreview(sources, preview.chartKind) ? preview.chartKind : GraphPreviewChartKind::Time;
        slot                                  = requestGraphPreview(graphModel, preview.targetBlockUniqueName, preview.portNames, chartKind, preview.lastSelectedTime); // removeBlocksOfClosedPreviews() removes the blocks of the replaced one
    }
}

void GraphPreviews::makeChartsOfEmplacedPreviews(UiGraphModel& graphModel, const gr::BlockRegistry& registry, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (GraphPreview& preview : shownPreviewsView() | std::views::filter([](const GraphPreview& shown) { return shown.chart == nullptr; })) {
        const std::vector<const UiGraphPort*> sources       = previewSourcePorts(graphModel, preview.targetBlockUniqueName, preview.portNames);
        const auto                            blocksOfPorts = findPreviewBlocksOfSources(hiddenBlocks, preview, sources);
        if (!blocksOfPorts) {
            continue;
        }
        for (std::size_t i = 0UZ; i < sources.size(); ++i) {
            requestEdgesToGraphPreviewBlocksFromPort(graphModel, *sources[i], (*blocksOfPorts)[i]);
        }
        preview.chart = makeGraphPreviewChart(registry, preview.id, preview.chartKind, detail::chartSinkNamesForPreview(*blocksOfPorts, preview.chartKind));
    }
}

void GraphPreviews::remakeChartsOfChangedKind(UiGraphModel& graphModel, const gr::BlockRegistry& registry, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (GraphPreview& preview : shownPreviewsView()) {
        if (!preview.chart || registeredId(preview.chart->typeName()) == detail::chartTypeForPreviewChartKind(preview.chartKind)) {
            continue;
        }
        if (const auto blocksOfPorts = findPreviewBlocksOfSources(hiddenBlocks, preview, previewSourcePorts(graphModel, preview.targetBlockUniqueName, preview.portNames))) {
            preview.chart = makeGraphPreviewChart(registry, preview.id, preview.chartKind, detail::chartSinkNamesForPreview(*blocksOfPorts, preview.chartKind));
        }
    }
}

void GraphPreviews::removeBlocksOfClosedPreviews(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (const UiGraphBlock* block : hiddenBlocks) {
        const std::optional<std::uint64_t>      previewId = getGraphPreviewIdOfHiddenBlock(*block);
        const std::optional<SchedulerGraphPair> owners    = ownersFor(*block);
        if (previewId && !findPreviewWithId(*previewId) && !_blocksWithPendingRemoveRequest.contains(block->blockUniqueName) && owners) {
            graphModel.sendMessage(toScheduler(*owners, gr::scheduler::property::kRemoveBlock, {{gr::message::key::kUniqueName, block->blockUniqueName}}));
            _blocksWithPendingRemoveRequest.insert(block->blockUniqueName);
        }
    }
    std::erase_if(_blocksWithPendingRemoveRequest, [&graphModel](const std::string& uniqueName) { return !graphModel.recursiveFindBlockByUniqueName(uniqueName); });
}

void GraphPreviews::peekAt(UiGraphModel& graphModel, std::string_view targetBlockUniqueName, std::span<const std::string> portNames, std::chrono::steady_clock::time_point now) {
    using PortNames                           = std::vector<std::string>;
    const std::vector<PortNames> signalsShown = portNames.size() < 2UZ ? std::vector<PortNames>{PortNames(portNames.begin(), portNames.end())} : portNames | std::views::transform([](const std::string& port) { return PortNames{port}; }) | std::ranges::to<std::vector>();
    const auto                   isPeekOf     = [&targetBlockUniqueName](const std::optional<GraphPreview>& peek, const PortNames& shown) { return peek && peek->targetBlockUniqueName == targetBlockUniqueName && peek->portNames == shown; };
    const bool                   isPeeked     = peeks.size() == signalsShown.size() && std::ranges::equal(peeks, signalsShown, isPeekOf);
    if (isPeeked || (portNames.empty() && findPreviewOfBlock(targetBlockUniqueName) != nullptr)) {
        return;
    }
    std::vector<std::optional<GraphPreview>> shownPeeks;
    for (const PortNames& shown : signalsShown) { // a signal shown already keeps its peek, one that cannot be shown is asked for again, which emplaces nothing
        if (const auto kept = std::ranges::find_if(peeks, [&](const std::optional<GraphPreview>& peek) { return isPeekOf(peek, shown); }); kept != peeks.end()) {
            shownPeeks.push_back(std::exchange(*kept, std::nullopt));
            continue;
        }
        const std::vector<const UiGraphPort*> sources = previewSourcePorts(graphModel, targetBlockUniqueName, shown);
        shownPeeks.push_back(sources.empty() ? std::nullopt : requestGraphPreview(graphModel, targetBlockUniqueName, shown, detail::defaultChartKindForPortType(sources.front()->portType), now));
    }
    peeks = std::move(shownPeeks); // update() removes the blocks of a replaced peek
}

std::vector<const GraphPreview*> GraphPreviews::peeked(std::string_view targetBlockUniqueName, std::span<const std::string> portNames) const {
    if (const GraphPreview* whole = portNames.empty() ? findPreviewOfBlock(targetBlockUniqueName) : nullptr) {
        return {whole};
    }
    const auto ofThisPeek = [&](const std::optional<GraphPreview>& peek) { return peek && peek->targetBlockUniqueName == targetBlockUniqueName && (portNames.empty() ? peek->portNames.empty() : peek->portNames.size() == 1UZ && std::ranges::contains(portNames, peek->portNames.front())); };
    return peeks | std::views::filter(ofThisPeek) | std::views::transform([](const std::optional<GraphPreview>& peek) { return &*peek; }) | std::ranges::to<std::vector>();
}

GraphPreviewInteraction GraphPreview::draw(UiGraphModel& graphModel, ImVec2 size, GraphPreviewStyle style) const {
    const auto&  lookAndFeel    = LookAndFeel::instance();
    const auto&  palette        = lookAndFeel.palette();
    const float  rounding       = lookAndFeel.flowgraph.graphPreviewRounding;
    const ImVec2 topLeft        = ImGui::GetCursorScreenPos();
    const float  carouselHeight = ImGui::GetFrameHeight();
    const ImRect rect(topLeft, topLeft + ImVec2{size.x, std::max(0.f, size.y)});
    const float  inset = rounding * (1.f - std::numbers::sqrt2_v<float> / 2.f); // the chart's corners stay inside the rounded background
    const ImRect chartRect(rect.Min + ImVec2{inset, inset}, rect.Max - ImVec2{inset, inset});
    auto*        drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(rect.Min, rect.Max, ImGui::GetColorU32(palette.flowgraph.graphPreviewBackground), rounding);

    if (chart) {
        ImGui::SetCursorScreenPos(chartRect.Min);
        ImGui::PushClipRect(rect.Min, rect.Max, true);
        gr::property_map chartConfig = charts::makeChartDrawConfig(charts::ChartMode::View, chartRect.GetSize());
        std::ignore                  = chart->draw(chartConfig);
        ImGui::PopClipRect();
    }
    std::ignore = components::markItemRectForTesting(gr::od::detail::graphPreviewAreaLabel(id).c_str(), rect);

    const bool windowHovered  = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const bool chartHovered   = windowHovered && ImGui::IsMouseHoveringRect(rect.Min, rect.Max);
    const bool previewHovered = windowHovered && ImGui::IsMouseHoveringRect(topLeft, topLeft + size);

    bool closeClicked       = false;
    bool closeButtonHovered = false;
    if (previewHovered) {
        closeClicked       = drawGraphPreviewCloseButton(id, ImRect(rect.Min + ImVec2{0.f, carouselHeight}, rect.Max));
        closeButtonHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    }
    const std::optional<GraphPreviewChartKind> requestedChartKind = drawChartKindCarousel(graphModel, *this, style, chartRect.Min, chartRect.Max.x);
    ImGui::SetCursorScreenPos(topLeft);
    ImGui::Dummy(size);

    using enum GraphPreviewInteraction::Action;
    const bool hovered = !closeClicked && previewHovered;
    const auto action  = [&] {
        if (closeClicked) {
            return CloseClicked;
        }
        if (requestedChartKind) {
            return ChartKindRequested;
        }
        if (!closeButtonHovered && chartHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            return DoubleClicked;
        }
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            return ContextMenuRequested;
        }
        return None;
    }();
    return GraphPreviewInteraction{.hovered = hovered, .action = action, .requestedChartKind = requestedChartKind.value_or(chartKind)};
}

GraphPreviewInteraction drawDockedGraphPreview(UiGraphModel& graphModel, const GraphPreview& preview, const ImRect& slot, bool highlighted) {
    const LookAndFeel& lookAndFeel = LookAndFeel::instance();
    if (!lookAndFeel.flowgraph.bandOutlines) {
        ImGui::SetCursorScreenPos(slot.Min);
        const GraphPreviewInteraction interaction = preview.draw(graphModel, slot.GetSize(), GraphPreviewStyle::BottomDock);
        if (highlighted) {
            ImGui::GetWindowDrawList()->AddRect(slot.Min, slot.Max, LookAndFeel::getColorU32ImGui(LookAndFeel::instance().palette().flowgraph.graphPreviewTarget), lookAndFeel.flowgraph.graphPreviewRounding, ImDrawFlags_None, lookAndFeel.flowgraph.highlightThickness);
        }
        return interaction;
    }
    const lcars::Outline outline{
        .outer             = slot,
        .sideBandThickness = lookAndFeel.flowgraph.graphPreviewOutlineSideBandThickness,
        .edgeBandThickness = lookAndFeel.flowgraph.graphPreviewOutlineEdgeBandThickness,
        .outerRounding     = lookAndFeel.flowgraph.graphPreviewOutlineOuterRounding,
        .innerRounding     = lookAndFeel.flowgraph.graphPreviewOutlineInnerRounding,
    };
    const auto [left, middle, right] = lcars::regionsOfThreeSegmentsAlongAxis(slot, ImGuiAxis_X, lookAndFeel.flowgraph.graphPreviewOutlineMiddleFraction, lookAndFeel.flowgraph.outlineSegmentGap);
    const auto&      highlights      = lookAndFeel.palette().highlights;
    const auto       segmentColor    = [highlighted, &highlights](const ImVec4& color) { return LookAndFeel::getColorU32ImGui(highlighted ? highlights[3] : color); };
    const std::array segments{
        lcars::Segment{.region = left, .color = segmentColor(highlights[1])},
        lcars::Segment{.region = middle, .color = segmentColor(highlights[2])},
        lcars::Segment{.region = right, .color = segmentColor(highlights[0])},
    };
    lcars::drawOutline(ImGui::GetWindowDrawList(), outline, segments);
    const ImRect inside = outline.inner();
    ImGui::SetCursorScreenPos(inside.Min);
    return preview.draw(graphModel, inside.GetSize(), GraphPreviewStyle::BottomDock);
}

bool drawGraphPreviewChoiceMenuItems(const GraphPreview& preview) {
    using enum charts::AxisKind;
    for (const charts::AxisKind axis : {X, Y}) {
        if (preview.chart != nullptr) {
            std::ignore = preview.chart->draw(charts::makeChartAxisMenuConfig(axis));
            continue;
        }
        auto disabled = imw::Disabled(true);
        std::ignore   = ChoiceSubmenu(charts::axisAdjustmentMenuLabel(axis, 0UZ, 1UZ).c_str(), ChoiceMenuItemLook{}, ChoiceMenuFlags::None);
    }
    choiceMenuSeparator();
    return choiceMenuAction(kGraphPreviewCloseMenuItem);
}

} // namespace gr::od
