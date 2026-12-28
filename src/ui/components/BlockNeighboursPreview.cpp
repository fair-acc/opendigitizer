#include "BlockNeighboursPreview.hpp"
#include "../GraphModel.hpp"
#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "Block.hpp"
#include "BlockOutline.hpp"
#include "BlockShape.hpp"
#include "DataTypeStyle.hpp"
#include "StyledWidgets.hpp"

#include <imgui.h>
#include <ranges>
#include <string>

namespace gr::od::components {

struct ScaleFont {
    ImFont* const font;
    const float   originalScale;

    explicit ScaleFont(float scale) : font(ImGui::GetFont()), originalScale(font->Scale) {
        font->Scale = scale;
        ImGui::PushFont(font);
    }
    ~ScaleFont() {
        font->Scale = originalScale;
        ImGui::PopFont();
    }

    ScaleFont(const ScaleFont&)            = delete;
    ScaleFont& operator=(const ScaleFont&) = delete;
    ScaleFont(ScaleFont&&)                 = delete;
    ScaleFont& operator=(ScaleFont&&)      = delete;
};

std::string_view shortBlockTitle(std::string_view title) {
    // the Source and Sink suffixes follow from the context

    static constexpr std::string_view kSuffixes[] = {"Source", "Sink"};

    for (auto suffix : kSuffixes) {
        if (title.ends_with(suffix)) {
            return title.substr(0, title.size() - suffix.size());
        }
    }

    return title;
}

std::set<UiGraphPort*> portsForBlock(UiGraphBlock& block, UiGraphModel& model, gr::PortDirection portDirection) {

    auto edges = model.rootBlock.childEdges | std::views::filter([&](const auto& edge) {
        if (!edge.edgeSourcePort || !edge.edgeDestinationPort) {
            return false;
        }

        if (portDirection == gr::PortDirection::INPUT) {
            return edge.edgeDestinationPort->ownerBlock == &block;
        } else {
            return edge.edgeSourcePort->ownerBlock == &block;
        }
    });

    return edges | std::views::transform([&](const auto& edge) {
        return portDirection == gr::PortDirection::INPUT ? edge.edgeDestinationPort : //
                   edge.edgeSourcePort;
    }) | std::ranges::to<std::set>();
}

std::set<UiGraphBlock*> visibleNeighbourBlocks(const UiGraphModel& model, const UiGraphBlock& block, gr::PortDirection direction) {
    const bool upstream                        = direction == gr::PortDirection::INPUT;
    const auto isConnectedEdgeInGivenDirection = [&block, upstream](const UiGraphEdge& edge) { //
        return edge.edgeSourcePort && edge.edgeDestinationPort && (upstream ? edge.edgeDestinationPort : edge.edgeSourcePort)->ownerBlock == &block;
    };
    const auto edgeToNeighborBlock = [upstream](const UiGraphEdge& edge) { return (upstream ? edge.edgeSourcePort : edge.edgeDestinationPort)->ownerBlock; };
    const auto isNotHiddenBlock    = [](const UiGraphBlock* neighbour) { return !neighbour->isHidden(); };
    return model.rootBlock.childEdges | std::views::filter(isConnectedEdgeInGivenDirection) | std::views::transform(edgeToNeighborBlock) | std::views::filter(isNotHiddenBlock) | std::ranges::to<std::set>();
}

namespace {

constexpr float kPreviewFontScale = .7f;

[[nodiscard]] float previewGlyphSide() {
    const auto& flowgraph = LookAndFeel::instance().flowgraph;
    return flowgraph.previewBlockHeight - 2.f * flowgraph.previewBlockInnerPadding;
}

[[nodiscard]] float previewGlyphWidth(const UiGraphBlock& block) { return block.iconGlyphSvg.empty() ? 0.f : previewGlyphSide() + LookAndFeel::instance().flowgraph.previewBlockInnerPadding; }

[[nodiscard]] float widthOfWidestPreviewBlock(const std::set<UiGraphBlock*>& blocks) {
    float maxWidth = 0.0f;
    for (const auto& block : blocks) {
        maxWidth = std::max(maxWidth, previewGlyphWidth(*block) + ImGui::CalcTextSize(block->blockName.c_str()).x);
    }
    return maxWidth + LookAndFeel::instance().flowgraph.previewBlockInnerPadding * 2;
}

[[nodiscard]] float centerBlockSize() {
    const auto& lookAndFeel = LookAndFeel::instance();
    if (!gAppState.compact) {
        return lookAndFeel.flowgraph.previewCenterBlockSize;
    }
    const imw::Font blockTitleFont(lookAndFeel.fontBig());
    return lookAndFeel.flowgraph.compactPreviewCenterBlockFontMultiple * ImGui::GetFontSize();
}

[[nodiscard]] ImVec2 previewMargin() {
    const auto& flowgraph = LookAndFeel::instance().flowgraph;
    return gAppState.compact ? flowgraph.previewMargin * (centerBlockSize() / flowgraph.previewCenterBlockSize) : flowgraph.previewMargin;
}

[[nodiscard]] float reservedScrollbarHeight() { return gAppState.compact ? 0.f : ImGui::GetStyle().ScrollbarSize; }

[[nodiscard]] ImVec2 sizeOfNeighboursGraph(const std::set<UiGraphBlock*>& leftBlocks, const std::set<UiGraphBlock*>& rightBlocks) {
    const auto& flowgraphLookAndFeel = LookAndFeel::instance().flowgraph;
    const auto  maxRects             = static_cast<float>(std::max(leftBlocks.size(), rightBlocks.size()));
    const float topMargin            = previewMargin().y;
    const float totalHeight          = std::max(maxRects * flowgraphLookAndFeel.previewBlockHeight + (maxRects - 1.0f) * flowgraphLookAndFeel.previewVerticalSpacing + (topMargin * 2), centerBlockSize() + (topMargin * 2));
    float       totalWidth           = centerBlockSize() + previewMargin().x * 2;
    if (!leftBlocks.empty()) {
        totalWidth += widthOfWidestPreviewBlock(leftBlocks) + flowgraphLookAndFeel.previewBlockSpacing;
    }
    if (!rightBlocks.empty()) {
        totalWidth += widthOfWidestPreviewBlock(rightBlocks) + flowgraphLookAndFeel.previewBlockSpacing;
    }
    return {totalWidth, totalHeight};
}

[[nodiscard]] bool isNeighboursPreviewShown(const BlockControlsPanelContext& context) {
    // no graph model while the chart view shows block properties
    return context.graphModel != nullptr && context.showNeighboursPreview && context.selectedBlock() != nullptr;
}

} // namespace

ImVec2 calculateBlockNeighboursPreviewPreferredSize(const BlockControlsPanelContext& context) {
    if (!isNeighboursPreviewShown(context)) {
        return {};
    }
    ScaleFont    font(kPreviewFontScale);
    const ImVec2 graphSize = sizeOfNeighboursGraph(visibleNeighbourBlocks(*context.graphModel, *context.selectedBlock(), gr::PortDirection::INPUT), visibleNeighbourBlocks(*context.graphModel, *context.selectedBlock(), gr::PortDirection::OUTPUT));
    return {graphSize.x, graphSize.y + reservedScrollbarHeight()};
}

void blockNeighboursPreview(BlockControlsPanelContext& context, ImVec2 availableSize) {
    // drawn by hand: ax::NodeEditor would need private API to disable interaction, panning (which crashed) and zoom (which was flaky)
    if (!isNeighboursPreviewShown(context)) {
        return;
    }

    ScaleFont font(kPreviewFontScale);

    const auto leftBlocks  = visibleNeighbourBlocks(*context.graphModel, *context.selectedBlock(), gr::PortDirection::INPUT);
    const auto rightBlocks = visibleNeighbourBlocks(*context.graphModel, *context.selectedBlock(), gr::PortDirection::OUTPUT);
    const auto isLeftEdge  = [&leftBlocks, &context](const auto& edge) { //
        return edge.edgeSourcePort && edge.edgeDestinationPort && edge.edgeDestinationPort->ownerBlock == context.selectedBlock() && leftBlocks.contains(edge.edgeSourcePort->ownerBlock);
    };
    const auto isRightEdge = [&rightBlocks, &context](const auto& edge) { //
        return edge.edgeSourcePort && edge.edgeDestinationPort && edge.edgeSourcePort->ownerBlock == context.selectedBlock() && rightBlocks.contains(edge.edgeDestinationPort->ownerBlock);
    };
    auto leftEdges  = context.graphModel->rootBlock.childEdges | std::views::filter(isLeftEdge);
    auto rightEdges = context.graphModel->rootBlock.childEdges | std::views::filter(isRightEdge);

    const auto& flowgraphLookAndFeel = LookAndFeel::instance().flowgraph;
    const float leftRectsMaxWidth    = widthOfWidestPreviewBlock(leftBlocks);
    const float rightRectsMaxWidth   = widthOfWidestPreviewBlock(rightBlocks);
    const float blockHeight          = flowgraphLookAndFeel.previewBlockHeight;
    const float blockSpacing         = flowgraphLookAndFeel.previewBlockSpacing;
    const float verticalSpacing      = flowgraphLookAndFeel.previewVerticalSpacing;
    const float portWidth            = flowgraphLookAndFeel.previewPortSize.x;
    const float portHeight           = flowgraphLookAndFeel.previewPortSize.y;

    const float centerBlockWidth  = centerBlockSize();
    const float centerBlockHeight = centerBlockWidth;

    const bool hasLeft = !leftBlocks.empty();

    const float  topMargin        = previewMargin().y;
    const float  horizontalMargin = previewMargin().x;
    const ImVec2 graphSize        = sizeOfNeighboursGraph(leftBlocks, rightBlocks);
    const float  totalHeight      = graphSize.y;
    const float  totalWidth       = graphSize.x;

    const float scrollbarHeight = reservedScrollbarHeight();

    ImGui::BeginChild("scroll_area", ImVec2(std::min(availableSize.x, totalWidth), totalHeight + scrollbarHeight), 0, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::BeginChild("blockNavigationPreview", ImVec2(totalWidth, totalHeight), false);
    ImGui::BeginGroup();

    const float startX       = horizontalMargin;
    const float startY       = topMargin;
    const float middleBlockX = startX + (hasLeft ? leftRectsMaxWidth + blockSpacing : 0);
    const float rightBlocksX = middleBlockX + centerBlockWidth + blockSpacing;

    const auto& lookAndFeel      = LookAndFeel::instance();
    const ImU32 fillColor        = ImGui::ColorConvertFloat4ToU32(lookAndFeel.palette().flowgraph.nodeBackground);
    const ImU32 hoverColor       = ImGui::ColorConvertFloat4ToU32(lookAndFeel.palette().flowgraph.nodeBorderHovered);
    const ImU32 borderColor      = ImGui::ColorConvertFloat4ToU32(lookAndFeel.palette().flowgraph.nodeBorder);
    const ImU32 outerBorderColor = ImGui::ColorConvertFloat4ToU32(lookAndFeel.palette().flowgraph.nodeBorderSelected);
    const float borderThickness  = lookAndFeel.flowgraph.previewBorderThickness;
    const ImU32 lineColor        = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_Text]);
    const ImU32 textColor        = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_Text]);

    std::unordered_map<UiGraphPort*, ImVec2> portPositions;

    const ImVec2 centerBlockTopLeft     = ImGui::GetWindowPos() + ImVec2(middleBlockX, totalHeight / 2 - centerBlockHeight / 2);
    const ImVec2 centerBlockBottomRight = centerBlockTopLeft + ImVec2(centerBlockWidth, centerBlockHeight);

    auto drawList = ImGui::GetWindowDrawList();

    auto drawPort = [drawList, portWidth, portHeight](ImVec2 portPosition, UiGraphPort& port) { //
        if (drawPin(drawList, portPosition, ImVec2(portWidth, portHeight), port.portType)) {
            setTooltip("%s (%s)", port.portName.c_str(), port.portType.c_str());
        }
    };

    {
        const auto ports = portsForBlock(*context.selectedBlock(), *context.graphModel, gr::PortDirection::INPUT);
        size_t     i     = 0;
        for (const auto& port : ports) {
            const float portY = centerBlockTopLeft.y + pinLocalPositionY(i, ports.size(), centerBlockHeight, portHeight);
            const float portX = centerBlockTopLeft.x - portWidth;
            drawPort({portX, portY}, *port);
            portPositions[port] = {portX, portY + portHeight / 2};
            i++;
        }
    }

    {
        const auto ports = portsForBlock(*context.selectedBlock(), *context.graphModel, gr::PortDirection::OUTPUT);
        size_t     i     = 0;
        for (const auto& port : ports) {
            const float portY = centerBlockTopLeft.y + pinLocalPositionY(i, ports.size(), centerBlockHeight, portHeight);
            const float portX = centerBlockBottomRight.x;
            drawPort({portX, portY}, *port);
            portPositions[port] = {portX + portWidth, portY + portHeight / 2};
            i++;
        }
    }

    const gr::BlockShape selectedShape = context.selectedBlock()->iconShape;
    drawBlockShape(*drawList, ImRect(centerBlockTopLeft - ImVec2(1, 1), centerBlockBottomRight + ImVec2(1, 1)), selectedShape, IM_COL32_BLACK_TRANS, outerBorderColor, borderThickness, lookAndFeel.flowgraph.nodeRounding);
    drawBlockShape(*drawList, ImRect(centerBlockTopLeft, centerBlockBottomRight), selectedShape, fillColor, borderColor, borderThickness, lookAndFeel.flowgraph.nodeRounding);
    if (const std::string& glyph = context.selectedBlock()->iconGlyphSvg; !glyph.empty()) {
        const float  side = .5f * centerBlockWidth; // fits the narrowest outline
        const ImRect box  = glyphBoxOfOutline(selectedShape, centerBlockBottomRight - centerBlockTopLeft, side);
        drawBlockGlyph(*drawList, glyph, ImRect{centerBlockTopLeft + box.Min, centerBlockTopLeft + box.Max}, textColor);
    }
    ImGui::SetCursorScreenPos(centerBlockTopLeft);
    ImGui::InvisibleButton("##selectedBlock", centerBlockBottomRight - centerBlockTopLeft);
    describeAtItem(context, *context.selectedBlock());

    auto drawNeighbourBlock = [&](UiGraphBlock& block, bool isLeft, float blockX, size_t index) {
        const float  y          = startY + (blockHeight + verticalSpacing) * static_cast<float>(index);
        const float  blockWidth = isLeft ? leftRectsMaxWidth : rightRectsMaxWidth;
        const ImVec2 rectMin    = ImGui::GetWindowPos() + ImVec2(blockX, y);
        const ImVec2 rectMax    = rectMin + ImVec2(blockWidth, blockHeight);

        auto edges = context.graphModel->rootBlock.childEdges | std::views::filter([&](const auto& edge) { //
            if (!edge.edgeSourcePort || !edge.edgeDestinationPort) {
                return false;
            }

            if (isLeft) {
                return edge.edgeSourcePort->ownerBlock == &block && edge.edgeDestinationPort->ownerBlock == context.selectedBlock();
            } else {
                return edge.edgeDestinationPort->ownerBlock == &block && edge.edgeSourcePort->ownerBlock == context.selectedBlock();
            }
        });

        const auto ports = edges | std::views::transform([&](const auto& edge) {
            return isLeft ? edge.edgeSourcePort : //
                       edge.edgeDestinationPort;
        }) | std::ranges::to<std::set>();

        size_t portIndex = 0;
        for (auto port : ports) {
            const float portPositionX = rectMin.x + (isLeft ? blockWidth - 1.0f //
                                                            : -portWidth + 1.0f);
            const float portPositionY = rectMin.y + pinLocalPositionY(portIndex, ports.size(), blockHeight, portHeight);

            drawPort({portPositionX, portPositionY}, *port);
            portPositions[port] = {portPositionX + (isLeft ? portWidth : 0), portPositionY + portHeight / 2};
            ++portIndex;
        }

        ImGui::SetCursorScreenPos(rectMin);
        const ImU32 blockColor = ImGui::IsMouseHoveringRect(rectMin, rectMax) ? hoverColor : fillColor;

        drawBlockShape(*drawList, ImRect(rectMin, rectMax), block.iconShape, blockColor, borderColor, borderThickness, lookAndFeel.flowgraph.nodeRounding);

        std::string buttonId = (isLeft ? "left_block_" : "right_block_") + std::to_string(index);
        if (ImGui::InvisibleButton(buttonId.c_str(), ImVec2(blockWidth, blockHeight))) {
            context.blockClicked(&block);
        }

        const std::string_view text       = shortBlockTitle(block.blockName);
        const ImVec2           textSize   = ImGui::CalcTextSize(text.data(), text.data() + text.size());
        const float            glyphWidth = previewGlyphWidth(block);
        const ImVec2           glyphPos   = rectMin + ImVec2((blockWidth - glyphWidth - textSize.x) * 0.5f, (blockHeight - previewGlyphSide()) * 0.5f);
        if (glyphWidth > 0.f) {
            drawBlockGlyph(*drawList, block.iconGlyphSvg, ImRect{glyphPos, glyphPos + ImVec2{previewGlyphSide(), previewGlyphSide()}}, textColor);
        }
        const ImVec2 textPos = ImVec2{glyphPos.x + glyphWidth, rectMin.y + (blockHeight - textSize.y) * 0.5f};
        drawList->AddText(textPos, textColor, text.data(), text.data() + text.size());
    };

    auto drawEdge = [&](UiGraphEdge& edge) {
        const float arrowWidth  = flowgraphLookAndFeel.previewArrowSize.x;
        const float arrowHeight = flowgraphLookAndFeel.previewArrowSize.y;

        const ImVec2 lineStart = portPositions[edge.edgeSourcePort];
        const ImVec2 lineEnd   = portPositions[edge.edgeDestinationPort] - ImVec2(arrowHeight, 0);

        const ImVec2 cp1 = lineStart + ImVec2(blockSpacing / 2, 0);
        const ImVec2 cp2 = lineEnd + ImVec2(-blockSpacing / 2, 0);
        drawList->AddBezierCubic(lineStart, cp1, cp2, lineEnd, lineColor, flowgraphLookAndFeel.previewLinkThickness);

        ImVec2 arrowPoints[3];
        arrowPoints[0] = lineEnd + ImVec2(0, -arrowWidth / 2);
        arrowPoints[1] = lineEnd + ImVec2(arrowHeight, 0);
        arrowPoints[2] = lineEnd + ImVec2(0, arrowWidth / 2);
        drawList->AddTriangleFilled(arrowPoints[0], arrowPoints[1], arrowPoints[2], lineColor);
    };

    {
        size_t i = 0;
        for (const auto& block : leftBlocks) {
            drawNeighbourBlock(*block, true, startX, i);
            i++;
        }
    }

    {
        size_t i = 0;
        for (const auto& block : rightBlocks) {
            drawNeighbourBlock(*block, false, rightBlocksX, i);
            i++;
        }
    }

    for (auto edge : leftEdges) {
        drawEdge(edge);
    }

    for (auto edge : rightEdges) {
        drawEdge(edge);
    }

    ImGui::EndGroup();
    ImGui::EndChild(); // blocks
    ImGui::EndChild(); // scroll_area
}
} // namespace gr::od::components
