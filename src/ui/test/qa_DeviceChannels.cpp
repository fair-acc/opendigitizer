#include "../blocks/DeviceChannels.hpp"

#include <boost/ut.hpp>

#include <array>
#include <format>
#include <string>
#include <vector>

using namespace boost::ut;
using namespace gr::od;
using namespace std::chrono_literals;

const suite<"DeviceChannels"> tests = [] {
    "channels are read in step, one that is late is waited for, and one silent for longer than kSilentAfter is not"_test = [] {
        struct Call {
            std::chrono::milliseconds    at;
            std::array<std::size_t, 2UZ> available;
            std::size_t                  inStep;
        };
        struct Row {
            std::string       name;
            std::vector<Call> calls;
        };
        for (const Row& row : {
                 Row{"as many as the channel with the fewest", {{0ms, {500UZ, 300UZ}, 300UZ}}},
                 Row{"the second channel comes 50 ms late", {{0ms, {500UZ, 0UZ}, 0UZ}, {50ms, {700UZ, 200UZ}, 200UZ}}},
                 Row{"the second channel never sends", {{0ms, {500UZ, 0UZ}, 0UZ}, {101ms, {900UZ, 0UZ}, 900UZ}, {102ms, {10UZ, 0UZ}, 10UZ}}},
                 Row{"the second channel stops", {{0ms, {5UZ, 5UZ}, 5UZ}, {100ms, {5UZ, 0UZ}, 0UZ}, {101ms, {6UZ, 0UZ}, 6UZ}}},
                 Row{"a silent channel sends again", {{0ms, {5UZ, 0UZ}, 0UZ}, {101ms, {5UZ, 0UZ}, 5UZ}, {110ms, {5UZ, 3UZ}, 3UZ}}},
                 Row{"after a pause of the device all channels are waited for", {{0ms, {5UZ, 0UZ}, 0UZ}, {101ms, {5UZ, 0UZ}, 5UZ}, {102ms, {0UZ, 0UZ}, 0UZ}, {300ms, {5UZ, 0UZ}, 0UZ}}},
             }) {
            DeviceChannels channels;
            for (const Call& call : row.calls) {
                expect(eq(channels.samplesInStep(call.available, DeviceChannels::TimePoint{1h} + call.at), call.inStep)) << std::format("{}, at {}", row.name, call.at);
            }
        }
    };

    "a range is the larger magnitude of its two ends, a missing end counts as 0, and without either the previous range stays"_test = [] {
        const std::string minKey(gr::tag::kSignalMin.key());
        const std::string maxKey(gr::tag::kSignalMax.key());
        expect(eq(rangeIn({{minKey, -5.f}, {maxKey, 3.f}}, 20.f), 5.f));
        expect(eq(rangeIn({{maxKey, 2.f}}, 20.f), 2.f)) << "a range may shrink";
        expect(eq(rangeIn({}, 20.f), 20.f));
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
