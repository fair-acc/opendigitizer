#include "FlowgraphPage.hpp"

#include "FlowgraphLayout.hpp"
#include "common/ProcessorGlyphs.hpp"
#include "components/Node.hpp"

#include <algorithm>
#include <array>
#include <exception>

#include <crude_json.h>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <string_view>
#include <utility>

#include <gnuradio-4.0/PmtTypeHelpers.hpp>
#include <gnuradio-4.0/Scheduler.hpp>

#include "GraphModel.hpp"
#include "MapUtils.hpp"
#include "PaneBlocks.hpp"
#include "common/Clipboard.hpp"
#include "common/ImguiNodeEditorWrap.hpp"
#include "common/Imw.hpp"

#include <imgui.h>
#include <imgui_node_editor.h>
#include <imgui_node_editor_internal.h>
#include <misc/cpp/imgui_stdlib.h>

#include "common/LookAndFeel.hpp"

#include "components/ChoiceMenu.hpp"
#include "components/ComputeDomainTag.hpp"
#include "components/DataTypeStyle.hpp"
#include "components/Lcars.hpp"
#include "components/OverlayButton.hpp"
#include "components/Splitter.hpp"
#include "components/StyledWidgets.hpp"
#include "components/YesNoPopup.hpp"

#include <gnuradio-4.0/meta/utils.hpp>

#include <cmath>

using namespace gr::od;

using namespace std::string_literals;

namespace {
[[nodiscard]] std::vector<UiGraphBlock*> nodeBlocks(const UiGraphBlock& root) {
    return root.childBlocks | std::views::filter([](const auto& child) { return !child->isChart() && !child->isUiControl() && !child->isHidden(); }) | std::views::transform([](const auto& child) { return child.get(); }) | std::ranges::to<std::vector>();
}

// UI control blocks only exist in the root graph
[[nodiscard]] std::vector<UiGraphBlock*> uiControlBlocks(UiGraphModel& graphModel) {
    return graphModel.rootGraphBlock()->childBlocks | std::views::filter([](const auto& child) { return child->isUiControl(); }) | std::views::transform([](const auto& child) { return child.get(); }) | std::ranges::to<std::vector>();
}

bool isPortConnected(const UiGraphPort& port, const std::vector<UiGraphEdge>& edges) {
    return std::ranges::any_of(edges, [&port](const auto& edge) { //
        return edge.edgeSourcePort == &port || edge.edgeDestinationPort == &port;
    });
}

std::string withoutNamespaceQualifiers(std::string_view rawName) {
    std::string result;
    result.reserve(rawName.size());

    const auto isIdentifierCharacter = [](const char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };

    for (size_t i = 0; i < rawName.size(); ++i) {
        if (i + 1 < rawName.size() && rawName[i] == ':' && rawName[i + 1] == ':') {
            while (!result.empty() && isIdentifierCharacter(result.back())) {
                result.pop_back();
            }
            ++i;
        } else {
            result += rawName[i];
        }
    }
    return result;
}
} // namespace

namespace gr::od {

namespace {

constexpr const char* kFilterIcon                  = "\u{f0b0}";
constexpr const char* kRemoveFilterIcon            = "\u{f12d}";
constexpr const char* kUnknownTypeQuestionMarkIcon = "\u{f059}";

/// @returns a string view like "int8", "float32", etc. if the given parametrization contains a single type
[[nodiscard]] std::optional<std::string_view> parametrizationScalarType(std::string_view parametrization) {
    constexpr std::array<std::string_view, 10UZ> kScalarTypes{"int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "uint64", "float32", "float64"};
    if (!parametrization.starts_with('<') || !parametrization.ends_with('>')) {
        return std::nullopt;
    }
    const std::string_view typeName = parametrization.substr(1UZ, parametrization.size() - 2UZ);
    if (std::ranges::find(kScalarTypes, typeName) == kScalarTypes.end()) {
        return std::nullopt;
    }
    return typeName;
}

[[nodiscard]] ImVec4 dataTypeColor(std::string_view type) { return ImGui::ColorConvertU32ToFloat4(styleForDataType(type).color()); }

void drawDataTypeChoiceMenuIcon(std::string_view type) {
    const ChoiceMenuIconParameters icon = choiceMenuIconParameters();
    const ImVec2                   size = icon.max - icon.min;
    styleForDataType(type).drawShape(ImGui::GetWindowDrawList(), (icon.min + icon.max) * .5f, std::min(size.x, size.y), icon.color);
}

/// @returns whether the choice of the block type with the given parametrization was chosen
[[nodiscard]] bool drawParametrizationChoice(const std::string& parametrization) {
    const std::optional<std::string_view> scalarType = parametrizationScalarType(parametrization);
    if (!beginChoiceMenuAction(parametrization.c_str(), {.icon = scalarType.has_value() ? nullptr : kUnknownTypeQuestionMarkIcon, .color = scalarType.transform(dataTypeColor)})) {
        return false;
    }
    if (scalarType.has_value()) {
        drawDataTypeChoiceMenuIcon(*scalarType);
    } else {
        drawDefaultChoiceMenuIcon();
    }
    return endChoiceMenuAction();
}

auto displayedPorts(const UiGraphBlock& block, const std::vector<UiGraphPort>& ports) {
    auto result = ports | std::views::transform([](const auto& port) { return &port; }) | std::ranges::to<std::vector>();
    if (block.isScheduler() || block.isGraph()) {
        std::ranges::sort(result, {}, [](const auto* port) { return std::tie(port->portType, port->portName); });
    }
    return result;
}

bool isPendingMultiSelectConnection(const UiGraphBlock& control, std::string_view hoveredProperty, const UiGraphBlock& block) { //
    return &control != &block && block.isConnectableProperty(hoveredProperty, control.uiControlCompatibleTypeMap());
}

void drawDashedLink(ImDrawList* drawList, ImVec2 start, ImVec2 end, ImU32 color) {
    const int         previousDrawChannel = drawList->_Splitter._Current;
    gr::on_scope_exit restoreDrawChannel  = [drawList, previousDrawChannel] { drawList->ChannelsSetCurrent(previousDrawChannel); };

    // the node editor's channel between edges and nodes (c_LinkChannel_Links): dashed edges draw like regular ones, under the nodes
    constexpr int kImGuiNodeEditorEdgeDrawChannel = 7;
    drawList->ChannelsSetCurrent(kImGuiNodeEditorEdgeDrawChannel);

    const auto&  lookAndFeel  = LookAndFeel::instance().flowgraph;
    const ImVec2 arrowBase    = end - ImVec2{lookAndFeel.pinArrowSize, 0.f};
    const float  halfDistance = ImLength(arrowBase - start) * .5f;
    const float  strength     = halfDistance < lookAndFeel.linkStrength ? lookAndFeel.linkStrength * ImSin(IM_PI * .5f * halfDistance / lookAndFeel.linkStrength) : lookAndFeel.linkStrength;
    const ImVec2 control0     = start + ImVec2{strength, 0.f};
    const ImVec2 control1     = arrowBase - ImVec2{strength, 0.f};
    const float  period       = lookAndFeel.eventLinkDashLength + lookAndFeel.eventLinkGapLength;
    const int    nSamples     = std::max(16, static_cast<int>(halfDistance));
    ImVec2       previous     = start;
    float        travelled    = 0.f;
    for (int i = 1; i <= nSamples; ++i) {
        const ImVec2 point = ImBezierCubicCalc(start, control0, control1, arrowBase, static_cast<float>(i) / static_cast<float>(nSamples));
        if (std::fmod(travelled, period) < lookAndFeel.eventLinkDashLength) {
            drawList->AddLine(previous, point, color);
        }
        travelled += ImLength(point - previous);
        previous = point;
    }
    const ImVec2 halfArrowWidth{0.f, lookAndFeel.pinArrowWidth * .5f};
    drawList->AddTriangleFilled(end, arrowBase + halfArrowWidth, arrowBase - halfArrowWidth, color);
}

/// `style` nullptr: drawn client side, which the node editor supports for rectangular port shapes
ImVec2 addPin(ax::NodeEditor::PinId id, ax::NodeEditor::PinKind kind, const ImVec2& p, ImVec2 size, const DataTypeStyle* style) {
    const bool   input = kind == ax::NodeEditor::PinKind::Input;
    const ImVec2 min   = input ? p - ImVec2(size.x, 0) : p;
    const ImVec2 max   = input ? p + ImVec2(0, size.y) : p + size;
    const ImVec2 pivot = ImVec2(input ? min.x : max.x, (min.y + max.y) / 2.f);

    if (input) {
        ax::NodeEditor::PushStyleVar(ax::NodeEditor::StyleVar_PinArrowSize, LookAndFeel::instance().flowgraph.pinArrowSize);
        ax::NodeEditor::PushStyleVar(ax::NodeEditor::StyleVar_PinArrowWidth, LookAndFeel::instance().flowgraph.pinArrowWidth);
        ax::NodeEditor::PushStyleVar(ax::NodeEditor::StyleVar_SnapLinkToPinDir, 1);
    }

    ax::NodeEditor::BeginPin(id, kind);
    ax::NodeEditor::PinPivotRect(pivot, pivot);
    ax::NodeEditor::PinRect(min, max);
    if (style) {
        ax::NodeEditor::PinDrawCallbacks(&drawPinForNodeEditor, &drawHoveredPinForNodeEditor, const_cast<DataTypeStyle*>(style));
    }
    ax::NodeEditor::EndPin();

    if (input) {
        ax::NodeEditor::PopStyleVar(3);
    }
    return pivot;
};

std::string getDefaultExportedName(const UiGraphPort* port) { return std::format("{}.{}", port->ownerBlock ? port->ownerBlock->blockName : "UNKNOWN", port->portName); }

struct PinDrawInfo {
    ImVec2  topLeft;
    ImVec2  size;
    ImFont* font     = nullptr;
    float   fontSize = 0;
};

std::optional<std::string> exportedPortShortenedDisplayName(const UiGraphPort* port, const UiGraphBlock* exportedTo) {
    auto exportedName = port->getExportedName(exportedTo);

    if (!exportedName) {
        return exportedName;
    }

    std::string name;
    if (exportedName == getDefaultExportedName(port)) {
        name = port->portName;
    } else {
        name = *exportedName;
    }

    if (constexpr std::size_t kMaxDisplayNameLength = 10; name.size() > kMaxDisplayNameLength) {
        name = "..." + name.substr(name.size() - kMaxDisplayNameLength);
    }
    return name;
}

float minimumPinAreaHeight(std::size_t numPins) {
    const auto& fg = LookAndFeel::instance().flowgraph;
    return numPins == 0 ? 0.f : static_cast<float>(numPins + 1) * (fg.pinHeight + fg.minimumPinGap);
}

PinDrawInfo calculatePinDrawInfo(const std::optional<std::string>& displayName, std::size_t index, std::size_t numPins, float anchorX, float blockTopY, float blockHeight, bool isInput) {
    const auto& fg = LookAndFeel::instance().flowgraph;

    if (!displayName) {
        const float y = blockTopY + pinLocalPositionY(index, numPins, blockHeight, fg.pinHeight);
        const float x = anchorX - fg.pinWidth / 2;
        return {.topLeft = {x, y}, .size = {fg.pinWidth, fg.pinHeight}};
    }

    auto* font = LookAndFeel::instance().fontSmall();
    if (!font) {
        font = ImGui::GetFont();
    }
    const float fontSize = font->LegacySize;
    const auto  textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, displayName->c_str());
    const float tabW     = textSize.x + fg.exportedTabPaddingH * 2;
    const float tabH     = textSize.y + fg.exportedTabPaddingV * 2;
    const float tabY     = blockTopY + pinLocalPositionY(index, numPins, blockHeight, tabH);
    const float tabX     = isInput ? (anchorX + fg.exportedTabOverlap - tabW) : (anchorX - fg.exportedTabOverlap);

    return {.topLeft = {tabX, tabY}, .size = {tabW, tabH}, .font = font, .fontSize = fontSize};
}

/// in the LCARS theme inside a frame, which shows the highlight
GraphPreviewInteraction drawDockedGraphPreview(const GraphPreview& preview, const ImRect& slot, bool highlighted) {
    if (!LookAndFeel::instance().isLcars()) {
        ImGui::SetCursorScreenPos(slot.Min);
        return drawGraphPreview(preview, slot.GetSize(), highlighted, /*withCloseButton*/ true);
    }
    const std::optional<ImU32> highlightColor = highlighted ? std::optional(lcars::colorU32(&LcarsPalette::tabHovered)) : std::nullopt;
    const lcars::Frame         frame          = lcars::graphPreviewFrame(slot);
    lcars::drawGraphPreviewFrame(ImGui::GetWindowDrawList(), frame, highlightColor, ImGui::GetColorU32(LookAndFeel::instance().palette().flowgraphGraphPreviewBg));
    const ImRect inside = frame.inner();
    ImGui::SetCursorScreenPos(inside.Min);
    return drawGraphPreview(preview, inside.GetSize(), /*highlighted*/ false, /*withCloseButton*/ true);
}

/// the vertical extent of each of the ports drawn on one side of a block
std::vector<std::pair<float, float>> pinSpansY(std::span<const UiGraphPort* const> ports, const UiGraphBlock* exportTarget, float anchorX, float blockTopY, float pinAreaHeight, bool isInput) {
    std::vector<std::pair<float, float>> spans;
    spans.reserve(ports.size());
    for (std::size_t i = 0; i < ports.size(); ++i) {
        const auto info = calculatePinDrawInfo(exportedPortShortenedDisplayName(ports[i], exportTarget), i, ports.size(), anchorX, blockTopY, pinAreaHeight, isInput);
        spans.emplace_back(info.topLeft.y, info.topLeft.y + info.size.y);
    }
    return spans;
}

enum class NodeEmphasis { None, Hovered, Selected };

struct NodeFrameColors {
    ImU32 sides; // and the bottom band
    ImU32 topBand;
};

/// in the LCARS theme a node's menu button lies at the right end of the top band of its frame
ImRect lcarsNodeMenuButtonRect(ImVec2 nodeTopRight) {
    const auto& lcarsSizes = LookAndFeel::instance().lcars;
    const float sideLength = ImGui::GetTextLineHeight();
    const float right      = nodeTopRight.x - lcarsSizes.nodeSideThickness - lcarsSizes.nodeInnerRounding - lcarsSizes.segmentGap;
    const float top        = nodeTopRight.y + .5f * (lcars::labelFontSize() - sideLength);
    return ImRect{ImVec2{right - sideLength, top}, ImVec2{right, top + sideLength}};
}

[[nodiscard]] ImRect nodeMenuButtonRect(ImVec2 nodeTopRight) { return LookAndFeel::instance().isLcars() ? lcarsNodeMenuButtonRect(nodeTopRight) : components::nodeMenuButtonRect(nodeTopRight); }

/// the LCARS frame of a node, in segments: the sides, cut where the ports are, the top band, which holds `title`, and
/// the bottom band; a hovered or selected node's frame reaches beyond the node on each side, in the color of its emphasis
void drawLcarsNodeFrame(ImDrawList* drawList, const ImRect& node, std::string_view title, std::span<const std::pair<float, float>> inputPinSpans, std::span<const std::pair<float, float>> outputPinSpans, NodeFrameColors colors, NodeEmphasis emphasis) {
    const auto& lcarsSizes = LookAndFeel::instance().lcars;
    float       growth     = 0.f;
    if (emphasis == NodeEmphasis::Selected) {
        growth = lcarsSizes.nodeSelectedGrowth;
        colors = NodeFrameColors{.sides = lcars::colorU32(&LcarsPalette::nodeSelected), .topBand = lcars::colorU32(&LcarsPalette::nodeSelected)};
    } else if (emphasis == NodeEmphasis::Hovered) {
        growth = lcarsSizes.nodeHoveredGrowth;
        colors = NodeFrameColors{.sides = lcars::colorU32(&LcarsPalette::nodeHovered), .topBand = lcars::colorU32(&LcarsPalette::nodeHovered)};
    }
    const ImRect       outer{node.Min - ImVec2{growth, growth}, node.Max + ImVec2{growth, growth}};
    const lcars::Frame frame{
        .outer         = outer,
        .bands         = lcars::Bands{.left = lcarsSizes.nodeSideThickness + growth, .top = lcars::labelFontSize() + growth, .right = lcarsSizes.nodeSideThickness + growth, .bottom = lcarsSizes.nodeEdgeThickness + growth},
        .outerRounding = lcarsSizes.nodeOuterRounding + growth,
        .innerRounding = lcarsSizes.nodeInnerRounding,
    };
    // the sides reach past the inner corners, so that they fill the bands around them; the inside covers the rest
    const float sideWidth = frame.bands.left + frame.innerRounding;
    const float gap       = lcarsSizes.segmentGap;

    std::vector<lcars::Segment> segments;
    for (const ImRect& region : lcars::regionsBetweenGaps(outer.Min.x, outer.Min.x + sideWidth, outer.Min.y, outer.Max.y, inputPinSpans, lcarsSizes.nodePortGap)) {
        segments.push_back(lcars::Segment{.region = region, .color = colors.sides});
    }
    for (const ImRect& region : lcars::regionsBetweenGaps(outer.Max.x - sideWidth, outer.Max.x, outer.Min.y, outer.Max.y, outputPinSpans, lcarsSizes.nodePortGap)) {
        segments.push_back(lcars::Segment{.region = region, .color = colors.sides});
    }
    const float  bandsLeft  = outer.Min.x + sideWidth + gap;
    const float  bandsRight = outer.Max.x - sideWidth - gap;
    const ImRect topBand    = lcars::pixelAligned(ImRect{ImVec2{bandsLeft, outer.Min.y}, ImVec2{bandsRight, outer.Min.y + frame.bands.top}});
    segments.push_back(lcars::Segment{.region = topBand, .color = colors.topBand});
    segments.push_back(lcars::Segment{.region = lcars::pixelAligned(ImRect{ImVec2{bandsLeft, outer.Max.y - frame.bands.bottom}, ImVec2{bandsRight, outer.Max.y}}), .color = colors.sides});
    lcars::drawFrame(drawList, frame, segments, ImGui::GetColorU32(LookAndFeel::instance().palette().flowgraphNodeBg));

    lcars::LabelFont labelFont;
    lcars::drawLabel(drawList, ImRect{topBand.Min, ImVec2{lcarsNodeMenuButtonRect(ImVec2{node.Max.x, node.Min.y}).Min.x, topBand.Max.y}}, title, lcars::colorU32(&LcarsPalette::segmentText), ImVec2{0.f, .5f});
}

// NavigateTo widens the rect by half of this fraction of its larger dimension per side
constexpr float kNavigationZoomMargin = 0.1f;

[[nodiscard]] gr::Message toScheduler(const FlowgraphEditor::SchedulerGraphPair& owner, std::string endpoint, gr::property_map data) {
    data.insert_or_assign(std::pmr::string("_targetGraph"), owner.graph);
    return makeMessage(gr::message::Command::Set, owner.scheduler, std::move(endpoint), std::move(data));
}

void navigateWithoutMargin(const ImRect& visible, ImVec2 visibleSize) {
    const float viewMargin = std::max(visibleSize.x, visibleSize.y) * kNavigationZoomMargin / (2.f * (1.f + kNavigationZoomMargin));
    auto*       editor     = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(ax::NodeEditor::GetCurrentEditor());
    editor->NavigateTo(ImRect(visible.Min + ImVec2(viewMargin, viewMargin), visible.Max - ImVec2(viewMargin, viewMargin)), true);
}

} // namespace

FlowgraphEditor::Buttons FlowgraphEditor::drawButtons(const ImVec2& contentScreenTopLeft, const ImVec2& contentSize, Buttons buttons, float horizontalSplitRatio) {
    Buttons result;
    if (!(buttons.openNewBlockDialog || buttons.openNewSubGraphDialog || buttons.openRemoteSignalSelector || buttons.rearrangeBlocks || buttons.exportAllUnusedPorts || buttons.closeWindow)) {
        return result; // an overlay window without items is an ImGui error
    }

    imw::PushCursorPosition _;

    const float padding = LookAndFeel::instance().flowgraph.controlsBarPadding;
    const float height  = LookAndFeel::instance().flowgraph.controlsBarHeight;

    {
        ImGui::SetNextWindowPos({contentScreenTopLeft.x, contentScreenTopLeft.y + contentSize.y - height - padding});
        ImGui::SetNextWindowSize({contentSize.x * (1 - horizontalSplitRatio), height});
        imw::Window overlay("Button Overlay", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);

        {
            // the buttons are drawn on top of the editor: blended over the canvas, without transparency, they stay legible
            const ImVec4    canvas = canvasBackgroundColor().value_or(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
            imw::StyleColor buttonStyle(ImGuiCol_Button, overlayTransparentOverOpaque(ImGui::GetStyleColorVec4(ImGuiCol_Button), canvas));
            imw::StyleColor buttonHoveredStyle(ImGuiCol_ButtonHovered, overlayTransparentOverOpaque(ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered), canvas));
            imw::StyleColor buttonActiveStyle(ImGuiCol_ButtonActive, overlayTransparentOverOpaque(ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive), canvas));

            ImGui::SetCursorPosX(padding);

            if (buttons.openNewBlockDialog) {
                if (textButton("Add block...")) {
                    result.openNewBlockDialog = true;
                }
                ImGui::SameLine();
            }

            if (buttons.openNewSubGraphDialog) {
                if (textButton("Add sub graph...")) {
                    result.openNewSubGraphDialog = true;
                }
                ImGui::SameLine();
            }

            if (buttons.openRemoteSignalSelector) {
                if (textButton("Add remote signal...")) {
                    result.openRemoteSignalSelector = true;
                }
                ImGui::SameLine();
            }

            auto placeButtonRight = [padding, posFromRight = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - padding](const char* text) mutable { //
                float width = calcTextButtonSize(text).x;

                ImGui::SetCursorPosX(posFromRight - width);
                posFromRight -= width + padding;

                bool clicked = false;
                if (textButton(text)) {
                    clicked = true;
                }
                ImGui::SameLine();

                return clicked;
            };

            if (buttons.closeWindow) {
                result.closeWindow = placeButtonRight("Close");
            }

            if (buttons.exportAllUnusedPorts) {
                result.exportAllUnusedPorts = placeButtonRight("Export all unused ports");
            }

            if (buttons.rearrangeBlocks) {
                result.rearrangeBlocks = placeButtonRight("Rearrange blocks");
            }
        }
    }

