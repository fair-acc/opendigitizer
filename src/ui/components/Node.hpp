#ifndef OPENDIGITIZER_UI_COMPONENTS_NODE_HPP
#define OPENDIGITIZER_UI_COMPONENTS_NODE_HPP

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_node_editor.h>

#include "BlockShape.hpp"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "OverlayButton.hpp"

namespace gr::od {

struct NodeOutline {
    std::optional<ImVec4>   deviceColor;
    bool                    isGroup = false;
    std::span<const ImRect> inputPortRects;
    std::span<const ImRect> outputPortRects;
    std::optional<ImRect>   incomingConnectionIndicatorsRect;
};

void                           applyNodeStyle(ax::NodeEditor::Style& style);
void                           drawNodeTitle(std::string_view title);
components::OverlayButtonState drawNodeMenuButton(const char* buttonId, const ImRect& node);
void                           drawNodeOutline(ax::NodeEditor::NodeId nodeId, const NodeOutline& outline);
/// the node editor's hover and selection frame of a rectangular node, which the flow graph draws itself so shaped nodes can have their own
void drawNodeHighlightFrame(ax::NodeEditor::NodeId nodeId, const ImRect& node);
/// the node editor's hover and selection frame width, or the resting `borderWidth`
[[nodiscard]] float highlightedBorderWidth(ax::NodeEditor::NodeId nodeId, float borderWidth);

} // namespace gr::od

#endif // OPENDIGITIZER_UI_COMPONENTS_NODE_HPP
