#include "../blocks/SourceChooser.hpp"
#include "RunUntil.hpp"
#include "WavFixture.hpp"

#include <boost/ut.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/fileio/WavBlocks.hpp>
#include <gnuradio-4.0/testing/TagMonitors.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <thread>
#include <vector>

using namespace boost::ut;
using namespace gr::od;
using namespace std::chrono_literals;

namespace {

struct TemporaryRecording { // one file in a folder of its own, channel c in steps of 1/2^(c+3)
    test::TemporaryFolder folder;
    TemporaryRecording(std::uint16_t channels, std::span<const float> interleaved, std::uint32_t sampleRate = 1000U) {
        const std::vector<float> countScales = std::views::iota(0U, static_cast<unsigned>(channels)) | std::views::transform([](unsigned c) { return std::ldexp(.125f, -static_cast<int>(c)); }) | std::ranges::to<std::vector>();
        test::writeWav(folder.path / "recording.wav", countScales, sampleRate, interleaved);
    }
};

struct ThrottledSink : gr::Block<ThrottledSink> { // a display reading at most `perCall` samples a work call; 0: none
    gr::PortIn<float> in;
    GR_MAKE_REFLECTABLE(ThrottledSink, in);

    std::size_t        perCall = 0UZ;
    std::vector<float> samples;

    gr::work::Status processBulk(gr::InputSpanLike auto& input) {
        const std::size_t n = std::min(perCall, input.size());
        samples.insert(samples.end(), input.begin(), std::next(input.begin(), static_cast<std::ptrdiff_t>(n)));
        std::ignore = input.consume(n);
        return gr::work::Status::OK;
    }
};

struct CollectingSink : gr::Block<CollectingSink> {
    gr::PortIn<float> in;
    GR_MAKE_REFLECTABLE(CollectingSink, in);

    std::vector<float>       samples;
    float                    range = 0.f; // its newest `signal_max`
    float                    rate  = 0.f; // its newest `sample_rate`
    std::atomic<std::size_t> count{0UZ};  // read by the test's thread while the scheduler runs

    gr::work::Status processBulk(gr::InputSpanLike auto& input) {
        for (const gr::Tag& tag : input.rawTags()) {
            range = gr::Tag(tag).map.template value_or<float>(std::string(gr::tag::kSignalMax.key()), range);
            rate  = gr::Tag(tag).map.template value_or<float>(std::string(gr::tag::kSampleRate.key()), rate);
        }
        samples.insert(samples.end(), input.begin(), input.end());
        count.store(samples.size(), std::memory_order_release);
        std::ignore = input.consume(input.size());
        return gr::work::Status::OK;
    }
};

struct BusyNeighbour : gr::Block<BusyNeighbour> { // on the same thread, so every other block is called only once per `callDuration`
    gr::PortOut<float> out;
    GR_MAKE_REFLECTABLE(BusyNeighbour, out);

    std::chrono::milliseconds callDuration{0};

