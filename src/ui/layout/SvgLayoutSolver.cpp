#include "SvgLayout.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

namespace gr::od::layout {

namespace {

enum class Axis : std::size_t { Horizontal = 0UZ, Vertical = 1UZ };

constexpr LayoutSize kAutoSize{.kind = LayoutSize::Kind::Auto, .value = 0.f};
constexpr LayoutSize kContentSize{.kind = LayoutSize::Kind::Content, .value = 0.f};

struct Interval {
    float min = 0.f;
    float max = 0.f;

    [[nodiscard]] float length() const { return max - min; }
    [[nodiscard]] float center() const { return .5f * (min + max); }
};

[[nodiscard]] Interval intervalOfRectAlongAxis(const ImRect& rect, Axis axis) { return {.min = rect.Min[std::to_underlying(axis)], .max = rect.Max[std::to_underlying(axis)]}; }

[[nodiscard]] bool isMainAxisOfBox(DisplayMode displayMode, Axis axis) { return (displayMode == DisplayMode::Hbox && axis == Axis::Horizontal) || (displayMode == DisplayMode::Vbox && axis == Axis::Vertical); }

[[nodiscard]] std::size_t columnCountOfGrid(const LayoutNode& grid) { return std::max(1UZ, grid.gridColumns.size()); }

/// the track of a container along `axis` whose cell the displayed child number `childIndex` is placed in
[[nodiscard]] std::size_t trackOfChildAlongAxis(const LayoutNode& container, Axis axis, std::size_t childIndex) {
    if (container.displayMode == DisplayMode::Grid) {
        return axis == Axis::Horizontal ? childIndex % columnCountOfGrid(container) : childIndex / columnCountOfGrid(container);
    }
    return isMainAxisOfBox(container.displayMode, axis) ? childIndex : 0UZ;
}

/// the length of an item or track of `size`, or std::nullopt for `auto`, whose length depends on its neighbors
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

/// the length an item or track of `size` asks of its container: its pixels for a pixel size, its content length otherwise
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

[[nodiscard]] float roundToPixel(float coordinate) {
    // unlike std::round, this rounds a coordinate plus one to one more than the coordinate, also for negative halves, so
    // moving an interval keeps its rounded length
    return std::floor(coordinate + .5f);
}

struct LayoutPlacement {
    const SvgLayout&         layout;
    const std::vector<bool>& displayed;
    const PreferredSizes&    preferredSizes;
    NodeRegionRects          rectOfNode = NodeRegionRects(layout.nodes.size());

    [[nodiscard]] std::vector<std::size_t> displayedChildrenOfNode(std::size_t node) const {
        std::vector<std::size_t> children;
        std::ranges::copy_if(layout.nodes[node].children, std::back_inserter(children), [this](std::size_t child) { return displayed[child]; });
        return children;
    }

    [[nodiscard]] LayoutSize sizeOfNodeAlongAxis(std::size_t node, Axis axis) const {
        const LayoutNode& layoutNode = layout.nodes[node];
        if (axis == Axis::Vertical) {
            return layoutNode.verticalSize;
        }
        if (layoutNode.aspectRatio == AspectRatio::Square) {
            return {.kind = LayoutSize::Kind::Pixels, .value = rectOfNode[node]->GetHeight()};
        }
        return layoutNode.horizontalSize;
    }

    [[nodiscard]] float preferredLengthOfLeafAlongAxis(std::size_t node, Axis axis) const {
        const auto found = preferredSizes.find(layout.nodes[node].widget);
        if (found == preferredSizes.end()) {
            return 0.f;
        }
        const PreferredSize& preferred = found->second;
        if (axis == Axis::Horizontal && preferred.widthPerHeight > 0.f) {
            return preferred.widthPerHeight * rectOfNode[node]->GetHeight();
        }
        return preferred.size[std::to_underlying(axis)];
    }

    [[nodiscard]] std::vector<LayoutSize> trackSizesOfContainerAlongAxis(std::size_t container, Axis axis, const std::vector<std::size_t>& children) const {
        const LayoutNode& containerNode = layout.nodes[container];
        if (isMainAxisOfBox(containerNode.displayMode, axis)) {
            std::vector<LayoutSize> sizes;
            std::ranges::transform(children, std::back_inserter(sizes), [this, axis](std::size_t child) { return sizeOfNodeAlongAxis(child, axis); });
            return sizes;
        }
        if (containerNode.displayMode != DisplayMode::Grid) {
            return {kAutoSize}; // across a box and in a stack, the cell of every child is the whole container
        }
        if (axis == Axis::Horizontal) {
            return containerNode.gridColumns.empty() ? std::vector{kAutoSize} : containerNode.gridColumns;
        }
        const std::size_t       columnCount = columnCountOfGrid(containerNode);
        std::vector<LayoutSize> rows        = containerNode.gridRows;
        rows.resize(std::max(rows.size(), (children.size() + columnCount - 1UZ) / columnCount), kContentSize);
        return rows;
    }

