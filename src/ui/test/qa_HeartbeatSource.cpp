#include "../blocks/HeartbeatSource.hpp"

#include <boost/ut.hpp>
#include <gnuradio-4.0/test/GraphFixture.hpp>
#include <gnuradio-4.0/testing/TagMonitors.hpp>

#include <algorithm>
#include <numbers>
#include <numeric>
#include <span>
#include <vector>

using namespace boost::ut;
using namespace gr::od;

namespace {

struct Recording {
    std::vector<gr::DataSet<float>> beats;
    std::vector<float>              intervals;
    std::vector<float>              ecg;
    float                           ecgSampleRate;
};

[[nodiscard]] Recording record(gr::property_map heartSettings, std::size_t nTicks, float clockRate = 250.f) {
    using enum gr::testing::ProcessFunction;
    gr::testing::GraphFixture<> graph;
    auto&                       clock = graph.emplace<gr::testing::TagSource<std::uint8_t, USE_PROCESS_BULK>>({{"n_samples_max", static_cast<gr::Size_t>(nTicks)}, {"mark_tag", false}});
    gr::property_map            rate;
    gr::tag::put(rate, gr::tag::kSampleRate, clockRate);
    clock._tags.push_back({0UZ, std::move(rate)});
    auto& heart        = graph.emplace<HeartbeatSource>(std::move(heartSettings));
    auto& beatSink     = graph.emplace<gr::testing::TagSink<gr::DataSet<float>, USE_PROCESS_BULK>>({{"log_tags", false}});
    auto& intervalSink = graph.emplace<gr::testing::TagSink<float, USE_PROCESS_BULK>>({{"log_tags", false}});
    auto& ecgSink      = graph.emplace<gr::testing::TagSink<float, USE_PROCESS_BULK>>({{"log_tags", false}});
    expect(graph.connect<"out", "in">(clock, heart).has_value());
    expect(graph.connect<"out", "in">(heart, beatSink).has_value());
    expect(graph.connect<"rr", "in">(heart, intervalSink).has_value());
    expect(graph.connect<"ecg", "in">(heart, ecgSink).has_value());
    expect(graph.run().has_value() >> fatal);
    return {{beatSink._samples.begin(), beatSink._samples.end()}, {intervalSink._samples.begin(), intervalSink._samples.end()}, {ecgSink._samples.begin(), ecgSink._samples.end()}, ecgSink.sample_rate.value};
}

} // namespace

const suite<"HeartbeatSource"> heartbeatSourceTests = [] {
    "the waves stand at the angles and heights of Table I of McSharry et al. (2003): R at 0 with 1 mV, T at π/2 with a·b² relative to R"_test = [] {
        expect(approx(HeartbeatSource::voltageAt(0.), 1., .02)) << "R, with the small tails of Q and S";
        expect(approx(HeartbeatSource::voltageAt(std::numbers::pi / 2.), .75 * .4 * .4 / (30. * .1 * .1), .01)) << "T";
        expect(approx(HeartbeatSource::voltageAt(-std::numbers::pi / 3.), 1.2 * .25 * .25 / (30. * .1 * .1), .01)) << "P";
    };

    "a beat's R peak lies one RR interval after the previous R peak, 60/heart_rate for a regular rhythm"_test = [] {
        const Recording recording = record({{"early_beat_probability", 0.f}, {"noise", 0.f}, {"heart_rate", 75.f}}, 3UZ * 200UZ + 100UZ);
        expect(eq(recording.beats.size(), 3UZ) >> fatal);
        const auto& beat          = recording.beats.back();
        const auto  afterPrevious = std::ranges::find_if(beat.axis_values[0], [](float time) { return time > .4f; }) - beat.axis_values[0].begin();
        const auto  peak          = std::ranges::max_element(beat.signal_values.begin() + afterPrevious, beat.signal_values.end()) - beat.signal_values.begin();
        expect(approx(beat.signal_values[0], beat.signal_values[static_cast<std::size_t>(peak)], 1e-3f)) << "the previous R peak opens the beat";
        expect(approx(beat.axis_values[0][static_cast<std::size_t>(peak)], .8f, 1.f / 250.f)) << "its own R one RR later";
        expect(approx(recording.intervals.back(), .8f, 1e-6f));
    };

    "early beats come with the set probability, each followed by a compensatory pause, so the mean RR stays 60/heart_rate"_test = [] {
        const std::vector<float> intervals = record({{"early_beat_probability", .2f}}, 20000UZ * 200UZ).intervals;
        expect(ge(intervals.size(), 19900UZ) >> fatal);
        const std::size_t nEarly = static_cast<std::size_t>(std::ranges::count_if(intervals, [](float rr) { return rr < .6f; }));
        const double      meanRR = std::accumulate(intervals.begin(), intervals.end(), 0.) / static_cast<double>(intervals.size());
        expect(approx(static_cast<double>(nEarly) / static_cast<double>(intervals.size()), .2 / 1.2, .01)) << "p / (1 + p): no early beat right after one";
        expect(approx(meanRR, .8, 1e-3)) << "an early beat and its pause add up to two RR";
        for (std::size_t index = 1UZ; index < intervals.size(); ++index) {
            if (intervals[index - 1UZ] < .6f) {
                expect(approx(intervals[index - 1UZ] + intervals[index], 1.6f, 1e-5f)) << "at beat" << index;
            }
        }
    };

    "the ecg runs one sample per tick at the clock's sample_rate, its R peaks rr × sample_rate apart, and each beat sent is its stretch from one R peak to S and T after the next"_test = [] {
        constexpr float kClockRate = 500.f;
        const Recording recording  = record({{"early_beat_probability", .2f}, {"noise", 0.f}}, 40UZ * 400UZ, kClockRate);
        expect(eq(recording.ecg.size(), 40UZ * 400UZ));
        expect(eq(recording.ecgSampleRate, kClockRate)) << "the clock's sample_rate reaches the ecg sink";
        expect(ge(recording.beats.size(), 30UZ) >> fatal);
        std::size_t rPeak = 0UZ;
        for (std::size_t index = 0UZ; index < recording.beats.size(); ++index) {
            const auto& beat = recording.beats[index];
            expect(beat.signal_ranges == recording.beats.front().signal_ranges) << "one range for every beat";
            expect(std::ranges::equal(beat.signal_values, std::span(recording.ecg).subspan(rPeak, beat.signal_values.size()))) << "beat" << index << "is the stream's stretch from sample" << rPeak;
            rPeak += static_cast<std::size_t>(std::lround(static_cast<double>(recording.intervals[index]) * static_cast<double>(kClockRate)));
            const auto window = std::span(recording.ecg).subspan(rPeak - 10UZ, 21UZ);
            expect(eq(std::ranges::max_element(window) - window.begin(), 10)) << "the R peak closing beat" << index << "at sample" << rPeak;
        }
    };
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
