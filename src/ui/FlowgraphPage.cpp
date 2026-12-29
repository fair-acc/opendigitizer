#include "FlowgraphPage.hpp"
#include "FlowgraphLayout.hpp"
#include "LinkRouting.hpp"
#include "common/ProcessorGlyphs.hpp"

#include <algorithm>
#include <array>
#include <exception>

#include <crude_json.h>
#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <span>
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

#include "common/FramePacer.hpp"
#include "common/TouchHandler.hpp"
#include "components/ChoiceMenu.hpp"
#include "components/ComputeDomainTag.hpp"
#include "components/DataTypeStyle.hpp"
#include "components/Dialog.hpp"
#include "components/LegibleText.hpp"
#include "components/OverlayButton.hpp"
#include "components/Splitter.hpp"
#include "components/StyledWidgets.hpp"
#include "components/ThemeLayout.hpp"
#include "components/YesNoPopup.hpp"

#include <gnuradio-4.0/meta/utils.hpp>

#include <cmath>

using namespace gr::od;

using namespace std::string_literals;

namespace {
// a UI control fed by a connection, such as a display, is laid out with the flow instead of in the UI-control region
[[nodiscard]] bool isFedUiControl(const UiGraphBlock& block, const UiGraphBlock& root) {
    return block.isUiControl() && std::ranges::any_of(root.childEdges, [&block](const UiGraphEdge& edge) { return edge.edgeDestinationPort != nullptr && edge.edgeDestinationPort->ownerBlock == std::addressof(block); });
}

[[nodiscard]] std::vector<UiGraphBlock*> nodeBlocks(const UiGraphBlock& root, bool withFedUiControls) {
    return root.childBlocks | std::views::filter([&root, withFedUiControls](const auto& child) { return !child->isChart() && !child->isHidden() && (!child->isUiControl() || (withFedUiControls && isFedUiControl(*child, root))); }) | std::views::transform([](const auto& child) { return child.get(); }) | std::ranges::to<std::vector>();
}

[[nodiscard]] std::size_t layoutStructureOf(std::span<UiGraphBlock* const> blocks, const UiGraphBlock& root) {
    // a sum of item hashes: the same blocks and connections in another order give the same structure
    const auto hashOf = [](std::initializer_list<std::string_view> texts) {
        std::size_t hash = 0UZ;
        for (const auto text : texts) {
            hash ^= std::hash<std::string_view>{}(text) + 0x9e3779b9UZ + (hash << 6UZ) + (hash >> 2UZ);
        }
        return hash;
    };
    std::size_t structure = 0UZ;
    for (const UiGraphBlock* block : blocks) {
        structure += hashOf({block->blockUniqueName});
    }
    const auto shown = [blocks](const UiGraphPort* port) { return port != nullptr && std::ranges::contains(blocks, port->ownerBlock); };
    for (const UiGraphEdge& edge : root.childEdges) {
        if (shown(edge.edgeSourcePort) && shown(edge.edgeDestinationPort)) {
            structure += hashOf({edge.edgeSourcePort->ownerBlock->blockUniqueName, edge.edgeSourcePort->portName, edge.edgeDestinationPort->ownerBlock->blockUniqueName, edge.edgeDestinationPort->portName});
        }
    }
    return structure;
}

// UI control blocks only exist in the root graph
[[nodiscard]] std::vector<UiGraphBlock*> uiControlBlocks(UiGraphModel& graphModel) {
    const UiGraphBlock& root = *graphModel.rootGraphBlock();
    return root.childBlocks | std::views::filter([&root](const auto& child) { return child->isUiControl() && !isFedUiControl(*child, root); }) | std::views::transform([](const auto& child) { return child.get(); }) | std::ranges::to<std::vector>();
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
constexpr const char* kSitemapIcon                 = "\u{f0e8}";
constexpr const char* kRearrangeBlocksIcon         = kSitemapIcon;

[[nodiscard]] const OwnOutline* ownOutlineOf(const UiGraphBlock& block) {
    if (block.iconOutlineSvg.empty() || block.isGraph() || block.isScheduler()) {
        return nullptr;
    }
    static std::map<std::string, std::optional<OwnOutline>, std::less<>> parsedOutlines;
    auto                                                                 parsed = parsedOutlines.find(block.iconOutlineSvg);
    if (parsed == parsedOutlines.end()) {
        parsed = parsedOutlines.emplace(block.iconOutlineSvg, parseOwnOutline(block.iconOutlineSvg)).first;
    }
    return parsed->second ? std::addressof(*parsed->second) : nullptr;
}

[[nodiscard]] bool hasShapedOutline(const UiGraphBlock& block) { return !block.isGraph() && !block.isScheduler() && (block.iconShape != gr::BlockShape::rectangle || ownOutlineOf(block) != nullptr); }

[[nodiscard]] bool isGlyphOnly(const UiGraphBlock& block) {
    if (block.isGraph() || block.isScheduler()) {
        return false;
    }
    return !showsName(block.iconShape, ownOutlineOf(block) != nullptr) || (!block.iconGlyphSvg.empty() && !block.hasOwnSettings());
}

/// of a rectangle with no settings and one port per side, from the node padding of rectangles
[[nodiscard]] float smallestRectangleHeight(const ImVec4& rectanglePadding) {
    const auto& flowgraph   = LookAndFeel::instance().flowgraph;
    const float headerRow   = std::max(flowgraph.glyphSideEms * ImGui::GetFontSize(), flowgraph.minimumBlockSize.y);
    const float portSpacing = 2.f * (flowgraph.pinHeight + flowgraph.minimumPinGap);
    return std::max(rectanglePadding.y + headerRow + rectanglePadding.w, portSpacing);
}

[[nodiscard]] ImVec2 glyphOnlyNodeSize(const UiGraphBlock& block, std::size_t nInputs, std::size_t nOutputs, float maxHeight) {
    const auto& flowgraph = LookAndFeel::instance().flowgraph;
    const float glyphSide = flowgraph.glyphSideEms * ImGui::GetFontSize();
    if (const OwnOutline* own = ownOutlineOf(block)) {
        return ownOutlineSize(*own, glyphSide, maxHeight);
    }
    return glyphOnlyOutlineSize(block.iconShape, nInputs, nOutputs, glyphSide, maxHeight, flowgraph.pinHeight + flowgraph.minimumPinGap);
}

/// nullopt: a rectangle drawn left to right, whose ports keep the pitch of the pin area
[[nodiscard]] std::optional<PortAnchors> portAnchorsOfBlock(const UiGraphBlock& block, ImVec2 nodeSize, std::size_t nInputs, std::size_t nOutputs, flowgraph_layout::Orientation orientation = flowgraph_layout::Orientation::leftToRight) {
    using enum flowgraph_layout::Orientation;
    const auto along = [nodeSize](std::size_t n, float y, float directionY) { return std::views::iota(0UZ, n) | std::views::transform([=](std::size_t i) { return PortAnchor{ImVec2{nodeSize.x * (static_cast<float>(i) + .5f) / static_cast<float>(n), y}, ImVec2{0.f, directionY}}; }) | std::ranges::to<std::vector>(); };
    if (orientation == topToBottom) {
        return PortAnchors{.inputs = along(nInputs, 0.f, -1.f), .outputs = along(nOutputs, nodeSize.y, 1.f)};
    }
    if (!hasShapedOutline(block)) {
        return std::nullopt;
    }
    const OwnOutline* own     = ownOutlineOf(block);
    PortAnchors       anchors = own ? portAnchorsOfOutline(*own, nodeSize, nInputs, nOutputs) : portAnchorsOfOutline(block.iconShape, nodeSize, nInputs, nOutputs);
    if (orientation == upward || orientation == upwardMirrored) {
        anchors.outputs = along(nOutputs, 0.f, -1.f);
        return orientation == upward ? anchors : PortAnchors{.inputs = mirroredAnchors({.inputs = std::move(anchors.inputs), .outputs = {}}, nodeSize.x).inputs, .outputs = std::move(anchors.outputs)};
    }
    return orientation == rightToLeft ? mirroredAnchors(std::move(anchors), nodeSize.x) : anchors;
}

/// a delay drawn top to bottom in a filter ladder is a rectangle, its adders are round
[[nodiscard]] flowgraph_layout::Frame frameOfBlock(const UiGraphBlock& block) {
    if (!hasShapedOutline(block)) {
        return flowgraph_layout::Frame::rectangle;
    }
    if (ownOutlineOf(block) != nullptr) {
        return flowgraph_layout::Frame::fixed;
    }
    return block.iconShape == gr::BlockShape::rectangle ? flowgraph_layout::Frame::rectangle : (block.iconShape == gr::BlockShape::circle ? flowgraph_layout::Frame::round : flowgraph_layout::Frame::fixed);
}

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

// a sum or product: any input may be drawn at any of its ports
[[nodiscard]] bool hasInterchangeableInputs(const UiGraphBlock& block) {
    constexpr std::array<std::string_view, 4UZ> kTypePrefixes{"gr::blocks::math::Add<", "gr::blocks::math::AddPair<", "gr::blocks::math::Multiply<", "gr::blocks::math::MultiplyPair<"};
    return std::ranges::any_of(kTypePrefixes, [&block](std::string_view prefix) { return block.blockTypeName.starts_with(prefix); });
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

struct PinDrawInfo {
    ImVec2                topLeft;
    ImVec2                size;
    ImVec2                pivot; // where links attach
    std::optional<ImVec2> direction;
    ImFont*               font     = nullptr;
    float                 fontSize = 0;
};

/// `style` nullptr: drawn client side, which the node editor supports for rectangular port shapes
void addPin(ax::NodeEditor::PinId id, ax::NodeEditor::PinKind kind, const PinDrawInfo& info, const DataTypeStyle* style) {
    const bool input = kind == ax::NodeEditor::PinKind::Input;
    if (input) {
        ax::NodeEditor::PushStyleVar(ax::NodeEditor::StyleVar_PinArrowSize, LookAndFeel::instance().flowgraph.pinArrowSize);
        ax::NodeEditor::PushStyleVar(ax::NodeEditor::StyleVar_PinArrowWidth, LookAndFeel::instance().flowgraph.pinArrowWidth);
        ax::NodeEditor::PushStyleVar(ax::NodeEditor::StyleVar_SnapLinkToPinDir, 1);
    }
    if (info.direction) {
        ax::NodeEditor::PushStyleVar(input ? ax::NodeEditor::StyleVar_TargetDirection : ax::NodeEditor::StyleVar_SourceDirection, *info.direction);
    }

    ax::NodeEditor::BeginPin(id, kind);
    ax::NodeEditor::PinPivotRect(info.pivot, info.pivot);
    ax::NodeEditor::PinRect(info.topLeft, info.topLeft + info.size);
    if (style) {
        ax::NodeEditor::PinDrawCallbacks(&drawPinForNodeEditor, &drawHoveredPinForNodeEditor, const_cast<DataTypeStyle*>(style));
    }
    ax::NodeEditor::EndPin();

    ax::NodeEditor::PopStyleVar((input ? 3 : 0) + (info.direction ? 1 : 0));
};

std::string getDefaultExportedName(const UiGraphPort* port) { return std::format("{}.{}", port->ownerBlock ? port->ownerBlock->blockName : "UNKNOWN", port->portName); }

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

/// `anchor` absolute, nullopt: on the edge at `anchorX`, at the pitch of the pin area; `mirrored`: inputs on the right, outputs on the left
PinDrawInfo calculatePinDrawInfo(const std::optional<std::string>& displayName, std::size_t index, std::size_t numPins, float anchorX, float blockTopY, float blockHeight, bool isInput, std::optional<PortAnchor> anchor = std::nullopt, bool mirrored = false) {
    const auto&                 fg       = LookAndFeel::instance().flowgraph;
    const bool                  onLeft   = isInput != mirrored;
    const float                 outward  = onLeft ? -1.f : 1.f;
    const std::optional<ImVec2> sideways = mirrored ? std::optional{ImVec2{outward, 0.f}} : std::nullopt; // the node editor's default is the unmirrored side

    if (!displayName) {
        if (anchor) {
            const ImVec2 size{fg.pinWidth, fg.pinHeight};
            return {.topLeft = anchor->position - size / 2.f, .size = size, .pivot = anchor->position + anchor->direction * (fg.pinWidth / 2.f), .direction = anchor->direction};
        }
        const float y = blockTopY + pinLocalPositionY(index, numPins, blockHeight, fg.pinHeight);
        const float x = anchorX - fg.pinWidth / 2;
        return {.topLeft = {x, y}, .size = {fg.pinWidth, fg.pinHeight}, .pivot = {anchorX + outward * fg.pinWidth / 2.f, y + fg.pinHeight / 2.f}, .direction = sideways};
    }

    auto* font = LookAndFeel::instance().fontSmall();
    if (!font) {
        font = ImGui::GetFont();
    }
    const float fontSize = font->LegacySize;
    const auto  textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, displayName->c_str());
    const float tabW     = textSize.x + fg.exportedTabPaddingH * 2;
    const float tabH     = textSize.y + fg.exportedTabPaddingV * 2;
    const float edgeX    = anchor ? anchor->position.x : anchorX;
    const float tabY     = anchor ? anchor->position.y - tabH / 2.f : blockTopY + pinLocalPositionY(index, numPins, blockHeight, tabH);
    const float tabX     = onLeft ? (edgeX + fg.exportedTabOverlap - tabW) : (edgeX - fg.exportedTabOverlap);

    return {.topLeft = {tabX, tabY}, .size = {tabW, tabH}, .pivot = {onLeft ? tabX : tabX + tabW, tabY + tabH / 2.f}, .direction = sideways, .font = font, .fontSize = fontSize};
}

// NavigateTo widens the rect by half of this fraction of its larger dimension per side
constexpr float kNavigationZoomMargin = 0.1f;

void navigateWithoutMargin(const ImRect& visible, ImVec2 visibleSize, std::optional<float> durationSeconds = std::nullopt) {
    constexpr float kNodeEditorDefaultDuration = -1.f;
    const float     viewMargin                 = std::max(visibleSize.x, visibleSize.y) * kNavigationZoomMargin / (2.f * (1.f + kNavigationZoomMargin));
    auto*           editor                     = imw::node_editor::toEditorContextInternal(ax::NodeEditor::GetCurrentEditor());
    editor->NavigateTo(ImRect(visible.Min + ImVec2(viewMargin, viewMargin), visible.Max - ImVec2(viewMargin, viewMargin)), true, durationSeconds.value_or(kNodeEditorDefaultDuration));
}

constexpr const char* kPlusIcon          = "\u{f067}";
constexpr const char* kAddIcon           = kPlusIcon;
constexpr const char* kDoorOpenIcon      = "\u{f52b}";
constexpr const char* kCloseSubGraphIcon = kDoorOpenIcon;

[[nodiscard]] float controlsButtonSide() { return LookAndFeel::instance().mainWindowIconButtonSize(); }

[[nodiscard]] float calculateControlsBarHeight() { return controlsButtonSide() + 2.f * ImGui::GetStyle().WindowPadding.y; }

bool controlsButton(const char* glyph, const char* idAndTooltip, ImFont* font = nullptr) {
    const float side    = controlsButtonSide();
    const bool  pressed = glyphButtonNoFrame(std::format("{}###{}", glyph, idAndTooltip).c_str(), {side, side}, std::nullopt, font != nullptr ? font : LookAndFeel::instance().fontIconsSolidLarge);
    setItemTooltip("%s", idAndTooltip);
    return pressed;
}

} // namespace

FlowgraphEditor::Buttons FlowgraphEditor::drawButtons(const ImVec2& canvasScreenTopLeft, const ImVec2& canvasSize, Buttons buttons) {
    Buttons result;
    if (!(buttons.openAddToGraphPopup || buttons.exportAllUnusedPorts || buttons.closeWindow)) {
        return result; // an overlay window without items is an ImGui error
    }

    imw::PushCursorPosition _;

    const float padding = LookAndFeel::instance().flowgraph.controlsBarPadding;
    const float height  = calculateControlsBarHeight();

    {
        ImGui::SetNextWindowPos({canvasScreenTopLeft.x, canvasScreenTopLeft.y + canvasSize.y - height});
        ImGui::SetNextWindowSize({canvasSize.x, height});
        imw::Window overlay("Button Overlay", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);

        {
            // the buttons are drawn on top of the editor: blended over the canvas, without transparency, they stay legible
            const ImVec4    canvas = canvasBackgroundColor().value_or(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
            imw::StyleColor buttonStyle(ImGuiCol_Button, overlayTransparentOverOpaque(ImGui::GetStyleColorVec4(ImGuiCol_Button), canvas));
            imw::StyleColor buttonHoveredStyle(ImGuiCol_ButtonHovered, overlayTransparentOverOpaque(ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered), canvas));
            imw::StyleColor buttonActiveStyle(ImGuiCol_ButtonActive, overlayTransparentOverOpaque(ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive), canvas));

            ImGui::SetCursorPosX(padding);

            if (buttons.openAddToGraphPopup) {
                result.openAddToGraphPopup = controlsButton(kAddIcon, detail::kFlowgraphAddButtonName);
                ImGui::SameLine();
            }

            if (buttons.closeWindow) {
                result.closeWindow = controlsButton(kCloseSubGraphIcon, detail::kFlowgraphCloseSubGraphButtonName);
                ImGui::SameLine();
            }

            auto placeButtonRight = [padding, posFromRight = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - padding](bool shown, const char* glyph, const char* name, ImFont* font = nullptr) mutable {
                if (!shown) {
                    return false;
                }
                ImGui::SetCursorPosX(posFromRight - controlsButtonSide());
                posFromRight -= controlsButtonSide() + padding;
                const bool clicked = controlsButton(glyph, name, font);
                ImGui::SameLine();
                return clicked;
            };
            result.exportAllUnusedPorts = placeButtonRight(buttons.exportAllUnusedPorts, glyphs::kExportPorts, "Export all unused ports", LookAndFeel::instance().fontGlyphs);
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
        return {palette.flowgraph.tpu, glyphs::kTpuOutline, "TPU"};
    }
    if (kind == "fpga") {
        return {palette.flowgraph.gpu, glyphs::kFpgaOutline, "FPGA"};
    }
    return {palette.flowgraph.gpu, glyphs::kGpuOutline, "GPU"};
}

/// nullopt on the host, also after falling back to it
[[nodiscard]] std::optional<ImVec4> runningDeviceColour(const UiGraphBlock& block, const std::optional<components::ComputeDomainTag>& computeDomain) { //
    return computeDomain && !computeDomain->fellBack ? std::optional(deviceStyle(block).colour) : std::nullopt;
}

[[nodiscard]] ImVec4 withScaledAlpha(ImVec4 colour, float alpha) {
    colour.w *= alpha;
    return colour;
}

[[nodiscard]] ImRect canvasRectOfNode(ax::NodeEditor::NodeId nodeId) {
    const ImVec2 position = ax::NodeEditor::GetNodePosition(nodeId);
    return ImRect(position, position + ax::NodeEditor::GetNodeSize(nodeId));
}

void outlineNode(const UiGraphBlock& block, const ImVec4& colour, float thickness) {
    const auto   blockId = ax::NodeEditor::NodeId(std::addressof(block));
    const ImRect node    = canvasRectOfNode(blockId);
    ax::NodeEditor::GetNodeBackgroundDrawList(blockId)->AddRect(node.Min, node.Max, LookAndFeel::getColorU32ImGui(colour), LookAndFeel::instance().flowgraph.nodeRounding, ImDrawFlags_None, thickness);
}

void drawComputeDomainGlyph(const UiGraphBlock& block, const components::ComputeDomainTag& tag) {
    const auto&  lookAndFeel = LookAndFeel::instance();
    const auto&  palette     = lookAndFeel.palette();
    const auto&  flowgraph   = lookAndFeel.flowgraph;
    const auto   blockId     = ax::NodeEditor::NodeId(std::addressof(block));
    const float  size        = flowgraph.computeDomainGlyphSize;
    const ImVec2 nodeMax     = canvasRectOfNode(blockId).Max;
    const ImVec2 min         = ImVec2{nodeMax.x - flowgraph.nodeRounding - size, nodeMax.y - .5f * size};
    const ImVec2 max         = min + ImVec2{size, size};
    const auto   style       = deviceStyle(block);
    const ImU32  colour      = ImGui::ColorConvertFloat4ToU32(tag.fellBack ? palette.flowgraph.gpuError : style.colour);
    auto*        drawList    = ImGui::GetWindowDrawList();
    drawList->AddText(lookAndFeel.fontGlyphs, size, min, colour, style.glyph);
    if (tag.fellBack) {
        drawList->AddLine({min.x, max.y}, {max.x, min.y}, colour, flowgraph.computeDomainGlyphSlashWidth * size);
    }
    if (ImGui::IsMouseHoveringRect(min, max)) {
        setTooltip("%s", components::computeDomainTooltip(style.name, tag).c_str());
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
    const ImVec4      tagColor = runningDeviceColour(block, computeDomain).value_or(LookAndFeel::instance().palette().flowgraph.nodeBorder);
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
        if (auto tooltip = Tooltip{}) {
            ImGui::TextUnformatted("Release to export this pin...");
        }
        ax::NodeEditor::Resume();
    }

    auto          outlineAlpha       = static_cast<std::uint8_t>(LookAndFeel::getColorAlphaU8(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionOutline) * alphaPercentage);
    auto          outerAlpha         = static_cast<std::uint8_t>(LookAndFeel::getColorAlphaU8(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelection) * alphaPercentage);
    std::uint32_t outlineOpaqueColor = LookAndFeel::getColorU32Opaque(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionOutline);
    std::uint32_t outerOpaqueColor   = LookAndFeel::getColorU32Opaque(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelection);
    float         outlineThickness   = LookAndFeel::instance().flowgraph.boundingBoxExteriorSelectionOutlineThickness;
    {
        auto       animPercentage = std::clamp(_timeSpentHoveringBoundingBoxExterior, 0.f, LookAndFeel::instance().flowgraph.exportAreaHoverFadeSeconds) / LookAndFeel::instance().flowgraph.exportAreaHoverFadeSeconds;
        const auto lerpColor      = [animPercentage](std::uint32_t coloru32, std::uint32_t targetu32) { //
            return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(coloru32), ImGui::ColorConvertU32ToFloat4(targetu32), animPercentage));
        };
        const auto castLerp = [animPercentage]<typename T>(T color, T target) { //
            return static_cast<T>(std::lerp(static_cast<float>(color), static_cast<float>(target), animPercentage));
        };

