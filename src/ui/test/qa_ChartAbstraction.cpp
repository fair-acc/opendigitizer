#include "DashboardBlocks.hpp"
#include "RunUntil.hpp"
#include "TestSinks.hpp"
#include "TestTouch.hpp"
#include "blocks/ImPlotSink.hpp"
#include "blocks/RemoteSource.hpp"
#include "blocks/TagSink.hpp"
#include "charts/ImageChart.hpp"
#include "charts/SpectrumHelper.hpp"
#include "charts/TextChart.hpp"
#include "components/RDSView.hpp"
#include "components/TunerView.hpp"
#include <gnuradio-4.0/test/GraphFixture.hpp>

#include <boost/ut.hpp>
#include <gnuradio-4.0/Graph.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/basic/ConverterBlocks.hpp>
#include <gnuradio-4.0/basic/FormatText.hpp>
#include <gnuradio-4.0/basic/PropertyMapSource.hpp>
#include <gnuradio-4.0/fourier/fft.hpp>
#include <gnuradio-4.0/testing/TagMonitors.hpp>
#include <gnuradio-4.0/testing/TensorSource.hpp>
#if __has_include(<gnuradio-4.0/localisation/PairCrossSpectra.hpp>)
#include <gnuradio-4.0/localisation/PairCrossSpectra.hpp>
#endif
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <limits>
#include <memory>
#include <numbers>
#include <numeric>
#include <string>
#include <string_view>
#include <thread>

using namespace gr::od;

struct FixedUncertainty : gr::Block<FixedUncertainty> {
    gr::PortIn<float>                      in;
    gr::PortOut<gr::UncertainValue<float>> out;
    GR_MAKE_REFLECTABLE(FixedUncertainty, in, out);

    [[nodiscard]] constexpr gr::UncertainValue<float> processOne(float value) const noexcept { return {value, 0.5f}; }
};

/// sends `_sets`, then is done
template<typename T>
struct DataSetSource : gr::Block<DataSetSource<T>> {
    gr::PortOut<gr::DataSet<T>> out;
    GR_MAKE_REFLECTABLE(DataSetSource, out);

    std::vector<gr::DataSet<T>> _sets;
    std::size_t                 _sent = 0UZ;

    gr::work::Status processBulk(gr::OutputSpanLike auto& output) {
        const std::size_t n = std::min(output.size(), _sets.size() - _sent);
        std::copy_n(std::next(_sets.begin(), static_cast<std::ptrdiff_t>(_sent)), n, output.begin());
        output.publish(n);
        _sent += n;
        return _sent == _sets.size() ? gr::work::Status::DONE : gr::work::Status::OK;
    }
};

struct ToUncertainComplex : gr::Block<ToUncertainComplex> {
    gr::PortIn<std::complex<float>>                      in;
    gr::PortOut<gr::UncertainValue<std::complex<float>>> out;
    GR_MAKE_REFLECTABLE(ToUncertainComplex, in, out);

    [[nodiscard]] constexpr gr::UncertainValue<std::complex<float>> processOne(std::complex<float> z) const noexcept { return {z, {0.1f, 0.2f}}; }
};

