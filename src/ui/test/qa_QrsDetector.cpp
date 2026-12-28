#include "../blocks/HeartbeatSource.hpp"
#include "../blocks/QrsDetector.hpp"

#include <boost/ut.hpp>
#include <gnuradio-4.0/test/GraphFixture.hpp>
#include <gnuradio-4.0/testing/TagMonitors.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <random>
#include <ranges>
#include <vector>

using namespace boost::ut;
using namespace gr::od;

namespace {

constexpr float       kSampleRate = 200.f; // the paper's
constexpr std::size_t kTolerance  = 2UZ;   // samples, 10 ms

struct Ecg {
    std::vector<float>       ecg;
    std::vector<std::size_t> rPeaks; // sample indices
    std::vector<Rhythm>      kinds;
};

[[nodiscard]] Ecg ecgOf(const std::vector<std::size_t>& intervals, double noiseMillivolts, const std::vector<double>& rAmplitudes = {}) { // R peaks `intervals` samples apart, McSharry-shaped, and a tail without one
    Ecg                              out;
    std::mt19937_64                  rng(17U);
    std::normal_distribution<double> noise(0., 1.);
    for (std::size_t beat = 0UZ; beat < intervals.size(); ++beat) {
        const std::size_t interval  = intervals[beat];
        const double      amplitude = (beat < rAmplitudes.size() ? rAmplitudes[beat] : 1.) * (1. + 1e-4 * static_cast<double>(beat)); // the tiny ramp tells clean beats apart by their R value
        for (std::size_t i = 1UZ; i <= interval; ++i) {
            const double angle = 2. * std::numbers::pi * (static_cast<double>(i) - static_cast<double>(interval)) / static_cast<double>(interval);
            out.ecg.push_back(static_cast<float>(amplitude * HeartbeatSource::voltageAt(angle) + noiseMillivolts * noise(rng)));
        }
        out.rPeaks.push_back(out.ecg.size() - 1UZ);
    }
    constexpr std::size_t kTail = 200UZ; // 1 s of the next beat, without its R peak, so the last beat completes its window
    for (std::size_t i = 1UZ; i <= kTail; ++i) {
        const double angle = 2. * std::numbers::pi * (static_cast<double>(i) - static_cast<double>(kTail + 50UZ)) / static_cast<double>(kTail + 50UZ);
        out.ecg.push_back(static_cast<float>(HeartbeatSource::voltageAt(angle) + noiseMillivolts * noise(rng)));
    }
    return out;
}

[[nodiscard]] std::vector<float> convolved(const std::vector<float>& x, const std::vector<float>& taps) { // causal
    std::vector<float> y(x.size(), 0.f);
    for (std::size_t n = 0UZ; n < x.size(); ++n) {
        for (std::size_t k = 0UZ; k < taps.size() && k <= n; ++k) {
            y[n] += taps[k] * x[n - k];
        }
    }
    return y;
}

struct Detected {
    std::vector<gr::DataSet<float>> beats;
    std::vector<std::uint32_t>      rhythms;
};

[[nodiscard]] Detected detect(const std::vector<float>& ecg) { // through the paper's filters at 200 Hz, as the dashboard chains them
    std::vector<float> highPass(33UZ, -1.f / 32.f);
    highPass[32] = 0.f;
    highPass[16] += 1.f;
    const std::vector<float> filtered = convolved(convolved(ecg, {1.f / 36.f, 2.f / 36.f, 3.f / 36.f, 4.f / 36.f, 5.f / 36.f, 6.f / 36.f, 5.f / 36.f, 4.f / 36.f, 3.f / 36.f, 2.f / 36.f, 1.f / 36.f}), highPass);
    std::vector<float>       squared  = convolved(filtered, {2.f * kSampleRate / 8.f, kSampleRate / 8.f, 0.f, -kSampleRate / 8.f, -2.f * kSampleRate / 8.f});
    std::ranges::transform(squared, squared.begin(), [](float x) { return x * x; });
    const std::vector<float> integrated = convolved(squared, std::vector<float>(30UZ, 1.f / 30.f));

    using enum gr::testing::ProcessFunction;
    gr::testing::GraphFixture<> graph;
    const auto                  sourceOf = [&](const std::vector<float>& values) -> auto& { return graph.emplace<gr::testing::TagSource<float, USE_PROCESS_BULK>>({{"values", values}, {"n_samples_max", static_cast<gr::Size_t>(values.size())}, {"mark_tag", false}}); };
    auto&                       detector = graph.emplace<QrsDetector>({{"sample_rate", kSampleRate}});
    auto&                       beatSink = graph.emplace<gr::testing::TagSink<gr::DataSet<float>, USE_PROCESS_BULK>>({{"log_tags", false}});
    auto&                       kindSink = graph.emplace<gr::testing::TagSink<std::uint32_t, USE_PROCESS_BULK>>({{"log_tags", false}});
    expect(graph.connect<"out", "ecg">(sourceOf(ecg), detector).has_value());
    expect(graph.connect<"out", "filtered">(sourceOf(filtered), detector).has_value());
    expect(graph.connect<"out", "integrated">(sourceOf(integrated), detector).has_value());
    expect(graph.connect<"beat", "in">(detector, beatSink).has_value());
    expect(graph.connect<"rhythm", "in">(detector, kindSink).has_value());
    expect(graph.run().has_value() >> fatal);
    return {{beatSink._samples.begin(), beatSink._samples.end()}, {kindSink._samples.begin(), kindSink._samples.end()}};
}

struct Score {
    double                   sensitivity;
    double                   positivePredictivity;
    std::vector<std::size_t> detectedOf; // per true beat, the index of the detected beat, or the beat count when missed
};

[[nodiscard]] Score scoreOf(const Ecg& truth, const std::vector<gr::DataSet<float>>& beats) { // a detected beat matches the true R peak whose ECG it carries at time 0
    std::vector<bool> used(beats.size(), false);
    Score             out{0., 0., std::vector<std::size_t>(truth.rPeaks.size(), beats.size())};
    std::size_t       hits = 0UZ;
    for (std::size_t t = 0UZ; t < truth.rPeaks.size(); ++t) {
        for (std::size_t d = 0UZ; d < beats.size(); ++d) {
            const auto&       beat   = beats[d];
            const std::size_t centre = static_cast<std::size_t>(std::ranges::lower_bound(beat.axis_values[0], -.5f / kSampleRate) - beat.axis_values[0].begin());
            const float       atR    = truth.ecg[truth.rPeaks[t]];
            const bool        isNear = std::ranges::any_of(std::views::iota(centre - std::min(centre, kTolerance), std::min(centre + kTolerance + 1UZ, beat.signal_values.size())), [&](std::size_t i) { return beat.signal_values[i] == atR; });
            if (!used[d] && isNear) {
                used[d]           = true;
                out.detectedOf[t] = d;
                ++hits;
                break;
            }
        }
    }
    out.sensitivity          = static_cast<double>(hits) / static_cast<double>(truth.rPeaks.size());
    out.positivePredictivity = beats.empty() ? 0. : static_cast<double>(hits) / static_cast<double>(beats.size());
    return out;
}

} // namespace

