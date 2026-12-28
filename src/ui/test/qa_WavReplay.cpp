#include "../blocks/WavReplay.hpp"
#include "RunUntil.hpp"
#include "WavFixture.hpp"

#include <boost/ut.hpp>

#include <gnuradio-4.0/Graph.hpp>
#include <gnuradio-4.0/Scheduler.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <mutex>
#include <ranges>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace boost::ut;
using namespace std::chrono_literals;
using gr::od::WavReplay;
using gr::od::test::TemporaryFolder;
using gr::od::test::writeWav;

const std::vector<float> kUnitCount{1.f};

struct FormatAt {
    std::size_t index;
    gr::Size_t  channels;
    float       sampleRate;
};

struct Collector : gr::Block<Collector> {
    gr::PortIn<float> in;
    GR_MAKE_REFLECTABLE(Collector, in);

    std::mutex            guard; // the test's thread reads while the scheduler runs
    std::vector<float>    samples;
    std::vector<FormatAt> formats;

    gr::work::Status processBulk(gr::InputSpanLike auto& input) {
        const std::scoped_lock lock(guard);
        for (const gr::Tag& view : input.rawTags()) {
            const gr::Tag tag = view;
            formats.push_back({samples.size() + (tag.index - input.streamIndex), tag.map.template value_or<gr::Size_t>(std::string(gr::tag::kNumChannels.key()), 0U), tag.map.template value_or<float>(std::string(gr::tag::kSampleRate.key()), 0.f)});
        }
        samples.insert(samples.end(), input.begin(), input.end());
        std::ignore = input.consume(input.size());
        return gr::work::Status::OK;
    }
};

struct Arrived {
    std::vector<float>    samples;
    std::vector<FormatAt> formats;
};

/// the replay never ends by itself: runs until `done` holds on what arrived, which may change the folder, or 10 s passed
template<typename Done>
Arrived replay(const std::filesystem::path& folder, Done done) {
    gr::Graph graph;
    auto&     source    = graph.emplaceBlock<WavReplay<float>>({{"folder", folder.string()}});
    auto*     collector = &graph.emplaceBlock<Collector>();
    expect(graph.connect<"out", "in">(source, *collector).has_value());
    gr::scheduler::Simple<> scheduler;
    gr::od::test::runUntil(scheduler, std::move(graph), [&] {
        const std::scoped_lock lock(collector->guard);
        return done(*collector);
    });
    return {.samples = collector->samples, .formats = collector->formats};
}

} // namespace

