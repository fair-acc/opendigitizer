#include "LcarsOutline.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace gr::od::lcars {

namespace {

constexpr float kAntiAliasedEdgeWidth     = 1.f;  // ImGui fades out the edge of a filled shape over this width
constexpr float kSamePointDistanceSquared = .01f; // px²

struct Corner {
    bool isLeft;
    bool isTop;
};

constexpr std::array kCorners{Corner{.isLeft = true, .isTop = true}, Corner{.isLeft = false, .isTop = true}, Corner{.isLeft = false, .isTop = false}, Corner{.isLeft = true, .isTop = false}};

[[nodiscard]] float pixelAligned(float coordinate) { return ImFloor(coordinate + .5f); }

/// appends the points of the quarter circle of `radius` which rounds the corner at `corner`, from the point on the corner's
/// horizontal edge to the one on its vertical edge; `inward` points from the corner into the rounded rectangle
void appendQuarterCirclePoints(std::vector<ImVec2>& points, ImVec2 corner, ImVec2 inward, float radius) {
    const int arcPoints = std::max(4, static_cast<int>(radius * .5f));
    for (int index = 0; index <= arcPoints; ++index) {
        const float angle = .5f * std::numbers::pi_v<float> * static_cast<float>(index) / static_cast<float>(arcPoints);
        points.push_back(corner + ImVec2{inward.x * radius * (1.f - std::sin(angle)), inward.y * radius * (1.f - std::cos(angle))});
    }
}

/// positive: the points run clockwise on the screen, whose y axis points down
[[nodiscard]] float signedDoubleArea(std::span<const ImVec2> points) {
    float area = 0.f;
    for (std::size_t index = 0UZ; index < points.size(); ++index) {
        const ImVec2 point = points[index];
        const ImVec2 next  = points[(index + 1UZ) % points.size()];
        area += point.x * next.y - next.x * point.y;
    }
    return area;
}

/// fills the polygon of `points`, concave or not, wound either way
void fillPolygon(ImDrawList* drawList, std::span<const ImVec2> points, ImU32 color) {
    // a point repeated would leave ImGui's triangulation of a concave shape no ear to cut at
    std::vector<ImVec2> distinctPoints;
    for (const ImVec2 point : points) {
        if (distinctPoints.empty() || ImLengthSqr(point - distinctPoints.back()) > kSamePointDistanceSquared) {
            distinctPoints.push_back(point);
        }
    }
    if (distinctPoints.size() > 1UZ && ImLengthSqr(distinctPoints.front() - distinctPoints.back()) <= kSamePointDistanceSquared) {
        distinctPoints.pop_back();
    }
    // ImGui fills only shapes wound clockwise on the screen correctly
    if (signedDoubleArea(distinctPoints) < 0.f) {
        std::ranges::reverse(distinctPoints);
    }
    drawList->AddConcavePolyFilled(distinctPoints.data(), static_cast<int>(distinctPoints.size()), color);
}

/// how far each rounded corner of `outline` reaches along the edge band and along the side band, from the outer corner
[[nodiscard]] ImVec2 cornerSizeOfOutline(const Outline& outline) {
    // the outer rounding needs room along both bands, the inner rounding begins where the other band ends
    return ImVec2{std::max(outline.outerRounding, outline.sideBandThickness + outline.innerRounding), std::max(outline.outerRounding, outline.edgeBandThickness + outline.innerRounding)};
}

/// the curved corner where a side band and an edge band meet, with its rounded outer corner and its rounded inner corner
void drawCurvedCorner(ImDrawList* drawList, const Outline& outline, const Corner& corner, ImU32 color) {
    const float  side     = outline.sideBandThickness;
    const float  edge     = outline.edgeBandThickness;
    const ImVec2 size     = cornerSizeOfOutline(outline);
    const ImVec2 origin   = {corner.isLeft ? outline.outer.Min.x : outline.outer.Max.x, corner.isTop ? outline.outer.Min.y : outline.outer.Max.y};
    const ImVec2 inward   = {corner.isLeft ? 1.f : -1.f, corner.isTop ? 1.f : -1.f};
    const auto   toScreen = [&origin, &inward](float alongEdge, float alongSide) { return origin + ImVec2{inward.x * alongEdge, inward.y * alongSide}; };

    // one polygon: shapes which share an edge would each cover the pixels on that edge only partly, leaving a line between them
    std::vector<ImVec2> points{toScreen(size.x, 0.f)};
    appendQuarterCirclePoints(points, origin, inward, std::min({outline.outerRounding, size.x, size.y}));
    points.push_back(toScreen(0.f, size.y));
    points.push_back(toScreen(side, size.y));
    std::vector<ImVec2> innerCorner;
    appendQuarterCirclePoints(innerCorner, toScreen(side, edge), inward, outline.innerRounding);
    points.insert(points.end(), innerCorner.rbegin(), innerCorner.rend());
    points.push_back(toScreen(size.x, edge));
    fillPolygon(drawList, points, color);
}

/// the straight parts of the bands of `outline`
void drawStraightBands(ImDrawList* drawList, const Outline& outline, ImU32 color) {
    const ImRect& outer = outline.outer;
    // into the curved corners, an anti-aliased edge's width past where their outer rounding begins, so that the anti-aliased
    // edges of the curved corners lie on the bands
    const float from      = std::max(0.f, outline.outerRounding - kAntiAliasedEdgeWidth);
    const auto  rectangle = [drawList, color](ImVec2 min, ImVec2 max) {
        if (max.x > min.x && max.y > min.y) {
            drawList->AddRectFilled(min, max, color);
        }
    };
    rectangle({outer.Min.x + from, outer.Min.y}, {outer.Max.x - from, outer.Min.y + outline.edgeBandThickness});
    rectangle({outer.Min.x + from, outer.Max.y - outline.edgeBandThickness}, {outer.Max.x - from, outer.Max.y});
    rectangle({outer.Min.x, outer.Min.y + from}, {outer.Min.x + outline.sideBandThickness, outer.Max.y - from});
    rectangle({outer.Max.x - outline.sideBandThickness, outer.Min.y + from}, {outer.Max.x, outer.Max.y - from});
}

} // namespace

