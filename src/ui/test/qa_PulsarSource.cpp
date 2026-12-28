#include "../blocks/PulsarSource.hpp"

#include <boost/ut.hpp>
#include <gnuradio-4.0/test/GraphFixture.hpp>
#include <gnuradio-4.0/testing/TagMonitors.hpp>

#include <algorithm>
#include <cmath>
#include <ranges>
#include <span>
#include <vector>

using namespace boost::ut;
using namespace gr::od;

namespace {

[[nodiscard]] std::vector<float> record(gr::property_map pulsarSettings, std::size_t nTicks) {
    using enum gr::testing::ProcessFunction;
    gr::testing::GraphFixture<> graph;
    auto&                       clock  = graph.emplace<gr::testing::TagSource<std::uint8_t, USE_PROCESS_BULK>>({{"n_samples_max", static_cast<gr::Size_t>(nTicks)}, {"mark_tag", false}});
    auto&                       pulsar = graph.emplace<PulsarSource>(std::move(pulsarSettings));
    auto&                       sink   = graph.emplace<gr::testing::TagSink<float, USE_PROCESS_BULK>>({{"log_tags", false}});
    expect(graph.connect<"out", "in">(clock, pulsar).has_value());
    expect(graph.connect<"out", "in">(pulsar, sink).has_value());
    expect(graph.run().has_value() >> fatal);
    return {sink._samples.begin(), sink._samples.end()};
}

[[nodiscard]] std::vector<float> periodPeaks(const std::vector<float>& samples, std::size_t period) {
    return std::views::iota(0UZ, samples.size() / period) | std::views::transform([&samples, period](std::size_t k) { return std::ranges::max(std::span(samples).subspan(k * period, period)); }) | std::ranges::to<std::vector>();
}

} // namespace

const suite<"PulsarSource"> pulsarSourceTests = [] {
    "the pulse peaks at pulse_amplitude at pulse_phase and is down to exp(-1/2) of it one pulse_width away"_test = [] {
        const PulsarSource pulsar;
        expect(approx(pulsar.pulseAt(.3f), .3f, 1e-6f));
        expect(approx(pulsar.pulseAt(.31f), .3f * std::exp(-.5f), 1e-5f));
        expect(approx(pulsar.pulseAt(.29f), .3f * std::exp(-.5f), 1e-5f));
        expect(lt(pulsar.pulseAt(.5f), 1e-6f)) << "twenty widths away";
    };

    "without noise and interference each period is the pulse, its peak at sample pulse_phase times period"_test = [] {
        const auto samples = record({{"noise", 0.f}, {"interference_probability", 0.f}}, 3UZ * 500UZ);
        expect(eq(samples.size(), 1500UZ) >> fatal);
        for (std::size_t rotation = 0UZ; rotation < 3UZ; ++rotation) {
            const auto period = std::span(samples).subspan(rotation * 500UZ, 500UZ);
            expect(eq(static_cast<std::size_t>(std::ranges::max_element(period) - period.begin()), 150UZ)) << "rotation" << rotation;
            expect(approx(period[150], .3f, 1e-6f));
        }
    };

    "with interference probability 1 every period carries a burst of the interference amplitude"_test = [] {
        const auto peaks = periodPeaks(record({{"noise", 0.f}, {"interference_probability", 1.f}}, 20UZ * 500UZ), 500UZ);
        expect(eq(peaks.size(), 20UZ) >> fatal);
        expect(std::ranges::all_of(peaks, [](float peak) { return peak >= 8.f; }));
    };

    "a quarter of the periods is hit with interference probability 0.25, within four binomial standard deviations"_test = [] {
        const auto        peaks = periodPeaks(record({{"noise", 0.f}, {"interference_probability", .25f}, {"period", gr::Size_t{16U}}}, 4000UZ * 16UZ), 16UZ);
        const std::size_t hit   = static_cast<std::size_t>(std::ranges::count_if(peaks, [](float peak) { return peak > 4.f; }));
        expect(approx(static_cast<double>(hit) / 4000., .25, 4. * std::sqrt(.25 * .75 / 4000.)));
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