    gr::work::Status processBulk(gr::OutputSpanLike auto& output) {
        std::this_thread::sleep_for(callDuration);
        output.publish(0UZ);
        return gr::work::Status::OK;
    }
};

/// every recording in `folder`, again and again at its pace
[[nodiscard]] gr::property_map replayOf(const std::filesystem::path& folder) { return {{"uri", folder.string() + "/"}, {"mode", std::string("multi")}, {"repeat", true}, {"realtime", true}}; }

struct Forwarded {
    std::vector<std::vector<float>> channels;
    std::optional<SignalSource>     source;
    bool                            forwardsLive;
    std::size_t                     replayProduced; // interleaved samples
    std::vector<float>              ranges;         // per output, ± of its newest `signal_max`; 0: none
    std::vector<gr::Size_t>         simulationProduced;
};

/// SourceChooser's inputs are all optional, so its graph never ends by itself: it runs until each output holds `expected` samples or 10 s passed
[[nodiscard]] Forwarded forward(SignalSource source, std::span<const std::vector<float>> lives, const std::filesystem::path& recordings, std::size_t expected, std::span<const std::vector<float>> simulations = {}) {
    using enum gr::testing::ProcessFunction;
    gr::Graph graph;
    auto&     chooser = graph.emplaceBlock<SourceChooser<float>>({{"n_channels", gr::Size_t{2U}}, {"source", std::string(gr::meta::enumName(source).value_or(""))}});
    auto&     replay  = graph.emplaceBlock<gr::blocks::fileio::WavSource<float>>(replayOf(recordings));
    expect(graph.connect(replay, gr::PortDefinition{"out"}, chooser, gr::PortDefinition{"replay"}).has_value());
    for (std::size_t c = 0UZ; c < lives.size(); ++c) {
        auto& live = graph.emplaceBlock<gr::testing::TagSource<float, USE_PROCESS_BULK>>({{"values", lives[c]}, {"n_samples_max", static_cast<gr::Size_t>(lives[c].size())}, {"mark_tag", false}});
        expect(graph.connect(live, gr::PortDefinition{"out"}, chooser, gr::PortDefinition{std::format("live#{}", c)}).has_value());
    }
    std::vector<gr::testing::TagSource<float, USE_PROCESS_BULK>*> simulationSources;
    for (std::size_t c = 0UZ; c < simulations.size(); ++c) {
        auto& simulated = graph.emplaceBlock<gr::testing::TagSource<float, USE_PROCESS_BULK>>({{"values", simulations[c]}, {"n_samples_max", static_cast<gr::Size_t>(simulations[c].size())}, {"mark_tag", false}});
        expect(graph.connect(simulated, gr::PortDefinition{"out"}, chooser, gr::PortDefinition{std::format("simulation#{}", c)}).has_value());
        simulationSources.push_back(&simulated);
    }
    std::vector<CollectingSink*> sinks;
    for (std::size_t c = 0UZ; c < 2UZ; ++c) {
        sinks.push_back(&graph.emplaceBlock<CollectingSink>());
        expect(graph.connect(chooser, gr::PortDefinition{std::format("outputs#{}", c)}, *sinks.back(), gr::PortDefinition{"in"}).has_value());
    }
    gr::scheduler::Simple<> scheduler;
    test::runUntil(scheduler, std::move(graph), [&] { return std::ranges::all_of(sinks, [expected](const CollectingSink* sink) { return sink->count.load(std::memory_order_acquire) >= expected; }); });
    return {.channels = sinks | std::views::transform([](const CollectingSink* sink) { return sink->samples; }) | std::ranges::to<std::vector>(), .source = chooser._forwarded, .forwardsLive = chooser.forwards_live.value, .replayProduced = replay.out.streamWriter().position(), .ranges = sinks | std::views::transform([](const CollectingSink* sink) { return sink->range; }) | std::ranges::to<std::vector>(), .simulationProduced = simulationSources | std::views::transform([](const auto* simulated) { return simulated->_nSamplesProduced; }) | std::ranges::to<std::vector>()};
}

} // namespace