        outlineOpaqueColor = lerpColor(outlineOpaqueColor, LookAndFeel::getColorU32Opaque(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionOutlineHovered));
        outerOpaqueColor   = lerpColor(outerOpaqueColor, LookAndFeel::getColorU32Opaque(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionHovered));
        outerAlpha         = castLerp(outerAlpha, LookAndFeel::getColorAlphaU8(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionHovered));
        outlineAlpha       = castLerp(outlineAlpha, LookAndFeel::getColorAlphaU8(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionOutlineHovered));
        outlineThickness   = castLerp(outlineThickness, LookAndFeel::instance().flowgraph.boundingBoxExteriorSelectionOutlineThicknessHovered);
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
    std::optional<components::PropertyConnectionIndicator> connectionPreview     //
) {
    const auto             blockId        = ax::NodeEditor::NodeId(std::addressof(block));
    const auto             isGroup        = block.isScheduler() || block.isGraph();
    const auto             computeDomain  = blockComputeDomain(block);
    const auto             deviceColour   = runningDeviceColour(block, computeDomain);
    const ImVec4           borderColor    = deviceColour.value_or(ax::NodeEditor::GetStyle().Colors[ax::NodeEditor::StyleColor_NodeBorder]);
    const bool             isShaped       = hasShapedOutline(block); // drawn after the node, which the node editor leaves unpainted
    const auto             borderWidthVar = imw::node_editor::StyleFloatVar(ax::NodeEditor::StyleVar_NodeBorderWidth, isGroup ? LookAndFeel::instance().flowgraph.subgraphBorderWidth : ax::NodeEditor::GetStyle().NodeBorderWidth);
    const auto             borderColorVar = imw::node_editor::StyleColor(ax::NodeEditor::StyleColor_NodeBorder, isShaped ? ImVec4{} : borderColor);
    const auto             backgroundVar  = imw::node_editor::StyleColor(ax::NodeEditor::StyleColor_NodeBg, isShaped ? ImVec4{} : ax::NodeEditor::GetStyle().Colors[ax::NodeEditor::StyleColor_NodeBg]);
    const bool             glyphOnly      = isGlyphOnly(block);
    const float            maxGlyphOnlyH  = smallestRectangleHeight(ax::NodeEditor::GetStyle().NodePadding);
    const ImVec4           pillEnds       = block.iconShape == gr::BlockShape::pill ? ImVec4{ImGui::GetFontSize(), 0.f, ImGui::GetFontSize(), 0.f} : ImVec4{}; // keeps the title inside the round ends
    const auto             paddingVar     = imw::node_editor::StyleVec4Var(ax::NodeEditor::StyleVar_NodePadding, glyphOnly ? ImVec4{} : ax::NodeEditor::GetStyle().NodePadding + pillEnds);
    imw::node_editor::Node node(blockId);
    if (deviceColour) {
        _deviceColours.insert_or_assign(std::addressof(block), *deviceColour);
    }

    this->drawComputeDomainTag(block, computeDomain);

    if (glyphOnly) {
        return drawGlyphOnlyNode(block, inputPorts, outputPorts, maxGlyphOnlyH);
    }

    const auto  minimumBlockSize    = LookAndFeel::instance().flowgraph.minimumBlockSize;
    const auto  blockScreenPosition = ImGui::GetCursorScreenPos();
    const float nodeTopScreenY      = blockScreenPosition.y - ax::NodeEditor::GetStyle().NodePadding.y;

    {
        const float  side         = LookAndFeel::instance().flowgraph.glyphSideEms * ImGui::GetFontSize();
        const ImVec2 glyphTopLeft = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2{side, side});
        drawBlockGlyph(*ImGui::GetWindowDrawList(), block.iconGlyphSvg, ImRect{glyphTopLeft, glyphTopLeft + ImVec2{side, side}}, ImGui::GetColorU32(ImGuiCol_Text));
        ImGui::SameLine();
        ImGui::SetCursorScreenPos(ImVec2{ImGui::GetCursorScreenPos().x, glyphTopLeft.y + (side - ImGui::GetFontSize()) / 2.f});
        drawNodeTitle(withoutNamespaceQualifiers(block.blockName));
    }
    auto blockSize = ax::NodeEditor::GetNodeSize(blockId);

    const auto&  nodeEditorStyle = ax::NodeEditor::GetStyle();
    const ImVec2 nodeTopLeft     = blockScreenPosition - ImVec2{nodeEditorStyle.NodePadding.x, nodeEditorStyle.NodePadding.y};

    if (drawNodeMenuButton(std::format("{}.menuButton", block.blockName).c_str(), ImRect{nodeTopLeft, nodeTopLeft + blockSize}).clicked) {
        // defer opening the popup so that we always open it from the same context in the ID stack (same as when doing right click)
        _blockContextMenuRequest = std::addressof(block);
    }

    if (showsSettings(block.iconShape, ownOutlineOf(block) != nullptr)) {
        imw::Font font(LookAndFeel::instance().fontSmall());
        ImGui::PushStyleColor(ImGuiCol_Text, withScaledAlpha(ImGui::GetStyleColorVec4(ImGuiCol_Text), _settingsTextAlpha));
        gr::on_scope_exit popTextColour = [] { ImGui::PopStyleColor(); };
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

    const auto                                           notchColor = LookAndFeel::getColorU32ImGui(LookAndFeel::instance().palette().flowgraph.uiControlConnectionIndicator);
    std::vector<components::PropertyConnectionIndicator> connectionIndicators;
    for (const auto& [property, controls] : controlledProperties) {
        for (const UiGraphBlock* control : controls) {
            connectionIndicators.push_back({.propertyName = property, .blockName = control->blockName, .blockUniqueName = control->blockUniqueName, .color = notchColor});
        }
    }
    if (connectionPreview) {
        connectionIndicators.push_back(std::move(*connectionPreview));
    }

    std::optional<std::string>  propertyToUnlink; // defer unlinking until drawing is done, since drawing observes block settings
    const std::optional<ImRect> incomingConnectionIndicatorsRect = drawIncomingPropertyConnectionIndicators(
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
        if (const auto heldHandleCenter = components::drawUiControlTargetList(*_graphModel, block, ImRect{nodeTopLeft, nodeTopLeft + blockSize}); heldHandleCenter && !_blockDragConnect) {
            _blockDragConnect.emplace(block.blockUniqueName, *heldHandleCenter);
        }
    }

    if (const float missingHeight = blockScreenPosition.y + minimumBlockSize.y - ImGui::GetCursorScreenPos().y; missingHeight > 0.f) {
        ImGui::Dummy(ImVec2{0.f, missingHeight});
    }

    // without this dummy, anything over the node's edge (the filter button, the ports) would count into its bounding box, as ImGui adds the last item when closing a group, and the node would grow every frame
    ImGui::SetCursorScreenPos(blockScreenPosition);
    imw::StyleVar noSpacing(ImGuiStyleVar_ItemSpacing, ImVec2{});
    ImGui::Dummy(ImVec2{});

    const ImVec2   nodeTopLeftScreen{blockScreenPosition.x - nodeEditorStyle.NodePadding.x, nodeTopScreenY};
    NodeDrawResult result{
        .topLeft                          = ImVec2{nodeTopLeftScreen.x, blockScreenPosition.y},
        .pinAreaHeight                    = pinAreaHeight,
        .inputPortRects                   = {},
        .outputPortRects                  = {},
        .incomingConnectionIndicatorsRect = incomingConnectionIndicatorsRect,
        .nodeTopLeft                      = nodeTopLeftScreen,
        .portAnchors                      = portAnchorsOfBlock(block, blockSize, inputPorts.size(), outputPorts.size(), orientationOf(block)),
        .orientation                      = orientationOf(block),
    };
    registerPins(inputPorts, outputPorts, blockSize, result);
    return result;
}

