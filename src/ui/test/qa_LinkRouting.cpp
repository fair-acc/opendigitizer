#include <boost/ut.hpp>

#include "LinkRouting.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace boost::ut;
using namespace gr::od::link_routing;

namespace {

constexpr Point kRight{1.f, 0.f};
constexpr Point kLeft{-1.f, 0.f};
constexpr Point kUp{0.f, -1.f};
constexpr Point kDown{0.f, 1.f};

[[nodiscard]] Link link(Point from, Point fromDirection, Point to, Point toDirection, std::size_t group = 0UZ) { return {.source = {from, fromDirection}, .target = {to, toDirection}, .group = group}; }

[[nodiscard]] bool isOrthogonal(const std::vector<Point>& corners) {
    for (std::size_t i = 1UZ; i < corners.size(); ++i) {
        if (std::abs(corners[i].x - corners[i - 1UZ].x) > .5f && std::abs(corners[i].y - corners[i - 1UZ].y) > .5f) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool entersBox(const std::vector<Point>& corners, const Box& box) {
    for (std::size_t i = 1UZ; i < corners.size(); ++i) {
        const Point a = corners[i - 1UZ];
        const Point b = corners[i];
        for (int s = 0; s <= 50; ++s) {
            const float t = static_cast<float>(s) / 50.f;
            const Point p{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
            if (p.x > box.min.x + 1.f && p.x < box.max.x - 1.f && p.y > box.min.y + 1.f && p.y < box.max.y - 1.f) {
                return true;
            }
        }
    }
    return false;
}

[[nodiscard]] std::size_t bendsOf(const Route& route) { return route.corners.size() < 2UZ ? 0UZ : route.corners.size() - 2UZ; }

} // namespace

const suite<"LinkRouting"> linkRoutingTests = [] {
    "curved draws every link as the node editor's Bézier"_test = [] {
        const std::vector links{link({0.f, 0.f}, kRight, {100.f, 0.f}, kLeft)};
        expect(route(links, {}, Style::curved).front().corners.empty());
    };

    "ports facing each other on one row: a straight run"_test = [] {
        const std::vector links{link({0.f, 10.f}, kRight, {100.f, 10.f}, kLeft)};
        const auto        routes = route(links, {}, Style::automatic);
        expect(eq(routes.front().corners.size(), 2UZ)) << "no bend";
    };

    "ports on different rows: two bends, the vertical run between them"_test = [] {
        const std::vector links{link({0.f, 10.f}, kRight, {100.f, 60.f}, kLeft)};
        const auto        routed  = route(links, {}, Style::automatic);
        const auto&       corners = routed.front().corners;
        expect(eq(corners.size(), 4UZ) >> fatal);
        expect(isOrthogonal(corners));
        expect(gt(corners[1].x, 0.f) && lt(corners[1].x, 100.f)) << "the vertical run lies between the ports";
    };

    "a delay's bottom output into a gain's left input below it: one bend"_test = [] {
        const std::vector links{link({50.f, 40.f}, kDown, {120.f, 80.f}, kLeft)};
        const auto        routed = route(links, {}, Style::automatic);
        const auto&       route0 = routed.front();
        expect(eq(bendsOf(route0), 1UZ));
        expect(isOrthogonal(route0.corners));
    };

    "an adder's top output into the bottom input of the adder above: a straight run"_test = [] {
        const std::vector links{link({20.f, 100.f}, kUp, {20.f, 40.f}, kDown)};
        expect(eq(route(links, {}, Style::automatic).front().corners.size(), 2UZ));
    };

    "a link back to the left: curved in automatic, around the blocks when angled"_test = [] {
        const std::vector<Box> blocks{{{100.f, 0.f}, {200.f, 60.f}}, {{-200.f, 0.f}, {-100.f, 60.f}}};
        const std::vector      links{link({200.f, 30.f}, kRight, {-200.f, 30.f}, kLeft)};
        expect(route(links, blocks, Style::automatic).front().corners.empty()) << "more bends than a clean route has";
        const auto  routed  = route(links, blocks, Style::angled);
        const auto& corners = routed.front().corners;
        expect(isOrthogonal(corners));
        expect(std::ranges::none_of(blocks, [&](const Box& box) { return entersBox(corners, box); })) << "clear of every block";
    };

    "a block in the way of the two-bend route: the vertical run goes round it"_test = [] {
        const std::vector<Box> blocks{{{90.f, 20.f}, {110.f, 50.f}}};
        const std::vector      links{link({0.f, 10.f}, kRight, {200.f, 60.f}, kLeft)};
        const auto             routed  = route(links, blocks, Style::automatic);
        const auto&            corners = routed.front().corners;
        expect(!corners.empty() >> fatal);
        expect(!entersBox(corners, blocks.front()));
    };

    "a port facing diagonally, as on a circle: curved in automatic"_test = [] {
        const std::vector links{link({0.f, 0.f}, {.7071f, .7071f}, {100.f, 60.f}, kLeft)};
        expect(route(links, {}, Style::automatic).front().corners.empty());
        expect(!route(links, {}, Style::angled).front().corners.empty()) << "angled snaps it to its nearer axis";
    };

    "overlapping vertical runs of two sources move apart by the separation"_test = [] {
        const std::vector links{link({0.f, 0.f}, kRight, {100.f, 100.f}, kLeft, 1UZ), link({0.f, 20.f}, kRight, {100.f, 80.f}, kLeft, 2UZ)};
        const Options     options{.separation = 4.f};
        const auto        routes = route(links, {}, Style::automatic, options);
        expect((eq(routes[0].corners.size(), 4UZ) && eq(routes[1].corners.size(), 4UZ)) >> fatal);
        expect(ge(std::abs(routes[0].corners[1].x - routes[1].corners[1].x), options.separation - 1e-3f)) << "the vertical runs are apart";
        expect(isOrthogonal(routes[0].corners) && isOrthogonal(routes[1].corners));
    };

    "links of one output share their trunk"_test = [] {
        const std::vector links{link({0.f, 0.f}, kRight, {100.f, 100.f}, kLeft, 1UZ), link({0.f, 0.f}, kRight, {100.f, 80.f}, kLeft, 1UZ)};
        const auto        routes = route(links, {}, Style::automatic);
        expect((ge(routes[0].corners.size(), 2UZ) && ge(routes[1].corners.size(), 2UZ)) >> fatal);
        expect(eq(routes[0].corners[1].x, routes[1].corners[1].x));
    };

    "a horizontal run hops over a vertical run it crosses"_test = [] {
        const Options     options{.hopRadius = 4.f};
        const std::vector links{link({0.f, 50.f}, kRight, {200.f, 50.f}, kLeft, 1UZ), link({80.f, 0.f}, kRight, {160.f, 100.f}, kLeft, 2UZ)};
        const auto        routes  = route(links, {}, Style::automatic, options);
        const auto&       hopping = routes[0];
        expect((eq(hopping.corners.size(), 2UZ) && ge(routes[1].corners.size(), 2UZ)) >> fatal);
        const float crossingX = routes[1].corners[1].x;
        const auto  over      = std::ranges::count_if(hopping.drawn, [&](const Point& p) { return p.y < 50.f - 1.f && std::abs(p.x - crossingX) <= options.hopRadius + 1e-3f; });
        expect(gt(over, 0)) << "the drawn run rises over the crossing";
        expect(std::ranges::all_of(routes[1].drawn, [&](const Point& p) { return std::abs(p.x - crossingX) < 1e-3f || p.y <= 0.f + 1e-3f || p.y >= 100.f - 1e-3f || std::abs(p.y - routes[1].corners[1].y) < 1e-3f; })) << "the vertical run stays straight";
    };

    "two links stepping down through one gap take the tracks on which they do not cross"_test = [] {
        const std::vector links{link({0.f, 0.f}, kRight, {200.f, 100.f}, kLeft, 1UZ), link({0.f, 50.f}, kRight, {200.f, 150.f}, kLeft, 2UZ)};
        const auto        routes = route(links, {}, Style::automatic);
        expect((eq(routes[0].corners.size(), 4UZ) && eq(routes[1].corners.size(), 4UZ)) >> fatal);
        expect(lt(routes[1].corners[1].x, routes[0].corners[1].x)) << "the link ending lower turns down first";
        expect(eq(routes[0].drawn.size(), routes[0].corners.size()) && eq(routes[1].drawn.size(), routes[1].corners.size())) << "no hop: nothing crosses";
    };

    "hops closer than their width merge into one"_test = [] {
        const Options     options{.hopRadius = 4.f};
        const std::vector links{link({0.f, 50.f}, kRight, {200.f, 50.f}, kLeft, 1UZ), link({80.f, 0.f}, kRight, {160.f, 100.f}, kLeft, 2UZ), link({80.f, 10.f}, kRight, {160.f, 110.f}, kLeft, 3UZ)};
        const auto        routes = route(links, {}, Style::automatic, options);
        const auto&       drawn  = routes[0].drawn;
        expect((ge(routes[1].corners.size(), 2UZ) && ge(routes[2].corners.size(), 2UZ)) >> fatal);
        expect(lt(std::abs(routes[1].corners[1].x - routes[2].corners[1].x), 2.f * options.hopRadius) >> fatal) << "the vertical runs lie closer than a hop is wide";
        std::size_t rises = 0UZ;
        for (std::size_t i = 1UZ; i < drawn.size(); ++i) {
            rises += drawn[i].y < drawn[i - 1UZ].y - 1e-3f && (i == 1UZ || drawn[i - 1UZ].y >= drawn[i - 2UZ].y - 1e-3f) ? 1UZ : 0UZ;
        }
        expect(eq(rises, 1UZ)) << "one arc over both";
    };

    "a link marked curved stays curved in any style"_test = [] {
        auto links      = std::vector{link({0.f, 0.f}, kRight, {100.f, 0.f}, kLeft)};
        links[0].curved = true;
        expect(route(links, {}, Style::angled).front().corners.empty());
    };
};

int main() { /* tests are statically executed */ }
