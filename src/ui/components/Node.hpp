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

/// a rounded square where the block has no glyph
void drawBlockGlyph(ImDrawList& drawList, std::string_view glyph, const ImRect& box, ImU32 colour);

} // namespace gr::od

#endif // OPENDIGITIZER_UI_COMPONENTS_NODE_HPP
