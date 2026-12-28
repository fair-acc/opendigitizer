#include "../blocks/DataSetExpression.hpp"
#include "../blocks/DataSetSource.hpp"

#include <boost/ut.hpp>
#include <gnuradio-4.0/test/GraphFixture.hpp>
#include <gnuradio-4.0/testing/TagMonitors.hpp>

#include <cmath>
#include <ranges>

using namespace boost::ut;
using namespace gr::od;

namespace {

[[nodiscard]] gr::DataSet<float> dataSetOf(std::vector<float> axis, std::vector<float> values) {
    gr::DataSet<float> dataSet;
    dataSet.axis_values   = {std::pmr::vector<float>(axis.begin(), axis.end())};
    dataSet.extents       = {static_cast<std::int32_t>(axis.size())};
    dataSet.signal_names  = {"x"};
    dataSet.signal_values = std::pmr::vector<float>(values.begin(), values.end());
    dataSet.signal_ranges = {{0.f, 0.f}};
    return dataSet;
}

[[nodiscard]] DataSetExpression<float> expressionOf(std::string_view source) {
    DataSetExpression<float> block;
    block.expr_string = std::string(source);
    expect(block.start().has_value() >> fatal) << "the expression compiles";
    return block;
}

} // namespace

const suite<"DataSetExpression"> dataSetExpressionTests = [] {
    "an expression that does not compile stops the start and a refused change keeps the running expression"_test = [] {
        DataSetExpression<float> broken({{"expr_string", "a * x +"}});
        broken.init(broken.progress);
        expect(!broken.changeStateTo(gr::lifecycle::State::RUNNING).has_value()) << "a block whose expression does not compile does not start";

        DataSetExpression<float> running({{"expr_string", "a * x"}, {"param_a", 2.f}});
        running.init(running.progress);
        expect(running.changeStateTo(gr::lifecycle::State::RUNNING).has_value() >> fatal);
        expect(running.settings().set({{"expr_string", "a * x +"}}).empty());
        std::ignore = running.settings().applyStagedParameters();
        expect(eq(running.expr_string.value, std::string("a * x"))) << "the refused expression is not kept";
        expect(eq(running.evaluated(dataSetOf({0.f}, {21.f})).signal_values[0], 42.f)) << "the previous expression keeps running";
    };

    "the logistic step x ← r·x·(1 − x), with r on the axis, settles at its fixed point 1 − 1/r for 1 < r < 3 (May, Nature 261, 1976)"_test = [] {
        auto                     block      = expressionOf("t * x * (1 - x)");
        const std::vector<float> growthRate = {1.5f, 2.f, 2.5f, 2.8f};
        gr::DataSet<float>       population = dataSetOf(growthRate, std::vector<float>(growthRate.size(), .3f));
        for (int generation = 0; generation < 2000; ++generation) {
            population = block.evaluated(std::move(population));
        }
        for (const auto& [r, x] : std::views::zip(growthRate, population.signal_values)) {
            expect(approx(x, 1.f - 1.f / r, 1e-4f)) << "r =" << r;
        }
    };

    "the value, its axis position, its index and the parameters enter the expression, the axis is kept and the range follows the values"_test = [] {
        auto block        = expressionOf("a * x + t + 10 * i + b");
        block.param_a     = 2.f;
        block.param_b     = .5f;
        const auto result = block.evaluated(dataSetOf({0.f, 1.f, 2.f}, {1.f, 2.f, 3.f}));
        expect(std::ranges::equal(result.signal_values, std::vector{2.5f, 15.5f, 28.5f})) << "2x + t + 10 i + 0.5";
        expect(std::ranges::equal(result.axis_values[0], std::vector{0.f, 1.f, 2.f})) << "axis unchanged";
        expect(eq(result.signal_ranges[0].min, 2.5f) && eq(result.signal_ranges[0].max, 28.5f));
    };

    "an empty DataSet passes unchanged"_test = [] {
        auto block = expressionOf("x + 1");
        expect(block.evaluated(gr::DataSet<float>{}).signal_values.empty());
    };

    "the newest pass number on `pass` enters as k, 0 before one arrived"_test = [] {
        using enum gr::testing::ProcessFunction;
        gr::testing::GraphFixture<> graph;
        auto&                       clock    = graph.emplace<gr::testing::TagSource<std::uint8_t, USE_PROCESS_BULK>>({{"n_samples_max", gr::Size_t{3U}}, {"mark_tag", false}});
        auto&                       dataSets = graph.emplace<DataSetSource<float>>({{"expr_string", "1"}, {"n_points", gr::Size_t{1U}}});
        auto&                       passes   = graph.emplace<gr::testing::TagSource<gr::Size_t, USE_PROCESS_BULK>>({{"n_samples_max", gr::Size_t{3U}}, {"mark_tag", false}});
        auto&                       block    = graph.emplace<DataSetExpression<float>>({{"expr_string", "x + 10 * k"}});
        auto&                       sink     = graph.emplace<gr::testing::TagSink<gr::DataSet<float>, USE_PROCESS_BULK>>({{"log_tags", false}});
        expect(graph.connect<"out", "in">(clock, dataSets).has_value());
        expect(graph.connect<"out", "in">(dataSets, block).has_value());
        expect(graph.connect<"out", "pass">(passes, block).has_value());
        expect(graph.connect<"out", "in">(block, sink).has_value());
        expect(block.start().has_value() >> fatal);
        expect(eq(block.evaluated(dataSetOf({0.f}, {1.f})).signal_values[0], 1.f)) << "k = 0 before a pass arrived";
        expect(graph.run().has_value() >> fatal);
        expect(eq(sink._samples.size(), 3UZ));
        expect(eq(block.evaluated(dataSetOf({0.f}, {1.f})).signal_values[0], 21.f)) << "the newest of the passes 0, 1, 2";
    };
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
