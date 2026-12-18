#ifndef OPENDIGITIZER_UI_LAYOUT_SVG_RASTERIZER_HPP_
#define OPENDIGITIZER_UI_LAYOUT_SVG_RASTERIZER_HPP_

#include <cstdint>
#include <string>
#include <vector>

namespace lunasvg {
class Document;
} // namespace lunasvg

namespace gr::od::layout {

/// create an 8-bit greyscale image of a single SVG element.
/// if the element has no graphics to it, the returned vector will be empty
[[nodiscard]] std::vector<std::uint8_t> rasterizeElementToAlphaMask(const lunasvg::Document& document, const std::string& elementId, int width, int height);

} // namespace gr::od::layout

#endif