    [[nodiscard]] std::vector<float> contentLengthsOfTracks(std::size_t container, Axis axis, const std::vector<std::size_t>& children, std::size_t trackCount) const {
        std::vector<float> contentLengths(trackCount, 0.f);
        for (std::size_t childIndex = 0UZ; childIndex < children.size(); ++childIndex) {
            const std::size_t child         = children[childIndex];
            float&            contentLength = contentLengths[trackOfChildAlongAxis(layout.nodes[container], axis, childIndex)];
            contentLength                   = std::max(contentLength, requestedLengthOfSize(sizeOfNodeAlongAxis(child, axis), contentLengthOfNodeAlongAxis(child, axis)));
        }
        return contentLengths;
    }

    [[nodiscard]] float contentLengthOfNodeAlongAxis(std::size_t node, Axis axis) const {
        if (layout.nodes[node].displayMode == DisplayMode::None) {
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

    [[nodiscard]] Interval intervalOfChildInCellAlongAxis(std::size_t child, Axis axis, const Interval& cell, bool alongMainAxisOfBox, float parentCenter) const {
        // along the main axis of a box, the cell of a child is a track of the size of the child
        if (alongMainAxisOfBox) {
            return layout.nodes[child].alignIn == AlignIn::Parent ? widestIntervalAroundPointInsideShare(parentCenter, cell) : cell;
        }
        return centerItemInCell(lengthOfNonAutoSize(sizeOfNodeAlongAxis(child, axis), contentLengthOfNodeAlongAxis(child, axis), cell.length()).value_or(cell.length()), cell);
    }

    void placeNodeAlongAxis(std::size_t node, Axis axis, const Interval& interval) {
        ImRect& rect                       = rectOfNode[node] ? *rectOfNode[node] : rectOfNode[node].emplace();
        rect.Min[std::to_underlying(axis)] = interval.min;
        rect.Max[std::to_underlying(axis)] = interval.max;
        const LayoutNode& container        = layout.nodes[node];
        if (container.displayMode == DisplayMode::None) {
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

    void placeRootAlongAxis(Axis axis, const Interval& root) {
        placeNodeAlongAxis(0UZ, axis, root);
        // rounding each edge on its own keeps the edges that neighbors share in common
        for (std::optional<ImRect>& rect : rectOfNode) {
            if (rect) {
                rect->Min[std::to_underlying(axis)] = roundToPixel(rect->Min[std::to_underlying(axis)]);
                rect->Max[std::to_underlying(axis)] = roundToPixel(rect->Max[std::to_underlying(axis)]);
            }
        }
    }
};

[[nodiscard]] bool isRootDisplayed(const SvgLayout& layout, const std::vector<bool>& displayed) { return !layout.nodes.empty() && displayed.front(); }

} // namespace

NodeRegionRects resolveLayout(const SvgLayout& layout, const std::vector<bool>& displayed, const ImRect& root, const PreferredSizes& preferredSizes) {
    LayoutPlacement placement{.layout = layout, .displayed = displayed, .preferredSizes = preferredSizes};
    if (isRootDisplayed(layout, displayed)) {
        // widths may depend on the placed heights (square items, widgets with an aspect ratio), heights never on widths
        placement.placeRootAlongAxis(Axis::Vertical, intervalOfRectAlongAxis(root, Axis::Vertical));
        placement.placeRootAlongAxis(Axis::Horizontal, intervalOfRectAlongAxis(root, Axis::Horizontal));
    }
    return std::move(placement.rectOfNode);
}

ImVec2 calculateLayoutPreferredSize(const SvgLayout& layout, const std::vector<bool>& displayed, const PreferredSizes& preferredSizes) {
    if (!isRootDisplayed(layout, displayed)) {
        return {};
    }
    LayoutPlacement placement{.layout = layout, .displayed = displayed, .preferredSizes = preferredSizes};
    const float     height = placement.contentLengthOfNodeAlongAxis(0UZ, Axis::Vertical);
    placement.placeRootAlongAxis(Axis::Vertical, {.min = 0.f, .max = height});
    return {placement.contentLengthOfNodeAlongAxis(0UZ, Axis::Horizontal), height};
}

} // namespace gr::od::layout