    return result;
}

namespace {
[[nodiscard]] std::string_view computeDomainSetting(const UiGraphBlock& block) {
    const auto computeDomainIter = block.blockSettings.find("compute_domain");
    return computeDomainIter == std::end(block.blockSettings) ? std::string_view{} : computeDomainIter->second.value_or(std::string_view{});
}

/// nullopt on the host, where an unscheduled sub-graph always runs
[[nodiscard]] std::optional<components::ComputeDomainTag> blockComputeDomain(const UiGraphBlock& block) { return block.isGraph() ? std::nullopt : components::blockComputeDomain(computeDomainSetting(block), block.computeDomainFallbackReason); }

struct DeviceStyle {
    ImVec4      colour;
    const char* glyph;
    const char* name;
};

[[nodiscard]] DeviceStyle deviceStyle(const UiGraphBlock& block) {
    const auto& palette = LookAndFeel::instance().palette();
    const auto  kind    = gr::ComputeDomain::parse(computeDomainSetting(block)).kind;
    if (kind == "tpu") {
        return {palette.flowgraphTpu, glyphs::kTpuOutline, "TPU"};
    }
    if (kind == "fpga") {
        return {palette.flowgraphGpu, glyphs::kFpgaOutline, "FPGA"};
    }
    return {palette.flowgraphGpu, glyphs::kGpuOutline, "GPU"};
}

/// nullopt on the host, also after falling back to it
[[nodiscard]] std::optional<ImVec4> runningDeviceColour(const UiGraphBlock& block, const std::optional<components::ComputeDomainTag>& computeDomain) { //
    return computeDomain && !computeDomain->fellBack ? std::optional(deviceStyle(block).colour) : std::nullopt;
}

void drawComputeDomainGlyph(const UiGraphBlock& block, const components::ComputeDomainTag& tag) {
    const auto&  lookAndFeel = LookAndFeel::instance();
    const auto&  palette     = lookAndFeel.palette();
    const auto&  flowgraph   = lookAndFeel.flowgraph;
    const auto   blockId     = ax::NodeEditor::NodeId(std::addressof(block));
    const float  size        = flowgraph.computeDomainGlyphSize;
    const ImVec2 nodeMax     = ax::NodeEditor::GetNodePosition(blockId) + ax::NodeEditor::GetNodeSize(blockId);
    const ImVec2 min         = ImVec2{nodeMax.x - flowgraph.nodeRounding - size, nodeMax.y - .5f * size};
    const ImVec2 max         = min + ImVec2{size, size};
    const auto   style       = deviceStyle(block);
    const ImU32  colour      = ImGui::ColorConvertFloat4ToU32(tag.fellBack ? palette.flowgraphGpuError : style.colour);
    auto*        drawList    = ImGui::GetWindowDrawList();
    drawList->AddText(lookAndFeel.fontGlyphs, size, min, colour, style.glyph);
    if (tag.fellBack) {
        drawList->AddLine({min.x, max.y}, {max.x, min.y}, colour, flowgraph.computeDomainGlyphSlashWidth * size);
    }
    if (ImGui::IsMouseHoveringRect(min, max)) {
        ImGui::SetTooltip("%s", components::computeDomainTooltip(style.name, tag).c_str());
    }
}
} // namespace

void FlowgraphEditor::drawComputeDomainTag(UiGraphBlock& block, const std::optional<components::ComputeDomainTag>& computeDomain) {
    if (!block.ownerGraph) {
        assert(false && "block had no owner graph");
        return;
    }
    if (!block.isScheduler() && !block.isGraph()) {
        if (computeDomain) {
            drawComputeDomainGlyph(block, *computeDomain);
        }
        return;
    }
    const std::string tagLabel = block.isScheduler() ? std::string(gr::ComputeDomain::parse(computeDomainSetting(block)).kind) : std::string("Unmanaged graph");
    const ImVec4      tagColor = runningDeviceColour(block, computeDomain).value_or(LookAndFeel::instance().palette().flowgraphNodeBorder);
    const ImVec4      tagText  = contrastingText(tagColor);

    const auto blockId         = ax::NodeEditor::NodeId(std::addressof(block));
    const auto nodePosition    = ax::NodeEditor::GetNodePosition(blockId);
    const auto nodeSize        = ax::NodeEditor::GetNodeSize(blockId);
    const auto textRectPadding = ImGui::GetStyle().ItemInnerSpacing.x;
    const auto textSize        = ImGui::CalcTextSize(tagLabel.data(), tagLabel.data() + tagLabel.size());
    const auto topLeft         = nodePosition;
    const auto topRight        = nodePosition + ImVec2{nodeSize.x, 0.f};
    const auto availableSpace  = topRight.x - topLeft.x;
    if (textSize.x + (textRectPadding * 2.f) > availableSpace) {
        return;
    }

    const auto  lineHeight                   = ImGui::GetFrameHeight();
    const float maxLabelSpaceFromLeft        = LookAndFeel::instance().flowgraph.computeDomainTagMaxOffset;
    const float labelSpaceFromLeftPercentage = LookAndFeel::instance().flowgraph.computeDomainTagOffsetRatio;
    const auto  spacingLeft                  = std::min(availableSpace * labelSpaceFromLeftPercentage, maxLabelSpaceFromLeft);
    const auto  topLeftOfRect                = topLeft + ImVec2{spacingLeft, -(lineHeight / 2.f)};

    const ImVec2 bottomRightOfRect = topLeftOfRect + textSize + ImVec2{textRectPadding * 2.f, 0.f};
    auto*        drawList          = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(topLeftOfRect, bottomRightOfRect, ImGui::ColorConvertFloat4ToU32(tagColor), ImGui::GetStyle().FrameRounding);
    drawList->AddText(topLeftOfRect + ImVec2{textRectPadding, 0.f}, ImGui::ColorConvertFloat4ToU32(tagText), tagLabel.data(), tagLabel.data() + tagLabel.size());
}