const boost::ut::suite<"WavReplay"> tests = [] {
    "each 16-bit count replays times its channel's value in the `scal` chunk, its first sample tagged with its channels and rate"_test = [] {
        const TemporaryFolder    folder;
        const std::vector<float> stored{400.f, -12.5f, -400.f, 7.f, 0.f, 0.f}; // counts 800, -50, -800, 28, 0, 0
        writeWav(folder.path / "a.wav", std::vector{.5f, .25f}, 1000U, stored);
        const Arrived arrived = replay(folder.path, [](const Collector& c) { return c.samples.size() >= 6UZ; });
        expect(std::ranges::equal(arrived.samples | std::views::take(6), stored)) << std::format("{}", arrived.samples);
        expect(!arrived.formats.empty() >> fatal);
        expect(eq(arrived.formats.front().index, 0UZ));
        expect(eq(arrived.formats.front().channels, gr::Size_t{2U}));
        expect(eq(arrived.formats.front().sampleRate, 1000.f));
    };

    "the recordings replay in name order and again, a file added meanwhile joining the next pass, one cut short or not of 16-bit counts skipped"_test = [] {
        const TemporaryFolder folder;
        writeWav(folder.path / "b.wav", kUnitCount, 1000U, std::vector{2.f, 2.f});
        writeWav(folder.path / "a.wav", kUnitCount, 1000U, std::vector{1.f});
        std::ofstream(folder.path / "c.wav", std::ios::binary) << "RIFF....WAVEfmt ";
        writeWav(folder.path / "d.wav", kUnitCount, 1000U, std::vector{9.f});
        {
            std::fstream floats(folder.path / "d.wav", std::ios::binary | std::ios::in | std::ios::out);
            floats.seekp(56); // the format tag
            floats.write("\x03\x00", 2);
        }
        bool          added   = false;
        const Arrived arrived = replay(folder.path, [&](const Collector& c) {
            if (!added && c.samples.size() >= 3UZ) {
                writeWav(folder.path / "ab.wav", kUnitCount, 1000U, std::vector{5.f});
                added = true;
            }
            return std::ranges::count(c.samples, 5.f) >= 1;
        });
        expect(std::ranges::equal(arrived.samples | std::views::take(3), std::vector{1.f, 2.f, 2.f})) << "a before b";
        const auto added5 = std::ranges::find(arrived.samples, 5.f);
        expect((added5 != arrived.samples.end()) >> fatal) << "listed again at the next pass";
        expect(eq(*std::prev(added5), 1.f)) << "ab between a and b";
        expect(std::ranges::all_of(arrived.samples, [](float x) { return x == 1.f || x == 2.f || x == 5.f; })) << std::format("c.wav and d.wav skipped: {}", arrived.samples);
    };

    "a chunk claiming more bytes than the file holds is skipped, and a partial last frame does not stall the replay"_test = [] {
        const TemporaryFolder folder;
        writeWav(folder.path / "a.wav", kUnitCount, 1000U, std::vector{1.f});
        writeWav(folder.path / "e.wav", kUnitCount, 1000U, std::vector{9.f});
        {
            std::fstream corrupt(folder.path / "e.wav", std::ios::binary | std::ios::in | std::ios::out);
            corrupt.seekp(16); // the `fmt ` chunk's size
            corrupt.write("\xff\xff\xff\xff", 4);
        }
        writeWav(folder.path / "f.wav", std::vector{1.f, 1.f}, 1000U, std::vector{7.f, 7.f, 7.f}); // one and a half frames of two channels
        const Arrived arrived = replay(folder.path, [](const Collector& c) { return std::ranges::count(c.samples, 1.f) >= 2; });
        expect(std::ranges::equal(arrived.samples | std::views::take(4), std::vector{1.f, 7.f, 7.f, 1.f})) << std::format("f.wav's whole frame only, then the next pass: {}", arrived.samples);
        expect(eq(std::ranges::count(arrived.samples, 9.f), 0)) << "e.wav skipped";
    };

    "a file of more than 4 GiB replays to its end, and one without room for 64-bit sizes as before"_test = [] {
        const TemporaryFolder       folder;
        const std::vector<float>    countScales(4UZ, 1.f);
        const std::filesystem::path file    = folder.path / "large.wav";
        constexpr std::uint64_t     kFrames = 700'000'001U; // 5.6 GB of 4 channels
        const auto                  header  = gr::od::test::recordingHeader(countScales, 4'000'000U, kFrames * 8U);
        std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
        std::filesystem::resize_file(file, header.size() + kFrames * 8U); // sparse: takes no space
        WavReplay<float> replay;
        replay.folder = folder.path.string();
        expect(replay.openNextFile() >> fatal);
        expect(eq(replay._samplesLeft, kFrames * 4U));

        std::vector<std::uint8_t> plain = gr::od::test::recordingHeader(countScales, 1000U, 16U);
        plain.erase(plain.begin() + 12, plain.begin() + 48); // the `JUNK` chunk
        plain.resize(plain.size() + 16UZ);
        std::ofstream(folder.path / "plain.wav", std::ios::binary).write(reinterpret_cast<const char*>(plain.data()), static_cast<std::streamsize>(plain.size()));
        std::filesystem::remove(file);
        replay.stop();
        replay._nextListing = {};
        expect(replay.openNextFile() >> fatal);
        expect(eq(replay._samplesLeft, std::uint64_t{8U}));
    };

    "an empty folder is waited on until a recording arrives"_test = [] {
        const TemporaryFolder folder;
        const auto            started = std::chrono::steady_clock::now();
        bool                  added   = false;
        const Arrived         arrived = replay(folder.path, [&](const Collector& c) {
            if (!added && std::chrono::steady_clock::now() - started > 300ms) {
                writeWav(folder.path / "late.wav", kUnitCount, 1000U, std::vector{3.f});
                added = true;
            }
            return !c.samples.empty();
        });
        expect(!arrived.samples.empty() >> fatal) << "the source did not end on the empty folder";
        expect(eq(arrived.samples.front(), 3.f));
    };

    "a replay late by up to a second catches up, a later one goes on from now"_test = [] {
        const std::chrono::steady_clock::time_point started{1h};
        struct Row {
            std::chrono::nanoseconds sinceStart;
            std::chrono::nanoseconds sent;
            std::chrono::nanoseconds movedBy;
        };
        for (const Row& row : {Row{10s, 10s, 0s}, Row{10s, 9500ms, 0s}, Row{10s, 9s, 0s}, Row{10s, 4s, 6s}, Row{10s, 11s, 0s}}) {
            expect(gr::od::paceFrom(started, started + row.sinceStart, row.sent) == started + row.movedBy) << std::format("{} after the start with {} sent", row.sinceStart, row.sent);
        }
    };

    "a file whose `scal` chunk holds no positive finite value for a channel is skipped"_test = [] {
        const TemporaryFolder folder;
        for (const auto& [name, scale] : {std::pair{"a.wav", std::numeric_limits<float>::quiet_NaN()}, std::pair{"b.wav", std::numeric_limits<float>::infinity()}, std::pair{"c.wav", -1.f}, std::pair{"d.wav", 0.f}}) {
            writeWav(folder.path / name, std::vector{1.f}, 1000U, std::vector{9.f});
            std::fstream file(folder.path / name, std::ios::binary | std::ios::in | std::ios::out);
            file.seekp(80); // the first value of `scal`
            file.write(reinterpret_cast<const char*>(&scale), sizeof(scale));
        }
        writeWav(folder.path / "e.wav", kUnitCount, 1000U, std::vector{1.f});
        const Arrived arrived = replay(folder.path, [](const Collector& c) { return c.samples.size() >= 2UZ; });
        expect(ge(arrived.samples.size(), 2UZ) && std::ranges::all_of(arrived.samples, [](float x) { return x == 1.f; })) << std::format("{}", arrived.samples);
    };

    "a recording is replayed at its pace, not faster"_test = [] {
        const TemporaryFolder folder;
        writeWav(folder.path / "long.wav", kUnitCount, 1000U, std::vector<float>(10'000UZ, 1.f)); // 10 s
        const auto    started = std::chrono::steady_clock::now();
        const Arrived arrived = replay(folder.path, [&](const Collector&) { return std::chrono::steady_clock::now() - started > 500ms; });
        const double  elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        expect(le(static_cast<double>(arrived.samples.size()), 1000. * elapsed + 1.)) << std::format("{} samples in {:.2f} s at 1 kHz", arrived.samples.size(), elapsed);
        expect(gt(arrived.samples.size(), 200UZ)) << "and not slower than half its pace";
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