const suite<"QrsDetector"> qrsDetectorTests = [] {
    "on a clean ECG every beat after the 2 s learning phase is found at its R peak"_test = [] {
        const Ecg      truth    = ecgOf(std::vector<std::size_t>(40UZ, 160UZ), 0.);
        const Detected detected = detect(truth.ecg);
        const Score    score    = scoreOf(truth, detected.beats);
        expect(ge(score.sensitivity, 37. / 40.)) << "all but the beats of the learning phase";
        expect(eq(score.positivePredictivity, 1.)) << "no false beat";
        expect(eq(detected.beats.size(), detected.rhythms.size())) << "one rhythm per beat";
    };

    "the rhythm classes are the paper's RR limits, premature below 92 % and after a pause above 116 % of the regular average"_test = [] {
        struct Row {
            std::size_t interval; // [samples] after twelve of 160
            Rhythm      expected;
        };
        for (const Row& row : {Row{147UZ, Rhythm::premature}, Row{148UZ, Rhythm::normal}, Row{185UZ, Rhythm::normal}, Row{186UZ, Rhythm::afterPause}}) {
            std::vector<std::size_t> intervals(12UZ, 160UZ);
            intervals.push_back(row.interval);
            intervals.push_back(160UZ);
            intervals.push_back(160UZ);
            const Ecg         truth    = ecgOf(intervals, 0.);
            const Detected    detected = detect(truth.ecg);
            const Score       score    = scoreOf(truth, detected.beats);
            const std::size_t tested   = score.detectedOf[12UZ];
            expect(lt(tested, detected.rhythms.size()) >> fatal) << std::format("the beat after {} samples is found", row.interval);
            expect(eq(detected.rhythms[tested], static_cast<std::uint32_t>(row.expected))) << std::format("RR {} of 160: {}", row.interval, static_cast<std::uint32_t>(row.expected));
        }
    };

    "early beats with their compensatory pauses are classed premature and after a pause, the others normal, at 0.05 mV noise"_test = [] {
        std::vector<std::size_t> intervals;
        std::vector<Rhythm>      kinds;
        for (std::size_t beat = 0UZ; beat < 120UZ; ++beat) {
            const bool isEarly = beat > 10UZ && beat % 7UZ == 0UZ;
            const bool isPause = beat > 10UZ && beat % 7UZ == 1UZ;
            intervals.push_back(isEarly ? 88UZ : (isPause ? 232UZ : 160UZ)); // 0.55 and 1.45 of 0.8 s
            kinds.push_back(isEarly ? Rhythm::premature : (isPause ? Rhythm::afterPause : Rhythm::normal));
        }
        const Ecg      truth    = ecgOf(intervals, .05);
        const Detected detected = detect(truth.ecg);
        const Score    score    = scoreOf(truth, detected.beats);
        expect(ge(score.sensitivity, .97)) << "all but the learning phase";
        expect(eq(score.positivePredictivity, 1.));
        std::size_t wrong = 0UZ;
        for (std::size_t t = 11UZ; t < truth.rPeaks.size(); ++t) {
            wrong += score.detectedOf[t] < detected.rhythms.size() && detected.rhythms[score.detectedOf[t]] != static_cast<std::uint32_t>(kinds[t]) ? 1UZ : 0UZ;
        }
        expect(eq(wrong, 0UZ)) << "every class after the first ten beats";
    };

    "when the first interval after the learning phase is early, the rhythm still settles: beats after it are classed by their own RR"_test = [] {
        std::vector<std::size_t> intervals{160UZ, 160UZ, 160UZ, 88UZ, 232UZ}; // beats 0 and 1 fall into the learning phase, beat 2 is the first found, beat 3 the first interval
        std::vector<Rhythm>      kinds{Rhythm::normal, Rhythm::normal, Rhythm::normal, Rhythm::premature, Rhythm::afterPause};
        for (std::size_t beat = 5UZ; beat < 60UZ; ++beat) {
            const bool isEarly = beat >= 8UZ && beat % 4UZ == 0UZ;
            const bool isPause = beat >= 8UZ && beat % 4UZ == 1UZ;
            intervals.push_back(isEarly ? 88UZ : (isPause ? 232UZ : 160UZ));
            kinds.push_back(isEarly ? Rhythm::premature : (isPause ? Rhythm::afterPause : Rhythm::normal));
        }
        const Ecg      truth    = ecgOf(intervals, 0.);
        const Detected detected = detect(truth.ecg);
        const Score    score    = scoreOf(truth, detected.beats);
        std::size_t    wrong    = 0UZ;
        for (std::size_t t = 4UZ; t < truth.rPeaks.size(); ++t) {
            wrong += score.detectedOf[t] < detected.rhythms.size() && detected.rhythms[score.detectedOf[t]] != static_cast<std::uint32_t>(kinds[t]) ? 1UZ : 0UZ;
        }
        expect(eq(wrong, 0UZ)) << "every class after the early first interval, which has no rhythm to be measured against";
        expect(eq(score.positivePredictivity, 1.));
    };

    "a regular beat too small for the first threshold is found by search-back after 166 % of the RR average"_test = [] {
        std::vector<double> amplitudes(30UZ, 1.);
        amplitudes[20]          = .45; // its integrated peak (~0.2 of the others) lies between the second and the first threshold
        const Ecg      truth    = ecgOf(std::vector<std::size_t>(30UZ, 160UZ), 0., amplitudes);
        const Detected detected = detect(truth.ecg);
        const Score    score    = scoreOf(truth, detected.beats);
        expect(lt(score.detectedOf[20], detected.beats.size())) << "the small beat";
        expect(eq(score.positivePredictivity, 1.));
    };

    "noise of 0.1 mV misses no beat after the learning phase and keeps positive predictivity above 0.99"_test = [] {
        std::vector<std::size_t> intervals;
        for (std::size_t beat = 0UZ; beat < 150UZ; ++beat) {
            intervals.push_back(beat % 5UZ == 3UZ ? 88UZ : (beat % 5UZ == 4UZ ? 232UZ : 160UZ));
        }
        const Ecg         truth         = ecgOf(intervals, .1);
        const Detected    detected      = detect(truth.ecg);
        const Score       score         = scoreOf(truth, detected.beats);
        const std::size_t learningEnd   = static_cast<std::size_t>(QrsDetector::kLearningSeconds * static_cast<double>(kSampleRate));
        const auto        isMissedLater = [&](std::size_t t) { return truth.rPeaks[t] >= learningEnd && score.detectedOf[t] == detected.beats.size(); };
        const auto        nMissedLater  = std::ranges::count_if(std::views::iota(0UZ, truth.rPeaks.size()), isMissedLater);
        expect(eq(static_cast<std::size_t>(nMissedLater), 0UZ)) << std::format("Se {}", score.sensitivity);
        expect(ge(score.positivePredictivity, .99)) << std::format("+P {}", score.positivePredictivity);
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
