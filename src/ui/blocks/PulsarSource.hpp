#ifndef OPENDIGITIZER_BLOCKS_PULSAR_SOURCE_HPP
#define OPENDIGITIZER_BLOCKS_PULSAR_SOURCE_HPP

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <gnuradio-4.0/algorithm/rng/Xoshiro256pp.hpp>

#include <cmath>
#include <cstdint>
#include <limits>

namespace gr::od {

struct PulsarSource : gr::Block<PulsarSource> {
    using Description = gr::Doc<R""(@brief makes a pulsar's signal, one sample per tick of the input clock.

Each `period` holds:

- a Gaussian pulse of `pulse_amplitude` at `pulse_phase`, `pulse_width` wide;
- uniform `noise`, by default above the pulse;
- with `interference_probability`, a burst of interference of `interference_amplitude` at a random place.)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kPulse, gr::BlockShape::source>;

    static constexpr std::size_t kBurstSamples = 8UZ;

    gr::PortIn<std::uint8_t> in;
    gr::PortOut<float>       out;

    gr::Annotated<gr::Size_t, "period", gr::Unit<"samples">, gr::Visible, gr::Limits<16U, 1U << 20U>>         period                   = 500U;
    gr::Annotated<float, "pulse phase", gr::Doc<"of the period, [0, 1)">, gr::Limits<0.f, 1.f>>               pulse_phase              = .3f;
    gr::Annotated<float, "pulse width", gr::Doc<"standard deviation, of the period">, gr::Limits<1e-4f, .5f>> pulse_width              = .01f;
    gr::Annotated<float, "pulse amplitude", gr::Visible>                                                      pulse_amplitude          = .3f;
    gr::Annotated<float, "noise", gr::Doc<"standard deviation, uniform">>                                     noise                    = 1.f;
    gr::Annotated<float, "interference probability", gr::Visible, gr::Limits<0.f, 1.f>>                       interference_probability = .2f;
    gr::Annotated<float, "interference amplitude">                                                            interference_amplitude   = 8.f;
    gr::Annotated<std::uint64_t, "seed", gr::Doc<"for reproducible noise and interference">>                  seed                     = 42ULL;

    GR_MAKE_REFLECTABLE(PulsarSource, in, out, period, pulse_phase, pulse_width, pulse_amplitude, noise, interference_probability, interference_amplitude, seed);

    gr::rng::Xoshiro256pp _rng{seed};
    std::size_t           _sample     = 0UZ;                                     // within the period
    std::size_t           _burstStart = std::numeric_limits<std::size_t>::max(); // within the period; max: none

    void start() {
        _rng    = gr::rng::Xoshiro256pp(seed);
        _sample = 0UZ;
    }

    [[nodiscard]] float pulseAt(float phase) const { // the noise-free pulse over a period's phase in [0, 1)
        const float offset = (phase - pulse_phase.value) / pulse_width.value;
        return pulse_amplitude.value * std::exp(-.5f * offset * offset);
    }

    [[nodiscard]] float processOne(std::uint8_t /*tick*/) {
        const std::size_t samplesPerPeriod = period.value;
        if (_sample == 0UZ) {
            const bool isHit = _rng.uniform01<float>() < interference_probability.value;
            _burstStart      = isHit ? static_cast<std::size_t>(_rng.uniform01<float>() * static_cast<float>(samplesPerPeriod - kBurstSamples)) : std::numeric_limits<std::size_t>::max();
        }
        const bool  inBurst      = _sample >= _burstStart && _sample < _burstStart + kBurstSamples;
        const float interference = inBurst ? ((_sample - _burstStart) % 2UZ == 0UZ ? interference_amplitude.value : -interference_amplitude.value) : 0.f;
        const float value        = pulseAt(static_cast<float>(_sample) / static_cast<float>(samplesPerPeriod)) + interference + std::sqrt(3.f) * noise.value * _rng.uniformM11<float>();
        _sample                  = (_sample + 1UZ) % samplesPerPeriod;
        return value;
    }

    void settingsChanged(const gr::property_map& oldSettings, const gr::property_map& newSettings) {
        if (gr::settings::changesValue(oldSettings, newSettings, "seed")) {
            _rng = gr::rng::Xoshiro256pp(seed);
        }
        if (newSettings.contains("period")) {
            _sample = 0UZ;
        }
    }
};

} // namespace gr::od

#endif