FlowgraphEditor::NodeDrawResult FlowgraphEditor::drawGlyphOnlyNode(UiGraphBlock& block, std::span<const UiGraphPort* const> inputPorts, std::span<const UiGraphPort* const> outputPorts, float maxHeight) {
    const ImVec2 nodeTopLeft = ImGui::GetCursorScreenPos();
    const ImVec2 size        = glyphOnlyNodeSize(block, inputPorts.size(), outputPorts.size(), maxHeight);
    const float  glyphSide   = LookAndFeel::instance().flowgraph.glyphSideEms * ImGui::GetFontSize();
    ImGui::Dummy(size);
    if (!block.iconGlyphSvg.empty()) {
        const OwnOutline* own      = ownOutlineOf(block);
        const ImRect      drawnBox = own ? glyphBoxOfOutline(*own, size, glyphSide) : glyphBoxOfOutline(block.iconShape, size, glyphSide);
        const ImRect      glyphBox = orientationOf(block) == flowgraph_layout::Orientation::rightToLeft ? mirroredBox(drawnBox, size.x) : drawnBox;
        drawBlockGlyph(*ImGui::GetWindowDrawList(), block.iconGlyphSvg, ImRect{nodeTopLeft + glyphBox.Min, nodeTopLeft + glyphBox.Max}, ImGui::GetColorU32(ImGuiCol_Text));
    }
    if (components::drawMenuButton(std::format("{}.menuButton", block.blockName).c_str(), components::nodeMenuButtonRect(ImVec2{nodeTopLeft.x + size.x, nodeTopLeft.y})).clicked) {
        _blockContextMenuRequest = std::addressof(block);
    }

    ImGui::SetCursorScreenPos(nodeTopLeft);
    imw::StyleVar noSpacing(ImGuiStyleVar_ItemSpacing, ImVec2{});
    ImGui::Dummy(ImVec2{});

    NodeDrawResult result{
        .topLeft                          = nodeTopLeft,
        .pinAreaHeight                    = size.y,
        .inputPortRects                   = {},
        .outputPortRects                  = {},
        .incomingConnectionIndicatorsRect = std::nullopt,
        .nodeTopLeft                      = nodeTopLeft,
        .portAnchors                      = portAnchorsOfBlock(block, size, inputPorts.size(), outputPorts.size(), orientationOf(block)),
        .orientation                      = orientationOf(block),
    };
    registerPins(inputPorts, outputPorts, size, result);
    return result;
}

void FlowgraphEditor::registerPins(std::span<const UiGraphPort* const> inputPorts, std::span<const UiGraphPort* const> outputPorts, ImVec2 nodeSize, NodeDrawResult& result) {
    const UiGraphBlock* exportTarget = exportPortTargetBlock();
    const auto          registerSide = [&](std::span<const UiGraphPort* const> ports, bool isInput) {
        const auto*         anchors = result.portAnchors ? std::addressof(isInput ? result.portAnchors->inputs : result.portAnchors->outputs) : nullptr;
        const float         edgeX   = result.nodeTopLeft.x + (isInput != result.mirrored() ? 0.f : nodeSize.x);
        std::vector<ImRect> pinRects;
        pinRects.reserve(ports.size());
        for (std::size_t i = 0; i < ports.size(); ++i) {
            const auto                      portDisplayName = exportedPortShortenedDisplayName(ports[i], exportTarget);
            const std::optional<PortAnchor> anchor          = anchors ? std::optional{PortAnchor{result.nodeTopLeft + (*anchors)[i].position, (*anchors)[i].direction}} : std::nullopt;
            const PinDrawInfo               info            = calculatePinDrawInfo(portDisplayName, i, ports.size(), edgeX, result.nodeTopLeft.y, result.pinAreaHeight, isInput, anchor, result.mirrored());
            addPin(ax::NodeEditor::PinId(ports[i]), isInput ? ax::NodeEditor::PinKind::Input : ax::NodeEditor::PinKind::Output, info, portDisplayName ? nullptr : &styleForDataType(ports[i]->portType));
            _pinPivots[ports[i]]     = info.pivot;
            _pinDirections[ports[i]] = info.direction.value_or(ImVec2{isInput ? -1.f : 1.f, 0.f});
            pinRects.emplace_back(info.topLeft, info.topLeft + info.size);
        }
        return pinRects;
    };
    result.inputPortRects  = registerSide(inputPorts, true);
    result.outputPortRects = registerSide(outputPorts, false);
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
    if (hasGraphPreviews()) {
        graphPreviews->select(*_graphModel, block.blockUniqueName, std::chrono::steady_clock::now());
    }
}

ImRect FlowgraphEditor::nodeRectInCanvas(const UiGraphBlock& block) {
    makeCurrent();
    return canvasRectOfNode(ax::NodeEditor::NodeId(std::addressof(block)));
}

bool FlowgraphEditor::isBlockHoveredOrSelected(std::string_view blockUniqueName) {
    const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(blockUniqueName).block;
    if (!block) {
        return false;
    }
    makeCurrent();
    const auto nodeId = ax::NodeEditor::NodeId(block);
    return _editPaneContext.selectedBlock() == block || ax::NodeEditor::GetHoveredNode() == nodeId || ax::NodeEditor::IsNodeSelected(nodeId);
}

FlowgraphEditor::GraphPreviewDockResult FlowgraphEditor::drawGraphPreviewDock(ImVec2 screenTopLeft, ImVec2 size) {
    GraphPreviewDockResult result;
    ImGui::SetCursorScreenPos(screenTopLeft);
    imw::Child dock(kGraphPreviewDockWindowId, size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (!dock) {
        return result;
    }

    const ImVec2      padding   = gAppState.compact ? ImVec2{0.f, ImGui::GetStyle().ItemSpacing.y / 2.f} : ImGui::GetStyle().WindowPadding;
    const float       spacing   = ImGui::GetStyle().ItemSpacing.x;
    const ImVec2      available = ImGui::GetWindowSize() - padding * 2.f;
    const std::size_t slotCount = effectiveGraphPreviewMaxCount();
    const auto        slots     = static_cast<float>(slotCount);
    const ImVec2      previewSize{std::max(0.f, (available.x - spacing * (slots - 1.f)) / slots), std::max(0.f, available.y)};
    const ImVec2      origin = ImGui::GetWindowPos() + padding;

    std::vector<std::chrono::steady_clock::time_point> selectionTimes = graphPreviews->previewsView() | std::views::transform(&GraphPreview::lastSelectedTime) | std::ranges::to<std::vector>();
    std::ranges::sort(selectionTimes, std::ranges::greater{});
    const auto oldestShownSelection = selectionTimes.size() > slotCount ? selectionTimes[slotCount - 1UZ] : std::chrono::steady_clock::time_point::min();
    const auto isShown              = [oldestShownSelection](const GraphPreview& preview) { return preview.lastSelectedTime >= oldestShownSelection; };

    float offsetX = 0.f;
    for (const GraphPreview& preview : graphPreviews->previewsView() | std::views::filter(isShown)) {
        const ImVec2 slotTopLeft = origin + ImVec2{offsetX, 0.f};
        offsetX += previewSize.x + spacing;
        const auto interaction = drawDockedGraphPreview(*_graphModel, preview, ImRect{slotTopLeft, slotTopLeft + previewSize}, isBlockHoveredOrSelected(preview.targetBlockUniqueName));
        if (interaction.hovered) {
            result.hoveredTargetBlockUniqueName = preview.targetBlockUniqueName;
        }
        if (interaction.requestsAction()) {
            result.drawResult = GraphPreviewDrawResult{.previewId = preview.id, .interaction = interaction};
        }
    }
    return result;
}

void FlowgraphEditor::drawGraphPreviewTargetHighlight(const UiGraphBlock& block) { outlineNode(block, LookAndFeel::instance().palette().flowgraph.graphPreviewTarget, LookAndFeel::instance().flowgraph.highlightThickness); }

void FlowgraphEditor::drawGraphPreviewPortHighlight(const UiGraphBlock& block, const UiGraphBlock* exportTarget) {
    auto*       editorContext        = imw::node_editor::toEditorContextInternal(ax::NodeEditor::GetCurrentEditor());
    const auto& flowgraphLookAndFeel = LookAndFeel::instance().flowgraph;
    const ImU32 highlightColor       = LookAndFeel::getColorU32ImGui(LookAndFeel::instance().palette().flowgraph.graphPreviewTarget);
    const float highlightThickness   = flowgraphLookAndFeel.highlightThickness;
    auto*       drawList             = ax::NodeEditor::GetNodeBackgroundDrawList(ax::NodeEditor::NodeId(std::addressof(block)));
    for (const UiGraphPort* port : findPortsForGraphPreview(block)) {
        const auto* pin = editorContext->FindPin(ax::NodeEditor::PinId(port));
        if (pin == nullptr) {
            continue;
        }
        const ImRect pinBounds = pin->m_Bounds;
        if (exportedPortShortenedDisplayName(port, exportTarget)) {
            drawList->AddRectFilled(pinBounds.Min - ImVec2{highlightThickness, highlightThickness}, pinBounds.Max + ImVec2{highlightThickness, highlightThickness}, highlightColor, flowgraphLookAndFeel.rectangularPortRounding + highlightThickness);
            continue;
        }
        styleForDataType(port->portType).drawShapeSolid(drawList, pinBounds.GetCenter(), std::min(pinBounds.GetWidth(), pinBounds.GetHeight()) + 2.f * highlightThickness, highlightColor);
    }
}

void FlowgraphEditor::applyGraphPreviewInteraction(const GraphPreviewDrawResult& drawResult) {
    using enum GraphPreviewInteraction::Action;
    switch (drawResult.interaction.action) {
    case CloseClicked: graphPreviews->close(drawResult.previewId); break;
    case ChartKindRequested: graphPreviews->setChartKind(*_graphModel, drawResult.previewId, drawResult.interaction.requestedChartKind); break;
    case ContextMenuRequested:
        _graphPreviewContextMenuId = drawResult.previewId;
        ImGui::OpenPopup(kGraphPreviewContextMenuId);
        break;
    case DoubleClicked:
    case None: break;
    }
}

void FlowgraphEditor::drawGraphPreviewContextMenu() {
    auto menu = gr::od::ChoiceMenu(kGraphPreviewContextMenuId, ChoiceMenuFlags::None);
    if (!menu) {
        return;
    }
    const GraphPreview* preview = hasGraphPreviews() ? graphPreviews->findPreviewWithId(_graphPreviewContextMenuId) : nullptr;
    if (!preview) {
        closeCurrentPopup(); // the preview was removed while its menu was open
        return;
    }
    if (drawGraphPreviewChoiceMenuItems(*preview)) {
        graphPreviews->close(preview->id);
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

// beside a placed neighbour: right of its source or left of its target, moved down past overlapped blocks; below the graph otherwise
void placeBlocksWithoutStoredPosition(std::span<UiGraphBlock* const> graphBlocks, const std::vector<UiGraphEdge>& edges, std::span<const UiGraphModel::ParsedUiControlTargetMap> parsedUiControlTargetMaps, std::optional<FlowgraphEditor::BoundingBox>& boundingBox) {
    const float gap        = LookAndFeel::instance().flowgraph.unplacedBlockGap;
    const auto  nodeRectOf = [](const UiGraphBlock* block) {
        const auto id = ax::NodeEditor::NodeId(block);
        return ImRect(ax::NodeEditor::GetNodePosition(id), ax::NodeEditor::GetNodePosition(id) + ax::NodeEditor::GetNodeSize(id));
    };
    const auto besideNeighbour = [&](const UiGraphBlock* block) -> std::optional<ImVec2> {
        const ImVec2 size = ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(block));
        for (const UiGraphEdge& edge : edges) {
            if (edge.edgeSourcePort == nullptr || edge.edgeDestinationPort == nullptr) {
                continue;
            }
            const UiGraphBlock* source = edge.edgeSourcePort->ownerBlock;
            const UiGraphBlock* target = edge.edgeDestinationPort->ownerBlock;
            if (target == block && source != block && source->storedXY) {
                const ImRect neighbour = nodeRectOf(source);
                return ImVec2{neighbour.Max.x + gap, neighbour.Min.y};
            }
            if (source == block && target != block && target->storedXY) {
                const ImRect neighbour = nodeRectOf(target);
                return ImVec2{neighbour.Min.x - gap - size.x, neighbour.Min.y};
            }
        }
        return std::nullopt;
    };
    std::vector<const UiGraphBlock*> placedNow;
    for (UiGraphBlock* block : graphBlocks) {
        if (block->storedXY) {
            continue;
        }
        const auto   bounds                = boundingBox.value_or(FlowgraphEditor::kDefaultBoundingBox);
        const float  connectionLabelsWidth = components::uiControlConnectionLabelsWidth(UiGraphModel::uiControlledProperties(*block, parsedUiControlTargetMaps));
        ImVec2       position              = besideNeighbour(block).value_or(ImVec2{bounds.minX + connectionLabelsWidth, bounds.maxY + gap});
        const ImVec2 size                  = ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(block));
        for (bool moved = true; moved;) {
            moved = false;
            for (const UiGraphBlock* other : graphBlocks) {
                if (other == block || (!other->storedXY && std::ranges::find(placedNow, other) == placedNow.end())) {
                    continue;
                }
                if (const ImRect occupied = nodeRectOf(other); occupied.Overlaps(ImRect(position - ImVec2{gap, gap}, position + size + ImVec2{gap, gap}))) {
                    position.y = occupied.Max.y + gap;
                    moved      = true;
                }
            }
        }
        ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(block), position);
        addBlockToBoundingBox(boundingBox, *block, position, connectionLabelsWidth);
        placedNow.push_back(block);
    }
}

