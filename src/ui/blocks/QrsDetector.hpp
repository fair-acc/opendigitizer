#ifndef OPENDIGITIZER_BLOCKS_QRS_DETECTOR_HPP
#define OPENDIGITIZER_BLOCKS_QRS_DETECTOR_HPP

#include "Curve.hpp"

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <gnuradio-4.0/DataSet.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <numeric>
#include <optional>
#include <vector>

namespace gr::od {

enum class Rhythm : std::uint32_t { normal = 0U, premature = 1U, afterPause = 2U };

struct QrsDetector : gr::Block<QrsDetector> {
    using Description = gr::Doc<R""(@brief detects QRS complexes by the decision rules of Pan and Tompkins (1985), and sends each beat with its rhythm.

| port         | carries                                                  |
| ------------ | -------------------------------------------------------- |
| `ecg`        | the ECG the beats are cut from                           |
| `filtered`   | the band-passed ECG                                      |
| `integrated` | its squared derivative, integrated over 150 ms           |
| `beat`       | out: the `ecg` around the beat's R peak                  |
| `rhythm`     | out: 0 a normal, 1 a premature beat, 2 one after a pause |

- the rhythm follows the paper's RR limits: premature below 92 %, after a pause above 116 % of the average of the last eight regular RR intervals;
- the first 2 s learn the thresholds.)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kPulse>;

    static constexpr double      kRefractorySeconds  = .2;   // no two QRS complexes closer
    static constexpr double      kTWaveSeconds       = .36;  // a peak this soon after a QRS needs half its slope, else it is a T wave
    static constexpr double      kLearningSeconds    = 2.;   // learning phase 1
    static constexpr double      kIntegrationSeconds = .15;  // the integration window, where a peak's filtered peak and slope lie
    static constexpr double      kRSearchSeconds     = .4;   // before an integrated peak, where its R peak lies
    static constexpr double      kRSearchEndSeconds  = .05;  // ... up to this before it
    static constexpr double      kBeforeRSeconds     = .25;  // of a beat sent
    static constexpr double      kAfterRSeconds      = .45;  // of a beat sent
    static constexpr double      kHistorySeconds     = 4.;   // of the ECG kept, for the R peak of a beat found by search-back
    static constexpr double      kRrLow              = .92;  // of RR AVERAGE2
    static constexpr double      kRrHigh             = 1.16; // of RR AVERAGE2
    static constexpr double      kRrMissed           = 1.66; // of RR AVERAGE2
    static constexpr std::size_t kRrCount            = 8UZ;  // intervals averaged

    gr::PortIn<float>                          ecg;
    gr::PortIn<float>                          filtered;
    gr::PortIn<float>                          integrated;
    gr::PortOut<gr::DataSet<float>, gr::Async> beat;
    gr::PortOut<std::uint32_t, gr::Async>      rhythm;

    gr::SampleRate sample_rate = 200.f;

    GR_MAKE_REFLECTABLE(QrsDetector, ecg, filtered, integrated, beat, rhythm, sample_rate);

    struct Peak {
        std::uint64_t at;         // sample index of the integrated peak
        double        integrated; // PEAKI
        double        filtered;   // PEAKF: the largest |filtered| in the integration window before it
        double        slope;      // the largest |filtered| step there
    };
    struct Level { // running estimates of signal and noise peaks
        double signal = 0.;
        double noise  = 0.;

        [[nodiscard]] double threshold() const { return noise + .25 * (signal - noise); } // THRESHOLD I1, F1; I2 = I1 / 2
    };
    struct PendingBeat {
        std::uint64_t rPeak;
        Rhythm        kind;
    };

    std::vector<float>      _ecgHistory;      // a ring over the sample index
    std::vector<float>      _filteredHistory; // a ring over the sample index
    std::uint64_t           _index = 0U;
    Peak                    _candidate{};
    std::vector<Peak>       _learningPeaks;
    std::optional<Level>    _integratedLevel;
    Level                   _filteredLevel;
    std::deque<double>      _rr;        // [samples] the last kRrCount RR intervals
    std::deque<double>      _regularRr; // [samples] the last kRrCount of them within the RR limits
    std::optional<Peak>     _lastQrs;
    std::uint64_t           _lastR = 0U;
    std::vector<Peak>       _peaksSinceQrs;
    std::deque<PendingBeat> _pending;

    [[nodiscard]] std::size_t samplesOf(double seconds) const { return static_cast<std::size_t>(std::lround(seconds * static_cast<double>(sample_rate.value))); }

    void start() {
        const std::size_t history = samplesOf(kHistorySeconds);
        _ecgHistory.assign(history, 0.f);
        _filteredHistory.assign(history, 0.f);
        _index     = 0U;
        _candidate = {};
        _integratedLevel.reset();
        _learningPeaks.clear();
        _rr.clear();
        _regularRr.clear();
        _lastQrs.reset();
        _peaksSinceQrs.clear();
        _pending.clear();
    }