void FlowgraphEditor::drawBoundingBoxExterior(const BoundingBox& canvasSpacingBoundingBox) {
    const float fadeLengthSeconds = LookAndFeel::instance().flowgraph.exportAreaFadeInSeconds;
    const auto  alphaPercentage   = std::clamp(this->_timeSpentHoldingPin, 0.f, fadeLengthSeconds) / fadeLengthSeconds;

    // while in canvas space, ImGui::GetMousePos() returns the canvas space value and does not need to be converted
    if (!canvasSpacingBoundingBox.contains(ImGui::GetMousePos())) {
        this->_wasHoveringBoundingBoxExteriorThisFrame = true;
        if (this->_timeSpentHoldingPin < fadeLengthSeconds) {
            this->_timeSpentHoldingPin += ImGui::GetIO().DeltaTime * LookAndFeel::instance().flowgraph.exportAreaFadeInSpeedup;
        }
        ax::NodeEditor::Suspend();
        if (auto tooltip = imw::ToolTip{}) {
            ImGui::TextUnformatted("Release to export this pin...");
        }
        ax::NodeEditor::Resume();
    }

    auto          outlineAlpha       = static_cast<std::uint8_t>(LookAndFeel::getColorAlphaU8(&Palette::flowgraphBoundingBoxExteriorSelectionOutline) * alphaPercentage);
    auto          outerAlpha         = static_cast<std::uint8_t>(LookAndFeel::getColorAlphaU8(&Palette::flowgraphBoundingBoxExteriorSelection) * alphaPercentage);
    std::uint32_t outlineOpaqueColor = LookAndFeel::getColorU32Opaque(&Palette::flowgraphBoundingBoxExteriorSelectionOutline);
    std::uint32_t outerOpaqueColor   = LookAndFeel::getColorU32Opaque(&Palette::flowgraphBoundingBoxExteriorSelection);
    float         outlineThickness   = LookAndFeel::instance().flowgraph.flowgraphBoundingBoxExteriorSelectionOutlineThickness;
    {
        auto       animPercentage = std::clamp(_timeSpentHoveringBoundingBoxExterior, 0.f, LookAndFeel::instance().flowgraph.exportAreaHoverFadeSeconds) / LookAndFeel::instance().flowgraph.exportAreaHoverFadeSeconds;
        const auto lerpColor      = [animPercentage](std::uint32_t coloru32, std::uint32_t targetu32) { //
            return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(coloru32), ImGui::ColorConvertU32ToFloat4(targetu32), animPercentage));
        };
        const auto castLerp = [animPercentage]<typename T>(T color, T target) { //
            return static_cast<T>(std::lerp(static_cast<float>(color), static_cast<float>(target), animPercentage));
        };

        outlineOpaqueColor = lerpColor(outlineOpaqueColor, LookAndFeel::getColorU32Opaque(&Palette::flowgraphBoundingBoxExteriorSelectionOutlineHovered));
        outerOpaqueColor   = lerpColor(outerOpaqueColor, LookAndFeel::getColorU32Opaque(&Palette::flowgraphBoundingBoxExteriorSelectionHovered));
        outerAlpha         = castLerp(outerAlpha, LookAndFeel::getColorAlphaU8(&Palette::flowgraphBoundingBoxExteriorSelectionHovered));
        outlineAlpha       = castLerp(outlineAlpha, LookAndFeel::getColorAlphaU8(&Palette::flowgraphBoundingBoxExteriorSelectionOutlineHovered));
        outlineThickness   = castLerp(outlineThickness, LookAndFeel::instance().flowgraph.flowgraphBoundingBoxExteriorSelectionOutlineThicknessHovered);
    }

    const auto outlineColor = rgbToImGuiABGR(outlineOpaqueColor, outlineAlpha);
    const auto outerColor   = rgbToImGuiABGR(outerOpaqueColor, outerAlpha);

    auto* const drawlist = ImGui::GetWindowDrawList();

    const auto visibleRegionMin = drawlist->GetClipRectMin();
    const auto visibleRegionMax = drawlist->GetClipRectMax();

    const auto& bb = canvasSpacingBoundingBox;
    drawlist->AddRect({bb.minX, bb.minY}, {bb.maxX, bb.maxY}, outlineColor, 0, ImDrawFlags_None, outlineThickness);
    drawlist->AddRectFilled(visibleRegionMin, {bb.minX, visibleRegionMax.y}, outerColor);
    drawlist->AddRectFilled({bb.maxX, visibleRegionMin.y}, visibleRegionMax, outerColor);
    drawlist->AddRectFilled({bb.minX, visibleRegionMin.y}, {bb.maxX, bb.minY}, outerColor);
    drawlist->AddRectFilled({bb.minX, bb.maxY}, {bb.maxX, visibleRegionMax.y}, outerColor);
}

FlowgraphEditor::NodeDrawResult FlowgraphEditor::drawNode(                       //
    UiGraphBlock&                                          block,                //
    const UiGraphModel::ControlledPropertyMap&             controlledProperties, //
    std::span<const UiGraphPort* const>                    inputPorts,           //
    std::span<const UiGraphPort* const>                    outputPorts,          //
    std::optional<components::PropertyConnectionIndicator> connectionPreview,    //
    std::span<const ax::NodeEditor::NodeId>                movableNodes          //
) {
    const auto   blockId        = ax::NodeEditor::NodeId(std::addressof(block));
    const auto   isGroup        = block.isScheduler() || block.isGraph();
    const auto   computeDomain  = blockComputeDomain(block);
    const auto   deviceColour   = runningDeviceColour(block, computeDomain);
    const ImVec4 borderColor    = deviceColour.value_or(ax::NodeEditor::GetStyle().Colors[ax::NodeEditor::StyleColor_NodeBorder]);
    const auto   borderWidthVar = imw::node_editor::StyleFloatVar(ax::NodeEditor::StyleVar_NodeBorderWidth, isGroup ? LookAndFeel::instance().flowgraph.subgraphBorderWidth : ax::NodeEditor::GetStyle().NodeBorderWidth);
    const auto   borderColorVar = imw::node_editor::StyleColor(ax::NodeEditor::StyleColor_NodeBorder, borderColor);
    Node         node(blockId, movableNodes);
    if (deviceColour) {
        _deviceColours.insert_or_assign(std::addressof(block), *deviceColour);
    }

    this->drawComputeDomainTag(block, computeDomain);

    const auto  minimumBlockSize    = LookAndFeel::instance().flowgraph.minimumBlockSize;
    const auto  blockScreenPosition = ImGui::GetCursorScreenPos();
    const float nodeTopScreenY      = blockScreenPosition.y - ax::NodeEditor::GetStyle().NodePadding.y;

    if (LookAndFeel::instance().isLcars()) {
        // the frame's top band holds the title and the menu button: the node is as wide as they are
        const float menuButtonWidthInsideNode = -lcarsNodeMenuButtonRect(ImVec2{}).Min.x;
        const float titleWidth                = [&block] {
            lcars::LabelFont labelFont;
            return lcars::calcLabelSegmentWidth(withoutNamespaceQualifiers(block.blockName));
        }();
        const auto& lcarsSizes        = LookAndFeel::instance().lcars;
        const float titleToMenuButton = ImGui::GetStyle().ItemInnerSpacing.x; // also absorbs the rounding of the band to whole pixels
        ImGui::Dummy(ImVec2{titleWidth + titleToMenuButton + menuButtonWidthInsideNode + lcarsSizes.nodeSideThickness + lcarsSizes.nodeInnerRounding + lcarsSizes.segmentGap - 2.f * ax::NodeEditor::GetStyle().NodePadding.x, 0.f});
        ImGui::SetCursorScreenPos(blockScreenPosition);
    } else {
        // less padding at the top: the font has empty space above its glyphs
        ImGui::SetCursorScreenPos(blockScreenPosition - ImVec2{0.f, ImGui::GetFontBaked()->FindGlyph('H')->Y0});
        ImGui::TextUnformatted(withoutNamespaceQualifiers(block.blockName).c_str());
        const float menuButtonWidthInsideNode = -components::nodeMenuButtonRect(ImVec2{}).Min.x;
        const float titleRightPadding         = std::max(0.f, menuButtonWidthInsideNode - ax::NodeEditor::GetStyle().NodePadding.z) + ImGui::GetStyle().ItemInnerSpacing.x;
        ImGui::SameLine(0.f, 0.f);
        ImGui::Dummy(ImVec2{titleRightPadding, 0.f});
    }
    auto blockSize = ax::NodeEditor::GetNodeSize(blockId);

    const auto&  nodeEditorStyle = ax::NodeEditor::GetStyle();
    const ImVec2 nodeTopRight    = ImVec2{blockScreenPosition.x - nodeEditorStyle.NodePadding.x + blockSize.x, blockScreenPosition.y - nodeEditorStyle.NodePadding.y};

    const ImVec4 menuButtonIconColor = LookAndFeel::instance().isLcars() ? LookAndFeel::instance().lcarsPalette().segmentText : components::menuButtonIconColor(); // on the top band
    if (components::drawMenuButton(std::format("{}.menuButton", block.blockName).c_str(), nodeMenuButtonRect(nodeTopRight), menuButtonIconColor).clicked) {
        // defer opening the popup so that we always open it from the same context in the ID stack (same as when doing right click)
        _blockContextMenuRequest = std::addressof(block);
    }

    {
        imw::Font font(LookAndFeel::instance().fontSmall());
        for (const auto& [propertyKey, propertyValue] : block.blockSettings) {
            if (propertyKey == "description" || propertyKey.contains("::")) {
                continue;
            }
            if (controlledProperties.contains(propertyKey)) {
                continue; // drawn below the space used by the ports
            }

            const auto& currentPropertyMetaInformation = block.blockSettingsMetaInformation[std::string(propertyKey)];
            if (!currentPropertyMetaInformation.isVisible) {
                continue;
            }
            std::string value = valueToString(propertyValue);
            ImGui::Text("%s: %s", currentPropertyMetaInformation.description.c_str(), value.c_str());
        }
    }

    // pins are spaced evenly from the node top down to the bottom of the content so far plus the bottom padding
    const auto pinAreaBottomScreenY = [] { return ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y + ax::NodeEditor::GetStyle().NodePadding.w; };
    if (const float missingPinSpace = minimumPinAreaHeight(std::max(inputPorts.size(), outputPorts.size())) - (pinAreaBottomScreenY() - nodeTopScreenY); missingPinSpace > 0.f) {
        ImGui::Dummy(ImVec2{0.f, std::max(0.f, missingPinSpace - ImGui::GetStyle().ItemSpacing.y)});
    }
    const float pinAreaHeight = pinAreaBottomScreenY() - nodeTopScreenY;

    const auto                                           notchColor = LookAndFeel::getColorU32ImGui(&Palette::flowgraphUiControlConnectionIndicator);
    std::vector<components::PropertyConnectionIndicator> connectionIndicators;
    for (const auto& [property, controls] : controlledProperties) {
        for (const UiGraphBlock* control : controls) {
            connectionIndicators.push_back({.propertyName = property, .blockName = control->blockName, .blockUniqueName = control->blockUniqueName, .color = notchColor});
        }
    }
    if (connectionPreview) {
        connectionIndicators.push_back(std::move(*connectionPreview));
    }

    std::optional<std::string> propertyToUnlink; // defer unlinking until drawing is done, since drawing observes block settings
    drawIncomingPropertyConnectionIndicators(
        block, blockScreenPosition, connectionIndicators,                                                                           //
        [this](const components::PropertyConnectionIndicator& indicator) { this->requestFocusOnBlock(indicator.blockUniqueName); }, //
        [&propertyToUnlink](const components::PropertyConnectionIndicator& indicator) { propertyToUnlink = indicator.propertyName; });

    if (propertyToUnlink) {
        _modifyUiConnectionsPopup = components::unlinkUiControlledProperty(block, *propertyToUnlink);
    }

    if (block.isUiControl()) {
        if (drawUiControlWidget) {
            drawUiControlWidget(block, blockSize.x);
        }
        const ImVec2 nodeTopLeft = blockScreenPosition - ImVec2{nodeEditorStyle.NodePadding.x, nodeEditorStyle.NodePadding.y};
        if (const auto heldHandleCenter = components::drawUiControlTargetList(*_graphModel, block, ImRect{nodeTopLeft, nodeTopLeft + blockSize}); heldHandleCenter && !_blockDragConnect) {
            _blockDragConnect.emplace(block.blockUniqueName, *heldHandleCenter);
        }
    }

    std::optional<GraphPreviewDrawResult> graphPreviewDrawResult;
    if (const GraphPreview* preview = hasGraphPreviews() && effectiveGraphPreviewStyle() == AdvancedModeGraphPreviewStyle::Inline ? graphPreviews->findByTarget(block.blockUniqueName) : nullptr) {
        const ImVec2 inlineSize   = LookAndFeel::instance().flowgraph.graphPreviewInlineSize;
        const float  contentWidth = blockSize.x - nodeEditorStyle.NodePadding.x - nodeEditorStyle.NodePadding.z;
        const auto   interaction  = drawGraphPreview(*preview, ImVec2{std::max(inlineSize.x, contentWidth), inlineSize.y}, /*highlighted*/ false, /*withCloseButton*/ false); // a click on it would select the block
        graphPreviewDrawResult    = GraphPreviewDrawResult{.previewId = preview->id, .interaction = interaction, .isInDock = false};
    }

    if (const float missingHeight = blockScreenPosition.y + minimumBlockSize.y - ImGui::GetCursorScreenPos().y; missingHeight > 0.f) {
        ImGui::Dummy(ImVec2{0.f, missingHeight});
    }

    // without this dummy, anything over the node's edge (the filter button, the ports) would count into its bounding box, as ImGui adds the last item when closing a group, and the node would grow every frame
    ImGui::SetCursorScreenPos(blockScreenPosition);
    imw::StyleVar noSpacing(ImGuiStyleVar_ItemSpacing, ImVec2{});
    ImGui::Dummy(ImVec2{});

    // ports registered with the node editor, drawn later
    auto* exportTarget = exportPortTargetBlock();
    auto  registerPins = [this, exportTarget, &blockSize, pinAreaHeight](auto& ports, auto position, auto pinType) {
        if (pinType == ax::NodeEditor::PinKind::Output) {
            position.x += blockSize.x - ax::NodeEditor::GetStyle().NodePadding.x;
        }

        const float blockY  = position.y - ax::NodeEditor::GetStyle().NodePadding.y;
        const bool  isInput = pinType == ax::NodeEditor::PinKind::Input;

        for (std::size_t i = 0; i < ports.size(); ++i) {
            auto portDisplayName = exportedPortShortenedDisplayName(ports[i], exportTarget);
            auto info            = calculatePinDrawInfo(portDisplayName, i, ports.size(), position.x, blockY, pinAreaHeight, isInput);
            auto pinPos          = isInput ? ImVec2{info.topLeft.x + info.size.x, info.topLeft.y} : info.topLeft;
            _pinPivots[ports[i]] = addPin(ax::NodeEditor::PinId(ports[i]), pinType, pinPos, info.size, portDisplayName ? nullptr : &styleForDataType(ports[i]->portType));
        }
    };

    ImVec2 position = {blockScreenPosition.x - ax::NodeEditor::GetStyle().NodePadding.x, blockScreenPosition.y};
    registerPins(inputPorts, position, ax::NodeEditor::PinKind::Input);
    registerPins(outputPorts, blockScreenPosition, ax::NodeEditor::PinKind::Output);

    return NodeDrawResult{.topLeft = position, .pinAreaHeight = pinAreaHeight, .graphPreviewDrawResult = graphPreviewDrawResult};
}

std::optional<components::BlockDragConnectOverlay> FlowgraphEditor::updateUiControlDragConnect(std::span<UiGraphBlock* const> drawnBlocks) {
    if (!_blockDragConnect) {
        return std::nullopt;
    }
    auto overlay = _blockDragConnect->createOverlayDescription();
    if (!_blockDragConnect->update(drawnBlocks)) {
        return overlay;
    }
    if (!_blockDragConnect->cancelled()) {
        if (_blockDragConnect->releasedOnUniqueName().empty()) {
            _uiControlMultiSelectPopup.emplace(std::string(_blockDragConnect->sourceUniqueName()), *_graphModel);
        } else {
            _uiControlPropertyLinkPopup.emplace(std::move(*_blockDragConnect), *_graphModel);
        }
    }
    _blockDragConnect.reset();
    return overlay;
}

void FlowgraphEditor::drawUiControlPopups() {
    if (_uiControlPropertyLinkPopup && _uiControlPropertyLinkPopup->draw(*_graphModel) != components::SelectionPopupState::InProgress) {
        _uiControlPropertyLinkPopup.reset();
    }
    if (_uiControlMultiSelectPopup && _uiControlMultiSelectPopup->draw(*_graphModel) != components::SelectionPopupState::InProgress) {
        _uiControlMultiSelectPopup.reset();
    }
    if (_modifyUiConnectionsPopup && !_modifyUiConnectionsPopup->draw(_graphModel)) {
        _modifyUiConnectionsPopup.reset();
    }
}

