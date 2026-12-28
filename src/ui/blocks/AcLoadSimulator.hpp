#ifndef OPENDIGITIZER_BLOCKS_AC_LOAD_SIMULATOR_HPP
#define OPENDIGITIZER_BLOCKS_AC_LOAD_SIMULATOR_HPP

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/Tag.hpp>
#include <gnuradio-4.0/Tensor.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <expected>
#include <format>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace gr::od {

namespace glyph {
inline constexpr gr::meta::fixed_string kRectifier = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="6 6 36 36" fill="none" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"><path d="M9 39L39 9M10 17q3.25 -6.5 6.5 0q3.25 6.5 6.5 0" stroke="currentColor"/><path d="M25 31.5H38M25 36.5H38" stroke="#1a73e8"/></svg>)svg"; // AC to DC converter (IEC 60617)
} // namespace glyph

template<typename T>
requires std::floating_point<T>
struct AcLoadSimulator : gr::Block<AcLoadSimulator<T>> {
    using Description = gr::Doc<R""(@brief an AC load simulator: the grid side of a three-phase PWM rectifier feeding a magnet through a DC link and a chopper, with drifts and faults to inject

```text
                     ╔═══════════════════════════════════════════ AcLoadSimulator ════════════════════════════════════════════╗
                     ║                chopper          DC link           bridge           boost L sensor grid L   R           ║
                     ║           ┌───────────────────┬────┬────────┬────────┬────────┐                                        ║
                     ║         ┌─┴─┐               ┌─┴─┐  │     ┌──┴──┐  ┌──┴──┐  ┌──┴──┐           ┌·························╟─► current
                     ║         │S7 │               │D8 │ ─┴─ C  │S1 D1│  │S3 D3│  │S5 D5│           ¦   ┌·····················╟─► voltage
                     ║         └─┬─┘ ┌───┐  ┌┐┌┐┌┐ └─┬─┘ ═╤═    └──┬──┘  └──┬──┘  └──┬──┘  ┌┐┌┐┌┐   ¦   ¦  ┌┐┌┐               ║
in ─────────────────►╢··► I(t) a ●───┤ R ├──┘└┘└┘└───● b  │     a' ●────────┼────────┼─────┘└┘└┘└──(A)──●──┘└┘└──┤R├──(~)──┐  ║
                     ║         ┌─┴─┐ └───┘         ┌─┴─┐ ┌┴┐       │        │        │     ┌┐┌┐┌┐          ┌┐┌┐            │  ║
                     ║         │D7 │    magnet     │S8 │ │ │ ESR   │     b' ●────────┼─────┘└┘└┘└──(A)─────┘└┘└──┤R├──(~)──┤N ║
ambientTemperature ·>╢         └─┬─┘               └─┬─┘ └┬┘       │        │        │     ┌┐┌┐┌┐          ┌┐┌┐            │  ║
gateErrors ·········>╢           │                   │    │        │        │     c' ●─────┘└┘└┘└──(A)─────┘└┘└──┤R├──(~)──┘  ║
deviceAgeing ·······>╢           │                   │    │     ┌──┴──┐  ┌──┴──┐  ┌──┴──┐                                     ║
phaseErrors ········>╢           │                   │    │     │S2 D2│  │S4 D4│  │S6 D6│                                     ║
chopperGateErrors ··>╢           │                   │    │     └──┬──┘  └──┬──┘  └──┬──┘                                     ║
                     ║           └───────────────────┴────┴────────┴────────┴────────┘                                        ║
                     ║           phases B and C: tapped as phase A, rows 1 and 2 of the voltage and current tensors           ║
                     ║           I(t): the magnet's current ··································································╟·> magnetCurrent
                     ║           U_ab: the magnet's voltage, averaged over the chopper's pulses ······························╟·> magnetVoltage
                     ╚════════════════════════════════════════════════════════════════════════════════════════════════════════╝
```

- `►` stream, `>` optional: an asynchronous input or a monitoring output; `●` joins, `┼` crosses;
- (~) grid source behind the grid's L and R, (A) current sensor;
- Sk, Dk: IGBT and diode, FS25R12W1T4 data [4]: S1 D1 to S6 D6 are phase A upper, A lower, B upper, …; S7 D7 and D8 S8 the chopper's asymmetric bridge [8], each eight devices in parallel.

| port            | carries                                                                              |
| --------------- | ------------------------------------------------------------------------------------ |
| `in`            | the magnet current asked for [A]                                                     |
| `voltage`       | [3, N], phases A, B, C by N samples: the voltage at the connection point [V]         |
| `current`       | [3, N], as `voltage`: the current drawn from the grid [A]                            |
| `magnetVoltage` | optional: the magnet's voltage R·I + L·dI/dt [V], averaged over the chopper's pulses |
| `magnetCurrent` | optional: the magnet's current [A], following `in` within `rated_power`              |

N varies: a tag starts a new tensor, so `gr::basic::TensorToStreams` with `out` 3 gives each phase as a stream, its tags on their samples.

The magnet draws `magnetVoltage`·`magnetCurrent`; the grid delivers the mean of voltage·current over a mains period, summed over the phases: a fault loads them unequally.

### Model

- **grid**: a source of `grid_voltage` behind `grid_resistance` and `grid_inductance` per phase, by default a three-phase LV connection's 0.24 + j0.15 Ω [9]; the connection point sees u = e − R·i − L·di/dt; there is no mains filter, so its switching lines are far above a real converter's;
- **load**: the magnet draws P = R·I² + L·I·dI/dt, eq. (2) of [1], whose converter is another topology, limited to ±`rated_power`; its current follows `in` without the chopper's ripple, and stays ≥ 0 unless `chopper_switching_frequency` is 0;
- **chopper**: S8 stays on while S7 chops for V ≥ 0, S7 stays off while S8 chops for V < 0, at `chopper_switching_frequency`; it draws I·(s7 + s8 − 1) from the link and makes up the volt-seconds its drops and edges cost over the next period; a missing pulse leaves only the lower states, so the magnet current falls;
- **link**: C·dv/dt = i_bridge − i_chopper − P_switching/v, plus the series resistance's drop; a PI loop holds `dc_link_voltage`, its crossover at 10 Hz, its zero at half of it [10], tuned to the default capacitance [11];
- **control**: a PI loop in the frame turning with the grid, sampled at the carrier's peaks and valleys, draws Î = 2(P + P_loss + P_link)/(3V̂) at unity power factor, P_loss the bridge's and chopper's losses of the last half carrier period, P_link the link voltage loop's; it is tuned to `boost_inductance`, unaware of the grid's; min–max zero-sequence injection and a triangular carrier, from `switching_frequency` without load, lower by `switching_frequency_droop` at rated power, drive the bridge [2];
- **switching**: a bridge IGBT turns on `dead_time` [3], a chopper IGBT its gate error, and either off its turn-off delay late, each edge plus `trigger_jitter`; on-state voltages, turn-off delay and switching energies follow each device's junction temperature [4]; the switching energies are drawn from the link;
- **heat**: each device's losses rise through its four-element thermal model [5] over a heatsink shared by the bridge and the chopper, over `ambient_temperature`.

At start, `production_seed` > 0 draws each bridge device from the datasheet's spread, σ = (max − typ)/3; 0 keeps typical devices.

### Drifts and faults

Each is a setting, and an optional asynchronous input that writes it on arrival, the latest value winning.

| setting               | shape  | rows                                                                                                                                                                                            |
| :-------------------- | :----: | :---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `ambient_temperature` |        | the temperature [°C]                                                                                                                                                                            |
| `gate_errors`         | [2, 6] | per IGBT S1…S6: turn-on timing error [s], added to the dead time (< 0: early);<br>share of its gate pulses missed, 0…1 (1: open; drawing current, its phase loses the half-wave it carries [6]) |
| `device_ageing`       | [4, 6] | per S1/D1…S6/D6, factors on the datasheet value (1: new, 0: ideal):<br>IGBT on-state voltage, diode forward voltage, turn-off delay, thermal resistance (end of life: +5…20 % and +20 % [7])    |
| `phase_errors`        | [3, 3] | per phase A, B, C: boost inductance error and current-sensor gain error, relative, added to 1;<br>current-sensor offset [A]; the sensor errors reach only the controller                        |
| `chopper_gate_errors` | [2, 2] | per IGBT S7, S8: turn-on timing error [s] (< 0: early);<br>share of its gate pulses missed, 0…1 (1: open; the magnet freewheels through the other IGBT and a diode)                             |

### References

- [1] Y. Thurel, "Switched mode four-quadrant power converters," CERN Yellow Report CERN-2015-003, pp. 141–169, 2015, doi:10.5170/CERN-2015-003.141.
- [2] D. G. Holmes, T. A. Lipo, Pulse Width Modulation for Power Converters: Principles and Practice, Wiley-IEEE Press, 2003, doi:10.1109/9780470546284.
- [3] Zhang Xi, "Deadtime calculation for IGBT modules," Infineon Application Note AN2007-04, V1.0, 2007.
- [4] Infineon, "FS25R12W1T4 technical information," rev. 2.1, 2013-10-16.
- [5] Infineon, "Transient thermal measurements and thermal equivalent circuit models," Application Note AN2015-10, v1.2, 2020.
- [6] L. Kou et al., "Fault diagnosis for three-phase PWM rectifier based on deep feedforward network with transient synthetic features," ISA Trans., vol. 101, pp. 399–407, 2020, doi:10.1016/j.isatra.2020.01.023.
- [7] U.-M. Choi, F. Blaabjerg, S. Jørgensen, "Power cycling test methods for reliability assessment of power device modules in respect to temperature stress," IEEE Trans. Power Electron., vol. 33, no. 3, pp. 2531–2551, 2018, doi:10.1109/TPEL.2017.2690500.
- [8] A. Otero-Olavarrieta et al., "Hardware design of a high-current, high step-down ratio Series Capacitor Buck converter prototype for slow-ramped powering of High-Luminosity Large Hadron Collider inner triplet superconducting electromagnets," Appl. Energy, vol. 371, art. 123730, 2024, doi:10.1016/j.apenergy.2024.123730.
- [9] Energy Networks Association, "Voltage fluctuations and the connection of disturbing equipment to transmission systems and distribution networks in the United Kingdom," Engineering Recommendation P28, issue 2, 2019, clause 6.3.2.1 b).
- [10] D. Cittanti, M. Gregorio, E. Bossotto, F. Mandrile, R. Bojoi, "Full digital control and multi-loop tuning of a three-level T-type rectifier for electric vehicle ultra-fast battery chargers," Electronics, vol. 10, no. 12, art. 1453, 2021, doi:10.3390/electronics10121453.
- [11] TDK Electronics, "Film capacitors: capacitors for DC link, series/type B3277*X/Y/Z," datasheet, June 2026, p. 16: B32778Z9706, eight in parallel.
)"">;
    using Icon        = gr::BlockIcon<glyph::kRectifier, gr::BlockShape::source>;
    using Positive    = gr::Limits<std::numeric_limits<float>::min(), std::numeric_limits<float>::max()>;
    using NonNegative = gr::Limits<0.f, std::numeric_limits<float>::max()>;

    struct OverJunction { // a datasheet value, linear between its 25 °C and 150 °C columns
        double at25;
        double at150;

        [[nodiscard]] constexpr double at(double junction) const noexcept { return at25 + (at150 - at25) * (junction - 25.) / 125.; }
    };
    struct OnState {            // v = threshold + slope·|i|, through the table value at 25 A and the curve read at 10 A
        OverJunction threshold; // [V]
        OverJunction slope;     // [Ohm]

        [[nodiscard]] constexpr double voltage(double junction, double conducted) const noexcept { return threshold.at(junction) + slope.at(junction) * std::abs(conducted); }
    };

    static constexpr double kTrackingSeconds           = 2e-3;                        // [s] the magnet current follows its input, so a reset becomes a ramp
    static constexpr double kLoadStepSeconds           = 1e-6;                        // [s] the magnet, the chopper and the link step no more often: 100 steps per chopper period of the default
    static constexpr double kPowerSmoothingSeconds     = 1.5e-3;                      // [s] of the drawn power before the current reference
    static constexpr double kFrequencySmoothingSeconds = 20e-3;                       // [s] of |power| before the switching frequency
    static constexpr double kProportionalSeconds       = .25e-3;                      // [s] the current loop's proportional gain is boost_inductance over this
    static constexpr double kIntegralSeconds           = 5e-3;                        // [s] its integral time, in the frame turning with the grid
    static constexpr double kVoltageLoopCrossover      = 2. * std::numbers::pi * 10.; // [rad/s] of the link voltage loop: a fifth of the grid frequency
    static constexpr double kTunedLinkCapacitance      = 560e-6;                      // [F] the link voltage loop is tuned to it: TDK B3277*X/Y/Z, 2026: eight B32778Z9706, 70 µF, 900 V, 31 A at 10 kHz, ESR 3.8 mΩ

    static constexpr std::size_t kPhases                 = 3UZ;
    static constexpr std::size_t kMaxTensorSamples       = 1024UZ; // N of voltage and current: fits the 4096 samples of an unconnected TensorToStreams output
    static constexpr std::size_t kSwitches               = 6UZ;    // S1…S6: phase A upper, A lower, B upper, …; diode Dk sits across Sk
    static constexpr std::size_t kChopperSwitches        = 2UZ;    // S7 from the positive rail to the magnet, S8 from the magnet to the negative rail; D7, D8 freewheel
    static constexpr double      kChopperParallelDevices = 8.;     // FS25R12W1T4 devices sharing each chopper switch's and diode's current, assumed: 8 × 25 A carry the 167 A rated_power drives through magnet_resistance

    struct Spread {                                   // each device's draw from its datasheet spread, zero for typical devices
        std::array<double, kSwitches> igbtVoltage{};  // [V]
        std::array<double, kSwitches> diodeVoltage{}; // [V]
        std::array<double, kSwitches> igbtThermal{};  // relative
        std::array<double, kSwitches> diodeThermal{}; // relative
    };
    template<std::size_t nDevices>
    struct Devices {                                                 // IGBTs and their diodes
        std::array<std::array<double, 4>, nDevices> igbtRises{};     // [K] over each element of the thermal model
        std::array<std::array<double, 4>, nDevices> diodeRises{};    // [K]
        std::array<double, nDevices>                igbtJunctions{}; // [°C]
        std::array<double, nDevices>                diodeJunctions{};
        std::array<double, nDevices>                igbtEnergies{}; // [J] dissipated in this half carrier period
        std::array<double, nDevices>                diodeEnergies{};
    };

    struct Conduction {        // of an IGBT and the diode across it at their junction temperatures
        double igbtThreshold;  // [V]
        double igbtSlope;      // [Ohm]
        double diodeThreshold; // [V]
        double diodeSlope;     // [Ohm]
        double turnOnDelay;    // [s]
        double turnOffDelay;   // [s]
    };

    static constexpr OnState               kIgbtOnState{.threshold = {.93, .83}, .slope = {.0367, .0567}};                                              // FS25R12W1T4 rev. 2.1: VCE(sat) 1.85/2.25 V at 25 A, output characteristic at 10 A
    static constexpr OnState               kDiodeOnState{.threshold = {1.01, .83}, .slope = {.0297, .0368}};                                            // FS25R12W1T4 rev. 2.1: VF 1.75 V at 25 A, forward characteristic at 10 A
    static constexpr OverJunction          kTurnOffDelay{.18e-6, .29e-6};                                                                               // [s] td(off) at 25 A, 600 V
    static constexpr OverJunction          kTurnOnEnergy{1.90e-3, 2.90e-3};                                                                             // [J] Eon at 25 A, 600 V
    static constexpr OverJunction          kTurnOffEnergy{1.40e-3, 2.20e-3};                                                                            // [J] Eoff at 25 A, 600 V
    static constexpr OverJunction          kRecoveryEnergy{.90e-3, 1.70e-3};                                                                            // [J] Erec at 25 A, 600 V
    static constexpr double                kRatedCurrent = 25.;                                                                                         // [A] of the switching energies, scaled linearly with current and voltage
    static constexpr double                kRatedVoltage = 600.;                                                                                        // [V]
    static constexpr std::array<double, 4> kIgbtThermalResistances{.084, .196, .591, .589};                                                             // [K/W] Foster model junction to heatsink, ZthJH
    static constexpr std::array<double, 4> kDiodeThermalResistances{.15, .323, .739, .588};                                                             // [K/W]
    static constexpr std::array<double, 4> kThermalTimeConstants{5e-4, 5e-3, 5e-2, .2};                                                                 // [s] of both
    static constexpr double                kIgbtVoltageSpread    = (2.25 - 1.85) / 3.;                                                                  // [V] σ of VCE(sat) from its typical and maximum value
    static constexpr double                kDiodeVoltageSpread   = (2.25 - 1.75) / 3.;                                                                  // [V] σ of VF
    static constexpr double                kIgbtThermalSpread    = (.74 - .66) / 3. / std::ranges::fold_left(kIgbtThermalResistances, 0., std::plus{}); // σ of RthJC relative to ZthJH
    static constexpr double                kDiodeThermalSpread   = (1.05 - .95) / 3. / std::ranges::fold_left(kDiodeThermalResistances, 0., std::plus{});
    static constexpr double                kCompensatedJunction  = 125.; // [°C] the controller compensates each edge's turn-off delay as at this junction temperature
    static constexpr double                kMinSamplesPerCarrier = 20.;  // per period of switching_frequency, so the carrier's edges are resolved

    gr::PortIn<T, gr::RequiredSamples<1UZ, kMaxTensorSamples>> in;                 // the magnet current [A]
    gr::PortIn<float, gr::Async, gr::Optional>                 ambientTemperature; // [°C] the latest value becomes ambient_temperature
    gr::TensorPortIn<float, gr::Async, gr::Optional>           gateErrors;         // [2, 6] the latest tensor becomes gate_errors
    gr::TensorPortIn<float, gr::Async, gr::Optional>           deviceAgeing;       // [4, 6] the latest tensor becomes device_ageing
    gr::TensorPortIn<float, gr::Async, gr::Optional>           phaseErrors;        // [3, 3] the latest tensor becomes phase_errors
    gr::TensorPortIn<float, gr::Async, gr::Optional>           chopperGateErrors;  // [2, 2] the latest tensor becomes chopper_gate_errors
    gr::TensorPortOut<T, gr::Async>                            voltage;            // [3, N] of phases A, B, C at the connection point [V]
    gr::TensorPortOut<T, gr::Async>                            current;            // [3, N] drawn from the grid's phases A, B, C [A]
    gr::PortOut<T, gr::Optional>                               magnetVoltage;      // [V] averaged over the chopper's pulses
    gr::PortOut<T, gr::Optional>                               magnetCurrent;      // [A]

    gr::SampleRate                                                                                                                                                                                                                                                                                        sample_rate                 = 1e6f;
    gr::Annotated<float, "grid voltage", Positive, gr::Unit<"V">, gr::Visible, gr::Doc<"of the source behind the grid impedance, phase to neutral, RMS">>                                                                                                                                                 grid_voltage                = 230.f;
    gr::Annotated<float, "grid frequency", gr::Unit<"Hz">, gr::Doc<"of the source">>                                                                                                                                                                                                                      grid_frequency              = 50.f;
    gr::Annotated<float, "grid resistance", NonNegative, gr::Unit<"Ohm">, gr::Doc<"per phase, from the source to the connection point; 0: stiff">>                                                                                                                                                        grid_resistance             = .24f;      // ENA EREC P28 issue 2, 2019, 6.3.2.1 b): 0.24 + j0.15 Ω for three-phase connections
    gr::Annotated<float, "grid inductance", NonNegative, gr::Unit<"H">, gr::Doc<"per phase, from the source to the connection point; 0: stiff">>                                                                                                                                                          grid_inductance             = 4.775e-4f; // j0.15 Ω at 50 Hz
    gr::Annotated<float, "DC link voltage", Positive, gr::Unit<"V">, gr::Doc<"setpoint of the link voltage loop">>                                                                                                                                                                                        dc_link_voltage             = 700.f;
    gr::Annotated<float, "DC link capacitance", gr::Limits<static_cast<float>(kTunedLinkCapacitance) / 5.f, std::numeric_limits<float>::max()>, gr::Unit<"F">, gr::Doc<"across the link, at least a fifth of the default: the link voltage loop, tuned to the default, keeps its crossover below 50 Hz">> dc_link_capacitance         = static_cast<float>(kTunedLinkCapacitance);
    gr::Annotated<float, "DC link series resistance", NonNegative, gr::Unit<"Ohm">, gr::Doc<"of the link capacitor (ESR)">>                                                                                                                                                                               dc_link_series_resistance   = .475e-3f; // the eight capacitors of dc_link_capacitance in parallel
    gr::Annotated<float, "boost inductance", Positive, gr::Unit<"H">, gr::Doc<"per phase, nominal: the controller tunes to it; phase_errors gives each phase its own">>                                                                                                                                   boost_inductance            = 2e-3f;
    gr::Annotated<float, "magnet resistance", gr::Unit<"Ohm">, gr::Doc<"of the load fed from the DC link">>                                                                                                                                                                                               magnet_resistance           = .36f;
    gr::Annotated<float, "magnet inductance", gr::Unit<"H">, gr::Doc<"of the load fed from the DC link">>                                                                                                                                                                                                 magnet_inductance           = 43e-3f;
    gr::Annotated<float, "rated power", Positive, gr::Unit<"W">, gr::Visible, gr::Doc<"the drawn power is limited to ±; at it, the switching frequency is lowest">>                                                                                                                                       rated_power                 = 10e3f;
    gr::Annotated<float, "switching frequency", Positive, gr::Unit<"Hz">, gr::Doc<"of the bridge without load">>                                                                                                                                                                                          switching_frequency         = 11.5e3f;
    gr::Annotated<float, "switching frequency droop", gr::Limits<0.f, .5f>, gr::Doc<"the share by which switching_frequency falls towards rated_power">>                                                                                                                                                  switching_frequency_droop   = .087f;
    gr::Annotated<float, "chopper switching frequency", NonNegative, gr::Unit<"Hz">, gr::Doc<"of the DC/DC; 0: ideal, lossless and without ripple">>                                                                                                                                                      chopper_switching_frequency = 10e3f;   // assumed: near the bridge's, not synchronous with it
    gr::Annotated<float, "dead time", gr::Unit<"s">, gr::Doc<"from one IGBT's turn-off command until the other of its leg turns on; 0: ideal">>                                                                                                                                                           dead_time                   = 2.5e-6f; // Zhang Xi, AN2007-04, Infineon, 2007: 2.5 µs worked example
    gr::Annotated<float, "trigger jitter", gr::Unit<"s">, gr::Doc<"RMS of each gate edge's timing; 0: ideal">>                                                                                                                                                                                            trigger_jitter              = 3e-9f;   // a 100 MHz PWM timer's 10 ns step, uniform: 10 ns/√12
    gr::Annotated<float, "ambient temperature", gr::Unit<"°C">, gr::Visible, gr::Doc<"of the air around the heatsink; also on ambientTemperature">>                                                                                                                                                       ambient_temperature         = 25.f;
    gr::Annotated<float, "heatsink resistance", Positive, gr::Unit<"K/W">, gr::Doc<"heatsink to ambient, shared by the bridge's and the chopper's devices">>                                                                                                                                              heatsink_resistance         = .02f;  // assumed: a forced-air heatsink about 20 K over ambient at the bridge's and chopper's ≈ 1 kW
    gr::Annotated<float, "heatsink time constant", Positive, gr::Unit<"s">, gr::Doc<"of the heatsink's rise over ambient">>                                                                                                                                                                               heatsink_time_constant      = 120.f; // assumed
    gr::Annotated<gr::Size_t, "production seed", gr::Doc<"0: every device typical; otherwise each draws its datasheet spread from this seed, at start">>                                                                                                                                                  production_seed             = 0U;
    gr::Annotated<gr::Tensor<float>, "gate errors", gr::Doc<"[2, 6] per IGBT S1…S6: turn-on timing error [s] added to the dead time (< 0: early); share of gate pulses missed, 0…1 (1: open); also on gateErrors">>                                                                                       gate_errors                 = filled(2UZ, kSwitches, 0.f);
    gr::Annotated<gr::Tensor<float>, "device ageing", gr::Doc<"[4, 6] per S1/D1…S6/D6, factors on the datasheet value (1: new, 0: ideal): IGBT on-state voltage, diode forward voltage, turn-off delay, thermal resistance; also on deviceAgeing">>                                                       device_ageing               = filled(4UZ, kSwitches, 1.f);
    gr::Annotated<gr::Tensor<float>, "phase errors", gr::Doc<"[3, 3] per phase A, B, C: boost inductance error and current-sensor gain error, relative, added to 1; current-sensor offset [A]; also on phaseErrors">>                                                                                     phase_errors                = filled(3UZ, kPhases, 0.f);
    gr::Annotated<gr::Tensor<float>, "chopper gate errors", gr::Doc<"[2, 2] per chopper IGBT S7, S8: turn-on timing error [s] (< 0: early); share of gate pulses missed, 0…1 (1: open); also on chopperGateErrors">>                                                                                      chopper_gate_errors         = filled(2UZ, kChopperSwitches, 0.f);

    GR_MAKE_REFLECTABLE(AcLoadSimulator, in, ambientTemperature, gateErrors, deviceAgeing, phaseErrors, chopperGateErrors, voltage, current, magnetVoltage, magnetCurrent, sample_rate, grid_voltage, grid_frequency, grid_resistance, grid_inductance, dc_link_voltage, dc_link_capacitance, dc_link_series_resistance, boost_inductance, magnet_resistance, magnet_inductance, rated_power, switching_frequency, switching_frequency_droop, chopper_switching_frequency, dead_time, trigger_jitter, ambient_temperature, heatsink_resistance, heatsink_time_constant, production_seed, gate_errors, device_ageing, phase_errors, chopper_gate_errors);

    struct Leg { // how a leg carries its current until its next gate edge or the current's reversal
        std::size_t igbt           = 0UZ;
        std::size_t diode          = 0UZ;
        double      igbtThreshold  = 0.; // [V] weighted with the IGBT's share of the sample
        double      igbtSlope      = 0.; // [Ohm]
        double      diodeThreshold = 0.; // [V] weighted with the diode's share, the rest of the sample
        double      diodeSlope     = 0.; // [Ohm]
        double      drawnRail      = 0.; // -1…1 of half the link voltage, while the current flows into the pole: the lower IGBT or the upper diode conducts
        double      fedRail        = 0.; // while it flows out: the upper IGBT or the lower diode
    };
    struct State {
        double                             magnetCurrent     = 0.; // [A]
        double                             magnetVoltage     = 0.; // [V] that changed the magnet's current in the last sample
        double                             power             = 0.; // [W] smoothed
        double                             powerMagnitude    = 0.; // [W] smoothed |power|, for the switching frequency
        double                             lossPower         = 0.; // [W] the bridge's and the chopper's losses of the last half carrier period, drawn from the grid too
        double                             gridSine          = 0.; // of phase A's angle
        double                             gridCosine        = 1.;
        double                             carrierPhase      = 0.;    // [turns]
        bool                               fallingHalf       = false; // the half carrier period in which the poles fall
        double                             halfPeriodSeconds = 0.;    // [s] elapsed in this half carrier period
        std::array<double, kPhases>        phaseCurrents{};           // [A] of phases A, B, C
        std::array<double, kPhases>        connectionVoltages{};      // [V] of phases A, B, C behind the grid impedance, in the last sample
        double                             referencePeak = 0.;        // [A] of the phase currents, held for a half carrier period
        std::array<double, 2>              integratedError{};         // [A s] of the current, in phase with the grid voltage and in quadrature
        std::array<double, 2>              correction{};              // [V] the current loop's output, held for a half carrier period
        std::array<double, kPhases>        edgeJitter{};              // [s] of each leg's edge in this half carrier period
        std::array<bool, kSwitches>        missed{};                  // the switch's gate pulse of this carrier period is missing
        std::array<Leg, kPhases>           legs{};
        std::size_t                        steadySamplesLeft   = 0UZ;   // for which `legs` holds
        double                             capacitorVoltage    = 0.;    // [V]
        double                             linkVoltage         = 0.;    // [V] at the link's terminals in the last sample, the series resistance's drop included
        double                             linkVoltageIntegral = 0.;    // [V s] of the setpoint minus the sampled link voltage
        double                             linkPower           = 0.;    // [W] the link voltage loop's output, held for a half carrier period
        double                             bridgeEnergy        = 0.;    // [J] from the bridge into the link in this load step
        std::size_t                        loadStepSamplesLeft = 0UZ;   // until the magnet, the chopper and the link step again
        double                             switchingEnergy     = 0.;    // [J] of the bridge's and the chopper's edges in this half carrier period
        double                             switchingPower      = 0.;    // [W] of the last half carrier period's edges, drawn from the link
        double                             chopperPhase        = 0.;    // [turns]
        bool                               chopperFallingHalf  = false; // the half chopper period in which its chopping switch turns off
        std::array<bool, kChopperSwitches> chopperMissed{};             // the chopper switch's gate pulse of this chopper period is missing
        double                             chopperEdgeJitter  = 0.;     // [s] of the chopping switch's edge in this half chopper period
        double                             chopperVoltSeconds = 0.;     // [V s] the magnet voltage asked minus the one the chopper gave: the magnet current loop's integral
        double                             chopperCorrection  = 0.;     // [V] of the volt-seconds owed, made up in this chopper period
        double                             chopperCurrent     = 0.;     // [A] drawn from the link by the chopper in the last sample
        Spread                             spread;
        Devices<kSwitches>                 bridge;
        Devices<kChopperSwitches>          chopper;           // each switch's and diode's devices share its current
        double                             heatsinkRise = 0.; // [K] over ambient
        std::mt19937_64                    random;            // default seed: reproducible runs
    };
    struct Held {                                               // for a half carrier period: settings and junction temperatures act from the next one on
        double                            sampleSeconds   = 0.; // [s]
        double                            loadStepSeconds = 0.; // [s]
        std::size_t                       loadStepSamples = 1UZ;
        double                            gridPeak        = 0.; // [V] phase to neutral
        double                            gridStepSine    = 0.; // of the grid's angle per sample
        double                            gridStepCosine  = 1.;
        double                            switching       = 0.; // [Hz] of the bridge under its load
        std::array<Conduction, kSwitches> conduction{};
        std::array<double, kPhases>       perInductance{};         // [1/H] of the boost inductor and the grid in series
        double                            parallelInductance = 0.; // [H] of the three phases
    };
    State _state;
    Held  _held;

    void start() {
        _state                  = {};
        _state.capacitorVoltage = static_cast<double>(dc_link_voltage.value);
        _state.linkVoltage      = _state.capacitorVoltage;
        const auto atAmbient    = [this](auto& devices) {
            devices.igbtJunctions.fill(static_cast<double>(ambient_temperature.value));
            devices.diodeJunctions.fill(static_cast<double>(ambient_temperature.value));
        };
        atAmbient(_state.bridge);
        atAmbient(_state.chopper);
        if (production_seed.value != 0U) {
            _state.random.seed(production_seed.value);
            std::normal_distribution<double> standardNormal;
            for (std::size_t device = 0UZ; device < kSwitches; ++device) {
                _state.spread.igbtVoltage[device]  = kIgbtVoltageSpread * standardNormal(_state.random);
                _state.spread.diodeVoltage[device] = kDiodeVoltageSpread * standardNormal(_state.random);
                _state.spread.igbtThermal[device]  = kIgbtThermalSpread * standardNormal(_state.random);
                _state.spread.diodeThermal[device] = kDiodeThermalSpread * standardNormal(_state.random);
            }
        }
        renewHeldValues();
    }

    [[nodiscard]] gr::work::Status processBulk(gr::InputSpanLike auto& wantedCurrents, gr::InputSpanLike auto& ambient, gr::InputSpanLike auto& gates, gr::InputSpanLike auto& ageing, gr::InputSpanLike auto& phases, gr::InputSpanLike auto& chopperGates, gr::OutputSpanLike auto& voltages, gr::OutputSpanLike auto& currents, gr::OutputSpanLike auto& magnetVoltages, gr::OutputSpanLike auto& magnetCurrents) {
        const auto takeLatest = [this](auto& values, auto& setting, std::string_view key) { // at once, as the plant reads it; staged as well, so the setting reports it
            if (values.size() == 0UZ) {
                return;
            }
            using Setting = std::remove_cvref_t<decltype(setting.value)>;
            const Setting latest(values[values.size() - 1UZ]);
            std::ignore      = values.consume(values.size());
            Setting previous = std::exchange(setting.value, latest);
            if (const std::optional<std::string> refusal = settingsRefusal()) {
                setting.value = std::move(previous);
                gr::log::warning("{}: {} on its input refused: {}", this->name.value, key, *refusal);
                return;
            }
            std::ignore = this->settings().set({{std::string(key), latest}});
        };
        takeLatest(ambient, ambient_temperature, "ambient_temperature");
        takeLatest(gates, gate_errors, "gate_errors");
        takeLatest(ageing, device_ageing, "device_ageing");
        takeLatest(phases, phase_errors, "phase_errors");
        takeLatest(chopperGates, chopper_gate_errors, "chopper_gate_errors");

        const std::size_t                nFitting = std::min({wantedCurrents.size(), magnetVoltages.size(), magnetCurrents.size()});
        const std::array<std::size_t, 2> extents{kPhases, nFitting};
        const bool                       hasSlots      = nFitting > 0UZ && voltages.size() > 0UZ && currents.size() > 0UZ;
        const auto                       phaseVoltages = hasSlots ? gr::emit(*this, voltages, 0UZ, extents) : std::nullopt;
        const auto                       phaseCurrents = phaseVoltages ? gr::emit(*this, currents, 0UZ, extents) : std::nullopt;
        const std::size_t                n             = phaseCurrents ? nFitting : 0UZ;
        for (std::size_t k = 0UZ; k < n; ++k) {
            step(wantedCurrents[k]);
            for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
                (*phaseVoltages)[phase * n + k] = static_cast<T>(_state.connectionVoltages[phase]);
                (*phaseCurrents)[phase * n + k] = static_cast<T>(_state.phaseCurrents[phase]);
            }
            magnetVoltages[k] = static_cast<T>(_state.magnetVoltage);
            magnetCurrents[k] = static_cast<T>(_state.magnetCurrent);
        }
        const std::size_t nTensors = n > 0UZ ? 1UZ : 0UZ;
        std::ignore                = wantedCurrents.consume(n);
        voltages.publish(nTensors);
        currents.publish(nTensors);
        magnetVoltages.publish(n);
        magnetCurrents.publish(n);
        return n > 0UZ ? gr::work::Status::OK : gr::work::Status::INSUFFICIENT_OUTPUT_ITEMS;
    }

    std::expected<void, gr::Error> settingsChanged(const gr::property_map& /*oldSettings*/, const gr::property_map& /*newSettings*/) {
        if (const std::optional<std::string> refusal = settingsRefusal()) {
            return std::unexpected(gr::Error(*refusal));
        }
        return {};
    }

    [[nodiscard]] std::optional<std::string> settingsRefusal() const {
        const auto wrongShape = [](const gr::Tensor<float>& tensor, std::size_t rows, std::size_t columns) { return tensor.rank() != 2UZ || tensor.extent(0UZ) != rows || tensor.extent(1UZ) != columns; };
        if (wrongShape(gate_errors.value, 2UZ, kSwitches) || wrongShape(device_ageing.value, 4UZ, kSwitches) || wrongShape(phase_errors.value, 3UZ, kPhases) || wrongShape(chopper_gate_errors.value, 2UZ, kChopperSwitches)) {
            return std::format("gate_errors must be [2, 6], device_ageing [4, 6], phase_errors [3, 3] and chopper_gate_errors [2, 2], not {}, {}, {} and {}", gate_errors.value.extents(), device_ageing.value.extents(), phase_errors.value.extents(), chopper_gate_errors.value.extents());
        }
        const float fastestCarrier = std::max(switching_frequency.value, chopper_switching_frequency.value);
        if (!(static_cast<double>(sample_rate.value) >= kMinSamplesPerCarrier * static_cast<double>(fastestCarrier))) {
            return std::format("sample_rate {} Hz must be at least {} × switching_frequency and chopper_switching_frequency, {} Hz", sample_rate.value, kMinSamplesPerCarrier, fastestCarrier);
        }
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            if (!(phase_errors.value[0UZ, phase] > -1.f)) {
                return std::format("phase_errors[0, {}] {} leaves no boost inductance", phase, phase_errors.value[0UZ, phase]);
            }
        }
        const auto missedShareOutside = [](const gr::Tensor<float>& errors) {
            for (std::size_t device = 0UZ; device < errors.extent(1UZ); ++device) {
                if (!(errors[1UZ, device] >= 0.f && errors[1UZ, device] <= 1.f)) {
                    return true;
                }
            }
            return false;
        };
        if (missedShareOutside(gate_errors.value) || missedShareOutside(chopper_gate_errors.value)) {
            return std::string("the shares of missed gate pulses in gate_errors and chopper_gate_errors must be within 0…1");
        }
        return std::nullopt;
    }

    /// one sample: the grid and the bridge; its edges as they come, the load and the link at most once per kLoadStepSeconds, the control once per half carrier period
    void step(T wantedCurrent) noexcept {
        if (_state.loadStepSamplesLeft == 0UZ) {
            _state.loadStepSamplesLeft = _held.loadStepSamples;
            stepLoad(static_cast<double>(wantedCurrent), _held.loadStepSeconds);
        }

        const double dt           = _held.sampleSeconds;
        const double cosineBefore = _state.gridCosine;
        _state.gridCosine         = _state.gridCosine * _held.gridStepCosine - _state.gridSine * _held.gridStepSine;
        _state.gridSine           = _state.gridSine * _held.gridStepCosine + cosineBefore * _held.gridStepSine;
        _state.carrierPhase += _held.switching * dt;
        _state.carrierPhase = _state.carrierPhase >= 1. ? _state.carrierPhase - 1. : _state.carrierPhase;
        _state.halfPeriodSeconds += dt;

        const std::array<double, kPhases> sines     = threePhases(_state.gridSine, _state.gridCosine);
        const bool                        polesFall = _state.carrierPhase >= .5;
        if (_state.steadySamplesLeft == 0UZ || polesFall != _state.fallingHalf) [[unlikely]] {
            stepSwitching(sines, polesFall);
        } else {
            --_state.steadySamplesLeft;
        }

        const double                      halfLink       = .5 * _state.linkVoltage;
        const double                      gridResistance = static_cast<double>(grid_resistance.value);
        const std::array<double, kPhases> before         = _state.phaseCurrents;
        std::array<double, kPhases>       driving{}; // [V] the source behind the grid resistance
        std::array<double, kPhases>       rail{};    // [V] of the switched pole without device drops
        std::array<double, kPhases>       pole{};    // [V]
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            const Leg&   leg       = _state.legs[phase];
            const double i         = before[phase];
            const double magnitude = std::abs(i);
            const double igbtDrop  = leg.igbtThreshold + leg.igbtSlope * magnitude;
            const double diodeDrop = leg.diodeThreshold + leg.diodeSlope * magnitude;
            driving[phase]         = _held.gridPeak * sines[phase] - gridResistance * i;
            rail[phase]            = halfLink * (i > 0. ? leg.drawnRail : leg.fedRail);
            pole[phase]            = rail[phase] + std::copysign(igbtDrop + diodeDrop, i);
            _state.bridge.igbtEnergies[leg.igbt] += igbtDrop * magnitude * dt;
            _state.bridge.diodeEnergies[leg.diode] += diodeDrop * magnitude * dt;
        }
        double weighted = 0.;
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            weighted += (pole[phase] - driving[phase]) * _held.perInductance[phase];
        }
        const double star        = weighted * _held.parallelInductance; // [V] where Σ di/dt = 0: Σ (driving − pole + v)/L = 0
        bool         allKeepSign = true;
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            _state.phaseCurrents[phase] = before[phase] + (driving[phase] - pole[phase] + star) * dt * _held.perInductance[phase];
            allKeepSign                 = allKeepSign && before[phase] * _state.phaseCurrents[phase] > 0.;
        }
        if (!allKeepSign) [[unlikely]] {
            _state.steadySamplesLeft = 0UZ;
            stepZeroCrossing(before, driving, rail, pole);
        }

        const double gridInductancePerSample = static_cast<double>(grid_inductance.value) / dt;
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            _state.bridgeEnergy += .5 * (before[phase] + _state.phaseCurrents[phase]) * rail[phase] * dt;                                // at the switched rails and the sample's mean current
            _state.connectionVoltages[phase] = driving[phase] - gridInductancePerSample * (_state.phaseCurrents[phase] - before[phase]); // the current change applied, held legs included
        }
        if (--_state.loadStepSamplesLeft == 0UZ) {
            const double capacitorCurrent = (_state.bridgeEnergy / _held.loadStepSeconds - _state.switchingPower) / _state.linkVoltage - _state.chopperCurrent;
            _state.capacitorVoltage += capacitorCurrent * _held.loadStepSeconds / static_cast<double>(dc_link_capacitance.value);
            _state.linkVoltage  = _state.capacitorVoltage + static_cast<double>(dc_link_series_resistance.value) * capacitorCurrent;
            _state.bridgeEnergy = 0.;
        }
    }

    /// how each leg conducts from this sample on, and for how many samples: until the next gate edge; a new half carrier period first steps the control
    [[gnu::noinline]] void stepSwitching(const std::array<double, kPhases>& sines, bool polesFall) noexcept {
        const std::array<double, kPhases> cosines = threePhases(_state.gridCosine, -_state.gridSine);
        if (polesFall != _state.fallingHalf) {
            _state.fallingHalf = polesFall;
            stepControl(sines, cosines);
        }

        const double                omega               = 2. * std::numbers::pi * static_cast<double>(grid_frequency.value);
        const double                perHalfLinkSetpoint = 2. / static_cast<double>(dc_link_voltage.value); // the setpoint, not the measured link voltage: its ripple reaches the poles
        const double                inPhase             = (_held.gridPeak + _state.correction[0]) * perHalfLinkSetpoint;
        const double                inQuadrature        = (_state.correction[1] - static_cast<double>(boost_inductance.value) * omega * _state.referencePeak) * perHalfLinkSetpoint;
        std::array<double, kPhases> modulation{};
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            modulation[phase] = inPhase * sines[phase] + inQuadrature * cosines[phase];
        }
        const double zeroSequence = .5 * (std::ranges::min(modulation) + std::ranges::max(modulation)); // min-max injection: D. G. Holmes and T. A. Lipo, PWM for Power Converters, 2003, doi:10.1109/9780470546284

        const double drift         = 1.5 * omega * std::hypot(inPhase, inQuadrature) / (4. * _held.switching); // the references' steepest slope over the triangle's, the zero sequence adding up to half
        double       steadySamples = drift < 1. ? .5 / (_held.switching * _held.sampleSeconds) : 0.;           // no edge left: to the end of the half carrier period
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            const bool        drawn        = _state.phaseCurrents[phase] > 0.;
            const std::size_t upper        = 2UZ * phase;
            const std::size_t lower        = upper + 1UZ;
            const std::size_t acting       = drawn ? lower : upper;
            const std::size_t freewheeling = drawn ? upper : lower;
            const Conduction& igbt         = _held.conduction[acting];
            const Conduction& diode        = _held.conduction[freewheeling];
            const double      delay        = std::max(0., (polesFall == drawn ? igbt.turnOnDelay : igbt.turnOffDelay) + _state.edgeJitter[phase]);
            const double      aboveCarrier = samplesAboveCarrier(modulation[phase] - zeroSequence, _state.carrierPhase, _held.switching, delay, _held.sampleSeconds);
            const double      untilEdge    = polesFall ? aboveCarrier - 1. : -aboveCarrier; // [samples] ≤ -1 once it is over
            if (untilEdge > -1.) {
                steadySamples = std::min(steadySamples, untilEdge / (1. + drift) - 1.);
            }
            const double upperShare = std::clamp(aboveCarrier, 0., 1.); // of this sample, so edges fall between samples
            const double upperGate  = _state.missed[upper] ? 0. : upperShare;
            const double lowerGate  = _state.missed[lower] ? 0. : 1. - upperShare;
            const double igbtShare  = drawn ? lowerGate : upperGate;
            _state.legs[phase]      = {
                     .igbt           = acting,
                     .diode          = freewheeling,
                     .igbtThreshold  = igbtShare * igbt.igbtThreshold,
                     .igbtSlope      = igbtShare * igbt.igbtSlope,
                     .diodeThreshold = (1. - igbtShare) * diode.diodeThreshold,
                     .diodeSlope     = (1. - igbtShare) * diode.diodeSlope,
                     .drawnRail      = 1. - 2. * lowerGate,
                     .fedRail        = 2. * upperGate - 1.,
            };
        }
        _state.steadySamplesLeft = static_cast<std::size_t>(std::max(steadySamples, 0.));
    }

    /// a sample in which a leg carries no current or reverses: open switches hold the one at zero, a missing gate pulse stops the other there
    [[gnu::noinline]] void stepZeroCrossing(const std::array<double, kPhases>& before, const std::array<double, kPhases>& driving, std::array<double, kPhases>& rail, std::array<double, kPhases>& pole) noexcept {
        const auto starPoint = [&](std::size_t without) { // [V] as in `step`, over the conducting legs
            double weighted = 0.;
            double sum      = 0.;
            for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
                if (phase != without) {
                    weighted += (pole[phase] - driving[phase]) * _held.perInductance[phase];
                    sum += _held.perInductance[phase];
                }
            }
            return weighted / sum;
        };
        const double              halfLink = .5 * _state.linkVoltage;
        std::array<bool, kPhases> held{}; // legs at zero current whose open switches keep it there: the pole floats where di/dt = 0
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            if (before[phase] != 0.) {
                continue;
            }
            const double ifDrawn  = halfLink * _state.legs[phase].drawnRail;
            const double ifFed    = halfLink * _state.legs[phase].fedRail;
            const double floating = driving[phase] + starPoint(phase);
            held[phase]           = ifDrawn >= floating && ifFed <= floating;
            pole[phase]           = held[phase] ? floating : (ifDrawn < floating ? ifDrawn : ifFed);
            rail[phase]           = pole[phase];
        }
        const double                star = starPoint(kPhases);
        std::array<double, kPhases> after{};
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            after[phase] = before[phase] + (driving[phase] - pole[phase] + star) * _held.sampleSeconds * _held.perInductance[phase];
            held[phase]  = held[phase] || (before[phase] * after[phase] < 0. && _state.missed[before[phase] > 0. ? 2UZ * phase : 2UZ * phase + 1UZ]); // the other direction needs the IGBT whose pulse is missing
        }
        if (std::ranges::count(held, true) > 1) {
            _state.phaseCurrents = {};
            return;
        }
        double stopped           = 0.; // [A] of a leg held at zero, carried on by the others in proportion to 1/L, so Σ i stays 0
        double freePerInductance = 0.;
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            if (held[phase]) {
                stopped += after[phase];
            } else {
                freePerInductance += _held.perInductance[phase];
            }
        }
        const double stoppedShare = stopped / freePerInductance;
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            _state.phaseCurrents[phase] = held[phase] ? 0. : after[phase] + stoppedShare * _held.perInductance[phase];
        }
    }

    /// the magnet, the chopper and the power they take from the link, over `dt`
    void stepLoad(double wantedCurrent, double dt) noexcept {
        const double                           resistance       = static_cast<double>(magnet_resistance.value);
        const double                           inductance       = static_cast<double>(magnet_inductance.value);
        const double                           rated            = static_cast<double>(rated_power.value);
        const double                           linkSetpoint     = static_cast<double>(dc_link_voltage.value);
        const double                           chopperFrequency = static_cast<double>(chopper_switching_frequency.value);
        const bool                             chopperIdeal     = chopperFrequency == 0.;
        std::uniform_real_distribution<double> uniform;
        std::normal_distribution<double>       standardNormal;

        const double resistive    = resistance * _state.magnetCurrent * _state.magnetCurrent;
        const double tracking     = (wantedCurrent - _state.magnetCurrent) / kTrackingSeconds;
        const double wantedPower  = std::clamp(resistive + inductance * _state.magnetCurrent * tracking, -rated, rated); // P = R·I² + L·I·dI/dt: [1], eq. (2)
        const bool   carries      = std::abs(_state.magnetCurrent) * inductance > 1e-9;
        const double wantedSlope  = carries ? (wantedPower - resistive) / (inductance * _state.magnetCurrent) : tracking; // the converter's rating limits how fast the magnet current changes
        const double dieCurrent   = _state.magnetCurrent / kChopperParallelDevices;
        const auto   chopperIgbt  = [&](std::size_t device) { return kIgbtOnState.voltage(_state.chopper.igbtJunctions[device], dieCurrent); };
        const auto   chopperDiode = [&](std::size_t device) { return kDiodeOnState.voltage(_state.chopper.diodeJunctions[device], dieCurrent); };

        if (!chopperIdeal) {
            _state.chopperPhase = std::fmod(_state.chopperPhase + chopperFrequency * dt, 1.);
        }
        const bool chopperTurnsOff = _state.chopperPhase >= .5;
        const bool chopperEdge     = !chopperIdeal && chopperTurnsOff != _state.chopperFallingHalf;
        if (chopperEdge) {
            if (!chopperTurnsOff) { // a new chopper period: its pulses are drawn, and the volt-seconds owed are made up over it
                for (std::size_t device = 0UZ; device < kChopperSwitches; ++device) {
                    const double missedShare     = entry(chopper_gate_errors.value, 1UZ, device);
                    _state.chopperMissed[device] = missedShare > 0. && uniform(_state.random) < missedShare;
                }
                _state.chopperVoltSeconds = std::clamp(_state.chopperVoltSeconds, -linkSetpoint / chopperFrequency, linkSetpoint / chopperFrequency);
                _state.chopperCorrection  = _state.chopperVoltSeconds * chopperFrequency;
            }
            _state.chopperEdgeJitter  = static_cast<double>(trigger_jitter.value) * standardNormal(_state.random);
            _state.chopperFallingHalf = chopperTurnsOff;
        }
        const auto   chopperStateVoltage = [&](bool on7, bool on8) { return _state.linkVoltage * (static_cast<double>(on7) + static_cast<double>(on8) - 1.) - (on7 ? chopperIgbt(0UZ) : chopperDiode(0UZ)) - (on8 ? chopperIgbt(1UZ) : chopperDiode(1UZ)); };
        const double wantedVoltage       = resistance * _state.magnetCurrent + inductance * wantedSlope;
        const double suppliedVoltage     = chopperIdeal ? wantedVoltage : std::clamp(wantedVoltage, chopperStateVoltage(false, false), chopperStateVoltage(!_state.chopperMissed[0], !_state.chopperMissed[1])); // a missing pulse leaves only the lower states
        const bool   limitedByChopper    = !chopperIdeal && inductance > 0.;
        const double slope               = limitedByChopper ? (suppliedVoltage - resistance * _state.magnetCurrent) / inductance : wantedSlope;
        const double power               = limitedByChopper ? suppliedVoltage * _state.magnetCurrent : wantedPower;
        const double chopperCarried      = std::max(_state.magnetCurrent, 0.); // two quadrants: the chopper carries current towards the magnet only
        const double magnetCurrentBefore = _state.magnetCurrent;
        _state.magnetCurrent             = chopperIdeal ? _state.magnetCurrent + slope * dt : std::max(_state.magnetCurrent + slope * dt, 0.);
        _state.magnetVoltage             = resistance * magnetCurrentBefore + inductance * (_state.magnetCurrent - magnetCurrentBefore) / dt; // the current change applied, the freewheeling at zero included
        _state.power += (power - _state.power) * dt / kPowerSmoothingSeconds;
        _state.powerMagnitude += (std::abs(power) - _state.powerMagnitude) * dt / kFrequencySmoothingSeconds;

        if (chopperIdeal) {
            _state.chopperCurrent = power / _state.linkVoltage;
        } else {
            const double                         duty         = std::clamp((suppliedVoltage + _state.chopperCorrection) / linkSetpoint, -1., 1.);
            const bool                           otherOn      = duty >= 0.;
            const std::size_t                    chopping     = (duty < 0.) != _state.chopperMissed[1] ? 1UZ : 0UZ; // S7 chops for V ≥ 0, S8 for V < 0; the other takes over when S8's pulse is missing
            const double                         choppingDuty = otherOn ? duty : 1. + duty;
            const bool                           conducts     = chopperCarried > 0.;
            std::array<double, kChopperSwitches> conductingShares{};
            for (std::size_t device = 0UZ; device < kChopperSwitches; ++device) {
                if (_state.chopperMissed[device]) {
                    conductingShares[device] = 0.;
                } else if (device != chopping) {
                    conductingShares[device] = otherOn ? 1. : 0.;
                } else if (choppingDuty <= 0. || choppingDuty >= 1.) {
                    conductingShares[device] = choppingDuty >= 1. ? 1. : 0.;
                } else {
                    const double delay       = (chopperTurnsOff ? kTurnOffDelay.at(_state.chopper.igbtJunctions[device]) : entry(chopper_gate_errors.value, 0UZ, device)) + _state.chopperEdgeJitter;
                    conductingShares[device] = std::clamp(samplesAboveCarrier(2. * choppingDuty - 1., _state.chopperPhase, chopperFrequency, delay, dt), 0., 1.);
                }
            }
            if (chopperEdge && conducts && choppingDuty > 0. && choppingDuty < 1. && !_state.chopperMissed[chopping]) {
                const auto [igbt, diode] = edgeEnergy(!chopperTurnsOff, dieCurrent, _state.linkVoltage, _state.chopper.igbtJunctions[chopping], _state.chopper.diodeJunctions[chopping]);
                _state.chopper.igbtEnergies[chopping] += igbt;
                _state.chopper.diodeEnergies[chopping] += diode;
                _state.switchingEnergy += kChopperParallelDevices * (igbt + diode);
            }
            double delivered = _state.linkVoltage * (conductingShares[0] + conductingShares[1] - 1.); // [V] across the magnet
            if (conducts) {
                for (std::size_t device = 0UZ; device < kChopperSwitches; ++device) {
                    const double igbtDrop  = conductingShares[device] * chopperIgbt(device);
                    const double diodeDrop = (1. - conductingShares[device]) * chopperDiode(device);
                    delivered -= igbtDrop + diodeDrop;
                    _state.chopper.igbtEnergies[device] += igbtDrop * dieCurrent * dt;
                    _state.chopper.diodeEnergies[device] += diodeDrop * dieCurrent * dt;
                }
                _state.chopperVoltSeconds += (suppliedVoltage - delivered) * dt;
            }
            _state.chopperCurrent = chopperCarried * (conductingShares[0] + conductingShares[1] - 1.);
        }
    }

    /// at the carrier's peaks and valleys, where the ripple is zero on average: the current and link voltage loops, the edges of the half carrier period that starts, the losses and heat of the one that ends
    void stepControl(const std::array<double, kPhases>& sines, const std::array<double, kPhases>& cosines) noexcept {
        const bool                             polesFall      = _state.fallingHalf;
        const double                           rated          = static_cast<double>(rated_power.value);
        const double                           gridInductance = static_cast<double>(grid_inductance.value);
        const double                           linkSetpoint   = static_cast<double>(dc_link_voltage.value);
        const double                           boost          = static_cast<double>(boost_inductance.value);
        const double                           halfPeriod     = .5 / _held.switching; // [s]
        std::uniform_real_distribution<double> uniform;
        std::normal_distribution<double>       standardNormal;

        _state.referencePeak = 2. * (_state.power + _state.lossPower + _state.linkPower) / (3. * _held.gridPeak); // unity power factor: P = 3/2 · V̂ · Î
        std::array<double, 2> error{};                                                                            // [A] the measured current minus its reference, in phase with the grid voltage and in quadrature
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            const double measured = (1. + entry(phase_errors.value, 1UZ, phase)) * _state.phaseCurrents[phase] + entry(phase_errors.value, 2UZ, phase);
            const double offset   = measured - _state.referencePeak * sines[phase];
            error[0] += 2. / 3. * offset * sines[phase];
            error[1] += 2. / 3. * offset * cosines[phase];
        }
        error[0] += _held.gridPeak / (boost + gridInductance) * .5 * (static_cast<double>(dead_time.value) + kTurnOffDelay.at(kCompensatedJunction)); // the edges come this late on average, so the samples lead mid-ripple, where the current moves at grid over the inductance in series
        for (std::size_t axis = 0UZ; axis < 2UZ; ++axis) {                                                                                            // in the grid's rotating frame, so the fundamental settles without error, dead time included
            _state.correction[axis] = proportionalIntegral(error[axis], _state.integratedError[axis], halfPeriod, boost / kProportionalSeconds, kIntegralSeconds, .5 * linkSetpoint);
        }
        const double linkGain = kTunedLinkCapacitance * linkSetpoint * kVoltageLoopCrossover;                                                                                 // [W/V] the link integrates power: C·V·dv/dt = ΔP
        _state.linkPower      = proportionalIntegral(linkSetpoint - _state.linkVoltage, _state.linkVoltageIntegral, halfPeriod, linkGain, 2. / kVoltageLoopCrossover, rated); // its zero at half the crossover: Cittanti et al., 2021, eq. (32)
        std::ranges::generate(_state.edgeJitter, [&] { return static_cast<double>(trigger_jitter.value) * standardNormal(_state.random); });
        for (std::size_t device = polesFall ? 1UZ : 0UZ; device < kSwitches; device += 2UZ) { // a lower switch's pulse is centred on the carrier's start, an upper one's on its middle
            const double missedShare = entry(gate_errors.value, 1UZ, device);
            _state.missed[device]    = missedShare > 0. && uniform(_state.random) < missedShare;
        }

        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) { // each leg switches once per half carrier period: its acting IGBT turns on or off
            const double i = _state.phaseCurrents[phase];
            if (i == 0.) {
                continue;
            }
            const bool        drawn        = i > 0.;
            const std::size_t acting       = 2UZ * phase + (drawn ? 1UZ : 0UZ);
            const std::size_t freewheeling = 2UZ * phase + (drawn ? 0UZ : 1UZ);
            if (_state.missed[acting]) {
                continue;
            }
            const auto [igbt, diode] = edgeEnergy(polesFall == drawn, std::abs(i), _state.linkVoltage, _state.bridge.igbtJunctions[acting], _state.bridge.diodeJunctions[freewheeling]);
            _state.bridge.igbtEnergies[acting] += igbt;
            _state.bridge.diodeEnergies[freewheeling] += diode;
            _state.switchingEnergy += igbt + diode;
        }
        const double ambientCelsius = static_cast<double>(ambient_temperature.value);
        const auto   heat           = [&](std::array<double, 4>& rises, const std::array<double, 4>& resistances, double energy, double factor) {
            double rise = 0.;
            for (std::size_t element = 0UZ; element < 4UZ; ++element) {
                const double settled = energy / _state.halfPeriodSeconds * resistances[element] * factor;
                rises[element]       = approached(rises[element], settled, _state.halfPeriodSeconds, kThermalTimeConstants[element]); // AN2015-10, Foster model
                rise += rises[element];
            }
            return rise;
        };
        const auto   summed          = [](const auto& energies) { return std::ranges::fold_left(energies, 0., std::plus{}); };
        const double totalEnergy     = summed(_state.bridge.igbtEnergies) + summed(_state.bridge.diodeEnergies) + kChopperParallelDevices * (summed(_state.chopper.igbtEnergies) + summed(_state.chopper.diodeEnergies));
        const double heatsinkSettled = totalEnergy / _state.halfPeriodSeconds * static_cast<double>(heatsink_resistance.value);
        _state.heatsinkRise          = approached(_state.heatsinkRise, heatsinkSettled, _state.halfPeriodSeconds, static_cast<double>(heatsink_time_constant.value));
        _state.lossPower             = totalEnergy / _state.halfPeriodSeconds;
        _state.switchingPower        = _state.switchingEnergy / _state.halfPeriodSeconds;
        for (std::size_t device = 0UZ; device < kSwitches; ++device) {
            _state.bridge.igbtJunctions[device]  = ambientCelsius + _state.heatsinkRise + heat(_state.bridge.igbtRises[device], kIgbtThermalResistances, _state.bridge.igbtEnergies[device], entry(device_ageing.value, 3UZ, device) * (1. + _state.spread.igbtThermal[device]));
            _state.bridge.diodeJunctions[device] = ambientCelsius + _state.heatsinkRise + heat(_state.bridge.diodeRises[device], kDiodeThermalResistances, _state.bridge.diodeEnergies[device], entry(device_ageing.value, 3UZ, device) * (1. + _state.spread.diodeThermal[device]));
        }
        for (std::size_t device = 0UZ; device < kChopperSwitches; ++device) {
            _state.chopper.igbtJunctions[device]  = ambientCelsius + _state.heatsinkRise + heat(_state.chopper.igbtRises[device], kIgbtThermalResistances, _state.chopper.igbtEnergies[device], 1.);
            _state.chopper.diodeJunctions[device] = ambientCelsius + _state.heatsinkRise + heat(_state.chopper.diodeRises[device], kDiodeThermalResistances, _state.chopper.diodeEnergies[device], 1.);
        }
        _state.bridge.igbtEnergies   = {};
        _state.bridge.diodeEnergies  = {};
        _state.chopper.igbtEnergies  = {};
        _state.chopper.diodeEnergies = {};
        _state.switchingEnergy       = 0.;
        _state.halfPeriodSeconds     = 0.;

        const double amplitude = std::hypot(_state.gridSine, _state.gridCosine); // rounding lets the rotated pair drift off the unit circle
        _state.gridSine /= amplitude;
        _state.gridCosine /= amplitude;
        renewHeldValues();
    }

    void renewHeldValues() noexcept {
        const double sampleRate      = static_cast<double>(sample_rate.value);
        const double loadStepSeconds = std::min(kLoadStepSeconds, 1. / (kMinSamplesPerCarrier * static_cast<double>(chopper_switching_frequency.value))); // chopper_switching_frequency 0: kLoadStepSeconds
        const double loadShare       = std::min(_state.powerMagnitude / static_cast<double>(rated_power.value), 1.);
        const double gridStep        = 2. * std::numbers::pi * static_cast<double>(grid_frequency.value) / sampleRate;
        _held.sampleSeconds          = 1. / sampleRate;
        _held.loadStepSamples        = std::max(static_cast<std::size_t>(loadStepSeconds * sampleRate), 1UZ);
        _held.loadStepSeconds        = static_cast<double>(_held.loadStepSamples) * _held.sampleSeconds;
        _held.gridPeak               = std::numbers::sqrt2 * static_cast<double>(grid_voltage.value);
        _held.gridStepSine           = std::sin(gridStep);
        _held.gridStepCosine         = std::cos(gridStep);
        _held.switching              = static_cast<double>(switching_frequency.value) * (1. - static_cast<double>(switching_frequency_droop.value) * loadShare);
        for (std::size_t device = 0UZ; device < kSwitches; ++device) {
            const double igbt        = _state.bridge.igbtJunctions[device];
            const double diode       = _state.bridge.diodeJunctions[device];
            const double igbtAgeing  = entry(device_ageing.value, 0UZ, device);
            const double diodeAgeing = entry(device_ageing.value, 1UZ, device);
            _held.conduction[device] = {
                .igbtThreshold  = igbtAgeing * (kIgbtOnState.threshold.at(igbt) + _state.spread.igbtVoltage[device]),
                .igbtSlope      = igbtAgeing * kIgbtOnState.slope.at(igbt),
                .diodeThreshold = diodeAgeing * (kDiodeOnState.threshold.at(diode) + _state.spread.diodeVoltage[device]),
                .diodeSlope     = diodeAgeing * kDiodeOnState.slope.at(diode),
                .turnOnDelay    = static_cast<double>(dead_time.value) + entry(gate_errors.value, 0UZ, device),
                .turnOffDelay   = entry(device_ageing.value, 2UZ, device) * kTurnOffDelay.at(igbt),
            };
        }
        for (std::size_t phase = 0UZ; phase < kPhases; ++phase) {
            _held.perInductance[phase] = 1. / (static_cast<double>(boost_inductance.value) * (1. + entry(phase_errors.value, 0UZ, phase)) + static_cast<double>(grid_inductance.value));
        }
        _held.parallelInductance = 1. / std::ranges::fold_left(_held.perInductance, 0., std::plus{});
    }

    [[nodiscard]] static double entry(const gr::Tensor<float>& errors, std::size_t row, std::size_t column) noexcept { return static_cast<double>(errors[row, column]); }

    [[nodiscard]] static constexpr std::array<double, kPhases> threePhases(double sine, double cosine) noexcept { // the sine of an angle and of the same 120° and 240° earlier: phases B and C lag A
        constexpr double kSin120 = std::numbers::sqrt3 / 2.;
        return {sine, -.5 * sine - kSin120 * cosine, -.5 * sine + kSin120 * cosine};
    }

    /// [samples] a reference is above the triangular carrier, its edge `delay` seconds late: within 0…1 the gate's share of this sample
    [[nodiscard]] static double samplesAboveCarrier(double reference, double carrierPhase, double frequency, double delay, double sampleSeconds) noexcept {
        const double slope    = 4. * frequency;                                // [1/s] of the triangle
        const double triangle = 4. * std::abs(carrierPhase - .5) - 1.;         // naturally sampled: +1 at the start of a carrier period, -1 halfway
        const double shift    = (carrierPhase >= .5 ? slope : -slope) * delay; // a late edge is the triangle compared against a shifted reference
        return (std::clamp(reference + shift, -1., 1.) - triangle) / (slope * sampleSeconds) + .5;
    }

    struct EdgeEnergy { // [J]
        double igbt;
        double diode;
    };
    [[nodiscard]] static constexpr EdgeEnergy edgeEnergy(bool turnsOn, double current, double voltage, double igbtJunction, double diodeJunction) noexcept { // at turn-on the diode hands its current over
        const double scale = current / kRatedCurrent * voltage / kRatedVoltage;
        return {.igbt = scale * (turnsOn ? kTurnOnEnergy : kTurnOffEnergy).at(igbtJunction), .diode = turnsOn ? scale * kRecoveryEnergy.at(diodeJunction) : 0.};
    }

    /// a PI loop's output; `integral` alone never asks for more than ±`limit`
    [[nodiscard]] static constexpr double proportionalIntegral(double error, double& integral, double seconds, double gain, double integralSeconds, double limit) noexcept {
        const double windupLimit = limit * integralSeconds / gain;
        integral                 = std::clamp(integral + error * seconds, -windupLimit, windupLimit);
        return gain * (error + integral / integralSeconds);
    }

    [[nodiscard]] static double approached(double value, double settled, double seconds, double timeConstant) noexcept { return settled + (value - settled) * std::exp(-seconds / timeConstant); } // first order, exact for a constant input over `seconds`

    [[nodiscard]] static gr::Tensor<float> filled(std::size_t rows, std::size_t columns, float value) {
        gr::Tensor<float> tensor(gr::extents_from, std::array{rows, columns});
        std::ranges::fill(tensor, value);
        return tensor;
    }
};

} // namespace gr::od

#endif // OPENDIGITIZER_BLOCKS_AC_LOAD_SIMULATOR_HPP
