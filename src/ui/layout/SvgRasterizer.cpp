#include "SvgRasterizer.hpp"

#include <lunasvg.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <memory>
#include <string>
#include <utility>

namespace gr::od::layout {

namespace {
[[nodiscard]] std::string hexOf(ImU32 colour) { return std::format("#{:02x}{:02x}{:02x}", colour >> IM_COL32_R_SHIFT & 0xFFU, colour >> IM_COL32_G_SHIFT & 0xFFU, colour >> IM_COL32_B_SHIFT & 0xFFU); }

[[nodiscard]] std::string replacedAll(std::string text, std::string_view from, std::string_view to) {
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
    return text;
}

[[nodiscard]] std::vector<std::uint8_t> straightRgbaOf(lunasvg::Bitmap& bitmap, int width, int height) {
    bitmap.convertToRGBA();
    const auto                rowBytes = static_cast<std::size_t>(width) * 4UZ;
    std::vector<std::uint8_t> rgba(rowBytes * static_cast<std::size_t>(height));
    for (std::size_t row = 0UZ; row < static_cast<std::size_t>(height); ++row) {
        std::copy_n(bitmap.data() + row * static_cast<std::size_t>(bitmap.stride()), rowBytes, rgba.data() + row * rowBytes);
    }
    return rgba;
}

[[nodiscard]] std::vector<std::uint8_t> alphaOf(const lunasvg::Bitmap& bitmap, int width, int height) {
    const auto                columns = static_cast<std::size_t>(width);
    std::vector<std::uint8_t> coverage(columns * static_cast<std::size_t>(height));
    for (std::size_t pixel = 0UZ; pixel < coverage.size(); ++pixel) {
        coverage[pixel] = bitmap.data()[(pixel / columns) * static_cast<std::size_t>(bitmap.stride()) + (pixel % columns) * 4UZ + 3UZ];
    }
    return coverage;
}
} // namespace

std::vector<std::uint8_t> rasterizeElementToAlphaMask(const lunasvg::Document& document, const std::string& elementId, int boundsWidth, int boundsHeight, const PixelRegion& region) {
    const lunasvg::Element element = document.getElementById(elementId);
    const lunasvg::Box     bounds  = element.getGlobalBoundingBox();
    if (bounds.w <= 0.f || bounds.h <= 0.f || boundsWidth <= 0 || boundsHeight <= 0 || region.width <= 0 || region.height <= 0) {
        return {};
    }
    lunasvg::Bitmap bitmap(region.width, region.height);
    if (bitmap.isNull()) {
        return {};
    }

    const float           horizontalScale = static_cast<float>(boundsWidth) / bounds.w;
    const float           verticalScale   = static_cast<float>(boundsHeight) / bounds.h;
    const lunasvg::Matrix boundsToMask{horizontalScale, 0.f, 0.f, verticalScale, -bounds.x * horizontalScale - static_cast<float>(region.left), -bounds.y * verticalScale - static_cast<float>(region.top)};
    // render() applies the transform of the element itself but not the ones of its ancestors, and `a * b` applies b first
    element.render(bitmap, boundsToMask * element.parentElement().getGlobalMatrix());
    return alphaOf(bitmap, region.width, region.height);
}

std::vector<std::uint8_t> rasterizeSvgToAlphaMask(std::string_view source, int width, int height) {
    if (detail::unsafeContentOfSvgElements(detail::parseSvgElements(source))) {
        return {};
    }
    const std::unique_ptr<lunasvg::Document> document = lunasvg::Document::loadFromData(source.data(), source.size());
    if (document == nullptr || width <= 0 || height <= 0) {
        return {};
    }
    const lunasvg::Bitmap bitmap = document->renderToBitmap(width, height);
    if (bitmap.isNull()) {
        return {};
    }
    return alphaOf(bitmap, width, height);
}

std::vector<std::uint8_t> rasterizeSvgInTones(std::string_view source, const IconTones& tones, int width, int height) {
    if (width <= 0 || height <= 0 || detail::unsafeContentOfSvgElements(detail::parseSvgElements(source))) {
        return {};
    }
    std::string toned                                 = replacedAll(std::string(source), "currentColor", hexOf(tones.ink));
    toned                                             = replacedAll(std::move(toned), "#1a73e8", hexOf(tones.accent));
    toned                                             = replacedAll(std::move(toned), "#d9480f", hexOf(tones.secondAccent));
    const std::unique_ptr<lunasvg::Document> document = lunasvg::Document::loadFromData(toned);
    if (document == nullptr) {
        return {};
    }
    lunasvg::Bitmap bitmap = document->renderToBitmap(width, height);
    if (bitmap.isNull()) {
        return {};
    }
    return straightRgbaOf(bitmap, width, height);
}

std::vector<std::uint8_t> rasterizeDrawing(const Drawing& drawing, std::span<const DrawingFill> fills, std::span<const std::string> hiddenIds, int width, int height) {
    const std::unique_ptr<lunasvg::Document> document = lunasvg::Document::loadFromData(drawing.source);
    if (document == nullptr || width <= 0 || height <= 0) {
        return {};
    }
    for (const std::span<const std::string> hidden : {std::span<const std::string>{drawing.bandAndAreaIds}, hiddenIds}) {
        for (const std::string& id : hidden) {
            document->getElementById(id).setAttribute("display", "none");
        }
    }
    for (const DrawingFill& fill : fills) {
        // an attribute set after parsing replaces also what a style declares
        lunasvg::Element element = document->getElementById(fill.id);
        const ImU32      color   = fill.color;
        element.setAttribute("fill", hexOf(color));
        element.setAttribute("fill-opacity", std::format("{}", static_cast<float>(color >> IM_COL32_A_SHIFT & 0xFFU) / 255.f));
    }
    lunasvg::Bitmap bitmap = document->renderToBitmap(width, height);
    if (bitmap.isNull()) {
        return {};
    }
    return straightRgbaOf(bitmap, width, height);
}

} // namespace gr::od::layout