void drawPortDecorations(ImDrawList* drawList, std::span<const UiGraphPort* const> ports, const UiGraphBlock* exportTarget, const FlowgraphEditor::NodeDrawResult& blockDrawResult, float anchorX, bool isInput) {
    const auto& flowgraphLookAndFeel = LookAndFeel::instance().flowgraph;
    const auto* anchors              = blockDrawResult.portAnchors ? std::addressof(isInput ? blockDrawResult.portAnchors->inputs : blockDrawResult.portAnchors->outputs) : nullptr;

    for (std::size_t i = 0; i < ports.size(); ++i) {
        auto                            portExportedDisplayName = exportedPortShortenedDisplayName(ports[i], exportTarget);
        const std::optional<PortAnchor> anchor                  = anchors ? std::optional{PortAnchor{blockDrawResult.nodeTopLeft + (*anchors)[i].position, (*anchors)[i].direction}} : std::nullopt;
        auto                            info                    = calculatePinDrawInfo(portExportedDisplayName, i, ports.size(), anchorX, blockDrawResult.nodeTopLeft.y, blockDrawResult.pinAreaHeight, isInput, anchor, blockDrawResult.mirrored());
        if (!portExportedDisplayName) {
            // the node editor draws these pins, see addPin()
            if (ImGui::IsMouseHoveringRect(info.topLeft, info.topLeft + info.size)) {
                // node editor tooltips need a suspended canvas, see imgui-node-editor/examples/widgets-example
                ax::NodeEditor::Suspend();
                setTooltip("%s (%s)", ports[i]->portName.c_str(), ports[i]->portType.c_str());
                ax::NodeEditor::Resume();
            }
            continue;
        }

        const auto& typeStyle = styleForDataType(ports[i]->portType);
        const auto  textColor = ImGui::ColorConvertFloat4ToU32(LookAndFeel::instance().palette().flowgraph.background);
        drawList->AddRectFilled(info.topLeft, info.topLeft + info.size, typeStyle.color(), flowgraphLookAndFeel.rectangularPortRounding);
        drawList->AddRect(info.topLeft, info.topLeft + info.size, darkenOrLighten(typeStyle.color()), flowgraphLookAndFeel.rectangularPortRounding);
        drawList->AddText(info.font, info.fontSize, ImVec2{info.topLeft.x + flowgraphLookAndFeel.exportedTabPaddingH, info.topLeft.y + flowgraphLookAndFeel.exportedTabPaddingV}, textColor, portExportedDisplayName->c_str());
    }
}

void drawUiControlConnectionTargetOutline(const UiGraphBlock& block, bool isDropTarget) {
    const auto& flowgraph = LookAndFeel::instance().flowgraph;
    outlineNode(block, LookAndFeel::instance().palette().flowgraph.uiControlPendingConnection, isDropTarget ? flowgraph.dropTargetOutlineThickness : flowgraph.highlightThickness);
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
    return hoveredMultiSelectProperty && isPendingMultiSelectConnection(hoveredMultiSelectProperty->control, hoveredMultiSelectProperty->property, block);
}

bool FlowgraphEditor::GraphDrawContext::isCompatibleWithDragSource(const UiGraphBlock& candidate) const { //
    return uiControlDrag && UiGraphModel::doesBlockHaveACompatibleProperty(uiControlDrag->sourceControl, uiControlDrag->propertiesControlledBySource, candidate);
}

std::optional<components::PropertyConnectionIndicator> FlowgraphEditor::GraphDrawContext::pendingMultiSelectConnectionIndicator(const UiGraphBlock& block) const {
    if (!isPendingMultiSelectTarget(block)) {
        return std::nullopt;
    }
    return components::PropertyConnectionIndicator{
        .propertyName    = std::string(hoveredMultiSelectProperty->property),
        .blockName       = hoveredMultiSelectProperty->control.blockName,
        .blockUniqueName = hoveredMultiSelectProperty->control.blockUniqueName,
        .color           = LookAndFeel::getColorU32ImGui(LookAndFeel::instance().palette().flowgraph.uiControlPendingConnection),
        .isInteractive   = false,
    };
}

FlowgraphEditor::GraphDrawContext FlowgraphEditor::makeGraphDrawContext(std::span<UiGraphBlock* const> drawnBlocks, std::string_view graphPreviewHoveredTarget) {
    const auto hoveredMultiSelectProperty = [this]() -> std::optional<GraphDrawContext::HoveredMultiSelectProperty> {
        const std::optional<std::string_view> property = _uiControlMultiSelectPopup ? _uiControlMultiSelectPopup->hoveredProperty() : std::nullopt;
        const UiGraphBlock*                   control  = property ? _graphModel->recursiveFindBlockByUniqueName(_uiControlMultiSelectPopup->controlUniqueName()).block : nullptr;
        if (control == nullptr) {
            return std::nullopt;
        }
        return GraphDrawContext::HoveredMultiSelectProperty{.property = *property, .control = *control};
    };
    const auto uiControlDrag = [this, drawnBlocks]() -> std::optional<GraphDrawContext::UiControlDrag> {
        const UiGraphBlock* sourceControl = _blockDragConnect ? _graphModel->recursiveFindBlockByUniqueName(_blockDragConnect->sourceUniqueName()).block : nullptr;
        if (sourceControl == nullptr) {
            return std::nullopt;
        }
        auto controlled = _graphModel->resolveControlledProperties(*sourceControl);
        if (!controlled) {
            return std::nullopt;
        }
        return GraphDrawContext::UiControlDrag{
            .sourceControl                = *sourceControl,
            .propertiesControlledBySource = std::move(*controlled),
            .dropTarget                   = components::BlockDragConnectInteraction::blockUnderMouse(drawnBlocks), // canvas space mouse
        };
    };
    return GraphDrawContext{
        .exportTarget               = exportPortTargetBlock(),
        .graphPreviewHoveredTarget  = graphPreviewHoveredTarget,
        .hoveredMultiSelectProperty = hoveredMultiSelectProperty(),
        .uiControlDrag              = uiControlDrag(),
    };
}

bool FlowgraphEditor::isFilteredOut(const UiGraphBlock& block) const { return _filterBlock && !_graphModel->blockInTree(block, *_filterBlock); }

void FlowgraphEditor::restoreStoredNodePositions(std::span<UiGraphBlock* const> graphBlocks) {
    for (const auto& block : graphBlocks) {
        if (block->storedXY) {
            ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(block), {block->storedXY->x, block->storedXY->y});
        }
    }
    if (_firstDraw && !graphBlocks.empty() && _relayout == Relayout::Idle) {
        _relayout = std::ranges::any_of(graphBlocks, [](const UiGraphBlock* block) { return block->storedXY.has_value(); }) ? Relayout::CheckingStored : Relayout::Measuring;
    }
    if (!graphBlocks.empty()) {
        _firstDraw = false;
    }
}

void FlowgraphEditor::drawGraphBlock(UiGraphBlock& block, const UiGraphModel::ControlledPropertyMap& controlledProperties, const GraphDrawContext& context) {
    const auto blockId     = ax::NodeEditor::NodeId(&block);
    const auto inputPorts  = orderedInputPorts(block);
    const auto outputPorts = displayedPorts(block, block.outputPorts());

    const float       originalAlpha = std::exchange(ImGui::GetStyle().Alpha, isFilteredOut(block) ? LookAndFeel::instance().flowgraph.filteredOutBlockAlpha : ImGui::GetStyle().Alpha);
    gr::on_scope_exit restoreStyle  = [&] { ImGui::GetStyle().Alpha = originalAlpha; };

    const auto   blockDrawResult = this->drawNode(block, controlledProperties, inputPorts, outputPorts, context.pendingMultiSelectConnectionIndicator(block));
    const ImRect nodeRect        = canvasRectOfNode(blockId); // of this frame, the node has ended
    const ImVec2 blockSize       = nodeRect.GetSize();
    _measuredNodeSizes.insert_or_assign(block.blockUniqueName, blockSize);

    if (hasShapedOutline(block)) {
        const Palette& palette = LookAndFeel::instance().palette();
        const ImVec4   resting = runningDeviceColour(block, blockComputeDomain(block)).value_or(ax::NodeEditor::GetStyle().Colors[ax::NodeEditor::StyleColor_NodeBorder]);
        const ImVec4   border  = ax::NodeEditor::IsNodeSelected(blockId) ? palette.flowgraph.nodeBorderSelected : (ax::NodeEditor::GetHoveredNode() == blockId ? palette.flowgraph.nodeBorderHovered : resting);
        if (ownOutlineOf(block) != nullptr) {
            drawOwnBlockOutline(*ax::NodeEditor::GetNodeBackgroundDrawList(blockId), block.iconOutlineSvg, nodeRect, ImGui::ColorConvertFloat4ToU32(border), blockDrawResult.mirrored());
        } else {
            drawBlockShape(*ax::NodeEditor::GetNodeBackgroundDrawList(blockId), nodeRect, block.iconShape, ImGui::GetColorU32(palette.flowgraph.nodeBackground), ImGui::ColorConvertFloat4ToU32(border), highlightedBorderWidth(blockId, ax::NodeEditor::GetStyle().NodeBorderWidth), LookAndFeel::instance().flowgraph.nodeRounding, blockDrawResult.mirrored());
        }
    } else {
        drawNodeOutline(blockId, NodeOutline{
                                     .deviceColor                      = runningDeviceColour(block, blockComputeDomain(block)),
                                     .isGroup                          = block.isScheduler() || block.isGraph(),
                                     .inputPortRects                   = blockDrawResult.orientation == flowgraph_layout::Orientation::leftToRight ? blockDrawResult.inputPortRects : std::span<const ImRect>{},
                                     .outputPortRects                  = blockDrawResult.orientation == flowgraph_layout::Orientation::leftToRight ? blockDrawResult.outputPortRects : std::span<const ImRect>{},
                                     .incomingConnectionIndicatorsRect = blockDrawResult.incomingConnectionIndicatorsRect,
                                 });
        drawNodeHighlightFrame(blockId, nodeRect);
    }
    if (isGlyphOnly(block) && ax::NodeEditor::GetHoveredNode() == blockId) {
        ax::NodeEditor::Suspend();
        setTooltip("%s", withoutNamespaceQualifiers(block.blockName).c_str());
        ax::NodeEditor::Resume();
    }

    const bool graphPreviewHovered = !context.graphPreviewHoveredTarget.empty() && block.blockUniqueName == context.graphPreviewHoveredTarget;
    if (graphPreviewHovered) {
        drawGraphPreviewPortHighlight(block, context.exportTarget); // before the ports, so that it shows behind them
    }

    // pins drawn after the node ends: drawn inside, they would grow the node, which places the output pins, so it would grow every frame
    ImGui::SetCursorScreenPos(blockDrawResult.topLeft);
    auto*       drawList = ax::NodeEditor::GetNodeBackgroundDrawList(blockId);
    const float leftX    = blockDrawResult.topLeft.x;
    const float rightX   = blockDrawResult.topLeft.x + blockSize.x;
    drawPortDecorations(drawList, inputPorts, context.exportTarget, blockDrawResult, blockDrawResult.mirrored() ? rightX : leftX, true);
    drawPortDecorations(drawList, outputPorts, context.exportTarget, blockDrawResult, blockDrawResult.mirrored() ? leftX : rightX, false);

    if (context.isPendingMultiSelectTarget(block) || context.isCompatibleWithDragSource(block)) {
        drawUiControlConnectionTargetOutline(block, context.isUiControlDropTarget(block));
    }

    if (graphPreviewHovered) {
        drawGraphPreviewTargetHighlight(block);
    }
}

