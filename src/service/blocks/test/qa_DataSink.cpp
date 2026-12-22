#include <boost/ut.hpp>

#include <gnuradio-4.0/Graph.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/basic/StreamToDataSet.hpp>
#include <gnuradio-4.0/meta/UnitTestHelper.hpp>
#include <gnuradio-4.0/meta/reflection.hpp>
#include <gnuradio-4.0/test/GraphFixture.hpp>
#include <gnuradio-4.0/testing/TagMonitors.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <future>
#include <limits>
#include <numeric>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "blocks/DataSink.hpp"

namespace {

using namespace boost::ut;
using namespace opendigitizer;
using namespace std::chrono_literals;
using gr::test::eq_collections;
using opendigitizer::detail::endReason;
using Sample  = gr::UncertainValue<float>;
using Fixture = gr::testing::GraphFixture<gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::multiThreaded>>;
using Source  = gr::testing::TagSource<float, gr::testing::ProcessFunction::USE_PROCESS_BULK>;

constexpr float kInputSampleRate = 1000.f;

/// source of 0, 1, 2, … at kInputSampleRate -> DataSink<float> `test_sink` of `test signal`, which follows the sample rate tags
struct SinkGraph {
    Fixture          fixture;
    Source&          source;
    DataSink<float>& sink;

    explicit SinkGraph(gr::Size_t nSamples = 1U, std::vector<gr::testing::OwningTag> tags = {})
        : source(fixture.emplace<Source>({{"n_samples_max", nSamples}, {"sample_rate", kInputSampleRate}, {"signal_name", "test signal"}, {"signal_unit", "test unit"}, {"mark_tag", false}})), //
          sink(fixture.emplace<DataSink<float>>({{"name", "test_sink"}, {"signal_name", "test signal"}})) {
        source._tags = std::move(tags);
        expect(fixture.connect<"out", "in">(source, sink).has_value()) << fatal;
    }

    void run() { expect(fixture.run().has_value()) << fatal; }
};

template<typename T>
std::vector<T> drain(Poller<T>& poller, std::vector<gr::property_map>* tags = nullptr) {
    std::vector<T> received;
    while (poller.process([&received, tags](std::span<const T> data, std::span<const gr::Tag> newTags) {
        if (tags != nullptr) {
            for (const gr::Tag& tag : newTags) {
                tags->emplace_back(tag.map);
            }
        }
        received.insert(received.end(), data.begin(), data.end());
    })) {
    }
    return received;
}

bool spinUntil(std::chrono::milliseconds timeout, auto condition) {
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < timeout) {
        if (condition()) {
            return true;
        }
    }
    return false;
}

/// with Backpressure, the reader starts once the poller is full, or `nKeptFree` slots short of full
template<typename T>
std::vector<T> runAndReceive(Fixture& fixture, Poller<T>& poller, OverflowPolicy overflowPolicy, std::size_t nKeptFree = 0UZ) {
    if (overflowPolicy == OverflowPolicy::Drop) {
        expect(fixture.run().has_value()) << fatal;
        return drain(poller);
    }
    std::vector<T> received;
    auto           reader = std::async(std::launch::async, [&poller, &received, nKeptFree] {
        expect(spinUntil(30s, [&poller, nKeptFree] { return poller.reader.available() + nKeptFree >= poller.buffer.size(); })) << "the sink waits for the reader";
        expect(spinUntil(30s, [&poller, &received] {
            const bool seenFinished = poller.finished.load();
            std::ranges::move(drain(poller), std::back_inserter(received));
            return seenFinished;
        })) << "the reader sees the end of the stream";
    });
    expect(fixture.run().has_value()) << fatal;
    reader.get();
    return received;
}

gr::testing::OwningTag event(std::size_t index, std::string_view triggerName) { return {index, {{gr::tag::kTriggerName, std::string(triggerName)}, {gr::tag::kTriggerTime, static_cast<std::uint64_t>(index)}}}; }

/// START starts a capture, STOP stops it, other events are ignored
gr::trigger::MatchResult startStop(std::string_view, const gr::Tag& tag, gr::property_map&) {
    const auto triggerName = tag.map.value_or<std::string_view>(std::string_view(gr::tag::kTriggerName), std::string_view{});
    if (triggerName == "START") {
        return gr::trigger::MatchResult::Matching;
    }
    if (triggerName == "STOP") {
        return gr::trigger::MatchResult::NotMatching;
    }
    return gr::trigger::MatchResult::Ignore;
}

std::vector<float> valuesOf(const std::ranges::range auto& samples) {
    return samples | std::views::transform([](const auto& sample) { return gr::value(sample); }) | std::ranges::to<std::vector<float>>();
}

std::vector<float> iotaValues(std::size_t n, float first) {
    std::vector<float> values(n);
    std::iota(values.begin(), values.end(), first);
    return values;
}

/// mean and spread of first, first + 1, …, first + n - 1
Sample aggregateOfIota(double first, std::size_t n) { return {static_cast<float>(first + static_cast<double>(n - 1UZ) / 2.), static_cast<float>(std::sqrt((static_cast<double>(n * n) - 1.) / 12.))}; }

void expectSample(const Sample& actual, const Sample& expected, std::source_location location = std::source_location::current()) {
    expect(approx(actual.value, expected.value, 1e-3f * std::max(1.f, std::abs(expected.value)))) << std::format("value at line {}", location.line());
    expect(approx(actual.uncertainty, expected.uncertainty, 1e-3f * std::max(1.f, expected.uncertainty))) << std::format("error at line {}", location.line());
}

template<typename T>
DataSink<T>* findSink(DataSinkRegistry& registry, std::string_view signalName) {
    float sampleRate = 0.f;
    return registry.find<DataSink<T>>(DataSinkQuery::signalName(signalName), sampleRate);
}

} // namespace

