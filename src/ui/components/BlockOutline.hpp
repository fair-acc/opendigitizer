#ifndef OPENDIGITIZER_UI_COMPONENTS_BLOCKOUTLINE_HPP
#define OPENDIGITIZER_UI_COMPONENTS_BLOCKOUTLINE_HPP

#include <imgui.h>
#include <imgui_internal.h>

#include <gnuradio-4.0/annotated.hpp>

#include "../FlowgraphLayout.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace gr::od {

/// rectangle, source, sink and pill show the glyph and the block's name; any other outline only the glyph
[[nodiscard]] constexpr bool showsName(gr::BlockShape shape, bool hasOwnOutline) noexcept {
    using enum gr::BlockShape;
    return !hasOwnOutline && (shape == rectangle || shape == source || shape == sink || shape == pill);
}

[[nodiscard]] constexpr bool showsSettings(gr::BlockShape shape, bool hasOwnOutline) noexcept { return showsName(shape, hasOwnOutline) && shape != gr::BlockShape::pill; }

struct PortAnchor {
    ImVec2 position;  // relative to the node's top-left corner
    ImVec2 direction; // outwards, of unit length: a link leaves or arrives along it
};

struct PortAnchors {
    std::vector<PortAnchor> inputs;
    std::vector<PortAnchor> outputs;
};

/// a block's own outline SVG with its hidden `gr-layout` layer: the box of its glyph and the paths of its port sides, in viewBox units
struct OwnOutline {
    ImRect                               viewBox;
    std::optional<ImRect>                symbol;
    std::array<std::vector<ImVec2>, 4UZ> sides; // left, right, top, bottom; empty: none

    enum Side : std::size_t { left, right, top, bottom };
};

[[nodiscard]] std::optional<OwnOutline> parseOwnOutline(std::string_view svg);

/**
 * the size of a glyph-only common outline around a glyph of `glyphSide`, at most `maxHeight` high,
 * then grown along its port axis when its ports would be closer than `portPitch`
 */
[[nodiscard]] ImVec2 glyphOnlyOutlineSize(gr::BlockShape shape, std::size_t nInputs, std::size_t nOutputs, float glyphSide, float maxHeight, float portPitch);
[[nodiscard]] ImVec2 ownOutlineSize(const OwnOutline& outline, float glyphSide, float maxHeight);

/// the square of `glyphSide` the glyph's viewBox (6 6 36 36) is mapped onto, relative to the node
[[nodiscard]] ImRect glyphBoxOfOutline(gr::BlockShape shape, ImVec2 nodeSize, float glyphSide);
[[nodiscard]] ImRect glyphBoxOfOutline(const OwnOutline& outline, ImVec2 nodeSize, float glyphSide);

/**
 * GR4's defaults: N ports of a side at (i + 1/2)/N of its length; a circle and a diamond place the first input at the left, the first output at the right,
 * further ports at the bottom, then at the top; a circle places more between those, a diamond stacks them on its first corner
 */
[[nodiscard]] PortAnchors portAnchorsOfOutline(gr::BlockShape shape, ImVec2 nodeSize, std::size_t nInputs, std::size_t nOutputs);
/// inputs on `gr-left` and outputs on `gr-right`, or on the left and right edges without them
[[nodiscard]] PortAnchors portAnchorsOfOutline(const OwnOutline& outline, ImVec2 nodeSize, std::size_t nInputs, std::size_t nOutputs);

/// in `ink` and the theme's glyph accents; a rounded square where the block has no glyph
void drawBlockGlyph(ImDrawList& drawList, std::string_view glyph, const ImRect& box, ImU32 ink);
/// a block's own outline SVG, its ink in `border`, turned as its ports
void drawOwnBlockOutline(ImDrawList& drawList, std::string_view outline, const ImRect& node, ImU32 border, flowgraph_layout::Orientation orientation);

/// of a block drawn right to left, its inputs on the right and its outputs on the left
[[nodiscard]] PortAnchors mirroredAnchors(PortAnchors anchors, float nodeWidth);
[[nodiscard]] ImRect      mirroredBox(const ImRect& box, float nodeWidth);

} // namespace gr::od

#endif // OPENDIGITIZER_UI_COMPONENTS_BLOCKOUTLINE_HPP