bool FlowgraphEditor::applyRequestedNodeLayout(UiGraphBlock& rootBlock) {
    const ImVec2 canvasSize    = ax::NodeEditor::GetScreenSize();
    const bool   canvasResized = canvasSize.x != _lastCanvasSize.x || canvasSize.y != _lastCanvasSize.y;
    _lastCanvasSize            = canvasSize;

    using enum Relayout;
    switch (_relayout) {
    case Idle: break;
    case Measuring:
    case CheckingStored:
        if (!isEveryNodeMeasured(rootBlock) && _measuringFrames++ < kMaximumMeasuringFrames) {
            globalFramePacer().requestFrame();
            break;
        }
        _measuringFrames = 0UZ;
        if (_relayout == CheckingStored && !anyNodesOverlap(rootBlock)) {
            _relayout = Idle;
            break;
        }
        sortNodes(&rootBlock);
        _relayout = Fitting;
        break;
    case Fitting:
        fitIntoView(rootBlock);
        _keepViewIfShown = false;
        _relayout        = Fitted;
        break;
    case Fitted: _relayout = canvasResized ? Fitting : Idle; break;
    }
    return canvasResized;
}

void FlowgraphEditor::applyFocusBlockRequest(bool canvasResized) {
    const bool viewCanStillMove = canvasResized || _firstDraw || _relayout != Relayout::Idle;
    if (!_focusBlockRequest || viewCanStillMove) {
        return;
    }
    if (auto* focusBlock = _graphModel->recursiveFindBlockByUniqueName(*_focusBlockRequest).block) {
        const auto focusNodeSize = ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(focusBlock));
        if (focusNodeSize.x > 0.f && focusNodeSize.y > 0.f) {
            if (!_focusedNodeSize || _focusedNodeSize->x != focusNodeSize.x || _focusedNodeSize->y != focusNodeSize.y) {
                focusOnBlockWithDefaultZoomLevel(*focusBlock);
                _focusedNodeSize = focusNodeSize;
                return;
            }
            if (std::abs(imw::node_editor::toEditorContextInternal(_editorPtr)->GetViewRect().GetWidth() - ax::NodeEditor::GetScreenSize().x) > 1.f) {
                return;
            }
        } else {
            assert(focusNodeSize.x <= 0.f && focusNodeSize.y <= 0.f && "expected UI control blocks to be drawn in every editor or subgraph, so Jump to Control action can always work");
        }
    }
    _focusBlockRequest.reset();
    _focusedNodeSize.reset();
}

std::vector<link_routing::Route> FlowgraphEditor::routeLinks(std::span<const UiGraphEdge* const> edges, std::span<UiGraphBlock* const> drawnBlocks) {
    const LookAndFeel::Flowgraph& flowgraph = LookAndFeel::instance().flowgraph;
    if (flowgraph.linkStyle == LinkStyle::Curved) {
        return std::vector<link_routing::Route>(edges.size());
    }
    const auto endOf = [this](const UiGraphPort* port) {
        const auto pivot     = _pinPivots.find(port);
        const auto direction = _pinDirections.find(port);
        return pivot == _pinPivots.end() || direction == _pinDirections.end() ? std::nullopt : std::optional(link_routing::End{.at = {pivot->second.x, pivot->second.y}, .direction = {direction->second.x, direction->second.y}});
    };
    std::unordered_map<const UiGraphPort*, std::size_t> groups;
    const auto                                          links   = edges | std::views::transform([&](const UiGraphEdge* edge) {
        const auto source = endOf(edge->edgeSourcePort);
        const auto target = endOf(edge->edgeDestinationPort);
        return link_routing::Link{.source = source.value_or(link_routing::End{}), .target = target.value_or(link_routing::End{}), .group = groups.try_emplace(edge->edgeSourcePort, groups.size()).first->second, .curved = !source || !target || isEventDataType(edge->edgeSourcePort->portType)};
    }) | std::ranges::to<std::vector>();
    const auto                                          blocks  = drawnBlocks | std::views::transform([this](const UiGraphBlock* block) {
        const ImRect rect = nodeRectInCanvas(*block);
        return link_routing::Box{.min = {rect.Min.x, rect.Min.y}, .max = {rect.Max.x, rect.Max.y}};
    }) | std::ranges::to<std::vector>();
    const auto                                          style   = flowgraph.linkStyle == LinkStyle::Angled ? link_routing::Style::angled : link_routing::Style::automatic;
    const auto                                          options = link_routing::Options{.stub = flowgraph.angledLinkStub, .separation = 2.f * flowgraph.linkThickness, .hopRadius = flowgraph.angledLinkHopRadius};
    if (!_routedLinks || std::tie(_routedLinks->links, _routedLinks->blocks, _routedLinks->style, _routedLinks->options) != std::tie(links, blocks, style, options)) {
        _routedLinks = RoutedLinks{.links = links, .blocks = blocks, .style = style, .options = options, .routes = link_routing::route(links, blocks, style, options)};
    }
    return _routedLinks->routes;
}

void FlowgraphEditor::drawEdges(std::span<const UiGraphEdge> edges, std::span<UiGraphBlock* const> drawnBlocks) {
    const auto deviceColourOf = [this](const UiGraphPort* port) -> std::optional<ImVec4> {
        const auto found = _deviceColours.find(port->ownerBlock);
        return found == _deviceColours.end() ? std::nullopt : std::optional(found->second);
    };
    const auto shown = edges | std::views::filter([this](const UiGraphEdge& edge) {
        const UiGraphBlock& sourceBlock      = *edge.edgeSourcePort->ownerBlock;
        const UiGraphBlock& destinationBlock = *edge.edgeDestinationPort->ownerBlock;
        return !sourceBlock.isHidden() && !destinationBlock.isHidden() && !isFilteredOut(sourceBlock) && !isFilteredOut(destinationBlock);
    }) | std::views::transform([](const UiGraphEdge& edge) { return std::addressof(edge); }) |
                       std::ranges::to<std::vector>();
    const auto routes = routeLinks(shown, drawnBlocks);
    for (const auto& [edgePointer, route] : std::views::zip(shown, routes)) {
        const UiGraphEdge& edge        = *edgePointer;
        const bool         isEventLink = isEventDataType(edge.edgeSourcePort->portType);
        const ImVec4       color       = deviceColourOf(edge.edgeSourcePort).or_else([&] { return deviceColourOf(edge.edgeDestinationPort); }).value_or(LookAndFeel::instance().palette().flowgraph.hostLink);
        ax::NodeEditor::Link(ax::NodeEditor::LinkId(&edge), //
            ax::NodeEditor::PinId(edge.edgeSourcePort),     //
            ax::NodeEditor::PinId(edge.edgeDestinationPort), isEventLink ? ImVec4{} : color, LookAndFeel::instance().flowgraph.linkThickness);
        if (!route.drawn.empty()) {
            const auto points = route.drawn | std::views::transform([](link_routing::Point point) { return ImVec2{point.x, point.y}; }) | std::ranges::to<std::vector>();
            ax::NodeEditor::LinkPath(ax::NodeEditor::LinkId(&edge), points.data(), static_cast<int>(points.size()));
        }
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

    const std::vector<UiGraphBlock*> graphBlocks   = nodeBlocks(*rootBlock, showUiControlBlocks);
    const std::vector<UiGraphBlock*> controlBlocks = showUiControlBlocks ? uiControlBlocks(*_graphModel) : std::vector<UiGraphBlock*>{};
    const auto                       structure     = layoutStructureOf(graphBlocks, *rootBlock);
    if (_ownsLayout && _relayout == Relayout::Idle && structure != _layoutStructure) {
        _relayout        = Relayout::Measuring;
        _keepLayoutOrder = true;
    }
    const auto parsedUiControlTargetMaps = _graphModel->parseAllUiControlTargetMaps();

    makeCurrent();
    if (_relayout == Relayout::Idle && structure != _orientationStructure && isEveryNodeMeasured(*rootBlock)) {
        const auto drawnY = graphBlocks | std::views::transform([](const UiGraphBlock* block) { return block->storedXY ? block->storedXY->y : std::numeric_limits<float>::quiet_NaN(); }) | std::ranges::to<std::vector>();
        rememberOrientations(graphBlocks, *rootBlock, layOut(graphBlocks, *rootBlock, {}, drawnY).second); // placed by hand or stored
    }
    dropReferencesToDeletedBlocks();
    _pinPivots.clear();
    _pinDirections.clear();

    std::vector<UiGraphBlock*> drawnBlocks = graphBlocks;
    drawnBlocks.insert(drawnBlocks.end(), controlBlocks.cbegin(), controlBlocks.cend());

    restoreStoredNodePositions(graphBlocks);

    // NodeEditor applies dragging when its Editor scope ends.
    gr::on_scope_exit capturePositions = [&] {
        for (const auto& block : graphBlocks) {
            const auto position = ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(block));
            if (_relayout == Relayout::Idle && block->storedXY && (block->storedXY->x != position.x || block->storedXY->y != position.y)) {
                _ownsLayout = false;
            }
            block->storedXY = UiGraphBlock::StoredXY{position.x, position.y};
        }
    };
    const int                              nHiddenBorderColours = LookAndFeel::instance().flowgraph.canvasBorder ? 0 : 2;
    gr::on_scope_exit                      showBorderAgain      = [nHiddenBorderColours] { ImGui::PopStyleColor(nHiddenBorderColours); };
    std::optional<std::pair<float, float>> editorFrameWidths; // hovered, selected: zero while the editor's scope ends, which would frame every node as a rectangle
    gr::on_scope_exit                      restoreFrameWidths = [&editorFrameWidths] {
        if (editorFrameWidths) {
            ax::NodeEditor::GetStyle().HoveredNodeBorderWidth  = editorFrameWidths->first;
            ax::NodeEditor::GetStyle().SelectedNodeBorderWidth = editorFrameWidths->second;
        }
    };
    imw::node_editor::Editor nodeEditor(_editorName.c_str(), size);
    editorFrameWidths.emplace(std::exchange(ax::NodeEditor::GetStyle().HoveredNodeBorderWidth, 0.f), std::exchange(ax::NodeEditor::GetStyle().SelectedNodeBorderWidth, 0.f));
    applyPinchZoom();
    applyOneFingerPan();
    {
        const auto& flowgraph   = LookAndFeel::instance().flowgraph;
        const float screenScale = ax::NodeEditor::CanvasToScreen(ImVec2{1.f, 0.f}).x - ax::NodeEditor::CanvasToScreen(ImVec2{}).x;
        _settingsTextAlpha      = legibleTextAlpha(LookAndFeel::instance().fontSmall()->LegacySize * screenScale, flowgraph.legibleFontPixels, flowgraph.legibleFadePixels);
    }
    gr::on_scope_exit hideBorder = [nHiddenBorderColours] {
        for (const ImGuiCol colour : {ImGuiCol_Border, ImGuiCol_BorderShadow}) {
            if (nHiddenBorderColours > 0) {
                ImGui::PushStyleColor(colour, ImVec4{});
            }
        }
    };

    const GraphDrawContext blockDrawContext = makeGraphDrawContext(drawnBlocks, graphPreviewHoveredTarget);

    std::optional<BoundingBox> boundingBox;

    // we need to draw the regular blocks first because the layout of the ui control blocks is dependent on the size of the rest of the graph
    for (UiGraphBlock* block : graphBlocks) {
        const auto controlledProperties = UiGraphModel::uiControlledProperties(*block, parsedUiControlTargetMaps);
        drawGraphBlock(*block, controlledProperties, blockDrawContext);
        if (block->storedXY) {
            addBlockToBoundingBox(boundingBox, *block, ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(block)), components::uiControlConnectionLabelsWidth(controlledProperties));
        }
    }
    placeBlocksWithoutStoredPosition(graphBlocks, rootBlock->childEdges, parsedUiControlTargetMaps, boundingBox);

    const auto graphBounds           = boundingBox.value_or(kDefaultBoundingBox);
    const auto uiControlRegionBounds = components::calculateAndArrangeUiControlBlocksDesignatedRegion(parsedUiControlTargetMaps, controlBlocks, ImRect(ImVec2{graphBounds.minX, graphBounds.minY}, ImVec2{graphBounds.maxX, graphBounds.maxY}));
    if (uiControlRegionBounds) {
        components::drawUiControlRegionBackgroundRect(*uiControlRegionBounds);
    }
    for (UiGraphBlock* control : controlBlocks) {
        drawGraphBlock(*control, UiGraphModel::uiControlledProperties(*control, parsedUiControlTargetMaps), blockDrawContext);
    }

    const bool canvasResized = applyRequestedNodeLayout(*rootBlock);
    applyFocusBlockRequest(canvasResized);
    drawEdges(rootBlock->childEdges, drawnBlocks);

    auto dragConnectOverlay = this->updateUiControlDragConnect(drawnBlocks);

    // fade out the bounding box effect. though updatePinDrag() may call drawBoundingBoxExterior() and stop this from happening
    this->_wasHoveringBoundingBoxExteriorThisFrame = false;
    this->updatePinDrag(graphAndUiControlRegionBoundingBoxWithMargin(boundingBox, uiControlRegionBounds), ImGui::GetStyle().Colors[ImGuiCol_Text]);
    updateBoundingBoxExteriorHoverTime();

    DrawGraphResult result{.dragConnectOverlay = dragConnectOverlay, .inlineGraphPreviewDrawResult = std::nullopt, .inlinePreviews = {}};
    if (hasGraphPreviews() && effectiveGraphPreviewStyle() == GraphPreviewStyle::Inline) {
        for (const UiGraphBlock* block : drawnBlocks) {
            if (const GraphPreview* preview = graphPreviews->findPreviewOfBlock(block->blockUniqueName)) {
                const ImRect node = nodeRectInCanvas(*block);
                result.inlinePreviews.push_back({.previewId = preview->id, .targetBlockUniqueName = block->blockUniqueName, .blockOnScreen = ImRect(ax::NodeEditor::CanvasToScreen(node.Min), ax::NodeEditor::CanvasToScreen(node.Max))});
            }
        }
    }
    return result;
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
        .openAddToGraphPopup  = showEditorControls && openAddToGraphPopupCallback,
        .exportAllUnusedPorts = showEditorControls && _editorLevel > 0,
        .closeWindow          = static_cast<bool>(closeRequestedCallback),
    };
}

