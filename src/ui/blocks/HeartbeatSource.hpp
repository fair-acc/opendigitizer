#ifndef OPENDIGITIZER_BLOCKS_HEARTBEAT_SOURCE_HPP
#define OPENDIGITIZER_BLOCKS_HEARTBEAT_SOURCE_HPP

#include "Curve.hpp"

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <gnuradio-4.0/DataSet.hpp>
#include <gnuradio-4.0/algorithm/rng/Xoshiro256pp.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <numbers>
#include <ranges>
#include <vector>

namespace gr::od {

struct HeartbeatSource : gr::Block<HeartbeatSource> {
    using Description = gr::Doc<R""(@brief makes an ECG with early beats, one sample per tick of the input clock at its `sample_rate`.

| output | carries                                                                                      |
| ------ | -------------------------------------------------------------------------------------------- |
| `ecg`  | the ECG [mV]                                                                                 |
| `rr`   | at each R peak, the RR interval before it [s]                                                |
| `out`  | once the peak's S and T are drawn, the beat, on an axis of seconds since the previous R peak |

A beat comes early with `early_beat_probability`, followed by a compensatory pause.)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kSine, gr::BlockShape::source>;

    struct Wave {         // a P, Q, R, S or T wave of McSharry et al., IEEE TBME 50(3), 2003, Table I
        double angle;     // [rad] relative to the R peak
        double amplitude; // a_i
        double width;     // b_i [rad]
    };
    static constexpr std::array<Wave, 5UZ> kWaves{{{-std::numbers::pi / 3., 1.2, .25}, {-std::numbers::pi / 12., -5., .1}, {0., 30., .1}, {std::numbers::pi / 12., -7.5, .1}, {std::numbers::pi / 2., .75, .4}}};
    static constexpr double                kEarlyFraction = .55; // of the normal RR interval
    static constexpr double                kShownAfterR   = .35; // [s] of the beat after its R peak: S and T

    gr::PortIn<std::uint8_t>                   in;
    gr::PortOut<gr::DataSet<float>, gr::Async> out;
    gr::PortOut<float, gr::Async>              rr;
    gr::PortOut<float>                         ecg;

    gr::Annotated<float, "heart rate", gr::Unit<"1/min">, gr::Visible, gr::Limits<20.f, 240.f>> heart_rate             = 75.f;
    gr::Annotated<float, "early beat probability", gr::Visible, gr::Limits<0.f, 1.f>>           early_beat_probability = .2f;
    gr::Annotated<float, "noise", gr::Unit<"mV">, gr::Doc<"standard deviation, uniform">>       noise                  = .02f;
    gr::SampleRate                                                                              sample_rate            = 250.f;
    gr::Annotated<std::uint64_t, "seed", gr::Doc<"for reproducible beats">>                     seed                   = 42ULL;

    GR_MAKE_REFLECTABLE(HeartbeatSource, in, out, rr, ecg, heart_rate, early_beat_probability, noise, sample_rate, seed);

    gr::rng::Xoshiro256pp   _rng{seed};
    bool                    _pauseDue = false;
    double                  _interval = 0.;  // [s] from the previous R peak to the next
    std::size_t             _sinceR   = 0UZ; // samples drawn since the previous R peak
    std::vector<float>      _trace;          // the ECG since the R peak that opens the oldest beat not yet sent
    std::deque<std::size_t> _closingPeaks;   // where in `_trace` each R peak that closes a beat not yet sent lies

    void start() {
        _rng      = gr::rng::Xoshiro256pp(seed);
        _pauseDue = false;
        _interval = nextInterval();
        _sinceR   = 0UZ;
        _trace.clear();
        _closingPeaks.clear();
    }

