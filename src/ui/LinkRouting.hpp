#ifndef OPENDIGITIZER_UI_LINKROUTING_HPP
#define OPENDIGITIZER_UI_LINKROUTING_HPP

#include <cstddef>
#include <span>
#include <string_view>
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
    std::size_t maxCleanBends    = 2UZ;  // automatic: a link back is angled when it needs no more bends, a forward one with any number, neither when a block is in the way
    float       alignedTolerance = .05f; // of a port direction off its axis

    bool operator==(const Options&) const = default;
};

struct Route {
    std::vector<Point> corners; // empty: curved; else from the source port to the target port, each run horizontal or vertical
    std::vector<Point> drawn;   // the corners with a hop where a horizontal run crosses a vertical run of another group
};

[[nodiscard]] std::vector<Route> route(std::span<const Link> links, std::span<const Box> blocks, Style style, const Options& options = {});

/// whether the polylines touch or cross, as a stroke drawn across a link; by the orientation test of Cormen et al., Introduction to Algorithms, §33.1
[[nodiscard]] bool isCrossedBy(std::span<const Point> path, std::span<const Point> stroke);

/// the run all paths take together from their common start, up to where the first leaves it; empty if they start apart
[[nodiscard]] std::vector<Point> sharedPrefix(std::span<const std::vector<Point>> paths);

struct BusLink {                        // a link as the choice of buses sees it
    std::size_t      signal      = 0UZ; // its output port
    std::size_t      sourceBlock = 0UZ;
    std::size_t      targetBlock = 0UZ;
    Point            direction{}; // of its output port: the side of the block it leaves
    std::string_view valueType{};
    std::string_view portName{};         // of its output port
    bool             isMergeable = true; // neither curved nor otherwise drawn alone
};

inline constexpr std::size_t kBusMinimumSignals = 3UZ;

/// link indices per bus, in link order: the mergeable links leaving one side of a block from `kBusMinimumSignals` or more output ports
/// of one value type whose names start alike: in their first three characters, in `in`, or in all of a port list's name before its '#'
[[nodiscard]] std::vector<std::vector<std::size_t>> busCandidates(std::span<const BusLink> links);

/// of the candidates, routed from one joint each as `routes`, those drawn as a bus: one whose links run together for 1.5 stubs as a whole;
/// of any other, its links into one block from `kBusMinimumSignals` or more output ports, and the rest of its links if those run together
[[nodiscard]] std::vector<std::vector<std::size_t>> busesRunningTogether(std::span<const std::vector<std::size_t>> candidates, std::span<const BusLink> links, std::span<const Route> routes, const Options& options = {});

} // namespace gr::od::link_routing

#endif // OPENDIGITIZER_UI_LINKROUTING_HPP