void FlowgraphEditor::selectBlock(UiGraphBlock& block) {
    const auto ownerNames = ownersFor(block);
    if (!ownerNames) {
        return;
    }
    _editPaneContext.targetGraph = ownerNames->graph;
    _editPaneContext.setSelectedBlock(std::addressof(block), _graphModel);
    _editPaneContext.closeTime = std::chrono::system_clock::now() + LookAndFeel::instance().editPaneCloseDelay;
    if (hasGraphPreviews() && !graphPreviews->sendToFront(block.blockUniqueName)) {
        graphPreviews->pushNewPreview(*_graphModel, block.blockUniqueName);
    }
}

bool FlowgraphEditor::isBlockHovered(std::string_view blockUniqueName) {
    const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(blockUniqueName).block;
    if (!block) {
        return false;
    }
    makeCurrent();
    return ax::NodeEditor::GetHoveredNode() == ax::NodeEditor::NodeId(block);
}

FlowgraphEditor::GraphPreviewDockResult FlowgraphEditor::drawGraphPreviewDock(ImVec2 screenTopLeft, ImVec2 size) {
    GraphPreviewDockResult result;
    ImGui::SetCursorScreenPos(screenTopLeft);
    imw::Child dock(kGraphPreviewDockWindowId, size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (!dock) {
        return result;
    }

    const auto&  flowgraphLookAndFeel = LookAndFeel::instance().flowgraph;
    const float  closeButtonRadius    = .5f * ImGui::GetFrameHeight() * flowgraphLookAndFeel.graphPreviewCloseButtonFrameHeightRatio;
    const ImVec2 padding              = ImGui::GetStyle().WindowPadding + ImVec2{closeButtonRadius, closeButtonRadius};
    const float  spacing              = ImGui::GetStyle().ItemSpacing.x + closeButtonRadius;
    const auto   slotCount            = static_cast<float>(std::max(flowgraphLookAndFeel.graphPreviewMaxCount, 1UZ));
    const ImVec2 available            = ImGui::GetWindowSize() - padding * 2.f;
    const ImVec2 previewSize{std::max(0.f, (available.x - spacing * (slotCount - 1.f)) / slotCount), std::max(0.f, available.y)};
    const ImVec2 origin = ImGui::GetWindowPos() + padding;

    float offsetX = 0.f;
    for (const GraphPreview& preview : graphPreviews->previews) {
        const ImVec2 slotTopLeft = origin + ImVec2{offsetX, 0.f};
        offsetX += previewSize.x + spacing;
        const auto interaction = drawDockedGraphPreview(preview, ImRect{slotTopLeft, slotTopLeft + previewSize}, isBlockHovered(preview.targetBlockUniqueName));
        if (interaction.hovered) {
            result.hoveredTargetBlockUniqueName = preview.targetBlockUniqueName;
        }
        if (interaction.requestsAction()) {
            result.drawResult = GraphPreviewDrawResult{.previewId = preview.id, .interaction = interaction, .isInDock = true};
        }
    }
    return result;
}

void FlowgraphEditor::drawGraphPreviewTargetHighlight(const UiGraphBlock& block) {
    const auto&  flowgraphLookAndFeel = LookAndFeel::instance().flowgraph;
    const ImU32  colour               = LookAndFeel::getColorU32ImGui(&Palette::flowgraphGraphPreviewTarget);
    const auto   blockId              = ax::NodeEditor::NodeId(std::addressof(block));
    const ImVec2 nodePosition         = ax::NodeEditor::GetNodePosition(blockId);
    auto*        drawList             = ax::NodeEditor::GetNodeBackgroundDrawList(blockId);
    drawList->AddRect(nodePosition, nodePosition + ax::NodeEditor::GetNodeSize(blockId), colour, flowgraphLookAndFeel.nodeRounding, ImDrawFlags_None, flowgraphLookAndFeel.highlightThickness);
}

void FlowgraphEditor::drawGraphPreviewPortHighlight(const UiGraphBlock& block, const UiGraphBlock* exportTarget) {
    const UiGraphPort* port          = findFirstValidPortForGraphPreview(block);
    auto*              editorContext = reinterpret_cast<ax::NodeEditor::Detail::EditorContext*>(ax::NodeEditor::GetCurrentEditor());
    const auto*        pin           = port != nullptr ? editorContext->FindPin(ax::NodeEditor::PinId(port)) : nullptr;
    if (pin == nullptr) {
        return;
    }
    const auto&  flowgraphLookAndFeel = LookAndFeel::instance().flowgraph;
    const ImU32  highlightColor       = LookAndFeel::getColorU32ImGui(&Palette::flowgraphGraphPreviewTarget);
    const ImRect pinBounds            = pin->m_Bounds;
    const float  highlightThickness   = flowgraphLookAndFeel.highlightThickness;
    auto*        drawList             = ax::NodeEditor::GetNodeBackgroundDrawList(ax::NodeEditor::NodeId(std::addressof(block)));
    if (exportedPortShortenedDisplayName(port, exportTarget)) {
        drawList->AddRectFilled(pinBounds.Min - ImVec2{highlightThickness, highlightThickness}, pinBounds.Max + ImVec2{highlightThickness, highlightThickness}, highlightColor, flowgraphLookAndFeel.rectangularPortRounding + highlightThickness);
        return;
    }
    styleForDataType(port->portType).drawShapeSolid(drawList, pinBounds.GetCenter(), std::min(pinBounds.GetWidth(), pinBounds.GetHeight()) + 2.f * highlightThickness, highlightColor);
}

void FlowgraphEditor::handleGraphPreviewDrawResult(const GraphPreviewDrawResult& drawResult) {
    if (drawResult.interaction.closeClicked) {
        graphPreviews->close(drawResult.previewId);
        return;
    }
    if (drawResult.interaction.contextMenuRequested) {
        _graphPreviewContextMenuId = drawResult.previewId;
        ImGui::OpenPopup(kGraphPreviewContextMenuId);
    }
    if (drawResult.interaction.doubleClicked && drawResult.isInDock) {
        const GraphPreview* preview = graphPreviews->findById(drawResult.previewId);
        const UiGraphBlock* target  = preview ? _graphModel->recursiveFindBlockByUniqueName(preview->targetBlockUniqueName).block : nullptr;
        if (target != nullptr && target->parentBlock != nullptr && target->parentBlock == rootBlock()) {
            requestFocusOnBlock(target->blockUniqueName);
        }
    }
}

void FlowgraphEditor::drawGraphPreviewContextMenu() {
    auto menu = gr::od::ChoiceMenu(std::format("{}", kGraphPreviewContextMenuId).c_str(), ChoiceMenuFlags::None);
    if (!menu) {
        return;
    }
    const GraphPreview* preview = hasGraphPreviews() ? graphPreviews->findById(_graphPreviewContextMenuId) : nullptr;
    if (preview == nullptr) {
        closeCurrentPopup(); // the preview was removed while its menu was open
        return;
    }
    const GraphPreview chosenPreview = *preview; // a choice changes the list of previews
    const auto         choice        = drawGraphPreviewChoiceMenuItems(*_graphModel, chosenPreview);
    if (choice.close) {
        graphPreviews->close(chosenPreview.id);
    } else if (choice.chartKind) {
        graphPreviews->setChartKind(*_graphModel, chosenPreview.id, *choice.chartKind);
    }
}

void FlowgraphEditor::sendPinsConnectedGraphMessage(ax::NodeEditor::PinId startPinId, ax::NodeEditor::PinId endPinId) {
    auto* startPort = startPinId.AsPointer<UiGraphPort>();
    auto* endPort   = endPinId.AsPointer<UiGraphPort>();

    if (startPort->portDirection == endPort->portDirection) {
        ax::NodeEditor::RejectNewItem();

    } else {
        // the pins arrive in drag order (start, end): ordered here by port direction
        auto* outputPort = startPort->portDirection == gr::PortDirection::OUTPUT ? startPort : endPort;
        auto* inputPort  = startPort->portDirection == gr::PortDirection::INPUT ? startPort : endPort;

        if (ax::NodeEditor::AcceptNewItem()) {
            auto owner = ownersForRoot();
            if (!owner) {
                return;
            }
            gr::Message message = toScheduler(*owner, gr::scheduler::property::kEmplaceEdge, emplaceEdgeData(outputPort->ownerBlock->blockUniqueName, outputPort->portName, inputPort->ownerBlock->blockUniqueName, inputPort->portName));

            // an exported input port cannot also have an internal edge, so unexport it before connecting
            if (const auto exportedName = inputPort->getExportedName(exportPortTargetBlock())) {
                ExportPortMessageData unexportMessage{
                    .uniqueBlockName = inputPort->ownerBlock->blockUniqueName,
                    .portDirection   = "input",
                    .portName        = inputPort->portName,
                    .exportedName    = "", // -Wmissing-designated-field-initializers
                    .exportFlag      = false,
                };

                if (hasExternalEdgesForExportedPort(*exportedName)) {
                    // defer to a confirmation popup, external edges would be disconnected
                    _popupEdgeConflict  = EdgeConflict::UnexportingPortHasExternalConnection;
                    unexportPortRequest = UnexportPortRequest{.message = std::move(unexportMessage), .exportedName = *exportedName, .thenEmplaceEdge = std::move(message)};
                    return;
                }
                requestExportPort(unexportMessage);
            }

            _graphModel->sendMessage(std::move(message));
        }
    }
}

void FlowgraphEditor::updatePinDrag(BoundingBox boundingBox, ImVec4 linkColor) {
    if (auto creation = imw::node_editor::Creation(linkColor, LookAndFeel::instance().flowgraph.newLinkThickness)) {
        // allow the user to drag outside the bounds of a subgraph to export a port
        if (_editorLevel > 0) {
            this->drawBoundingBoxExterior(boundingBox);
        }
        this->_timeSpentHoldingPin += ImGui::GetIO().DeltaTime;

        ax::NodeEditor::PinId startPinId, endPinId;
        if (ax::NodeEditor::QueryNewLink(&startPinId, &endPinId)) {
            // the pins come in drag order (start, end) whatever their direction; the end pin is valid only once the link is over another pin
            if (startPinId && endPinId) {
                this->sendPinsConnectedGraphMessage(startPinId, endPinId);
            }
        }

        ax::NodeEditor::PinId heldPinId;
        if (_editorLevel > 0 && ax::NodeEditor::QueryNewNode(&heldPinId)) {
            auto* port = heldPinId.AsPointer<UiGraphPort>();
            assert(port);

            if (!port->isExportedTo(exportPortTargetBlock())) {
                _draggingPinExportRequest = ExportPortMessageData{
                    .uniqueBlockName = port->ownerBlock ? port->ownerBlock->blockUniqueName : "UNKNOWN"s,
                    .portDirection   = port->portDirection == gr::PortDirection::INPUT ? "input"s : "output"s,
                    .portName        = port->portName,
                    .exportedName    = getDefaultExportedName(port),
                    .exportFlag      = true,
                };
            }
        }
    } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (_draggingPinExportRequest && !boundingBox.contains(ImGui::GetMousePos())) {
            if (internalEdgeForInputPort(*_draggingPinExportRequest)) {
                // defer to a confirmation popup, an exported input port cannot also have an internal edge
                _popupEdgeConflict    = EdgeConflict::InputHasInternalConnection;
                exportConflictRequest = *_draggingPinExportRequest;
            } else {
                requestExportPort(*_draggingPinExportRequest);
            }
        }
        _draggingPinExportRequest  = {};
        this->_timeSpentHoldingPin = 0.f;
    }
}

namespace {
void addRectangleToBoundingBox(std::optional<FlowgraphEditor::BoundingBox>& boundingBox, ImVec2 rectPosition, ImVec2 rectSize) {
    if (boundingBox.has_value()) {
        boundingBox->addRectangle(rectPosition, rectSize);
    } else {
        boundingBox = FlowgraphEditor::BoundingBox{
            .minX = rectPosition.x,
            .minY = rectPosition.y,
            .maxX = rectPosition.x + rectSize.x,
            .maxY = rectPosition.y + rectSize.y,
        };
    }
}

void addBlockToBoundingBox(std::optional<FlowgraphEditor::BoundingBox>& boundingBox, const UiGraphBlock& block, ImVec2 blockPosition, float connectionLabelsWidth) {
    // the UI connection labels need to be added to the bounding box of the block so that auto-layout takes them into account
    const ImVec2 labelsSize{connectionLabelsWidth, 0.F};
    addRectangleToBoundingBox(boundingBox, blockPosition - labelsSize, ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(&block)) + labelsSize);
}

/// finds all blocks without a storedXY and places them into the corner of the given bounding box and expands the bounding box accordingly
void placeBlocksWithoutStoredPosition(std::span<UiGraphBlock* const> graphBlocks, std::span<const UiGraphModel::ParsedUiControlTargetMap> parsedUiControlTargetMaps, std::optional<FlowgraphEditor::BoundingBox>& boundingBox) {
    for (UiGraphBlock* block : graphBlocks) {
        if (block->storedXY) {
            continue;
        }
        const auto   bounds                = boundingBox.value_or(FlowgraphEditor::kDefaultBoundingBox);
        const float  connectionLabelsWidth = components::uiControlConnectionLabelsWidth(UiGraphModel::uiControlledProperties(*block, parsedUiControlTargetMaps));
        const ImVec2 position{bounds.minX + connectionLabelsWidth, bounds.maxY + LookAndFeel::instance().flowgraph.unplacedBlockGap};
        ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(block), position);
        addBlockToBoundingBox(boundingBox, *block, position, connectionLabelsWidth);
    }
}

/// this draws things on top of normal port positions
/// - for exported ports this draws their rect with the exported name
/// - for non-exported ports it just draws their tooltip (which needs to not be in canvas space so it is separate from drawing)
void drawPortDecorations(ImDrawList* drawList, std::span<const UiGraphPort* const> ports, const UiGraphBlock* exportTarget, const FlowgraphEditor::NodeDrawResult& blockDrawResult, float anchorX, bool isInput) {
    const auto& flowgraphLookAndFeel = LookAndFeel::instance().flowgraph;
    const float blockTopY            = blockDrawResult.topLeft.y - ax::NodeEditor::GetStyle().NodePadding.y;

    for (std::size_t i = 0; i < ports.size(); ++i) {
        auto portExportedDisplayName = exportedPortShortenedDisplayName(ports[i], exportTarget);
        auto info                    = calculatePinDrawInfo(portExportedDisplayName, i, ports.size(), anchorX, blockTopY, blockDrawResult.pinAreaHeight, isInput);

        if (!portExportedDisplayName) {
            // the node editor draws these pins, see addPin()
            if (ImGui::IsMouseHoveringRect(info.topLeft, info.topLeft + info.size)) {
                // node editor tooltips need a suspended canvas, see imgui-node-editor/examples/widgets-example
                ax::NodeEditor::Suspend();
                ImGui::SetTooltip("%s (%s)", ports[i]->portName.c_str(), ports[i]->portType.c_str());
                ax::NodeEditor::Resume();
            }
            continue;
        }

        const auto& typeStyle = styleForDataType(ports[i]->portType);
        const auto  textColor = ImGui::ColorConvertFloat4ToU32(LookAndFeel::instance().palette().flowgraphBg);
        drawList->AddRectFilled(info.topLeft, info.topLeft + info.size, typeStyle.color(), flowgraphLookAndFeel.rectangularPortRounding);
        drawList->AddRect(info.topLeft, info.topLeft + info.size, darkenOrLighten(typeStyle.color()), flowgraphLookAndFeel.rectangularPortRounding);
        drawList->AddText(info.font, info.fontSize, ImVec2{info.topLeft.x + flowgraphLookAndFeel.exportedTabPaddingH, info.topLeft.y + flowgraphLookAndFeel.exportedTabPaddingV}, textColor, portExportedDisplayName->c_str());
    }
}

