#ifndef OPENDIGITIZER_BLOCKS_PPG_SOURCE_HPP
#define OPENDIGITIZER_BLOCKS_PPG_SOURCE_HPP

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>

#include <cmath>
#include <cstdint>
#include <numbers>
#include <tuple>

namespace gr::od {

struct PpgSource : gr::Block<PpgSource> {
    using Description = gr::Doc<R""(@brief makes the light levels a pulse oximeter's photodiode sees, one frame per tick of the input clock at its `sample_rate`.

| output     | slot                 |
| ---------- | -------------------- |
| `red`      | the 660 nm LED is on |
| `infrared` | the 940 nm LED is on |
| `dark`     | no LED is on         |

- each LED's light passes tissue and pulsing arterial blood by Beer–Lambert, with the molar extinction ε of oxy- and deoxyhaemoglobin from S. Prahl's compilation;
- equal path lengths make the ratio of their pulsatile to steady parts, red over infrared, ε_red(S) / ε_infrared(S), with ε(S) = S·ε_HbO2 + (1 − S)·ε_Hb and S = `spo2`.)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kPulse, gr::BlockShape::source>;

    struct Extinction { // [1/(cm M)] S. Prahl, "Tabulated molar extinction coefficient for hemoglobin in water", omlc.org/spectra/hemoglobin/summary.html
        double oxygenated;
        double deoxygenated;

        [[nodiscard]] constexpr double at(double saturation) const { return saturation * oxygenated + (1. - saturation) * deoxygenated; }
    };
    static constexpr Extinction kRed{319.6, 3226.56};     // 660 nm
    static constexpr Extinction kInfrared{1214., 693.44}; // 940 nm
    static constexpr double     kHaemoglobin    = 2.3e-3; // [M] 150 g/l over 64 500 g/mol
    static constexpr double     kArterialPath   = .05;    // [cm] at diastole
    static constexpr double     kPulsePath      = .002;   // [cm] added at systole
    static constexpr double     kTissueRed      = .9;     // optical depth of the bloodless tissue
    static constexpr double     kTissueInfrared = .7;

    gr::PortIn<std::uint8_t> in;
    gr::PortOut<float>       red;
    gr::PortOut<float>       infrared;
    gr::PortOut<float>       dark;

    gr::Annotated<float, "SpO2", gr::Unit<"%">, gr::Visible, gr::Doc<"arterial oxygen saturation">, gr::Limits<50.f, 100.f>> spo2        = 97.f;
    gr::Annotated<float, "heart rate", gr::Unit<"1/min">, gr::Visible, gr::Limits<20.f, 240.f>>                              heart_rate  = 72.f;
    gr::SampleRate                                                                                                           sample_rate = 300.f;

    GR_MAKE_REFLECTABLE(PpgSource, in, red, infrared, dark, spo2, heart_rate, sample_rate);

    std::uint64_t _frame = 0U;

    void start() { _frame = 0U; }

    /// the ratio of ratios R = (AC/DC)_red / (AC/DC)_infrared of equal path lengths, for a saturation in [0, 1]
    [[nodiscard]] static constexpr double ratioOfRatios(double saturation) { return kRed.at(saturation) / kInfrared.at(saturation); }

    [[nodiscard]] std::tuple<float, float, float> processOne(std::uint8_t /*tick*/) {
        const double seconds    = static_cast<double>(_frame++) / static_cast<double>(sample_rate.value);
        const double saturation = static_cast<double>(spo2.value) / 100.;
        const double path       = kArterialPath + kPulsePath * (1. + std::sin(2. * std::numbers::pi * static_cast<double>(heart_rate.value) / 60. * seconds)) / 2.;
        const auto   through    = [&](double tissue, const Extinction& extinction) { return static_cast<float>(std::exp(-tissue - std::numbers::ln10 * extinction.at(saturation) * kHaemoglobin * path)); };
        return {through(kTissueRed, kRed), through(kTissueInfrared, kInfrared), 0.f};
    }
};

} // namespace gr::od

#endif // OPENDIGITIZER_BLOCKS_PPG_SOURCE_HPP