void FlowgraphEditor::applyClickedButtons(const Buttons& clicked) {
    if (clicked.exportAllUnusedPorts) {
        exportAllUnusedPorts();
    }

    if (openAddToGraphPopupCallback && clicked.openAddToGraphPopup) {
        openAddToGraphPopupCallback();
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

// clamped to the canvas left of the block panel and above the button bar
std::optional<FlowgraphEditor::GraphPreviewDrawResult> FlowgraphEditor::drawInlineGraphPreviews(std::span<const InlinePreviewAnchor> anchors, ImRect canvas) {
    _inlinePreviewHoveredTarget.clear();
    canvas.Max.y -= reservedBottomPixels();
    const ImVec2                          inlineSize = LookAndFeel::instance().flowgraph.graphPreviewInlineSize;
    const float                           gap        = ImGui::GetStyle().ItemSpacing.y;
    std::optional<GraphPreviewDrawResult> result;
    for (const InlinePreviewAnchor& anchor : anchors) {
        const GraphPreview* preview = graphPreviews->findPreviewWithId(anchor.previewId);
        const ImVec2        size{std::max(inlineSize.x, anchor.blockOnScreen.GetWidth()), inlineSize.y};
        if (preview == nullptr || !canvas.Overlaps(anchor.blockOnScreen) || size.x > canvas.GetWidth() || size.y > canvas.GetHeight()) {
            continue;
        }
        // below the block, above it if there is no room, always inside the canvas
        const bool fitsBelow = anchor.blockOnScreen.Max.y + gap + size.y <= canvas.Max.y;
        ImVec2     topLeft{anchor.blockOnScreen.Min.x, fitsBelow ? anchor.blockOnScreen.Max.y + gap : anchor.blockOnScreen.Min.y - gap - size.y};
        topLeft = ImClamp(topLeft, canvas.Min, canvas.Max - size);

        const imw::PushCursorPosition keepCursor;
        ImGuiWindow*                  host          = ImGui::GetCurrentWindow();
        const ImVec2                  hostCursorMax = host->DC.CursorMaxPos;
        ImGui::SetCursorScreenPos(topLeft);
        if (ImGui::BeginChild(std::format("##inline graph preview {}", anchor.previewId).c_str(), size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground)) {
            const GraphPreviewInteraction interaction = preview->draw(*_graphModel, size, GraphPreviewStyle::Inline);
            if (interaction.hovered) {
                _inlinePreviewHoveredTarget = anchor.targetBlockUniqueName;
            }
            if (interaction.requestsAction()) {
                result = GraphPreviewDrawResult{.previewId = anchor.previewId, .interaction = interaction};
            }
        }
        ImGui::EndChild();
        host->DC.CursorMaxPos = hostCursorMax;
    }
    return result;
}

void FlowgraphEditor::selectOrOpenMenuOnCanvasClick(const std::optional<GraphPreviewDrawResult>& graphPreviewDrawResult) {
    using enum GraphPreviewInteraction::Action;
    const GraphPreviewInteraction::Action graphPreviewAction        = graphPreviewDrawResult ? graphPreviewDrawResult->interaction.action : None;
    const bool                            blockMenuButtonPressed    = _blockContextMenuRequest != nullptr;
    const bool                            graphPreviewButtonPressed = graphPreviewDrawResult && graphPreviewDrawResult->interaction.pressedButton();

    const auto mouseDrag         = ImLengthSqr(ImGui::GetMouseDragDelta(ImGuiMouseButton_Right));
    const auto backgroundClicked = ax::NodeEditor::GetBackgroundClickButtonIndex();

    if (!blockMenuButtonPressed && !graphPreviewButtonPressed && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && mouseDrag < 200 && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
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
        if (block && (block->isGraph() || block->isScheduler()) && graphPreviewAction != DoubleClicked) {
            requestGraphEdit(block);
        }
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && graphPreviewAction != ContextMenuRequested) {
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
        if (showEditorControls && choiceMenuAction("Rearrange blocks", {.icon = kRearrangeBlocksIcon})) {
            _relayout        = Relayout::Measuring;
            _keepLayoutOrder = false;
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
    const float halfSplitterWidth = LookAndFeel::instance().widget.splitterWidth / 2.f;
    if (horizontalSplit) {
        const float panelWidth = contentSize.x * splitRatio;
        requestBlockControlsPanel(_editPaneContext, {contentScreenTopLeft.x + contentSize.x - panelWidth + halfSplitterWidth, contentScreenTopLeft.y}, {panelWidth - halfSplitterWidth, contentSize.y});
    } else {
        const float panelHeight = contentSize.y * splitRatio;
        requestBlockControlsPanel(_editPaneContext, {contentScreenTopLeft.x, contentScreenTopLeft.y + contentSize.y - panelHeight + halfSplitterWidth}, {contentSize.x, panelHeight - halfSplitterWidth});
    }
}

void FlowgraphEditor::draw(const ImVec2& contentTopLeft, const ImVec2& contentSize, const GraphPreviewDockResult& graphPreviewDock) {
    if (!rootBlockOrAdoptExchangedGraph()) {
        return;
    }

    makeCurrent();

    imw::PushCursorPosition origCursorPos;

    ImGui::SetCursorPos(contentTopLeft);
    const ImVec2 contentScreenTopLeft = ImGui::GetCursorScreenPos(); // SetNextWindowPos takes screen coordinates

    const bool  horizontalSplit = contentSize.x > contentSize.y;
    const float panelRatio      = components::blockControlsPanelRatio(_editPaneContext, contentSize, horizontalSplit);
    const float ratio           = components::splitter(_splitter, contentSize, horizontalSplit, LookAndFeel::instance().widget.splitterWidth, gAppState.compact ? std::max(panelRatio, LookAndFeel::instance().flowgraph.compactBlockPanelMinShare) : panelRatio, !_editPaneContext.selectedBlock());

    const ImVec2 canvasSize = horizontalSplit ? ImVec2{contentSize.x * (1.f - ratio), contentSize.y} : ImVec2{contentSize.x, contentSize.y * (1.f - ratio)};
    const auto   clicked    = drawButtons(contentScreenTopLeft, canvasSize, availableButtons());
    if (clicked.closeWindow && closeRequestedCallback) {
        closeRequestedCallback();
        return;
    }
    applyClickedButtons(clicked);

    drawExportPortNamePopup();
    drawEdgeConflictPopup();

    // before the graph: hovering its options may request highlighting blocks
    drawUiControlPopups();

    auto graphDrawResult = drawGraph(contentSize, graphPreviewDock.hoveredTargetBlockUniqueName.empty() ? _inlinePreviewHoveredTarget : graphPreviewDock.hoveredTargetBlockUniqueName);
    if (graphDrawResult.dragConnectOverlay) {
        graphDrawResult.dragConnectOverlay->draw();
    }
    graphDrawResult.inlineGraphPreviewDrawResult = drawInlineGraphPreviews(graphDrawResult.inlinePreviews, ImRect(contentScreenTopLeft, contentScreenTopLeft + canvasSize));

    const std::optional<GraphPreviewDrawResult> graphPreviewDrawResult = graphPreviewDock.drawResult ? graphPreviewDock.drawResult : graphDrawResult.inlineGraphPreviewDrawResult;
    if (graphPreviewDrawResult && hasGraphPreviews()) {
        applyGraphPreviewInteraction(*graphPreviewDrawResult);
    }

    selectOrOpenMenuOnCanvasClick(graphPreviewDrawResult);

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
            _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kReplaceBlock, {{gr::message::key::kUniqueName, block.blockUniqueName}, {gr::message::key::kType, typeParams.baseType + availableParametrization}, {gr::message::key::kProperties, gr::property_map{{"name", block.blockName}}}}));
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

    if (choiceMenuAction("Delete this block", {.icon = "\u{f1f8}", .color = LookAndFeel::instance().palette().status.error})) {
        requestBlockDeletion(selectedBlock->blockUniqueName);
    }
}

std::vector<const UiGraphPort*> FlowgraphEditor::orderedInputPorts(UiGraphBlock& block) const {
    auto ports = displayedPorts(block, block.inputPorts());
    if (const auto order = _inputOrders.find(block.blockUniqueName); order != _inputOrders.end() && order->second.size() == ports.size()) {
        return order->second | std::views::transform([&ports](std::size_t input) { return ports[input]; }) | std::ranges::to<std::vector>();
    }
    return ports;
}

void FlowgraphEditor::sortNodes(UiGraphBlock* rootBlock) {
    const std::vector<UiGraphBlock*> blocks = nodeBlocks(*rootBlock, showUiControlBlocks);
    std::vector<float>               previousY;
    if (_keepLayoutOrder) {
        previousY = blocks | std::views::transform([this](const UiGraphBlock* block) { return _laidOutBlocks.contains(block->blockUniqueName) && block->storedXY ? block->storedXY->y : std::numeric_limits<float>::quiet_NaN(); }) | std::ranges::to<std::vector>();
    }
    const auto [positions, orientations] = layOut(blocks, *rootBlock, previousY);
    for (std::size_t i = 0UZ; i < blocks.size(); ++i) {
        ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(blocks[i]), ImVec2(positions[i].x + components::uiControlConnectionLabelsWidth(*_graphModel, *blocks[i]), positions[i].y));
    }
    rememberOrientations(blocks, *rootBlock, orientations);
    _ownsLayout      = true;
    _keepViewIfShown = _keepLayoutOrder;
    _keepLayoutOrder = false;
    _layoutStructure = layoutStructureOf(blocks, *rootBlock);
    _laidOutBlocks   = blocks | std::views::transform([](const UiGraphBlock* block) { return block->blockUniqueName; }) | std::ranges::to<std::unordered_set>();
}

void FlowgraphEditor::rememberOrientations(std::span<UiGraphBlock* const> blocks, const UiGraphBlock& rootBlock, const std::vector<flowgraph_layout::Orientation>& orientations) {
    _orientedBlocks.clear();
    for (std::size_t i = 0UZ; i < blocks.size() && i < orientations.size(); ++i) {
        if (orientations[i] != flowgraph_layout::Orientation::leftToRight) {
            _orientedBlocks.emplace(blocks[i]->blockUniqueName, orientations[i]);
        }
    }
    _orientationStructure = layoutStructureOf(blocks, rootBlock);
}

flowgraph_layout::Orientation FlowgraphEditor::orientationOf(const UiGraphBlock& block) const {
    const auto found = _orientedBlocks.find(block.blockUniqueName);
    return found == _orientedBlocks.end() ? flowgraph_layout::Orientation::leftToRight : found->second;
}

std::pair<std::vector<flowgraph_layout::Position>, std::vector<flowgraph_layout::Orientation>> FlowgraphEditor::layOut(std::span<UiGraphBlock* const> blocks, const UiGraphBlock& rootBlock, std::span<const float> previousY, std::span<const float> drawnY) {
    const ImVec2                    viewSize = ax::NodeEditor::GetScreenSize();
    const flowgraph_layout::Options options{.verticalPortClearance = LookAndFeel::instance().flowgraph.linkStrength, .packedWidthPerHeight = viewSize.x / std::max(1.f, viewSize.y - reservedBottomPixels())};

    struct PortLocation {
        std::size_t nodeIndex;
        float       y;
        float       directionY;
    };
    std::vector<flowgraph_layout::Size>                  nodeSizes;
    std::vector<flowgraph_layout::Frame>                 frames;
    std::unordered_map<const UiGraphPort*, PortLocation> portLocations;
    flowgraph_layout::Layout                             layout;
    // a second pass when interchangeable inputs moved to the ports nearest their sources, a third if that moved them again
    for (std::size_t pass = 0UZ; pass < 3UZ; ++pass) {
        nodeSizes.clear();
        frames.clear();
        portLocations.clear();
        for (std::size_t i = 0UZ; i < blocks.size(); ++i) {
            auto&      block     = *blocks[i];
            const auto blockSize = measuredNodeSize(block);
            nodeSizes.push_back({.width = components::uiControlConnectionLabelsWidth(*_graphModel, block) + blockSize.x, .height = blockSize.y});
            frames.push_back(frameOfBlock(block));
            const auto addPortLocations = [&](std::span<const UiGraphPort* const> orderedPorts, bool isInput) {
                const auto anchors = portAnchorsOfBlock(block, blockSize, isInput ? orderedPorts.size() : 0UZ, isInput ? 0UZ : orderedPorts.size());
                for (std::size_t port = 0UZ; port < orderedPorts.size(); ++port) {
                    const auto  anchor     = anchors ? std::optional((isInput ? anchors->inputs : anchors->outputs)[port]) : std::nullopt;
                    const float pivotY     = anchor ? anchor->position.y + anchor->direction.y * LookAndFeel::instance().flowgraph.pinWidth / 2.f : pinLocalPositionY(port, orderedPorts.size(), blockSize.y, 0.f); // where the link starts, see calculatePinDrawInfo()
                    const float directionY = anchor && std::abs(anchor->direction.y) > 1e-3f ? anchor->direction.y : 0.f;                                                                                           // a side port's, from an angle of 180°, is not exactly 0
                    portLocations.emplace(orderedPorts[port], PortLocation{i, pivotY, directionY});
                }
            };
            addPortLocations(orderedInputPorts(block), true);
            addPortLocations(displayedPorts(block, block.outputPorts()), false);
        }

        std::vector<flowgraph_layout::Edge> layoutEdges;
        layoutEdges.reserve(rootBlock.childEdges.size());
        for (const auto& edge : rootBlock.childEdges) {
            const auto source = portLocations.find(edge.edgeSourcePort);
            const auto target = portLocations.find(edge.edgeDestinationPort);
            if (source != portLocations.end() && target != portLocations.end()) {
                layoutEdges.push_back({.source = source->second.nodeIndex, .target = target->second.nodeIndex, .sourcePortY = source->second.y, .targetPortY = target->second.y, .sourceDirectionY = source->second.directionY, .targetDirectionY = target->second.directionY});
            }
        }
        layout                = flowgraph_layout::compute(nodeSizes, layoutEdges, options, previousY, frames);
        const auto& positions = layout.positions;
        if (pass == 2UZ) {
            break;
        }

        bool reordered = false;
        for (std::size_t i = 0UZ; i < blocks.size(); ++i) {
            UiGraphBlock& block = *blocks[i];
            if (!hasInterchangeableInputs(block)) {
                continue;
            }
            const auto                        inputs          = displayedPorts(block, block.inputPorts());
            const auto                        blockSize       = measuredNodeSize(block);
            const auto                        anchors         = portAnchorsOfBlock(block, blockSize, inputs.size(), 0UZ);
            const auto                        anchorAt        = [&](std::size_t port) { return anchors ? flowgraph_layout::Position{anchors->inputs[port].position.x, anchors->inputs[port].position.y} : flowgraph_layout::Position{0.f, pinLocalPositionY(port, inputs.size(), blockSize.y, 0.f)}; };
            const auto                        anchorPositions = std::views::iota(0UZ, inputs.size()) | std::views::transform(anchorAt) | std::ranges::to<std::vector>();
            std::vector<std::optional<float>> sourceY(inputs.size());
            for (const auto& edge : rootBlock.childEdges) {
                const auto input  = std::ranges::find(inputs, edge.edgeDestinationPort);
                const auto source = portLocations.find(edge.edgeSourcePort);
                if (input != inputs.end() && source != portLocations.end()) {
                    const std::size_t node                                    = source->second.nodeIndex;
                    sourceY[static_cast<std::size_t>(input - inputs.begin())] = (node < drawnY.size() && std::isfinite(drawnY[node]) ? drawnY[node] : positions[node].y) + source->second.y;
                }
            }
            auto order = flowgraph_layout::interchangeableInputOrder(anchorPositions, sourceY);
            if (auto& stored = _inputOrders[block.blockUniqueName]; stored != order) {
                stored    = std::move(order);
                reordered = true;
            }
        }
        if (!reordered) {
            break;
        }
    }
    return {std::move(layout.positions), std::move(layout.orientations)};
}

bool FlowgraphEditor::isEveryNodeMeasured(const UiGraphBlock& rootBlock) const {
    return std::ranges::all_of(nodeBlocks(rootBlock, showUiControlBlocks), [this](const UiGraphBlock* block) { return _measuredNodeSizes.contains(block->blockUniqueName); });
}

bool FlowgraphEditor::anyNodesOverlap(const UiGraphBlock& rootBlock) const {
    const auto rects = nodeBlocks(rootBlock, showUiControlBlocks) | std::views::transform([](const UiGraphBlock* block) {
        const auto   id       = ax::NodeEditor::NodeId(block);
        const ImVec2 position = ax::NodeEditor::GetNodePosition(id);
        return ImRect(position + ImVec2{1.f, 1.f}, position + ax::NodeEditor::GetNodeSize(id) - ImVec2{1.f, 1.f}); // touching is no overlap
    }) | std::ranges::to<std::vector>();
    for (std::size_t i = 0UZ; i < rects.size(); ++i) {
        for (std::size_t j = i + 1UZ; j < rects.size(); ++j) {
            if (rects[i].Overlaps(rects[j])) {
                return true;
            }
        }
    }
    return false;
}

float FlowgraphEditor::reservedBottomPixels() const { return showEditorControls || closeRequestedCallback ? calculateControlsBarHeight() + LookAndFeel::instance().flowgraph.controlsBarPadding : 0.f; }

void FlowgraphEditor::applyPinchZoom() {
    using Touch          = TouchHandler<>;
    auto*        context = imw::node_editor::toEditorContextInternal(_editorPtr);
    const ImRect canvas  = context->GetRect();
    if (!Touch::isTwoFingerGesture(std::chrono::system_clock::now()) || !canvas.Contains(Touch::gestureCentre)) {
        _pinch.reset();
        return;
    }
    const Pinch pinch    = Touch::currentPinch();
    const auto  previous = std::exchange(_pinch, pinch);
    if (!previous) {
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    } else if (previous->distance > 0.f && pinch.distance > 0.f) {
        const ImRect view = pinchedView(context->GetViewRect(), canvas, *previous, pinch, LookAndFeel::instance().flowgraph.minimumZoom, LookAndFeel::instance().flowgraph.maximumZoom);
        navigateWithoutMargin(view, view.GetSize(), 0.f);
    }
}

void FlowgraphEditor::applyOneFingerPan() {
    using Touch        = TouchHandler<>;
    const auto pressed = std::ranges::find(Touch::fingerPressed, true);
    if (Touch::nFingers != 1UZ || pressed == Touch::fingerPressed.end()) {
        _oneFingerPan.reset();
        return;
    }
    auto*        context = imw::node_editor::toEditorContextInternal(_editorPtr);
    const ImRect canvas  = context->GetRect();
    const ImVec2 finger  = Touch::fingerPos[static_cast<std::size_t>(std::distance(Touch::fingerPressed.begin(), pressed))];
    if (!_oneFingerPan) {
        const bool pressedOnEmptyCanvas = canvas.Contains(finger) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ax::NodeEditor::GetHoveredNode().Get() == 0 && ax::NodeEditor::GetHoveredPin().Get() == 0 && ax::NodeEditor::GetHoveredLink().Get() == 0;
        _oneFingerPan                   = OneFingerPan{.canvasPointUnderFinger = ax::NodeEditor::ScreenToCanvas(finger), .pressedAt = finger, .pressedOnEmptyCanvas = pressedOnEmptyCanvas};
        return;
    }
    if (!_oneFingerPan->pressedOnEmptyCanvas) {
        return;
    }
    if (!_oneFingerPan->dragging) {
        const ImVec2 moved = finger - _oneFingerPan->pressedAt;
        if (std::hypot(moved.x, moved.y) <= ImGui::GetIO().MouseDragThreshold) {
            return;
        }
        _oneFingerPan->dragging  = true;
        Touch::gestureDragActive = true;
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    }
    const ImVec2 viewSize = context->GetViewRect().GetSize();
    const ImVec2 position = _oneFingerPan->canvasPointUnderFinger - (finger - canvas.Min) * (viewSize.x / canvas.GetWidth());
    navigateWithoutMargin(ImRect(position, position + viewSize), viewSize, 0.f);
}

ImVec2 FlowgraphEditor::measuredNodeSize(const UiGraphBlock& block) const {
    const auto measured = _measuredNodeSizes.find(block.blockUniqueName);
    return measured != _measuredNodeSizes.end() ? measured->second : ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(std::addressof(block)));
}

