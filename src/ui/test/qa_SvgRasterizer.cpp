#include "layout/SvgRasterizer.hpp"

#include <boost/ut.hpp>

#include <lunasvg.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace boost::ut;
using namespace gr::od::layout;

namespace {

constexpr int kNoCoverage   = 0;
constexpr int kFullCoverage = 255;

std::unique_ptr<lunasvg::Document> loadDocument(const std::string& svgText) {
    auto document = lunasvg::Document::loadFromData(svgText);
    expect(document != nullptr) << "the SVG of the test parses" << fatal;
    return document;
}

int coverageAtPixel(const std::vector<std::uint8_t>& coverage, int width, int x, int y) { return coverage[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)]; }

// pixels whose centers lie clearly inside the ellipse through the top right and bottom left corners of the mask,
// centered on its bottom right corner, are covered completely, the ones clearly outside not at all
void expectQuarterEllipseCoverage(const std::vector<std::uint8_t>& coverage, int width, int height) {
    constexpr float kAntialiasingMargin = 0.1f;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const float horizontalDistance = (static_cast<float>(x) + 0.5f - static_cast<float>(width)) / static_cast<float>(width);
            const float verticalDistance   = (static_cast<float>(y) + 0.5f - static_cast<float>(height)) / static_cast<float>(height);
            const float distance           = std::hypot(horizontalDistance, verticalDistance);
            if (distance < 1.f - kAntialiasingMargin) {
                expect(eq(coverageAtPixel(coverage, width, x, y), kFullCoverage)) << "inside the corner at" << x << y;
            } else if (distance > 1.f + kAntialiasingMargin) {
                expect(eq(coverageAtPixel(coverage, width, x, y), kNoCoverage)) << "outside the corner at" << x << y;
            }
        }
    }
}

} // namespace

const boost::ut::suite<"SvgRasterizer"> svgRasterizerTests = [] {
    "a rounded corner keeps its shape at the authored proportions and stretches with the mask"_test = [] {
        const auto document = loadDocument(R"svg(
            <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100" viewBox="0 0 100 100">
              <path id="corner" fill="#ff9966" d="M 0 40 A 40 40 0 0 1 40 0 L 40 40 Z"/>
            </svg>)svg");

        for (const auto& [width, height] : std::vector<std::pair<int, int>>{{40, 40}, {80, 40}, {40, 120}, {33, 71}}) {
            const std::vector<std::uint8_t> coverage = rasterizeElementToAlphaMask(*document, "corner", width, height);
            expect(eq(coverage.size(), static_cast<std::size_t>(width * height))) << fatal;
            expectQuarterEllipseCoverage(coverage, width, height);
        }
    };

    "straight edges at the bounds cover the border pixels of the mask completely, so adjacent decorations meet without a seam"_test = [] {
        const auto document = loadDocument(R"svg(
            <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100" viewBox="0 0 100 100">
              <rect id="bar" x="0.5" y="1.25" width="10.3" height="3.7" fill="#3366cc"/>
            </svg>)svg");

        for (const auto& [width, height] : std::vector<std::pair<int, int>>{{1, 1}, {10, 4}, {37, 23}, {200, 3}}) {
            const std::vector<std::uint8_t> coverage = rasterizeElementToAlphaMask(*document, "bar", width, height);
            expect(eq(coverage.size(), static_cast<std::size_t>(width * height))) << fatal;
            expect(std::ranges::all_of(coverage, [](std::uint8_t pixelCoverage) { return pixelCoverage == kFullCoverage; })) << "at" << width << "x" << height;
        }
    };

    "the transforms of the element and its ancestors place its shapes within its bounds"_test = [] {
        const auto    document = loadDocument(R"svg(
            <svg xmlns="http://www.w3.org/2000/svg" width="200" height="200" viewBox="0 0 200 200">
              <g transform="translate(100 50) scale(2 3)">
                <g id="twoBlocks" transform="translate(3 4)">
                  <rect x="0" y="0" width="10" height="10"/>
                  <rect x="20" y="0" width="10" height="10"/>
                </g>
              </g>
            </svg>)svg");
        constexpr int width    = 60;
        constexpr int height   = 20;

        const std::vector<std::uint8_t> coverage = rasterizeElementToAlphaMask(*document, "twoBlocks", width, height);
        expect(eq(coverage.size(), static_cast<std::size_t>(width * height))) << fatal;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const bool insideABlock = x < width / 3 || x >= 2 * width / 3;
                expect(eq(coverageAtPixel(coverage, width, x, y), insideABlock ? kFullCoverage : kNoCoverage)) << "at" << x << y;
            }
        }
    };

    "nothing is rasterized for an unknown id, an element without bounds or an empty size"_test = [] {
        const auto document = loadDocument(R"svg(
            <svg xmlns="http://www.w3.org/2000/svg" width="100" height="100" viewBox="0 0 100 100">
              <rect id="shape" x="0" y="0" width="10" height="10"/>
              <g id="emptyGroup"/>
            </svg>)svg");
        expect(!rasterizeElementToAlphaMask(*document, "shape", 10, 10).empty()) << "the valid arguments rasterize";

        expect(rasterizeElementToAlphaMask(*document, "noSuchShape", 10, 10).empty());
        expect(rasterizeElementToAlphaMask(*document, "emptyGroup", 10, 10).empty());
        expect(rasterizeElementToAlphaMask(*document, "shape", 0, 10).empty());
        expect(rasterizeElementToAlphaMask(*document, "shape", 10, 0).empty());
    };
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
