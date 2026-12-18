#include "SvgLayout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

namespace gr::od::layout {

using detail::roundToPixel;
using detail::stretchedCoordinate;

namespace {

constexpr LayoutSize kAutoSize{.kind = LayoutSize::Kind::Auto, .value = 0.f};
constexpr LayoutSize kContentSize{.kind = LayoutSize::Kind::Content, .value = 0.f};

struct Interval {
    float min = 0.f;
    float max = 0.f;

    [[nodiscard]] float length() const { return max - min; }
    [[nodiscard]] float center() const { return .5f * (min + max); }
};

[[nodiscard]] Interval intervalOfRectAlongAxis(const ImRect& rect, ImGuiAxis axis) { return {.min = rect.Min[indexOfAxis(axis)], .max = rect.Max[indexOfAxis(axis)]}; }

[[nodiscard]] bool isMainAxisOfBox(DisplayMode displayMode, ImGuiAxis axis) { return (displayMode == DisplayMode::hbox && axis == ImGuiAxis_X) || (displayMode == DisplayMode::vbox && axis == ImGuiAxis_Y); }

[[nodiscard]] std::size_t columnCountOfGrid(const LayoutNode& grid) { return std::max(1UZ, grid.gridColumns.size()); }

[[nodiscard]] std::size_t trackOfChildAlongAxis(const LayoutNode& container, ImGuiAxis axis, std::size_t childIndex) {
    if (container.displayMode == DisplayMode::grid) {
        return axis == ImGuiAxis_X ? childIndex % columnCountOfGrid(container) : childIndex / columnCountOfGrid(container);
    }
    return isMainAxisOfBox(container.displayMode, axis) ? childIndex : 0UZ;
}

[[nodiscard]] std::optional<float> lengthOfNonAutoSize(const LayoutSize& size, float contentLength, float containerLength) {
    using enum LayoutSize::Kind;
    switch (size.kind) {
    case Content: return contentLength;
    case Pixels: return size.value;
    case Percent: return size.value * containerLength / 100.f;
    case Auto: return std::nullopt;
    }
    return std::nullopt;
}

[[nodiscard]] float requestedLengthOfSize(const LayoutSize& size, float contentLength) { return size.kind == LayoutSize::Kind::Pixels ? size.value : contentLength; }

/// the consecutive intervals of tracks of `sizes`, starting at the start of the container. `auto` tracks share what the
/// others leave of the container, and when nothing is left the tracks continue past the end of the container
[[nodiscard]] std::vector<Interval> placeTracksInContainer(const std::vector<LayoutSize>& sizes, const std::vector<float>& contentLengths, const Interval& container) {
    std::vector<std::optional<float>> nonAutoLengths;
    float                             nonAutoTotal = 0.f;
    for (std::size_t i = 0UZ; i < sizes.size(); ++i) {
        nonAutoLengths.push_back(lengthOfNonAutoSize(sizes[i], contentLengths[i], container.length()));
        nonAutoTotal += nonAutoLengths.back().value_or(0.f);
    }
    const auto  autoCount  = std::count(nonAutoLengths.begin(), nonAutoLengths.end(), std::nullopt);
    const float autoLength = autoCount == 0 ? 0.f : std::max(0.f, (container.length() - nonAutoTotal) / static_cast<float>(autoCount));

    std::vector<Interval> intervals;
    float                 position = container.min;
    for (const std::optional<float>& length : nonAutoLengths) {
        intervals.push_back({.min = position, .max = position + length.value_or(autoLength)});
        position = intervals.back().max;
    }
    return intervals;
}

/// an item of `length` centered in `cell`. An item longer than its cell starts at the start of the cell and overflows
/// its end
[[nodiscard]] Interval centerItemInCell(float length, const Interval& cell) {
    const float min = cell.min + std::max(0.f, .5f * (cell.length() - length));
    return {.min = min, .max = min + length};
}

/// the widest interval centered on `center` that fits into `share`, which is empty, at the nearest edge
/// of `share`, when `center` lies outside it
[[nodiscard]] Interval widestIntervalAroundPointInsideShare(float center, const Interval& share) {
    const float centerInShare = std::clamp(center, share.min, share.max);
    const float halfLength    = std::min(centerInShare - share.min, share.max - centerInShare);
    return {.min = centerInShare - halfLength, .max = centerInShare + halfLength};
}

struct LayoutPlacement {
    const SvgLayout&         layout;
    const std::vector<bool>& displayed;
    const PreferredSizes&    preferredSizes;
    NodeRegionRects          rectOfNode = NodeRegionRects(layout.nodes.size());

