#include "Node.hpp"

#include "../common/LookAndFeel.hpp"

#include <imgui_internal.h>

#include <cmath>
#include <cstddef>
#include <ranges>

namespace gr::od {

static constexpr std::size_t kMaxOverlapsToSolve = 2UZ;

namespace {

[[nodiscard]] ImVec2 calculateMotionToStopBlockOverlap(const ImRect& obstacle, const ImRect& rect, const flowgraph_layout::Options& layoutOptions) {
    const float  horizontalGap = layoutOptions.horizontalNodeSpacing;
    const float  verticalGap   = layoutOptions.verticalNodeSpacing;
    const ImVec2 fromObstacle  = rect.GetCenter() - obstacle.GetCenter();
    const float  moveX         = fromObstacle.x >= 0.f ? obstacle.Max.x - rect.Min.x + horizontalGap : obstacle.Min.x - rect.Max.x - horizontalGap;
    const float  moveY         = fromObstacle.y >= 0.f ? obstacle.Max.y - rect.Min.y + verticalGap : obstacle.Min.y - rect.Max.y - verticalGap;
    return std::abs(moveX) < std::abs(moveY) ? ImVec2{moveX, 0.f} : ImVec2{0.f, moveY};
}

[[nodiscard]] ImRect nodeRect(ax::NodeEditor::NodeId nodeId) {
    const ImVec2 position = ax::NodeEditor::GetNodePosition(nodeId);
    return ImRect(position, position + ax::NodeEditor::GetNodeSize(nodeId));
}

} // namespace

Node::Node(ax::NodeEditor::NodeId nodeId, std::span<const ax::NodeEditor::NodeId> movableNodes) : _nodeId(nodeId), _movableNodes(movableNodes), _sizeInPreviousFrame(ax::NodeEditor::GetNodeSize(nodeId)) { ax::NodeEditor::BeginNode(nodeId); }

Node::~Node() {
    ax::NodeEditor::EndNode(); // node size is updated here
    const ImVec2 size          = ax::NodeEditor::GetNodeSize(_nodeId);
    const bool   isFirstLayout = _sizeInPreviousFrame.x == 0.f && _sizeInPreviousFrame.y == 0.f;
    const bool   grew          = size.x > _sizeInPreviousFrame.x || size.y > _sizeInPreviousFrame.y;
    if (isFirstLayout || !grew) {
        return;
    }

    const ImRect grownRect         = nodeRect(_nodeId);
    const auto   overlapsGrownNode = [this, &grownRect](ax::NodeEditor::NodeId other) { return other != _nodeId && grownRect.Overlaps(nodeRect(other)); };
    for (const ax::NodeEditor::NodeId other : _movableNodes | std::views::filter(overlapsGrownNode) | std::views::take(kMaxOverlapsToSolve)) {
        const ImRect otherRect = nodeRect(other);
        ax::NodeEditor::SetNodePosition(other, otherRect.Min + calculateMotionToStopBlockOverlap(grownRect, otherRect, LookAndFeel::instance().flowgraph.layoutOptions));
    }
}

} // namespace gr::od
