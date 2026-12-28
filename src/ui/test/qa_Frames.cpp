#include "../blocks/Frames.hpp"

#include <boost/ut.hpp>
#include <gnuradio-4.0/test/GraphFixture.hpp>
#include <gnuradio-4.0/testing/TagMonitors.hpp>

#include <algorithm>
#include <vector>

using namespace boost::ut;
using namespace gr::od;

namespace {

[[nodiscard]] std::vector<gr::DataSet<float>> cut(std::size_t nSamples, gr::Size_t frameLength) { // the stream 0, 1, 2, … at 1 kHz
    using enum gr::testing::ProcessFunction;
    gr::testing::GraphFixture<> graph;
    auto&                       source = graph.emplace<gr::testing::TagSource<float, USE_PROCESS_BULK>>({{"n_samples_max", static_cast<gr::Size_t>(nSamples)}, {"mark_tag", false}});
    gr::property_map            rate;
    gr::tag::put(rate, gr::tag::kSampleRate, 1000.f);
    source._tags.push_back({0UZ, std::move(rate)});
    auto& frames = graph.emplace<Frames<float>>({{"frame_length", frameLength}});
    auto& sink   = graph.emplace<gr::testing::TagSink<gr::DataSet<float>, USE_PROCESS_BULK>>({{"log_tags", false}});
    expect(graph.connect<"out", "in">(source, frames).has_value());
    expect(graph.connect<"out", "in">(frames, sink).has_value());
    expect(graph.run().has_value() >> fatal);
    return {sink._samples.begin(), sink._samples.end()};
}

} // namespace

const suite<"Frames"> framesTests = [] {
    "ten samples in frames of four make two frames of consecutive samples, the partial last one left out"_test = [] {
        const auto frames = cut(10UZ, 4U);
        expect(eq(frames.size(), 2UZ) >> fatal);
        expect(std::ranges::equal(frames[0].signal_values, std::vector<float>{0.f, 1.f, 2.f, 3.f}));
        expect(std::ranges::equal(frames[1].signal_values, std::vector<float>{4.f, 5.f, 6.f, 7.f}));
        expect(eq(frames[1].extents[0], 4));
        expect(eq(frames[1].signal_ranges[0].min, 4.f) && eq(frames[1].signal_ranges[0].max, 7.f));
    };

    "the axis counts seconds from each frame's first sample at the stream's sample rate"_test = [] {
        const auto frames = cut(8UZ, 4U);
        expect(eq(frames.size(), 2UZ) >> fatal);
        expect(std::ranges::equal(frames[1].axis_values[0], std::vector<float>{0.f, .001f, .002f, .003f}));
        expect(frames[1].axis_units[0] == "s");
    };

    "a frame length of one makes a frame of each sample"_test = [] {
        const auto frames = cut(3UZ, 1U);
        expect(eq(frames.size(), 3UZ) >> fatal);
        expect(std::ranges::equal(frames[2].signal_values, std::vector<float>{2.f}));
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
