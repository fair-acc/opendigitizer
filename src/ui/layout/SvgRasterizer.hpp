#ifndef OPENDIGITIZER_UI_LAYOUT_SVG_RASTERIZER_HPP_
#define OPENDIGITIZER_UI_LAYOUT_SVG_RASTERIZER_HPP_

#include "SvgLayout.hpp"

#include <compare>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lunasvg {
class Document;
} // namespace lunasvg

namespace gr::od::layout {

struct PixelRegion {
    int left   = 0;
    int top    = 0;
    int width  = 0;
    int height = 0;

    auto operator<=>(const PixelRegion&) const = default;
};

/// 8-bit coverage of `region` of the element stretched to `boundsWidth` x `boundsHeight` pixels; empty if it has no graphics
[[nodiscard]] std::vector<std::uint8_t> rasterizeElementToAlphaMask(const lunasvg::Document& document, const std::string& elementId, int boundsWidth, int boundsHeight, const PixelRegion& region);

/// 8-bit coverage of the SVG document `source` scaled to `width` x `height` pixels; empty if it cannot be rendered
[[nodiscard]] std::vector<std::uint8_t> rasterizeSvgToAlphaMask(std::string_view source, int width, int height);

/// the three colours of a block icon, which replace `currentColor`, `#1a73e8` and `#d9480f` (gr::isInertSvg)
struct IconTones {
    ImU32 ink          = 0U;
    ImU32 accent       = 0U;
    ImU32 secondAccent = 0U;

    auto operator<=>(const IconTones&) const = default;
};

/// straight RGBA of the SVG document `source` drawn in `tones` and scaled to `width` x `height` pixels; empty if it cannot be rendered
[[nodiscard]] std::vector<std::uint8_t> rasterizeSvgInTones(std::string_view source, const IconTones& tones, int width, int height);

struct DrawingFill {
    std::string id;
    ImU32       color = 0U;
};

/// straight RGBA of `drawing` at `width` x `height` pixels, with the elements of `fills` filled in their colors, and without
/// its bands, its areas and the elements of `hiddenIds`; empty if it cannot be rendered
[[nodiscard]] std::vector<std::uint8_t> rasterizeDrawing(const Drawing& drawing, std::span<const DrawingFill> fills, std::span<const std::string> hiddenIds, int width, int height);

} // namespace gr::od::layout

#endif
