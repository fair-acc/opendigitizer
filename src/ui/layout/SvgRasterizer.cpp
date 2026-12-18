#include "SvgRasterizer.hpp"

#include <lunasvg.h>

#include <cassert>
#include <cstddef>

namespace gr::od::layout {

std::vector<std::uint8_t> rasterizeElementToAlphaMask(const lunasvg::Document& document, const std::string& elementId, int width, int height) {
    const lunasvg::Element element = document.getElementById(elementId);
    const lunasvg::Box     bounds  = element.getGlobalBoundingBox();
    if (bounds.w <= 0.f || bounds.h <= 0.f || width <= 0 || height <= 0) {
        return {};
    }
    lunasvg::Bitmap bitmap(width, height);
    if (bitmap.isNull()) {
        return {};
    }

    const float           horizontalScale = static_cast<float>(width) / bounds.w;
    const float           verticalScale   = static_cast<float>(height) / bounds.h;
    const lunasvg::Matrix boundsToMask{horizontalScale, 0.f, 0.f, verticalScale, -bounds.x * horizontalScale, -bounds.y * verticalScale};
    // render() applies the transform of the element itself but not the ones of its ancestors, and `a * b` applies b first
    element.render(bitmap, boundsToMask * element.parentElement().getGlobalMatrix());
    bitmap.convertToRGBA();
    assert(bitmap.stride() == width * 4);

    std::vector<std::uint8_t> coverage(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    for (std::size_t pixel = 0UZ; pixel < coverage.size(); ++pixel) {
        coverage[pixel] = bitmap.data()[pixel * 4UZ + 3UZ];
    }
    return coverage;
}

} // namespace gr::od::layout