    gr::work::Status processBulk(gr::InputSpanLike auto& ecgIn, gr::InputSpanLike auto& filteredIn, gr::InputSpanLike auto& integratedIn, gr::OutputSpanLike auto& beats, gr::OutputSpanLike auto& rhythms) {
        const std::size_t nInputs = std::min({ecgIn.size(), filteredIn.size(), integratedIn.size()});
        const std::size_t history = _ecgHistory.size();
        std::size_t       nBeats  = 0UZ;
        std::size_t       nRead   = 0UZ;
        for (; nRead < nInputs && nBeats < std::min(beats.size(), rhythms.size()); ++nRead) { // beats lie a refractory period apart, so a sample completes at most one
            _ecgHistory[_index % history]      = ecgIn[nRead];
            _filteredHistory[_index % history] = filteredIn[nRead];
            const double value                 = static_cast<double>(integratedIn[nRead]);
            if (_index == 0U || value > _candidate.integrated) {
                _candidate = {.at = _index, .integrated = value, .filtered = 0., .slope = 0.};
            }
            if (_index - _candidate.at >= samplesOf(kRefractorySeconds)) { // the signal fell for a refractory period: the candidate is a peak
                decide(measured(_candidate));
                _candidate = {.at = _index, .integrated = value, .filtered = 0., .slope = 0.};
            }
            if (!_pending.empty() && _index >= _pending.front().rPeak + samplesOf(kAfterRSeconds)) {
                beats[nBeats]   = beatAround(_pending.front().rPeak);
                rhythms[nBeats] = static_cast<std::uint32_t>(_pending.front().kind);
                ++nBeats;
                _pending.pop_front();
            }
            ++_index;
        }
        std::ignore = ecgIn.consume(nRead);
        std::ignore = filteredIn.consume(nRead);
        std::ignore = integratedIn.consume(nRead);
        beats.publish(nBeats);
        rhythms.publish(nBeats);
        return nRead == 0UZ && nInputs > 0UZ ? gr::work::Status::INSUFFICIENT_OUTPUT_ITEMS : gr::work::Status::OK;
    }

    [[nodiscard]] Peak measured(Peak peak) const {
        const std::size_t   history = _filteredHistory.size();
        const std::uint64_t from    = peak.at - std::min<std::uint64_t>(peak.at, samplesOf(kIntegrationSeconds));
        for (std::uint64_t at = from; at <= peak.at; ++at) {
            const double value = static_cast<double>(_filteredHistory[at % history]);
            peak.filtered      = std::max(peak.filtered, std::abs(value));
            if (at > from) {
                peak.slope = std::max(peak.slope, std::abs(value - static_cast<double>(_filteredHistory[(at - 1U) % history])));
            }
        }
        return peak;
    }

    [[nodiscard]] std::optional<double> rrAverage2() const { // [samples] RR AVERAGE2; until eight intervals are known their median, so an early first one cannot set the rhythm
        if (_rr.empty()) {
            return std::nullopt;
        }
        if (_rr.size() < kRrCount) {
            std::vector<double> sorted(_rr.begin(), _rr.end());
            std::ranges::sort(sorted);
            const std::size_t middle = sorted.size() / 2UZ;
            return sorted.size() % 2UZ == 1UZ ? sorted[middle] : (sorted[middle - 1UZ] + sorted[middle]) / 2.;
        }
        const std::deque<double>& intervals = _regularRr.empty() ? _rr : _regularRr; // RR AVERAGE1 while none is regular
        return std::reduce(intervals.begin(), intervals.end()) / static_cast<double>(intervals.size());
    }