void drawUiControlConnectionTargetOutline(const UiGraphBlock& block, bool isDropTarget) {
    const auto  blockId      = ax::NodeEditor::NodeId(&block);
    const auto  nodePosition = ax::NodeEditor::GetNodePosition(blockId);
    const float thickness    = isDropTarget ? LookAndFeel::instance().flowgraph.dropTargetOutlineThickness : LookAndFeel::instance().flowgraph.highlightThickness;
    ax::NodeEditor::GetNodeBackgroundDrawList(blockId)->AddRect(nodePosition, nodePosition + ax::NodeEditor::GetNodeSize(blockId), LookAndFeel::getColorU32ImGui(&Palette::flowgraphUiControlPendingConnection), LookAndFeel::instance().flowgraph.nodeRounding, ImDrawFlags_None, thickness);
}

[[nodiscard]] FlowgraphEditor::BoundingBox graphAndUiControlRegionBoundingBoxWithMargin(const std::optional<FlowgraphEditor::BoundingBox>& graphBoundingBox, const std::optional<ImRect>& uiControlRegionBounds) {
    constexpr static std::size_t kMarginPixels = 10;
    auto                         out           = graphBoundingBox.value_or(FlowgraphEditor::kDefaultBoundingBox);
    if (uiControlRegionBounds) {
        out.addRectangle(uiControlRegionBounds->Min, uiControlRegionBounds->GetSize());
    }
    out.minX -= kMarginPixels;
    out.minY -= kMarginPixels;
    out.maxX += kMarginPixels;
    out.maxY += kMarginPixels;
    return out;
}
} // namespace

bool FlowgraphEditor::GraphDrawContext::isPendingMultiSelectTarget(const UiGraphBlock& block) const { //
    return multiSelectControl && isPendingMultiSelectConnection(*multiSelectControl, *multiSelectHoveredProperty, block);
}

bool FlowgraphEditor::GraphDrawContext::isCompatibleWithDragSource(const UiGraphBlock& candidate) const {
    assert(bool(dragSourceControl) == bool(propertiesControlledByDragSource));
    return propertiesControlledByDragSource && UiGraphModel::doesBlockHaveACompatibleProperty(*dragSourceControl, *propertiesControlledByDragSource, candidate);
}

std::optional<components::PropertyConnectionIndicator> FlowgraphEditor::GraphDrawContext::pendingMultiSelectConnectionIndicator(const UiGraphBlock& block) const {
    if (!isPendingMultiSelectTarget(block)) {
        return std::nullopt;
    }
    return components::PropertyConnectionIndicator{
        .propertyName    = std::string(*multiSelectHoveredProperty),
        .blockName       = multiSelectControl->blockName,
        .blockUniqueName = multiSelectControl->blockUniqueName,
        .color           = LookAndFeel::getColorU32ImGui(&Palette::flowgraphUiControlPendingConnection),
        .isInteractive   = false,
    };
}

FlowgraphEditor::GraphDrawContext FlowgraphEditor::makeGraphDrawContext(std::span<UiGraphBlock* const> drawnBlocks, std::span<const ax::NodeEditor::NodeId> movableNodes, std::string_view graphPreviewHoveredTarget) {
    const std::optional<std::string_view> multiSelectHoveredProperty = _uiControlMultiSelectPopup ? _uiControlMultiSelectPopup->hoveredProperty() : std::nullopt;
    const UiGraphBlock*                   dragSourceControl          = _blockDragConnect ? _graphModel->recursiveFindBlockByUniqueName(_blockDragConnect->sourceUniqueName()).block : nullptr;
    return GraphDrawContext{
        .exportTarget                     = exportPortTargetBlock(),
        .movableNodes                     = movableNodes,
        .graphPreviewHoveredTarget        = graphPreviewHoveredTarget,
        .multiSelectHoveredProperty       = multiSelectHoveredProperty,
        .multiSelectControl               = multiSelectHoveredProperty ? _graphModel->recursiveFindBlockByUniqueName(_uiControlMultiSelectPopup->controlUniqueName()).block : nullptr,
        .dragSourceControl                = dragSourceControl,
        .propertiesControlledByDragSource = dragSourceControl ? _graphModel->resolveControlledProperties(*dragSourceControl) : std::unexpected("no UI control is being dragged from"),
        .dragConnectDropTarget            = _blockDragConnect ? components::BlockDragConnectInteraction::blockUnderMouse(drawnBlocks) : nullptr, // canvas space mouse
    };
}

bool FlowgraphEditor::isFilteredOut(const UiGraphBlock& block) const { return _filterBlock && !_graphModel->blockInTree(block, *_filterBlock); }

void FlowgraphEditor::restoreStoredNodePositions(std::span<UiGraphBlock* const> graphBlocks) {
    for (const auto& block : graphBlocks) {
        if (block->storedXY) {
            ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(block), {block->storedXY->x, block->storedXY->y});
        } else if (_firstDraw) {
            _rearrangeRequested = true;
        }
    }
    if (!graphBlocks.empty()) {
        _firstDraw = false;
    }
}

std::optional<FlowgraphEditor::GraphPreviewDrawResult> FlowgraphEditor::drawGraphBlock(UiGraphBlock& block, const UiGraphModel::ControlledPropertyMap& controlledProperties, const GraphDrawContext& context) {
    const auto blockId     = ax::NodeEditor::NodeId(&block);
    const auto inputPorts  = displayedPorts(block, block.inputPorts());
    const auto outputPorts = displayedPorts(block, block.outputPorts());

    const float       originalAlpha = std::exchange(ImGui::GetStyle().Alpha, isFilteredOut(block) ? LookAndFeel::instance().flowgraph.filteredOutBlockAlpha : ImGui::GetStyle().Alpha);
    gr::on_scope_exit restoreStyle  = [&] { ImGui::GetStyle().Alpha = originalAlpha; };

    const auto blockDrawResult = this->drawNode(block, controlledProperties, inputPorts, outputPorts, context.pendingMultiSelectConnectionIndicator(block), context.movableNodes);
    const auto blockSize       = ax::NodeEditor::GetNodeSize(blockId);

    if (LookAndFeel::instance().isLcars()) {
        const float           blockTopY    = blockDrawResult.topLeft.y - ax::NodeEditor::GetStyle().NodePadding.y;
        const ImVec2          nodePosition = ax::NodeEditor::GetNodePosition(blockId);
        const auto            deviceColour = _deviceColours.find(&block);
        const bool            isGroup      = block.isScheduler() || block.isGraph();
        const NodeFrameColors frameColors{
            .sides   = deviceColour != _deviceColours.end() ? ImGui::GetColorU32(deviceColour->second) : lcars::colorU32(isGroup ? &LcarsPalette::frameAlternate : &LcarsPalette::frame),
            .topBand = lcars::colorU32(isGroup ? &LcarsPalette::frame : &LcarsPalette::frameAlternate),
        };
        drawLcarsNodeFrame(ax::NodeEditor::GetNodeBackgroundDrawList(blockId), ImRect{nodePosition, nodePosition + blockSize}, withoutNamespaceQualifiers(block.blockName), //
            pinSpansY(inputPorts, context.exportTarget, blockDrawResult.topLeft.x, blockTopY, blockDrawResult.pinAreaHeight, true),                                         //
            pinSpansY(outputPorts, context.exportTarget, blockDrawResult.topLeft.x + blockSize.x, blockTopY, blockDrawResult.pinAreaHeight, false), frameColors,            //
            ax::NodeEditor::IsNodeSelected(blockId) ? NodeEmphasis::Selected : (ax::NodeEditor::GetHoveredNode() == blockId ? NodeEmphasis::Hovered : NodeEmphasis::None));
    }

    const std::optional<GraphPreviewDrawResult>& inlineGraphPreview        = blockDrawResult.graphPreviewDrawResult;
    const bool                                   graphPreviewHoveredInDock = !context.graphPreviewHoveredTarget.empty() && block.blockUniqueName == context.graphPreviewHoveredTarget;
    const bool                                   inlineGraphPreviewHovered = inlineGraphPreview && inlineGraphPreview->interaction.hovered;
    if (graphPreviewHoveredInDock || inlineGraphPreviewHovered) {
        drawGraphPreviewPortHighlight(block, context.exportTarget); // before the ports, so that it shows behind them
    }

    // pins drawn after the node ends: drawn inside, they would grow the node, which places the output pins, so it would grow every frame
    ImGui::SetCursorScreenPos(blockDrawResult.topLeft);
    auto* drawList = ax::NodeEditor::GetNodeBackgroundDrawList(blockId);
    drawPortDecorations(drawList, inputPorts, context.exportTarget, blockDrawResult, blockDrawResult.topLeft.x, true);
    drawPortDecorations(drawList, outputPorts, context.exportTarget, blockDrawResult, blockDrawResult.topLeft.x + blockSize.x, false);

    if (context.isPendingMultiSelectTarget(block) || context.isCompatibleWithDragSource(block)) {
        drawUiControlConnectionTargetOutline(block, &block == context.dragConnectDropTarget);
    }

    if (graphPreviewHoveredInDock) {
        drawGraphPreviewTargetHighlight(block);
    }

    if (inlineGraphPreview && inlineGraphPreview->interaction.requestsAction()) {
        return inlineGraphPreview;
    }
    return std::nullopt;
}

void FlowgraphEditor::applyRequestedNodeLayout(UiGraphBlock& rootBlock) {
    // the node editor restores the previous view when resized: a fit followed by a resize is repeated
    const ImVec2 canvasSize    = ax::NodeEditor::GetScreenSize();
    const bool   canvasResized = canvasSize.x != _lastCanvasSize.x || canvasSize.y != _lastCanvasSize.y;
    _lastCanvasSize            = canvasSize;
    if (std::exchange(_fitJustApplied, false) && canvasResized) {
        _fitRequested = true;
    }

    // arranged only after drawing has measured every block
    if (std::exchange(_rearrangeRequested, false)) {
        sortNodes(&rootBlock);
        _fitRequested = true;
    } else if (_fitRequested) {
        _fitRequested = false;
        fitIntoView(rootBlock, showEditorControls || closeRequestedCallback ? LookAndFeel::instance().flowgraph.controlsBarHeight + LookAndFeel::instance().flowgraph.controlsBarPadding : 0.f);
        _fitJustApplied = true;
    }
}

void FlowgraphEditor::applyFocusBlockRequest() {
    if (!_focusBlockRequest) {
        return;
    }
    if (auto* focusBlock = _graphModel->recursiveFindBlockByUniqueName(*_focusBlockRequest).block) {
        const auto focusNodeSize = ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(focusBlock));
        if (focusNodeSize.x > 0.f && focusNodeSize.y > 0.f) {
            focusOnBlockWithDefaultZoomLevel(*focusBlock);
        } else {
            assert(focusNodeSize.x <= 0.f && focusNodeSize.y <= 0.f && "expected UI control blocks to be drawn in every editor or subgraph, so Jump to Control action can always work");
        }
    }
    _focusBlockRequest.reset();
}

void FlowgraphEditor::drawEdges(std::span<const UiGraphEdge> edges) {
    const auto deviceColourOf = [this](const UiGraphPort* port) -> std::optional<ImVec4> {
        const auto found = _deviceColours.find(port->ownerBlock);
        return found == _deviceColours.end() ? std::nullopt : std::optional(found->second);
    };
    for (const UiGraphEdge& edge : edges) {
        const UiGraphBlock& sourceBlock      = *edge.edgeSourcePort->ownerBlock;
        const UiGraphBlock& destinationBlock = *edge.edgeDestinationPort->ownerBlock;
        if (sourceBlock.isHidden() || destinationBlock.isHidden() || isFilteredOut(sourceBlock) || isFilteredOut(destinationBlock)) {
            continue;
        }
        const bool   isEventLink = isEventDataType(edge.edgeSourcePort->portType);
        const ImVec4 color       = deviceColourOf(edge.edgeSourcePort).or_else([&] { return deviceColourOf(edge.edgeDestinationPort); }).value_or(LookAndFeel::instance().palette().flowgraphHostLink);
        ax::NodeEditor::Link(ax::NodeEditor::LinkId(&edge), //
            ax::NodeEditor::PinId(edge.edgeSourcePort),     //
            ax::NodeEditor::PinId(edge.edgeDestinationPort), isEventLink ? ImVec4{} : color);
        const auto start = _pinPivots.find(edge.edgeSourcePort);
        const auto end   = _pinPivots.find(edge.edgeDestinationPort);
        if (isEventLink && start != _pinPivots.end() && end != _pinPivots.end()) {
            drawDashedLink(ImGui::GetWindowDrawList(), start->second, end->second, ImGui::GetColorU32(color));
        }
    }
}

void FlowgraphEditor::updateBoundingBoxExteriorHoverTime() {
    if (this->_wasHoveringBoundingBoxExteriorThisFrame) {
        if (this->_timeSpentHoveringBoundingBoxExterior < LookAndFeel::instance().flowgraph.exportAreaHoverFadeSeconds) {
            this->_timeSpentHoveringBoundingBoxExterior += ImGui::GetIO().DeltaTime;
        }
    } else if (this->_timeSpentHoveringBoundingBoxExterior > 0) {
        this->_timeSpentHoveringBoundingBoxExterior -= ImGui::GetIO().DeltaTime;
    }
}