    [[nodiscard]] std::vector<std::size_t> displayedChildrenOfNode(std::size_t node) const {
        return layout.nodes[node].children | std::views::filter([this](std::size_t child) { return displayed[child]; }) | std::ranges::to<std::vector>();
    }

    [[nodiscard]] LayoutSize sizeOfNodeAlongAxis(std::size_t node, ImGuiAxis axis) const {
        const LayoutNode& layoutNode = layout.nodes[node];
        if (axis == ImGuiAxis_Y) {
            return layoutNode.verticalSize;
        }
        if (layoutNode.aspectRatio == AspectRatio::square) {
            return {.kind = LayoutSize::Kind::Pixels, .value = rectOfNode[node]->GetHeight()};
        }
        return layoutNode.horizontalSize;
    }

    [[nodiscard]] float preferredLengthOfLeafAlongAxis(std::size_t node, ImGuiAxis axis) const {
        const auto found = preferredSizes.find(layout.nodes[node].widget);
        if (found == preferredSizes.end()) {
            return 0.f;
        }
        const PreferredSize& preferred = found->second;
        if (axis == ImGuiAxis_X && preferred.widthPerHeight > 0.f) {
            return preferred.widthPerHeight * rectOfNode[node]->GetHeight();
        }
        return preferred.size[indexOfAxis(axis)];
    }

    [[nodiscard]] std::vector<LayoutSize> trackSizesOfContainerAlongAxis(std::size_t container, ImGuiAxis axis, const std::vector<std::size_t>& children) const {
        const LayoutNode& containerNode = layout.nodes[container];
        if (isMainAxisOfBox(containerNode.displayMode, axis)) {
            return children | std::views::transform([this, axis](std::size_t child) { return sizeOfNodeAlongAxis(child, axis); }) | std::ranges::to<std::vector>();
        }
        if (containerNode.displayMode != DisplayMode::grid) {
            return {kAutoSize}; // across a box and in a stack, the cell of every child is the whole container
        }
        if (axis == ImGuiAxis_X) {
            return containerNode.gridColumns.empty() ? std::vector{kAutoSize} : containerNode.gridColumns;
        }
        const std::size_t       columnCount = columnCountOfGrid(containerNode);
        std::vector<LayoutSize> rows        = containerNode.gridRows;
        rows.resize(std::max(rows.size(), (children.size() + columnCount - 1UZ) / columnCount), kContentSize);
        return rows;
    }

    [[nodiscard]] std::vector<float> contentLengthsOfTracks(std::size_t container, ImGuiAxis axis, const std::vector<std::size_t>& children, std::size_t trackCount) const {
        std::vector<float> contentLengths(trackCount, 0.f);
        for (std::size_t childIndex = 0UZ; childIndex < children.size(); ++childIndex) {
            const std::size_t child         = children[childIndex];
            float&            contentLength = contentLengths[trackOfChildAlongAxis(layout.nodes[container], axis, childIndex)];
            contentLength                   = std::max(contentLength, requestedLengthOfSize(sizeOfNodeAlongAxis(child, axis), contentLengthOfNodeAlongAxis(child, axis)));
        }
        return contentLengths;
    }

