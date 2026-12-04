#ifndef OPENDIGITIZER_UI_COMPONENTS_NODE_HPP
#define OPENDIGITIZER_UI_COMPONENTS_NODE_HPP

#include <imgui_node_editor.h>

#include <span>

namespace gr::od {

/// custom imgui node editor node for use in opendigitizer
/// (it is extended to support moving blocks to avoid overlap when the size of their content expands)
struct Node {
    ax::NodeEditor::NodeId                  _nodeId;
    std::span<const ax::NodeEditor::NodeId> _movableNodes;
    ImVec2                                  _sizeInPreviousFrame;

    Node(ax::NodeEditor::NodeId nodeId, std::span<const ax::NodeEditor::NodeId> movableNodes);
    Node(const Node&)            = delete;
    Node& operator=(const Node&) = delete;
    ~Node();
};

} // namespace gr::od

#endif // OPENDIGITIZER_UI_COMPONENTS_NODE_HPP