FlowgraphEditor::DrawGraphResult FlowgraphEditor::drawGraph(const ImVec2& size, std::string_view graphPreviewHoveredTarget) {
    auto* rootBlock = this->rootBlock();
    if (!rootBlock) {
        return {};
    }

    _deviceColours.clear();

    const std::vector<UiGraphBlock*> graphBlocks               = nodeBlocks(*rootBlock);
    const std::vector<UiGraphBlock*> controlBlocks             = showUiControlBlocks ? uiControlBlocks(*_graphModel) : std::vector<UiGraphBlock*>{};
    const auto                       parsedUiControlTargetMaps = _graphModel->parseAllUiControlTargetMaps();

    makeCurrent();
    dropReferencesToDeletedBlocks();
    _pinPivots.clear();

    std::vector<UiGraphBlock*> drawnBlocks = graphBlocks;
    drawnBlocks.insert(drawnBlocks.end(), controlBlocks.cbegin(), controlBlocks.cend());

    restoreStoredNodePositions(graphBlocks);

    gr::on_scope_exit capturePositions = [&] {
        for (const auto& block : graphBlocks) {
            const auto position = ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(block));
            block->storedXY     = UiGraphBlock::StoredXY{position.x, position.y};
        }
    };
    const int                nHiddenBorderColours = LookAndFeel::instance().flowgraph.canvasBorder ? 0 : 2;
    gr::on_scope_exit        showBorderAgain      = [nHiddenBorderColours] { ImGui::PopStyleColor(nHiddenBorderColours); };
    imw::node_editor::Editor nodeEditor(_editorName.c_str(), size);
    gr::on_scope_exit        hideBorder = [nHiddenBorderColours] {
        for (const ImGuiCol colour : {ImGuiCol_Border, ImGuiCol_BorderShadow}) {
            if (nHiddenBorderColours > 0) {
                ImGui::PushStyleColor(colour, ImVec4{});
            }
        }
    };

    const std::vector<ax::NodeEditor::NodeId> movableNodes     = graphBlocks | std::views::transform([](UiGraphBlock* block) { return ax::NodeEditor::NodeId(block); }) | std::ranges::to<std::vector>();
    const GraphDrawContext                    blockDrawContext = makeGraphDrawContext(drawnBlocks, movableNodes, graphPreviewHoveredTarget);

    std::optional<GraphPreviewDrawResult> graphPreviewDrawResult;
    std::optional<BoundingBox>            boundingBox;

    // we need to draw the regular blocks first because the layout of the ui control blocks is dependent on the size of the rest of the graph
    for (UiGraphBlock* block : graphBlocks) {
        const auto controlledProperties = UiGraphModel::uiControlledProperties(*block, parsedUiControlTargetMaps);
        if (auto blockGraphPreview = drawGraphBlock(*block, controlledProperties, blockDrawContext)) {
            graphPreviewDrawResult = std::move(blockGraphPreview);
        }
        if (block->storedXY) {
            addBlockToBoundingBox(boundingBox, *block, ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(block)), components::uiControlConnectionLabelsWidth(controlledProperties));
        }
    }
    placeBlocksWithoutStoredPosition(graphBlocks, parsedUiControlTargetMaps, boundingBox);

    const auto graphBounds           = boundingBox.value_or(kDefaultBoundingBox);
    const auto uiControlRegionBounds = components::calculateAndArrangeUiControlBlocksDesignatedRegion(parsedUiControlTargetMaps, controlBlocks, ImRect(ImVec2{graphBounds.minX, graphBounds.minY}, ImVec2{graphBounds.maxX, graphBounds.maxY}));
    if (uiControlRegionBounds) {
        components::drawUiControlRegionBackgroundRect(*uiControlRegionBounds);
    }
    for (UiGraphBlock* control : controlBlocks) {
        if (auto controlGraphPreview = drawGraphBlock(*control, UiGraphModel::uiControlledProperties(*control, parsedUiControlTargetMaps), blockDrawContext)) {
            graphPreviewDrawResult = std::move(controlGraphPreview);
        }
    }

    applyRequestedNodeLayout(*rootBlock);
    applyFocusBlockRequest();
    drawEdges(rootBlock->childEdges);

    auto dragConnectOverlay = this->updateUiControlDragConnect(drawnBlocks);

    // fade out the bounding box effect. though updatePinDrag() may call drawBoundingBoxExterior() and stop this from happening
    this->_wasHoveringBoundingBoxExteriorThisFrame = false;
    this->updatePinDrag(graphAndUiControlRegionBoundingBoxWithMargin(boundingBox, uiControlRegionBounds), ImGui::GetStyle().Colors[ImGuiCol_Text]);
    updateBoundingBoxExteriorHoverTime();

    return DrawGraphResult{.dragConnectOverlay = dragConnectOverlay, .inlineGraphPreviewDrawResult = graphPreviewDrawResult};
}

UiGraphBlock* FlowgraphEditor::rootBlockOrAdoptExchangedGraph() {
    if (auto* existingRootBlock = rootBlock()) {
        return existingRootBlock;
    }
    // the graph may not exist yet after a graph exchange, with a stale root block name of the old graph
    auto* exportTarget = exportPortTargetBlock();
    if (const auto* schedulerInfo = exportTarget ? std::get_if<UiGraphBlock::SchedulerBlockInfo>(&exportTarget->blockCategoryInfo) : nullptr; !schedulerInfo || !schedulerInfo->childrenLoaded || exportTarget->childBlocks.empty()) {
        return nullptr;
    }
    _rootBlockUniqueName = exportTarget->childBlocks.front()->blockUniqueName;
    _firstDraw           = true;
    return exportTarget->childBlocks.front().get();
}

FlowgraphEditor::Buttons FlowgraphEditor::availableButtons() const {
    return {
        .openNewBlockDialog       = showEditorControls && openNewBlockSelectorCallback,
        .openNewSubGraphDialog    = showEditorControls && openNewSubGraphSelectorCallback,
        .openRemoteSignalSelector = showEditorControls && openAddRemoteSignalCallback,
        .rearrangeBlocks          = showEditorControls,
        .exportAllUnusedPorts     = showEditorControls && _editorLevel > 0,
        .closeWindow              = static_cast<bool>(closeRequestedCallback),
    };
}

void FlowgraphEditor::handleButtonClicks(const Buttons& clicked) {
    if (clicked.rearrangeBlocks) {
        _rearrangeRequested = true;
    }

    if (clicked.exportAllUnusedPorts) {
        exportAllUnusedPorts();
    }

    if (openNewBlockSelectorCallback && clicked.openNewBlockDialog) {
        openNewBlockSelectorCallback(_graphModel);
    }

    if (openNewSubGraphSelectorCallback && clicked.openNewSubGraphDialog) {
        openNewSubGraphSelectorCallback(_graphModel);
    }

    if (openAddRemoteSignalCallback && clicked.openRemoteSignalSelector) {
        openAddRemoteSignalCallback(_graphModel);
    }
}

void FlowgraphEditor::drawExportPortNamePopup() {
    if (!exportPortRequest) {
        return;
    }
    ImGui::OpenPopup("Exported port name");
    if (auto popup = Popup("Exported port name", PopupOptions{.flags = PopupFlags::WantsExclusiveFocus | PopupFlags::Modal, .desktopWindowFlags = ImGuiWindowFlags_AlwaysAutoResize})) {
        ImGui::Text("Enter the name the port will be visible as:");
        ImGui::InputText("##Input", &exportPortTextField);

        {
            imw::Disabled _(exportPortTextField.empty());
            if (textButton("OK")) {
                exportPortRequest->exportedName = exportPortTextField;
                requestExportPort(*exportPortRequest);

                exportPortRequest.reset();
                exportPortTextField.clear();
            }
        }
        ImGui::SameLine();
        if (textButton("Cancel")) {
            exportPortRequest.reset();
            exportPortTextField.clear();
        }
    }
}

namespace {
components::YesNoPopupOptions edgeConflictPopupOptions(FlowgraphEditor::EdgeConflict edgeConflict) {
    switch (edgeConflict) {
    case FlowgraphEditor::EdgeConflict::InputHasInternalConnection:
        return components::YesNoPopupOptions{
            .yesText   = "Disconnect internal edge before exporting",
            .noText    = "Cancel exporting",
            .titleText = "An input port can only have one connection",
        };
    case FlowgraphEditor::EdgeConflict::UnexportingPortHasExternalConnection:
        return components::YesNoPopupOptions{
            .yesText   = "Yes, unexport and disconnect all",
            .noText    = "Cancel and keep external connections",
            .titleText = "Unexporting port will disconnect external edges. Are you sure?",
        };
    }
    std::unreachable();
}
} // namespace

void FlowgraphEditor::applyEdgeConflictResolution() {
    if (unexportPortRequest) {
        for (const UiGraphEdge* externalEdge : externalEdgesForExportedPort(unexportPortRequest->exportedName)) {
            requestEdgeRemoval(*externalEdge);
        }
        requestExportPort(unexportPortRequest->message);
        if (unexportPortRequest->thenEmplaceEdge) {
            _graphModel->sendMessage(std::move(*unexportPortRequest->thenEmplaceEdge));
        }
    }
    if (exportConflictRequest) {
        if (const UiGraphEdge* internalEdge = internalEdgeForInputPort(*exportConflictRequest)) {
            requestEdgeRemoval(*internalEdge);
        }
        if (exportConflictRequest->exportedName.empty()) {
            exportPortRequest = std::move(*exportConflictRequest); // ask for the exported name next
        } else {
            requestExportPort(*exportConflictRequest);
        }
    }
}

void FlowgraphEditor::drawEdgeConflictPopup() {
    if (!unexportPortRequest && !exportConflictRequest) {
        return;
    }
    constexpr static const char* kEdgeConflictPopupId = "##Edge conflict";
    ImGui::OpenPopup(kEdgeConflictPopupId);

    using namespace components;
    const auto popupResult = beginYesNoPopup(kEdgeConflictPopupId, edgeConflictPopupOptions(_popupEdgeConflict), ImGuiWindowFlags_AlwaysAutoResize);
    if (isPopupConfirmed(popupResult)) {
        applyEdgeConflictResolution();
    }
    if (isPopupOpen(popupResult)) {
        endPopup();
    }

    if (!ImGui::IsPopupOpen(kEdgeConflictPopupId)) {
        // popup closed, so the user's request is either cancelled or applied
        unexportPortRequest.reset();
        exportConflictRequest.reset();
    }
}

void FlowgraphEditor::handleCanvasMouseClicks(const std::optional<GraphPreviewDrawResult>& graphPreviewDrawResult) {
    const auto graphPreviewRequested  = [&graphPreviewDrawResult](bool GraphPreviewInteraction::*action) { return graphPreviewDrawResult && graphPreviewDrawResult->interaction.*action; };
    const bool blockMenuButtonPressed = _blockContextMenuRequest != nullptr;

    const auto mouseDrag         = ImLengthSqr(ImGui::GetMouseDragDelta(ImGuiMouseButton_Right));
    const auto backgroundClicked = ax::NodeEditor::GetBackgroundClickButtonIndex();

    if (!blockMenuButtonPressed && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && mouseDrag < 200 && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
        auto hoveredNode = ax::NodeEditor::GetHoveredNode();
        auto block       = hoveredNode.AsPointer<UiGraphBlock>();

        if (!block) {
            _editPaneContext.setSelectedBlock(nullptr, nullptr);
        } else {
            selectBlock(*block);
        }
    }

    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        auto doubleClickedNode = ax::NodeEditor::GetDoubleClickedNode();
        auto block             = doubleClickedNode.AsPointer<UiGraphBlock>();
        if (block && (block->isGraph() || block->isScheduler()) && !graphPreviewRequested(&GraphPreviewInteraction::doubleClicked)) {
            requestGraphEdit(block);
        }
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !graphPreviewRequested(&GraphPreviewInteraction::contextMenuRequested)) {
        auto hoveredNode = ax::NodeEditor::GetHoveredNode();
        auto block       = hoveredNode.AsPointer<UiGraphBlock>();
        if (block) {
            ImGui::OpenPopup("block_ctx_menu");
            _selectedBlockUniqueName = block->blockUniqueName;
        }
    }
    if (blockMenuButtonPressed) {
        ImGui::OpenPopup("block_ctx_menu");
        _selectedBlockUniqueName = std::exchange(_blockContextMenuRequest, nullptr)->blockUniqueName;
    }

    if (backgroundClicked == ImGuiMouseButton_Right && mouseDrag < 200) {
        ImGui::OpenPopup("ctx_menu");
        _contextMenuPosition = ax::NodeEditor::ScreenToCanvas(ImGui::GetMousePos());
    }
}

void FlowgraphEditor::drawBackgroundContextMenu() {
    if (auto backgroundMenu = ChoiceMenu("ctx_menu", ChoiceMenuFlags::WantsExclusiveFocus | ChoiceMenuFlags::SupportsRadialMenu)) {
        if (choiceMenuAction("Refresh graph", {.icon = "\u{f021}"})) { // arrows-rotate
            _graphModel->requestFullUpdate();
            _graphModel->requestAvailableBlocksTypesUpdate();
        }
        if (_filterBlock != nullptr && choiceMenuAction("Remove filter", {.icon = kRemoveFilterIcon})) {
            _filterBlock = nullptr;
        }
        drawGroupingChoices(selectedBlockUniqueNames());
    }
}

void FlowgraphEditor::forwardPendingGroupBlocksRequest() {
    if (!_pendingGroupBlocksRequest) {
        return;
    }
    if (openGroupBlocksSelectorCallback) {
        openGroupBlocksSelectorCallback(std::move(*_pendingGroupBlocksRequest));
    }
    _pendingGroupBlocksRequest.reset();
}

void FlowgraphEditor::requestBlockControlsPanelInSplitPane(ImVec2 contentScreenTopLeft, ImVec2 contentSize, bool horizontalSplit, float splitRatio) {
    if (!requestBlockControlsPanel) {
        return;
    }
    const float halfSplitterWidth = LookAndFeel::instance().splitterWidth / 2.f;
    if (horizontalSplit) {
        const float panelWidth = contentSize.x * splitRatio;
        requestBlockControlsPanel(_editPaneContext, {contentScreenTopLeft.x + contentSize.x - panelWidth + halfSplitterWidth, contentScreenTopLeft.y}, {panelWidth - halfSplitterWidth, contentSize.y}, true);
    } else {
        const float panelHeight = contentSize.y * splitRatio;
        requestBlockControlsPanel(_editPaneContext, {contentScreenTopLeft.x, contentScreenTopLeft.y + contentSize.y - panelHeight + halfSplitterWidth}, {contentSize.x, panelHeight - halfSplitterWidth}, false);
    }
}

