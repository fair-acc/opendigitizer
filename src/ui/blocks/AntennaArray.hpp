#ifndef OPENDIGITIZER_BLOCKS_ANTENNA_ARRAY_HPP
#define OPENDIGITIZER_BLOCKS_ANTENNA_ARRAY_HPP

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <gnuradio-4.0/algorithm/rng/Xoshiro256pp.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <ranges>
#include <span>
#include <vector>

namespace gr::od {

[[nodiscard]] inline float patternGain(float offsetDegrees, float exponent) { // amplitude of a cos^n element pattern; 0 behind the antenna
    if (std::abs(offsetDegrees) >= 90.f) {
        return 0.f;
    }
    return std::pow(std::cos(offsetDegrees * std::numbers::pi_v<float> / 180.f), exponent);
}

struct AntennaArray : gr::Block<AntennaArray> {
    using Description = gr::Doc<R""(@brief an antenna array: receives a transmitted signal on `n_antennas` antennas, `antenna_spacing` apart and centred on bearing 0.

Each output is the sum of:

- the signal times the antenna's pattern gain towards `transmitter_bearing`: cos^n of the angle off its axis, n = `pattern_exponent`, and 0 behind it;
- the antenna's own `noise`.)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kAntennaRx, gr::BlockShape::splitting>;

    gr::PortIn<float>               in;
    std::vector<gr::PortOut<float>> out{3UZ};

    gr::Annotated<gr::Size_t, "n antennas", gr::Visible, gr::Limits<1U, 32U>>                            n_antennas          = 3U;
    gr::Annotated<float, "antenna spacing", gr::Unit<"deg">, gr::Doc<"bearing between neighbours">>      antenna_spacing     = 60.f;
    gr::Annotated<float, "pattern exponent", gr::Doc<"n of the cos^n pattern: larger is narrower">>      pattern_exponent    = 4.f;
    gr::Annotated<float, "transmitter bearing", gr::Unit<"deg">, gr::Visible, gr::Limits<-180.f, 180.f>> transmitter_bearing = 0.f;
    gr::Annotated<float, "noise", gr::Doc<"standard deviation, uniform">>                                noise               = .05f;
    gr::Annotated<std::uint64_t, "seed", gr::Doc<"for reproducible noise">>                              seed                = 42ULL;

    GR_MAKE_REFLECTABLE(AntennaArray, in, out, n_antennas, antenna_spacing, pattern_exponent, transmitter_bearing, noise, seed);

    gr::rng::Xoshiro256pp _rng{seed};

    void start() { _rng = gr::rng::Xoshiro256pp(seed); }

    template<gr::OutputSpanLike TOutputSpan>
    gr::work::Status processBulk(gr::InputSpanLike auto& signal, std::span<TOutputSpan>& antennas) {
        const std::size_t n              = std::min(signal.size(), std::ranges::min(antennas | std::views::transform([](const auto& antenna) { return antenna.size(); })));
        const float       centre         = .5f * static_cast<float>(antennas.size() - 1UZ);
        const float       noiseAmplitude = std::sqrt(3.f) * noise.value;
        for (const auto [k, antenna] : std::views::zip(std::views::iota(0UZ), antennas)) {
            const float bearing = (static_cast<float>(k) - centre) * antenna_spacing.value;
            const float gain    = patternGain(transmitter_bearing.value - bearing, pattern_exponent.value);
            for (std::size_t i = 0UZ; i < n; ++i) {
                antenna[i] = gain * signal[i] + noiseAmplitude * _rng.uniformM11<float>();
            }
            antenna.publish(n);
        }
        std::ignore = signal.consume(n);
        return gr::work::Status::OK;
    }

    void settingsChanged(const gr::property_map& oldSettings, const gr::property_map& newSettings) {
        if (newSettings.contains("n_antennas")) {
            out.resize(n_antennas.value);
        }
        if (gr::settings::changesValue(oldSettings, newSettings, "seed")) {
            _rng = gr::rng::Xoshiro256pp(seed);
        }
    }
};

} // namespace gr::od

#endif
