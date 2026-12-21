#include "Node.hpp"

#include "../common/LookAndFeel.hpp"
#include "LcarsOutline.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <initializer_list>
#include <utility>
#include <vector>

namespace gr::od {

namespace {

[[nodiscard]] float calculateOutlinedNodeSidePadding() { return LookAndFeel::instance().flowgraph.nodeOutlineSideBandThickness + LookAndFeel::instance().flowgraph.nodeOutlineInnerPadding; }

struct OutlinedNodeAppearance {
    float growth = 0.f;
    ImU32 sidesAndBottomBand;
    ImU32 topBand;
};

[[nodiscard]] OutlinedNodeAppearance calculateOutlinedNodeAppearance(ax::NodeEditor::NodeId nodeId, const NodeOutline& outline) {
    const auto&    flowgraph = LookAndFeel::instance().flowgraph;
    const Palette& palette   = LookAndFeel::instance().palette();
    const bool     selected  = ax::NodeEditor::IsNodeSelected(nodeId);
    if (selected || ax::NodeEditor::GetHoveredNode() == nodeId) {
        const ImU32 color = ImGui::GetColorU32(selected ? palette.flowgraph.nodeBorderSelected : palette.flowgraph.nodeBorderHovered);
        return OutlinedNodeAppearance{.growth = selected ? flowgraph.nodeOutlineSelectedGrowth : flowgraph.nodeOutlineHoveredGrowth, .sidesAndBottomBand = color, .topBand = color};
    }
    const ImVec4& sidesColor   = outline.isGroup ? palette.highlights[1] : palette.highlights[0];
    const ImVec4& topBandColor = outline.isGroup ? palette.highlights[0] : palette.highlights[1];
    return OutlinedNodeAppearance{.growth = 0.f, .sidesAndBottomBand = ImGui::GetColorU32(outline.deviceColor.value_or(sidesColor)), .topBand = ImGui::GetColorU32(topBandColor)};
}

} // namespace

void applyNodeStyle(ax::NodeEditor::Style& style) {
    using enum ax::NodeEditor::StyleColor;
    const auto&    flowgraph               = LookAndFeel::instance().flowgraph;
    const Palette& palette                 = LookAndFeel::instance().palette();
    style.NodeRounding                     = flowgraph.nodeRounding;
    style.Colors[StyleColor_NodeBorder]    = palette.flowgraph.nodeBorder;
    style.Colors[StyleColor_HovNodeBorder] = palette.flowgraph.nodeBorderHovered;
    style.Colors[StyleColor_SelNodeBorder] = palette.flowgraph.nodeBorderSelected;

    if (!LookAndFeel::instance().flowgraph.bandOutlines) {
        const ax::NodeEditor::Style nodeEditorDefaults;
        style.NodePadding               = ImVec4{flowgraph.nodePadding, flowgraph.nodePadding, flowgraph.nodePadding, flowgraph.nodePadding};
        style.NodeBorderWidth           = flowgraph.nodeBorderWidth;
        style.HoveredNodeBorderWidth    = nodeEditorDefaults.HoveredNodeBorderWidth;
        style.SelectedNodeBorderWidth   = nodeEditorDefaults.SelectedNodeBorderWidth;
        style.Colors[StyleColor_NodeBg] = palette.flowgraph.nodeBackground;
        return;
    }
    // the outline lies inside the padding
    const float sides = calculateOutlinedNodeSidePadding();
    const float edges = flowgraph.nodeOutlineEdgeBandThickness + flowgraph.nodeOutlineInnerPadding;
    style.NodePadding = ImVec4{sides, edges, sides + flowgraph.nodeOutlineMenuButtonSize, edges};
    // the node editor's border would cross the gaps around the ports: the outline is the node's border
    style.NodeBorderWidth         = 0.f;
    style.HoveredNodeBorderWidth  = 0.f;
    style.SelectedNodeBorderWidth = 0.f;
    // the outline draws the inside of the node, which leaves the gaps around the ports transparent
    style.Colors[StyleColor_NodeBg] = ImVec4{};
}

void drawNodeTitle(std::string_view title) {
    // less padding at the top: the font has empty space above its glyphs
    ImGui::SetCursorScreenPos(ImGui::GetCursorScreenPos() - ImVec2{0.f, ImGui::GetFontBaked()->FindGlyph('H')->Y0});
    ImGui::TextUnformatted(title.data(), title.data() + title.size());
    if (LookAndFeel::instance().flowgraph.bandOutlines) {
        return;
    }
    const float menuButtonWidthInsideNode = -components::nodeMenuButtonRect(ImVec2{}).Min.x;
    const float titleRightPadding         = std::max(0.f, menuButtonWidthInsideNode - ax::NodeEditor::GetStyle().NodePadding.z) + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SameLine(0.f, 0.f);
    ImGui::Dummy(ImVec2{titleRightPadding, 0.f});
}

components::OverlayButtonState drawNodeMenuButton(const char* buttonId, const ImRect& node) {
    if (!LookAndFeel::instance().flowgraph.bandOutlines) {
        return components::drawMenuButton(buttonId, components::nodeMenuButtonRect(node.GetTR()));
    }
    const ImVec4& padding = ax::NodeEditor::GetStyle().NodePadding;
    const float   side    = padding.z - calculateOutlinedNodeSidePadding();
    const ImVec2  topRight{node.Max.x - calculateOutlinedNodeSidePadding(), node.Min.y + padding.y};
    return components::drawMenuButton(buttonId, ImRect{ImVec2{topRight.x - side, topRight.y}, ImVec2{topRight.x, topRight.y + side}});
}

void drawNodeHighlightFrame(ax::NodeEditor::NodeId nodeId, const ImRect& node) {
    if (LookAndFeel::instance().flowgraph.bandOutlines) {
        return;
    }
    const bool selected = ax::NodeEditor::IsNodeSelected(nodeId);
    if (!selected && ax::NodeEditor::GetHoveredNode() != nodeId) {
        return;
    }
    const Palette&              palette = LookAndFeel::instance().palette();
    const ax::NodeEditor::Style nodeEditorDefaults;
    const float                 width  = selected ? nodeEditorDefaults.SelectedNodeBorderWidth : nodeEditorDefaults.HoveredNodeBorderWidth;
    const float                 offset = selected ? nodeEditorDefaults.SelectedNodeBorderOffset : nodeEditorDefaults.HoverNodeBorderOffset;
    ax::NodeEditor::GetNodeBackgroundDrawList(nodeId)->AddRect(node.Min - ImVec2{offset, offset}, node.Max + ImVec2{offset, offset}, ImGui::GetColorU32(selected ? palette.flowgraph.nodeBorderSelected : palette.flowgraph.nodeBorderHovered), std::max(0.f, LookAndFeel::instance().flowgraph.nodeRounding + offset), ImDrawFlags_None, width);
}

float highlightedBorderWidth(ax::NodeEditor::NodeId nodeId, float borderWidth) {
    const ax::NodeEditor::Style nodeEditorDefaults;
    if (ax::NodeEditor::IsNodeSelected(nodeId)) {
        return std::max(borderWidth, nodeEditorDefaults.SelectedNodeBorderWidth);
    }
    return ax::NodeEditor::GetHoveredNode() == nodeId ? std::max(borderWidth, nodeEditorDefaults.HoveredNodeBorderWidth) : borderWidth;
}

void drawNodeOutline(ax::NodeEditor::NodeId nodeId, const NodeOutline& outline) {
    if (!LookAndFeel::instance().flowgraph.bandOutlines) {
        return;
    }
    const auto&                  flowgraph  = LookAndFeel::instance().flowgraph;
    const OutlinedNodeAppearance appearance = calculateOutlinedNodeAppearance(nodeId, outline);
    const float                  growth     = appearance.growth;
    const ImVec2                 position   = ax::NodeEditor::GetNodePosition(nodeId);
    const ImRect                 node(position, position + ax::NodeEditor::GetNodeSize(nodeId));
    const ImRect                 outer{node.Min - ImVec2{growth, growth}, node.Max + ImVec2{growth, growth}};
    const lcars::Outline         outlinedNode{
                .outer             = outer,
                .sideBandThickness = flowgraph.nodeOutlineSideBandThickness + growth,
                .edgeBandThickness = flowgraph.nodeOutlineEdgeBandThickness + growth,
                .outerRounding     = flowgraph.nodeRounding + growth,
                .innerRounding     = flowgraph.nodeOutlineInnerRounding,
    };
    const auto [leftSide, middle, rightSide] = lcars::regionsOfThreeSegmentsAlongAxis(outer, ImGuiAxis_X, flowgraph.nodeOutlineMiddleFraction, flowgraph.outlineSegmentGap);
    std::vector<ImRect> leftGaps(outline.inputPortRects.begin(), outline.inputPortRects.end());
    if (outline.incomingConnectionIndicatorsRect) {
        leftGaps.push_back(*outline.incomingConnectionIndicatorsRect);
    }

    std::vector<lcars::Segment> segments;
    for (const ImRect& region : lcars::regionsOfColumnBetweenGaps(leftSide, leftGaps, flowgraph.nodeOutlinePortGap)) {
        segments.push_back(lcars::Segment{.region = region, .color = appearance.sidesAndBottomBand});
    }
    for (const ImRect& region : lcars::regionsOfColumnBetweenGaps(rightSide, outline.outputPortRects, flowgraph.nodeOutlinePortGap)) {
        segments.push_back(lcars::Segment{.region = region, .color = appearance.sidesAndBottomBand});
    }
    segments.push_back(lcars::Segment{.region = lcars::makeRectPixelAligned(ImRect{middle.Min, ImVec2{middle.Max.x, outer.Min.y + outlinedNode.edgeBandThickness}}), .color = appearance.topBand});
    segments.push_back(lcars::Segment{.region = lcars::makeRectPixelAligned(ImRect{ImVec2{middle.Min.x, outer.Max.y - outlinedNode.edgeBandThickness}, middle.Max}), .color = appearance.sidesAndBottomBand});

    ImDrawList*  drawList = ax::NodeEditor::GetNodeBackgroundDrawList(nodeId);
    const ImRect inside   = outlinedNode.inner();
    drawList->AddRectFilled(inside.Min, inside.Max, ImGui::GetColorU32(LookAndFeel::instance().palette().flowgraph.nodeBackground)); // its corners lie under the rounded inner corners of the bands
    lcars::drawOutline(drawList, outlinedNode, segments);
}

} // namespace gr::od