void drawOutline(ImDrawList* drawList, const Outline& outline, std::span<const Segment> segments) {
    for (const Segment& segment : segments) {
        if (segment.region.GetWidth() <= 0.f || segment.region.GetHeight() <= 0.f) {
            continue;
        }
        drawList->PushClipRect(segment.region.Min, segment.region.Max, true);
        for (const Corner& corner : kCorners) {
            drawCurvedCorner(drawList, outline, corner, segment.color);
        }
        drawStraightBands(drawList, outline, segment.color);
        drawList->PopClipRect();
    }
}

ImRect makeRectPixelAligned(const ImRect& rect) { return ImRect{ImVec2{pixelAligned(rect.Min.x), pixelAligned(rect.Min.y)}, ImVec2{pixelAligned(rect.Max.x), pixelAligned(rect.Max.y)}}; }

std::array<ImRect, 3UZ> regionsOfThreeSegmentsAlongAxis(const ImRect& outer, ImGuiAxis alongAxis, float middleFraction, float gap) {
    const auto  axis             = static_cast<std::size_t>(alongAxis);
    const float halfMiddleLength = .5f * middleFraction * (outer.Max[axis] - outer.Min[axis]);
    const float middleStart      = outer.GetCenter()[axis] - halfMiddleLength;
    const float middleEnd        = outer.GetCenter()[axis] + halfMiddleLength;
    const auto  regionBetween    = [&outer, axis](float start, float end) {
        ImRect region    = outer;
        region.Min[axis] = start;
        region.Max[axis] = end;
        return makeRectPixelAligned(region);
    };
    return {regionBetween(outer.Min[axis], middleStart - .5f * gap), regionBetween(middleStart + .5f * gap, middleEnd - .5f * gap), regionBetween(middleEnd + .5f * gap, outer.Max[axis])};
}

std::vector<ImRect> regionsOfColumnBetweenGaps(const ImRect& column, std::span<const ImRect> gaps, float margin) {
    std::vector<ImRect> sortedGaps(gaps.begin(), gaps.end());
    std::ranges::sort(sortedGaps, {}, [](const ImRect& gap) { return gap.Min.y; });
    std::vector<ImRect> regions;
    float               regionTop = column.Min.y;
    for (const ImRect& gap : sortedGaps) {
        if (const float regionBottom = std::min(gap.Min.y - margin, column.Max.y); regionBottom > regionTop) {
            regions.push_back(makeRectPixelAligned(ImRect{ImVec2{column.Min.x, regionTop}, ImVec2{column.Max.x, regionBottom}}));
        }
        regionTop = std::max(regionTop, gap.Max.y + margin);
    }
    if (column.Max.y > regionTop) {
        regions.push_back(makeRectPixelAligned(ImRect{ImVec2{column.Min.x, regionTop}, column.Max}));
    }
    return regions;
}

} // namespace gr::od::lcars
