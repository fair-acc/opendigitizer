#include "LinkRouting.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <ranges>
#include <set>
#include <tuple>
#include <utility>

namespace gr::od::link_routing {

namespace {

[[nodiscard]] bool same(float a, float b) { return std::abs(a - b) < .5f; }

[[nodiscard]] Point operator+(Point a, Point b) { return {a.x + b.x, a.y + b.y}; }
[[nodiscard]] Point operator*(Point a, float s) { return {a.x * s, a.y * s}; }

[[nodiscard]] Point transposed(Point p) { return {p.y, p.x}; }

[[nodiscard]] bool isAligned(Point direction, float tolerance) { return std::min(std::abs(direction.x), std::abs(direction.y)) < tolerance; }

[[nodiscard]] Point axisOf(Point direction) {
    if (std::abs(direction.x) >= std::abs(direction.y)) {
        return {direction.x < 0.f ? -1.f : 1.f, 0.f};
    }
    return {0.f, direction.y < 0.f ? -1.f : 1.f};
}

// nullopt: a run turns back on the one before it
[[nodiscard]] std::optional<std::vector<Point>> withoutCollinearCorners(const std::vector<Point>& points) {
    std::vector<Point> result;
    for (const Point& point : points) {
        if (!result.empty() && same(result.back().x, point.x) && same(result.back().y, point.y)) {
            continue;
        }
        if (result.size() >= 2UZ) {
            const Point& a          = result[result.size() - 2UZ];
            const Point& b          = result.back();
            const bool   vertical   = same(a.x, b.x) && same(b.x, point.x);
            const bool   horizontal = same(a.y, b.y) && same(b.y, point.y);
            if (vertical || horizontal) {
                if ((vertical ? (b.y - a.y) * (point.y - b.y) : (b.x - a.x) * (point.x - b.x)) < 0.f) {
                    return std::nullopt;
                }
                result.back() = point;
                continue;
            }
        }
        result.push_back(point);
    }
    return result;
}

[[nodiscard]] bool isOrthogonal(const std::vector<Point>& points) {
    return std::ranges::all_of(std::views::iota(1UZ, points.size()), [&](std::size_t i) { return same(points[i - 1UZ].x, points[i].x) || same(points[i - 1UZ].y, points[i].y); });
}

[[nodiscard]] bool runEntersBox(Point a, Point b, const Box& box) {
    constexpr float kInset = 1.f;
    const Box       inner{.min = {box.min.x + kInset, box.min.y + kInset}, .max = {box.max.x - kInset, box.max.y - kInset}};
    if (same(a.y, b.y)) {
        return a.y > inner.min.y && a.y < inner.max.y && std::max(a.x, b.x) > inner.min.x && std::min(a.x, b.x) < inner.max.x;
    }
    return a.x > inner.min.x && a.x < inner.max.x && std::max(a.y, b.y) > inner.min.y && std::min(a.y, b.y) < inner.max.y;
}

[[nodiscard]] std::size_t blocksEntered(const std::vector<Point>& points, std::span<const Box> blocks) {
    return static_cast<std::size_t>(std::ranges::count_if(blocks, [&](const Box& box) { return std::ranges::any_of(std::views::iota(1UZ, points.size()), [&](std::size_t i) { return runEntersBox(points[i - 1UZ], points[i], box); }); }));
}

[[nodiscard]] std::size_t blocksGrazed(const std::vector<Point>& points, std::span<const Box> blocks, float clearance) { // by a run between the stubs, nearer than `clearance`
    const auto grown = blocks | std::views::transform([clearance](const Box& box) { return Box{.min = {box.min.x - clearance, box.min.y - clearance}, .max = {box.max.x + clearance, box.max.y + clearance}}; }) | std::ranges::to<std::vector>();
    return points.size() < 4UZ ? 0UZ : blocksEntered(std::vector(points.begin() + 1, points.end() - 1), grown);
}

[[nodiscard]] float lengthOf(const std::vector<Point>& points) {
    float length = 0.f;
    for (std::size_t i = 1UZ; i < points.size(); ++i) {
        length += std::abs(points[i].x - points[i - 1UZ].x) + std::abs(points[i].y - points[i - 1UZ].y);
    }
    return length;
}

struct Candidate {
    std::vector<Point> points;
    std::size_t        blocked = 0UZ;
    std::size_t        bends   = 0UZ;
    std::size_t        grazed  = 0UZ;
    float              length  = 0.f;
};

// fewest blocks entered, then fewest bends, then fewest blocks passed nearer than the clearance, then shortest; on a tie a run midway between the ports before one beside a port
[[nodiscard]] std::optional<Candidate> bestRoute(const Link& link, std::span<const Box> blocks, std::size_t maxBends, const Options& options) {
    const Point a = link.source.at + axisOf(link.source.direction) * options.stub;
    const Point b = link.target.at + axisOf(link.target.direction) * options.stub;

    std::vector<float> xs{(a.x + b.x) / 2.f, a.x, b.x};
    std::vector<float> ys{(a.y + b.y) / 2.f, a.y, b.y};
    const float        reach = 2.f * options.clearance;
    const auto         near  = [&](const Box& box) { return box.max.x >= std::min(a.x, b.x) - reach && box.min.x <= std::max(a.x, b.x) + reach && box.max.y >= std::min(a.y, b.y) - reach && box.min.y <= std::max(a.y, b.y) + reach; };
    for (const Box& box : blocks | std::views::filter(near)) {
        xs.insert(xs.end(), {box.min.x - options.clearance, box.max.x + options.clearance});
        ys.insert(ys.end(), {box.min.y - options.clearance, box.max.y + options.clearance});
    }

    std::vector<std::vector<Point>> shapes{{a, b}};
    for (const float x : xs) {
        shapes.push_back({a, {x, a.y}, {x, b.y}, b});
    }
    for (const float y : ys) {
        shapes.push_back({a, {a.x, y}, {b.x, y}, b});
    }
    shapes.push_back({a, {b.x, a.y}, b});
    shapes.push_back({a, {a.x, b.y}, b});
    if (maxBends > 2UZ) {
        for (const float x : xs) {
            for (const float y : ys) {
                shapes.push_back({a, {a.x, y}, {x, y}, {x, b.y}, b});
                shapes.push_back({a, {x, a.y}, {x, y}, {b.x, y}, b});
            }
        }
    }

    std::optional<Candidate> best;
    const auto               key = [](const Candidate& c) { return std::tuple{c.blocked, c.bends, c.grazed, c.length}; };
    for (auto& shape : shapes) {
        shape.insert(shape.begin(), link.source.at);
        shape.push_back(link.target.at);
        auto points = withoutCollinearCorners(shape);
        if (!points || points->size() < 2UZ || !isOrthogonal(*points)) {
            continue;
        }
        Candidate candidate{.points = std::move(*points)};
        candidate.blocked = blocksEntered(candidate.points, blocks);
        candidate.bends   = candidate.points.size() - 2UZ;
        candidate.grazed  = blocksGrazed(candidate.points, blocks, options.clearance);
        candidate.length  = lengthOf(candidate.points);
        if (!best || key(candidate) < key(*best)) {
            best = std::move(candidate);
        }
    }
    return best;
}

// a run between two bends, seen as vertical: it moves sideways without detaching its link from the ports
struct Track {
    std::size_t route;
    std::size_t index; // from corners[index] to corners[index + 1]
    std::size_t group;
    float       x;
    Point       before; // the far end of the run leading in
    Point       after;  // the far end of the run leading out
    float       top;
    float       bottom;
};

[[nodiscard]] std::vector<Track> tracksOf(const std::vector<Route>& routes, std::span<const Link> links, bool vertical) {
    const auto         local = [vertical](Point p) { return vertical ? p : transposed(p); };
    std::vector<Track> tracks;
    for (std::size_t r = 0UZ; r < routes.size(); ++r) {
        const auto& corners = routes[r].corners;
        for (std::size_t i = 1UZ; i + 2UZ < corners.size(); ++i) {
            const Point a = local(corners[i]);
            const Point b = local(corners[i + 1UZ]);
            if (same(a.x, b.x)) {
                tracks.push_back({.route = r, .index = i, .group = links[r].group, .x = a.x, .before = local(corners[i - 1UZ]), .after = local(corners[i + 2UZ]), .top = std::min(a.y, b.y), .bottom = std::max(a.y, b.y)});
            }
        }
    }
    return tracks;
}

[[nodiscard]] bool crosses(Point from, Point to, float x, float top, float bottom) { return x > std::min(from.x, to.x) && x < std::max(from.x, to.x) && from.y > top && from.y < bottom; }

// with `left` just left of `right`: the runs leading in and out of each across the other's track
[[nodiscard]] std::size_t crossingsOf(const Track& left, const Track& right) {
    const float middle = (left.x + right.x) / 2.f;
    std::size_t n      = 0UZ;
    for (const auto& [own, other, x, otherX] : {std::tuple{left, right, middle - .25f, middle + .25f}, std::tuple{right, left, middle + .25f, middle - .25f}}) {
        n += crosses(own.before, Point{x, own.before.y}, otherX, other.top, other.bottom) ? 1UZ : 0UZ;
        n += crosses(own.after, Point{x, own.after.y}, otherX, other.top, other.bottom) ? 1UZ : 0UZ;
    }
    return n;
}

// runs of different groups near one another along a stretch share a channel: each gets its own track, ordered for the fewest crossings
void assignTracks(std::vector<Route>& routes, std::span<const Link> links, const Options& options) {
    const float reach = options.clearance;
    for (const bool vertical : {true, false}) {
        auto tracks = tracksOf(routes, links, vertical);
        std::ranges::sort(tracks, {}, &Track::x);
        std::vector<bool> done(tracks.size(), false);
        for (std::size_t seed = 0UZ; seed < tracks.size(); ++seed) {
            if (done[seed]) {
                continue;
            }
            std::vector<std::size_t> channel{seed};
            done[seed] = true;
            for (std::size_t k = 0UZ; k < channel.size(); ++k) {
                const Track& member = tracks[channel[k]];
                for (std::size_t j = 0UZ; j < tracks.size(); ++j) {
                    const Track& other = tracks[j];
                    if (!done[j] && std::abs(other.x - member.x) < reach && other.top < member.bottom + options.hopRadius && member.top < other.bottom + options.hopRadius) {
                        done[j] = true;
                        channel.push_back(j);
                    }
                }
            }
            if (channel.size() < 2UZ) {
                continue;
            }
            std::ranges::sort(channel, {}, [&](std::size_t t) { return tracks[t].x; });
            for (bool swapped = true; swapped;) {
                swapped = false;
                for (std::size_t k = 1UZ; k < channel.size(); ++k) {
                    if (crossingsOf(tracks[channel[k]], tracks[channel[k - 1UZ]]) < crossingsOf(tracks[channel[k - 1UZ]], tracks[channel[k]])) {
                        std::swap(channel[k - 1UZ], channel[k]);
                        swapped = true;
                    }
                }
            }
            std::vector<float> offset(channel.size(), 0.f);
            for (std::size_t k = 1UZ; k < channel.size(); ++k) {
                for (std::size_t j = 0UZ; j < k; ++j) {
                    const Track& left  = tracks[channel[j]];
                    const Track& right = tracks[channel[k]];
                    const float  gap   = left.group == right.group && same(left.x, right.x) ? 0.f : crossingsOf(left, right) > 0UZ ? 2.f * options.hopRadius + options.separation : options.separation;
                    offset[k]          = std::max(offset[k], offset[j] + gap);
                }
            }
            float meanX = 0.f;
            for (const std::size_t t : channel) {
                meanX += tracks[t].x;
            }
            const float start = meanX / static_cast<float>(channel.size()) - offset.back() / 2.f;
            for (std::size_t k = 0UZ; k < channel.size(); ++k) {
                const Track& track                                                       = tracks[channel[k]];
                auto&        corners                                                     = routes[track.route].corners;
                (vertical ? corners[track.index].x : corners[track.index].y)             = start + offset[k];
                (vertical ? corners[track.index + 1UZ].x : corners[track.index + 1UZ].y) = start + offset[k];
            }
        }
    }
}

// a half circle where a horizontal run crosses a vertical run of another group; hops closer than their width merge into one
void addHops(std::vector<Route>& routes, std::span<const Link> links, const Options& options) {
    constexpr std::size_t kArcSegments = 8UZ;
    for (std::size_t r = 0UZ; r < routes.size(); ++r) {
        Route& route = routes[r];
        if (route.corners.empty()) {
            continue;
        }
        route.drawn = {route.corners.front()};
        for (std::size_t i = 1UZ; i < route.corners.size(); ++i) {
            const Point a = route.corners[i - 1UZ];
            const Point b = route.corners[i];
            if (same(a.y, b.y) && !same(a.x, b.x)) {
                std::vector<float> crossings;
                for (std::size_t o = 0UZ; o < routes.size(); ++o) {
                    if (links[o].group == links[r].group) {
                        continue;
                    }
                    const auto& others = routes[o].corners;
                    for (std::size_t j = 1UZ; j < others.size(); ++j) {
                        if (same(others[j - 1UZ].x, others[j].x) && crosses(a, b, others[j].x, std::min(others[j - 1UZ].y, others[j].y), std::max(others[j - 1UZ].y, others[j].y))) {
                            crossings.push_back(others[j].x);
                        }
                    }
                }
                const float sign = b.x > a.x ? 1.f : -1.f;
                std::ranges::sort(crossings, {}, [sign](float x) { return x * sign; });
                for (std::size_t c = 0UZ; c < crossings.size();) {
                    std::size_t last = c;
                    while (last + 1UZ < crossings.size() && std::abs(crossings[last + 1UZ] - crossings[last]) < 2.f * options.hopRadius) {
                        ++last;
                    }
                    const float from   = std::clamp(crossings[c] - sign * options.hopRadius, std::min(a.x, b.x), std::max(a.x, b.x));
                    const float to     = std::clamp(crossings[last] + sign * options.hopRadius, std::min(a.x, b.x), std::max(a.x, b.x));
                    const float centre = (from + to) / 2.f;
                    const float half   = (to - from) / 2.f;
                    for (std::size_t s = 0UZ; s <= kArcSegments; ++s) {
                        const float angle = std::numbers::pi_v<float> * static_cast<float>(s) / static_cast<float>(kArcSegments);
                        route.drawn.push_back({centre - half * std::cos(angle), a.y - options.hopRadius * std::sin(angle)});
                    }
                    c = last + 1UZ;
                }
            }
            route.drawn.push_back(b);
        }
    }
}

} // namespace

std::vector<Route> route(std::span<const Link> links, std::span<const Box> blocks, Style style, const Options& options) {
    std::vector<Route> routes(links.size());
    if (style == Style::curved) {
        return routes;
    }
    const bool automatic = style == Style::automatic;
    for (std::size_t i = 0UZ; i < links.size(); ++i) {
        const Link& link = links[i];
        if (link.curved || (automatic && !(isAligned(link.source.direction, options.alignedTolerance) && isAligned(link.target.direction, options.alignedTolerance)))) {
            continue;
        }
        const Point       chord        = {link.target.at.x - link.source.at.x, link.target.at.y - link.source.at.y};
        const auto        dot          = [](Point a, Point b) { return a.x * b.x + a.y * b.y; };
        const bool        facesOneWay  = dot(link.source.direction, link.target.direction) > .99f; // into a feedback path: a C either way
        const bool        runsForward  = !facesOneWay && dot(chord, link.source.direction) >= 0.f;
        const std::size_t allowedBends = automatic && !runsForward ? options.maxCleanBends : std::numeric_limits<std::size_t>::max();
        auto              best         = bestRoute(link, blocks, allowedBends, options);
        if (best && !(automatic && (best->blocked > 0UZ || best->bends > allowedBends))) {
            routes[i].corners = std::move(best->points);
        }
    }
    assignTracks(routes, links, options);
    addHops(routes, links, options);
    return routes;
}

bool isCrossedBy(std::span<const Point> path, std::span<const Point> stroke) {
    const auto turn     = [](Point from, Point to, Point point) { return (to.x - from.x) * (point.y - from.y) - (to.y - from.y) * (point.x - from.x); };
    const auto isWithin = [](Point a, Point b, Point point) { return std::min(a.x, b.x) <= point.x && point.x <= std::max(a.x, b.x) && std::min(a.y, b.y) <= point.y && point.y <= std::max(a.y, b.y); };
    const auto meet     = [&](Point p0, Point p1, Point q0, Point q1) {
        const float p0Side   = turn(q0, q1, p0);
        const float p1Side   = turn(q0, q1, p1);
        const float q0Side   = turn(p0, p1, q0);
        const float q1Side   = turn(p0, p1, q1);
        const bool  straddle = ((p0Side > 0.f && p1Side < 0.f) || (p0Side < 0.f && p1Side > 0.f)) && ((q0Side > 0.f && q1Side < 0.f) || (q0Side < 0.f && q1Side > 0.f));
        return straddle || (p0Side == 0.f && isWithin(q0, q1, p0)) || (p1Side == 0.f && isWithin(q0, q1, p1)) || (q0Side == 0.f && isWithin(p0, p1, q0)) || (q1Side == 0.f && isWithin(p0, p1, q1));
    };
    for (const auto& [p0, p1] : std::views::zip(path, path | std::views::drop(1))) {
        for (const auto& [q0, q1] : std::views::zip(stroke, stroke | std::views::drop(1))) {
            if (meet(p0, p1, q0, q1)) {
                return true;
            }
        }
    }
    return false;
}

std::vector<Point> sharedPrefix(std::span<const std::vector<Point>> paths) {
    constexpr float kSamePlace = .5f;
    const auto      isNear     = [](Point a, Point b) { return std::abs(a.x - b.x) < kSamePlace && std::abs(a.y - b.y) < kSamePlace; };
    if (paths.empty() || std::ranges::any_of(paths, [&](const std::vector<Point>& path) { return path.empty() || !isNear(path.front(), paths.front().front()); })) {
        return {};
    }
    std::vector<Point>       prefix{paths.front().front()};
    std::vector<std::size_t> heading(paths.size(), 1UZ); // the corner each path runs to next
    while (std::ranges::all_of(std::views::iota(0UZ, paths.size()), [&](std::size_t i) { return heading[i] < paths[i].size(); })) {
        const Point at        = prefix.back();
        const auto  remaining = std::views::iota(0UZ, paths.size()) | std::views::transform([&](std::size_t i) { return std::hypot(paths[i][heading[i]].x - at.x, paths[i][heading[i]].y - at.y); }) | std::ranges::to<std::vector>();
        if (const auto reached = std::ranges::find_if(remaining, [](float length) { return length < kSamePlace; }); reached != remaining.end()) {
            ++heading[static_cast<std::size_t>(reached - remaining.begin())];
            continue;
        }
        const auto  directionOf = [&](std::size_t i) { return Point{(paths[i][heading[i]].x - at.x) / remaining[i], (paths[i][heading[i]].y - at.y) / remaining[i]}; };
        const Point direction   = directionOf(0UZ);
        if (!std::ranges::all_of(std::views::iota(1UZ, paths.size()), [&](std::size_t i) { return std::abs(directionOf(i).x - direction.x) < 1e-3f && std::abs(directionOf(i).y - direction.y) < 1e-3f; })) {
            break;
        }
        const float step = std::ranges::min(remaining);
        prefix.push_back({at.x + direction.x * step, at.y + direction.y * step});
    }
    return prefix;
}

namespace {

[[nodiscard]] std::size_t signalCountOf(std::span<const BusLink> links, std::span<const std::size_t> indices) {
    return (indices | std::views::transform([&](std::size_t index) { return links[index].signal; }) | std::ranges::to<std::set>()).size();
}

template<typename TKey>
void appendByKey(std::vector<std::pair<TKey, std::vector<std::size_t>>>& byKey, const TKey& key, std::size_t index) { // in the order the keys first appear
    const auto found = std::ranges::find(byKey, key, [](const auto& entry) { return entry.first; });
    (found == byKey.end() ? byKey.emplace_back(key, std::vector<std::size_t>{}).second : found->second).push_back(index);
}

} // namespace

std::vector<std::vector<std::size_t>> busCandidates(std::span<const BusLink> links) {
    using Side             = std::tuple<std::size_t, float, float, std::string_view, std::string_view>;
    const auto nameStartOf = [](std::string_view portName) {
        const std::string_view name = portName.substr(0UZ, portName.find('#'));
        return name.substr(0UZ, name.starts_with("in") ? 2UZ : 3UZ);
    };
    std::vector<std::pair<Side, std::vector<std::size_t>>> bySide;
    for (std::size_t index = 0UZ; index < links.size(); ++index) {
        if (const BusLink& link = links[index]; link.isMergeable) {
            appendByKey(bySide, Side{link.sourceBlock, link.direction.x, link.direction.y, link.valueType, nameStartOf(link.portName)}, index);
        }
    }
    return bySide | std::views::values | std::views::filter([&](const std::vector<std::size_t>& indices) { return signalCountOf(links, indices) >= kBusMinimumSignals; }) | std::ranges::to<std::vector>();
}

std::vector<std::vector<std::size_t>> busesRunningTogether(std::span<const std::vector<std::size_t>> candidates, std::span<const BusLink> links, std::span<const Route> routes, const Options& options) {
    const auto runsTogether = [&](std::span<const std::size_t> indices) {
        const auto paths = indices | std::views::transform([&](std::size_t index) { return routes[index].corners; }) | std::ranges::to<std::vector>();
        return lengthOf(sharedPrefix(paths)) >= 1.5f * options.stub;
    };
    std::vector<std::vector<std::size_t>> kept;
    for (const auto& indices : candidates) {
        if (runsTogether(indices)) {
            kept.push_back(indices);
            continue;
        }
        std::vector<std::pair<std::size_t, std::vector<std::size_t>>> byTarget;
        for (const std::size_t index : indices) {
            appendByKey(byTarget, links[index].targetBlock, index);
        }
        std::vector<std::size_t> others;
        for (auto& [target, intoTarget] : byTarget) {
            if (signalCountOf(links, intoTarget) >= kBusMinimumSignals) {
                kept.push_back(std::move(intoTarget));
            } else {
                others.append_range(intoTarget);
            }
        }
        std::ranges::sort(others);
        if (signalCountOf(links, others) >= kBusMinimumSignals && runsTogether(others)) {
            kept.push_back(std::move(others));
        }
    }
    return kept;
}

} // namespace gr::od::link_routing
