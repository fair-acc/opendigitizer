#ifndef OPENDIGITIZER_UI_LINKROUTING_HPP
#define OPENDIGITIZER_UI_LINKROUTING_HPP

#include <cstddef>
#include <span>
#include <vector>

namespace gr::od::link_routing {

struct Point {
    float x = 0.f;
    float y = 0.f;

    bool operator==(const Point&) const = default;
};

struct Box {
    Point min;
    Point max;

    bool operator==(const Box&) const = default;
};

struct End {
    Point at;
    Point direction; // outwards from the port, of unit length

    bool operator==(const End&) const = default;
};

struct Link {
    End         source;
    End         target;
    std::size_t group  = 0UZ;   // links of one output port share their trunk: they are neither separated nor hop over each other
    bool        curved = false; // in any style

    bool operator==(const Link&) const = default;
};

enum class Style { curved, angled, automatic };

struct Options {
    float       stub             = 12.f;
    float       separation       = 2.f; // between parallel runs of different groups: twice the link thickness
    float       hopRadius        = 4.f;
    float       clearance        = 8.f;  // around a block, for a run that goes round it
    std::size_t maxCleanBends    = 2UZ;  // automatic: angled when no more bends are needed and no block is in the way
    float       alignedTolerance = .05f; // of a port direction off its axis

    bool operator==(const Options&) const = default;
};

struct Route {
    std::vector<Point> corners; // empty: curved; else from the source port to the target port, each run horizontal or vertical
    std::vector<Point> drawn;   // the corners with a hop where a horizontal run crosses a vertical run of another group
};

[[nodiscard]] std::vector<Route> route(std::span<const Link> links, std::span<const Box> blocks, Style style, const Options& options = {});

/// the run all paths take together from their common start, up to where the first leaves it; empty if they start apart
[[nodiscard]] std::vector<Point> sharedPrefix(std::span<const std::vector<Point>> paths);

} // namespace gr::od::link_routing

#endif // OPENDIGITIZER_UI_LINKROUTING_HPP
