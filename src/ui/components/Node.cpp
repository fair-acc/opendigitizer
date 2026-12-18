#include "Node.hpp"

#include "../common/LookAndFeel.hpp"
#include "LcarsOutline.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <vector>

namespace gr::od {

namespace {

/// the padding between the node's edge and its contents on the sides, not counting the column of the menu button
[[nodiscard]] float calculateOutlinedNodeSidePadding() { return LookAndFeel::instance().flowgraph.nodeOutlineSideBand + LookAndFeel::instance().flowgraph.nodeOutlineInnerPadding; }

struct OutlinedNodeAppearance {
    float growth = 0.f; // how far the outline reaches beyond the node on each side
    ImU32 sidesAndBottomBand;
    ImU32 topBand;
};

[[nodiscard]] OutlinedNodeAppearance calculateOutlinedNodeAppearance(ax::NodeEditor::NodeId nodeId, const NodeOutline& outline) {
    const auto&    flowgraph = LookAndFeel::instance().flowgraph;
    const Palette& palette   = LookAndFeel::instance().palette();
    if (ax::NodeEditor::IsNodeSelected(nodeId)) {
        const ImU32 color = ImGui::GetColorU32(palette.flowgraphNodeBorderSelected);
        return OutlinedNodeAppearance{.growth = flowgraph.nodeOutlineSelectedGrowth, .sidesAndBottomBand = color, .topBand = color};
    }
    if (ax::NodeEditor::GetHoveredNode() == nodeId) {
        const ImU32 color = ImGui::GetColorU32(palette.flowgraphNodeBorderHovered);
        return OutlinedNodeAppearance{.growth = flowgraph.nodeOutlineHoveredGrowth, .sidesAndBottomBand = color, .topBand = color};
    }
    // a sub-graph swaps the two colors, and a block on a device takes the device's color for its sides
    const ImVec4& sidesColor   = outline.isGroup ? palette.highlight02 : palette.highlight01;
    const ImVec4& topBandColor = outline.isGroup ? palette.highlight01 : palette.highlight02;
    return OutlinedNodeAppearance{.growth = 0.f, .sidesAndBottomBand = ImGui::GetColorU32(outline.deviceColor.value_or(sidesColor)), .topBand = ImGui::GetColorU32(topBandColor)};
}

} // namespace

void applyNodeStyle(ax::NodeEditor::Style& style) {
    using enum ax::NodeEditor::StyleColor;
    const auto&    flowgraph               = LookAndFeel::instance().flowgraph;
    const Palette& palette                 = LookAndFeel::instance().palette();
    style.NodeRounding                     = flowgraph.nodeRounding;
    style.Colors[StyleColor_NodeBorder]    = palette.flowgraphNodeBorder;
    style.Colors[StyleColor_HovNodeBorder] = palette.flowgraphNodeBorderHovered;
    style.Colors[StyleColor_SelNodeBorder] = palette.flowgraphNodeBorderSelected;

    if (!LookAndFeel::instance().isLcars) {
        const ax::NodeEditor::Style nodeEditorDefaults;
        style.NodePadding               = ImVec4{flowgraph.nodePadding, flowgraph.nodePadding, flowgraph.nodePadding, flowgraph.nodePadding};
        style.NodeBorderWidth           = flowgraph.nodeBorderWidth;
        style.HoveredNodeBorderWidth    = nodeEditorDefaults.HoveredNodeBorderWidth;
        style.SelectedNodeBorderWidth   = nodeEditorDefaults.SelectedNodeBorderWidth;
        style.Colors[StyleColor_NodeBg] = palette.flowgraphNodeBg;
        return;
    }
    // the outline lies inside the padding
    const float sides = calculateOutlinedNodeSidePadding();
    const float edges = flowgraph.nodeOutlineEdgeBand + flowgraph.nodeOutlineInnerPadding;
    // the menu button has a column of its own, which the contents do not reach into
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
    if (LookAndFeel::instance().isLcars) {
        return; // the menu button has a column of its own
    }
    const float menuButtonWidthInsideNode = -components::nodeMenuButtonRect(ImVec2{}).Min.x;
    const float titleRightPadding         = std::max(0.f, menuButtonWidthInsideNode - ax::NodeEditor::GetStyle().NodePadding.z) + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SameLine(0.f, 0.f);
    ImGui::Dummy(ImVec2{titleRightPadding, 0.f});
}

components::OverlayButtonState drawNodeMenuButton(const char* buttonId, const ImRect& node) {
    if (!LookAndFeel::instance().isLcars) {
        return components::drawMenuButton(buttonId, components::nodeMenuButtonRect(node.GetTR()));
    }
    // in the column right of the contents, at their top
    const ImVec4& padding = ax::NodeEditor::GetStyle().NodePadding;
    const float   side    = padding.z - calculateOutlinedNodeSidePadding();
    const ImVec2  topRight{node.Max.x - calculateOutlinedNodeSidePadding(), node.Min.y + padding.y};
    return components::drawMenuButton(buttonId, ImRect{ImVec2{topRight.x - side, topRight.y}, ImVec2{topRight.x, topRight.y + side}});
}

void drawNodeOutline(ax::NodeEditor::NodeId nodeId, const NodeOutline& outline) {
    if (!LookAndFeel::instance().isLcars) {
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
                .sideBandThickness = flowgraph.nodeOutlineSideBand + growth,
                .edgeBandThickness = flowgraph.nodeOutlineEdgeBand + growth,
                .outerRounding     = flowgraph.nodeRounding + growth,
                .innerRounding     = flowgraph.nodeOutlineInnerRounding,
    };
    // the segments of each side take the corners and reach along the top and the bottom band up to their middle segments;
    // they are cut where the ports and the notches of connected UI controls are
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
    drawList->AddRectFilled(inside.Min, inside.Max, ImGui::GetColorU32(LookAndFeel::instance().palette().flowgraphNodeBg)); // its corners lie under the rounded inner corners of the bands
    lcars::drawOutline(drawList, outlinedNode, segments);
}

} // namespace gr::od