const suite<"SourceChooser"> sourceChooserTests = [] {
    "automatic takes live while its newest samples are at most the timeout old, else the replay on the same terms, else the simulation"_test = [] {
        using enum SignalSource;
        struct Row {
            SignalSource                            source;
            std::optional<std::chrono::nanoseconds> sinceLive;
            std::optional<std::chrono::nanoseconds> sinceReplay;
            SignalSource                            forwarded;
        };
        for (const Row row : {Row{automatic, std::nullopt, std::nullopt, simulation}, Row{automatic, 0ns, std::nullopt, live}, Row{automatic, 1s, 0ns, live}, Row{automatic, 1001ms, 0ns, replay}, //
                 Row{automatic, 1001ms, 1s, replay}, Row{automatic, std::nullopt, 1001ms, simulation}, Row{live, std::nullopt, 0ns, live}, Row{replay, 0ns, std::nullopt, replay}, Row{simulation, 0ns, 0ns, simulation}}) {
            expect(row.forwarded == forwardedSource(row.source, row.sinceLive, row.sinceReplay, 1s)) << gr::meta::enumName(row.source).value_or("?") << (row.sinceLive ? row.sinceLive->count() : -1) << (row.sinceReplay ? row.sinceReplay->count() : -1);
        }
    };

    "replay deals the interleaved file to the outputs by its channel count, a third channel beyond the outputs left out"_test = [] {
        const std::vector<float> interleaved{.125f, -.125f, .75f, .25f, -.25f, .875f, .375f, -.375f, 1.f};
        const TemporaryRecording file(3U, interleaved);
        const Forwarded          forwarded = forward(SignalSource::replay, {}, file.folder.path, 3UZ);
        expect(forwarded.source == SignalSource::replay);
        expect(!forwarded.forwardsLive) << "the UI reads whether live is passed on";
        expect(eq(forwarded.ranges[0], .125f * 32767.f) && eq(forwarded.ranges[1], .0625f * 32767.f)) << "each output carries its own channel's range from the file's `scal`";
        expect(std::ranges::equal(forwarded.channels[0] | std::views::take(3), std::vector{.125f, .25f, .375f})) << std::format("{} {}", forwarded.channels[0], forwarded.channels[1]); // the replay loops
        expect(std::ranges::equal(forwarded.channels[1] | std::views::take(3), std::vector{-.125f, -.25f, -.375f}));
    };

    "automatic without live samples forwards the replay"_test = [] {
        const std::vector<float> interleaved{.125f, -.125f, .25f, -.25f};
        const TemporaryRecording file(2U, interleaved);
        const Forwarded          forwarded = forward(SignalSource::automatic, {}, file.folder.path, 2UZ);
        expect(std::ranges::equal(forwarded.channels[0] | std::views::take(2), std::vector{.125f, .25f}));
        expect(std::ranges::equal(forwarded.channels[1] | std::views::take(2), std::vector{-.125f, -.25f}));
    };

    "live forwards each live input to its output and drops the replay"_test = [] {
        const std::vector<float>                interleaved{100.f, -100.f, 200.f, -200.f};
        const TemporaryRecording                file(2U, interleaved);
        const std::array<std::vector<float>, 2> lives{std::vector{1.f, 2.f, 3.f}, std::vector{4.f, 5.f, 6.f}};
        const Forwarded                         forwarded = forward(SignalSource::live, lives, file.folder.path, 3UZ);
        expect(forwarded.forwardsLive);
        expect(std::ranges::equal(forwarded.channels[0], lives[0]));
        expect(std::ranges::equal(forwarded.channels[1], lives[1]));
    };

    "while live is forwarded, neither the simulation nor the replay is drained, so they wait instead of running at the live rate"_test = [] {
        const std::vector<float>                many(200'000UZ, 1.f);
        const std::array<std::vector<float>, 2> lives{many, many};
        const std::array<std::vector<float>, 2> simulations{std::vector<float>(10'000'000UZ, 0.f), std::vector<float>(10'000'000UZ, 0.f)};
        const TemporaryRecording                recording(2U, std::vector<float>(2'000'000UZ, 0.f), 1'000'000U);
        const Forwarded                         forwarded = forward(SignalSource::live, lives, recording.folder.path, many.size() + 1UZ, simulations); // more than live delivers: the full 10 s, in which the replay paces out its samples
        expect(eq(forwarded.channels[0].size(), many.size()) >> fatal);
        for (const gr::Size_t produced : forwarded.simulationProduced) {
            expect(le(produced, static_cast<gr::Size_t>(2UZ * gr::graph::defaultMinBufferSize(true)))) << "the simulation filled its buffer and waited";
        }
        expect(le(forwarded.replayProduced, 2UZ * gr::graph::defaultMinBufferSize(true))) << "the replay, at 1 MS/s for 10 s, filled its buffer and waited";
    };

    "a display that stops reading never holds up the live source: the samples its output has no room for are dropped"_test = [] {
        using enum gr::testing::ProcessFunction;
        constexpr gr::Size_t kLiveSamples = 1'000'000U;
        gr::Graph            graph;
        auto&                chooser = graph.emplaceBlock<SourceChooser<float>>({{"n_channels", gr::Size_t{1U}}, {"source", std::string("live")}});
        auto&                live    = graph.emplaceBlock<gr::testing::TagSource<float, USE_PROCESS_BULK>>({{"n_samples_max", kLiveSamples}, {"mark_tag", false}});
        expect(graph.connect(live, gr::PortDefinition{"out"}, chooser, gr::PortDefinition{"live#0"}).has_value());
        expect(graph.connect(chooser, gr::PortDefinition{"outputs#0"}, graph.emplaceBlock<ThrottledSink>(), gr::PortDefinition{"in"}).has_value());
        gr::scheduler::Simple<> scheduler;
        bool                    delivered = false;
        test::runUntil(scheduler, std::move(graph), [&] { return delivered = live.state() == gr::lifecycle::State::STOPPED; });
        expect(delivered) << "the live source delivered all its samples within 10 s although nothing reads the output";
    };

    "live samples dropped for a slow display are dropped alike on every channel, so the channels stay in step"_test = [] {
        using enum gr::testing::ProcessFunction;
        constexpr gr::Size_t                                                                          kLiveSamples = 1'000'000U;
        gr::Graph                                                                                     graph;
        auto&                                                                                         chooser = graph.emplaceBlock<SourceChooser<float>>({{"n_channels", gr::Size_t{2U}}, {"source", std::string("live")}});
        std::array<gr::testing::TagSource<float, gr::testing::ProcessFunction::USE_PROCESS_BULK>*, 2> lives{};
        for (std::size_t c = 0UZ; c < lives.size(); ++c) {
            lives[c] = &graph.emplaceBlock<gr::testing::TagSource<float, USE_PROCESS_BULK>>({{"n_samples_max", kLiveSamples}, {"mark_tag", false}});
            expect(graph.connect(*lives[c], gr::PortDefinition{"out"}, chooser, gr::PortDefinition{std::format("live#{}", c)}).has_value());
        }
        auto& slow   = graph.emplaceBlock<ThrottledSink>();
        auto& fast   = graph.emplaceBlock<ThrottledSink>();
        slow.perCall = 1000UZ;
        fast.perCall = std::numeric_limits<std::size_t>::max();
        expect(graph.connect(chooser, gr::PortDefinition{"outputs#0"}, slow, gr::PortDefinition{"in"}).has_value());
        expect(graph.connect(chooser, gr::PortDefinition{"outputs#1"}, fast, gr::PortDefinition{"in"}).has_value());
        gr::scheduler::Simple<> scheduler;
        test::runUntil(scheduler, std::move(graph), [&] { return std::ranges::all_of(lives, [](const auto* liveSource) { return liveSource->state() == gr::lifecycle::State::STOPPED; }); });
        const std::size_t common = std::min(slow.samples.size(), fast.samples.size());
        expect(gt(common, 0UZ) >> fatal);
        expect(lt(slow.samples.size(), static_cast<std::size_t>(kLiveSamples))) << "the slow display missed samples";
        expect(std::ranges::equal(slow.samples | std::views::take(common), fast.samples | std::views::take(common))) << "sample k of one channel was taken with sample k of the other";
    };

    "a live device using one of two channels is forwarded, the silent channel is not waited for, however rarely the chooser is called"_test = [](std::chrono::milliseconds callDuration) {
        const std::vector<float> ramp = std::views::iota(0, 1'000) | std::views::transform([](int i) { return .125f * static_cast<float>(i); }) | std::ranges::to<std::vector>();
        const TemporaryRecording file(1U, ramp, 10'000U);
        gr::Graph                graph;
        auto&                    chooser = graph.emplaceBlock<SourceChooser<float>>({{"n_channels", gr::Size_t{2U}}, {"source", std::string("live")}});
        auto&                    device  = graph.emplaceBlock<gr::blocks::fileio::WavSource<float>>(replayOf(file.folder.path)); // delivers for ever, at the recorded pace
        auto&                    sink    = graph.emplaceBlock<CollectingSink>();
        auto&                    silent  = graph.emplaceBlock<CollectingSink>();
        auto&                    busy    = graph.emplaceBlock<BusyNeighbour>();
        auto&                    unused  = graph.emplaceBlock<CollectingSink>();
        busy.callDuration                = callDuration;
        expect(graph.connect(busy, gr::PortDefinition{"out"}, unused, gr::PortDefinition{"in"}).has_value());
        expect(graph.connect(device, gr::PortDefinition{"out"}, chooser, gr::PortDefinition{"live#0"}).has_value());
        expect(graph.connect(chooser, gr::PortDefinition{"outputs#0"}, sink, gr::PortDefinition{"in"}).has_value());
        expect(graph.connect(chooser, gr::PortDefinition{"outputs#1"}, silent, gr::PortDefinition{"in"}).has_value());
        gr::scheduler::Simple<> scheduler;
        test::runUntil(scheduler, std::move(graph), [&] { return sink.count.load(std::memory_order_acquire) >= ramp.size(); });
        expect(ge(sink.samples.size(), ramp.size()) >> fatal) << "within 10 s";
        expect(std::ranges::equal(sink.samples | std::views::take(ramp.size()), ramp)) << "from its first sample on";
        expect(silent.samples.empty()) << "the silent channel sends nothing";
        expect(eq(sink.rate, 10'000.f)) << "the device's sample rate comes with its samples";
    } | std::vector{0ms, DeviceChannels::kSilentAfter + 50ms};

    "simulation forwards each simulation input to its output, with the range the simulation stands for"_test = [] {
        const std::array<std::vector<float>, 2> simulations{std::vector{7.f, 8.f, 9.f}, std::vector{-7.f, -8.f, -9.f}};
        const Forwarded                         forwarded = forward(SignalSource::automatic, {}, std::filesystem::temp_directory_path() / "qa_SourceChooser_no_recordings", 3UZ, simulations);
        expect(forwarded.source == SignalSource::simulation) << "no live and no recording: automatic takes the simulation";
        expect(std::ranges::equal(forwarded.channels[0], simulations[0]));
        expect(std::ranges::equal(forwarded.channels[1], simulations[1]));
        expect(eq(forwarded.ranges[0], 10.f) && eq(forwarded.ranges[1], 10.f)) << "simulation_range";
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