void FlowgraphEditor::fitIntoView(const UiGraphBlock& rootBlock) const {
    const std::vector<UiGraphBlock*> blocks        = nodeBlocks(rootBlock, showUiControlBlocks);
    const std::vector<UiGraphBlock*> controlBlocks = showUiControlBlocks ? uiControlBlocks(*_graphModel) : std::vector<UiGraphBlock*>{};
    if (blocks.empty() && controlBlocks.empty()) {
        return;
    }
    ImRect     bounds(ImVec2(std::numeric_limits<float>::max(), std::numeric_limits<float>::max()), ImVec2(std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()));
    const auto addNode = [this, &bounds](const UiGraphBlock* block, float margin) {
        const auto blockId  = ax::NodeEditor::NodeId(block);
        const auto position = ax::NodeEditor::GetNodePosition(blockId);
        bounds.Add(ImRect(position - ImVec2{margin + components::uiControlConnectionLabelsWidth(*_graphModel, *block), margin}, position + measuredNodeSize(*block) + ImVec2{margin, margin + components::uiControlTargetListHeight(*block)}));
    };
    std::ranges::for_each(blocks, [&addNode](const UiGraphBlock* block) { addNode(block, 0.f); });
    std::ranges::for_each(controlBlocks, [&addNode](const UiGraphBlock* block) { addNode(block, LookAndFeel::instance().flowgraph.uiControlRegionGap); });

    if (_keepViewIfShown) {
        const auto* context = imw::node_editor::toEditorContextInternal(_editorPtr);
        ImRect      shown   = context->GetViewRect();
        shown.Max.y -= reservedBottomPixels() * shown.GetHeight() / std::max(1.f, context->GetRect().GetHeight());
        if (shown.Contains(bounds)) {
            return;
        }
    }
    const ImVec2 viewSize      = ax::NodeEditor::GetScreenSize();
    const float  usableHeight  = std::max(1.f, viewSize.y - reservedBottomPixels());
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
    const ImVec2 size     = measuredNodeSize(block);

    const ImVec2 viewSize = ax::NodeEditor::GetScreenSize();
    const ImVec2 centre   = position + size * 0.5f;
    navigateWithoutMargin(ImRect(centre - viewSize * 0.5f, centre + viewSize * 0.5f), viewSize);
}

void FlowgraphEditor::requestBlockDeletion(const std::string& blockName) {
    const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(blockName).block;
    if (auto owner = block ? ownersFor(*block) : std::nullopt) {
        _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kRemoveBlock, {{gr::message::key::kUniqueName, blockName}}));
    }
}

void FlowgraphEditor::requestBlocksGrouping(std::string graphType, const std::vector<std::string>& uniqueNames) {
    if (auto owner = ownersForRoot()) {
        gr::Tensor<gr::pmt::Value> names(gr::extents_from, {uniqueNames.size()});
        for (std::size_t i = 0; i < uniqueNames.size(); ++i) {
            names[i] = uniqueNames[i];
        }

        _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kGroupBlocks, {{gr::message::key::kType, std::move(graphType)}, {gr::message::key::kUniqueNames, std::move(names)}}));
    }
}

void FlowgraphEditor::requestBlocksUngrouping(const std::string& uniqueName) {
    const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block;
    if (auto owner = block ? ownersFor(*block) : std::nullopt) {
        _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kUngroupBlocks, {{gr::message::key::kUniqueName, uniqueName}}));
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
        {{gr::message::key::kUniqueName, request.uniqueBlockName}, {gr::message::key::kPortDirection, request.portDirection}, {gr::message::key::kPortName, request.portName}, {gr::message::key::kExportedName, request.exportedName}, {gr::message::key::kExportFlag, request.exportFlag}});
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
    const UiGraphBlock* destinationBlock = edge.getBlock(UiGraphPort::Role::Destination);
    if (!destinationBlock || !destinationBlock->parentBlock) {
        return;
    }
    if (auto owner = ownersFor(*destinationBlock)) {
        _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kRemoveEdge, {{gr::message::key::kDestinationBlock, destinationBlock->blockUniqueName}, {gr::message::key::kDestinationPort, edge.edgeDestinationPort->portName}}));
    }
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
void sendEmplaceBlockMessage(UiGraphModel& graphModel, const SchedulerGraphPair& owner, std::string type) { //
    graphModel.sendMessage(toScheduler(owner, gr::scheduler::property::kEmplaceBlock, {{gr::message::key::kType, type}, {gr::message::key::kProperties, gr::property_map{{"name", graphModel.nameRegistry.ensureNameIsUnique(type)}}}}));
}