    void decide(const Peak& peak) {
        if (peak.at < samplesOf(kLearningSeconds)) {
            _learningPeaks.push_back(peak);
            return;
        }
        if (!_integratedLevel) { // learning phase 1 ends: a third of the largest peak is the signal, half the mean the noise
            const auto largest = [&](auto member) { return std::ranges::max(_learningPeaks, {}, member).*member; };
            const auto mean    = [&](auto member) { return std::transform_reduce(_learningPeaks.begin(), _learningPeaks.end(), 0., std::plus{}, [member](const Peak& p) { return p.*member; }) / static_cast<double>(_learningPeaks.size()); };
            if (_learningPeaks.empty()) {
                _learningPeaks.push_back(peak);
            }
            _integratedLevel = Level{.signal = largest(&Peak::integrated) / 3., .noise = mean(&Peak::integrated) / 2.};
            _filteredLevel   = Level{.signal = largest(&Peak::filtered) / 3., .noise = mean(&Peak::filtered) / 2.};
        }
        const std::optional<double> average   = rrAverage2();
        const bool                  isRegular = _rr.size() >= kRrCount && average && std::ranges::all_of(_rr, [&](double rr) { return rr >= kRrLow * *average && rr <= kRrHigh * *average; });
        const double                scale     = isRegular || !average ? 1. : .5; // an irregular rhythm halves the first thresholds
        const double                firstI    = scale * _integratedLevel->threshold();
        const double                firstF    = scale * _filteredLevel.threshold();
        if (_lastQrs && average && static_cast<double>(peak.at - _lastQrs->at) > kRrMissed * *average) { // search back for the largest peak above the second thresholds
            const auto missed = std::ranges::max_element(_peaksSinceQrs, {}, &Peak::integrated);
            if (missed != _peaksSinceQrs.end() && missed->integrated > .5 * firstI && missed->filtered > .5 * firstF) {
                accept(*missed, .25);
            }
        }
        const bool isTWave = _lastQrs && peak.at - _lastQrs->at < samplesOf(kTWaveSeconds) && peak.slope < .5 * _lastQrs->slope;
        if (peak.integrated > firstI && peak.filtered > firstF && !isTWave) {
            accept(peak, .125);
            return;
        }
        _integratedLevel->noise = .125 * peak.integrated + .875 * _integratedLevel->noise;
        _filteredLevel.noise    = .125 * peak.filtered + .875 * _filteredLevel.noise;
        std::erase_if(_peaksSinceQrs, [&](const Peak& earlier) { return peak.at - earlier.at > samplesOf(kHistorySeconds - kRSearchSeconds); }); // its R peak would have left the history
        _peaksSinceQrs.push_back(peak);
    }

    void accept(const Peak& peak, double weight) { // weight: of the new peak in the signal estimate, 0.25 after search-back
        _integratedLevel->signal    = weight * peak.integrated + (1. - weight) * _integratedLevel->signal;
        _filteredLevel.signal       = weight * peak.filtered + (1. - weight) * _filteredLevel.signal;
        const std::size_t   history = _ecgHistory.size();
        const std::uint64_t from    = peak.at - std::min<std::uint64_t>(peak.at, samplesOf(kRSearchSeconds));
        const std::uint64_t to      = peak.at - std::min<std::uint64_t>(peak.at, samplesOf(kRSearchEndSeconds));
        std::uint64_t       rPeak   = from;
        for (std::uint64_t at = from; at <= to; ++at) {
            rPeak = _ecgHistory[at % history] > _ecgHistory[rPeak % history] ? at : rPeak;
        }
        Rhythm kind = Rhythm::normal;
        if (_lastQrs) {
            const double                rr      = static_cast<double>(rPeak - _lastR);
            const std::optional<double> known   = rrAverage2();
            const double                average = known.value_or(rr); // learning phase 2: the first interval is its own average
            kind                                = rr < kRrLow * average ? Rhythm::premature : (rr > kRrHigh * average ? Rhythm::afterPause : Rhythm::normal);
            const auto keepLast                 = [](std::deque<double>& intervals, double interval) {
                intervals.push_back(interval);
                if (intervals.size() > kRrCount) {
                    intervals.pop_front();
                }
            };
            keepLast(_rr, rr);
            if (kind == Rhythm::normal && known) { // the first interval has no rhythm to be regular in
                keepLast(_regularRr, rr);
            } else if (_rr.size() >= kRrCount && std::ranges::none_of(_rr, [&](double interval) { return interval >= kRrLow * average && interval <= kRrHigh * average; })) {
                _regularRr.clear(); // the rate moved: RR AVERAGE2 restarts from RR AVERAGE1
            }
        }
        _pending.push_back({.rPeak = rPeak, .kind = kind});
        _lastQrs = peak;
        _lastR   = rPeak;
        _peaksSinceQrs.clear();
    }

    [[nodiscard]] gr::DataSet<float> beatAround(std::uint64_t rPeak) const {
        const std::size_t       before = samplesOf(kBeforeRSeconds);
        const std::size_t       length = before + samplesOf(kAfterRSeconds) + 1UZ;
        const double            period = 1. / static_cast<double>(sample_rate.value);
        std::pmr::vector<float> seconds(length);
        std::pmr::vector<float> voltages(length);
        for (std::size_t i = 0UZ; i < length; ++i) {
            const std::uint64_t at = rPeak + i - std::min<std::uint64_t>(rPeak + i, before);
            seconds[i]             = static_cast<float>((static_cast<double>(i) - static_cast<double>(before)) * period);
            voltages[i]            = _ecgHistory[at % _ecgHistory.size()];
        }
        return curve<float>({.axis = "time since the R peak", .axisUnit = "s", .signal = "ECG", .quantity = "voltage", .unit = "mV"}, std::move(seconds), std::move(voltages));
    }
};

} // namespace gr::od

#endif // OPENDIGITIZER_BLOCKS_QRS_DETECTOR_HPP
