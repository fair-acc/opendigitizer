#include <boost/ut.hpp>

#include "LinkRouting.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <string_view>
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

[[nodiscard]] BusLink output(std::size_t signal, std::string_view portName, std::string_view valueType = "float32", std::size_t sourceBlock = 0UZ, Point direction = kRight, std::size_t targetBlock = 1UZ, bool isMergeable = true) { return {.signal = signal, .sourceBlock = sourceBlock, .targetBlock = targetBlock, .direction = direction, .valueType = valueType, .portName = portName, .isMergeable = isMergeable}; }

[[nodiscard]] std::size_t bendsOf(const Route& route) { return route.corners.size() < 2UZ ? 0UZ : route.corners.size() - 2UZ; }

} // namespace

const suite<"LinkRouting"> linkRoutingTests = [] {
    "curved draws every link as the node editor's Bézier"_test = [] {
        const std::vector links{link({0.f, 0.f}, kRight, {100.f, 0.f}, kLeft)};
        expect(route(links, {}, Style::curved).front().corners.empty());
    };

    "of routes with the same bends and length, the one running midway between the ports"_test = [] {
        const std::vector links{link({0.f, 0.f}, kRight, {100.f, 60.f}, kLeft)};
        const auto        corners = route(links, {}, Style::angled).front().corners;
        expect(corners.size() == 4UZ && corners[1].x == 50.f) << "its vertical run halfway, a stub from neither port";
    };

    "of routes with the same bends, the one keeping the clearance from a block it passes"_test = [] {
        const Box         block{.min = {103.f, 20.f}, .max = {150.f, 80.f}};
        const std::vector links{link({0.f, 0.f}, kRight, {200.f, 100.f}, kLeft)};
        const auto        routes  = route(links, std::vector{block}, Style::angled);
        const auto&       corners = routes.front().corners;
        expect(eq(bendsOf(routes.front()), 2UZ) && !entersBox(corners, block));
        const float runX = corners[1].x;
        expect(runX <= block.min.x - Options{}.clearance || runX >= block.max.x + Options{}.clearance) << "not midway, 3 units from the block's edge";
    };

    "a block farther from the midway run than the clearance leaves that run midway"_test = [] {
        const Box         block{.min = {110.f, 20.f}, .max = {150.f, 80.f}};
        const std::vector links{link({0.f, 0.f}, kRight, {200.f, 100.f}, kLeft)};
        const auto        routes = route(links, std::vector{block}, Style::angled);
        expect(eq(bendsOf(routes.front()), 2UZ) && eq(routes.front().corners[1].x, 100.f)) << "10 units from the block's edge, the clearance being 8";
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

    "a forward link into the bottom input of a block below its source: angled in automatic, up into the port, as a curve would hook"_test = [] {
        const std::vector links{link({0.f, 0.f}, kRight, {100.f, 60.f}, kDown)};
        const auto        routed  = route(links, {}, Style::automatic);
        const auto&       corners = routed.front().corners;
        expect(fatal(ge(corners.size(), 2UZ))) << "angled, with more bends than a clean route has";
        expect(isOrthogonal(corners));
        const Point& last   = corners.back();
        const Point& before = corners[corners.size() - 2UZ];
        expect(eq(last.x, before.x) && lt(last.y, before.y)) << "the last run rises into the port";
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

    "a forward link into a bottom input, a block below that input: angled in automatic, round the block"_test = [] {
        const std::vector<Box> blocks{{{80.f, -100.f}, {160.f, -60.f}}};
        const std::vector      links{link({0.f, 0.f}, kRight, {120.f, -200.f}, kDown)};
        const auto             routed  = route(links, blocks, Style::automatic);
        const auto&            corners = routed.front().corners;
        expect(!corners.empty() >> fatal) << "a curve would run under the block";
        expect(isOrthogonal(corners) && !entersBox(corners, blocks.front()));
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

    "a stroke crosses a link path exactly where two of their segments intersect"_test = [] {
        struct Row {
            const char*        description;
            std::vector<Point> path;
            std::vector<Point> stroke;
            bool               crossed;
        };
        const std::vector<Point> angled{{0.f, 0.f}, {100.f, 0.f}, {100.f, 100.f}, {200.f, 100.f}};
        for (const Row& row : {
                 Row{"across", {{0.f, 0.f}, {100.f, 0.f}}, {{50.f, -10.f}, {50.f, 10.f}}, true},
                 Row{"parallel beside it", {{0.f, 0.f}, {100.f, 0.f}}, {{0.f, 5.f}, {100.f, 5.f}}, false},
                 Row{"touching its end", {{0.f, 0.f}, {100.f, 0.f}}, {{100.f, 0.f}, {120.f, 20.f}}, true},
                 Row{"along it, overlapping", {{0.f, 0.f}, {100.f, 0.f}}, {{80.f, 0.f}, {150.f, 0.f}}, true},
                 Row{"in line with it, beyond its end", {{0.f, 0.f}, {100.f, 0.f}}, {{110.f, 0.f}, {150.f, 0.f}}, false},
                 Row{"short of it", {{0.f, 0.f}, {100.f, 0.f}}, {{50.f, 10.f}, {50.f, 2.f}}, false},
                 Row{"across the vertical run of an angled path", angled, {{80.f, 50.f}, {120.f, 60.f}}, true},
                 Row{"in the corner of an angled path, touching nothing", angled, {{20.f, 20.f}, {80.f, 80.f}}, false},
                 Row{"a stroke of several segments across the last run", angled, {{0.f, 150.f}, {140.f, 150.f}, {150.f, 80.f}}, true},
             }) {
            expect(eq(isCrossedBy(row.path, row.stroke), row.crossed)) << row.description;
        }
    };

    "a link marked curved stays curved in any style"_test = [] {
        auto links      = std::vector{link({0.f, 0.f}, kRight, {100.f, 0.f}, kLeft)};
        links[0].curved = true;
        expect(route(links, {}, Style::angled).front().corners.empty());
    };
};

const suite<"sharedPrefix"> sharedPrefixTests = [] {
    "paths share the run from their common start up to where the first leaves it"_test = [] {
        struct Row {
            std::string_view                name;
            std::vector<std::vector<Point>> paths;
            std::vector<Point>              shared;
        };
        const std::vector<Row> rows{
            {"one path is its own run", {{{0, 0}, {10, 0}, {10, 20}}}, {{0, 0}, {10, 0}, {10, 20}}},
            {"two turning apart at a common corner", {{{0, 0}, {18, 0}, {18, -30}}, {{0, 0}, {18, 0}, {18, 30}}}, {{0, 0}, {18, 0}}},
            {"one running straight on while the others turn off part-way", {{{0, 0}, {18, 0}, {18, -30}, {36, -30}}, {{0, 0}, {36, 0}}, {{0, 0}, {18, 0}, {18, 30}, {36, 30}}}, {{0, 0}, {18, 0}}},
            {"one turning off before the end of another's straight run", {{{0, 0}, {40, 0}}, {{0, 0}, {25, 0}, {25, 10}}}, {{0, 0}, {25, 0}}},
            {"one ending on another's path", {{{0, 0}, {10, 0}, {10, 10}}, {{0, 0}, {10, 0}}}, {{0, 0}, {10, 0}}},
            {"a degenerate corner does not end the run", {{{0, 0}, {10, 0}, {10, 0}, {20, 0}}, {{0, 0}, {20, 0}}}, {{0, 0}, {10, 0}, {20, 0}}},
            {"apart from the start", {{{0, 0}, {10, 0}}, {{0, 0}, {0, 10}}}, {{0, 0}}},
            {"starting apart", {{{0, 0}, {10, 0}}, {{0, 5}, {10, 5}}}, {}},
            {"no paths", {}, {}},
        };
        for (const Row& row : rows) {
            const auto shared = sharedPrefix(row.paths);
            expect(eq(shared.size(), row.shared.size())) << row.name;
            for (const auto& [actual, expected] : std::views::zip(shared, row.shared)) {
                expect(approx(actual.x, expected.x, .01f) && approx(actual.y, expected.y, .01f)) << row.name;
            }
        }
    };
};

const suite<"buses"> busTests = [] {
    using Buses = std::vector<std::vector<std::size_t>>;

    "links leaving one side of a block from three or more outputs of one value type and name start are a bus"_test = [] {
        struct Row {
            std::string_view     name;
            std::vector<BusLink> links;
            Buses                buses;
        };
        const std::vector<Row> rows{
            {"three outputs whose names start alike", {output(0UZ, "bandLow"), output(1UZ, "bandMiddle"), output(2UZ, "bandHigh")}, {{0UZ, 1UZ, 2UZ}}},
            {"two outputs are too few", {output(0UZ, "bandLow"), output(1UZ, "bandHigh")}, {}},
            {"one output feeding three inputs is one signal", {output(0UZ, "bandLow"), output(0UZ, "bandLow"), output(0UZ, "bandLow")}, {}},
            {"both links of an output join its bus", {output(0UZ, "bandLow"), output(0UZ, "bandLow"), output(1UZ, "bandMiddle"), output(2UZ, "bandHigh")}, {{0UZ, 1UZ, 2UZ, 3UZ}}},
            {"an output of another value type stays out", {output(0UZ, "bandLow"), output(1UZ, "bandMiddle"), output(2UZ, "bandCounts", "uint32"), output(3UZ, "bandHigh")}, {{0UZ, 1UZ, 3UZ}}},
            {"an output whose name starts otherwise stays out", {output(0UZ, "bandLow"), output(1UZ, "level"), output(2UZ, "bandMiddle"), output(3UZ, "bandHigh")}, {{0UZ, 2UZ, 3UZ}}},
            {"two characters alike are too few", {output(0UZ, "bass"), output(1UZ, "band"), output(2UZ, "base")}, {}},
            {"names starting with in are alike", {output(0UZ, "in"), output(1UZ, "inner"), output(2UZ, "index")}, {{0UZ, 1UZ, 2UZ}}},
            {"the members of a port list are alike, another list's are not", {output(0UZ, "p#0"), output(1UZ, "p#1"), output(2UZ, "q#0"), output(3UZ, "p#2")}, {{0UZ, 1UZ, 3UZ}}},
            {"an output on another side of the block stays out", {output(0UZ, "out0"), output(1UZ, "out1"), output(2UZ, "out2", "float32", 0UZ, kDown), output(3UZ, "out3")}, {{0UZ, 1UZ, 3UZ}}},
            {"another block's outputs are another bus, each in link order", {output(0UZ, "out0"), output(3UZ, "out0", "float32", 2UZ), output(1UZ, "out1"), output(4UZ, "out1", "float32", 2UZ), output(2UZ, "out2"), output(5UZ, "out2", "float32", 2UZ)}, {{0UZ, 2UZ, 4UZ}, {1UZ, 3UZ, 5UZ}}},
            {"a link drawn alone stays out and does not count", {output(0UZ, "out0"), output(1UZ, "out1"), output(2UZ, "out2", "float32", 0UZ, kRight, 1UZ, false)}, {}},
            {"no links", {}, {}},
        };
        for (const Row& row : rows) {
            expect(busCandidates(row.links) == row.buses) << row.name;
        }
    };

    "a bus is drawn where its links run together for a stub and a half, and always for three outputs into one block"_test = [] {
        struct Row {
            std::string_view                name;
            std::vector<std::size_t>        targetBlocks; // per link, each of its own output
            std::vector<std::vector<Point>> paths;        // from the joint at {0, 0}; the stub is 12
            Buses                           buses;
        };
        const std::vector<Point> up5{{0, 0}, {5, 0}, {5, -30}};
        const std::vector<Row>   rows{
              {"into three blocks, together for 18: one bus", {1UZ, 2UZ, 3UZ}, {{{0, 0}, {18, 0}, {18, -30}}, {{0, 0}, {40, 0}}, {{0, 0}, {18, 0}, {18, 30}}}, {{0UZ, 1UZ, 2UZ}}},
              {"into three blocks, together for 10: no bus", {1UZ, 2UZ, 3UZ}, {{{0, 0}, {10, 0}, {10, -30}}, {{0, 0}, {40, 0}}, {{0, 0}, {10, 0}, {10, 30}}}, {}},
              {"into one block, together for 10: a bus all the same", {1UZ, 1UZ, 1UZ}, {{{0, 0}, {10, 0}, {10, -30}}, {{0, 0}, {40, 0}}, {{0, 0}, {10, 0}, {10, 30}}}, {{0UZ, 1UZ, 2UZ}}},
              {"three into one block and one elsewhere, together for 5: the three", {1UZ, 2UZ, 1UZ, 1UZ}, {up5, {{0, 0}, {40, 0}}, up5, up5}, {{0UZ, 2UZ, 3UZ}}},
              {"three into one block, the other three together for 20: two buses", {1UZ, 1UZ, 1UZ, 2UZ, 3UZ, 4UZ}, {up5, up5, up5, {{0, 0}, {20, 0}, {20, 10}}, {{0, 0}, {40, 0}}, {{0, 0}, {20, 0}, {20, 30}}}, {{0UZ, 1UZ, 2UZ}, {3UZ, 4UZ, 5UZ}}},
              {"three into one block, the other two together for 20: two are too few", {1UZ, 1UZ, 1UZ, 2UZ, 3UZ}, {up5, up5, up5, {{0, 0}, {20, 0}, {20, 10}}, {{0, 0}, {40, 0}}}, {{0UZ, 1UZ, 2UZ}}},
        };
        for (const Row& row : rows) {
            std::vector<BusLink>     links;
            std::vector<Route>       routes;
            std::vector<std::size_t> candidate;
            for (std::size_t i = 0UZ; i < row.paths.size(); ++i) {
                links.push_back(output(i, "out", "float32", 0UZ, kRight, row.targetBlocks[i]));
                routes.push_back({.corners = row.paths[i], .drawn = {}});
                candidate.push_back(i);
            }
            expect(busesRunningTogether(Buses(1UZ, candidate), links, routes) == row.buses) << row.name;
        }
    };
};

int main() { /* tests are statically executed */ }