    [[nodiscard]] float contentLengthOfNodeAlongAxis(std::size_t node, ImGuiAxis axis) const {
        if (layout.nodes[node].displayMode == DisplayMode::none) {
            return preferredLengthOfLeafAlongAxis(node, axis);
        }
        const std::vector<std::size_t> children       = displayedChildrenOfNode(node);
        const std::vector<LayoutSize>  trackSizes     = trackSizesOfContainerAlongAxis(node, axis, children);
        const std::vector<float>       contentLengths = contentLengthsOfTracks(node, axis, children, trackSizes.size());
        float                          total          = 0.f;
        for (std::size_t track = 0UZ; track < trackSizes.size(); ++track) {
            total += requestedLengthOfSize(trackSizes[track], contentLengths[track]);
        }
        return total;
    }

    [[nodiscard]] Interval intervalOfChildInCellAlongAxis(std::size_t child, ImGuiAxis axis, const Interval& cell, bool alongMainAxisOfBox, float parentCenter) const {
        // along the main axis of a box, the cell of a child is a track of the size of the child
        if (alongMainAxisOfBox) {
            return layout.nodes[child].alignIn == AlignIn::parent ? widestIntervalAroundPointInsideShare(parentCenter, cell) : cell;
        }
        return centerItemInCell(lengthOfNonAutoSize(sizeOfNodeAlongAxis(child, axis), contentLengthOfNodeAlongAxis(child, axis), cell.length()).value_or(cell.length()), cell);
    }

    void placeNodeAlongAxis(std::size_t node, ImGuiAxis axis, const Interval& unlimited) {
        const Interval interval{.min = std::clamp(unlimited.min, -kMaxLayoutPixels, kMaxLayoutPixels), .max = std::clamp(unlimited.max, -kMaxLayoutPixels, kMaxLayoutPixels)};
        ImRect&        rect         = rectOfNode[node] ? *rectOfNode[node] : rectOfNode[node].emplace();
        rect.Min[indexOfAxis(axis)] = interval.min;
        rect.Max[indexOfAxis(axis)] = interval.max;
        const LayoutNode& container = layout.nodes[node];
        if (container.displayMode == DisplayMode::none) {
            return;
        }
        const std::vector<std::size_t> children   = displayedChildrenOfNode(node);
        const std::vector<LayoutSize>  trackSizes = trackSizesOfContainerAlongAxis(node, axis, children);
        const std::vector<Interval>    cells      = placeTracksInContainer(trackSizes, contentLengthsOfTracks(node, axis, children, trackSizes.size()), interval);
        for (std::size_t childIndex = 0UZ; childIndex < children.size(); ++childIndex) {
            const Interval& cell = cells[trackOfChildAlongAxis(container, axis, childIndex)];
            placeNodeAlongAxis(children[childIndex], axis, intervalOfChildInCellAlongAxis(children[childIndex], axis, cell, isMainAxisOfBox(container.displayMode, axis), interval.center()));
        }
    }