const boost::ut::suite<"DataSink sample rates"> sampleRateTests = [] {
    "decimated sample rates below the input sample rate"_test = [] {
        expect(decimatedSampleRatesBelow(1e6f) == std::vector{10'000.f, 1'000.f, 100.f, 10.f, 1.f});
        expect(decimatedSampleRatesBelow(4096.f) == std::vector{1'000.f, 100.f, 10.f, 1.f});
        expect(decimatedSampleRatesBelow(1000.f) == std::vector{100.f, 10.f, 1.f});
        expect(decimatedSampleRatesBelow(1.f).empty());
    };

    "signal names with a sample rate"_test = [] {
        expect(eq(signalNameAtSampleRate("ch1", 1000.f), std::string("ch1@1kHz")));
        expect(eq(signalNameAtSampleRate("ch1", 0.f), std::string("ch1")));
        expect(splitSignalName("ch1@10Hz") == std::pair{std::string_view("ch1"), 10.f});
        expect(splitSignalName("ch1") == std::pair{std::string_view("ch1"), 0.f});
        expect(splitSignalName("ch1@unknown") == std::pair{std::string_view("ch1@unknown"), 0.f});
    };

    "a decimation stage averages each interval and keeps its tags"_test = [] {
        opendigitizer::detail::DecimationStage<Sample> stage(100.f, 10.);
        std::vector<Sample>                            input(100UZ);
        for (std::size_t i = 0UZ; i < input.size(); i++) {
            input[i] = Sample{static_cast<float>(i), 0.f};
        }
        const gr::property_map first{{"id", 1}};
        const gr::property_map second{{"id", 2}};
        const gr::property_map third{{"id", 3}};
        const std::vector      tags{gr::Tag{0UZ, first}, gr::Tag{15UZ, second}, gr::Tag{15UZ, third}};

        stage.process(input, tags);

        expect(eq(stage.outSamples.size(), 10UZ)) << fatal;
        for (std::size_t k = 0UZ; k < stage.outSamples.size(); k++) {
            expectSample(stage.outSamples[k], aggregateOfIota(static_cast<double>(10UZ * k), 10UZ));
        }
        expect(eq(stage.outTags.size(), 3UZ)) << fatal;
        expect(eq(stage.outTags[0UZ].first, 0UZ));
        expect(eq(stage.outTags[1UZ].first, 1UZ)) << "two tags of one interval stay separate";
        expect(eq(stage.outTags[2UZ].first, 1UZ));
        expect(eq(stage.outTags[1UZ].second.value_or<int>("id", 0), 2)) << "in order";
        expect(eq(stage.outTags[2UZ].second.value_or<int>("id", 0), 3));
    };

    "a decimation stage with a fractional ratio does not drift"_test = [] {
        opendigitizer::detail::DecimationStage<Sample> stage(1000.f, 4096. / 1000.);
        const std::vector<Sample>                      input(4096UZ, Sample{1.f, 0.f});
        std::size_t                                    nOutput = 0UZ;
        for (const auto chunk : {std::span(input).first(3000UZ), std::span(input).subspan(3000UZ)}) { // two chunks give the same result as one
            stage.process(chunk, {});
            nOutput += stage.outSamples.size();
        }
        expect(eq(nOutput, 1000UZ)) << "4096 input samples are 1000 output samples, without drift";
        expect(eq(stage.nIntervalSamples, 0UZ)) << "the last interval ends with the input";
    };

    "decimating in steps equals decimating at once"_test = [] {
        std::vector<Sample> input(1000UZ);
        for (std::size_t i = 0UZ; i < input.size(); i++) {
            input[i] = Sample{static_cast<float>((i * i) % 97UZ), 0.5f};
        }
        opendigitizer::detail::DecimationStage<Sample> to100(100.f, 10.);
        opendigitizer::detail::DecimationStage<Sample> to10(10.f, 10.);
        opendigitizer::detail::DecimationStage<Sample> direct(10.f, 100.);
        to100.process(input, {});
        to10.process(to100.outSamples, {});
        direct.process(input, {});

        expect(eq(to10.outSamples.size(), direct.outSamples.size())) << fatal;
        for (std::size_t k = 0UZ; k < direct.outSamples.size(); k++) {
            expectSample(to10.outSamples[k], direct.outSamples[k]);
        }
    };

    "input samples that fit into the free space of a decimated poller"_test = [] {
        constexpr std::size_t kUnfinishedIntervals = kDecimatedSampleRates.size() + 1UZ; // at most one per stage
        expect(eq(DataSink<float>::nInputSamplesFor(100UZ, 1.), 100UZ)) << "the input sample rate";
        expect(eq(DataSink<float>::nInputSamplesFor(kUnfinishedIntervals, 10.), 0UZ)) << "the space is kept for unfinished intervals";
        expect(eq(DataSink<float>::nInputSamplesFor(kUnfinishedIntervals + 10UZ, 10.), 100UZ));
        expect(eq(DataSink<float>::nInputSamplesFor(kUnfinishedIntervals + 1UZ, 1e30), std::numeric_limits<std::size_t>::max())) << "saturates";
    };
};

const boost::ut::suite<"DataSink pollers"> pollerTests = [] {
    "streaming at the input sample rate and decimated sample rates"_test = [] {
        SinkGraph graph(gr::Size_t{10'000});
        auto      atInput = graph.sink.getPoller();
        auto      at100Hz = graph.sink.getPoller({.sampleRate = 100.f});
        auto      at10Hz  = globalDataSinkRegistry().getPoller<float>(DataSinkQuery::signalName("test signal@10Hz"));
        expect(atInput != nullptr && at100Hz != nullptr && at10Hz != nullptr) << fatal;
        expect(graph.sink.getPoller({.sampleRate = 123.f}) == nullptr) << "not a decimated sample rate";
        expect(globalDataSinkRegistry().getPoller<float>(DataSinkQuery::signalName("test signal@123Hz")) == nullptr) << "not a decimated sample rate";
        expect(globalDataSinkRegistry().getPoller<float>(DataSinkQuery::signalName("other signal@10Hz")) == nullptr) << "no sink of this signal";
        expect(globalDataSinkRegistry().getPoller<double>(DataSinkQuery::sinkName("test_sink")) == nullptr) << "a sink is only found as the type it was registered as";

        graph.run();
        expect(globalDataSinkRegistry().getPoller<float>(DataSinkQuery::sinkName("test_sink")) == nullptr) << "a stopped sink is unregistered";

        const std::vector<Sample> input = drain(*atInput);
        expect(eq(input.size(), 10'000UZ)) << fatal;
        for (std::size_t i = 0UZ; i < input.size(); i++) {
            expectSample(input[i], Sample{static_cast<float>(i), 0.f});
        }

        std::vector<gr::property_map> tags;
        const std::vector<Sample>     samples100Hz = drain(*at100Hz, &tags);
        expect(eq(samples100Hz.size(), 1'000UZ)) << fatal;
        for (std::size_t k = 0UZ; k < samples100Hz.size(); k++) {
            expectSample(samples100Hz[k], aggregateOfIota(static_cast<double>(10UZ * k), 10UZ));
        }
        expect(eq(tags.size(), 2UZ)) << "the metadata of the sink and the tag of the source" << fatal;
        for (const gr::property_map& tagMap : tags) {
            expect(eq(tagMap.value_or<float>(std::string_view(gr::tag::kSampleRate), 0.f), 100.f)) << "the decimated sample rate";
            expect(eq(tagMap.value_or<std::string_view>(std::string_view(gr::tag::kSignalName), std::string_view{}), std::string_view("test signal@100Hz")));
        }

        const std::vector<Sample> samples10Hz = drain(*at10Hz);
        expect(eq(samples10Hz.size(), 100UZ)) << fatal;
        for (std::size_t k = 0UZ; k < samples10Hz.size(); k++) {
            expectSample(samples10Hz[k], aggregateOfIota(static_cast<double>(100UZ * k), 100UZ));
        }
    };

    "streaming: a full poller drops samples or makes the sink wait"_test = [](OverflowPolicy overflowPolicy) {
        constexpr std::size_t kOverflowSamples = 1000UZ;
        const bool            isBackpressure   = overflowPolicy == OverflowPolicy::Backpressure;
        for (const float sampleRate : {0.f, 100.f}) {
            const float decimationRatio = sampleRate == 0.f ? 1.f : kInputSampleRate / sampleRate;
            SinkGraph   graph;
            const auto  poller = graph.sink.getPoller({.overflowPolicy = overflowPolicy, .sampleRate = sampleRate});
            expect(poller != nullptr) << fatal;
            const std::size_t capacity = poller->buffer.size();
            const std::size_t nSamples = capacity + kOverflowSamples; // at `sampleRate`
            expect(graph.source.settings().setStaged({{"n_samples_max", static_cast<gr::Size_t>(static_cast<float>(nSamples) * decimationRatio)}}).empty()) << fatal;
            const std::size_t nKeptFree = sampleRate == 0.f ? 0UZ : kDecimatedSampleRates.size() + 1UZ; // one unfinished interval per stage

            const std::vector<Sample> received = runAndReceive(graph.fixture, *poller, overflowPolicy, nKeptFree);

            const std::string context = std::format("at {} Hz", sampleRate);
            expect(eq(poller->droppedSampleCount.load(), isBackpressure ? 0UZ : nSamples - capacity)) << context;
            expect(eq(received.size(), isBackpressure ? nSamples : capacity)) << context << fatal;
            const auto meanOfInterval = [decimationRatio](std::size_t k) { return decimationRatio * static_cast<float>(k) + (decimationRatio - 1.f) / 2.f; };
            expect(eq_collections(valuesOf(received), std::views::iota(0UZ, received.size()) | std::views::transform(meanOfInterval) | std::ranges::to<std::vector<float>>())) << context;
        }
    } | std::vector{OverflowPolicy::Drop, OverflowPolicy::Backpressure};

    "streaming: more tags than the tag buffer holds"_test = [] {
        constexpr std::size_t               kTags       = 3000UZ;
        constexpr std::size_t               kTagSpacing = 2UZ;
        constexpr gr::Size_t                kSamples    = static_cast<gr::Size_t>(kTagSpacing * (kTags + 1UZ));
        std::vector<gr::testing::OwningTag> tags;
        for (std::size_t i = 1UZ; i <= kTags; i++) {
            tags.push_back({kTagSpacing * i, {{"index", static_cast<std::uint64_t>(i)}}});
        }
        SinkGraph   graph(kSamples, std::move(tags));
        const auto  poller    = graph.sink.getPoller();
        std::size_t nReceived = 0UZ;
        std::size_t nTags     = 0UZ;
        const auto  receive   = [&nReceived, &nTags](std::span<const Sample> data, std::span<const gr::Tag> newTags) {
            expect(eq_collections(valuesOf(data), iotaValues(data.size(), static_cast<float>(nReceived))));
            for (const gr::Tag& newTag : newTags) {
                if (newTag.map.contains("index")) {
                    nTags++;
                    expect(eq(nReceived + newTag.index, kTagSpacing * nTags));
                    expect(eq(newTag.map.value_or<std::uint64_t>("index", 0U), static_cast<std::uint64_t>(nTags)));
                }
            }
            nReceived += data.size();
        };

        auto reader = std::async(std::launch::async, [&poller, &receive] {
            expect(spinUntil(30s, [&poller] { return poller->tagReader.available() == poller->tagBuffer.size(); })) << "the tag buffer fills";
            expect(spinUntil(30s, [&poller, &receive] {
                const bool seenFinished = poller->finished.load();
                while (poller->process(receive)) {
                }
                return seenFinished;
            }));
        });
        graph.run();
        reader.get();

        expect(eq(nReceived, static_cast<std::size_t>(kSamples)));
        expect(eq(nTags, kTags));
        expect(eq(poller->droppedSampleCount.load(), 0UZ));
        expect(eq(poller->droppedTagCount.load(), 0UZ));
    };

    "streaming: more tags on one sample than the tag buffer holds"_test = [] {
        DataSink<float>    sink;
        gr::PortOut<float> source;
        expect(source.connect(sink.in).has_value()) << fatal;
        sink.init(sink.progress);
        expect(sink.changeStateTo(gr::lifecycle::State::RUNNING).has_value()) << fatal;

        const auto        poller = sink.getPoller();
        const std::size_t nTags  = poller->tagBuffer.size() + 100UZ;
        for (std::size_t i = 0UZ; i < nTags; i++) {
            source.publishTag(gr::property_map{{"index", static_cast<std::uint64_t>(i)}});
        }
        {
            auto output = source.streamWriter().reserve(1UZ);
            output[0UZ] = 42.f;
            output.publish(1UZ);
        }

        expect(sink.work(1UZ).status == gr::work::Status::OK) << "waiting would free no tag slot";
        expect(eq(poller->reader.available(), 1UZ));
        expect(eq(poller->tagReader.available(), poller->tagBuffer.size()));
        expect(eq(poller->droppedTagCount.load(), nTags + 1UZ - poller->tagBuffer.size())) << "the metadata tag and the first tags fill the buffer";
        expect(sink.changeStateTo(gr::lifecycle::State::REQUESTED_STOP).has_value());
    };

    "a released poller does not make the sink wait"_test = [] {
        const auto nSamples = static_cast<gr::Size_t>(2UZ * opendigitizer::detail::data_sink_buffer_size);
        SinkGraph  graph(nSamples);
        std::ignore = graph.sink.getPoller({.overflowPolicy = OverflowPolicy::Backpressure});

        graph.run();

        expect(eq(graph.source._nSamplesProduced, nSamples));
    };

    "trigger at a decimated sample rate"_test = [] {
        SinkGraph graph(gr::Size_t{10'000}, {event(5005UZ, "START")}); // input sample 5005 is in 100 Hz sample 500
        auto      poller = graph.sink.getPoller(CaptureMode::Trigger, startStop, {.sampleRate = 100.f, .preSamples = 2UZ, .postSamples = 3UZ});
        expect(poller != nullptr) << fatal;

        graph.run();

        const std::vector<gr::DataSet<Sample>> datasets = drain(*poller);
        expect(eq(datasets.size(), 1UZ)) << fatal;
        const gr::DataSet<Sample>& dataset = datasets[0UZ];
        expect(eq(dataset.signal_values.size(), 5UZ)) << fatal;
        for (std::size_t i = 0UZ; i < 5UZ; i++) {
            expectSample(dataset.signal_values[i], aggregateOfIota(static_cast<double>(10UZ * (498UZ + i)), 10UZ));
            expect(approx(dataset.axis_values[0UZ][i].value, (static_cast<float>(i) - 2.f) * 0.01f, 1e-6f)) << "seconds from the trigger";
        }
        expect(eq(dataset.timing_events[0UZ].size(), 1UZ)) << fatal;
        expect(eq(dataset.timing_events[0UZ][0UZ].first, 2Z));
    };

    "trigger: overlapping captures, each with the samples before and after its trigger"_test = [] {
        constexpr std::size_t               kPreSamples  = 5UZ;
        constexpr std::size_t               kPostSamples = 7UZ;
        const std::vector<std::size_t>      triggerIndices{1001, 1001, 1002, 1003, 1003, 1005, 1007, 10000, 10000, 20000};
        std::vector<gr::testing::OwningTag> tags;
        for (std::uint64_t triggerTime = 0U; const std::size_t index : triggerIndices) {
            tags.push_back({index, {{gr::tag::kTriggerName, "START"}, {gr::tag::kTriggerTime, triggerTime++}}}); // a tag equal to another at the same index is dropped as a duplicate
        }
        tags.push_back(event(21000UZ, "STOP"));
        tags.push_back(event(22000UZ, "OTHER"));
        SinkGraph  graph(gr::Size_t{30'000}, std::move(tags));
        const auto poller = graph.sink.getPoller(CaptureMode::Trigger, startStop, {.preSamples = kPreSamples, .postSamples = kPostSamples});
        expect(poller != nullptr) << fatal;

        graph.run();

        const std::vector<gr::DataSet<Sample>> datasets = drain(*poller);
        expect(eq(datasets.size(), triggerIndices.size())) << fatal;
        for (std::size_t i = 0UZ; i < datasets.size(); i++) {
            expect(eq_collections(valuesOf(datasets[i].signal_values), iotaValues(kPreSamples + kPostSamples, static_cast<float>(triggerIndices[i] - kPreSamples))));
            expect(eq(datasets[i].timing_events[0UZ].size(), 1UZ)) << fatal;
            expect(eq(datasets[i].timing_events[0UZ][0UZ].first, static_cast<std::ptrdiff_t>(kPreSamples)));
        }
    };

    "trigger: more open captures than the poller holds"_test = [] {
        constexpr std::size_t kOverflowTriggers = 3UZ;
        SinkGraph             graph;
        const auto            poller = graph.sink.getPoller(CaptureMode::Trigger, startStop, {.preSamples = 0UZ, .postSamples = 2UZ * opendigitizer::detail::data_sink_data_set_buffer_size}); // longer than the stream: every capture is still open at the end
        expect(poller != nullptr) << fatal;
        const std::size_t capacity  = poller->buffer.size();
        const std::size_t nTriggers = capacity + kOverflowTriggers;
        expect(graph.source.settings().setStaged({{"n_samples_max", static_cast<gr::Size_t>(nTriggers + 1UZ)}}).empty()) << fatal;
        for (std::size_t i = 1UZ; i <= nTriggers; i++) {
            graph.source._tags.push_back(event(i, "START"));
        }

        graph.run();

        expect(eq(poller->droppedSampleCount.load(), kOverflowTriggers)) << "the triggers after every slot is taken";
        const std::vector<gr::DataSet<Sample>> received = drain(*poller);
        expect(eq(received.size(), capacity)) << fatal;
        for (std::size_t i = 0UZ; i < received.size(); i++) {
            const std::size_t triggerIndex = i + 1UZ;
            expect(eq_collections(valuesOf(received[i].signal_values), iotaValues(nTriggers + 1UZ - triggerIndex, static_cast<float>(triggerIndex)))) << "a capture open at the end holds the samples up to the end of the stream";
            expect(eq(endReason(received[i]), std::string_view("stopped")));
        }
    };

    "trigger: the capture open when the graph stops keeps a free slot"_test = [] {
        constexpr std::size_t kTriggerSpacing = 4UZ;
        constexpr std::size_t kPostSamples    = 6UZ;
        SinkGraph             graph(gr::Size_t{0}); // 0: endless
        const auto            poller = graph.sink.getPoller(CaptureMode::Trigger, startStop, {.overflowPolicy = OverflowPolicy::Backpressure, .preSamples = 0UZ, .postSamples = kPostSamples});
        expect(poller != nullptr) << fatal;
        const std::size_t capacity = poller->buffer.size();
        for (std::size_t i = 0UZ; i < 2UZ * capacity; i++) {
            graph.source._tags.push_back(event(kTriggerSpacing * (i + 1UZ), "START"));
        }

        auto running = std::async(std::launch::async, [&graph] { return graph.fixture.run(); });
        expect(spinUntil(30s, [&poller, capacity] { return poller->reader.available() == capacity - 1UZ; })) << "the open capture keeps one slot";
        graph.fixture.scheduler().requestStop();
        expect(running.get().has_value());

        expect(poller->finished.load());
        expect(eq(poller->droppedSampleCount.load(), 0UZ));
        const std::vector<gr::DataSet<Sample>> received = drain(*poller);
        expect(eq(received.size(), capacity)) << fatal;
        for (std::size_t i = 0UZ; i + 1UZ < received.size(); i++) {
            expect(eq_collections(valuesOf(received[i].signal_values), iotaValues(kPostSamples, static_cast<float>(kTriggerSpacing * (i + 1UZ)))));
        }
        expect(eq_collections(valuesOf(received.back().signal_values), iotaValues(kTriggerSpacing, static_cast<float>(kTriggerSpacing * capacity)))) << "the capture open at the stop";
        expect(eq(endReason(received.back()), std::string_view("stopped")));
    };

    "trigger: the history shrinks when a poller with more pre-samples is released"_test = [] {
        SinkGraph graph(gr::Size_t{40}, {event(20UZ, "START")});
        std::ignore       = graph.sink.getPoller(CaptureMode::Trigger, startStop, {.preSamples = 8UZ, .postSamples = 1UZ});
        const auto poller = graph.sink.getPoller(CaptureMode::Trigger, startStop, {.preSamples = 3UZ, .postSamples = 2UZ});

        graph.run();

        const std::vector<gr::DataSet<Sample>> received = drain(*poller);
        expect(eq(received.size(), 1UZ)) << fatal;
        expect(eq_collections(valuesOf(received[0UZ].signal_values), iotaValues(5UZ, 17.f)));
    };

    "multiplexed: a window from start to stop, at most maximumWindowSize samples"_test = [] {
        SinkGraph  graph(gr::Size_t{1'000}, {event(100UZ, "START"), event(300UZ, "STOP"), event(400UZ, "START"), event(450UZ, "START"), event(900UZ, "STOP")});
        const auto poller = graph.sink.getPoller(CaptureMode::Multiplexed, startStop, {.maximumWindowSize = 250UZ});
        expect(poller != nullptr) << fatal;

        graph.run();

        const std::vector<gr::DataSet<Sample>> windows = drain(*poller);
        expect(eq(windows.size(), 3UZ)) << fatal;
        expect(eq_collections(valuesOf(windows[0UZ].signal_values), iotaValues(200UZ, 100.f)));
        expect(eq(endReason(windows[0UZ]), std::string_view("stop")));
        expect(eq(windows[0UZ].timing_events[0UZ].size(), 2UZ)) << "start and stop";
        expect(eq_collections(valuesOf(windows[1UZ].signal_values), iotaValues(50UZ, 400.f)));
        expect(eq(endReason(windows[1UZ]), std::string_view("restart"))) << "a repeated start ends the open window";
        expect(eq_collections(valuesOf(windows[2UZ].signal_values), iotaValues(250UZ, 450.f)));
        expect(eq(endReason(windows[2UZ]), std::string_view("maximum_window_size"))) << "the stop at 900 closes nothing";
    };

    "full cycle: stop, restart and timeout"_test = [] {
        SinkGraph graph(gr::Size_t{10'000}, {event(1000UZ, "START"), event(1500UZ, "OTHER"), event(2000UZ, "STOP"), event(3000UZ, "START"), event(3500UZ, "START"), event(6000UZ, "STOP")});
        auto      poller = graph.sink.getPoller(CaptureMode::FullCycle, startStop, {.maximumDuration = 2s});
        expect(poller != nullptr) << fatal;

        graph.run();

        const std::vector<gr::DataSet<Sample>> cycles = drain(*poller);
        expect(eq(cycles.size(), 3UZ)) << fatal;

        expect(eq(cycles[0UZ].signal_values.size(), 1000UZ));
        expect(eq(cycles[0UZ].signal_values.front().value, 1000.f));
        expect(eq(endReason(cycles[0UZ]), std::string_view("stop")));
        expect(eq(cycles[0UZ].timing_events[0UZ].size(), 3UZ)) << "start, the intermediate event and stop";
        expect(eq(cycles[0UZ].timing_events[0UZ][1UZ].first, 500Z));

        expect(eq(cycles[1UZ].signal_values.size(), 500UZ));
        expect(eq(cycles[1UZ].signal_values.front().value, 3000.f));
        expect(eq(endReason(cycles[1UZ]), std::string_view("restart"))) << "a repeated start ends the open cycle";

        expect(eq(cycles[2UZ].signal_values.size(), 2000UZ)) << "2 s at 1 kHz";
        expect(eq(cycles[2UZ].signal_values.front().value, 3500.f));
        expect(eq(endReason(cycles[2UZ]), std::string_view("timeout"))) << "the late stop at 6000 closes nothing";
    };

    "captures open at the end of the stream are published as stopped"_test = [] {
        SinkGraph  graph(gr::Size_t{20}, {event(4UZ, "START"), event(18UZ, "START")});
        const auto triggerPoller     = graph.sink.getPoller(CaptureMode::Trigger, startStop, {.preSamples = 0UZ, .postSamples = 6UZ});
        const auto multiplexedPoller = graph.sink.getPoller(CaptureMode::Multiplexed, startStop, {.maximumWindowSize = 0UZ});
        const auto fullCyclePoller   = graph.sink.getPoller(CaptureMode::FullCycle, startStop);

        graph.run();

        const std::vector<gr::DataSet<Sample>> captures = drain(*triggerPoller);
        expect(eq(captures.size(), 2UZ)) << fatal;
        expect(eq_collections(valuesOf(captures[0UZ].signal_values), iotaValues(6UZ, 4.f)));
        expect(endReason(captures[0UZ]).empty());
        expect(eq_collections(valuesOf(captures[1UZ].signal_values), iotaValues(2UZ, 18.f))) << "the stream ends 2 samples after the trigger";
        expect(eq(endReason(captures[1UZ]), std::string_view("stopped")));
        for (const auto& poller : {multiplexedPoller, fullCyclePoller}) {
            const std::vector<gr::DataSet<Sample>> windows = drain(*poller);
            expect(eq(windows.size(), 2UZ)) << fatal;
            expect(eq_collections(valuesOf(windows[0UZ].signal_values), iotaValues(14UZ, 4.f)));
            expect(eq(endReason(windows[0UZ]), std::string_view("restart")));
            expect(eq_collections(valuesOf(windows[1UZ].signal_values), iotaValues(2UZ, 18.f)));
            expect(eq(endReason(windows[1UZ]), std::string_view("stopped"))) << "the end of the stream closes the window";
        }
    };

    "a new sample rate ends the open captures"_test = [] {
        constexpr float              kNewSampleRate = kInputSampleRate / 2.f;
        const gr::testing::OwningTag newSampleRate{150UZ, {{gr::tag::kSampleRate, kNewSampleRate}}};
        SinkGraph                    graph(gr::Size_t{1'000}, {event(100UZ, "START"), newSampleRate, event(200UZ, "START"), event(220UZ, "STOP")});
        const PollerConfig           shortCycle{.maximumDuration = 60ms}; // 60 samples, then 30
        const auto                   triggerPoller     = graph.sink.getPoller(CaptureMode::Trigger, startStop, {.preSamples = 5UZ, .postSamples = 80UZ});
        const auto                   multiplexedPoller = graph.sink.getPoller(CaptureMode::Multiplexed, startStop, {.maximumWindowSize = 0UZ});
        const auto                   fullCyclePoller   = graph.sink.getPoller(CaptureMode::FullCycle, startStop, shortCycle);
        const auto                   decimatedPoller   = graph.sink.getPoller(CaptureMode::FullCycle, startStop, {.sampleRate = 100.f});

        graph.run();

        const auto expectCapture = [](const gr::DataSet<Sample>& capture, float sampleRate, const std::vector<float>& values, std::string_view reason) {
            expect(eq_collections(valuesOf(capture.signal_values), values));
            expect(eq(endReason(capture), reason));
            expect(eq(capture.meta_information[0UZ].value_or<float>(std::string_view(gr::tag::kSampleRate), 0.f), sampleRate));
            const float duration = capture.axis_values[0UZ].back().value - capture.axis_values[0UZ].front().value;
            expect(approx(duration, static_cast<float>(values.size() - 1UZ) / sampleRate, 1e-6f)) << "one sample rate on the whole time axis";
        };

        const std::vector<gr::DataSet<Sample>> captures = drain(*triggerPoller);
        expect(eq(captures.size(), 2UZ)) << fatal;
        expectCapture(captures[0UZ], kInputSampleRate, iotaValues(55UZ, 95.f), "sample_rate_changed");
        expectCapture(captures[1UZ], kNewSampleRate, iotaValues(85UZ, 195.f), "");
        for (const auto& poller : {multiplexedPoller, fullCyclePoller}) {
            const std::vector<gr::DataSet<Sample>> windows = drain(*poller);
            expect(eq(windows.size(), 2UZ)) << fatal;
            expectCapture(windows[0UZ], kInputSampleRate, iotaValues(50UZ, 100.f), "sample_rate_changed");
            expectCapture(windows[1UZ], kNewSampleRate, iotaValues(20UZ, 200.f), "stop");
        }
        const std::vector<gr::DataSet<Sample>> decimated = drain(*decimatedPoller);
        expect(eq(decimated.size(), 2UZ)) << fatal;
        expectCapture(decimated[0UZ], 100.f, {104.5f, 114.5f, 124.5f, 134.5f, 144.5f}, "sample_rate_changed");
        expectCapture(decimated[1UZ], 100.f, {202.f, 207.f, 212.f, 217.f}, "stop");
    };

    "post mortem: the history before each event"_test = [] {
        SinkGraph graph(gr::Size_t{1'000}, {event(100UZ, "START"), event(200UZ, "START")});
        auto      poller = graph.sink.getPoller(CaptureMode::PostMortem, startStop, {.preSamples = 5UZ});
        expect(poller != nullptr) << fatal;

        graph.run();

        const std::vector<gr::DataSet<Sample>> datasets = drain(*poller);
        expect(eq(datasets.size(), 2UZ)) << fatal;
        for (std::size_t i = 0UZ; i < datasets.size(); i++) {
            const gr::DataSet<Sample>& dataset    = datasets[i];
            const float                eventIndex = 100.f * static_cast<float>(i + 1UZ);
            expect(eq(dataset.signal_values.size(), 5UZ)) << fatal;
            expect(eq(dataset.signal_values.front().value, eventIndex - 5.f));
            expect(eq(dataset.signal_values.back().value, eventIndex - 1.f));
            expect(eq(dataset.timing_events[0UZ][0UZ].first, 5Z)) << "the event follows the history";
        }
    };

    "snapshot after a delay"_test = [] {
        SinkGraph graph(gr::Size_t{1'000}, {event(100UZ, "START")});
        auto      poller = graph.sink.getPoller(CaptureMode::Snapshot, startStop, {.delay = 10ms});
        expect(poller != nullptr) << fatal;

        graph.run();

        const std::vector<gr::DataSet<Sample>> datasets = drain(*poller);
        expect(eq(datasets.size(), 1UZ)) << fatal;
        expect(eq(datasets[0UZ].signal_values.size(), 1UZ)) << fatal;
        expect(eq(datasets[0UZ].signal_values[0UZ].value, 110.f)) << "10 ms at 1 kHz after the trigger";
        expect(approx(datasets[0UZ].axis_values[0UZ][0UZ].value, 0.01f, 1e-6f));
    };

    "snapshot: after the sample rate drops, a later trigger can be due first"_test = [] {
        constexpr float kSourceSampleRate = 10.f; // a delay of 1 s is 10 samples, and 5 samples after the sample rate is halved
        Fixture         fixture;
        auto&           source = fixture.emplace<Source>({{"n_samples_max", gr::Size_t{40}}, {"mark_tag", false}, {"sample_rate", kSourceSampleRate}});
        auto&           sink   = fixture.emplace<DataSink<float>>({{"name", "test_sink"}, {"signal_name", "test signal"}}); // without an explicit sample_rate, the sink follows the sample rate tags
        expect(fixture.connect<"out", "in">(source, sink).has_value()) << fatal;
        source._tags      = {event(4UZ, "START"), gr::testing::OwningTag{8UZ, {{gr::tag::kSampleRate, kSourceSampleRate / 2.f}, {gr::tag::kTriggerName, "START"}}}};
        const auto poller = sink.getPoller(CaptureMode::Snapshot, startStop, {.delay = 1s});

        expect(fixture.run().has_value()) << fatal;

        expect(eq(poller->droppedSampleCount.load(), 0UZ));
        const std::vector<gr::DataSet<Sample>> received = drain(*poller);
        expect(eq(received.size(), 2UZ)) << fatal;
        expect(eq_collections(valuesOf(received[0UZ].signal_values), std::vector{13.f})) << "the trigger at 8 waits 5 samples";
        expect(eq(received[0UZ].timing_events[0UZ][0UZ].first, -5Z));
        expect(eq_collections(valuesOf(received[1UZ].signal_values), std::vector{14.f})) << "the trigger at 4 keeps its 10 samples";
        expect(eq(received[1UZ].timing_events[0UZ][0UZ].first, -10Z));
    };

    "snapshot: a negative delay is taken as 0 s"_test = [] {
        DataSink<float>    sink;
        gr::PortOut<float> source;
        gr::MsgPortIn      errors;
        expect(source.connect(sink.in).has_value()) << fatal;
        expect(sink.msgOut.connect(errors).has_value()) << fatal;
        sink.init(sink.progress);
        expect(sink.changeStateTo(gr::lifecycle::State::RUNNING).has_value()) << fatal;

        const auto poller = sink.getPoller(CaptureMode::Snapshot, startStop, {.delay = -1s});
        expect(eq(errors.streamReader().available(), 1UZ)) << "the sink reports the negative delay";
        source.publishTag(gr::property_map{{gr::tag::kTriggerName, "START"}});
        {
            auto output = source.streamWriter().reserve(1UZ);
            output[0UZ] = 42.f;
            output.publish(1UZ);
        }
        expect(sink.work(1UZ).status == gr::work::Status::OK);
        expect(sink.changeStateTo(gr::lifecycle::State::REQUESTED_STOP).has_value());

        const std::vector<gr::DataSet<Sample>> received = drain(*poller);
        expect(eq(received.size(), 1UZ)) << fatal;
        expect(eq_collections(valuesOf(received[0UZ].signal_values), std::vector{42.f})) << "the trigger sample";
    };

    "capture sizes above kMaximumCaptureSamples are limited"_test = [] {
        constexpr std::size_t kTooLarge = std::numeric_limits<std::size_t>::max();
        DataSink<float>       sink;
        gr::MsgPortIn         errors;
        expect(sink.msgOut.connect(errors).has_value()) << fatal;

        const PollerConfig tooLarge{.preSamples = kTooLarge, .postSamples = kTooLarge, .maximumWindowSize = kTooLarge};
        const PollerConfig config = sink.checkedCaptureConfig("getPoller()", CaptureMode::Trigger, tooLarge);
        expect(eq(config.preSamples, kMaximumCaptureSamples));
        expect(eq(config.postSamples, kMaximumCaptureSamples));
        expect(eq(config.maximumWindowSize, kMaximumCaptureSamples));
        expect(eq(errors.streamReader().available(), 3UZ)) << "one error per limited size";
    };

    "windows hold at most kMaximumCaptureSamples samples"_test = [] {
        using Listener = DataSink<float>::CaptureListener<decltype(&startStop)>;
        Listener fullCycle(CaptureMode::FullCycle, {.maximumDuration = 60s}, &startStop, nullptr);
        fullCycle.setMetadata({.sampleRate = 1e3f});
        expect(eq(fullCycle.windowLimit().nSamples, 60'000UZ));
        expect(eq(fullCycle.windowLimit().endReason, std::string_view("timeout")));
        fullCycle.setMetadata({.sampleRate = 1e6f}); // 60 s at 1 MHz are more than kMaximumCaptureSamples
        expect(eq(fullCycle.windowLimit().nSamples, kMaximumCaptureSamples));
        expect(eq(fullCycle.windowLimit().endReason, std::string_view("maximum_window_size"))) << "the cycle is cut before its timeout";

        Listener multiplexed(CaptureMode::Multiplexed, {.maximumWindowSize = 0UZ}, &startStop, nullptr);
        expect(eq(multiplexed.windowLimit().nSamples, kMaximumCaptureSamples)) << "0: the largest window";
    };

    "snapshot: more pending snapshots than the poller holds"_test = [] {
        constexpr std::size_t               kSnapshots    = 3000UZ; // below the 4096 entries of the port's tag ring, which drops when full
        constexpr std::size_t               kDelaySamples = 3000UZ; // 3 s at kInputSampleRate: no snapshot is due before the last trigger
        std::vector<gr::testing::OwningTag> tags;
        for (std::size_t i = 1UZ; i <= kSnapshots; i++) {
            tags.push_back(event(i, "START"));
        }
        SinkGraph  graph(static_cast<gr::Size_t>(kSnapshots + kDelaySamples + 1UZ), std::move(tags));
        const auto poller = graph.sink.getPoller(CaptureMode::Snapshot, startStop, {.delay = 3s});

        graph.run();

        const std::vector<gr::DataSet<Sample>> received = drain(*poller);
        const std::size_t                      capacity = poller->buffer.size();
        expect(eq(received.size(), capacity)) << "the first triggers take every slot";
        expect(eq(poller->droppedSampleCount.load(), kSnapshots - capacity)) << "the later triggers find no free slot";
        for (std::size_t i = 0UZ; i < received.size(); i++) {
            expect(eq_collections(valuesOf(received[i].signal_values), std::vector{static_cast<float>(i + 1UZ + kDelaySamples)}));
            expect(eq(received[i].timing_events[0UZ][0UZ].first, -static_cast<std::ptrdiff_t>(kDelaySamples)));
        }
    };

    "a full poller of data sets drops them or makes the sink wait, in every capture mode and for DataSet inputs"_test = [](OverflowPolicy overflowPolicy) {
        constexpr std::size_t kOverflowDataSets = 3UZ;
        constexpr std::size_t kTriggerSpacing   = 4UZ;
        const bool            isBackpressure    = overflowPolicy == OverflowPolicy::Backpressure;
        struct Expected {
            std::size_t    nValues;
            std::ptrdiff_t firstValueOffset; // from the trigger
            std::ptrdiff_t triggerIndex;
        };
        const auto triggersFor = [](std::size_t nDataSets) {
            std::vector<gr::testing::OwningTag> triggers;
            for (std::size_t i = 0UZ; i < nDataSets; i++) {
                triggers.push_back(event(kTriggerSpacing * (i + 1UZ), "START"));
            }
            return triggers;
        };
        const auto nSamplesFor    = [](std::size_t nDataSets) { return static_cast<gr::Size_t>(kTriggerSpacing * (nDataSets + 1UZ)); };
        const auto expectReceived = [isBackpressure](const auto& received, const auto& poller, const std::vector<gr::testing::OwningTag>& triggers, Expected expected, std::string_view context) {
            const std::size_t capacity = poller.buffer.size();
            expect(poller.finished.load()) << context;
            expect(eq(poller.droppedSampleCount.load(), isBackpressure ? 0UZ : kOverflowDataSets)) << context;
            expect(eq(received.size(), isBackpressure ? capacity + kOverflowDataSets : capacity)) << context << fatal;
            for (std::size_t i = 0UZ; i < received.size(); i++) {
                const auto& dataSet      = received[i];
                const auto  triggerIndex = static_cast<std::ptrdiff_t>(kTriggerSpacing * (i + 1UZ));
                expect(eq_collections(valuesOf(dataSet.signal_values), iotaValues(expected.nValues, static_cast<float>(triggerIndex + expected.firstValueOffset)))) << context;
                expect(eq(std::string_view(dataSet.signal_names[0UZ]), std::string_view("test signal"))) << context;
                expect(eq(std::string_view(dataSet.signal_units[0UZ]), std::string_view("test unit"))) << context;
                expect(eq(dataSet.timing_events[0UZ].size(), 1UZ)) << context << fatal;
                expect(eq(dataSet.timing_events[0UZ][0UZ].first, expected.triggerIndex)) << context;
                expect(dataSet.timing_events[0UZ][0UZ].second == triggers[i].map) << context;
            }
        };

        const PollerConfig config{.overflowPolicy = overflowPolicy, .preSamples = 2UZ, .postSamples = 2UZ, .maximumWindowSize = 2UZ, .delay = 1ms, .maximumDuration = 2ms};                                      // 1 and 2 samples at kInputSampleRate
        const std::array   kModes{std::pair{CaptureMode::Trigger, Expected{4UZ, -2Z, 2Z}}, std::pair{CaptureMode::Multiplexed, Expected{2UZ, 0Z, 0Z}}, std::pair{CaptureMode::FullCycle, Expected{2UZ, 0Z, 0Z}}, //
            std::pair{CaptureMode::Snapshot, Expected{1UZ, 1Z, -1Z}}, std::pair{CaptureMode::PostMortem, Expected{2UZ, -2Z, 2Z}}};
        for (const auto& [mode, expected] : kModes) {
            SinkGraph  graph;
            const auto poller = graph.sink.getPoller(mode, startStop, config);
            expect(poller != nullptr) << fatal;
            const std::size_t nDataSets = poller->buffer.size() + kOverflowDataSets;
            const auto        triggers  = triggersFor(nDataSets);
            graph.source._tags          = triggers;
            expect(graph.source.settings().setStaged({{"n_samples_max", nSamplesFor(nDataSets)}}).empty()) << fatal;

            expectReceived(runAndReceive(graph.fixture, *poller, overflowPolicy), *poller, triggers, expected, gr::meta::enumName(mode).value_or(""));
        }

        Fixture fixture;
        auto&   source          = fixture.emplace<Source>({{"signal_name", "test signal"}, {"signal_unit", "test unit"}, {"mark_tag", false}});
        auto&   streamToDataSet = fixture.emplace<gr::basic::StreamToDataSet<float>>({{"filter", "START"}, {"n_pre", gr::Size_t{0}}, {"n_post", gr::Size_t{2}}});
        auto&   sink            = fixture.emplace<DataSink<gr::DataSet<float>>>({{"name", "test_sink"}, {"signal_name", "test signal"}});
        expect(fixture.connect<"out", "in">(source, streamToDataSet).has_value()) << fatal;
        expect(fixture.connect<"out", "in">(streamToDataSet, sink).has_value()) << fatal;
        const auto poller = sink.getPoller({.overflowPolicy = overflowPolicy});
        expect(poller != nullptr) << fatal;
        const std::size_t nDataSets = poller->buffer.size() + kOverflowDataSets;
        const auto        triggers  = triggersFor(nDataSets);
        source._tags                = triggers;
        expect(source.settings().setStaged({{"n_samples_max", nSamplesFor(nDataSets)}}).empty()) << fatal;

        expectReceived(runAndReceive(fixture, *poller, overflowPolicy), *poller, triggers, Expected{2UZ, 0Z, 0Z}, "DataSet input");
    } | std::vector{OverflowPolicy::Drop, OverflowPolicy::Backpressure};
};

const boost::ut::suite<"DataSink registry"> registryTests = [] {
    "a stopped sink is unregistered, whatever its sample type"_test = [] {
        Fixture fixture;
        auto&   source          = fixture.emplace<Source>({{"n_samples_max", gr::Size_t{10}}, {"mark_tag", false}});
        auto&   streamSink      = fixture.emplace<DataSink<float>>({{"name", "stream_sink"}, {"signal_name", "stream signal"}});
        auto&   streamToDataSet = fixture.emplace<gr::basic::StreamToDataSet<float>>({{"filter", "START"}});
        auto&   dataSetSink     = fixture.emplace<DataSink<gr::DataSet<float>>>({{"name", "dataset_sink"}, {"signal_name", "dataset signal"}});
        expect(fixture.connect<"out", "in">(source, streamSink).has_value()) << fatal;
        expect(fixture.connect<"out", "in">(source, streamToDataSet).has_value()) << fatal;
        expect(fixture.connect<"out", "in">(streamToDataSet, dataSetSink).has_value()) << fatal;
        expect(streamSink._registered) << fatal;
        expect(dataSetSink._registered) << fatal;

        expect(fixture.run().has_value()) << fatal;

        expect(!streamSink._registered);
        expect(!dataSetSink._registered);
        expect(globalDataSinkRegistry().getPoller<float>(DataSinkQuery::signalName("stream signal")) == nullptr);
        expect(globalDataSinkRegistry().getPoller<gr::DataSet<float>>(DataSinkQuery::signalName("dataset signal")) == nullptr);
    };

    "a sink whose signal name is taken registers once renamed"_test = [] {
        gr::Graph liveGraph;
        auto&     registeredSink = liveGraph.emplaceBlock<DataSink<float>>({{"name", "registered_sink"}, {"signal_name", "duplicate signal"}});
        expect(registeredSink._registered) << fatal;

        Fixture fixture;
        auto&   source        = fixture.emplace<Source>({{"n_samples_max", gr::Size_t{10}}, {"mark_tag", false}});
        auto&   duplicateSink = fixture.emplace<DataSink<float>>({{"name", "duplicate_sink"}, {"signal_name", "duplicate signal"}});
        expect(!duplicateSink._registered) << fatal;
        expect(duplicateSink.settings().setStaged({{"signal_name", "unique signal"}}).empty()) << fatal;
        std::ignore = duplicateSink.settings().applyStagedParameters();
        expect(duplicateSink._registered) << "a rejected sink registers once renamed";
        expect(findSink<float>(globalDataSinkRegistry(), "unique signal") == &duplicateSink);
        expect(fixture.connect<"out", "in">(source, duplicateSink).has_value()) << fatal;

        expect(fixture.run().has_value()) << fatal;

        expect(globalDataSinkRegistry().getPoller<float>(DataSinkQuery::signalName("duplicate signal")) != nullptr) << "the first sink keeps its name";
    };

    "a destroyed sink finishes its pollers and frees its signal name"_test = [] {
        const auto emplaceSinks = [](gr::Graph& graph) {
            auto& sink        = graph.emplaceBlock<DataSink<float>>({{"name", "unstarted_sink"}, {"signal_name", "unstarted signal"}});
            auto& dataSetSink = graph.emplaceBlock<DataSink<gr::DataSet<float>>>({{"name", "unstarted_dataset_sink"}, {"signal_name", "unstarted dataset signal"}});
            return sink._registered && dataSetSink._registered;
        };
        std::shared_ptr<Poller<Sample>> poller;
        {
            gr::Graph discardedGraph;
            expect(emplaceSinks(discardedGraph)) << fatal;
            poller = globalDataSinkRegistry().getPoller<float>(DataSinkQuery::signalName("unstarted signal"));
            expect(poller != nullptr && !poller->finished.load()) << fatal;
        }
        expect(poller->finished.load()) << "a destroyed sink finishes its pollers";
        gr::Graph graph;
        expect(emplaceSinks(graph)) << "the signal names are free again";
    };

    "a restarted graph registers its sink again"_test = [] {
        Fixture fixture;
        auto&   source = fixture.emplace<Source>({{"n_samples_max", gr::Size_t{10}}, {"mark_tag", false}});
        auto&   sink   = fixture.emplace<DataSink<float>>({{"name", "restarted_sink"}, {"signal_name", "restarted signal"}});
        expect(fixture.connect<"out", "in">(source, sink).has_value()) << fatal;

        expect(fixture.run().has_value()) << fatal;
        expect(!sink._registered) << fatal;

        expect(fixture.scheduler().changeStateTo(gr::lifecycle::State::INITIALISED).has_value()) << fatal;
        expect(sink._registered);
        expect(findSink<float>(globalDataSinkRegistry(), "restarted signal") == &sink);
        expect(!sink.getPoller()->finished.load()) << "a poller of the new run is not finished";
    };

    "pollers created after the sink stopped are finished"_test = [] {
        SinkGraph graph(gr::Size_t{10});
        graph.run();

        expect(graph.sink.getPoller()->finished.load());
        for (const CaptureMode mode : {CaptureMode::Trigger, CaptureMode::Multiplexed, CaptureMode::Snapshot, CaptureMode::FullCycle, CaptureMode::PostMortem}) {
            expect(graph.sink.getPoller(mode, startStop)->finished.load()) << gr::meta::enumName(mode).value_or("");
        }
    };

    "a restart after an error finishes the pollers"_test = [] {
        DataSink<float> sink(gr::property_map{{"name", "test_sink"}});
        const auto      streamPoller  = sink.getPoller();
        const auto      capturePoller = sink.getPoller(CaptureMode::Trigger, startStop);

        expect(sink.changeStateTo(gr::lifecycle::State::ERROR).has_value()) << fatal;
        expect(sink.changeStateTo(gr::lifecycle::State::INITIALISED).has_value()) << fatal;
        expect(streamPoller->finished.load()) << "a restart from ERROR skips stop()";
        expect(capturePoller->finished.load());
    };

    // a local registry keeps these tests independent of the global one
    "a second sink with an already registered signal name is rejected"_test = [] {
        DataSinkRegistry registry;
        DataSink<float>  first(gr::property_map{{"name", "first"}});
        DataSink<float>  second(gr::property_map{{"name", "second"}});
        DataSink<float>  unnamed(gr::property_map{{"name", "unnamed"}});
        first.signal_name  = "qa_registry_signal";
        second.signal_name = "qa_registry_signal";

        expect(registry.registerSink(&first).has_value());
        expect(first._registered);
        expect(!registry.registerSink(&second).has_value()) << "duplicate signal name";
        expect(!second._registered);

        expect(registry.registerSink(&unnamed).has_value());
        expect(!unnamed._registered) << "a sink without a signal name is never registered";

        expect(registry.getPoller<gr::DataSet<float>>(DataSinkQuery::signalName("qa_registry_signal")) == nullptr) << "a sink is only found as the type it was registered as";

        registry.unregisterSink(&first);
        expect(!first._registered);
        expect(registry.getPoller<float>(DataSinkQuery::signalName("qa_registry_signal")) == nullptr) << "unregistered sinks cannot be found";
    };

    "renaming a registered sink re-keys it in the registry"_test = [] {
        DataSinkRegistry registry;
        DataSink<float>  sink(gr::property_map{{"name", "renamed"}});
        sink.signal_name = "qa_old_name";
        expect(registry.registerSink(&sink).has_value());
        expect(registry.getPoller<float>(DataSinkQuery::signalName("qa_old_name")) != nullptr);

        expect(registry.updateSignalName(&sink, "qa_new_name").has_value());
        expect(registry.getPoller<float>(DataSinkQuery::signalName("qa_old_name")) == nullptr) << "the old name is gone";
        expect(registry.getPoller<float>(DataSinkQuery::signalName("qa_new_name")) != nullptr) << "the new name finds the sink";
    };

    "renaming a sink to an empty or taken name is rejected"_test = [] {
        DataSinkRegistry registry;
        DataSink<float>  sinkA(gr::property_map{{"name", "a"}});
        DataSink<float>  sinkB(gr::property_map{{"name", "b"}});
        sinkA.signal_name = "qa_name_a";
        sinkB.signal_name = "qa_name_b";
        expect(registry.registerSink(&sinkA).has_value());
        expect(registry.registerSink(&sinkB).has_value());

        expect(!registry.updateSignalName(&sinkA, "").has_value()) << "empty new name";
        expect(!registry.updateSignalName(&sinkA, "qa_name_b").has_value()) << "taken new name";
        expect(registry.getPoller<float>(DataSinkQuery::signalName("qa_name_a")) != nullptr) << "a rejected rename leaves the sink where it was";

        expect(registry.updateSignalName(&sinkA, "qa_name_c").has_value());
        expect(findSink<float>(registry, "qa_name_b") == &sinkB) << "a later rename does not touch the other sink";
        expect(findSink<float>(registry, "qa_name_c") == &sinkA);
        expect(findSink<float>(registry, "qa_name_a") == nullptr) << "the previous name is gone";
        expect(registry.updateSignalName(&sinkA, "qa_name_c").has_value()) << "the sink's own name is not taken";
    };
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
