#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace gr::od::flowgraph_layout {

struct Size {
    float width  = 0.f;
    float height = 0.f;
};

struct Position {
    float x = 0.f;
    float y = 0.f;

    constexpr bool operator==(const Position&) const = default;
};

struct Edge {
    std::size_t source = 0UZ;
    std::size_t target = 0UZ;

    // displayed port centres, from the top of their nodes
    float sourcePortY = 0.f;
    float targetPortY = 0.f;

    // vertical part of the outward port direction: -1 on top, +1 at the bottom, 0 at the sides
    float sourceDirectionY = 0.f;
    float targetDirectionY = 0.f;
};

struct Options {
    float       horizontalNodeSpacing      = 120.f;
    float       verticalNodeSpacing        = 32.f;
    float       verticalComponentSpacing   = 80.f;
    float       padding                    = 16.f;
    float       columnGapPerUnitEdgeSlope  = .25f;
    float       verticalPortClearance      = 60.f; // a connection leaves a top or bottom port this far before it turns
    float       longEdgeChannelHeight      = 24.f; // kept free in each column a connection passes
    float       packedWidthPerHeight       = 0.f;  // 0: one per row
    std::size_t crossingMinimizationSweeps = 4UZ;
    std::size_t coordinateAssignmentSweeps = 8UZ;
};

/// the orientations a block's frame allows besides mirroring
enum class Frame : std::uint8_t {
    fixed,     // left and right only, as a triangle or trapezoid
    rectangle, // also its inputs on top and its outputs at the bottom
    round,     // also its outputs on top
};

/// the sides a block's ports are drawn on; its glyph and text keep theirs
enum class Orientation : std::uint8_t {
    leftToRight,    // as declared: inputs on the left, outputs on the right, top and bottom ports in place
    rightToLeft,    // mirrored: a block of a feedback path
    topToBottom,    // inputs on top, outputs at the bottom: a delay line
    upward,         // outputs on top, side inputs on the left: an adder chain summing upwards
    upwardMirrored, // outputs on top, side inputs on the right
};

struct PortPoint {
    Position at;
    Position direction; // outwards
};

struct Link {
    PortPoint source;
    PortPoint target;
};

struct Layout {
    std::vector<Position>    positions;
    std::vector<Orientation> orientations;
    std::vector<Link>        links; // per edge, from port to port as drawn
};

/// where a port lies once its block is turned: a port moved to the top or bottom edge sits in its middle
[[nodiscard]] PortPoint orientedPort(Size size, Orientation orientation, float portY, float directionY, bool output);

/// `previousY` (NaN: a new block) keeps an earlier vertical order; `frames` let filter ladders turn as in textbooks
[[nodiscard]] Layout compute(const std::vector<Size>& nodeSizes, const std::vector<Edge>& edges, const Options& options = {}, std::span<const float> previousY = {}, std::span<const Frame> frames = {});

/// per anchor of interchangeable inputs: the higher the source port, the higher the anchor; unconnected ones fill the rest
[[nodiscard]] std::vector<std::size_t> interchangeableInputOrder(std::span<const Position> anchors, std::span<const std::optional<float>> sourceY);

struct WrappedRows {
    std::vector<Position> offsets;       // each block's top left point as an offset from the overall region's top left
    Size                  containerSize; // total size of the area all the blocks fit into
};

/// places the nodes left to right in a container, `gap` apart, wrapping beyond preferredWidth;
/// they grow the container instead of wrapping when minimumContainerWidth is smaller than the gaps plus the first minimumNodesOnFirstRow nodes
[[nodiscard]] WrappedRows computeFixedBlockWrappingWithGap(std::span<const Size> nodeSizes, float minimumContainerWidth, float gap, std::size_t minimumNodesOnFirstRow);

struct Box {
    Position min;
    Position max;
};

struct Opening {
    std::size_t box = 0UZ; // the group's
    Size        growth;    // to the right and down: its top left corner stays
};

/// `boxes`, all groups closed, once those of `openings` open one after the other: each moves only what comes nearer than `gap`, and what that does, by at most its growth, so boxes apart stay apart;
/// boxes joined by one of `links` keep their order left to right
[[nodiscard]] std::vector<Box> withRoomFor(std::vector<Box> boxes, std::span<const Opening> openings, std::span<const std::pair<std::size_t, std::size_t>> links, Position gap);

struct Fit {
    float    scale = 1.f; // area units per content unit, at most 1
    Position offset;      // added to a scaled content point
};

/// content from `contentMin`, `contentSize` large, centred in an area of `areaSize` with `padding` on each side; shrunk to fit, never enlarged
[[nodiscard]] Fit fitInto(Position contentMin, Size contentSize, Size areaSize, float padding);

} // namespace gr::od::flowgraph_layout
