#ifndef OPENDIGITIZER_UI_LAYOUT_SVG_LAYOUT_DECORATIONS_HPP_
#define OPENDIGITIZER_UI_LAYOUT_SVG_LAYOUT_DECORATIONS_HPP_

#include "SvgLayout.hpp"
#include "SvgRasterizer.hpp"

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace gr::od::layout {

[[nodiscard]] ImRect visibleRectOfNode(const SvgLayout& layout, const NodeRegionRects& placed, std::size_t node);

void drawLayoutDecorationOfNode(ImDrawList& drawList, const SvgLayout& layout, const NodeRegionRects& placed, std::size_t node, ImVec4 color);

/// without the elements of `hiddenIds`
void drawStretched(ImDrawList& drawList, const std::shared_ptr<const Drawing>& drawing, const ImRect& target, std::span<const DrawingFill> fills, std::span<const std::string> hiddenIds);

enum class ImageTurn : std::uint8_t {
    none,
    mirrored,           // flipped left to right
    diagonal,           // mirrored at the diagonal from the top left: its right side at the bottom
    diagonalUpsideDown, // then flipped top to bottom: its right side on top
};

/// `source` in `tones`, its alpha scaled by the one of `tones.ink`
void drawSvgInTones(ImDrawList& drawList, std::string_view source, const ImRect& target, const IconTones& tones, ImageTurn turn = ImageTurn::none);

} // namespace gr::od::layout

#endif