    gr::work::Status processBulk(gr::InputSpanLike auto& ticks, gr::OutputSpanLike auto& beats, gr::OutputSpanLike auto& intervals, gr::OutputSpanLike auto& voltages) {
        const double      period      = 1. / static_cast<double>(sample_rate.value);
        const std::size_t shownAfter  = static_cast<std::size_t>(std::lround(kShownAfterR / period));
        const auto        beatOfTrace = [&](std::size_t length) {
            auto seconds       = std::views::iota(0UZ, length) | std::views::transform([period](std::size_t index) { return static_cast<float>(static_cast<double>(index) * period); }) | std::ranges::to<std::pmr::vector<float>>();
            auto beat          = curve<float>({.axis = "time since the previous R peak", .axisUnit = "s", .signal = "ECG", .quantity = "voltage", .unit = "mV"}, std::move(seconds), std::pmr::vector<float>(_trace.begin(), _trace.begin() + static_cast<std::ptrdiff_t>(length)));
            beat.signal_ranges = {{-.5f, 1.2f}}; // the same for every beat, so that a chart's axis stays
            return beat;
        };

        const std::size_t nTicks     = std::min(ticks.size(), voltages.size());
        std::size_t       nBeats     = 0UZ;
        std::size_t       nIntervals = 0UZ;
        std::size_t       nDrawn     = 0UZ;
        for (; nDrawn < nTicks && nBeats < beats.size() && nIntervals < intervals.size(); ++nDrawn) { // a tick closes at most one interval and sends at most one beat
            const double time    = static_cast<double>(_sinceR) * period;
            const double voltage = voltageAt(2. * std::numbers::pi * (time - _interval) / _interval) + std::sqrt(3.) * static_cast<double>(noise.value) * (2. * uniform() - 1.);
            voltages[nDrawn]     = static_cast<float>(voltage);
            _trace.push_back(static_cast<float>(voltage));
            if (++_sinceR >= static_cast<std::size_t>(std::lround(_interval / period))) {
                intervals[nIntervals++] = static_cast<float>(_interval);
                _closingPeaks.push_back(_trace.size());
                _sinceR   = 0UZ;
                _interval = nextInterval();
            }
            if (!_closingPeaks.empty() && _trace.size() >= _closingPeaks.front() + shownAfter) {
                beats[nBeats++]           = beatOfTrace(_trace.size());
                const std::size_t opening = _closingPeaks.front();
                _closingPeaks.pop_front();
                _trace.erase(_trace.begin(), _trace.begin() + static_cast<std::ptrdiff_t>(opening));
                std::ranges::for_each(_closingPeaks, [opening](std::size_t& peak) { peak -= opening; });
            }
        }
        std::ignore = ticks.consume(nDrawn);
        voltages.publish(nDrawn);
        beats.publish(nBeats);
        intervals.publish(nIntervals);
        return nDrawn == 0UZ && nTicks > 0UZ ? gr::work::Status::INSUFFICIENT_OUTPUT_ITEMS : gr::work::Status::OK;
    }

    void settingsChanged(const gr::property_map& oldSettings, const gr::property_map& newSettings) {
        if (gr::settings::changesValue(oldSettings, newSettings, "seed")) {
            _rng = gr::rng::Xoshiro256pp(seed);
        }
    }

    [[nodiscard]] double nextInterval() { // [s] an early beat comes after kEarlyFraction of the normal interval, the beat after it makes up the rest of two
        const double normal  = 60. / static_cast<double>(heart_rate.value);
        const bool   isEarly = !_pauseDue && uniform() < static_cast<double>(early_beat_probability.value);
        const double before  = isEarly ? kEarlyFraction * normal : (_pauseDue ? (2. - kEarlyFraction) * normal : normal);
        _pauseDue            = isEarly;
        return before;
    }

    [[nodiscard]] static double voltageAt(double angle) { // [mV] the model's z integrated over one lap without its relaxation term −(z − z0), scaled so the R wave alone is 1 mV
        constexpr double kPeak = kWaves[2].amplitude * kWaves[2].width * kWaves[2].width;
        double           sum   = 0.;
        for (const Wave& wave : kWaves) {
            const double offset = std::remainder(angle - wave.angle, 2. * std::numbers::pi);
            sum += wave.amplitude * wave.width * wave.width * std::exp(-offset * offset / (2. * wave.width * wave.width));
        }
        return sum / kPeak;
    }

    [[nodiscard]] double uniform() { return static_cast<double>(_rng() >> 11U) * 0x1.0p-53; }
};

} // namespace gr::od

#endif // OPENDIGITIZER_BLOCKS_HEARTBEAT_SOURCE_HPP