void FlowgraphEditor::draw(const ImVec2& contentTopLeft, const ImVec2& contentSize) {
    if (!rootBlockOrAdoptExchangedGraph()) {
        return;
    }

    makeCurrent();

    imw::PushCursorPosition origCursorPos;

    ImGui::SetCursorPos(contentTopLeft);
    const ImVec2 contentScreenTopLeft = ImGui::GetCursorScreenPos(); // SetNextWindowPos takes screen coordinates

    const bool  horizontalSplit = contentSize.x > contentSize.y;
    const float ratio           = components::splitter(_splitter, contentSize, horizontalSplit, LookAndFeel::instance().splitterWidth, LookAndFeel::instance().splitterDefaultRatio, !_editPaneContext.selectedBlock());

    const bool   showGraphPreviewDock   = hasGraphPreviews() && effectiveGraphPreviewStyle() == AdvancedModeGraphPreviewStyle::BottomDock && !graphPreviews->previews.empty();
    const float  graphPreviewDockHeight = showGraphPreviewDock ? std::min(LookAndFeel::instance().flowgraph.graphPreviewDockHeight, contentSize.y) : 0.f;
    const ImVec2 canvasSize{contentSize.x, contentSize.y - graphPreviewDockHeight};

    const auto clicked = drawButtons(contentScreenTopLeft, canvasSize, availableButtons(), horizontalSplit ? ratio : 1.0f);
    if (clicked.closeWindow && closeRequestedCallback) {
        closeRequestedCallback();
        return;
    }
    handleButtonClicks(clicked);

    drawExportPortNamePopup();
    drawEdgeConflictPopup();

    // before the graph: hovering a preview in the dock highlights its block
    GraphPreviewDockResult graphPreviewDock;
    if (showGraphPreviewDock) {
        const float dockWidth = horizontalSplit ? contentSize.x * (1.f - ratio) : contentSize.x;
        graphPreviewDock      = drawGraphPreviewDock(contentScreenTopLeft + ImVec2{0.f, canvasSize.y}, ImVec2{dockWidth, graphPreviewDockHeight});
        ImGui::SetCursorScreenPos(contentScreenTopLeft);
    }

    // before the graph: hovering its options may request highlighting blocks
    drawUiControlPopups();

    const auto graphDrawResult = drawGraph(canvasSize, graphPreviewDock.hoveredTargetBlockUniqueName);
    if (graphDrawResult.dragConnectOverlay) {
        graphDrawResult.dragConnectOverlay->draw();
    }

    const std::optional<GraphPreviewDrawResult> graphPreviewDrawResult = graphPreviewDock.drawResult ? graphPreviewDock.drawResult : graphDrawResult.inlineGraphPreviewDrawResult;
    if (graphPreviewDrawResult && hasGraphPreviews()) {
        handleGraphPreviewDrawResult(*graphPreviewDrawResult);
    }

    handleCanvasMouseClicks(graphPreviewDrawResult);

    drawBackgroundContextMenu();
    drawBlockContextMenu();
    drawGraphPreviewContextMenu();

    forwardPendingGroupBlocksRequest();

    requestBlockControlsPanelInSplitPane(contentScreenTopLeft, contentSize, horizontalSplit, ratio);
}

void FlowgraphEditor::drawPortExportToggleSubmenu(const char* submenuLabel, const char* submenuIcon, const std::vector<UiGraphPort>& ports, const char* portDirection) {
    const UiGraphBlock* exportTarget = exportPortTargetBlock();
    if (exportTarget == nullptr || ports.empty()) {
        return; // nowhere to export to, e.g. in the root graph
    }
    if (auto submenu = ChoiceSubmenu(submenuLabel, ChoiceMenuItemLook{.icon = submenuIcon}, ChoiceMenuFlags::SupportsRadialMenu)) {
        for (const UiGraphPort& port : ports) {
            bool isExported = port.isExportedTo(exportTarget);
            if (!beginChoiceMenuToggle(port.portName.c_str(), &isExported, {.color = dataTypeColor(port.portType)})) {
                continue;
            }
            drawDataTypeChoiceMenuIcon(port.portType);
            if (endChoiceMenuToggle()) {
                requestPortExportChange(port, portDirection, isExported);
            }
        }
    }
}

void FlowgraphEditor::requestPortExportChange(const UiGraphPort& port, const char* portDirection, bool exported) {
    if (exported) {
        ExportPortMessageData exportMessage{
            .uniqueBlockName = _selectedBlockUniqueName,
            .portDirection   = portDirection,
            .portName        = port.portName,
            .exportedName    = "", // -Wmissing-designated-field-initializers
            .exportFlag      = true,
        };
        exportPortTextField = getDefaultExportedName(&port);

        if (internalEdgeForInputPort(exportMessage)) {
            // defer to a confirmation popup, an exported input port cannot also have an internal edge
            _popupEdgeConflict    = EdgeConflict::InputHasInternalConnection;
            exportConflictRequest = std::move(exportMessage);
        } else {
            exportPortRequest = std::move(exportMessage);
        }
        return;
    }

    ExportPortMessageData unexportMessage{
        .uniqueBlockName = _selectedBlockUniqueName,
        .portDirection   = portDirection,
        .portName        = port.portName,
        .exportedName    = "", // -Wmissing-designated-field-initializers
        .exportFlag      = false,
    };

    if (const auto exportedName = port.getExportedName(exportPortTargetBlock()); exportedName && hasExternalEdgesForExportedPort(*exportedName)) {
        // defer to a confirmation popup, external edges would be disconnected
        _popupEdgeConflict  = EdgeConflict::UnexportingPortHasExternalConnection;
        unexportPortRequest = UnexportPortRequest{.message = std::move(unexportMessage), .exportedName = *exportedName};
    } else {
        requestExportPort(unexportMessage);
    }
}

UiGraphBlock* FlowgraphEditor::findSelectedBlock() { return _graphModel->recursiveFindBlockByUniqueName(_selectedBlockUniqueName).block; }

void FlowgraphEditor::drawChangeBlockTypeSubmenu(const UiGraphBlock& block) {
    const auto typeParams = _graphModel->availableParametrizationsFor(block.blockTypeName);
    if (!typeParams.availableParametrizations || typeParams.availableParametrizations->size() <= 1) {
        return;
    }
    const auto            choiceCount  = static_cast<std::size_t>(std::ranges::count_if(*typeParams.availableParametrizations, [&typeParams](const auto& parametrization) { return parametrization != typeParams.parametrization; }));
    const ChoiceMenuFlags submenuFlags = choiceCount > LookAndFeel::instance().radialSubmenuMaxChoiceCount ? ChoiceMenuFlags::WantsExclusiveFocus : ChoiceMenuFlags::SupportsRadialMenu;
    auto                  typeMenu     = ChoiceSubmenu("Change type to...", ChoiceMenuItemLook{.icon = "\u{f0ec}"}, submenuFlags);
    if (!typeMenu) {
        return;
    }
    for (const auto& availableParametrization : *typeParams.availableParametrizations) {
        if (availableParametrization == typeParams.parametrization || !drawParametrizationChoice(availableParametrization)) {
            continue;
        }
        if (auto owner = ownersFor(block)) {
            _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kReplaceBlock, {{"uniqueName", block.blockUniqueName}, {"type", typeParams.baseType + availableParametrization}, {"properties", gr::property_map{{"name", block.blockName}}}}));
        }
    }
}

void FlowgraphEditor::drawBlockContextMenu() {
    constexpr const char* kPopupId      = "block_ctx_menu";
    UiGraphBlock* const   selectedBlock = findSelectedBlock();
    if (selectedBlock == nullptr && ImGui::IsPopupOpen(kPopupId)) {
        closePopup(kPopupId); // the block was deleted while the menu was open
    }
    auto blockMenu = ChoiceMenu(kPopupId, ChoiceMenuFlags::WantsExclusiveFocus | ChoiceMenuFlags::SupportsRadialMenu);
    if (!blockMenu || selectedBlock == nullptr) {
        return;
    }

    const bool isFilter = _filterBlock == selectedBlock;
    if (choiceMenuAction(isFilter ? "Remove filter" : "Filter", {.icon = isFilter ? kRemoveFilterIcon : kFilterIcon})) {
        _filterBlock = isFilter ? nullptr : selectedBlock;
    }
    if (choiceMenuAction("Delete this block", {.icon = "\u{f1f8}", .color = LookAndFeel::instance().palette().errorColor})) {
        requestBlockDeletion(selectedBlock->blockUniqueName);
    }

    if ((selectedBlock->isGraph() || selectedBlock->isScheduler()) && choiceMenuAction("Edit block graph...", {.icon = "\u{f044}"})) {
        requestGraphEdit(selectedBlock);
    }

    auto groupNames = selectedBlockUniqueNames();
    if (std::ranges::find(groupNames, selectedBlock->blockUniqueName) == groupNames.end()) {
        groupNames.push_back(selectedBlock->blockUniqueName);
    }

    if ((selectedBlock->isGraph() || selectedBlock->isScheduler()) && choiceMenuAction("Ungroup blocks", {.icon = "\u{f248}"})) {
        requestBlocksUngrouping(selectedBlock->blockUniqueName);
    }

    drawGroupingChoices(std::move(groupNames));

    drawChangeBlockTypeSubmenu(*selectedBlock);

    if (_editorLevel > 0) {
        drawPortExportToggleSubmenu("Exported input ports...", "\u{f2f6}", selectedBlock->_inputPorts, "input");
        drawPortExportToggleSubmenu("Exported output ports...", "\u{f2f5}", selectedBlock->_outputPorts, "output");
    }
}

void FlowgraphEditor::sortNodes(UiGraphBlock* rootBlock) const {
    const std::vector<UiGraphBlock*> blocks = nodeBlocks(*rootBlock);

    std::vector<flowgraph_layout::Size> nodeSizes;
    nodeSizes.reserve(blocks.size());
    struct PortLocation {
        std::size_t nodeIndex;
        float       y;
    };
    std::unordered_map<const UiGraphPort*, PortLocation> portLocations;
    for (std::size_t i = 0UZ; i < blocks.size(); ++i) {
        auto&      block     = *blocks[i];
        const auto blockId   = ax::NodeEditor::NodeId(&block);
        const auto blockSize = ax::NodeEditor::GetNodeSize(blockId);
        nodeSizes.push_back({.width = components::uiControlConnectionLabelsWidth(*_graphModel, block) + std::max(blockSize.x, 80.f), .height = std::max(blockSize.y, 40.f)});
        const auto addPortLocations = [&](const auto& ports) {
            const auto orderedPorts = displayedPorts(block, ports);
            for (std::size_t port = 0UZ; port < orderedPorts.size(); ++port) {
                portLocations.emplace(orderedPorts[port], PortLocation{i, pinLocalPositionY(port, orderedPorts.size(), blockSize.y, 0.f)});
            }
        };
        addPortLocations(block.inputPorts());
        addPortLocations(block.outputPorts());
    }

    std::vector<flowgraph_layout::Edge> layoutEdges;
    layoutEdges.reserve(rootBlock->childEdges.size());
    for (const auto& edge : rootBlock->childEdges) {
        const auto source = portLocations.find(edge.edgeSourcePort);
        const auto target = portLocations.find(edge.edgeDestinationPort);
        if (source == portLocations.end() || target == portLocations.end()) {
            continue;
        }

        layoutEdges.push_back({
            .source      = source->second.nodeIndex,
            .target      = target->second.nodeIndex,
            .sourcePortY = source->second.y,
            .targetPortY = target->second.y,
        });
    }

    const auto positions = flowgraph_layout::compute(nodeSizes, layoutEdges, LookAndFeel::instance().flowgraph.layoutOptions);

    for (std::size_t i = 0UZ; i < blocks.size(); ++i) {
        ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(blocks[i]), ImVec2(positions[i].x + components::uiControlConnectionLabelsWidth(*_graphModel, *blocks[i]), positions[i].y));
    }
}

void FlowgraphEditor::fitIntoView(const UiGraphBlock& rootBlock, float reservedBottomPixels) const {
    const std::vector<UiGraphBlock*> blocks        = nodeBlocks(rootBlock);
    const std::vector<UiGraphBlock*> controlBlocks = showUiControlBlocks ? uiControlBlocks(*_graphModel) : std::vector<UiGraphBlock*>{};
    if (blocks.empty() && controlBlocks.empty()) {
        return;
    }
    ImRect     bounds(ImVec2(std::numeric_limits<float>::max(), std::numeric_limits<float>::max()), ImVec2(std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()));
    const auto addNode = [this, &bounds](const UiGraphBlock* block, float margin) {
        const auto blockId  = ax::NodeEditor::NodeId(block);
        const auto position = ax::NodeEditor::GetNodePosition(blockId);
        bounds.Add(ImRect(position - ImVec2{margin + components::uiControlConnectionLabelsWidth(*_graphModel, *block), margin}, position + ax::NodeEditor::GetNodeSize(blockId) + ImVec2{margin, margin + components::uiControlTargetListHeight(*block)}));
    };
    std::ranges::for_each(blocks, [&addNode](const UiGraphBlock* block) { addNode(block, 0.f); });
    std::ranges::for_each(controlBlocks, [&addNode](const UiGraphBlock* block) { addNode(block, LookAndFeel::instance().flowgraph.uiControlRegionGap); });

    const ImVec2 viewSize      = ax::NodeEditor::GetScreenSize();
    const float  usableHeight  = std::max(1.f, viewSize.y - reservedBottomPixels);
    const float  contentMargin = std::max(bounds.GetWidth(), bounds.GetHeight()) * kNavigationZoomMargin * 0.5f;
    const float  zoom          = std::min({1.f, viewSize.x / (bounds.GetWidth() + 2.f * contentMargin), usableHeight / (bounds.GetHeight() + 2.f * contentMargin)});

    const ImVec2 visibleSize = viewSize / zoom;
    const float  visibleTop  = bounds.GetCenter().y - 0.5f * usableHeight / zoom;
    const ImRect visible(ImVec2(bounds.GetCenter().x - 0.5f * visibleSize.x, visibleTop), ImVec2(bounds.GetCenter().x + 0.5f * visibleSize.x, visibleTop + visibleSize.y));
    navigateWithoutMargin(visible, visibleSize);
}

void FlowgraphEditor::focusOnBlockWithDefaultZoomLevel(const UiGraphBlock& block) const {
    const auto   blockId  = ax::NodeEditor::NodeId(std::addressof(block));
    const ImVec2 position = ax::NodeEditor::GetNodePosition(blockId);
    const ImVec2 size     = ax::NodeEditor::GetNodeSize(blockId);

    const ImVec2 viewSize = ax::NodeEditor::GetScreenSize();
    const ImVec2 centre   = position + size * 0.5f;
    navigateWithoutMargin(ImRect(centre - viewSize * 0.5f, centre + viewSize * 0.5f), viewSize);
}

void FlowgraphEditor::requestBlockDeletion(const std::string& blockName) {
    const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(blockName).block;
    if (auto owner = block ? ownersFor(*block) : std::nullopt) {
        _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kRemoveBlock, {{"uniqueName", blockName}}));
    }
}

void FlowgraphEditor::requestBlocksGrouping(std::string graphType, const std::vector<std::string>& uniqueNames) {
    if (auto owner = ownersForRoot()) {
        gr::Tensor<gr::pmt::Value> names(gr::extents_from, {uniqueNames.size()});
        for (std::size_t i = 0; i < uniqueNames.size(); ++i) {
            names[i] = uniqueNames[i];
        }

        _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kGroupBlocks, {{"type", std::move(graphType)}, {"uniqueNames", std::move(names)}}));
    }
}

void FlowgraphEditor::requestBlocksUngrouping(const std::string& uniqueName) {
    const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block;
    if (auto owner = block ? ownersFor(*block) : std::nullopt) {
        _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kUngroupBlocks, {{"uniqueName", uniqueName}}));
    }
}

void FlowgraphEditor::dropReferencesToDeletedBlocks() {
    if (_seenBlockDestructionCount == _graphModel->blockDestructionCount) {
        return;
    }
    _seenBlockDestructionCount = _graphModel->blockDestructionCount;

    // any destroyed block clears the selection: a NodeId cannot tell whether its block was freed
    makeCurrent();
    ax::NodeEditor::ClearSelection();

    const auto isLiveChild = [this](const UiGraphBlock* block) { //
        if (auto* rootBlock = this->rootBlock()) {
            return std::ranges::contains(rootBlock->childBlocks, block, [](const auto& child) { return child.get(); });
        }
        return false;
    };
    if (_filterBlock != nullptr && !isLiveChild(_filterBlock)) {
        _filterBlock = nullptr;
    }
}

