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
#include <ranges>

namespace gr::od {

namespace {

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

[[nodiscard]] std::optional<std::vector<detail::GraphPreviewNeededBlockDescription>> blocksNeededForPreview(UiGraphModel& graphModel, std::string_view targetBlockUniqueName, GraphPreviewChartKind chartKind) { //
    return blocksNeededForPreview(getPreviewSourcePortsForGraphPreviewTarget(graphModel, targetBlockUniqueName), chartKind);
}

/// the name of the sink of the port with the given index in findPortsForGraphPreview(), which the name of its fft is made from
[[nodiscard]] std::string sinkNameOfPreviewedPort(const UiGraphBlock& target, std::size_t previewedPortIndex) { //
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

/// @returns one entry per source port, in the same order, or null if a graph preview block that the chart kind needs has not arrived yet
[[nodiscard]] std::optional<std::vector<detail::GraphPreviewBlocksOfPort>> findGraphPreviewBlocksForEveryPreviewedPort(std::span<const UiGraphBlock* const> hiddenBlocks, const GraphPreview& preview, std::span<const UiGraphPort* const> sources) {
    const auto descriptions = blocksNeededForPreview(sources, preview.chartKind);
    if (!descriptions) {
        return std::nullopt;
    }
    using enum GraphPreviewBlockRole;
    std::vector<detail::GraphPreviewBlocksOfPort> blocksOfPorts;
    for (std::size_t i = 0UZ; i < sources.size(); ++i) {
        const UiGraphPort&                                source      = *sources[i];
        const detail::GraphPreviewNeededBlockDescription& description = (*descriptions)[i];
        const UiGraphBlock*                               sink        = findGraphPreviewBlock(hiddenBlocks, preview.id, Sink, source);
        const UiGraphBlock*                               fft         = description.fftBlockType ? findGraphPreviewBlock(hiddenBlocks, preview.id, Fft, source) : nullptr;
        if (sink == nullptr || sink->parentBlock == nullptr || (description.fftBlockType && fft == nullptr)) {
            return std::nullopt;
        }
        blocksOfPorts.push_back(detail::GraphPreviewBlocksOfPort{.fft = fft, .sink = sink, .hasImaginarySink = description.hasImaginarySink});
    }
    return blocksOfPorts;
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

constexpr std::array kAllGraphPreviewChartKinds = [] {
    using enum GraphPreviewChartKind;
    return std::array{Time, Frequency, Spectrogram, Complex};
}();

[[nodiscard]] std::vector<GraphPreviewChartKind> chartKindsAvailableForPreview(UiGraphModel& graphModel, std::string_view targetBlockUniqueName) {
    std::vector<GraphPreviewChartKind> availableChartKinds;
    for (const GraphPreviewChartKind chartKind : kAllGraphPreviewChartKinds) {
        if (blocksNeededForPreview(graphModel, targetBlockUniqueName, chartKind).has_value()) {
            availableChartKinds.push_back(chartKind);
        }
    }
    return availableChartKinds;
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
        (*descriptions)[i].makeEmplaceRequests(graphModel, *target, *sources[i], previewId, sinkNameOfPreviewedPort(*target, i), sinkColorBrightnessForPreviewedPortIndex(i, sources.size()));
    }
    return GraphPreview{.targetBlockUniqueName = target->blockUniqueName, .chartKind = chartKind, .id = previewId, .lastSelectedTime = lastSelectedTime, .chart = nullptr};
}

[[nodiscard]] std::string chartKindName(GraphPreviewChartKind chartKind) { return std::string(gr::meta::enumName(chartKind).value_or("")); }

struct ChartKindCarouselNeighbors {
    GraphPreviewChartKind previous;
    GraphPreviewChartKind next;
};

/// the chart kinds that the carousel buttons switch to, wrapping around at the ends of the available chart kinds
/// @returns null if there is no other chart kind to switch to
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

constexpr std::string_view kForwardIcon                         = "\u{f04e}";
constexpr std::string_view kBackwardIcon                        = "\u{f04a}";
constexpr std::string_view kPreviousChartKindCarouselButtonIcon = kBackwardIcon;
constexpr std::string_view kNextChartKindCarouselButtonIcon     = kForwardIcon;

/// the width and height of the square chart kind carousel buttons
[[nodiscard]] float carouselButtonSide() { return ImGui::GetFrameHeight(); }

/// a square icon button, carouselButtonSide() wide, with @p tooltip shown when hovering it, except in inline previews
bool drawCarouselButton(const std::string& label, const std::string& tooltip, GraphPreviewStyle style) {
    const float side    = carouselButtonSide(); // of the text font, before pushing the icon font
    bool        pressed = false;
    {
        const imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
        pressed = button(label.c_str(), ImVec2{side, side});
    }
    // TODO: fix or find a way to draw tooltips and popups from flowgraph canvas space
    if (style != GraphPreviewStyle::Inline) {
        setItemTooltip("%s", tooltip.c_str());
    }
    return pressed;
}

void drawCenteredEllipsizedText(std::string_view text, float minX, float maxX, float rowTop) {
    const ImVec2 textSize = ImGui::CalcTextSize(text.data(), text.data() + text.size());
    const ImVec2 textMin{std::max(minX, (minX + maxX - textSize.x) * .5f), rowTop + ImGui::GetStyle().FramePadding.y};
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), textMin, ImVec2{maxX, textMin.y + textSize.y}, maxX, text.data(), text.data() + text.size(), &textSize);
}

[[nodiscard]] std::string chartKindCarouselText(UiGraphModel& graphModel, const GraphPreview& preview, GraphPreviewStyle style) {
    const std::string chartKind = chartKindName(preview.chartKind);
    // an inline preview is drawn inside the node of its block, which already shows the block name
    const UiGraphBlock* target = style == GraphPreviewStyle::Inline ? nullptr : graphModel.recursiveFindBlockByUniqueName(preview.targetBlockUniqueName).block;
    return target == nullptr ? chartKind : std::format("{} - {}", target->blockName, chartKind);
}

/// draws buttons spanning from @p topLeft to @p maxX which cycle the chart kind, with the current chart kind, and outside of inline previews the
/// previewed block name, centered between them. without another chart kind to switch to, only the text is drawn
/// @returns the chart kind the user switched to, if any
[[nodiscard]] std::optional<GraphPreviewChartKind> drawChartKindCarousel(UiGraphModel& graphModel, const GraphPreview& preview, GraphPreviewStyle style, ImVec2 topLeft, float maxX) {
    const std::vector<GraphPreviewChartKind>        availableChartKinds = chartKindsAvailableForPreview(graphModel, preview.targetBlockUniqueName);
    const std::optional<ChartKindCarouselNeighbors> neighbors           = chartKindCarouselNeighbors(availableChartKinds, preview.chartKind);
    const std::string                               text                = chartKindCarouselText(graphModel, preview, style);
    if (!neighbors) {
        drawCenteredEllipsizedText(text, topLeft.x, maxX, topLeft.y);
        return std::nullopt;
    }

    const float buttonSide = carouselButtonSide();
    drawCenteredEllipsizedText(text, topLeft.x + buttonSide, maxX - buttonSide, topLeft.y);

    std::optional<GraphPreviewChartKind> requestedChartKind;
    ImGui::SetCursorScreenPos(topLeft);
    if (drawCarouselButton(detail::graphPreviewPreviousChartKindButtonLabel(preview.id), chartKindName(neighbors->previous), style)) {
        requestedChartKind = neighbors->previous;
    }
    ImGui::SetCursorScreenPos(ImVec2{maxX - buttonSide, topLeft.y});
    if (drawCarouselButton(detail::graphPreviewNextChartKindButtonLabel(preview.id), chartKindName(neighbors->next), style)) {
        requestedChartKind = neighbors->next;
    }
    return requestedChartKind;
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

std::string detail::graphPreviewPreviousChartKindButtonLabel(std::uint64_t previewId) { return std::format("{}##previousGraphPreviewChartKind{}", kPreviousChartKindCarouselButtonIcon, previewId); }

std::string detail::graphPreviewNextChartKindButtonLabel(std::uint64_t previewId) { return std::format("{}##nextGraphPreviewChartKind{}", kNextChartKindCarouselButtonIcon, previewId); }

void detail::GraphPreviewNeededBlockDescription::makeEmplaceRequests(UiGraphModel& graphModel, const UiGraphBlock& target, const UiGraphPort& source, std::uint64_t graphPreviewId, std::string_view sinkName, std::optional<SignalColours::Brightness> sinkColorBrightness) const {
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

std::optional<detail::GraphPreviewNeededBlockDescription> detail::GraphPreviewNeededBlockDescription::create(GraphPreviewChartKind chartKind, std::string_view sourcePortType) {
    const std::string sinkType        = plotSinkType(sourcePortType);
    const bool        isComplexStream = isComplexPortType(sourcePortType);
    // tensors use image display
    if (!plotSinkTypes().contains(sinkType) || sourcePortType.starts_with("gr::Tensor<") || isEventDataType(sourcePortType)) {
        return std::nullopt;
    }

    using enum GraphPreviewChartKind;
    switch (chartKind) {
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

    const std::vector<const UiGraphPort*> sources = getPreviewSourcePortsForGraphPreviewTarget(graphModel, targetBlockUniqueName);
    auto                                  preview = sources.empty() ? std::nullopt : requestGraphPreview(graphModel, targetBlockUniqueName, detail::defaultChartKindForPortType(sources.front()->portType), _lastPreviewId + 1UZ, now);
    if (!preview) {
        return;
    }
    _lastPreviewId        = preview->id;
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
    const auto    blocksNeededForDesiredChartKind = blocksNeededForPreview(graphModel, preview.targetBlockUniqueName, desiredChartKind);
    if (!blocksNeededForDesiredChartKind) {
        return;
    }
    if (blocksNeededForDesiredChartKind == blocksNeededForPreview(graphModel, preview.targetBlockUniqueName, preview.chartKind)) {
        preview.chartKind = desiredChartKind; // we get this later with replaceChartsIfChartKindChanged()
        return;
    }
    auto recreated = requestGraphPreview(graphModel, preview.targetBlockUniqueName, desiredChartKind, _lastPreviewId + 1UZ, preview.lastSelectedTime);
    if (!recreated) {
        return;
    }
    _lastPreviewId = recreated->id;
    preview        = std::move(*recreated); // we can just overwrite the preview here since it is considered closed and will be cleaned up by removeUnusedGraphPreviewBlocks()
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
        const GraphPreviewChartKind chartKind = blocksNeededForPreview(sources, preview.chartKind) ? preview.chartKind : GraphPreviewChartKind::Time;
        auto                        recreated = requestGraphPreview(graphModel, preview.targetBlockUniqueName, chartKind, _lastPreviewId + 1UZ, preview.lastSelectedTime);
        if (recreated) {
            assert(recreated->id >= _lastPreviewId);
            _lastPreviewId = recreated->id;
        }
        slot = std::move(recreated); // we can just overwrite the preview here since it is considered closed and will be cleaned up by removeUnusedGraphPreviewBlocks()
    }
}

void GraphPreviews::updatePreviewsIfHiddenBlockEmplaceRequestsSucceeded(UiGraphModel& graphModel, const gr::BlockRegistry& registry, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (GraphPreview& preview : previewsView() | std::views::filter([](const GraphPreview& preview) { return preview.chart == nullptr; })) {
        const std::vector<const UiGraphPort*> sources       = getPreviewSourcePortsForGraphPreviewTarget(graphModel, preview.targetBlockUniqueName);
        const auto                            blocksOfPorts = findGraphPreviewBlocksForEveryPreviewedPort(hiddenBlocks, preview, sources);
        if (!blocksOfPorts) {
            continue;
        }
        for (std::size_t i = 0UZ; i < sources.size(); ++i) {
            requestEdgesToGraphPreviewBlocksFromPort(graphModel, *sources[i], (*blocksOfPorts)[i]);
        }
        preview.chart = makeGraphPreviewChart(registry, preview.id, preview.chartKind, detail::chartSinkNamesForPreview(*blocksOfPorts, preview.chartKind));
    }
}

void GraphPreviews::replaceChartsIfChartKindChanged(UiGraphModel& graphModel, const gr::BlockRegistry& registry, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (GraphPreview& preview : previewsView()) {
        if (!preview.chart || registeredId(preview.chart->typeName()) == detail::chartTypeForPreviewChartKind(preview.chartKind)) {
            continue;
        }
        if (const auto blocksOfPorts = findGraphPreviewBlocksForEveryPreviewedPort(hiddenBlocks, preview, getPreviewSourcePortsForGraphPreviewTarget(graphModel, preview.targetBlockUniqueName))) {
            preview.chart = makeGraphPreviewChart(registry, preview.id, preview.chartKind, detail::chartSinkNamesForPreview(*blocksOfPorts, preview.chartKind));
        }
    }
}

void GraphPreviews::removeUnusedGraphPreviewBlocks(UiGraphModel& graphModel, std::span<const UiGraphBlock* const> hiddenBlocks) {
    for (const UiGraphBlock* block : hiddenBlocks) {
        const std::optional<std::uint64_t>      previewId = getGraphPreviewIdOfHiddenBlock(*block);
        const std::optional<SchedulerGraphPair> owners    = ownersFor(*block);
        if (previewId && !findPreviewWithId(*previewId) && !_requestedRemovals.contains(block->blockUniqueName) && owners) {
            graphModel.sendMessage(toScheduler(*owners, gr::scheduler::property::kRemoveBlock, {{gr::message::key::kUniqueName, block->blockUniqueName}}));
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
    const float  carouselHeight = ImGui::GetFrameHeight();
    const ImRect rect(topLeft, topLeft + ImVec2{size.x, std::max(0.f, size.y - carouselHeight)});
    const ImVec2 inset{rounding, rounding};
    const ImRect chartRect(rect.Min + inset, rect.Max - inset);
    auto*        drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(rect.Min, rect.Max, ImGui::GetColorU32(palette.flowgraphGraphPreviewBg), rounding);

    if (chart) {
        ImGui::SetCursorScreenPos(chartRect.Min);
        ImGui::PushClipRect(rect.Min, rect.Max, true);
        gr::property_map chartConfig = charts::makeChartDrawConfig(charts::ChartMode::View, chartRect.GetSize());
        if (style == GraphPreviewStyle::Inline) { // dragging a node moves it instead of panning its preview
            chartConfig.insert_or_assign(std::pmr::string(charts::kChartNoInputsKey), true);
        }
        std::ignore = chart->draw(chartConfig);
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
    const std::optional<GraphPreviewChartKind> requestedChartKind = drawChartKindCarousel(graphModel, *this, style, ImVec2{chartRect.Min.x, rect.Max.y}, chartRect.Max.x);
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
    if (!lookAndFeel.isLcars) {
        ImGui::SetCursorScreenPos(slot.Min);
        const GraphPreviewInteraction interaction = preview.draw(graphModel, slot.GetSize(), GraphPreviewStyle::BottomDock);
        if (highlighted) {
            ImGui::GetWindowDrawList()->AddRect(slot.Min, slot.Max, LookAndFeel::getColorU32ImGui(&Palette::flowgraphGraphPreviewTarget), lookAndFeel.flowgraph.graphPreviewRounding, ImDrawFlags_None, lookAndFeel.flowgraph.highlightThickness);
        }
        return interaction;
    }
    // a [ on the left, a short middle segment in the top and the bottom band and a ] on the right, all of them in the
    // hovered color while the preview's target block is hovered
    const lcars::Outline outline{
        .outer             = slot,
        .sideBandThickness = lookAndFeel.flowgraph.graphPreviewOutlineSideBand,
        .edgeBandThickness = lookAndFeel.flowgraph.graphPreviewOutlineEdgeBand,
        .outerRounding     = lookAndFeel.flowgraph.graphPreviewOutlineOuterRounding,
        .innerRounding     = lookAndFeel.flowgraph.graphPreviewOutlineInnerRounding,
    };
    const auto [left, middle, right] = lcars::regionsOfThreeSegmentsAlongAxis(slot, ImGuiAxis_X, lookAndFeel.flowgraph.graphPreviewOutlineMiddleFraction, lookAndFeel.flowgraph.outlineSegmentGap);
    const auto       segmentColor    = [highlighted](ImVec4 Palette::*color) { return LookAndFeel::getColorU32ImGui(highlighted ? &Palette::highlight04 : color); };
    const std::array segments{
        lcars::Segment{.region = left, .color = segmentColor(&Palette::highlight02)},
        lcars::Segment{.region = middle, .color = segmentColor(&Palette::highlight03)},
        lcars::Segment{.region = right, .color = segmentColor(&Palette::highlight01)},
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
