#include "../blocks/AntennaArray.hpp"

#include <boost/ut.hpp>
#include <gnuradio-4.0/test/GraphFixture.hpp>
#include <gnuradio-4.0/testing/TagMonitors.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <numeric>
#include <ranges>
#include <vector>

using namespace boost::ut;
using namespace gr::od;

namespace {

constexpr std::size_t kSamples = 10000UZ;

[[nodiscard]] std::vector<std::vector<float>> receive(gr::property_map arraySettings) { // the antennas' outputs for the transmitted signal 0, 1, 2, …
    using enum gr::testing::ProcessFunction;
    gr::testing::GraphFixture<> graph;
    auto&                       transmitter = graph.emplace<gr::testing::TagSource<float, USE_PROCESS_BULK>>({{"n_samples_max", static_cast<gr::Size_t>(kSamples)}, {"mark_tag", false}});
    auto&                       array       = graph.emplace<AntennaArray>(std::move(arraySettings));
    expect(graph.connect<"out", "in">(transmitter, array).has_value());
    std::vector<gr::testing::TagSink<float, USE_PROCESS_BULK>*> sinks;
    for (std::size_t k = 0UZ; k < array.out.size(); ++k) {
        sinks.push_back(&graph.emplace<gr::testing::TagSink<float, USE_PROCESS_BULK>>({{"log_tags", false}}));
        expect(graph.graph.connect(array, gr::PortDefinition{std::format("out#{}", k)}, *sinks.back(), gr::PortDefinition{"in"}).has_value());
    }
    expect(graph.run().has_value() >> fatal);
    return sinks | std::views::transform([](const auto* sink) { return std::vector<float>(sink->_samples.begin(), sink->_samples.end()); }) | std::ranges::to<std::vector>();
}

} // namespace

const suite<"AntennaArray"> antennaArrayTests = [] {
    "the pattern gain is cos^n of the offset in front of the antenna and 0 behind it"_test = [] {
        struct Row {
            float offsetDegrees;
            float exponent;
            float gain;
        };
        for (const Row row : {Row{0.f, 4.f, 1.f}, Row{60.f, 4.f, .0625f}, Row{-60.f, 2.f, .25f}, Row{-30.f, 2.f, .75f}, Row{89.f, 1.f, std::cos(89.f * std::numbers::pi_v<float> / 180.f)}, Row{90.f, 1.f, 0.f}, Row{-135.f, 4.f, 0.f}}) {
            expect(approx(patternGain(row.offsetDegrees, row.exponent), row.gain, 1e-6f)) << "offset" << row.offsetDegrees << "exponent" << row.exponent;
        }
    };

    "three antennas at -60, 0 and 60 deg each receive the signal times their gain towards the transmitter"_test = [] {
        const auto antennas = receive({{"transmitter_bearing", -50.f}, {"noise", 0.f}});
        expect(eq(antennas.size(), 3UZ) >> fatal);
        const std::array<float, 3UZ> gains{patternGain(10.f, 4.f), patternGain(-50.f, 4.f), 0.f};
        for (std::size_t k = 0UZ; k < 3UZ; ++k) {
            expect(eq(antennas[k].size(), kSamples) >> fatal);
            expect(approx(antennas[k][1234], gains[k] * 1234.f, 1e-2f)) << "antenna" << k;
        }
    };

    "the strongest antenna hands over at the mid-angle between neighbours"_test = [] {
        struct Row {
            float       transmitterBearing;
            std::size_t strongest;
        };
        for (const Row row : {Row{-31.f, 0UZ}, Row{-29.f, 1UZ}, Row{29.f, 1UZ}, Row{31.f, 2UZ}}) {
            const auto antennas = receive({{"transmitter_bearing", row.transmitterBearing}, {"noise", 0.f}});
            const auto levels   = antennas | std::views::transform([](const std::vector<float>& antenna) { return antenna.back(); }) | std::ranges::to<std::vector>();
            expect(eq(static_cast<std::size_t>(std::ranges::max_element(levels) - levels.begin()), row.strongest)) << "bearing" << row.transmitterBearing;
        }
    };

    "with the antennas facing away, each output is its noise with the set standard deviation"_test = [] {
        const auto  antennas = receive({{"transmitter_bearing", 180.f}, {"antenna_spacing", 10.f}, {"noise", .1f}});
        const auto& noise    = antennas[1];
        const float mean     = std::reduce(noise.begin(), noise.end()) / static_cast<float>(noise.size());
        const float variance = std::transform_reduce(noise.begin(), noise.end(), 0.f, std::plus{}, [mean](float x) { return (x - mean) * (x - mean); }) / static_cast<float>(noise.size());
        expect(approx(std::sqrt(variance), .1f, .005f));
        expect(antennas[0] != antennas[2]) << "each antenna its own noise";
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