std::vector<std::string> FlowgraphEditor::selectedBlockUniqueNames() {
    makeCurrent();
    dropReferencesToDeletedBlocks();
    std::vector<ax::NodeEditor::NodeId> selectedNodes(static_cast<std::size_t>(ax::NodeEditor::GetSelectedObjectCount()));
    const auto                          nodeCount = ax::NodeEditor::GetSelectedNodes(selectedNodes.data(), static_cast<int>(selectedNodes.size()));

    std::vector<std::string> result;
    result.reserve(static_cast<std::size_t>(nodeCount));
    for (const auto& nodeId : selectedNodes | std::views::take(nodeCount)) {
        if (const auto* block = nodeId.AsPointer<UiGraphBlock>()) {
            result.push_back(block->blockUniqueName);
        }
    }
    return result;
}

void FlowgraphEditor::drawGroupingChoices(std::vector<std::string> uniqueNames) {
    // ui control blocks are special and can only exist in the root graph
    std::erase_if(uniqueNames, [this](const std::string& uniqueName) {
        const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block;
        return block && block->isUiControl();
    });
    const bool    singular = uniqueNames.size() == 1;
    imw::Disabled noSelection(uniqueNames.empty());
    if (choiceMenuAction(singular ? "Group block" : "Group blocks", {.icon = "\u{f247}"})) {
        requestBlocksGrouping("gr::Graph", uniqueNames);
    }
    if (choiceMenuAction(singular ? "Group block and pick graph type..." : "Group blocks and pick graph type...", {.icon = "\u{f5fd}"})) {
        _pendingGroupBlocksRequest = std::move(uniqueNames);
    }
}

void FlowgraphEditor::requestExportPort(const ExportPortMessageData& request) {
    graphModel()->send(gr::message::Command::Set, _exportPortTargetBlockUniqueName, gr::graph::property::kSubgraphExportPort, //
        {{"uniqueBlockName", request.uniqueBlockName}, {"portDirection", request.portDirection}, {"portName", request.portName}, {"exportedName", request.exportedName}, {"exportFlag", request.exportFlag}});
}

std::vector<const UiGraphEdge*> FlowgraphEditor::externalEdgesForExportedPort(const std::string& exportedName) const {
    const auto* exportTarget = exportPortTargetBlock();
    const auto* parentGraph  = exportTarget ? exportTarget->parentBlock : nullptr;
    if (!parentGraph) {
        return {};
    }

    const auto isExternalEdge = [exportTarget, &exportedName](const UiGraphEdge& edge) {
        const auto matches = [&](const UiGraphPort* port) { return port && port->ownerBlock == exportTarget && port->portName == exportedName; };
        return matches(edge.edgeSourcePort) || matches(edge.edgeDestinationPort);
    };
    return parentGraph->childEdges | std::views::filter(isExternalEdge) | std::views::transform([](const UiGraphEdge& edge) { return &edge; }) | std::ranges::to<std::vector>();
}

const UiGraphEdge* FlowgraphEditor::internalEdgeForInputPort(const ExportPortMessageData& request) const {
    if (request.portDirection != "input") {
        return nullptr;
    }
    const auto* root = rootBlock();
    if (!root) {
        return nullptr;
    }

    const auto it = std::ranges::find_if(root->childEdges, [&request](const UiGraphEdge& edge) {
        return edge.edgeDestinationPort && edge.edgeDestinationPort->ownerBlock &&                 //
               edge.edgeDestinationPort->ownerBlock->blockUniqueName == request.uniqueBlockName && //
               edge.edgeDestinationPort->portName == request.portName;
    });
    return it != root->childEdges.end() ? std::addressof(*it) : nullptr;
}

void FlowgraphEditor::requestEdgeRemoval(const UiGraphEdge& edge) {
    auto* sourceBlock = edge.getBlock(UiGraphPort::Role::Source);
    if (!sourceBlock || !sourceBlock->parentBlock) {
        return;
    }

    components::Notification::error("Edge removal behavior is currently unimplemented");
}

void FlowgraphEditor::exportAllUnusedPorts() {
    if (_editorLevel == 0) {
        return;
    }
    auto* rootBlock = this->rootBlock();
    if (!rootBlock) {
        return;
    }

    const auto& edges        = rootBlock->childEdges;
    const auto* exportTarget = exportPortTargetBlock();

    for (const auto& block : rootBlock->childBlocks) {
        if (block->isHidden()) {
            continue;
        }
        auto exportUnconnected = [this, exportTarget, &block, &edges](const std::vector<UiGraphPort>& ports, const std::string& direction) {
            for (const auto& port : ports) {
                if (isPortConnected(port, edges)) {
                    continue;
                }
                if (port.isExportedTo(exportTarget)) {
                    continue;
                }
                requestExportPort(ExportPortMessageData{
                    .uniqueBlockName = block->blockUniqueName,
                    .portDirection   = direction,
                    .portName        = port.portName,
                    .exportedName    = getDefaultExportedName(&port),
                    .exportFlag      = true,
                });
            }
        };

        exportUnconnected(block->_inputPorts, "input");
        exportUnconnected(block->_outputPorts, "output");
    }
}

namespace {
void sendEmplaceBlockMessage(UiGraphModel& graphModel, const FlowgraphEditor::SchedulerGraphPair& owner, std::string type) { //
    graphModel.sendMessage(toScheduler(owner, gr::scheduler::property::kEmplaceBlock, {{"type", type}, {"properties", gr::property_map{{"name", graphModel.nameRegistry.ensureNameIsUnique(type)}}}}));
}
} // namespace

FlowgraphPage::~FlowgraphPage() = default;

void FlowgraphPage::reset() {
    _editors.clear();
    _graphPreviews.previews.clear();
}

void FlowgraphPage::updateGraphPreviews(std::chrono::steady_clock::time_point now) {
    if (_graphModel == nullptr || _dashboard == nullptr) {
        return;
    }
    if (!areGraphPreviewsEnabled() || now - _graphPreviewsLastShown > LookAndFeel::instance().flowgraph.graphPreviewRemovalDelay) {
        _graphPreviews.previews.clear();
    }
    _graphPreviews.update(*_graphModel, *_dashboard->pluginLoader);
}

void FlowgraphPage::pushEditor(std::string name, UiGraphModel& graphModel, UiGraphBlock* rootBlock) {
    assert(rootBlock && "An editor needs to have a root block defined");
    assert(!rootBlock->blockUniqueName.empty() && !rootBlock->blockCategory.empty() && "An editor needs to have a root block defined and initialized");

    auto& editor = _editors.emplace_back(name, graphModel, rootBlock, _editors.size());

    editor.updateStyle();
    editor.requestBlockControlsPanel = requestBlockControlsPanel;
    editor.showEditorControls        = showEditorControls;
    editor.showUiControlBlocks       = showUiControlBlocks;

    editor.requestGraphEdit = [&](UiGraphBlock* block) { pushEditor(block->blockUniqueName, graphModel, block); };

    editor.drawUiControlWidget = [this](const UiGraphBlock& control, float maxWidth) { drawUiControlWidget(control, maxWidth); };

    editor.graphPreviews = std::addressof(_graphPreviews);

    // owned by the editor: the reference stays valid
    editor.openNewBlockSelectorCallback = [this, &editor](UiGraphModel* /*_graphModel*/) {
        if (auto owner = editor.ownersForRoot()) {
            _newBlockSelector.data = editor.graphModel()->knownBlockTypes;
            _newBlockSelector.open([graphModel = editor.graphModel(), owner = std::move(*owner)](std::string type) { sendEmplaceBlockMessage(*graphModel, owner, std::move(type)); });
        }
    };

    // owned by the editor: the reference stays valid
    editor.openNewSubGraphSelectorCallback = [this, &editor](UiGraphModel* /*_graphModel*/) {
        if (auto owner = editor.ownersForRoot()) {
            _newBlockSelector.data = editor.graphModel()->knownSchedulerTypes;
            _newBlockSelector.open([graphModel = editor.graphModel(), owner = std::move(*owner)](std::string type) { sendEmplaceBlockMessage(*graphModel, owner, std::move(type)); });
        }
    };

    // owned by the editor: the reference stays valid
    editor.openGroupBlocksSelectorCallback = [this, &editor](std::vector<std::string> uniqueNames) {
        _newBlockSelector.data = editor.graphModel()->knownSchedulerTypes;
        _newBlockSelector.open([&editor, uniqueNames = std::move(uniqueNames)](std::string graphType) { //
            editor.requestBlocksGrouping(std::move(graphType), uniqueNames);
        });
    };

    // remote signals only in the root graph
    if (_dashboard && _editors.size() == 1) {
        editor.openAddRemoteSignalCallback = [this](UiGraphModel* editorGraphModel) {
            if (!editorGraphModel) {
                return;
            }
            try {
                if (!_remoteSignalSelector) {
                    _remoteSignalSelector = std::make_unique<SignalSelector>(*editorGraphModel);
                }
                _remoteSignalSelector->open();
            } catch (const std::exception& error) {
                components::Notification::error(std::format("Failed to open signal selector: {}", error.what()));
            }
        };
    }

    if (_editors.size() > 1) {
        editor.closeRequestedCallback = [this] { popEditor(); };
    }
}

void FlowgraphPage::popEditor() {
    _editors.pop_back();
    if (_editors.size() > 0) {
        currentEditor().graphModel()->requestFullUpdate();
    }
}

void FlowgraphPage::updateStyle() {
    for (auto& editor : _editors) {
        editor.updateStyle();
    }
}

void FlowgraphPage::drawLocalNodeEditor() {
    if (!_editors.empty()) {
        _currentTabIsFlowGraph = true;
        drawNodeEditorTab();
    } else if (_graphModel && !_graphModel->rootBlock.blockUniqueName.empty()) {
        pushEditor("rootBlock node editor", *_graphModel, std::addressof(_graphModel->rootBlock));
    }
}

void FlowgraphPage::drawUiControlWidget(const UiGraphBlock& control, float maxWidth) {
    if (!_dashboard) {
        return;
    }
    if (const auto block = findDrawableBlock(_dashboard->session, gr::UICategory::Toolbar, control.blockUniqueName)) {
        imw::Group widget; // sandboxes whatever the block does, e.g. a different behaviour when it ends with SameLine()
        auto       fullConfig = DrawableBlockConfig{.maxWidth = maxWidth, .drawingContext = DrawableBlockConfig::DrawingContext::FlowgraphView};
        if (control.ownerGraph) {
            control.ownerGraph->aggregateAndApplyControlledProperties(fullConfig, control);
        }
        std::ignore = block->draw(fullConfig.toMap().value_or(gr::property_map{}));
    }
}

void FlowgraphPage::drawNodeEditorTab() {
    auto contentSize    = ImGui::GetContentRegionAvail();
    auto contentTopLeft = ImGui::GetCursorPos();

    std::size_t level = 0UZ;
    for (auto& editor : _editors) {
        if (level != 0) {
            const float levelPadding = LookAndFeel::instance().flowgraph.nestedEditorInset;
            contentTopLeft += ImVec2(levelPadding, levelPadding);
            contentSize -= ImVec2(2 * levelPadding, 2 * levelPadding);
        }

        if (&editor == &_editors.back()) {
            editor.draw(contentTopLeft, contentSize);

            if (_remoteSignalSelector) {
                for (const auto& selectedRemoteSignal : _remoteSignalSelector->drawAndReturnSelected()) {
                    _dashboard->addRemoteSignal(selectedRemoteSignal);
                }
            }

            _newBlockSelector.draw();
        }
        level++;
    }
}

void FlowgraphPage::drawLocalYamlTab() {
    if (textButton("Reset") || _currentTabIsFlowGraph) {
        _currentTabIsFlowGraph = false;

        if (!_editors.empty()) {
            if (auto owner = _editors.front().ownersForRoot()) {
                _graphModel->send(gr::message::Command::Get, owner->scheduler, gr::scheduler::property::kGraphGRC);
            }
        }
    }

    ImGui::SameLine();
    if (textButton("Apply")) {
        if (requestApplyGraph) {
            requestApplyGraph(_graphModel->localFlowgraphGrc);
        } else if (auto owner = _editors.front().ownersForRoot()) {
            _graphModel->send(gr::message::Command::Set, owner->scheduler, gr::scheduler::property::kGraphGRC, {{"value", _graphModel->localFlowgraphGrc}});
        }
    }

    ImGui::SameLine();
    if (textButton("Copy")) {
        ImGui::SetClipboardText(_graphModel->localFlowgraphGrc.c_str());
    }
    ImGui::SameLine();
    if (textButton("Paste")) {
        clipboard::requestPaste();
    }
    if (std::optional<std::string> pasted = clipboard::takePasted()) {
        _graphModel->localFlowgraphGrc = std::move(*pasted);
    }

    ImGui::InputTextMultiline("##grc", &_graphModel->localFlowgraphGrc, ImGui::GetContentRegionAvail());
}

void FlowgraphPage::drawLcarsTabbedFrameAndSelectedTab() {
    const std::array tabs{
        lcars::Tab{.id = "##localTab", .label = "LOCAL", .selected = _lcarsSelectedTab == Tab::Local},
        lcars::Tab{.id = "##localYamlTab", .label = "LOCAL - YAML", .selected = _lcarsSelectedTab == Tab::LocalYaml},
    };
    const ImRect                   outer{ImGui::GetCursorScreenPos(), ImGui::GetCursorScreenPos() + ImGui::GetContentRegionAvail()};
    const lcars::TabbedFrameResult frame = lcars::drawTabbedFrame(ImGui::GetWindowDrawList(), outer, tabs, LookAndFeel::instance().lcars.flowgraphPage, ImGui::GetColorU32(ImGuiCol_WindowBg));
    if (frame.clickedTab) {
        _lcarsSelectedTab = *frame.clickedTab == 0UZ ? Tab::Local : Tab::LocalYaml;
    }
    ImGui::SetCursorScreenPos(frame.inside.Min);
    imw::Child contents("##lcarsTabContents", ImMax(frame.inside.GetSize(), ImVec2{1.f, 1.f}), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (_lcarsSelectedTab == Tab::Local) {
        drawLocalNodeEditor();
    } else {
        drawLocalYamlTab();
    }
}

void FlowgraphPage::draw() noexcept {
    if (_graphModel == nullptr) {
        return;
    }
    _graphPreviewsLastShown = std::chrono::steady_clock::now();
    updateGraphPreviews(_graphPreviewsLastShown);

    if (!showEditorControls) {
        drawLocalNodeEditor();
        return;
    }

    if (LookAndFeel::instance().isLcars()) {
        drawLcarsTabbedFrameAndSelectedTab();
        return;
    }

    imw::TabBar tabBar("maintabbar", 0);

    if (auto item = imw::TabItem("Local", nullptr, 0)) {
        drawLocalNodeEditor();
    }

    if (auto item = imw::TabItem("Local - YAML", nullptr, 0)) {
        drawLocalYamlTab();
    }
}

} // namespace gr::od
