#ifndef OPENDIGITIZER_UI_LAYOUT_SVG_LAYOUT_DECORATIONS_HPP_
#define OPENDIGITIZER_UI_LAYOUT_SVG_LAYOUT_DECORATIONS_HPP_

#include "SvgLayout.hpp"

#include <imgui.h>

#include <cstddef>

namespace gr::od::layout {

/// the rect of where a node should be placed but clipped by the region rects of its ancestor nodes
[[nodiscard]] ImRect visibleRectOfNode(const SvgLayout& layout, const NodeRegionRects& placed, std::size_t node);

/// rasterizes and draws the given SVG element / layout node into the node's visible area
void drawLayoutDecorationOfNode(ImDrawList& drawList, const SvgLayout& layout, const NodeRegionRects& placed, std::size_t node, ImVec4 color);

} // namespace gr::od::layout

#endif
