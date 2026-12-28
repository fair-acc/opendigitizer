#include "../blocks/DataSetSource.hpp"

#include <boost/ut.hpp>

#include <numeric>
#include <ranges>

using namespace boost::ut;
using namespace gr::od;

namespace {

[[nodiscard]] DataSetSource<double> sourceOf(std::string_view source, gr::Size_t nPoints, std::uint64_t seed = 42ULL) {
    DataSetSource<double> block;
    block.expr_string = std::string(source);
    block.n_points    = nPoints;
    block.seed        = seed;
    expect(block.start().has_value() >> fatal) << "the expression compiles";
    return block;
}

} // namespace

const suite<"DataSetSource"> dataSetSourceTests = [] {
    "an expression that does not compile stops the start and a refused change keeps the running expression"_test = [] {
        DataSetSource<double> broken({{"expr_string", "2 * t +"}});
        broken.init(broken.progress);
        expect(!broken.changeStateTo(gr::lifecycle::State::RUNNING).has_value()) << "a block whose expression does not compile does not start";

        DataSetSource<double> running({{"expr_string", "2 * t"}, {"n_points", gr::Size_t{2}}});
        running.init(running.progress);
        expect(running.changeStateTo(gr::lifecycle::State::RUNNING).has_value() >> fatal);
        expect(running.settings().set({{"expr_string", "2 * t +"}}).empty());
        std::ignore = running.settings().applyStagedParameters();
        expect(eq(running.expr_string.value, std::string("2 * t"))) << "the refused expression is not kept";
        expect(std::ranges::equal(running.processOne(std::uint8_t{1}).signal_values, std::vector{0., 2.})) << "the previous expression keeps running";
    };

    "each tick gives n_points values of the expression on an axis from axis_min to axis_max"_test = [] {
        auto block       = sourceOf("2 * t + i", 5U);
        block.axis_min   = 0.;
        block.axis_max   = 1.;
        const auto frame = block.processOne(std::uint8_t{1});
        expect(std::ranges::equal(frame.axis_values[0], std::vector{0., .25, .5, .75, 1.}));
        expect(std::ranges::equal(frame.signal_values, std::vector{0., 1.5, 3., 4.5, 6.})) << "2t + i";
        expect(eq(frame.signal_ranges[0].min, 0.) && eq(frame.signal_ranges[0].max, 6.));
    };

    "random lies in [0, 1) with mean 1/2, repeats with its seed and differs with another"_test = [] {
        constexpr gr::Size_t kPoints = 20000U;
        auto                 first   = sourceOf("random", kPoints);
        auto                 again   = sourceOf("random", kPoints);
        auto                 other   = sourceOf("random", kPoints, 7ULL);
        const auto           values  = first.processOne(std::uint8_t{1}).signal_values;
        const auto [lowest, highest] = std::ranges::minmax(values);
        expect(lowest >= 0. && highest < 1.);
        expect(approx(std::accumulate(values.begin(), values.end(), 0.) / kPoints, .5, .01)) << "uniform mean, standard error 0.002";
        expect(std::ranges::equal(values, again.processOne(std::uint8_t{1}).signal_values)) << "same seed";
        expect(!std::ranges::equal(values, other.processOne(std::uint8_t{1}).signal_values)) << "other seed";
    };

    "n_points of zero is refused, at construction and when set, so a tick never takes the extremes of no values"_test = [] {
        DataSetSource<double> constructed({{"n_points", gr::Size_t{0}}});
        constructed.init(constructed.progress);
        expect(eq(constructed.n_points.value, gr::Size_t{1000})) << "the default kept";

        auto block = sourceOf("t", 5U);
        expect(block.settings().set({{"n_points", gr::Size_t{0}}}).empty());
        std::ignore = block.settings().applyStagedParameters();
        expect(eq(block.n_points.value, gr::Size_t{5})) << "the previous count kept";
        expect(eq(block.processOne(std::uint8_t{1}).signal_values.size(), 5UZ));
    };

    "a single point sits at axis_min"_test = [] {
        auto block     = sourceOf("t", 1U);
        block.axis_min = 3.;
        expect(eq(block.processOne(std::uint8_t{1}).signal_values[0], 3.));
    };
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