void emplaceTypeIntoGraphOfEditor(const FlowgraphEditor& editor, std::string type) {
    if (auto owner = editor.ownersForRoot()) {
        sendEmplaceBlockMessage(*editor.graphModel(), *owner, std::move(type));
    }
}

[[nodiscard]] std::optional<AddToGraphPopupMode> drawAddPopupModeSelector(std::span<const AddToGraphPopupMode> kinds, std::optional<AddToGraphPopupMode> selectedKind) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Add:");
    ImGui::SameLine();
    const std::vector<const char*>   labels        = kinds | std::views::transform(addPopupModeLabel) | std::ranges::to<std::vector>();
    const std::optional<std::size_t> selectedIndex = selectedKind.transform([kinds](AddToGraphPopupMode kind) { return static_cast<std::size_t>(std::ranges::distance(kinds.begin(), std::ranges::find(kinds, kind))); });
    return segmentedButton(detail::kAddPopupModeButtonsId, labels, selectedIndex).transform([kinds](std::size_t clickedIndex) { return kinds[clickedIndex]; });
}
} // namespace

FlowgraphPage::~FlowgraphPage() = default;

void FlowgraphPage::reset() {
    _editors.clear();
    _graphPreviews.closeAll();
}

void FlowgraphPage::updateGraphPreviews(std::chrono::steady_clock::time_point now) {
    if (_graphModel == nullptr || _dashboard == nullptr) {
        return;
    }
    if (!areGraphPreviewsEnabled() || now - _graphPreviewsLastShown > std::chrono::duration<float>(LookAndFeel::instance().flowgraph.graphPreviewRemovalDelaySeconds)) {
        _graphPreviews.closeAll();
    }
    _graphPreviews.update(*_graphModel, _dashboard->blockRegistry);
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

    editor.openAddToGraphPopupCallback = [] { ImGui::OpenPopup(detail::kAddToGraphPopupName); };

    // owned by the editor: the reference stays valid
    editor.openGroupBlocksSelectorCallback = [this, &editor](std::vector<std::string> uniqueNames) {
        _newBlockSelector.data = editor.graphModel()->knownSchedulerTypes;
        _newBlockSelector.open([&editor, uniqueNames = std::move(uniqueNames)](std::string graphType) { //
            editor.requestBlocksGrouping(std::move(graphType), uniqueNames);
        });
    };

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

void FlowgraphPage::drawLocalNodeEditor(ImVec2 size) {
    if (!_editors.empty()) {
        drawNodeEditorTab(size);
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

void FlowgraphPage::drawNodeEditorTab(ImVec2 contentSize) {
    auto         contentTopLeft       = ImGui::GetCursorPos();
    const ImVec2 contentScreenTopLeft = ImGui::GetCursorScreenPos();

    FlowgraphEditor::GraphPreviewDockResult graphPreviewDock; // drawn first: hovering a docked preview highlights its block
    if (currentEditor().showsGraphPreviewDock()) {
        const auto& flowgraph              = LookAndFeel::instance().flowgraph;
        const float landscapeGrowth        = gAppState.compact && contentSize.x > contentSize.y ? flowgraph.compactLandscapeDockGrowth : 1.f;
        const float maxDockHeight          = gAppState.compact ? contentSize.y * flowgraph.compactDockMaxHeightFraction * landscapeGrowth : contentSize.y;
        const float graphPreviewDockHeight = std::min(flowgraph.graphPreviewDockHeight * landscapeGrowth, maxDockHeight);
        contentSize.y -= graphPreviewDockHeight;
        imw::PushCursorPosition cursorAboveDock; // the dock would leave the cursor below itself, past the end of the page
        graphPreviewDock = currentEditor().drawGraphPreviewDock(contentScreenTopLeft + ImVec2{0.f, contentSize.y}, ImVec2{contentSize.x, graphPreviewDockHeight});
    }

    std::size_t level = 0UZ;
    for (auto& editor : _editors) {
        if (level != 0) {
            const float levelPadding = LookAndFeel::instance().flowgraph.nestedEditorInset;
            contentTopLeft += ImVec2(levelPadding, levelPadding);
            contentSize -= ImVec2(2 * levelPadding, 2 * levelPadding);
        }

        if (&editor == &_editors.back()) {
            editor.draw(contentTopLeft, contentSize, graphPreviewDock);

            drawAddToGraphPopup(editor);
            _newBlockSelector.draw();
        }
        level++;
    }

    if (graphPreviewDock.drawResult && graphPreviewDock.drawResult->interaction.action == GraphPreviewInteraction::Action::DoubleClicked) {
        if (const GraphPreview* preview = _graphPreviews.findPreviewWithId(graphPreviewDock.drawResult->previewId)) {
            jumpViewToBlock(preview->targetBlockUniqueName);
        }
    }
}

void FlowgraphPage::drawAddToGraphPopup(const FlowgraphEditor& editor) {
    const float margin = LookAndFeel::instance().flowgraph.addToGraphPopupMargin;
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize - ImVec2{2.f * margin, 2.f * margin}, ImGuiCond_Once);
    auto popup = Popup(detail::kAddToGraphPopupName, PopupOptions{.flags = PopupFlags::WantsExclusiveFocus | PopupFlags::Modal | PopupFlags::WantsMaxSize, .desktopWindowFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse});
    if (!popup) {
        return;
    }

    const std::optional<AddToGraphPopupMode> selectedKind = selectedAddPopupModeOfEditor(editor);
    if (const std::optional<AddToGraphPopupMode> clickedKind = drawAddPopupModeSelector(availableAddPopupModesForGraphOfEditor(editor), selectedKind)) {
        _lastChosenAddToGraphPopupMode = *clickedKind;
    }

    const AddToGraphSelection selection = [this, &editor, selectedKind] {
        if (!selectedKind) {
            return AddToGraphSelection{};
        }
        imw::Child contents(addPopupModeLabel(*selectedKind), ImVec2{0.f, -(ImGui::GetStyle().ItemSpacing.y + components::dialogButtonsHeight())}, ImGuiChildFlags_None, ImGuiWindowFlags_None);
        return drawAddToGraphContentsAndReturnSelection(editor, *selectedKind);
    }();
    if (components::dialogButtons(!selection.isEmpty(), "Add") != components::DialogButton::Ok) {
        return;
    }
    if (selection.type) {
        emplaceTypeIntoGraphOfEditor(editor, *selection.type);
    }
    for (const SignalData& remoteSignal : selection.remoteSignals) {
        _dashboard->addRemoteSignal(remoteSignal);
    }
}

FlowgraphPage::AddToGraphSelection FlowgraphPage::drawAddToGraphContentsAndReturnSelection(const FlowgraphEditor& editor, AddToGraphPopupMode kind) {
    using enum AddToGraphPopupMode;
    switch (kind) {
    case Block: return {.type = _addBlockSelector.drawContentsAndReturnSelectedType(editor.graphModel()->knownBlockTypes), .remoteSignals = {}};
    case Subgraph: return {.type = _addSubGraphSelector.drawContentsAndReturnSelectedType(editor.graphModel()->knownSchedulerTypes), .remoteSignals = {}};
    case RemoteSignal: return {.type = std::nullopt, .remoteSignals = drawAddRemoteSignalContentsAndReturnSelection()};
    }
    std::unreachable();
}

std::span<const AddToGraphPopupMode> FlowgraphPage::availableAddPopupModesForGraphOfEditor(const FlowgraphEditor& editor) const {
    using enum AddToGraphPopupMode;
    static constexpr std::array kModesWithRemoteSignal{Block, Subgraph, RemoteSignal};
    static constexpr std::array kModesWithoutRemoteSignal{Block, Subgraph};
    return canAddRemoteSignalsToGraphOfEditor(editor) ? std::span<const AddToGraphPopupMode>{kModesWithRemoteSignal} : std::span{kModesWithoutRemoteSignal};
}

std::optional<AddToGraphPopupMode> FlowgraphPage::selectedAddPopupModeOfEditor(const FlowgraphEditor& editor) const {
    if (!_lastChosenAddToGraphPopupMode || !std::ranges::contains(availableAddPopupModesForGraphOfEditor(editor), *_lastChosenAddToGraphPopupMode)) {
        return std::nullopt;
    }
    return _lastChosenAddToGraphPopupMode;
}

std::vector<SignalData> FlowgraphPage::drawAddRemoteSignalContentsAndReturnSelection() {
    if (!_remoteSignalSelector && !_remoteSignalSelectorCreationError) {
        try {
            _remoteSignalSelector = std::make_unique<SignalSelector>(*_graphModel);
        } catch (const std::exception& error) {
            _remoteSignalSelectorCreationError = std::format("Failed to open signal selector: {}", error.what());
        }
    }
    if (!_remoteSignalSelector) {
        ImGui::TextUnformatted(_remoteSignalSelectorCreationError.value_or("").c_str());
        return {};
    }
    return _remoteSignalSelector->drawSignalSelector();
}

void FlowgraphPage::jumpViewToBlock(std::string_view blockUniqueName) {
    const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(blockUniqueName).block;
    if (block == nullptr || block->parentBlock == nullptr) {
        return;
    }

    std::vector<UiGraphBlock*> enclosingGraphsInnermostFirst;
    for (UiGraphBlock* graph = block->parentBlock; graph != nullptr; graph = graph->parentBlock) {
        enclosingGraphsInnermostFirst.push_back(graph);
    }
    while (_editors.size() > 1UZ && !std::ranges::contains(enclosingGraphsInnermostFirst, currentEditor().rootBlock())) {
        popEditor();
    }
    const auto currentRoot = std::ranges::find(enclosingGraphsInnermostFirst, currentEditor().rootBlock());
    if (currentRoot == enclosingGraphsInnermostFirst.end()) {
        return;
    }
    for (UiGraphBlock* subgraph : std::ranges::subrange(enclosingGraphsInnermostFirst.begin(), currentRoot) | std::views::reverse) {
        // an editor of a scheduler block has the graph of the scheduler as its root
        if (currentEditor().rootBlock() != subgraph) {
            pushEditor(subgraph->blockUniqueName, *_graphModel, subgraph);
        }
    }
    currentEditor().requestFocusOnBlock(std::string(blockUniqueName));
}

void FlowgraphPage::requestLocalYamlRefresh() {
    if (!_editors.empty()) {
        if (auto owner = _editors.front().ownersForRoot()) {
            _graphModel->send(gr::message::Command::Get, owner->scheduler, gr::scheduler::property::kGraphGRC);
        }
    }
}

void FlowgraphPage::drawLocalYamlTab(const ImRect& rect) {
    if (textButton("Reset")) {
        requestLocalYamlRefresh();
    }

    ImGui::SameLine();
    if (textButton("Apply")) {
        if (requestApplyGraph) {
            requestApplyGraph(_graphModel->localFlowgraphGrc);
        } else if (auto owner = _editors.front().ownersForRoot()) {
            _graphModel->send(gr::message::Command::Set, owner->scheduler, gr::scheduler::property::kGraphGRC, {{gr::message::key::kYaml, _graphModel->localFlowgraphGrc}});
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

    ImGui::InputTextMultiline("##grc", &_graphModel->localFlowgraphGrc, rect.Max - ImGui::GetCursorScreenPos());
}

namespace {

constexpr const char* kLocalTabLabel     = "Local";
constexpr const char* kLocalYamlTabLabel = "Local - YAML";

} // namespace

void FlowgraphPage::drawWidgetOfPageLayout(std::string_view widget, const ImRect& rect) {
    using enum Tab;
    ImGui::SetCursorScreenPos(rect.Min);
    if (widget == "flowgraphLocalTab" && tabButton(kLocalTabLabel, _selectedTab == LocalGraph, rect.GetSize())) {
        _selectedTab = LocalGraph;
    } else if (widget == "flowgraphYamlTab" && tabButton(kLocalYamlTabLabel, _selectedTab == LocalYaml, rect.GetSize())) {
        if (_selectedTab != LocalYaml) {
            requestLocalYamlRefresh();
        }
        _selectedTab = LocalYaml;
    } else if (widget == "flowgraphTabContents") {
        switch (_selectedTab) {
        case LocalGraph: drawLocalNodeEditor(rect.GetSize()); break;
        case LocalYaml: drawLocalYamlTab(rect); break;
        }
    }
}

void FlowgraphPage::draw() noexcept {
    if (_graphModel == nullptr) {
        return;
    }
    _graphPreviewsLastShown = std::chrono::steady_clock::now();
    updateGraphPreviews(_graphPreviewsLastShown);

    if (!showEditorControls) {
        drawLocalNodeEditor(ImGui::GetContentRegionAvail());
        return;
    }

    const ImRect                 root(ImGui::GetCursorScreenPos(), ImGui::GetCursorScreenPos() + ImGui::GetContentRegionAvail());
    const layout::PreferredSizes preferredSizes{
        {"flowgraphLocalTab", {.size = calculateTabButtonPreferredSize(kLocalTabLabel), .widthPerHeight = 0.f}},
        {"flowgraphYamlTab", {.size = calculateTabButtonPreferredSize(kLocalYamlTabLabel), .widthPerHeight = 0.f}},
    };
    components::LayoutOfTheme&           layouts    = components::themeLayouts().flowgraphPage;
    const components::LayoutAndPlacement pageLayout = layouts.place(layouts.layout(), {}, root, preferredSizes);
    components::drawPlacedLayout(pageLayout.svgLayout, pageLayout.placed, [this, &pageLayout](std::size_t node, const ImRect& rect) { drawWidgetOfPageLayout(pageLayout.svgLayout.nodes[node].widget, rect); });
}

} // namespace gr::od