int main() {
    using namespace boost::ut;
    using namespace charts;
    using namespace test;

    "every chart mode survives the draw config, an absent mode is View"_test = [] {
        for (const ChartMode mode : {ChartMode::View, ChartMode::Interaction, ChartMode::Layout}) {
            expect(chartModeFrom(makeChartDrawConfig(mode)) == mode) << magic_enum::enum_name(mode);
        }
        expect(chartModeFrom(gr::property_map{}) == ChartMode::View);
        expect(chartModeFrom(gr::property_map{{"chartMode", std::string("Interaction")}}) == ChartMode::Interaction) << "the dashboard writes the enumerator name";
    };

    "SpectrumPlot requests small default dataset capacity"_test = [] {
        ImPlotSink<gr::DataSet<float>> sink({});
        auto                           adapter = sink.signalSink();
        SpectrumPlot                   chart;
        chart.addSignalSink(adapter);
        expect(eq(sink.signalSink()->bufferCapacity(), 8UZ));
    };

    "XYChart requests dataset capacity from max_history_count"_test = [] {
        ImPlotSink<gr::DataSet<float>> sink({});
        auto                           adapter = sink.signalSink();
        XYChart                        chart;
        chart.n_history         = 30'000U; // should be ignored for DataSets
        chart.max_history_count = 16U;
        chart.addSignalSink(adapter);
        expect(eq(sink.signalSink()->bufferCapacity(), 16UZ));
    };

    // ground truth, arithmetic: two seconds are 96000 samples at 48 kHz and 192000 at 96 kHz, and the sink is asked to hold that many
    "XYChart holds a history stated in seconds at the rate its signal arrives at"_test = [] {
        for (const auto& [rate, samples] : {std::pair{48000.0f, 96'000UZ}, std::pair{96000.0f, 192'000UZ}}) {
            gr::Graph graph;
            auto&     sink    = graph.emplaceBlock<ImPlotSink<float>>({{"sample_rate", rate}}); // as the stream's tags set it
            auto      adapter = sink.signalSink();
            XYChart   chart;
            chart.history_seconds = 2.0f;
            chart.addSignalSink(adapter);
            chart.followHistorySeconds();
            expect(eq(static_cast<std::size_t>(chart.n_history.value), samples)) << "at " << rate << " Hz";
            expect(eq(sink.signalSink()->bufferCapacity(), samples)) << "the sink holds it";
        }
    };

    "a sink's value range is signal_min..signal_max times range_gain, and empty for gain 0 or without limits"_test = [] {
        struct Row {
            float                                gain;
            float                                low;
            float                                high;
            std::optional<std::array<double, 2>> expected;
        };
        constexpr float kLowest  = std::numeric_limits<float>::lowest();
        constexpr float kLargest = std::numeric_limits<float>::max();
        for (const Row& row : {Row{2.5f, -5.f, 5.f, std::array{-12.5, 12.5}}, Row{-2.f, -1.f, 3.f, std::array{-6., 2.}}, Row{0.f, -5.f, 5.f, std::nullopt}, Row{2.5f, kLowest, kLargest, std::nullopt}}) {
            ImPlotSink<float> sink({});
            sink.range_gain = row.gain;
            sink.signal_min = row.low;
            sink.signal_max = row.high;
            sink.copyMetadata();
            expect(sink.signalSink()->metadata.valueRange == row.expected) << "gain" << row.gain << "limits" << row.low << row.high;
        }
    };

    "the signal_min and signal_max tags of a stream give its sink's value range"_test = [] {
        gr::testing::GraphFixture<> graph;
        auto&                       source = graph.emplace<gr::testing::TagSource<float>>({{"n_samples_max", gr::Size_t{100U}}, {"mark_tag", false}});
        gr::property_map            range;
        gr::tag::put(range, gr::tag::kSignalMin, -10.f);
        gr::tag::put(range, gr::tag::kSignalMax, 10.f);
        source._tags.push_back({0U, std::move(range)});
        auto& sink = graph.emplace<ImPlotSink<float>>({{"range_gain", 100.f}});
        expect(graph.connect<"out", "in">(source, sink).has_value());
        expect(graph.run().has_value());
        expect(sink.signalSink()->metadata.valueRange == std::optional{std::array{-1000., 1000.}}) << "±10 V at a gain of 100";
    };

    // ground truth by hand: 1000 points at x = index, all zero but 5 at x 150 and -3 at x 160, reduced to 10 columns of 100.
    // The second column keeps (150, 5) then (160, -3), in that order; every column gives two points.
    "a trace longer than its plot is wide keeps each pixel column's extremes, in order"_test = [] {
        std::vector<double> x(1000UZ);
        std::vector<double> y(1000UZ, 0.0);
        std::iota(x.begin(), x.end(), 0.0);
        y[150UZ] = 5.0;
        y[160UZ] = -3.0;
        axis::reduceToColumns(x, y, 10UZ);
        expect(fatal(eq(x.size(), 20UZ))) << "two points a column";
        expect(eq(x[2UZ], 150.0) && eq(y[2UZ], 5.0)) << "the second column's maximum first, where it came";
        expect(eq(x[3UZ], 160.0) && eq(y[3UZ], -3.0)) << "then its minimum";
        expect(eq(std::ranges::max(y), 5.0) && eq(std::ranges::min(y), -3.0)) << "the envelope of every point";

        std::vector<double> shortX{0.0, 1.0, 2.0};
        std::vector<double> shortY{1.0, -1.0, 1.0};
        axis::reduceToColumns(shortX, shortY, 10UZ);
        expect(eq(shortX.size(), 3UZ)) << "a trace no longer than two points a column is left as it is";
    };

    "XYChart keeps n_history when no history in seconds is stated"_test = [] {
        ImPlotSink<float> sink({});
        sink.sample_rate = 48000.0f;
        auto    adapter  = sink.signalSink();
        XYChart chart;
        chart.n_history = 5000U;
        chart.addSignalSink(adapter);
        chart.followHistorySeconds();
        expect(eq(chart.n_history.value, gr::Size_t{5000U}));
    };

    "DataSet keeps custom axis labels"_test = [] {
        gr::Graph graph;
        auto&     sink = graph.emplaceBlock<ImPlotSink<gr::DataSet<float>>>({{"signal_quantity", "amplitude"}, {"signal_unit", "dB"}});

        gr::DataSet<float> ds;
        ds.axis_names        = {"Frequency"};
        ds.axis_units        = {"Hz"};
        ds.signal_quantities = {"Magnitude(FFT)"};
        ds.signal_units      = {"V/√Hz"};
        sink.updateAxisMetadataFromDataSet(ds);

        expect(eq(sink.signalSink()->abscissaQuantity(), std::string_view{"Frequency"}));
        expect(eq(sink.signalSink()->abscissaUnit(), std::string_view{"Hz"}));
        expect(eq(sink.signalSink()->signalQuantity(), std::string_view{"amplitude"}));
        expect(eq(sink.signalSink()->signalUnit(), std::string_view{"dB"}));

        ds.axis_names = {"Time"};
        ds.axis_units = {"s"};
        sink.updateAxisMetadataFromDataSet(ds);

        expect(eq(sink.signalSink()->abscissaQuantity(), std::string_view{"Time"}));
        expect(eq(sink.signalSink()->abscissaUnit(), std::string_view{"s"}));
        expect(eq(sink.signalSink()->signalUnit(), std::string_view{"dB"}));
    };

    "DataSet supplies default axis labels"_test = [] {
        gr::Graph graph;
        auto&     sink = graph.emplaceBlock<ImPlotSink<gr::DataSet<float>>>();

        gr::DataSet<float> ds;
        ds.axis_names        = {"Frequency"};
        ds.axis_units        = {"Hz"};
        ds.signal_quantities = {"Amplitude"};
        ds.signal_units      = {"V"};
        sink.updateAxisMetadataFromDataSet(ds);

        expect(eq(sink.signalSink()->abscissaQuantity(), std::string_view{"Frequency"}));
        expect(eq(sink.signalSink()->abscissaUnit(), std::string_view{"Hz"}));
        expect(eq(sink.signalSink()->signalQuantity(), std::string_view{"Amplitude"}));
        expect(eq(sink.signalSink()->signalUnit(), std::string_view{"V"}));
    };

    "trigger tags do not reset the DataSet count"_test = [] {
        constexpr gr::Size_t kFftSize = 64U;
        constexpr gr::Size_t kSpectra = 10U;

        gr::testing::GraphFixture<> graph;
        auto&                       source = graph.emplace<gr::testing::TagSource<float>>({{"n_samples_max", kFftSize * kSpectra}, {"mark_tag", false}});
        for (gr::Size_t i = 0U; i < kSpectra; ++i) {
            gr::property_map trigger;
            gr::tag::put(trigger, gr::tag::kTriggerName, std::string("CMD_DIAG_TRIGGER1"));
            gr::tag::put(trigger, gr::tag::kTriggerTime, std::uint64_t{1'000'000'000U} * (i + 1U));
            source._tags.push_back({i * kFftSize, std::move(trigger)});
        }
        auto& fft  = graph.emplace<gr::blocks::fft::FFT<float, gr::DataSet<float>>>({{"fft_size", kFftSize}});
        auto& sink = graph.emplace<ImPlotSink<gr::DataSet<float>>>();
        expect(graph.connect<"out", "in">(source, fft).has_value());
        expect(graph.connect<"out", "in">(fft, sink).has_value());

        expect(graph.run().has_value());
        expect(eq(sink.signalSink()->totalSampleCount(), std::size_t{kSpectra}));
    };

    "trigger tags do not reset the streaming count"_test = [] {
        constexpr gr::Size_t kSamples = 1000U;

        gr::testing::GraphFixture<> graph;
        auto&                       source = graph.emplace<gr::testing::TagSource<float>>({{"n_samples_max", kSamples}, {"mark_tag", false}});
        for (gr::Size_t i = 0U; i < 5U; ++i) {
            gr::property_map trigger;
            gr::tag::put(trigger, gr::tag::kTriggerName, std::string("CMD_DIAG_TRIGGER1"));
            gr::tag::put(trigger, gr::tag::kTriggerTime, std::uint64_t{1'000'000'000U} * (i + 1U));
            source._tags.push_back({i * 200U, std::move(trigger)});
        }
        auto& sink = graph.emplace<ImPlotSink<float>>();
        expect(graph.connect<"out", "in">(source, sink).has_value());

        expect(graph.run().has_value());
        expect(eq(sink.signalSink()->totalSampleCount(), std::size_t{kSamples}));
    };

    // a host clock stamps a trigger when it handles it: one handled late is followed by one that is early by the sample count
    "a streaming sink dates its samples and tags in order: a late trigger leaves a gap, an early one spreads the samples since the previous one"_test = [] {
        gr::testing::GraphFixture<> graph;
        auto&                       source = graph.emplace<gr::testing::TagSource<float>>({{"n_samples_max", gr::Size_t{800U}}, {"mark_tag", false}, {"sample_rate", 1000.f}});
        // ground truth by construction, at 1 kHz: sample 100 at 1 s; 300 at 1.25 s, 50 ms after its count; 500 at 1.42 s, 30 ms
        // before it; 600's trigger is earlier than the previous one and rejected; from 650 on the rate is 2 kHz
        for (const auto& [index, seconds] : std::array{std::pair{100UZ, 1.0}, std::pair{300UZ, 1.25}, std::pair{500UZ, 1.42}, std::pair{600UZ, 1.3}}) {
            gr::property_map trigger;
            gr::tag::put(trigger, gr::tag::kTriggerName, std::string("CMD_BP_START"));
            gr::tag::put(trigger, gr::tag::kTriggerTime, static_cast<std::uint64_t>(std::llround(seconds * 1e9)));
            source._tags.push_back({index, std::move(trigger)});
        }
        gr::property_map rate;
        gr::tag::put(rate, gr::tag::kSampleRate, 2000.f);
        source._tags.push_back({650UZ, std::move(rate)});
        auto& sink = graph.emplace<ImPlotSink<float>>({{"required_size", gr::Size_t{1000U}}});
        expect(graph.connect<"out", "in">(source, sink).has_value());
        expect(graph.run().has_value());

        const auto guard = sink.signalSink()->dataGuard();
        const auto x     = sink.signalSink()->samples().x;
        expect(eq(x.size(), 800UZ) >> fatal);
        expect(std::ranges::adjacent_find(x, std::greater_equal{}) == x.end()) << "strictly increasing";
        expect(approx(x[100], 1.0, 1e-6) && approx(x[99], 0.999, 1e-6)) << "the provisional history rebased onto the first trigger";
        expect(approx(x[300], 1.25, 1e-6) && approx(x[299], 1.199, 1e-6)) << "a trigger 50 ms late by the sample count leaves a 50 ms gap";
        expect(approx(x[500], 1.42, 1e-6) && approx(x[499], 1.25 + (0.17 * 199.0 / 200.0), 1e-6)) << "a trigger 30 ms early: the 200 samples since the previous one span its 170 ms";
        expect(approx(x[649], 1.569, 1e-6) && approx(x[650], 1.57, 1e-6) && approx(x[651], 1.5705, 1e-6)) << "a new sample rate counts from the next sample";

        std::vector<std::pair<double, bool>> tags; // time, fishy
        sink.signalSink()->forEachTag([&](double t, const gr::property_map& map) { tags.emplace_back(t, map.contains(std::pmr::string(charts::tags::kFishyTagKey))); });
        expect(std::ranges::is_sorted(tags, {}, &std::pair<double, bool>::first)) << "the tags in time order";
        expect(std::ranges::count_if(tags, [&](const auto& entry) { return entry.second && approx(entry.first, x[600], 1e-6); }) == 1) << "the rejected trigger at its own sample";
    };

    // ground truth by construction: the source counts 0, 1, 2, …; 5000 of them into a sink of 8192, then a chart asks 3000
    "a chart's request shrinks the sink to its newest samples and leaves required_size alone"_test = [] {
        gr::testing::GraphFixture<> graph;
        auto&                       source = graph.emplace<gr::testing::TagSource<float>>({{"n_samples_max", gr::Size_t{5000U}}, {"mark_tag", false}});
        auto&                       sink   = graph.emplace<ImPlotSink<float>>({{"required_size", gr::Size_t{8192U}}});
        expect(graph.connect<"out", "in">(source, sink).has_value());
        expect(graph.run().has_value());
        expect(eq(sink.signalSink()->bufferCapacity(), 8192UZ));
        expect(eq(sink.signalSink()->sampleCount(), 5000UZ) >> fatal);

        const auto now = CapacityRequests::clock::now();
        sink.signalSink()->requestCapacity("chart", 3000UZ, std::chrono::seconds{60}, now);
        expect(eq(sink.signalSink()->bufferCapacity(), 3000UZ)) << "requests decide once a chart asks";
        expect(eq(sink.signalSink()->sampleCount(), 3000UZ) >> fatal);
        expect(eq(sink.signalSink()->samples().yAt(0UZ), 2000.0)) << "the oldest kept";
        expect(eq(sink.signalSink()->samples().yAt(2999UZ), 4999.0)) << "the newest";
        expect(eq(sink.required_size.value, gr::Size_t{8192U})) << "a saved dashboard keeps what its author set";

        sink.signalSink()->expireCapacityRequests(now + std::chrono::seconds{61});
        expect(eq(sink.signalSink()->bufferCapacity(), 8192UZ)) << "no chart asking: required_size again";
        expect(eq(sink.signalSink()->sampleCount(), 3000UZ)) << "growing keeps what is held";
    };

    // ground truth, IEEE 754: float holds every 16-bit integer exactly and double every integer up to 2^53;
    // 2^53 + 1 lies halfway between 2^53 and 2^53 + 2 and rounds to the even one, 2^53
    "an integer stream is kept exactly, as float up to 16 bits and as double above"_test = [] {
        const auto received = []<typename T>(std::vector<T> values) {
            gr::testing::GraphFixture<> graph;
            auto&                       source = graph.emplace<gr::testing::TagSource<T>>({{"n_samples_max", static_cast<gr::Size_t>(values.size())}, {"mark_tag", false}});
            source.values                      = gr::Tensor<T>(gr::data_from, values);
            auto& sink                         = graph.emplace<ImPlotSink<T>>();
            expect(graph.connect<"out", "in">(source, sink).has_value());
            expect(graph.run().has_value());
            return sink.signalSink(); // the store outlives its block
        };
        const auto asFloat = [](const SampleWindow& window) { return std::holds_alternative<std::span<const float>>(window.y); };

        const auto         int16Sink = received(std::vector<std::int16_t>{-32767, 32767}); // a window views the sink's storage
        const SampleWindow int16     = int16Sink->samples();
        expect(asFloat(int16)) << "16 bits: float";
        expect(eq(int16.yAt(0UZ), -32767.0) && eq(int16.yAt(1UZ), 32767.0));

        const auto         int32Sink = received(std::vector<std::int32_t>{std::numeric_limits<std::int32_t>::max()});
        const SampleWindow int32     = int32Sink->samples();
        expect(!asFloat(int32)) << "32 bits: double";
        expect(eq(int32.yAt(0UZ), 2147483647.0));

        const auto         int64Sink = received(std::vector<std::int64_t>{std::int64_t{1} << 53});
        const SampleWindow int64     = int64Sink->samples();
        expect(eq(int64.yAt(0UZ), 9007199254740992.0)) << "2^53 exactly";

        const auto         uint64Sink = received(std::vector<std::uint64_t>{(std::uint64_t{1} << 53) + 1U});
        const SampleWindow uint64     = uint64Sink->samples();
        expect(eq(uint64.yAt(0UZ), 9007199254740992.0)) << "2^53 + 1 rounds to even, 2^53";
    };

    // ground truth by construction: means 1 and 2 with standard deviations 0.1 and 0.2, paired in order
    "ValueUncertaintyToUncertainValue pairs each value with its standard deviation, which a sink keeps for the charts"_test = [] {
        gr::testing::GraphFixture<> graph;
        auto&                       means = graph.emplace<gr::testing::TagSource<float>>({{"n_samples_max", gr::Size_t{2U}}, {"mark_tag", false}});
        means.values                      = gr::Tensor<float>(gr::data_from, std::vector{1.f, 2.f});
        auto& deviations                  = graph.emplace<gr::testing::TagSource<float>>({{"n_samples_max", gr::Size_t{2U}}, {"mark_tag", false}});
        deviations.values                 = gr::Tensor<float>(gr::data_from, std::vector{0.1f, 0.2f});
        auto& pair                        = graph.emplace<gr::blocks::type::converter::ValueUncertaintyToUncertainValue<float>>();
        auto& sink                        = graph.emplace<ImPlotSink<gr::UncertainValue<float>>>({{"name", "pairedSink"}});
        expect(graph.connect<"out", "value">(means, pair).has_value());
        expect(graph.connect<"out", "uncertainty">(deviations, pair).has_value());
        expect(graph.connect<"out", "in">(pair, sink).has_value());
        expect(graph.run().has_value());
        const SampleWindow window = sink.signalSink()->samples();
        expect(eq(window.size(), 2UZ) >> fatal);
        expect(eq(window.yAt(1UZ), 2.0) && approx(window.yErrorAt(0UZ), 0.1, 1e-6) && approx(window.yErrorAt(1UZ), 0.2, 1e-6));
    };

    "a DataSet of UncertainValues keeps its values and their standard deviations, signal and axis"_test = [] {
        gr::testing::GraphFixture<> graph;
        auto&                       source  = graph.emplace<DataSetSource<gr::UncertainValue<float>>>();
        auto&                       dataSet = source._sets.emplace_back();
        dataSet.signal_names                = {"current"};
        dataSet.axis_values                 = {{{0.f, 0.01f}, {1.f, 0.02f}}};
        dataSet.extents                     = {2};
        dataSet.signal_values               = {{1.f, 0.1f}, {2.f, 0.2f}};
        auto& sink                          = graph.emplace<ImPlotSink<gr::DataSet<gr::UncertainValue<float>>>>();
        expect(graph.connect<"out", "in">(source, sink).has_value());
        expect(graph.run().has_value());

        const auto& signal = *sink.signalSink();
        expect(signal.hasErrors());
        expect((eq(signal.dataSets().size(), 1UZ) && eq(signal.dataSetErrors().size(), 1UZ)) >> fatal);
        const gr::DataSet<float>& values = signal.dataSets().back();
        const DataSetErrors&      errors = signal.dataSetErrors().back();
        expect(eq(values.signal_values[0], 1.f) && eq(values.signal_values[1], 2.f));
        expect(eq(errors.signals.size(), 2UZ) >> fatal);
        expect(eq(errors.signals[0], 0.1f) && eq(errors.signals[1], 0.2f));
        expect(eq(values.axis_values[0][1], 1.f));
        expect(eq(errors.axes.size(), 1UZ) >> fatal);
        expect(eq(errors.axes[0][0], 0.01f) && eq(errors.axes[0][1], 0.02f)) << "the x errors";
    };

    "a DataSet row named by error_index is the variance of the others: its square root is their ±1σ, and without it a DataSet has none"_test = [] {
        gr::testing::GraphFixture<> graph;
        auto&                       source  = graph.emplace<DataSetSource<float>>();
        auto&                       dataSet = source._sets.emplace_back();
        dataSet.signal_names                = {"B − A", "variance"};
        dataSet.axis_values                 = {{0.f, 1.f}};
        dataSet.extents                     = {2};
        dataSet.signal_values               = {-10.f, 5.f, 0.04f, 0.09f};
        dataSet.meta_information            = {{{"n_a", gr::Size_t{4}}, {"n_b", gr::Size_t{3}}, {"coverage", 1.f}}};
        auto& banded                        = graph.emplace<ImPlotSink<gr::DataSet<float>>>({{"name", "difference"}, {"error_index", gr::Size_t{1}}, {"legend_keys", std::vector<std::string>{"n_a", "n_b", "absent"}}});
        auto& plain                         = graph.emplace<ImPlotSink<gr::DataSet<float>>>({{"name", "plain"}});
        expect(graph.connect<"out", "in">(source, banded).has_value());
        expect(graph.connect<"out", "in">(source, plain).has_value());
        expect(graph.run().has_value());

        const auto& signal = *banded.signalSink();
        expect((eq(signal.dataSets().size(), 1UZ) && eq(signal.dataSetErrors().size(), 1UZ)) >> fatal);
        const std::vector<float> sigma = signal.dataSetErrors().back().signals;
        expect(eq(sigma.size(), 4UZ) >> fatal);
        expect(approx(sigma[0], 0.2f, 1e-6f) && approx(sigma[1], 0.3f, 1e-6f)) << "σ = √variance at each position";
        expect(eq(charts::plotLabel(signal, signal.dataSets().back()), std::format("difference (n_a 4, n_b 3)###{}", banded.unique_name))) << "the legend shows the counts, and skips a key the DataSet lacks";

        const auto& unbanded = *plain.signalSink();
        expect(eq(unbanded.dataSetErrors().size(), unbanded.dataSets().size()) >> fatal) << "each DataSet keeps the errors pushed with it";
        expect(unbanded.dataSetErrors().back().signals.empty());
        expect(eq(charts::plotLabel(unbanded, unbanded.dataSets().back()), charts::plotLabel(unbanded))) << "without legend keys, the plain label";
    };

    // ground truth by construction: the same uint32 frame, 0xFF0000FF (opaque red) and 1000, read as colour and as values
    "a uint32 tensor sink keeps packed colour, or integer values when packed_colour is false"_test = [] {
        const auto received = [](bool packedColour) {
            gr::testing::GraphFixture<> graph;
            auto&                       source = graph.emplace<gr::testing::TensorSource<std::uint32_t>>();
            source._frames.push_back({.extents = {1UZ, 2UZ}, .elements = {0xFF0000FFU, 1000U}});
            auto& sink = graph.emplace<ImPlotSink<gr::Tensor<std::uint32_t>>>({{"packed_colour", packedColour}});
            expect(graph.connect<"out", "in">(source, sink).has_value());
            expect(graph.run().has_value());
            return sink.signalSink();
        };
        const auto      colourSink = received(true);
        const FrameView colour     = colourSink->frame();
        const auto*     pixels     = std::get_if<std::span<const std::uint32_t>>(&colour.values);
        expect(fatal(pixels != nullptr)) << "packed colour by default";
        expect(eq((*pixels)[0], 0xFF0000FFU));
        const auto      valueSink = received(false);
        const FrameView values    = valueSink->frame();
        expect(std::ranges::equal(values.row(0UZ), std::array{static_cast<float>(0xFF0000FFU), 1000.f})) << "float values";
    };

    // ground truth by construction: 1 + 2i and 3 + 4i, σ 0.1 + 0.2i
    "a complex stream is two signals, its real part under the block's name and its imaginary part beside it"_test = [] {
        gr::testing::GraphFixture<> graph;
        auto&                       source = graph.emplace<gr::testing::TagSource<std::complex<float>>>({{"n_samples_max", gr::Size_t{2U}}, {"mark_tag", false}});
        source.values                      = gr::Tensor<std::complex<float>>(gr::data_from, std::vector<std::complex<float>>{{1.f, 2.f}, {3.f, 4.f}});
        auto& convert                      = graph.emplace<ToUncertainComplex>();
        auto& plain                        = graph.emplace<ImPlotSink<std::complex<float>>>({{"name", "iqSink"}, {"signal_name", "iq"}});
        auto& uncertain                    = graph.emplace<ImPlotSink<gr::UncertainValue<std::complex<float>>>>({{"name", "uncertainIqSink"}}); // a sink registers with its first settings, as a dashboard's do
        expect(graph.connect<"out", "in">(source, plain).has_value());
        expect(graph.connect<"out", "in">(source, convert).has_value());
        expect(graph.connect<"out", "in">(convert, uncertain).has_value());
        expect(graph.run().has_value());

        const auto real      = plain.signalSink();
        const auto imaginary = SinkRegistry::instance().getSink(std::format("{}{}", plain.unique_name, kImaginaryPartSuffix));
        expect(fatal(imaginary != nullptr)) << "the imaginary part registered beside the block";
        expect(eq(real->signalName(), std::string_view("Re(iq)")) && eq(imaginary->signalName(), std::string_view("Im(iq)")));
        expect(eq(imaginary->name(), std::string_view("iqSink.im")));
        expect(real->color() != imaginary->color()) << "two traces, two colours";
        const SampleWindow re = real->samples();
        const SampleWindow im = imaginary->samples();
        expect((eq(re.size(), 2UZ) && eq(im.size(), 2UZ)) >> fatal);
        expect(eq(re.yAt(0UZ), 1.0) && eq(re.yAt(1UZ), 3.0) && eq(im.yAt(0UZ), 2.0) && eq(im.yAt(1UZ), 4.0));
        expect(eq(re.x[1], im.x[1])) << "dated alike";

        const auto uncertainImaginary = SinkRegistry::instance().getSink(std::format("{}{}", uncertain.unique_name, kImaginaryPartSuffix));
        expect(fatal(uncertainImaginary != nullptr));
        expect(approx(uncertain.signalSink()->samples().yErrorAt(0UZ), 0.1, 1e-6) && approx(uncertainImaginary->samples().yErrorAt(0UZ), 0.2, 1e-6)) << "σ per component";
    };

    "a complex DataSet arrives as two real rows per signal, Re and Im, selected by dataset_index"_test = [] {
        gr::testing::GraphFixture<> graph;
        auto&                       source = graph.emplace<DataSetSource<std::complex<float>>>();
        auto&                       iq     = source._sets.emplace_back();
        iq.signal_names                    = {"iq"};
        iq.signal_quantities               = {"voltage"};
        iq.signal_units                    = {"V"};
        iq.axis_values                     = {{{0.f, 0.f}, {1.f, 0.f}}};
        iq.extents                         = {2};
        iq.signal_values                   = {{1.f, 2.f}, {3.f, 4.f}};
        auto& sink                         = graph.emplace<ImPlotSink<gr::DataSet<std::complex<float>>>>({{"dataset_index", gr::Size_t{1U}}});
        expect(graph.connect<"out", "in">(source, sink).has_value());
        expect(graph.run().has_value());

        const auto& signal = *sink.signalSink();
        expect(eq(signal.dataSets().size(), 1UZ) >> fatal);
        const gr::DataSet<float>& dataSet = signal.dataSets().back();
        expect(eq(dataSet.signal_names.size(), 2UZ) >> fatal);
        expect(eq(std::string_view(dataSet.signal_names[0]), std::string_view("Re(iq)")) && eq(std::string_view(dataSet.signal_names[1]), std::string_view("Im(iq)")));
        expect(eq(std::string_view(dataSet.signal_units[1]), std::string_view("V"))) << "Re and Im keep the unit";
        expect(dataSet.signal_values == std::pmr::vector<float>{1.f, 3.f, 2.f, 4.f});
        expect(eq(dataSet.axis_values[0][1], 1.f));
        const auto row = dataSet.signalValues(signal.datasetRow(dataSet));
        expect(eq(row[0], 2.f) && eq(row[1], 4.f)) << "dataset_index 1: the Im row";
    };

    "an integer DataSet and an 8-bit image arrive as float"_test = [] {
        gr::testing::GraphFixture<> graph;
        auto&                       dataSetSource = graph.emplace<DataSetSource<std::int16_t>>();
        auto&                       counts        = dataSetSource._sets.emplace_back();
        counts.signal_names                       = {"counts"};
        counts.axis_values                        = {{0, 1}};
        counts.extents                            = {2};
        counts.signal_values                      = {-32767, 32767};
        auto& dataSetSink                         = graph.emplace<ImPlotSink<gr::DataSet<std::int16_t>>>();
        auto& imageSource                         = graph.emplace<gr::testing::TensorSource<std::uint8_t>>();
        imageSource._frames.push_back({.extents = {2UZ, 2UZ}, .elements = {0U, 1U, 254U, 255U}});
        auto& imageSink = graph.emplace<ImPlotSink<gr::Tensor<std::uint8_t>>>();
        expect(graph.connect<"out", "in">(dataSetSource, dataSetSink).has_value());
        expect(graph.connect<"out", "in">(imageSource, imageSink).has_value());
        expect(graph.run().has_value());

        const auto dataSets = dataSetSink.signalSink()->dataSets();
        expect(eq(dataSets.size(), 1UZ) >> fatal);
        expect(eq(dataSets.back().signal_values[0], -32767.f) && eq(dataSets.back().signal_values[1], 32767.f));
        expect(eq(std::string_view(dataSets.back().signal_names[0]), std::string_view("counts")));
        const FrameView image = imageSink.signalSink()->frame();
        expect((eq(image.rows, 2UZ) && eq(image.columns, 2UZ)) >> fatal);
        expect(std::ranges::equal(image.row(1UZ), std::array{254.f, 255.f})) << "8-bit pixels as their values";
    };

    "an UncertainValue sink keeps the values"_test = [] {
        gr::testing::GraphFixture<> graph;
        auto&                       source  = graph.emplace<gr::testing::TagSource<float>>({{"n_samples_max", gr::Size_t{100U}}, {"mark_tag", false}});
        auto&                       convert = graph.emplace<FixedUncertainty>();
        auto&                       sink    = graph.emplace<ImPlotSink<gr::UncertainValue<float>>>();
        expect(graph.connect<"out", "in">(source, convert).has_value());
        expect(graph.connect<"out", "in">(convert, sink).has_value());
        expect(graph.run().has_value());

        expect(sink.signalSink()->signalKind() == SignalKind::Streaming);
        expect(sink.signalSink()->hasErrors());
        expect(eq(sink.signalSink()->sampleCount(), 100UZ) >> fatal);
        const SampleWindow window = sink.signalSink()->samples();
        expect(eq(window.yAt(0UZ), 0.0));
        expect(eq(window.yAt(99UZ), 99.0));
        expect(window.x[99UZ] > window.x[0UZ]) << "dated like any streaming sample";
        expect(window.hasErrors() >> fatal) << "and its uncertainty kept";
        expect(eq(window.yErrorAt(0UZ), 0.5) && eq(window.yErrorAt(99UZ), 0.5));
    };

    "a DataSet<double> sink converts each DataSet once, metadata included"_test = [] {
        constexpr gr::Size_t        kFftSize = 64U;
        gr::testing::GraphFixture<> graph;
        auto&                       source = graph.emplace<gr::testing::TagSource<double>>({{"n_samples_max", kFftSize * 3U}, {"mark_tag", false}});
        auto&                       fft    = graph.emplace<gr::blocks::fft::FFT<double, gr::DataSet<double>>>({{"fft_size", kFftSize}});
        auto&                       sink   = graph.emplace<ImPlotSink<gr::DataSet<double>>>();
        expect(graph.connect<"out", "in">(source, fft).has_value());
        expect(graph.connect<"out", "in">(fft, sink).has_value());
        expect(graph.run().has_value());

        const auto held = sink.signalSink()->dataSets();
        expect(eq(held.size(), 3UZ) >> fatal);
        expect(held.data() == sink.signalSink()->dataSets().data()) << "a read hands out the stored DataSets";
        const gr::DataSet<float>& newest = held.back();
        expect(!newest.signal_names.empty() >> fatal);
        expect(eq(newest.signal_quantities.size(), newest.signal_names.size())) << "quantities survive the conversion";
        expect(eq(newest.axis_values.size(), 1UZ) >> fatal);
        expect(eq(newest.signal_values.size(), newest.signal_names.size() * newest.axis_values[0].size()));
    };

    "DataSet drag keeps signal"_test = [] {
        gr::Graph graph;
        auto&     linearBlock = graph.emplaceBlock<ImPlotSink<gr::DataSet<float>>>({{"name", "linearSink"}, {"signal_name", "same signal"}});
        auto&     dbBlock     = graph.emplaceBlock<ImPlotSink<gr::DataSet<float>>>({{"name", "dbSink"}, {"signal_name", "same signal"}});
        auto      linearSink  = SinkRegistry::instance().getSink(linearBlock.unique_name);
        auto      dbSink      = SinkRegistry::instance().getSink(dbBlock.unique_name);
        expect(linearSink != nullptr);
        expect(dbSink != nullptr);
        if (!linearSink || !dbSink) {
            return;
        }

        auto& chart = graph.emplaceBlock<XYChart>({{"chart_name", "drag test"}});
        expect(chart.onSinkAddedFromDnd(dnd::makePayload(*linearSink)));
        expect(chart.onSinkAddedFromDnd(dnd::makePayload(*dbSink)));
        chart.data_sinks.value = {"pendingSink", "same signal", "dbSink"};

        chart.onSinkRemovedFromDnd(dbSink->uniqueName());
        std::ignore = chart.settings().applyStagedParameters();
        chart.syncSinksIfNeeded(chart.data_sinks.value);
        expect(chart.signalSinks() == std::vector{linearSink});
        expect(chart.data_sinks.value == std::vector<std::string>{"pendingSink", "linearSink"});
        chart.clearSignalSinks();
        chart.syncSinksIfNeeded(chart.data_sinks.value);
        expect(chart.signalSinks() == std::vector{linearSink});

        expect(chart.onSinkAddedFromDnd(dnd::makePayload(*dbSink)));
        std::ignore = chart.settings().applyStagedParameters();
        expect(chart.signalSinks() == std::vector{linearSink, dbSink});
        expect(chart.data_sinks.value == std::vector<std::string>{"pendingSink", "linearSink", "dbSink"});

        std::ignore = dbBlock.settings().set({{"signal_name", std::string("dB")}});
        std::ignore = dbBlock.settings().activateContext();
        std::ignore = dbBlock.settings().applyStagedParameters();
        expect(eq(dbSink->signalName(), std::string_view("dB"))) << "the sink follows its block's settings";
        chart.data_sinks.value.push_back("dB");
        chart.onSinkRemovedFromDnd(dbSink->uniqueName());
        std::ignore = chart.settings().applyStagedParameters();
        chart.syncSinksIfNeeded(chart.data_sinks.value);
        expect(chart.signalSinks() == std::vector{linearSink});
        expect(chart.data_sinks.value == std::vector<std::string>{"pendingSink", "linearSink"});
    };

    "Legend keeps duplicate names separate"_test = [] {
        auto first                  = makeTestStreamingSink("first");
        auto second                 = makeTestStreamingSink("second");
        first->metadata.signalName  = "same signal";
        second->metadata.signalName = "same signal";

        const auto firstLabel  = plotLabel(*first);
        const auto secondLabel = plotLabel(*second);
        const auto firstId     = ImHashStr(firstLabel.c_str());
        expect(neq(firstId, ImHashStr(secondLabel.c_str())));
        expect(eq(std::string_view(firstLabel.c_str(), ImGui::FindRenderedTextEnd(firstLabel.c_str())), std::string_view{"same signal"}));
        expect(eq(std::string_view(secondLabel.c_str(), ImGui::FindRenderedTextEnd(secondLabel.c_str())), std::string_view{"same signal"}));

        first->metadata.signalName = "renamed signal";
        expect(eq(ImHashStr(plotLabel(*first).c_str()), firstId));
    };

    "XYChart creation via makeXYChart"_test = [] {
        auto chart = makeXYChart("TestChart");

        expect(eq(chart->kChartTypeName, std::string_view("XYChart")));
        expect(!chart->unique_name.value().empty());
        expect(chart->unique_name.value().find("XYChart") != std::string_view::npos);
        expect(eq(chart->signalSinkCount(), 0UZ));
    };

    "XYChart signal sink management"_test = [] {
        auto chart = makeXYChart();

        auto sink1 = makeTestStreamingSink("sink1");
        auto sink2 = makeTestStreamingSink("sink2");

        chart->addSignalSink(sink1);
        chart->addSignalSink(sink2);

        expect(eq(chart->signalSinkCount(), 2UZ));

        const auto& sinks = chart->signalSinks();
        expect(eq(sinks[0]->uniqueName(), std::string_view("sink1")));
        expect(eq(sinks[1]->uniqueName(), std::string_view("sink2")));

        chart->removeSignalSink("sink1");
        expect(eq(chart->signalSinkCount(), 1UZ));
    };

    "XYChart clear sinks"_test = [] {
        auto chart = makeXYChart();

        chart->addSignalSink(makeTestStreamingSink("sink1"));
        chart->addSignalSink(makeTestStreamingSink("sink2"));

        expect(eq(chart->signalSinkCount(), 2UZ));

        chart->clearSignalSinks();
        expect(eq(chart->signalSinkCount(), 0UZ));
    };

    "Chart mixin via concrete types"_test = [] {
        auto xyChart = makeXYChart("MixinTest");

        expect(eq(xyChart->kChartTypeName, std::string_view("XYChart")));

        auto sink = makeTestStreamingSink("mixin_sink");
        xyChart->addSignalSink(sink);
        expect(eq(xyChart->signalSinkCount(), 1UZ));

        xyChart->clearSignalSinks();
        expect(eq(xyChart->signalSinkCount(), 0UZ));
    };

    "makeChartByType creates correct chart type"_test = [] {
        auto xyStorage = makeChartByType("XYChart", "TestXY");
        expect(std::holds_alternative<std::shared_ptr<XYChart>>(xyStorage));
        auto& xyChart = std::get<std::shared_ptr<XYChart>>(xyStorage);
        expect(eq(xyChart->kChartTypeName, std::string_view("XYChart")));

        auto yyStorage = makeChartByType("YYChart", "TestYY");
        expect(std::holds_alternative<std::shared_ptr<YYChart>>(yyStorage));
        auto& yyChart = std::get<std::shared_ptr<YYChart>>(yyStorage);
        expect(eq(yyChart->kChartTypeName, std::string_view("YYChart")));

        auto unknownStorage = makeChartByType("UnknownChart");
        expect(std::holds_alternative<std::monostate>(unknownStorage));
    };

    "registeredChartTypes queries block registry"_test = [] {
        registerDashboardBlocks(gr::globalBlockRegistry());
        auto types = registeredChartTypes();
        expect(!types.empty()) << fatal;
        expect(std::ranges::any_of(types, [](const std::string& type) { return type.ends_with("XYChart"); })) << "XYChart is registered";

        expect(std::is_sorted(types.begin(), types.end())) << "Types should be sorted";

        for (const auto& type : types) {
            std::string lowerType = type;
            std::transform(lowerType.begin(), lowerType.end(), lowerType.begin(), [](unsigned char c) { return std::tolower(c); });
            expect(lowerType.find("chart") != std::string::npos) << "All returned types should contain 'chart'";
        }
    };

    "hold and average include every new spectrum"_test = [] {
        const std::array<std::array<float, 2UZ>, 3UZ> magnitudes{{{1.f, 6.f}, {5.f, 2.f}, {3.f, 4.f}}};
        std::vector<gr::DataSet<float>>               history(magnitudes.size());
        for (std::size_t i = 0UZ; i < history.size(); ++i) {
            history[i].axis_names    = {"frequency"};
            history[i].axis_values   = {{100.f, 200.f}};
            history[i].signal_names  = {"magnitude"};
            history[i].signal_values = {magnitudes[i][0], magnitudes[i][1]};
        }
        SpectrumFrame newest = toSpectrumFrame(history.back()).value();
        newest.history       = history;

        TraceAccumulator all;
        forEachNewSpectrum(newest, 3UZ, [&](const SpectrumFrame& f) { all.update(f.yValues, f.nBins, 0.0, true); });
        expect(std::ranges::equal(all.maxHold(), std::array{5.f, 6.f}));
        expect(std::ranges::equal(all.average(), std::array{3.f, 4.f}));

        TraceAccumulator lastTwo;
        forEachNewSpectrum(newest, 2UZ, [&](const SpectrumFrame& f) { lastTwo.update(f.yValues, f.nBins, 0.0, true); });
        expect(std::ranges::equal(lastTwo.maxHold(), std::array{5.f, 4.f})) << "only the two newest";
    };

    "Helper functions"_test = [] {
        auto streamingSink = makeTestStreamingSink("helper_streaming");
        expect(streamingSink != nullptr);
        expect(eq(streamingSink->uniqueName(), std::string_view("helper_streaming")));

        auto datasetSink = makeTestDataSetSink("helper_dataset");
        expect(datasetSink != nullptr);
        expect(eq(datasetSink->uniqueName(), std::string_view("helper_dataset")));

        auto xyChart = makeXYChart();
        expect(xyChart != nullptr);
        expect(eq(xyChart->kChartTypeName, std::string_view("XYChart")));

        auto yyChart = makeYYChart();
        expect(yyChart != nullptr);
        expect(eq(yyChart->kChartTypeName, std::string_view("YYChart")));
    };

    "Minimal scientific values remain normalized without redundant exponents"_test = [] {
        expect(eq(axis::formatMinimalScientific(0.0), std::string{"0"}));
        expect(eq(axis::formatMinimalScientific(1.23), std::string{"1.23"}));
        expect(eq(axis::formatMinimalScientific(9.9999), std::string{"1E1"}));
        expect(eq(axis::formatMinimalScientific(99'400.0), std::string{"9.94E4"}));
        expect(eq(axis::formatMinimalScientific(99'999.0), std::string{"1E5"}));
        expect(eq(axis::formatMinimalScientific(-99'999.0), std::string{"-1E5"}));
        expect(eq(axis::formatMinimalScientific(std::numeric_limits<double>::quiet_NaN()), std::string{"nan"}));
        expect(eq(axis::formatMinimalScientific(std::numeric_limits<double>::infinity()), std::string{"inf"}));
        expect(eq(axis::formatMinimalScientific(-std::numeric_limits<double>::infinity()), std::string{"-inf"}));
    };

    "Scientific axis labels preserve values and units across display ranges"_test = [] {
        const auto formatScientific = [](double value, std::string_view unit) {
            std::array<char, 64UZ> buffer{};
            std::string            unitStorage(unit);
            const int              count = axis::formatScientific(value, buffer.data(), static_cast<int>(buffer.size()), unitStorage.data());
            const std::string      result(buffer.data());
            expect(eq(count, static_cast<int>(result.size())));
            return result;
        };

        expect(eq(formatScientific(0.0, "Hz"), std::string{"0Hz"}));
        expect(eq(formatScientific(1.23, "Hz"), std::string{"1.23Hz"}));
        expect(eq(formatScientific(99'999.0, "Hz"), std::string{"1E5Hz"}));
        expect(eq(formatScientific(0.00099999, "Hz"), std::string{"1E-3Hz"}));
        expect(eq(formatScientific(std::numeric_limits<double>::quiet_NaN(), "Hz"), std::string{"nanHz"}));
    };

    "Metric axis labels select SI prefixes and preserve units"_test = [] {
        const auto formatMetric = [](double value, std::string_view unit) {
            std::array<char, 64UZ> buffer{};
            std::string            unitStorage(unit);
            const int              count = axis::formatMetric(value, buffer.data(), static_cast<int>(buffer.size()), unitStorage.data());
            const std::string      result(buffer.data());
            expect(eq(count, static_cast<int>(result.size())));
            return result;
        };

        expect(eq(formatMetric(0.0, "Hz"), std::string{"0Hz"}));
        expect(eq(formatMetric(1'234.0, "Hz"), std::string{"1.234kHz"}));
        expect(eq(formatMetric(47.0, "Hz"), std::string{"47Hz"}));
        expect(eq(formatMetric(0.0033, "Hz"), std::string{"3.3mHz"}));
        expect(eq(formatMetric(std::numeric_limits<double>::quiet_NaN(), "Hz"), std::string{"nanHz"}));
        expect(eq(formatMetric(std::numeric_limits<double>::infinity(), "Hz"), std::string{"infHz"}));
        expect(eq(formatMetric(-std::numeric_limits<double>::infinity(), "Hz"), std::string{"-infHz"}));
    };

    "Signal shared between multiple charts"_test = [] {
        auto sink = makeTestStreamingSink("shared_signal", 16);

        for (int i = 0; i < 100; ++i) {
            sink->pushSample(static_cast<double>(i) * 0.01, std::sin(static_cast<float>(i) * 0.1f));
        }

        auto chart1 = makeXYChart();
        auto chart2 = makeXYChart();

        chart1->n_history         = 30U;
        chart2->n_history         = 50U;
        chart1->max_history_count = 64U; // above n_history; ignored for streaming samples
        chart2->max_history_count = 128U;
        chart1->addSignalSink(sink);
        expect(eq(sink->bufferCapacity(), 30UZ));
        chart2->addSignalSink(sink);

        expect(eq(chart1->signalSinks()[0]->sampleCount(), chart2->signalSinks()[0]->sampleCount()));

        expect(eq(sink->bufferCapacity(), 50UZ));
    };

    "YYChart creation"_test = [] {
        auto chart = makeYYChart();

        expect(eq(chart->kChartTypeName, std::string_view("YYChart")));
        expect(!chart->unique_name.value().empty());
        expect(chart->unique_name.value().find("YYChart") != std::string_view::npos);
    };

    "YYChart with two sinks"_test = [] {
        auto chart = makeYYChart();
        auto sink1 = makeTestStreamingSink("yy_sink1");
        auto sink2 = makeTestStreamingSink("yy_sink2");

        chart->addSignalSink(sink1);
        chart->addSignalSink(sink2);

        expect(eq(chart->signalSinks().size(), 2UZ));

        for (int i = 0; i < 100; ++i) {
            double t = static_cast<double>(i) * 0.01;
            sink1->pushSample(t, std::sin(2.0f * 3.14159f * static_cast<float>(t)));
            sink2->pushSample(t, std::sin(5.0f * 3.14159f * static_cast<float>(t)));
        }

        expect(eq(sink1->sampleCount(), 100UZ));
        expect(eq(sink2->sampleCount(), 100UZ));
    };

    "YYChart mixin methods"_test = [] {
        auto yyChart = makeYYChart("YYMixinTest");

        expect(eq(yyChart->kChartTypeName, std::string_view("YYChart")));

        auto sink = makeTestStreamingSink("yy_mixin_sink");
        yyChart->addSignalSink(sink);
        expect(eq(yyChart->signalSinkCount(), 1UZ));
    };

    "getSinkNames and syncSinksFromNames roundtrip"_test = [] {
        auto chart = makeXYChart();
        auto sink1 = makeTestStreamingSink("roundtrip_sink1");
        auto sink2 = makeTestStreamingSink("roundtrip_sink2");

        SinkRegistry::instance().registerSink(sink1);
        SinkRegistry::instance().registerSink(sink2);

        chart->addSignalSink(sink1);
        chart->addSignalSink(sink2);

        auto names = chart->getSinkNames();
        expect(eq(names.size(), 2UZ));

        chart->clearSignalSinks();
        expect(eq(chart->signalSinkCount(), 0UZ));

        chart->syncSinksFromNames(names);
        expect(eq(chart->signalSinkCount(), 2UZ));

        SinkRegistry::instance().unregisterSink(sink1->uniqueName());
        SinkRegistry::instance().unregisterSink(sink2->uniqueName());
    };

    "Axis parsing selects the n-th entry per axis kind"_test = [] {
        expect(!parseAxisConfig({}, AxisKind::X));
        expect(!parseAxisConfig({{"axes", "not a tensor"}}, AxisKind::X));

        gr::Tensor<gr::pmt::Value> axes(gr::extents_from, {7UZ});
        axes[0] = gr::property_map{{"axis", "Y"}, {"min", 1}, {"max", 2.5f}};
        axes[1] = gr::property_map{{"axis", "X"}, {"scale", "tImE"}, {"format", "mEtRiC"}, {"plot_tags", 0}};
        axes[2] = 42;
        axes[3] = gr::property_map{{"axis", 1}};
        axes[4] = gr::property_map{{"scale", "Log10"}};
        axes[5] = gr::property_map{{"axis", "unknown"}};
        axes[6] = gr::property_map{{"axis", "y"}, {"scale", 7}, {"format", 7}, {"width", 80}, {"plot_tags", false}};
        const gr::property_map constraints{{"axes", std::move(axes)}};
        const auto             x  = parseAxisConfig(constraints, AxisKind::X);
        const auto             y  = parseAxisConfig(constraints, AxisKind::Y);
        const auto             y2 = parseAxisConfig(constraints, AxisKind::Y, 1UZ);

        expect(x && y && y2) << fatal;
        expect(x->scale == AxisScale::Time);
        expect(x->format == LabelFormat::Metric);
        expect(x->plotTags);
        expect(eq(y->min, 1.f));
        expect(eq(y->max, 2.5f));
        expect(std::isnan(y->width));
        expect(y->plotTags);
        expect(!y->scale);
        expect(y->format == LabelFormat::Auto);
        expect(std::isnan(y2->min) && std::isnan(y2->max));
        expect(!y2->scale);
        expect(y2->format == LabelFormat::Auto);
        expect(eq(y2->width, 80.f));
        expect(!y2->plotTags);
        expect(!parseAxisConfig(constraints, AxisKind::X, 1UZ));
        expect(!parseAxisConfig(constraints, AxisKind::Y, 2UZ));
    };

    "Axis parsing reads the placement and the title: Outside and shown without them, a Canvas axis without labels is None"_test = [] {
        gr::Tensor<gr::pmt::Value> axes(gr::extents_from, {4UZ});
        axes[0] = gr::property_map{{"axis", "Y"}};
        axes[1] = gr::property_map{{"axis", "Y"}, {"placement", "cAnVaS"}, {"show_title", false}};
        axes[2] = gr::property_map{{"axis", "X"}, {"placement", "None"}};
        axes[3] = gr::property_map{{"axis", "Y"}, {"placement", "Canvas"}, {"format", "None"}};
        const gr::property_map constraints{{"axes", std::move(axes)}};
        const auto             y1 = parseAxisConfig(constraints, AxisKind::Y);
        const auto             y2 = parseAxisConfig(constraints, AxisKind::Y, 1UZ);
        const auto             y3 = parseAxisConfig(constraints, AxisKind::Y, 2UZ);
        const auto             x  = parseAxisConfig(constraints, AxisKind::X);

        expect(y1 && y2 && y3 && x) << fatal;
        expect(decorationOf(y1).placement == AxisPlacement::Outside && decorationOf(y1).showTitle);
        expect(decorationOf(y2).placement == AxisPlacement::Canvas && !decorationOf(y2).showTitle);
        expect(decorationOf(x).placement == AxisPlacement::None && decorationOf(x).showTitle);
        expect(decorationOf(y3).placement == AxisPlacement::None) << "format None leaves nothing to draw on the canvas";
        expect(decorationOf(std::nullopt).placement == AxisPlacement::Outside && decorationOf(std::nullopt).showTitle) << "no entry: the default";
        expect(decorationOf(std::nullopt, {.placement = AxisPlacement::None}).placement == AxisPlacement::None) << "no entry: the fallback";
    };

    "Axis parsing reads the SymLog linear threshold"_test = [] {
        gr::Tensor<gr::pmt::Value> axes(gr::extents_from, {2UZ});
        axes[0] = gr::property_map{{"axis", "Y"}, {"scale", "SymLog"}, {"linear_threshold", 0.001f}};
        axes[1] = gr::property_map{{"axis", "X"}, {"scale", "SymLog"}};
        const gr::property_map constraints{{"axes", std::move(axes)}};
        const auto             y = parseAxisConfig(constraints, AxisKind::Y);
        const auto             x = parseAxisConfig(constraints, AxisKind::X);
        expect(fatal(y && x));
        expect(eq(y->linearThreshold, 0.001f));
        expect(std::isnan(x->linearThreshold)) << "absent: ImPlot's own SymLog";
    };

    // ground truth, analytic: f(v) = sign(v) log10(1 + |v|/c).
    // At c = 1 mFS, f(±c) = ±log10 2, f(1) = log10 1001, and the decades from c to 1 are 1 m, 10 m, 100 m and 1 on each side of zero.
    "SymLog with a linear threshold: log10(1 + |v|/c), odd, inverted exactly, ticked by decade"_test = [] {
        double c = 1e-3;
        expect(approx(axis::symLogForward(0.0, &c), 0.0, 1e-15));
        expect(approx(axis::symLogForward(c, &c), std::log10(2.0), 1e-12));
        expect(approx(axis::symLogForward(-c, &c), -std::log10(2.0), 1e-12));
        expect(approx(axis::symLogForward(1.0, &c), std::log10(1001.0), 1e-12));
        for (const double v : {-0.9, -2e-3, -1e-4, 0.0, 5e-4, 0.25, 1.0}) {
            expect(approx(axis::symLogInverse(axis::symLogForward(v, &c), &c), v, 1e-12)) << v;
        }
        const std::vector<double> ticks = axis::symLogDecadeTicks(c, 1.0);
        const std::vector<double> decades{-1.0, -0.1, -0.01, -0.001, 0.0, 0.001, 0.01, 0.1, 1.0};
        expect(fatal(eq(ticks.size(), decades.size())));
        for (std::size_t i = 0UZ; i < ticks.size(); ++i) {
            expect(approx(ticks[i], decades[i], 1e-12)) << i;
        }
        expect(axis::symLogDecadeTicks(c, 0.5 * c) == std::vector<double>{0.0}) << "range inside the linear band";
        expect(axis::symLogDecadeTicks(c, 0.0) == std::vector<double>{0.0}) << "empty range";
    };

    "findOrCreateCategory with 3 different groups"_test = [] {
        std::array<std::optional<AxisCategory>, 3> categories{};

        auto idx0 = axis::findOrCreateCategory(categories, "voltage", "V", 0xFF0000);
        auto idx1 = axis::findOrCreateCategory(categories, "current", "A", 0x00FF00);
        auto idx2 = axis::findOrCreateCategory(categories, "power", "W", 0x0000FF);

        expect(idx0.has_value());
        expect(idx1.has_value());
        expect(idx2.has_value());
        expect(eq(*idx0, 0UZ));
        expect(eq(*idx1, 1UZ));
        expect(eq(*idx2, 2UZ));
    };

    "findOrCreateCategory overflow returns nullopt"_test = [] {
        std::array<std::optional<AxisCategory>, 3> categories{};

        axis::findOrCreateCategory(categories, "voltage", "V", 0xFF0000);
        axis::findOrCreateCategory(categories, "current", "A", 0x00FF00);
        axis::findOrCreateCategory(categories, "power", "W", 0x0000FF);
        auto overflow = axis::findOrCreateCategory(categories, "temperature", "K", 0xFFFF00);

        expect(!overflow.has_value());
    };

    "findOrCreateCategory merges matching quantity and unit"_test = [] {
        std::array<std::optional<AxisCategory>, 3> categories{};

        auto idx0   = axis::findOrCreateCategory(categories, "voltage", "V", 0xFF0000);
        auto idx1   = axis::findOrCreateCategory(categories, "current", "A", 0x00FF00);
        auto idxDup = axis::findOrCreateCategory(categories, "voltage", "V", 0x00FFFF);

        expect(idx0.has_value());
        expect(idx1.has_value());
        expect(idxDup.has_value());
        expect(eq(*idx0, *idxDup)) << "same quantity+unit should return same index";
        expect(eq(*idx1, 1UZ));
    };

    "YYChart buildMultiYCategories groups sinks correctly"_test = [] {
        auto chart = makeYYChart("GroupTest");

        auto sinkX                     = makeTestStreamingSink("x_signal");
        sinkX->metadata.signalQuantity = "time";
        sinkX->metadata.signalUnit     = "s";

        // sink[1] and sink[2] share quantity+unit -> same Y-axis group
        auto sinkY1                     = makeTestStreamingSink("y_voltage1");
        sinkY1->metadata.signalQuantity = "voltage";
        sinkY1->metadata.signalUnit     = "V";

        auto sinkY2                     = makeTestStreamingSink("y_voltage2");
        sinkY2->metadata.signalQuantity = "voltage";
        sinkY2->metadata.signalUnit     = "V";

        // sink[3] has a different quantity -> separate Y-axis group
        auto sinkY3                     = makeTestStreamingSink("y_current");
        sinkY3->metadata.signalQuantity = "current";
        sinkY3->metadata.signalUnit     = "A";

        chart->addSignalSink(sinkX);
        chart->addSignalSink(sinkY1);
        chart->addSignalSink(sinkY2);
        chart->addSignalSink(sinkY3);

        for (auto& s : chart->signalSinks()) {
            s->pushSample(0.0, 1.0f);
        }

        // buildMultiYCategories is private; axis::findOrCreateCategory is the same mechanism
        std::array<std::optional<AxisCategory>, 3> yCategories{};
        std::array<std::vector<std::string>, 3>    yAxisGroups{};
        std::vector<std::size_t>                   overflowSinkIndices;

        for (std::size_t i = 1; i < chart->signalSinks().size(); ++i) {
            const auto& sink = chart->signalSinks()[i];
            auto        idx  = axis::findOrCreateCategory(yCategories, sink->signalQuantity(), sink->signalUnit(), sink->color());
            if (idx.has_value()) {
                yAxisGroups[*idx].push_back(std::string(sink->uniqueName()));
            } else {
                overflowSinkIndices.push_back(i);
            }
        }

        expect(eq(axis::activeAxisCount(yCategories), 2UZ)) << "should have 2 Y-axis categories";
        expect(eq(yAxisGroups[0].size(), 2UZ)) << "voltage group should have 2 sinks";
        expect(eq(yAxisGroups[1].size(), 1UZ)) << "current group should have 1 sink";
        expect(overflowSinkIndices.empty()) << "no overflow with 2 distinct groups";
    };

    "YYChart buildMultiYCategories overflow"_test = [] {
        auto chart = makeYYChart("OverflowTest");

        auto sinkX = makeTestStreamingSink("x_sig");
        chart->addSignalSink(sinkX);

        // 4 Y sinks with 4 distinct quantity+unit pairs -> 4th overflows (max 3 axes)
        std::vector<std::pair<std::string, std::string>> units = {{"voltage", "V"}, {"current", "A"}, {"power", "W"}, {"temperature", "K"}};
        for (std::size_t i = 0; i < units.size(); ++i) {
            auto sink                     = makeTestStreamingSink("y_" + std::to_string(i));
            sink->metadata.signalQuantity = units[i].first;
            sink->metadata.signalUnit     = units[i].second;
            chart->addSignalSink(sink);
        }

        std::array<std::optional<AxisCategory>, 3> yCategories{};
        std::vector<std::size_t>                   overflowSinkIndices;

        for (std::size_t i = 1; i < chart->signalSinks().size(); ++i) {
            const auto& sink = chart->signalSinks()[i];
            auto        idx  = axis::findOrCreateCategory(yCategories, sink->signalQuantity(), sink->signalUnit(), sink->color());
            if (!idx.has_value()) {
                overflowSinkIndices.push_back(i);
            }
        }

        expect(eq(axis::activeAxisCount(yCategories), 3UZ)) << "should fill all 3 Y-axis slots";
        expect(eq(overflowSinkIndices.size(), 1UZ)) << "4th distinct group should overflow";
    };

    // ground truth, analytic: a cell hit by n spectra with decay τ holds Σ_{k<n} (1 − 1/τ)^k = τ (1 − (1 − 1/τ)^n);
    // τ = 4, n = 6: 4 (1 − 0.75^6) = 3.2880859375.
    // Rows of 1 unit from yMax = 10: value 5 is row 5
    "a constant spectrum fills one cell per column to tau (1 - (1 - 1/tau)^n), and the peak with it"_test = [] {
        DensityGrid grid;
        grid.resize(4UZ, 10UZ);
        const std::array spectrum{5.f, 5.f, 5.f, 5.f};
        for (int n = 0; n < 6; ++n) {
            grid.accumulate(spectrum, 0.0, 10.0, 4.0);
        }
        constexpr float kExpected = 3.2880859375f;
        for (std::size_t column = 0UZ; column < 4UZ; ++column) {
            expect(approx(grid.cells[5UZ * 4UZ + column], kExpected, 1e-5f)) << "column" << column;
        }
        expect(approx(std::accumulate(grid.cells.begin(), grid.cells.end(), 0.f), 4.f * kExpected, 1e-4f)) << "no other cell";
        expect(approx(grid.peak, kExpected, 1e-5f));
        expect(approx(grid.fullScale(DensityNormalisation::peak), grid.fullScale(DensityNormalisation::maximum), 1e-5f)) << "a steady signal: the same full scale";
    };

    // ground truth by construction: rows of 1 unit from yMax = 10 down to yMin = 0
    "a value beyond the range lands in the edge row, NaN in none"_test = [] {
        DensityGrid grid;
        grid.resize(4UZ, 10UZ);
        grid.accumulate(std::array{11.f, -1.f, std::numeric_limits<float>::quiet_NaN(), 10.f}, 0.0, 10.0, 0.0);
        expect(eq(grid.cells[0UZ * 4UZ + 0UZ], 1.f)) << "above yMax: the top row";
        expect(eq(grid.cells[9UZ * 4UZ + 1UZ], 1.f)) << "below yMin: the bottom row";
        expect(eq(std::ranges::count_if(std::views::iota(0U, 10U), [&grid](std::size_t row) { return grid.cells[row * 4UZ + 2UZ] == 0.f; }), 10)) << "NaN: nowhere";
        expect(eq(grid.cells[0UZ * 4UZ + 3UZ], 1.f)) << "yMax itself: the top row";
    };

    // ground truth by construction: without decay, values 5 then 6 in one column hit two cells once each, after two spectra
    "peak normalisation counts the spectra, maximum the densest cell"_test = [] {
        DensityGrid grid;
        grid.resize(1UZ, 10UZ);
        grid.accumulate(std::array{5.f}, 0.0, 10.0, 0.0);
        grid.accumulate(std::array{6.f}, 0.0, 10.0, 0.0);
        expect(eq(grid.cells[5UZ], 1.f) && eq(grid.cells[4UZ], 1.f));
        expect(eq(grid.fullScale(DensityNormalisation::peak), 2.f)) << "τ = 0 accumulates: the peak counts every spectrum";
        expect(eq(grid.fullScale(DensityNormalisation::maximum), 1.f));
    };

    // ground truth by construction: three points fit ten pixel columns, so the band is y ± σ at each point
    "an error band follows each point while there are no more points than pixel columns"_test = [] {
        const std::array      x{0.0, 1.0, 2.0};
        const std::array      y{0.0, 1.0, 2.0};
        const std::array      sigma{0.5, 1.0, 0.5};
        const axis::ErrorBand band = axis::errorBand(x, y, sigma, 10UZ);
        expect(band.perPoint);
        expect(band.x == std::vector{0.0, 1.0, 2.0});
        expect(band.lower == std::vector{-0.5, 0.0, 1.5});
        expect(band.upper == std::vector{0.5, 2.0, 2.5});
    };

    // ground truth by hand: six points in two columns of three;
    // column 0: y − σ = {-1, 4, -1}, y + σ = {1, 6, 3};
    // column 1: y − σ = {2, 2, -1}, y + σ = {2, 2, 5}
    "a decimated error band keeps each pixel column's lowest y - sigma and highest y + sigma"_test = [] {
        const std::array      x{0.0, 1.0, 2.0, 3.0, 4.0, 5.0};
        const std::array      y{0.0, 5.0, 1.0, 2.0, 2.0, 2.0};
        const std::array      sigma{1.0, 1.0, 2.0, 0.0, 0.0, 3.0};
        const axis::ErrorBand band = axis::errorBand(x, y, sigma, 2UZ);
        expect(!band.perPoint) << "decimated: no bars";
        expect(band.x == std::vector{0.0, 3.0}) << "at each column's first point";
        expect(band.lower == std::vector{-1.0, -1.0});
        expect(band.upper == std::vector{6.0, 5.0});
    };

    // ground truth, arithmetic: 101 points over 400 px are 4 px apart, closer than 5 px caps; 51 points are 8 px apart
    "combo draws bars while their caps do not overlap, else the surface"_test = [] {
        expect(axis::capsOverlap(0.0, 400.0, 101UZ, 5.0)) << "4 px apart: the surface";
        expect(!axis::capsOverlap(0.0, 400.0, 51UZ, 5.0)) << "8 px apart: bars";
        expect(axis::capsOverlap(400.0, 0.0, 101UZ, 5.0)) << "descending x alike";
        expect(!axis::capsOverlap(0.0, 0.0, 1UZ, 5.0)) << "a single point: a bar";
    };

    // ground truth by construction: of {-inf, 3, NaN, -2, +inf} the finite values span -2 to 3
    "a colour scale follows the finite values only"_test = [] {
        constexpr float kInf  = std::numeric_limits<float>::infinity();
        const auto      range = finiteRange(std::array{-kInf, 3.f, std::numeric_limits<float>::quiet_NaN(), -2.f, kInf});
        expect(range.has_value() >> fatal);
        expect(eq(range->first, -2.0) && eq(range->second, 3.0));
        expect(!finiteRange(std::array{-kInf, kInf}).has_value()) << "none finite";

        SurfaceBuffer surface; // a dB spectrum with an empty bin: the first frame sets the scale to its finite span
        surface.init(3UZ, 2UZ);
        surface.updateAutoScale(std::array{-kInf, -60.f, -40.f}, 3UZ);
        expect(eq(surface._scaleMin, -60.0) && eq(surface._scaleMax, -40.0)) << "not -inf";
    };

    // ground truth by construction: two channels of three samples, with names, ranges and one trigger at sample 1
    "a remote acquisition becomes one consistent DataSet, its trigger an event of every signal"_test = [] {
        opendigitizer::acq::Acquisition acq;
        acq.channelNames               = std::vector<std::string>{"a", "b"};
        acq.channelQuantities          = std::vector<std::string>{"voltage", "current"};
        acq.channelUnits               = std::vector<std::string>{"V", "A"};
        acq.channelRangeMin            = std::vector<float>{-1.f, -2.f};
        acq.channelRangeMax            = std::vector<float>{1.f, 2.f};
        acq.channelTimeSinceRefTrigger = std::vector<float>{0.f, 1.f, 2.f};
        acq.channelValues              = opencmw::MultiArray<float, 2>({1.f, 2.f, 3.f, 4.f, 5.f, 6.f}, std::array<uint32_t, 2>{2U, 3U});
        acq.triggerIndices             = std::vector<int64_t>{1};
        acq.triggerYamlPropertyMaps    = std::vector<std::string>{"trigger_name: CMD_X\n"};

        const auto nowNs  = [] { return static_cast<std::int64_t>(gr::settings::convertTimePointToUint64Ns(std::chrono::system_clock::now())); };
        const auto before = nowNs();
        const auto ds     = RemoteDataSetSource<float>::toDataSet(acq, 7U);
        const auto after  = nowNs();
        expect(gr::dataset::checkConsistency(ds).has_value()) << "as GR4 checks a DataSet";
        expect(ds.timestamp >= before && ds.timestamp <= after) << "an undated acquisition is dated on arrival";
        acq.acqLocalTimeStamp = 1'700'000'000'000'000'000;
        expect(eq(RemoteDataSetSource<float>::toDataSet(acq, 7U).timestamp, 1'700'000'000'000'000'000)) << "a dated one keeps its time";
        expect(eq(ds.meta_information.size(), 2UZ) && eq(ds.timing_events.size(), 2UZ)) << "one entry per signal";
        expect(eq(ds.timing_events[1].size(), 1UZ) && eq(ds.timing_events[1][0].first, 1)) << "the trigger at sample 1 of the second signal too";
        expect(eq(ds.signalValues(1)[2], 6.f));

        acq.channelNames   = std::vector<std::string>{"a"};
        const auto unnamed = RemoteDataSetSource<float>::toDataSet(acq, 0U); // a DataSet without signal names has no signalValues(i): must not throw
        expect(!gr::dataset::checkConsistency(unnamed).has_value()) << "a channel without a name is reported";
        expect(eq(unnamed.signal_values.size(), 6UZ) && eq(unnamed.signal_values[5], 6.f)) << "the values arrive all the same";

        const auto noErrors = RemoteDataSetSource<gr::UncertainValue<float>>::toDataSet(acq, 0U);
        expect(eq(noErrors.signal_values[5].value, 6.f) && eq(noErrors.signal_values[5].uncertainty, 0.f)) << "no channel errors: σ = 0";
        acq.channelErrors    = opencmw::MultiArray<float, 2>({.1f, .2f, .3f, .4f, .5f, .6f}, std::array<uint32_t, 2>{2U, 3U});
        const auto withError = RemoteDataSetSource<gr::UncertainValue<float>>::toDataSet(acq, 0U);
        expect(eq(withError.signal_values[5].value, 6.f) && eq(withError.signal_values[5].uncertainty, .6f)) << "each value with its channel error";
    };

    "capacity request expiry reduces capacity"_test = [] {
        auto sink = makeTestStreamingSink("expiry_test", 1000);

        const auto now = CapacityRequests::clock::now();
        sink->requestCapacity("chart1", 3000, std::chrono::seconds{60}, now);
        sink->requestCapacity("chart2", 5000, std::chrono::seconds{0}, now);
        expect(eq(sink->bufferCapacity(), 5000UZ));

        sink->expireCapacityRequests(now + std::chrono::milliseconds(10));
        expect(eq(sink->bufferCapacity(), 3000UZ)) << "after expiry, should fall back to chart1's request";
    };

    "SignalKind bitwise operators"_test = [] {
        expect((SignalKind::Streaming | SignalKind::Dataset1D) == SignalKind::All);
        expect((SignalKind::All & SignalKind::Streaming) == SignalKind::Streaming);
        expect((SignalKind::All & SignalKind::Dataset1D) == SignalKind::Dataset1D);
        expect((SignalKind::Streaming & SignalKind::Dataset1D) == SignalKind::None);
        expect((SignalKind::None | SignalKind::None) == SignalKind::None);
        expect((SignalKind::None & SignalKind::All) == SignalKind::None);
    };

    "detail::isCompatible truth table"_test = [] {
        using charts::detail::isCompatible;

        expect(isCompatible(SignalKind::Streaming, SignalKind::Streaming)) << "streaming vs streaming";
        expect(!isCompatible(SignalKind::Streaming, SignalKind::Dataset1D)) << "streaming vs dataset-only";
        expect(isCompatible(SignalKind::Dataset1D, SignalKind::Dataset1D)) << "dataset vs dataset";
        expect(!isCompatible(SignalKind::Dataset1D, SignalKind::Streaming)) << "dataset vs streaming-only";
        expect(isCompatible(SignalKind::Streaming, SignalKind::All)) << "streaming vs all";
        expect(isCompatible(SignalKind::Dataset1D, SignalKind::All)) << "dataset vs all";
        expect(!isCompatible(SignalKind::None, SignalKind::All)) << "none vs all";
        expect(!isCompatible(SignalKind::None, SignalKind::Streaming)) << "none vs streaming";
        expect(!isCompatible(SignalKind::None, SignalKind::Dataset1D)) << "none vs dataset";
        expect(isCompatible(SignalKind::All, SignalKind::All)) << "all vs all";
        expect(isCompatible(SignalKind::All, SignalKind::Streaming)) << "all vs streaming";
        expect(isCompatible(SignalKind::Image2D, SignalKind::Image2D)) << "image vs image";
        expect(!isCompatible(SignalKind::Image2D, SignalKind::All)) << "image vs 1D charts";
    };

    "displayedSignalKinds empty chart returns None"_test = [] {
        auto chart = makeXYChart("compat_empty");
        expect(chart->displayedSignalKinds() == SignalKind::None);
    };

    "displayedSignalKinds with streaming sink"_test = [] {
        auto chart = makeXYChart("compat_streaming");
        chart->addSignalSink(makeTestStreamingSink("s1"));
        expect(chart->displayedSignalKinds() == SignalKind::Streaming);
    };

    "displayedSignalKinds with dataset sink"_test = [] {
        auto chart = makeXYChart("compat_dataset");
        chart->addSignalSink(makeTestDataSetSink("d1"));
        expect(chart->displayedSignalKinds() == SignalKind::Dataset1D);
    };

    "displayedSignalKinds with mixed sinks returns All"_test = [] {
        auto chart = makeXYChart("compat_mixed");
        chart->addSignalSink(makeTestStreamingSink("s1"));
        chart->addSignalSink(makeTestDataSetSink("d1"));
        expect(chart->displayedSignalKinds() == SignalKind::All);
    };

    "chartSignalCompatibilityRegistry contains registered chart types"_test = [] {
        using namespace charts;

        gr::BlockRegistry blockRegistry;
        registerDashboardBlocks(blockRegistry);
        auto expectEntry = []<typename T>() {
            const auto&      registry = charts::chartTypes();
            std::string_view name     = registeredId<T>();
            auto             iterator = registry.find(name);
            if (iterator == registry.end()) {
                expect(false) << name << " should be registered";
            } else {
                expect(iterator->second == T::kSupportedSignals);
            }
        };

        expectEntry.template operator()<XYChart>();
        expectEntry.template operator()<YYChart>();
        expectEntry.template operator()<SpectrumPlot>();
        expectEntry.template operator()<SpectrumDensity>();
        expectEntry.template operator()<SpectrumView>();
        expectEntry.template operator()<SurfacePlot>();
        expectEntry.template operator()<WaterfallPlot>();
        expectEntry.template operator()<ImageChart>();
        expectEntry.template operator()<TensorRowsChart>();
    };

    "a lifecycle reset() on a scheduler thread leaves render state to the render thread's next draw"_test = [] {
        SpectrumPlot plot;
        plot._tracesPerSink["sink"]._frameCount = 7UZ;

        std::thread([&plot] { plot.reset(); }).join();
        expect(eq(plot._tracesPerSink.size(), 1UZ)) << "reset() must not touch draw state off the render thread";

        plot.applyPendingRenderReset();
        expect(plot._tracesPerSink.empty());

        plot._tracesPerSink["sink"]._frameCount = 7UZ;
        plot.applyPendingRenderReset();
        expect(eq(plot._tracesPerSink.size(), 1UZ)) << "one reset() clears once";
    };

    "an ImPlotSink<Tensor> keeps the newest frame, or max_backlog frames in order, and clamps a request into what it holds"_test = [] {
        using namespace std::string_literals;
        const auto framesThrough = [](gr::Size_t backlog, std::vector<std::vector<std::size_t>> shapes, auto check) {
            gr::Graph graph;
            auto&     source = graph.emplaceBlock<gr::testing::TensorSource<float>>();
            auto&     sink   = graph.emplaceBlock<ImPlotSink<gr::Tensor<float>>>({{"max_backlog", backlog}});
            for (std::size_t k = 0UZ; k < shapes.size(); ++k) {
                const std::size_t n = std::ranges::fold_left(shapes[k], 1UZ, std::multiplies{});
                source._frames.push_back({.extents = shapes[k], .elements = std::vector<float>(n, static_cast<float>(k + 1UZ))});
            }
            expect(graph.connect(source, "out"s, sink, "in"s).has_value());
            gr::scheduler::Simple sched;
            expect(sched.exchange(std::move(graph)).has_value());
            expect(sched.runAndWait().has_value());
            check(sink);
        };
        const std::vector<std::vector<std::size_t>> fiveFrames(5UZ, std::vector<std::size_t>{1UZ, 2UZ});
        const auto                                  valueOf = [](const auto& frame) { return std::get<std::span<const float>>(frame.values).front(); };

        framesThrough(2U, fiveFrames, [&](const auto& sink) {
            expect(eq(sink.signalSink()->frame().generation, 5U) && eq(valueOf(sink.signalSink()->frame()), 5.f)) << "the newest";
            expect(eq(sink.signalSink()->frame(1U).generation, 3U) && eq(valueOf(sink.signalSink()->frame(1U)), 3.f)) << "clamped to the oldest held";
            expect(eq(valueOf(sink.signalSink()->frame(4U)), 4.f) && eq(sink.signalSink()->frame(9U).generation, 5U));
            expect(eq(sink.signalSink()->totalSampleCount(), 5UZ)) << "every frame counted, also those not held";
        });
        framesThrough(0U, fiveFrames, [](const auto& sink) { expect(eq(sink.signalSink()->frame(1U).generation, 5U)) << "max_backlog 0 holds the newest only"; });
        framesThrough(0U, {{3UZ}}, [](const auto& sink) { expect(eq(sink.signalSink()->frame().generation, 0U)) << "a rank-1 tensor is no image"; });
    };

    "the image chart counts the frames between two shown ones"_test = [] {
        expect(eq(skippedBetween(0U, 7U), 0U)) << "none before the first frame";
        expect(eq(skippedBetween(3U, 4U), 0U) && eq(skippedBetween(3U, 9U), 5U) && eq(skippedBetween(9U, 9U), 0U));
    };

    "the dashboard registry provides ImPlotSink for float64, DataSet<float64> and events, and the localisation blocks"_test = [] {
        gr::BlockRegistry registry;
        registerDashboardBlocks(registry);
        for (const std::string_view name : {"opendigitizer::ImPlotSink<float32>", "opendigitizer::ImPlotSink<float64>", "opendigitizer::ImPlotSink<gr::DataSet<float32>>", "opendigitizer::ImPlotSink<gr::DataSet<float64>>"}) {
            expect(registry.contains(name)) << name;
        }
        for (const std::string_view name : {"opendigitizer::ImPlotSink<int16>", "opendigitizer::ImPlotSink<gr::UncertainValue<uint64>>", "opendigitizer::ImPlotSink<gr::DataSet<int8>>", "opendigitizer::ImPlotSink<gr::Tensor<uint16>>", "opendigitizer::ImPlotSink<gr::DataSet<gr::UncertainValue<float32>>>", "opendigitizer::ImPlotSink<gr::DataSet<complex<float32>>>", "opendigitizer::ImPlotSink<complex<float32>>", "opendigitizer::ImPlotSink<gr::UncertainValue<complex<float64>>>"}) {
            expect(registry.contains(name)) << name << "(every sample type in every form, spelt as GR4 spells it)";
        }
        for (const std::string_view name : {"opendigitizer::ImPlotSink<gr::pmt::ValueMap>", "opendigitizer::localisation::DelayLocator", "opendigitizer::localisation::PointSourceArrivals", "opendigitizer::charts::LocalisationChart"}) {
            expect(registry.contains(name)) << name << "(the event sink's key spells gr::property_map as gr::pmt::ValueMap)";
        }
    };

    "TensorRowsChart places and names traces by the frame's axis coordinates, else by index"_test = [] {
        const ImageAxis none{};
        const ImageAxis lag{.origin = -0.001, .step = 1.0 / 48000.0, .name = "lag", .unit = "s"};
        const ImageAxis pair{.origin = 0.0, .step = 1.0, .name = "pair", .unit = ""};
        expect(eq(axisCoordinate(none, 7UZ), 7.0) && lt(std::abs(axisCoordinate(lag, 48UZ)), 1e-12)) << "lag 0 in the middle of 97 columns";
        expect(axisTitle(none, "column") == "column" && axisTitle(lag, "column") == "lag [s]" && axisTitle(pair, "column") == "pair");
        expect(rowLabel(none, 3UZ) == "row 3" && rowLabel(pair, 3UZ) == "pair 3");
    };

    "TensorRowsChart with lag_columns draws a cross-correlation frame against the lag in s"_test = [] {
        const ImageAxis lag = charts::lagAxis(65UZ, 48000.0);
        expect(eq(lag.origin, -32.0 / 48000.0) && eq(lag.step, 1.0 / 48000.0) && lag.name == "lag" && lag.unit == "s");
        expect(lt(std::abs(axisCoordinate(lag, 32UZ)), 1e-12)) << "lag 0 in the middle of 2 * 32 + 1 columns";

        charts::TensorRowsChart chart;
        FrameView               untagged{.values = {}, .rows = 3UZ, .columns = 65UZ};
        expect(chart.columnAxis(untagged, 48000.f).name.empty()) << "off by default: the column index";
        chart.lag_columns = true;
        expect(chart.columnAxis(untagged, 48000.f).name == "lag" && eq(chart.columnAxis(untagged, 48000.f).step, 1.0 / 48000.0));
        expect(chart.columnAxis(untagged, 0.f).name.empty()) << "no sample rate: the column index";
        FrameView tagged = untagged;
        tagged.axes[1]   = {.origin = -0.5, .step = 0.25, .name = "delay", .unit = "ms"};
        expect(chart.columnAxis(tagged, 48000.f).name == "delay" && eq(chart.columnAxis(tagged, 48000.f).step, 0.25)) << "a gr:axis_* tag wins over lag_columns";
    };

#if __has_include(<gnuradio-4.0/localisation/PairCrossSpectra.hpp>)
    "GR4 PairCrossCorrelation's lag axis tag and TensorRowsChart's lagAxis agree: origin -L/fs, step 1/fs, in s"_test = [] {
        using namespace std::string_literals;
        constexpr gr::Size_t kMaxLag = 32U;
        constexpr float      kRate   = 48000.f;
        gr::Graph            graph;
        auto&                source      = graph.emplaceBlock<gr::testing::TensorSource<float>>();
        auto&                correlation = graph.emplaceBlock<gr::localisation::PairCrossCorrelation<float>>({{"max_lag", kMaxLag}});
        auto&                sink        = graph.emplaceBlock<ImPlotSink<gr::Tensor<float>>>();
        std::vector<float>   rows(3UZ * 256UZ);
        for (std::size_t i = 0UZ; i < rows.size(); ++i) {
            rows[i] = std::sin(0.37f * static_cast<float>(i)) + std::cos(1.3f * static_cast<float>(i % 256UZ));
        }
        source._frames.push_back({.extents = {3UZ, 256UZ}, .elements = rows});
        source._sampleRate = kRate;
        expect(graph.connect(source, "out"s, correlation, "in"s).has_value());
        expect(graph.connect(correlation, "out"s, sink, "in"s).has_value());
        gr::scheduler::Simple sched;
        expect(sched.exchange(std::move(graph)).has_value());
        expect(sched.runAndWait().has_value());
        const auto      frame = sink.signalSink()->frame();
        const ImageAxis ours  = charts::lagAxis(2UZ * kMaxLag + 1UZ, static_cast<double>(kRate));
        expect(eq(frame.columns, 2UZ * kMaxLag + 1UZ) && frame.axes[1].name == "lag" && frame.axes[1].unit == "s") << frame.axes[1].name;
        expect(lt(std::abs(frame.axes[1].origin - ours.origin), 1e-12) && lt(std::abs(frame.axes[1].step - ours.step), 1e-15)) << std::format("tag {} + {}, lagAxis {} + {}", frame.axes[1].origin, frame.axes[1].step, ours.origin, ours.step);
    };
#endif

    "an ImPlotSink<Tensor> takes a frame's axes from its gr:axis_* tags"_test = [] {
        using namespace std::string_literals;
        gr::Graph                  graph;
        auto&                      source = graph.emplaceBlock<gr::testing::TensorSource<float>>();
        auto&                      sink   = graph.emplaceBlock<ImPlotSink<gr::Tensor<float>>>();
        gr::Tensor<gr::pmt::Value> names(gr::extents_from, {2UZ});
        gr::Tensor<gr::pmt::Value> units(gr::extents_from, {2UZ});
        names[0]         = gr::pmt::Value{"pair"};
        names[1]         = gr::pmt::Value{"lag"};
        units[0]         = gr::pmt::Value{""};
        units[1]         = gr::pmt::Value{"s"};
        source._firstTag = gr::property_map{{std::string(gr::tag::kAxisOrigin.key()), gr::Tensor<double>(gr::data_from, {0.0, -0.001})}, {std::string(gr::tag::kAxisStep.key()), gr::Tensor<double>(gr::data_from, {1.0, 1.0 / 48000.0})}, {std::string(gr::tag::kAxisName.key()), names}, {std::string(gr::tag::kAxisUnit.key()), units}};
        source._frames.push_back({.extents = {2UZ, 97UZ}, .elements = std::vector<float>(2UZ * 97UZ, 1.f)});
        source._sampleRate = 48000.f;
        expect(graph.connect(source, "out"s, sink, "in"s).has_value());
        gr::scheduler::Simple sched;
        expect(sched.exchange(std::move(graph)).has_value());
        expect(sched.runAndWait().has_value());
        const auto frame = sink.signalSink()->frame();
        expect(eq(frame.axes[1].origin, -0.001) && eq(frame.axes[1].step, 1.0 / 48000.0) && frame.axes[1].name == "lag" && frame.axes[1].unit == "s");
        expect(frame.axes[0].name == "pair" && eq(frame.axes[0].step, 1.0));
        expect(eq(sink.signalSink()->sampleRate(), 48000.f)) << "the lag step of a TensorRowsChart with lag_columns";
    };

#if defined(OD_TRIGGER_BLOCKS)
    "GR4's float level and Schmitt triggers, coincidence and EventToTag are available to dashboards under GR4's names"_test = [] {
        gr::BlockRegistry registry;
        registerDashboardBlocks(registry);
        for (const std::string_view key : {"gr::blocks::trigger::LevelTrigger<float32, gr::blocks::trigger::ValueCondition::level>", "gr::blocks::trigger::SchmittTrigger<float32, gr::trigger::InterpolationMethod::LINEAR_INTERPOLATION>", "gr::blocks::trigger::Coincidence", "gr::blocks::trigger::EventToTag<float32>"}) {
            expect(registry.contains(key)) << key;
        }
    };
#endif

    "RDSView follows station tags"_test = [] {
        using gr::digital::RDSDecoder;
        const auto station = [](std::uint16_t pi, std::string name, std::string text, std::uint32_t blocks, std::string title = {}) {
            return gr::property_map{
                {RDSDecoder::kProgrammeIdentificationKey, pi},
                {RDSDecoder::kProgrammeServiceNameKey, name},
                {RDSDecoder::kRadioTextKey, text},
                {RDSDecoder::kItemTitleKey, title},
                {RDSDecoder::kBlockCountsKey, gr::Tensor<std::uint32_t>(gr::data_from, {blocks, 0U, 0U})},
            };
        };
        gr::testing::GraphFixture<> graph;
        auto&                       source = graph.emplace<gr::testing::TagSource<std::uint8_t>>({{"n_samples_max", gr::Size_t{100U}}, {"mark_tag", false}});
        source._tags.push_back({10UZ, station(1U, "Radio A", "News", 10U)});
        source._tags.push_back({20UZ, gr::property_map{{"other_key", 1.f}}});
        source._tags.push_back({30UZ, station(2U, "Radio B", "First song", 20U)});
        source._tags.push_back({40UZ, station(2U, "Radio B", "Second song", 30U, "Second song")});
        auto& sink = graph.emplace<TagSink<std::uint8_t>>({{"tag_keys", gr::pmt::Value{std::vector{std::string(RDSDecoder::kProgrammeIdentificationKey)}}}});
        expect(graph.connect<"out", "in">(source, sink).has_value());
        expect(graph.run().has_value());
        expect(eq(sink.signalSink()->events().size(), 3UZ));

        charts::RDSView view;
        view.init(view.progress);
        view.data_sinks.value = {std::string(sink.signalSink()->name())};
        expect(eq(view.readEvents(), 100UZ));
        auto& reception = view._reception;
        expect(eq(reception.station.programmeServiceName, std::string("Radio B")));
        expect(eq(reception.station.radioText, std::string("Second song")));
        expect(eq(reception.blockCounts[RDSDecoder::kErrorFreeBlocks], 10U)) << "only blocks received on Radio B";

        const double start = reception.nowPlayingUtcSeconds;
        reception.addStation(start + 1.0, station(2U, "Radio B", "Third song", 40U, "Second song"));
        expect(eq(reception.nowPlayingUtcSeconds, start));
        expect(fatal(eq(reception.earlier.size(), 2UZ)));
        expect(eq(reception.earlier.back().title, std::string("First song")));
        reception.addStation(start + 2.0, station(2U, "Radio B", "Third song", 50U, "Third song"));
        expect(eq(reception.nowPlayingUtcSeconds, start + 2.0));
        expect(fatal(eq(reception.earlier.size(), 3UZ)));
        expect(eq(reception.earlier.back().title, std::string("Second song")));
    };

    "TextChart shrinks text that overflows its pane by the overflow, its square root when wrapped, at least 5 % a frame, down to the least size"_test = [] {
        struct Row {
            ImVec2 drawn;
            ImVec2 pane;
            bool   wraps;
            float  expected;
        };
        constexpr float  kSize    = 20.f;
        constexpr float  kMinSize = 10.f * 96.f / 72.f;
        const std::array kRows{Row{{100.f, 50.f}, {200.f, 100.f}, true, kSize}, Row{{400.f, 50.f}, {200.f, 100.f}, true, kSize}, // fits; a wrapped line's width never overflows
            Row{{100.f, 200.f}, {100.f, 100.f}, true, kSize / std::numbers::sqrt2_v<float>}, Row{{300.f, 50.f}, {200.f, 100.f}, false, kSize * 2.f / 3.f}, Row{{100.f, 101.f}, {100.f, 100.f}, true, kSize * .95f}, Row{{100.f, 1000.f}, {100.f, 100.f}, true, kMinSize}};
        for (const Row& row : kRows) {
            expect(approx(charts::TextChart::fittedTextSize(kSize, row.drawn, row.pane, row.wraps, kMinSize), row.expected, 1e-4f)) << row.drawn.x << row.drawn.y << row.wraps;
        }
        expect(eq(charts::TextChart::fittedTextSize(kMinSize, {100.f, 1000.f}, {100.f, 100.f}, true, kMinSize), kMinSize)) << "at the least size it stays";
    };

    "TextChart shows the entry under its key in the user_data of the newest event holding it, a number formatted"_test = [] {
        const auto                  userData = [](std::string_view key, gr::pmt::Value value) { return gr::property_map{{std::string{gr::tag::kUserData.shortKey()}, gr::property_map{{std::string{key}, std::move(value)}}}}; };
        const std::vector<DatedMap> events{{1.0, userData("text", std::string("first"))}, {2.0, userData("text", std::string("second"))}, {3.0, userData("other", 1.f)}, {4.0, userData("lane", std::uint32_t{1U})}, {5.0, {{"text", std::string("outside user_data")}}}};
        const auto                  shown = [&events](std::string_view key) {
            const DatedMap* holder = charts::TextChart::holderOf(events, key);
            return holder == nullptr ? std::optional<std::string>{} : charts::TextChart::textOf(*holder, key);
        };
        expect(eq(shown("text").value_or(""), std::string("second"))) << "the newest holding the key in its user_data, not the newest";
        expect(eq(shown("lane").value_or(""), std::string("1")));
        expect(!shown("missing").has_value()) << "the static text stays";
        expect(charts::TextChart::holderOf({}, "text") == nullptr);
    };

    "a PropertyMapSource publishes its values when set, as an event a TextChart reads from an ImPlotSink"_test = [] {
        gr::Graph graph;
        auto&     source = graph.emplaceBlock<gr::basic::PropertyMapSource>({{"values", gr::property_map{{std::string{gr::tag::kUserData.shortKey()}, gr::property_map{{"text", std::string("a caption")}}}}}});
        auto&     sink   = graph.emplaceBlock<ImPlotSink<gr::property_map>>({{"signal_name", std::string("caption")}});
        expect(fatal(graph.connect<"out", "in">(source, sink).has_value()));
        gr::scheduler::Simple<> scheduler;
        test::runUntil(scheduler, std::move(graph), [&sink] {
            const auto guard = sink.signalSink()->dataGuard();
            return !sink.signalSink()->events().empty();
        });
        const auto guard = sink.signalSink()->dataGuard();
        expect(eq(sink.signalSink()->events().size(), 1UZ)) << "published within 10 s";
        const DatedMap* holder = charts::TextChart::holderOf(sink.signalSink()->events(), "text");
        expect(fatal(holder != nullptr));
        expect(eq(charts::TextChart::textOf(*holder, "text").value_or(""), std::string("a caption")));
    };

    "a FormatText block writes a log record's caption into its user_data, keeping its other entries, as a TextChart shows it"_test = [] {
        gr::Graph              graph;
        const gr::property_map record{{"log_level", std::string("error")}, {"log_message", std::string("pump stopped")}, {"log_location_line", std::uint32_t{7U}}};
        auto&                  source    = graph.emplaceBlock<gr::basic::PropertyMapSource>({{"values", gr::property_map{{std::string{gr::tag::kUserData.shortKey()}, record}}}});
        auto&                  formatter = graph.emplaceBlock<gr::basic::FormatText>({{"format", std::string("**{log_level}** {log_message} (line {log_location_line})")}});
        auto&                  sink      = graph.emplaceBlock<ImPlotSink<gr::property_map>>({{"signal_name", std::string("caption")}});
        expect(fatal(graph.connect<"out", "in">(source, formatter).has_value()));
        expect(fatal(graph.connect<"out", "in">(formatter, sink).has_value()));
        gr::scheduler::Simple<> scheduler;
        test::runUntil(scheduler, std::move(graph), [&sink] {
            const auto guard = sink.signalSink()->dataGuard();
            return !sink.signalSink()->events().empty();
        });
        const auto      guard  = sink.signalSink()->dataGuard();
        const DatedMap* holder = charts::TextChart::holderOf(sink.signalSink()->events(), "text");
        expect(fatal(holder != nullptr)) << "formatted within 10 s";
        expect(eq(charts::TextChart::textOf(*holder, "text").value_or(""), std::string("**error** pump stopped (line 7)")));
        expect(eq(charts::TextChart::textOf(*holder, "log_message").value_or(""), std::string("pump stopped"))) << "the record's entries stay";
    };

    "TunerView tuning"_test = [] {
        charts::TunerView view(gr::property_map{{"tuner", std::string("RTLSDR:frequency")}, {"station_targets", std::string("RDSPanel:station_frequency")}, {"station_frequency", 89.3e6}, {"channel_frequency", -250e3}});
        view.init(view.progress);
        gr::MsgPortIn in;
        expect(fatal(view.msgOut.connect(in).has_value()));
        const auto valueOf = [](const gr::Message& message, std::string_view key) {
            const auto data = gr::message::data(message);
            expect(fatal(data.has_value()));
            return gr::property_map(*data).value_or<double>(key, 0.0);
        };

        view.tune(view.snapped(89.53e6));
        std::ignore = view.settings().applyStagedParameters();
        view.sendFrequencies();
        {
            auto messages = in.streamReader().get();
            expect(fatal(eq(messages.size(), 2UZ)));
            expect(eq(gr::message::serviceName(messages[0UZ]), std::string_view("RTLSDR")));
            expect(eq(valueOf(messages[0UZ], "frequency"), 89.75e6)) << "the station on the 100 kHz step, the centre 250 kHz above it";
            expect(eq(gr::message::serviceName(messages[1UZ]), std::string_view("RDSPanel")));
            expect(eq(valueOf(messages[1UZ], "station_frequency"), 89.5e6));
            expect(messages.consume(messages.size()));
        }

        std::ignore = view.settings().setStaged({{"channel_frequency", -200e3}});
        std::ignore = view.settings().applyStagedParameters();
        view.sendFrequencies();
        auto messages = in.streamReader().get();
        expect(fatal(eq(messages.size(), 1UZ))) << "the centre stays";
        expect(eq(gr::message::serviceName(messages[0UZ]), std::string_view("RDSPanel")));
        expect(eq(valueOf(messages[0UZ], "station_frequency"), 89.55e6));
        expect(messages.consume(messages.size()));
        view.tune(std::numeric_limits<double>::quiet_NaN());
        std::ignore = view.settings().setStaged({{"station_frequency", std::numeric_limits<double>::quiet_NaN()}});
        std::ignore = view.settings().applyStagedParameters();
        expect(eq(view.station_frequency.value, 89.55e6)) << "NaN is ignored";
        std::ignore = view.settings().setStaged({{"band_max", 87e6}});
        std::ignore = view.settings().applyStagedParameters();
        expect(eq(view.band_max.value, 108e6)) << "an empty band is ignored";
        std::ignore = view.settings().setStaged({{"band_min", 90e6}, {"station_frequency", 89.3e6}});
        std::ignore = view.settings().applyStagedParameters();
        expect(eq(view.station_frequency.value, 90e6)) << "the station stays in the band";
    };

    "TunerView honours an explicit station"_test = [] {
        charts::TunerView view(gr::property_map{{"tuner", std::string("RTLSDR:frequency")}, {"station_frequency", 89.3e6}, {"channel_frequency", -250e3}});
        view.init(view.progress);
        gr::MsgPortIn in;
        expect(fatal(view.msgOut.connect(in).has_value()));
        std::ignore = view.settings().setStaged({{"station_frequency", 89.3e6}, {"channel_frequency", -200e3}});
        std::ignore = view.settings().applyStagedParameters();
        expect(eq(view.station_frequency.value, 89.3e6));
        view.sendFrequencies();
        auto messages = in.streamReader().get();
        expect(fatal(eq(messages.size(), 1UZ)));
        expect(eq(gr::message::serviceName(messages[0UZ]), std::string_view("RTLSDR")));
        const auto data = gr::message::data(messages[0UZ]);
        expect(fatal(data.has_value()));
        expect(eq(gr::property_map(*data).value_or<double>("frequency", 0.0), 89.5e6));
        expect(messages.consume(messages.size()));
    };

    "TunerView ignores cancelled touches"_test = [] {
        using Clock   = ManualClock<0>;
        using Handler = TouchHandler<Clock>;
        ImGui::CreateContext();
        gr::on_scope_exit close = [] { ImGui::DestroyContext(); };
        auto&             io    = ImGui::GetIO();
        io.IniFilename          = nullptr;
        io.DisplaySize          = {600.f, 320.f};
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

        charts::TunerView tuner(gr::property_map{{"station_frequency", 87.5e6}});
        tuner.init(tuner.progress);
        ImVec2     arrow, dial;
        bool       bandOpened = false;
        const auto draw       = [&] {
            Handler::updateGestures();
            ImGui::NewFrame();
            Handler::endFrame();
            ImGui::SetNextWindowPos({0.f, 0.f});
            ImGui::SetNextWindowSize(io.DisplaySize);
            {
                imw::Window window("Radio", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
                const auto  centre = [] { return (ImGui::GetItemRectMin() + ImGui::GetItemRectMax()) * .5f; };
                tuner.stepButton(charts::TunerView::kStepUpIcon, 1.0);
                arrow = centre();
                tuner.drawDial();
                dial       = centre();
                bandOpened = bandOpened || ImGui::IsPopupOpen("##band");
            }
            ImGui::EndFrame();
        };
        const auto drain = [&] {
            while (!GImGui->InputEventsQueue.empty()) {
                const int pending = GImGui->InputEventsQueue.Size;
                draw();
                expect(fatal(GImGui->InputEventsQueue.Size < pending));
            }
        };
        const auto touch = [&](SDL_EventType type, ImVec2 point, SDL_FingerID finger = kFirstFinger) { Handler::onSdlEvent(fingerEvent(type, finger, point.x / io.DisplaySize.x, point.y / io.DisplaySize.y)); };
        draw();
        touch(SDL_EVENT_FINGER_DOWN, dial);
        touch(SDL_EVENT_FINGER_CANCELED, dial);
        drain();
        expect(eq(tuner.station_frequency.value, 87.5e6));
        touch(SDL_EVENT_FINGER_DOWN, dial);
        drain();
        expect(ImGui::GetActiveID() != 0U);
        touch(SDL_EVENT_FINGER_DOWN, arrow, kSecondFinger);
        drain();
        expect(eq(ImGui::GetActiveID(), 0U));
        touch(SDL_EVENT_FINGER_UP, arrow, kSecondFinger);
        touch(SDL_EVENT_FINGER_UP, dial);
        expect(eq(tuner.station_frequency.value, 87.5e6));

        touch(SDL_EVENT_FINGER_DOWN, arrow);
        drain();
        expect(ImGui::GetActiveID() != 0U);
        expect(eq(tuner.station_frequency.value, 87.5e6));
        touch(SDL_EVENT_FINGER_CANCELED, arrow);
        touch(SDL_EVENT_FINGER_DOWN, arrow);
        touch(SDL_EVENT_FINGER_UP, arrow);
        drain();
        expect(eq(tuner.station_frequency.value, 87.6e6));

        touch(SDL_EVENT_FINGER_DOWN, dial);
        touch(SDL_EVENT_FINGER_UP, dial);
        drain();
        expect(tuner.station_frequency.value > 87.6e6);

        const ImVec2 otherFrequency{dial.x + 50.f, dial.y};
        const double beforeDrag = tuner.station_frequency.value;
        touch(SDL_EVENT_FINGER_DOWN, dial);
        touch(SDL_EVENT_FINGER_MOTION, otherFrequency);
        Clock::advance(LookAndFeel::kLongPressDuration);
        touch(SDL_EVENT_FINGER_UP, otherFrequency);
        drain();
        expect(Handler::dragReleased);
        const double tuned = tuner.station_frequency.value;
        expect(tuned > beforeDrag);
        touch(SDL_EVENT_FINGER_DOWN, arrow);
        Clock::advance(LookAndFeel::kLongPressDuration);
        touch(SDL_EVENT_FINGER_UP, arrow);
        drain();
        expect(!Handler::dragReleased);
        expect(eq(tuner.station_frequency.value, tuned));
        expect(!bandOpened);
        touch(SDL_EVENT_FINGER_DOWN, dial);
        Clock::advance(LookAndFeel::kLongPressDuration);
        touch(SDL_EVENT_FINGER_UP, dial);
        drain();
        expect(bandOpened);
        expect(eq(tuner.station_frequency.value, tuned));
    };

    "TunerView ticks and digits"_test = [] {
        const float width                  = 10.f * LookAndFeel::instance().chartStyle.tunerLabelSpacing;
        const auto [fmStep, fmDivisions]   = charts::TunerView::tickSpacing(20.5e6, width);
        const auto [hamStep, hamDivisions] = charts::TunerView::tickSpacing(1.5e6, width);
        expect(eq(fmStep, 5e6) && eq(fmDivisions, 5));
        expect(eq(hamStep, 2e5) && eq(hamDivisions, 4));
        charts::TunerView view(gr::property_map{{"tuning_step", 12'500.0}});
        view.init(view.progress);
        expect(eq(view.readoutDigits(), 4));
        std::ignore = view.settings().setStaged({{"band_min", 87.525e6}, {"tuning_step", 100e3}, {"station_frequency", 89.3e6}});
        std::ignore = view.settings().applyStagedParameters();
        expect(eq(view.snapped(89.3e6), 89.325e6));
        expect(eq(view.readoutDigits(), 3));
    };

    return 0;
}