    void placeSubtreeAlongAxis(std::size_t node, ImGuiAxis axis, const Interval& interval) {
        placeNodeAlongAxis(node, axis, interval);
        // rounding each edge on its own keeps the edges that neighbors share in common
        for (std::optional<ImRect>& rect : rectOfNode) {
            if (rect) {
                rect->Min[indexOfAxis(axis)] = roundToPixel(rect->Min[indexOfAxis(axis)]);
                rect->Max[indexOfAxis(axis)] = roundToPixel(rect->Max[indexOfAxis(axis)]);
            }
        }
    }
};

[[nodiscard]] bool isRootDisplayed(const SvgLayout& layout, const std::vector<bool>& displayed) { return !layout.nodes.empty() && displayed.front(); }

[[nodiscard]] NodeRegionRects placeDrawing(const SvgLayout& layout, const std::vector<bool>& displayed, const ImRect& root, const PreferredSizes& preferredSizes) {
    const Drawing& drawing = *layout.drawing;
    const auto     place   = [&drawing, &root](ImGuiAxis axis, float coordinate) {
        const std::size_t index = indexOfAxis(axis);
        return roundToPixel(root.Min[index] + stretchedCoordinate(drawing.bands[index], drawing.size[index], root.GetSize()[index], coordinate));
    };
    LayoutPlacement placement{.layout = layout, .displayed = displayed, .preferredSizes = preferredSizes};
    if (placement.rectOfNode.empty()) {
        return {};
    }
    placement.rectOfNode.front() = ImRect{ImVec2{roundToPixel(root.Min.x), roundToPixel(root.Min.y)}, ImVec2{roundToPixel(root.Max.x), roundToPixel(root.Max.y)}};
    for (std::size_t node = 1UZ; node < layout.nodes.size(); ++node) {
        if (!displayed[node] || !detail::liesWhereDrawn(layout.nodes, node)) {
            continue;
        }
        const ImRect& drawn = layout.nodes[node].drawnRect;
        const ImRect  rect{ImVec2{place(ImGuiAxis_X, drawn.Min.x), place(ImGuiAxis_Y, drawn.Min.y)}, ImVec2{place(ImGuiAxis_X, drawn.Max.x), place(ImGuiAxis_Y, drawn.Max.y)}};
        // a region lays out what it holds, heights first as for the root
        placement.placeSubtreeAlongAxis(node, ImGuiAxis_Y, intervalOfRectAlongAxis(rect, ImGuiAxis_Y));
        placement.placeSubtreeAlongAxis(node, ImGuiAxis_X, intervalOfRectAlongAxis(rect, ImGuiAxis_X));
    }
    return std::move(placement.rectOfNode);
}

[[nodiscard]] float drawingLengthForAreaLength(const Drawing& drawing, std::size_t axis, float from, float to, float length) {
    constexpr float kProbedGrowth = 1024.f;
    const auto      areaLength    = [&drawing, axis, from, to](float drawingLength) { return stretchedCoordinate(drawing.bands[axis], drawing.size[axis], drawingLength, to) - stretchedCoordinate(drawing.bands[axis], drawing.size[axis], drawingLength, from); };
    const float     growth        = (areaLength(drawing.size[axis] + kProbedGrowth) - areaLength(drawing.size[axis])) / kProbedGrowth;
    return growth > 0.f ? drawing.size[axis] + (length - areaLength(drawing.size[axis])) / growth : drawing.size[axis];
}

[[nodiscard]] ImVec2 preferredSizeOfDrawing(const SvgLayout& layout, const std::vector<bool>& displayed, const PreferredSizes& preferredSizes) {
    const Drawing& drawing = *layout.drawing;
    ImVec2         size;
    for (const std::size_t axis : {indexOfAxis(ImGuiAxis_X), indexOfAxis(ImGuiAxis_Y)}) {
        size[axis] = drawing.size[axis];
        for (const StretchBand& band : drawing.bands[axis]) {
            size[axis] -= band.to - band.from;
        }
    }
    LayoutPlacement placement{.layout = layout, .displayed = displayed, .preferredSizes = preferredSizes};
    for (std::size_t node = 1UZ; node < layout.nodes.size(); ++node) {
        const auto preferred = preferredSizes.find(layout.nodes[node].widget);
        const bool isRegion  = layout.nodes[node].displayMode != DisplayMode::none;
        if (!displayed[node] || !detail::liesWhereDrawn(layout.nodes, node) || (!isRegion && preferred == preferredSizes.end())) {
            continue;
        }
        const ImRect& drawn = layout.nodes[node].drawnRect;
        ImVec2        areaSize;
        if (isRegion) {
            areaSize.y = placement.contentLengthOfNodeAlongAxis(node, ImGuiAxis_Y);
            placement.placeSubtreeAlongAxis(node, ImGuiAxis_Y, {.min = 0.f, .max = areaSize.y});
            areaSize.x = placement.contentLengthOfNodeAlongAxis(node, ImGuiAxis_X);
        } else {
            areaSize = preferred->second.size;
        }
        for (const std::size_t axis : {indexOfAxis(ImGuiAxis_X), indexOfAxis(ImGuiAxis_Y)}) {
            size[axis] = std::max(size[axis], drawingLengthForAreaLength(drawing, axis, drawn.Min[axis], drawn.Max[axis], areaSize[axis]));
        }
    }
    return size;
}

} // namespace

float detail::stretchedCoordinate(std::span<const StretchBand> bands, float drawnLength, float length, float coordinate) {
    float sharedFraction = 0.f;
    float unsharedLength = 0.f;
    for (const StretchBand& band : bands) {
        if (band.share >= 0.f) {
            sharedFraction += band.share;
        } else {
            unsharedLength += band.to - band.from;
        }
    }
    const float unsharedFraction = unsharedLength > 0.f ? std::max(0.f, 1.f - sharedFraction) : 0.f;
    const float toShare          = sharedFraction > 1.f || (unsharedLength <= 0.f && sharedFraction > 0.f) ? 1.f / sharedFraction : 1.f;
    const float growth           = length - drawnLength;
    const auto  stretched        = [&](float at) {
        float offset = 0.f;
        for (const StretchBand& band : bands) {
            if (at <= band.from) {
                break;
            }
            const float drawn    = band.to - band.from;
            const float fraction = band.share >= 0.f ? band.share * toShare : unsharedFraction * drawn / unsharedLength;
            const float width    = std::max(0.f, drawn + growth * fraction);
            if (at < band.to) {
                return band.from + offset + (at - band.from) * width / drawn;
            }
            offset += width - drawn;
        }
        return at + offset;
    };
    const float end = stretched(drawnLength); // longer than `length` where the parts that do not stretch do not fit
    return end > length && end > 0.f ? stretched(coordinate) * length / end : stretched(coordinate);
}

NodeRegionRects resolveLayout(const SvgLayout& layout, const std::vector<bool>& displayed, const ImRect& root, const PreferredSizes& preferredSizes) {
    NodeRegionRects placed;
    if (layout.drawing && isRootDisplayed(layout, displayed)) {
        placed = placeDrawing(layout, displayed, root, preferredSizes);
    } else {
        LayoutPlacement placement{.layout = layout, .displayed = displayed, .preferredSizes = preferredSizes};
        if (isRootDisplayed(layout, displayed)) {
            // widths may depend on the placed heights (square items, widgets with an aspect ratio), heights never on widths
            placement.placeSubtreeAlongAxis(0UZ, ImGuiAxis_Y, intervalOfRectAlongAxis(root, ImGuiAxis_Y));
            placement.placeSubtreeAlongAxis(0UZ, ImGuiAxis_X, intervalOfRectAlongAxis(root, ImGuiAxis_X));
        }
        placed = std::move(placement.rectOfNode);
    }
    for (std::optional<ImRect>& rect : placed) {
        if (rect && !std::ranges::all_of(std::array{rect->Min.x, rect->Min.y, rect->Max.x, rect->Max.y}, [](float coordinate) { return std::isfinite(coordinate); })) {
            rect.reset();
        }
    }
    return placed;
}

ImVec2 calculateLayoutPreferredSize(const SvgLayout& layout, const std::vector<bool>& displayed, const PreferredSizes& preferredSizes) {
    if (!isRootDisplayed(layout, displayed)) {
        return {};
    }
    if (layout.drawing) {
        return preferredSizeOfDrawing(layout, displayed, preferredSizes);
    }
    LayoutPlacement placement{.layout = layout, .displayed = displayed, .preferredSizes = preferredSizes};
    const float     height = placement.contentLengthOfNodeAlongAxis(0UZ, ImGuiAxis_Y);
    placement.placeSubtreeAlongAxis(0UZ, ImGuiAxis_Y, {.min = 0.f, .max = height});
    return {placement.contentLengthOfNodeAlongAxis(0UZ, ImGuiAxis_X), height};
}

} // namespace gr::od::layout
