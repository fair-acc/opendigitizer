#include <boost/ut.hpp>

#include "../blocks/AcLoadSimulator.hpp"

#include <gnuradio-4.0/Graph.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/basic/StreamToTensor.hpp>
#include <gnuradio-4.0/testing/NullSources.hpp>
#include <gnuradio-4.0/testing/TagMonitors.hpp>
#include <gnuradio-4.0/testing/TensorSource.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <numeric>
#include <ranges>
#include <span>
#include <vector>

namespace {

using Simulator = gr::od::AcLoadSimulator<float>;

struct Trace {
    std::vector<double>                voltage;
    std::vector<double>                current;
    std::array<std::vector<double>, 3> phases;  // A, B, C
    std::vector<double>                link;    // [V] at the DC link's terminals
    std::vector<double>                chopper; // [A] drawn from the link by the chopper
    std::vector<double>                magnet;  // [A]
    std::vector<double>                losses;  // [W] of the bridge and the chopper, as last accounted
    std::vector<bool>                  missed;  // S7's gate pulse of the chopper period is missing
};

Trace run(Simulator& simulator, double magnetCurrent, double seconds) {
    const auto n = static_cast<std::size_t>(seconds * static_cast<double>(simulator.sample_rate.value));
    Trace      trace;
    trace.voltage.reserve(n);
    trace.current.reserve(n);
    for (std::size_t i = 0UZ; i < n; ++i) {
        simulator.step(static_cast<float>(magnetCurrent));
        trace.voltage.push_back(simulator._state.connectionVoltages[0]);
        trace.current.push_back(simulator._state.phaseCurrents[0]);
        for (std::size_t phase = 0UZ; phase < 3UZ; ++phase) {
            trace.phases[phase].push_back(simulator._state.phaseCurrents[phase]);
        }
        trace.link.push_back(simulator._state.linkVoltage);
        trace.chopper.push_back(simulator._state.chopperCurrent);
        trace.magnet.push_back(simulator._state.magnetCurrent);
        trace.losses.push_back(simulator._state.lossPower);
        trace.missed.push_back(simulator._state.chopperMissed[0]);
    }
    return trace;
}

double threePhasePower(const Trace& trace) { // over the whole trace, which spans whole mains periods
    double sum = 0.;
    for (std::size_t i = 0UZ; i < trace.voltage.size(); ++i) {
        sum += trace.voltage[i] * trace.current[i];
    }
    return 3. * sum / static_cast<double>(trace.voltage.size());
}

double mean(const std::vector<double>& signal) { return std::ranges::fold_left(signal, 0., std::plus{}) / static_cast<double>(signal.size()); }

std::complex<double> windowedPhasorAt(const std::vector<double>& signal, double sampleRate, double frequency) { // a Hann-windowed DFT: lines not coherent with the trace leak little
    std::complex<double>       sum{};
    const std::complex<double> rotation = std::polar(1., -2. * std::numbers::pi * frequency / sampleRate);
    std::complex<double>       phasor{1., 0.};
    const auto                 n = signal.size();
    for (std::size_t i = 0UZ; i < n; ++i) {
        const double window = .5 - .5 * std::cos(2. * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n - 1UZ));
        sum += window * signal[i] * phasor;
        phasor *= rotation;
    }
    return 4. * sum / static_cast<double>(n);
}

double strongestLine(const std::vector<double>& signal, double sampleRate, double fromHz, double toHz, double stepHz) {
    double bestFrequency = fromHz;
    double bestMagnitude = -1.;
    for (double frequency = fromHz; frequency <= toHz; frequency += stepHz) {
        if (const double magnitude = std::abs(windowedPhasorAt(signal, sampleRate, frequency)); magnitude > bestMagnitude) {
            bestMagnitude = magnitude;
            bestFrequency = frequency;
        }
    }
    return bestFrequency;
}

std::complex<double> phasorAt(const std::vector<double>& signal, double sampleRate, double frequency) { // a rectangular DFT, exact for a trace of whole periods
    std::complex<double>       sum{};
    const std::complex<double> rotation = std::polar(1., -2. * std::numbers::pi * frequency / sampleRate);
    std::complex<double>       phasor{1., 0.};
    for (const double value : signal) {
        sum += value * phasor;
        phasor *= rotation;
    }
    return 2. * sum / static_cast<double>(signal.size());
}

double amplitudeAt(const std::vector<double>& signal, double sampleRate, double frequency) { return std::abs(phasorAt(signal, sampleRate, frequency)); }

void makeStiffGridIdealDcSide(Simulator& simulator) { // the source at the connection point, a link too large to move, a lossless DC/DC without ripple
    simulator.grid_resistance             = 0.f;
    simulator.grid_inductance             = 0.f;
    simulator.dc_link_capacitance         = 1e3f; // the link voltage loop, tuned to 560 µF, stays ≈ 2·10⁶ times slower
    simulator.dc_link_series_resistance   = 0.f;
    simulator.chopper_switching_frequency = 0.f;
}

void makeIdeal(Simulator& simulator) { // no dead time, no jitter, no on-state voltage, no turn-off delay, junctions at the heatsink
    makeStiffGridIdealDcSide(simulator);
    simulator.dead_time      = 0.f;
    simulator.trigger_jitter = 0.f;
    simulator.device_ageing  = Simulator::filled(4UZ, 6UZ, 0.f);
}

double switchingFrequency(double power) { return 11.5e3 * (1. - .087 * power / 10e3); } // [Hz] below the no-load frequency by the droop at the drawn power

constexpr double kFlatTopCurrent   = 160.; // [A] R·I² = 9.216 kW with the default 0.36 Ω
constexpr double kDcLink           = 700.; // [V] default
constexpr double kBoost            = 2e-3; // [H] default
constexpr double kGridPeak         = 230. * std::numbers::sqrt2;
const double     kFlatTopPower     = .36 * kFlatTopCurrent * kFlatTopCurrent;
const double     kFlatTopSwitching = switchingFrequency(kFlatTopPower);
const double     kFlatTopPeak      = 2. * kFlatTopPower / (3. * kGridPeak); // [A] of each phase current at unity power factor
const double     kOmega            = 2. * std::numbers::pi * 50.;
const double     kGain             = kBoost / Simulator::kProportionalSeconds; // [Ohm] the current loop's proportional gain
const double     kIntegralGain     = kGain / Simulator::kIntegralSeconds;      // [Ohm/s]

bool withinRippleBand(double measured, double expected) { // the ripple crossing zero near each current zero shortens the error voltage's switched band: −5 to −20 %, less at a higher carrier frequency
    return measured >= .75 * expected - .005 && measured <= 1.1 * expected + .005;
}

double switchingLosses(double power, double peak, double junction) { // [W] each IGBT switches in one half-wave: ⟨|i|⟩ = Î/π over the period
    const double energies = Simulator::kTurnOnEnergy.at(junction) + Simulator::kTurnOffEnergy.at(junction) + Simulator::kRecoveryEnergy.at(junction);
    return 6. * switchingFrequency(power) * energies * (peak / std::numbers::pi) / Simulator::kRatedCurrent * kDcLink / Simulator::kRatedVoltage;
}

double conductionLosses(double peak, double modulationPeak, double junction) { // [W] of three phases: the acting IGBT conducts (1 − |m|)/2 of a carrier period, the opposite diode the rest
    constexpr int kSteps = 10'000;
    double        sum    = 0.;
    for (int step = 0; step < kSteps; ++step) {
        const double angle      = std::numbers::pi * (step + .5) / kSteps;
        const double current    = peak * std::sin(angle);
        const double modulation = modulationPeak * std::sin(angle);
        sum += current * (.5 * (1. - modulation) * Simulator::kIgbtOnState.voltage(junction, current) + .5 * (1. + modulation) * Simulator::kDiodeOnState.voltage(junction, current));
    }
    return 3. * sum / kSteps;
}

} // namespace

const boost::ut::suite<"AcLoadSimulator"> tests = [] {
    using namespace boost::ut;

    "at a constant magnet current the grid delivers R·I² plus the bridge's losses, in phase with the voltage"_test = [] {
        struct Row {
            double magnetCurrent; // [A]
            bool   ideal;
            double tolerance; // of R·I²: at a third of the flat top the dead time's 20 V meets a 3 A peak, and its compensation leaves ±1 %
        };
        for (const Row row : {Row{kFlatTopCurrent, true, .004}, Row{kFlatTopCurrent, false, .004}, Row{kFlatTopCurrent / 3., false, .01}}) {
            Simulator simulator;
            makeStiffGridIdealDcSide(simulator);
            if (row.ideal) {
                makeIdeal(simulator);
            }
            simulator.start();
            std::ignore              = run(simulator, row.magnetCurrent, .3);
            const Trace  flatTop     = run(simulator, row.magnetCurrent, .1); // five mains periods
            const double magnetPower = static_cast<double>(simulator.magnet_resistance.value) * row.magnetCurrent * row.magnetCurrent;
            const double peak        = 2. * magnetPower / (3. * kGridPeak);
            const double modulation  = std::hypot(kGridPeak, kOmega * kBoost * peak) / (.5 * kDcLink);
            const double losses      = switchingLosses(magnetPower, peak, 25.) + (row.ideal ? 0. : conductionLosses(peak, modulation, 25.));
            const double expected    = magnetPower + losses;
            expect(approx(threePhasePower(flatTop), expected, row.tolerance * magnetPower)) << std::format("{} A, {}: P = 3⟨v·i⟩ = {:.1f} W, R·I² {:.1f} W plus losses {:.1f} W", row.magnetCurrent, row.ideal ? "ideal" : "defaults", threePhasePower(flatTop), magnetPower, losses);
        }
    };

    "the on-state voltages follow the datasheet's table at 25 A over the junction temperature"_test = [] {
        struct Row {
            const Simulator::OnState* device;
            double                    junction; // [°C]
            double                    expected; // [V] FS25R12W1T4 rev. 2.1: VCE(sat), VF at 25 A
        };
        for (const Row row : {Row{&Simulator::kIgbtOnState, 25., 1.85}, Row{&Simulator::kIgbtOnState, 125., 2.15}, Row{&Simulator::kIgbtOnState, 150., 2.25}, //
                 Row{&Simulator::kDiodeOnState, 25., 1.75}, Row{&Simulator::kDiodeOnState, 125., 1.75}, Row{&Simulator::kDiodeOnState, 150., 1.75}}) {
            expect(approx(row.device->voltage(row.junction, 25.), row.expected, .015 * row.expected)) << std::format("{} °C: {:.3f} V, table {:.2f} V", row.junction, row.device->voltage(row.junction, 25.), row.expected);
        }
    };

    "an error voltage V of the sign of each phase current drives a 5th harmonic of 4/(5π)·V over the current loop's impedance"_test = [] {
        struct Row {
            float  deadTime;     // [s]
            float  turnOff;      // turn-off delay factor on the datasheet's
            float  onState;      // on-state voltage factor on the datasheet's
            double errorVoltage; // [V] t_dead·fs·Vdc, td(off)·fs·Vdc or the mean of the IGBT's and diode's threshold voltage
        };
        const double reactance = kIntegralGain / (6. * kOmega) - 5. * kOmega * kBoost; // the 5th, negative sequence, turns at -6·ω in the loop's frame
        const double impedance = std::hypot(kGain, reactance);
        const double turnOff   = Simulator::kTurnOffDelay.at(25.);
        const double threshold = .5 * (Simulator::kIgbtOnState.threshold.at(25.) + Simulator::kDiodeOnState.threshold.at(25.));
        for (const Row row : {Row{0.f, 0.f, 0.f, 0.}, Row{2.5e-6f, 0.f, 0.f, 2.5e-6 * kFlatTopSwitching * kDcLink}, Row{0.f, 1.f, 0.f, turnOff * kFlatTopSwitching * kDcLink}, Row{0.f, 0.f, 1.f, threshold}, //
                 Row{static_cast<float>(turnOff), 1.f, 0.f, 0.}}) {                                                                                                                                           // equal dead time and turn-off delay cancel
            Simulator simulator;
            makeIdeal(simulator);
            simulator.dead_time = row.deadTime;
            for (std::size_t device = 0UZ; device < 6UZ; ++device) {
                simulator.device_ageing.value[0UZ, device] = row.onState;
                simulator.device_ageing.value[1UZ, device] = row.onState;
                simulator.device_ageing.value[2UZ, device] = row.turnOff;
            }
            simulator.start();
            std::ignore           = run(simulator, kFlatTopCurrent, .3);
            const Trace  flatTop  = run(simulator, kFlatTopCurrent, .2);
            const double fifth    = amplitudeAt(flatTop.current, static_cast<double>(simulator.sample_rate.value), 250.);
            const double expected = 4. / (5. * std::numbers::pi) * row.errorVoltage / impedance;
            expect(withinRippleBand(fifth, expected)) << std::format("dead {} s, turn-off ×{}, on-state ×{}: 5th {:.4f} A, expected {:.4f} A", row.deadTime, row.turnOff, row.onState, fifth, expected);
        }
    };

    "one IGBT turning on early adds to its phase a DC current of its volt-seconds over the loop's impedance at DC"_test = [] {
        constexpr double kEarly = 1e-6; // [s] S2, phase A's lower IGBT, which acts while phase A draws current
        Simulator        simulator;
        makeIdeal(simulator);
        simulator.dead_time                   = 2.5e-6f;
        simulator.gate_errors.value[0UZ, 1UZ] = static_cast<float>(-kEarly);
        simulator.start();
        std::ignore            = run(simulator, kFlatTopCurrent, .3);
        const Trace  flatTop   = run(simulator, kFlatTopCurrent, .2);
        const double perPeriod = kDcLink * kEarly * kFlatTopSwitching / 2.;                                            // [V] the pole sits lower for kEarly per carrier period, in one half-wave
        const double expected  = 2. / 3. * perPeriod * kGain / (kGain * kGain + std::pow(kIntegralGain / kOmega, 2.)); // phase A's share; a DC vector meets the PI at -ω in its frame: Re 1/(Kp + j·Ki/ω)
        expect(withinRippleBand(mean(flatTop.current), expected)) << std::format("DC {:.4f} A, expected {:.4f} A", mean(flatTop.current), expected);
    };

    "an IGBT that never fires suppresses the half-wave it would carry, while the diodes keep the other one"_test = [] {
        Simulator simulator;
        makeIdeal(simulator);
        simulator.gate_errors.value[1UZ, 1UZ] = 1.f; // S2, phase A's lower IGBT: drawing current, it carries the positive half-wave (Kou et al., 2020, table 2)
        simulator.start();
        std::ignore           = run(simulator, kFlatTopCurrent, .3);
        const Trace  flatTop  = run(simulator, kFlatTopCurrent, .2);
        const double positive = std::ranges::fold_left(flatTop.current, 0., [](double sum, double value) { return sum + std::max(value, 0.); });
        const double negative = std::ranges::fold_left(flatTop.current, 0., [](double sum, double value) { return sum + std::max(-value, 0.); });
        expect(lt(positive, .5 * negative)) << std::format("positive half-waves carry {:.3f} of the negative ones' charge: only through D1 while phases B and C lift the star point", positive / negative);
        expect(gt(-std::ranges::min(flatTop.current), .5 * kFlatTopPeak)) << "the negative half-wave still flows";
        expect(ge(std::ranges::min(flatTop.phases[1]), -100.) and le(std::ranges::max(flatTop.phases[1]), 100.)) << "the controller stays bounded";
    };

    "a current-sensor offset on phase A shifts its current by −2/3 of the offset; a gain error scales the positive sequence by 1/(1 + g/3)"_test = [] {
        struct Row {
            std::size_t row; // of phase_errors
            double      value;
        };
        const double sampleRate = 1e6;
        for (const Row row : {Row{2UZ, .5}, Row{1UZ, .3}}) {
            Simulator simulator;
            makeIdeal(simulator);
            simulator.phase_errors.value[row.row, 0UZ] = static_cast<float>(row.value);
            simulator.start();
            std::ignore         = run(simulator, kFlatTopCurrent, .3);
            const Trace flatTop = run(simulator, kFlatTopCurrent, .2);
            if (row.row == 2UZ) { // the loop forces the measured DC to zero: phase A's share of the offset vector
                const double expected = -2. / 3. * row.value;
                expect(approx(mean(flatTop.current), expected, .05 * std::abs(expected))) << std::format("offset {} A: DC {:.4f} A, expected {:.4f} A", row.value, mean(flatTop.current), expected);
            } else { // the loop forces the measured positive sequence to the reference; a phase-A-only error contributes a third of itself
                const std::complex<double> a{-.5, std::numbers::sqrt3 / 2.};
                const auto                 phasors  = std::array{phasorAt(flatTop.phases[0], sampleRate, 50.), phasorAt(flatTop.phases[1], sampleRate, 50.), phasorAt(flatTop.phases[2], sampleRate, 50.)};
                const double               positive = std::abs(phasors[0] + a * phasors[1] + a * a * phasors[2]) / 3.;
                const double               expected = kFlatTopPeak / (1. + row.value / 3.);
                expect(approx(positive, expected, .02 * expected)) << std::format("gain error {}: positive sequence {:.3f} A, expected {:.3f} A", row.value, positive, expected);
            }
        }
    };

    "a larger boost inductance lowers the switching ripple in proportion"_test = [] {
        const auto rippleAt = [](float inductanceError, double frequency) {
            Simulator simulator;
            makeIdeal(simulator);
            for (std::size_t phase = 0UZ; phase < 3UZ; ++phase) {
                simulator.phase_errors.value[0UZ, phase] = inductanceError;
            }
            simulator.start();
            std::ignore = run(simulator, kFlatTopCurrent, .3);
            return amplitudeAt(run(simulator, kFlatTopCurrent, .2).current, static_cast<double>(simulator.sample_rate.value), frequency);
        };
        Simulator reference;
        makeIdeal(reference);
        reference.start();
        std::ignore            = run(reference, kFlatTopCurrent, .3);
        const double sideband  = strongestLine(run(reference, kFlatTopCurrent, .2).current, 1e6, kFlatTopSwitching - 300., kFlatTopSwitching + 300., 5.);
        const double nominal   = rippleAt(0.f, sideband);
        const double increased = rippleAt(.25f, sideband);
        expect(approx(increased / nominal, 1. / 1.25, .05)) << std::format("ripple ×{:.3f} at {:.0f} Hz, expected ×0.8", increased / nominal, sideband);
    };

    "the heatsink settles at ambient plus the datasheet's switching losses times its thermal resistance"_test = [] {
        Simulator simulator;
        makeIdeal(simulator); // no conduction losses, junctions at the heatsink
        simulator.heatsink_resistance    = .01f;
        simulator.heatsink_time_constant = .02f;
        simulator.start();
        std::ignore        = run(simulator, kFlatTopCurrent, .3);
        double     riseSum = 0.;
        const auto n       = 100'000UZ;
        for (std::size_t i = 0UZ; i < n; ++i) {
            simulator.step(static_cast<float>(kFlatTopCurrent));
            riseSum += simulator._state.heatsinkRise;
        }
        const double energies = Simulator::kTurnOnEnergy.at(25.) + Simulator::kTurnOffEnergy.at(25.) + Simulator::kRecoveryEnergy.at(25.);
        const double losses   = 6. * kFlatTopSwitching * energies * (kFlatTopPeak / std::numbers::pi) / Simulator::kRatedCurrent * kDcLink / Simulator::kRatedVoltage; // each IGBT switches in one half-wave: ⟨|i|⟩ = Î/π over the period
        const double measured = riseSum / static_cast<double>(n) / static_cast<double>(simulator.heatsink_resistance.value);
        expect(approx(measured, losses, .03 * losses)) << std::format("{:.1f} W, expected {:.1f} W", measured, losses);
    };

    "production seed 0 gives typical devices; another draws each device from the datasheet's spread, reproducibly"_test = [] {
        Simulator simulator;
        simulator.start();
        expect(std::ranges::all_of(simulator._state.spread.igbtVoltage, [](double value) { return value == 0.; })) << "seed 0: typical";
        std::vector<double> igbt;
        std::vector<double> diode;
        for (gr::Size_t seed = 1U; seed <= 500U; ++seed) {
            simulator.production_seed = seed;
            simulator.start();
            igbt.push_back(simulator._state.spread.igbtVoltage[0]);
            diode.push_back(simulator._state.spread.diodeVoltage[3]);
        }
        const auto sigma = [](const std::vector<double>& values) {
            const double average = mean(values);
            return std::sqrt(std::ranges::fold_left(values, 0., [average](double sum, double value) { return sum + (value - average) * (value - average); }) / static_cast<double>(values.size() - 1UZ));
        };
        expect(approx(sigma(igbt), Simulator::kIgbtVoltageSpread, .1 * Simulator::kIgbtVoltageSpread)) << std::format("σ VCE(sat) {:.3f} V, (max − typ)/3 = {:.3f} V", sigma(igbt), Simulator::kIgbtVoltageSpread);
        expect(approx(sigma(diode), Simulator::kDiodeVoltageSpread, .1 * Simulator::kDiodeVoltageSpread)) << std::format("σ VF {:.3f} V, (max − typ)/3 = {:.3f} V", sigma(diode), Simulator::kDiodeVoltageSpread);
        simulator.production_seed = 7U;
        simulator.start();
        const double first = simulator._state.spread.igbtVoltage[5];
        simulator.start();
        expect(eq(simulator._state.spread.igbtVoltage[5], first)) << "the same seed draws the same devices";
    };

    "gate jitter raises the noise floor between the mains harmonics and the switching lines, reproducibly"_test = [] {
        const auto floorOf = [](float jitter) {
            Simulator simulator;
            makeIdeal(simulator);
            simulator.trigger_jitter = jitter;
            simulator.start();
            std::ignore       = run(simulator, kFlatTopCurrent, .3);
            const Trace trace = run(simulator, kFlatTopCurrent, .2);
            double      sum   = 0.;
            int         lines = 0;
            for (double frequency = 5025.; frequency < 6000.; frequency += 50.) { // between the 50 Hz harmonics
                sum += amplitudeAt(trace.current, static_cast<double>(simulator.sample_rate.value), frequency);
                ++lines;
            }
            return sum / lines;
        };
        const double ideal    = floorOf(0.f);
        const double jittered = floorOf(1e-6f);
        expect(gt(jittered, 2. * ideal)) << std::format("floor {:.2e} A ideal, {:.2e} A with 1 µs RMS jitter", ideal, jittered);
        expect(eq(floorOf(1e-6f), jittered)) << "the same seed at each start gives the same run";
    };

    "the switching ripple sits at fs ± 2·f0, and fs falls by its droop as the drawn power rises to the rating"_test = [] {
        for (const double magnetCurrent : {kFlatTopCurrent, kFlatTopCurrent / 3.}) {
            Simulator simulator;
            makeIdeal(simulator);
            simulator.start();
            std::ignore              = run(simulator, magnetCurrent, .3);
            const Trace  flatTop     = run(simulator, magnetCurrent, .2);
            const double power       = static_cast<double>(simulator.magnet_resistance.value) * magnetCurrent * magnetCurrent;
            const double noLoad      = static_cast<double>(simulator.switching_frequency.value);
            const double switching   = noLoad * (1. - static_cast<double>(simulator.switching_frequency_droop.value) * power / static_cast<double>(simulator.rated_power.value));
            const double sampleRate  = static_cast<double>(simulator.sample_rate.value);
            const double strongest   = strongestLine(flatTop.current, sampleRate, switching - 300., switching + 300., 5.);
            const double sidebandGap = std::abs(std::abs(strongest - switching) - 2. * static_cast<double>(simulator.grid_frequency.value));
            expect(le(sidebandGap, 10.)) << std::format("at {:.0f} W: strongest line {:.0f} Hz, expected fs {:.0f} Hz ± 100 Hz (Holmes & Lipo, naturally sampled PWM)", power, strongest, switching);
        }
    };

    "the flat top at 10 MS/s, where the load steps once in ten samples, is the one at 1 MS/s"_test = [] {
        const auto flatTop = [](float sampleRate) {
            Simulator simulator;
            simulator.sample_rate = sampleRate;
            simulator.start();
            std::ignore       = run(simulator, kFlatTopCurrent, .1);
            const Trace trace = run(simulator, kFlatTopCurrent, .04);
            return std::array{threePhasePower(trace), amplitudeAt(trace.current, static_cast<double>(sampleRate), 50.), simulator._state.linkVoltage};
        };
        const auto [power, amplitude, linkVoltage]             = flatTop(1e6f);
        const auto [finePower, fineAmplitude, fineLinkVoltage] = flatTop(10e6f);
        expect(approx(finePower, power, 2e-3 * power)) << std::format("{:.1f} W, {:.1f} W at 1 MS/s", finePower, power);
        expect(approx(fineAmplitude, amplitude, 2e-3 * amplitude)) << std::format("{:.3f} A, {:.3f} A at 1 MS/s", fineAmplitude, amplitude);
        expect(approx(fineLinkVoltage, linkVoltage, 1.)) << std::format("{:.2f} V, {:.2f} V at 1 MS/s", fineLinkVoltage, linkVoltage);
    };

    "while the magnet current falls, the grid takes power back: the current is in antiphase with the voltage"_test = [] {
        Simulator simulator;
        makeIdeal(simulator);
        simulator.start();
        std::ignore = run(simulator, kFlatTopCurrent, .3);
        Trace      rampDown;
        const auto n = static_cast<std::size_t>(.02 * static_cast<double>(simulator.sample_rate.value)); // one mains period
        for (std::size_t i = 0UZ; i < n; ++i) {
            const double magnetCurrent = kFlatTopCurrent * (1. - static_cast<double>(i) / static_cast<double>(n));
            simulator.step(static_cast<float>(magnetCurrent));
            rampDown.voltage.push_back(simulator._state.connectionVoltages[0]);
            rampDown.current.push_back(simulator._state.phaseCurrents[0]);
        }
        expect(lt(threePhasePower(rampDown), 0.)) << "regenerating: 3⟨v·i⟩ < 0";
    };

    "a magnet current that jumps to zero ramps down within the rating: the phase current stays near its rated amplitude"_test = [] {
        Simulator simulator;
        makeIdeal(simulator);
        simulator.start();
        std::ignore          = run(simulator, kFlatTopCurrent, .3);
        const Trace  reset   = run(simulator, 0., .2);
        const double rated   = 2. * static_cast<double>(simulator.rated_power.value) / (3. * std::numbers::sqrt2 * static_cast<double>(simulator.grid_voltage.value));
        const double largest = std::ranges::max(reset.current, {}, [](double value) { return std::abs(value); });
        expect(le(std::abs(largest), 1.25 * rated)) << std::format("peak {:.1f} A, rated amplitude {:.1f} A plus ripple", largest, rated);
        Trace empty; // the last mains period
        empty.voltage.assign(reset.voltage.end() - 20000, reset.voltage.end());
        empty.current.assign(reset.current.end() - 20000, reset.current.end());
        expect(lt(std::abs(threePhasePower(empty)), 50.)) << "and draws nothing once the magnet is empty";
    };

    "a single sample at zero current gives the grid voltage and no current"_test = [] {
        Simulator simulator;
        makeIdeal(simulator);
        simulator.start();
        simulator.step(0.f);
        const double voltage  = simulator._state.connectionVoltages[0];
        const double expected = kGridPeak * std::sin(2. * std::numbers::pi * 50. / 1e6); // phase A, one sample after zero
        expect(approx(voltage, expected, 1e-4)) << std::format("{:.6f} V, expected {:.6f} V", voltage, expected);
        expect(lt(std::abs(simulator._state.phaseCurrents[0]), .1)) << "no load, no current yet";
    };

    "the three phases deliver the power the magnet takes plus the switching losses: R·I² on the flat top, the rated power taken back on the fall"_test = [] {
        constexpr gr::Size_t kFlatTop = 400'000U; // samples at 1 MS/s: 0.4 s settle the grid side
        constexpr gr::Size_t kFall    = 10'000U;  // rated_power needs 50 ms to empty the magnet
        gr::Graph            graph;
        gr::Tensor<float>    request(gr::extents_from, {std::size_t{kFlatTop + kFall}});
        std::ranges::fill_n(request.begin(), kFlatTop, static_cast<float>(kFlatTopCurrent));
        auto& wanted    = graph.emplaceBlock<gr::testing::TagSource<float, gr::testing::ProcessFunction::USE_PROCESS_BULK>>({{"n_samples_max", kFlatTop + kFall}, {"mark_tag", false}, {"values", request}});
        auto& simulator = graph.emplaceBlock<Simulator>();
        makeIdeal(simulator);
        auto&      voltages = graph.emplaceBlock<gr::basic::TensorToStreams<float, 3UZ>>();
        auto&      currents = graph.emplaceBlock<gr::basic::TensorToStreams<float, 3UZ>>();
        const auto record   = [&graph](auto& source, std::string_view port) -> const gr::Tensor<float>& {
            auto& sink = graph.emplaceBlock<gr::testing::TagSink<float, gr::testing::ProcessFunction::USE_PROCESS_BULK>>();
            expect(graph.connect(source, port, sink, "in").has_value()) << port;
            return sink._samples;
        };
        expect(graph.connect<"out", "in">(wanted, simulator).has_value());
        expect(graph.connect<"voltage", "in">(simulator, voltages).has_value());
        expect(graph.connect<"current", "in">(simulator, currents).has_value());
        const gr::Tensor<float>& voltage       = record(voltages, "out#0");
        const gr::Tensor<float>& current       = record(currents, "out#0");
        const gr::Tensor<float>& voltageB      = record(voltages, "out#1");
        const gr::Tensor<float>& currentB      = record(currents, "out#1");
        const gr::Tensor<float>& voltageC      = record(voltages, "out#2");
        const gr::Tensor<float>& currentC      = record(currents, "out#2");
        const gr::Tensor<float>& magnetVoltage = record(simulator, "magnetVoltage");
        const gr::Tensor<float>& magnetCurrent = record(simulator, "magnetCurrent");
        gr::scheduler::Simple    scheduler;
        expect(scheduler.exchange(std::move(graph)).has_value());
        expect(scheduler.runAndWait().has_value());
        expect(fatal(eq(voltage.size(), std::size_t{kFlatTop + kFall}) and eq(magnetVoltage.size(), voltage.size()) and eq(magnetCurrent.size(), voltage.size())));

        const auto   meanPower   = [](std::span<const float> volts, std::span<const float> amperes) { return std::inner_product(volts.begin(), volts.end(), amperes.begin(), 0.) / static_cast<double>(volts.size()); };
        const auto   lastFive    = [](const gr::Tensor<float>& signal) { return std::span(signal.data(), signal.size()).subspan(kFlatTop - 100'000UZ, 100'000UZ); }; // mains periods of the flat top
        const auto   falling     = [](const gr::Tensor<float>& signal) { return std::span(signal.data(), signal.size()).last(kFall); };
        const double magnetPower = meanPower(lastFive(magnetVoltage), lastFive(magnetCurrent));
        const double gridPower   = meanPower(lastFive(voltage), lastFive(current)) + meanPower(lastFive(voltageB), lastFive(currentB)) + meanPower(lastFive(voltageC), lastFive(currentC));
        const double losses      = switchingLosses(kFlatTopPower, kFlatTopPeak, 25.);
        const auto   phasor      = [&](const gr::Tensor<float>& signal) { return phasorAt(lastFive(signal) | std::ranges::to<std::vector<double>>(), 1e6, 50.); };
        expect(approx(std::arg(phasor(voltageB) / phasor(voltage)), -2. / 3. * std::numbers::pi, 1e-3) and approx(std::arg(phasor(voltageC) / phasor(voltage)), 2. / 3. * std::numbers::pi, 1e-3)) << "B lags A by a third of a period, C by two";
        expect(approx(std::abs(std::arg(phasor(currentB) / phasor(voltageB))), 0., .02) and approx(std::abs(std::arg(phasor(currentC) / phasor(voltageC))), 0., .02)) << "each current in phase with its own voltage";
        expect(approx(magnetVoltage[kFlatTop - 1U], .36f * 160.f, .01f)) << "R·I on the flat top [V]";
        expect(approx(magnetPower, kFlatTopPower, 1.)) << "R·I² [W]";
        expect(approx(gridPower, magnetPower + losses, .004 * magnetPower)) << std::format("grid {:.1f} W, magnet {:.1f} W, switching losses {:.1f} W", gridPower, magnetPower, losses);
        expect(approx(meanPower(falling(magnetVoltage), falling(magnetCurrent)), -10e3, 50.)) << "rated_power flows back";
    };

    "phase B alone, split off the voltage tensors, is the grid's sine a third of a period late; a tag keeps its sample"_test = [] {
        constexpr gr::Size_t  kSamples = 50'000U;
        constexpr std::size_t kTagged  = 1500UZ; // inside a tensor, were it not for the tag
        gr::Graph             graph;
        auto&                 wanted    = graph.emplaceBlock<gr::testing::TagSource<float, gr::testing::ProcessFunction::USE_PROCESS_BULK>>({{"n_samples_max", kSamples}, {"mark_tag", false}, {"values", gr::Tensor<float>(gr::data_from, {160.f})}});
        auto&                 simulator = graph.emplaceBlock<Simulator>();
        auto&                 voltages  = graph.emplaceBlock<gr::basic::TensorToStreams<float>>({{"out", gr::Size_t{3}}});
        auto&                 currents  = graph.emplaceBlock<gr::testing::TensorCollector<float>>();
        auto&                 phaseB    = graph.emplaceBlock<gr::testing::TagSink<float, gr::testing::ProcessFunction::USE_PROCESS_BULK>>();
        makeIdeal(simulator);
        wanted._tags = {{kTagged, {{"marker", 7}}}};
        expect(graph.connect<"out", "in">(wanted, simulator).has_value());
        expect(graph.connect<"voltage", "in">(simulator, voltages).has_value());
        expect(graph.connect<"current", "in">(simulator, currents).has_value());
        expect(graph.connect(voltages, "out#1", phaseB, "in").has_value());
        gr::scheduler::Simple scheduler;
        expect(scheduler.exchange(std::move(graph)).has_value());
        expect(scheduler.runAndWait().has_value());
        expect(fatal(eq(phaseB._samples.size(), std::size_t{kSamples})));
        double largest = 0.;
        for (std::size_t i = 0UZ; i < phaseB._samples.size(); ++i) {
            const double expected = kGridPeak * std::sin(2. * std::numbers::pi * (50. * static_cast<double>(i + 1UZ) / 1e6 - 1. / 3.));
            largest               = std::max(largest, std::abs(static_cast<double>(phaseB._samples[i]) - expected));
        }
        expect(lt(largest, 1e-3)) << std::format("{:.2e} V off", largest);
        const auto marked = std::ranges::find_if(phaseB._tags, [](const auto& sampleTag) { return sampleTag.map.contains("marker"); });
        expect(fatal(marked != phaseB._tags.end()));
        expect(eq(marked->index, kTagged));
    };

    "a value on an asynchronous input becomes its setting; a refused one keeps the previous value"_test = [] {
        gr::Graph graph;
        auto&     magnet  = graph.emplaceBlock<gr::testing::TagSource<float, gr::testing::ProcessFunction::USE_PROCESS_BULK>>({{"n_samples_max", gr::Size_t{50'000}}, {"mark_tag", false}, {"values", gr::Tensor<float>(gr::data_from, {160.f})}});
        auto&     ambient = graph.emplaceBlock<gr::testing::TagSource<float, gr::testing::ProcessFunction::USE_PROCESS_BULK>>({{"n_samples_max", gr::Size_t{1}}, {"mark_tag", false}, {"values", gr::Tensor<float>(gr::data_from, {40.f})}});
        auto&     gates   = graph.emplaceBlock<gr::testing::TensorSource<float>>();
        gates._frames     = {{.extents = {2UZ, 6UZ}, .elements = {0.f, -1e-7f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 1.f}}};
        auto& phases      = graph.emplaceBlock<gr::testing::TensorSource<float>>();
        phases._frames    = {{.extents = {2UZ, 2UZ}, .elements = {1.f, 1.f, 1.f, 1.f}}};
        auto& chopper     = graph.emplaceBlock<gr::testing::TensorSource<float>>();
        chopper._frames   = {{.extents = {2UZ, 2UZ}, .elements = {0.f, 1e-7f, 0.f, 0.f}}};
        auto& simulator   = graph.emplaceBlock<Simulator>();
        auto& voltages    = graph.emplaceBlock<gr::testing::TensorCollector<float>>();
        auto& currents    = graph.emplaceBlock<gr::testing::TensorCollector<float>>();
        expect(graph.connect<"out", "in">(magnet, simulator).has_value());
        expect(graph.connect<"out", "ambientTemperature">(ambient, simulator).has_value());
        expect(graph.connect<"out", "gateErrors">(gates, simulator).has_value());
        expect(graph.connect<"out", "phaseErrors">(phases, simulator).has_value());
        expect(graph.connect<"out", "chopperGateErrors">(chopper, simulator).has_value());
        expect(graph.connect<"voltage", "in">(simulator, voltages).has_value());
        expect(graph.connect<"current", "in">(simulator, currents).has_value());
        gr::scheduler::Simple scheduler;
        expect(scheduler.exchange(std::move(graph)).has_value());
        expect(scheduler.runAndWait().has_value());
        expect(eq(simulator.ambient_temperature.value, 40.f));
        expect(eq(simulator.gate_errors.value[0UZ, 1UZ], -1e-7f) and eq(simulator.gate_errors.value[1UZ, 5UZ], 1.f)) << "S2 early by 0.1 µs, S6 open";
        expect(eq(simulator.phase_errors.value.extent(0UZ), 3UZ) and eq(simulator.phase_errors.value[0UZ, 0UZ], 0.f)) << "the [2, 2] tensor on phaseErrors is refused";
        expect(eq(simulator.chopper_gate_errors.value[0UZ, 1UZ], 1e-7f)) << "S8 late by 0.1 µs";
        std::ignore                             = simulator.settings().applyStagedParameters(); // as at the next work call
        const std::optional<gr::Value> reported = simulator.settings().get("gate_errors");
        expect(reported.has_value() and reported->value_or<gr::Tensor<float>>(gr::Tensor<float>{}) == simulator.gate_errors.value) << "the setting reports the value its input wrote";

        std::ignore = simulator.settings().set({{"phase_errors", Simulator::filled(2UZ, 2UZ, 1.f)}});
        std::ignore = simulator.settings().applyStagedParameters();
        expect(eq(simulator.phase_errors.value.extent(0UZ), 3UZ) and eq(simulator.phase_errors.value[0UZ, 0UZ], 0.f)) << "a wrong shape keeps the previous phase errors";
        expect(eq(simulator.gate_errors.value[1UZ, 5UZ], 1.f)) << "and the gate errors its input wrote";
    };

    "settings that leave the model undefined are refused, keeping the previous ones"_test = [] {
        struct Row {
            std::string_view key;
            gr::Value        value;
            std::string_view why;
        };
        for (const Row& row : {Row{"switching_frequency_droop", gr::Value(.9f), "more than half"}, Row{"sample_rate", gr::Value(100e3f), "fewer than 20 samples per carrier period"},                                 //
                 Row{"phase_errors", gr::Value(Simulator::filled(3UZ, 3UZ, -1.f)), "no boost inductance"}, Row{"chopper_gate_errors", gr::Value(Simulator::filled(2UZ, 6UZ, 0.f)), "not [2, 2]"},                     //
                 Row{"chopper_gate_errors", gr::Value(Simulator::filled(2UZ, 2UZ, 1.5f)), "more than all pulses missed"}, Row{"gate_errors", gr::Value(Simulator::filled(2UZ, 6UZ, -.1f)), "fewer than none missed"}, //
                 Row{"chopper_switching_frequency", gr::Value(60e3f), "fewer than 20 samples per chopper period"}, Row{"grid_inductance", gr::Value(-1e-3f), "negative"},                                             //
                 Row{"grid_resistance", gr::Value(-.1f), "negative"}, Row{"dc_link_capacitance", gr::Value(0.f), "no capacitance"}, Row{"dc_link_capacitance", gr::Value(100e-6f), "below a fifth of the tuned 560 µF"}, Row{"dc_link_series_resistance", gr::Value(-1e-3f), "negative"}}) {
            Simulator simulator;
            std::ignore = simulator.settings().set({{std::string(row.key), row.value}});
            std::ignore = simulator.settings().applyStagedParameters();
            const Simulator defaults;
            const bool      kept = simulator.switching_frequency_droop.value == defaults.switching_frequency_droop.value and simulator.sample_rate.value == defaults.sample_rate.value and simulator.phase_errors.value == defaults.phase_errors.value                  //
                              and simulator.gate_errors.value == defaults.gate_errors.value and simulator.chopper_gate_errors.value == defaults.chopper_gate_errors.value and simulator.chopper_switching_frequency.value == defaults.chopper_switching_frequency.value //
                              and simulator.grid_inductance.value == defaults.grid_inductance.value and simulator.grid_resistance.value == defaults.grid_resistance.value                                                                                               //
                              and simulator.dc_link_capacitance.value == defaults.dc_link_capacitance.value and simulator.dc_link_series_resistance.value == defaults.dc_link_series_resistance.value;
            expect(kept) << std::format("{}: {}", row.key, row.why);
        }
    };

    "the three phase currents sum to zero for unequal inductances and an open IGBT"_test = [] {
        struct Row {
            float inductanceError; // of phase A
            float missedShare;     // of S2's pulses
        };
        for (const Row row : {Row{.25f, 0.f}, Row{0.f, 1.f}, Row{.25f, 1.f}, Row{0.f, .5f}}) {
            Simulator simulator;
            simulator.phase_errors.value[0UZ, 0UZ] = row.inductanceError;
            simulator.gate_errors.value[1UZ, 1UZ]  = row.missedShare;
            simulator.start();
            const Trace trace   = run(simulator, kFlatTopCurrent, .2);
            double      largest = 0.;
            for (std::size_t i = 0UZ; i < trace.current.size(); ++i) {
                largest = std::max(largest, std::abs(trace.phases[0][i] + trace.phases[1][i] + trace.phases[2][i]));
            }
            expect(lt(largest, 1e-9)) << std::format("L_A ×{}, S2 missing {}: |i_A + i_B + i_C| ≤ {:.2e} A", 1.f + row.inductanceError, row.missedShare, largest);
        }
    };

    "missing a share of S2's pulses suppresses phase A's positive half-wave in part"_test = [] {
        const auto chargeRatio = [](float missedShare) { // positive over negative half-waves' charge
            Simulator simulator;
            makeIdeal(simulator);
            simulator.gate_errors.value[1UZ, 1UZ] = missedShare;
            simulator.start();
            std::ignore           = run(simulator, kFlatTopCurrent, .3);
            const Trace  flatTop  = run(simulator, kFlatTopCurrent, .2);
            const double positive = std::ranges::fold_left(flatTop.current, 0., [](double sum, double value) { return sum + std::max(value, 0.); });
            const double negative = std::ranges::fold_left(flatTop.current, 0., [](double sum, double value) { return sum + std::max(-value, 0.); });
            return positive / negative;
        };
        const double healthy = chargeRatio(0.f);
        const double partly  = chargeRatio(.5f);
        const double open    = chargeRatio(1.f);
        expect(lt(open, partly) and lt(partly, healthy)) << std::format("charge ratio {:.3f} healthy, {:.3f} half the pulses missing, {:.3f} open", healthy, partly, open);
    };

    "at the connection point each harmonic and the switching line drop over the grid impedance: |U_n| = |R_g + j·2π·f·L_g|·|I_n|"_test = [] {
        Simulator simulator;
        simulator.start();
        std::ignore             = run(simulator, kFlatTopCurrent, .3);
        const Trace  flatTop    = run(simulator, kFlatTopCurrent, .2);
        const double sampleRate = static_cast<double>(simulator.sample_rate.value);
        const double sideband   = strongestLine(flatTop.current, sampleRate, kFlatTopSwitching - 300., kFlatTopSwitching + 300., 5.);
        for (const double frequency : {250., 350., sideband}) {
            const double impedance = std::abs(std::complex<double>(static_cast<double>(simulator.grid_resistance.value), 2. * std::numbers::pi * frequency * static_cast<double>(simulator.grid_inductance.value)));
            const double expected  = impedance * std::abs(windowedPhasorAt(flatTop.current, sampleRate, frequency));
            const double measured  = std::abs(windowedPhasorAt(flatTop.voltage, sampleRate, frequency));
            expect(approx(measured, expected, .005 * expected)) << std::format("{:.0f} Hz: |U| {:.4f} V, |Z|·|I| {:.4f} V", frequency, measured, expected);
        }
    };

    "a stiff grid keeps a perfect sine at the connection point, whatever the converter draws"_test = [] {
        Simulator simulator;
        simulator.grid_resistance = 0.f;
        simulator.grid_inductance = 0.f;
        simulator.start();
        const Trace trace   = run(simulator, kFlatTopCurrent, .1);
        double      largest = 0.;
        for (std::size_t i = 0UZ; i < trace.voltage.size(); ++i) {
            largest = std::max(largest, std::abs(trace.voltage[i] - kGridPeak * std::sin(2. * std::numbers::pi * 50. * static_cast<double>(i + 1UZ) / 1e6)));
        }
        expect(lt(largest, 1e-3)) << std::format("largest deviation from the source {:.2e} V", largest);
    };

    "the DC link settles at its setpoint, and the chopper's pulses ripple it by |ESR + 1/(j·2π·f·C)|·(2·I/π)·sin(π·d) at the chopper frequency"_test = [] {
        Simulator simulator;
        simulator.start();
        std::ignore            = run(simulator, kFlatTopCurrent, .3);
        const Trace  flatTop   = run(simulator, kFlatTopCurrent, .2);
        const double duty      = mean(flatTop.chopper) / kFlatTopCurrent; // the pulses carry the magnet current
        const double frequency = static_cast<double>(simulator.chopper_switching_frequency.value);
        const auto   impedance = std::complex<double>(static_cast<double>(simulator.dc_link_series_resistance.value), -1. / (2. * std::numbers::pi * frequency * static_cast<double>(simulator.dc_link_capacitance.value)));
        const double expected  = std::abs(impedance) * 2. * kFlatTopCurrent / std::numbers::pi * std::sin(std::numbers::pi * duty); // the pulse train's fundamental through the capacitor
        const double measured  = std::abs(windowedPhasorAt(flatTop.link, 1e6, frequency));
        expect(approx(mean(flatTop.link), kDcLink, 5e-4 * kDcLink)) << std::format("mean link voltage {:.3f} V", mean(flatTop.link));
        expect(approx(measured, expected, .01 * expected)) << std::format("{:.0f} Hz line {:.4f} V, expected {:.4f} V at duty {:.4f}", frequency, measured, expected, duty);
    };

    "the grid's source delivers the magnet's power plus the bridge's, chopper's, capacitor's and grid resistance's losses, at the reference feed and at a weak one"_test = [] {
        for (const float gridInductance : {Simulator{}.grid_inductance.value, 2e-3f}) { // 0.15 Ω and 0.63 Ω at 50 Hz
            Simulator simulator;
            simulator.grid_inductance = gridInductance;
            simulator.start();
            constexpr double kSettleSeconds = .4;
            std::ignore                     = run(simulator, kFlatTopCurrent, kSettleSeconds);
            const Trace  flatTop            = run(simulator, kFlatTopCurrent, .2);
            const double gridResistance     = static_cast<double>(simulator.grid_resistance.value);
            double       source             = 0.; // [W] 3-phase ⟨e·i⟩ at the ideal source
            double       resistive          = 0.; // [W] in the grid resistance
            for (std::size_t i = 0UZ; i < flatTop.current.size(); ++i) {
                const double angle = 2. * std::numbers::pi * 50. * (kSettleSeconds + static_cast<double>(i + 1UZ) / 1e6);
                for (std::size_t phase = 0UZ; phase < 3UZ; ++phase) {
                    const double phaseCurrent = flatTop.phases[phase][i];
                    source += kGridPeak * std::sin(angle - 2. * std::numbers::pi * static_cast<double>(phase) / 3.) * phaseCurrent;
                    resistive += gridResistance * phaseCurrent * phaseCurrent;
                }
            }
            const double n           = static_cast<double>(flatTop.current.size());
            const double magnetPower = static_cast<double>(simulator.magnet_resistance.value) * std::ranges::fold_left(flatTop.magnet, 0., [](double sum, double value) { return sum + value * value; }) / n;
            const double duty        = mean(flatTop.chopper) / kFlatTopCurrent;
            const double capacitor   = static_cast<double>(simulator.dc_link_series_resistance.value) * kFlatTopCurrent * kFlatTopCurrent * duty * (1. - duty);                                        // the chopper's ripple current in the ESR
            const double stored      = .5 * static_cast<double>(simulator.dc_link_capacitance.value) * (flatTop.link.back() * flatTop.link.back() - flatTop.link.front() * flatTop.link.front()) / .2; // [W]
            const double expected    = magnetPower + mean(flatTop.losses) + resistive / n + capacitor + stored;
            expect(approx(source / n, expected, .002 * magnetPower)) << std::format("L_g {} H: source {:.1f} W, magnet {:.1f} W + losses {:.1f} W + grid {:.1f} W + ESR {:.1f} W + stored {:.1f} W", gridInductance, source / n, magnetPower, mean(flatTop.losses), resistive / n, capacitor, stored);
            expect(approx(mean(flatTop.link), kDcLink, 5e-4 * kDcLink)) << "the link voltage loop settles";
        }
    };

    "the chopper draws the magnet current in pulses of duty d = (R·I + v_S8 + v_D7)/(V − v_S7 + v_D7): mean I·d, rms I·√d"_test = [] {
        Simulator simulator;
        simulator.dc_link_capacitance         = 1.f;  // a link that does not move
        simulator.chopper_switching_frequency = 1e3f; // pulses of ≈ 87 µs: the samples their edges share lower the rms by < 0.2 %
        simulator.start();
        std::ignore          = run(simulator, kFlatTopCurrent, .3);
        const Trace  flatTop = run(simulator, kFlatTopCurrent, .1);
        const auto&  dies    = simulator._state.chopper;
        const double die     = kFlatTopCurrent / Simulator::kChopperParallelDevices;
        const double s7      = Simulator::kIgbtOnState.voltage(dies.igbtJunctions[0], die);
        const double s8      = Simulator::kIgbtOnState.voltage(dies.igbtJunctions[1], die);
        const double d7      = Simulator::kDiodeOnState.voltage(dies.diodeJunctions[0], die);
        const double duty    = (static_cast<double>(simulator.magnet_resistance.value) * kFlatTopCurrent + s8 + d7) / (kDcLink - s7 + d7); // S8 stays on; S7 for d, D7 for the rest
        const double rms     = std::sqrt(std::ranges::fold_left(flatTop.chopper, 0., [](double sum, double value) { return sum + value * value; }) / static_cast<double>(flatTop.chopper.size()));
        expect(approx(mean(flatTop.chopper), kFlatTopCurrent * duty, .005 * kFlatTopCurrent * duty)) << std::format("mean {:.3f} A, I·d {:.3f} A", mean(flatTop.chopper), kFlatTopCurrent * duty);
        expect(approx(rms, kFlatTopCurrent * std::sqrt(duty), .005 * kFlatTopCurrent * std::sqrt(duty))) << std::format("rms {:.3f} A, I·√d {:.3f} A", rms, kFlatTopCurrent * std::sqrt(duty));
    };

    "a falling current returns the magnet's energy to the link while S8 chops and S7 stays off: ⟨v·i⟩ = d(L·I²/2)/dt + R·I² + the drops of D7 and of S8 or D8"_test = [] {
        Simulator simulator;
        simulator.start();
        std::ignore             = run(simulator, kFlatTopCurrent, .3);
        const double first      = simulator._state.magnetCurrent;
        const Trace  falling    = run(simulator, 100., .01); // [A] rated_power holds the magnet voltage near −P/I ≈ −65 V
        const double dt         = 1. / static_cast<double>(simulator.sample_rate.value);
        const double resistance = static_cast<double>(simulator.magnet_resistance.value);
        const auto&  dies       = simulator._state.chopper;
        double       returned   = 0.; // [J]
        double       dissipated = 0.; // [J]
        for (std::size_t i = 0UZ; i < falling.magnet.size(); ++i) {
            const double magnet = falling.magnet[i];
            const double die    = magnet / Simulator::kChopperParallelDevices;
            const double s8On   = 1. + falling.chopper[i] / magnet; // otherwise D8 carries the current back into the link
            const double drops  = Simulator::kDiodeOnState.voltage(dies.diodeJunctions[0], die) + s8On * Simulator::kIgbtOnState.voltage(dies.igbtJunctions[1], die) + (1. - s8On) * Simulator::kDiodeOnState.voltage(dies.diodeJunctions[1], die);
            returned += falling.link[i] * falling.chopper[i] * dt;
            dissipated += (resistance * magnet + drops) * magnet * dt;
        }
        const double stored = .5 * static_cast<double>(simulator.magnet_inductance.value) * (falling.magnet.back() * falling.magnet.back() - first * first);
        expect(lt(returned, 0.)) << std::format("{:.1f} J returned", -returned);
        expect(approx(returned, stored + dissipated, .005 * std::abs(returned))) << std::format("link {:.2f} J, magnet {:.2f} J + dissipated {:.2f} J", returned, stored, dissipated);
        expect(le(std::ranges::max(falling.chopper), 0.)) << "S7 never conducts";
    };

    "an open S7 leaves the magnet freewheeling through S8 and D7: L·dI/dt = −R·I − v_S8 − v_D7, nothing drawn from the link"_test = [] {
        Simulator simulator;
        simulator.start();
        std::ignore                                   = run(simulator, kFlatTopCurrent, .3);
        simulator.chopper_gate_errors.value[1UZ, 0UZ] = 1.f;
        const Trace       freewheeling                = run(simulator, kFlatTopCurrent, .1);
        const std::size_t from                        = 200UZ; // past the next chopper period's start, where the missing pulse takes effect
        double            expected                    = freewheeling.magnet[from];
        for (std::size_t i = from + 1UZ; i < freewheeling.magnet.size(); ++i) { // the drops at 25 °C: hot, they differ by < 0.1 V, which moves the current by < 0.4 %
            const double die = expected / Simulator::kChopperParallelDevices;
            expected -= (static_cast<double>(simulator.magnet_resistance.value) * expected + Simulator::kIgbtOnState.voltage(25., die) + Simulator::kDiodeOnState.voltage(25., die)) / static_cast<double>(simulator.magnet_inductance.value) * 1e-6;
        }
        expect(approx(freewheeling.magnet.back(), expected, .005 * expected)) << std::format("after 0.1 s {:.2f} A, expected {:.2f} A", freewheeling.magnet.back(), expected);
        const double drawn = std::ranges::fold_left(freewheeling.chopper | std::views::drop(from), 0., [](double largest, double value) { return std::max(largest, std::abs(value)); });
        expect(eq(drawn, 0.)) << "no link current";
        expect(lt(std::ranges::max(freewheeling.link), 1.1 * kDcLink)) << std::format("the link peaks at {:.1f} V", std::ranges::max(freewheeling.link));
    };

    "missing half of S7's pulses limits the magnet current to where its healthy periods give the rated power: (1 − p)·P = R·I² + p·(v_S8 + v_D7)·I + d(L·I²/2)/dt"_test = [] {
        Simulator simulator;
        simulator.chopper_gate_errors.value[1UZ, 0UZ] = .5f;
        simulator.start();
        std::ignore               = run(simulator, kFlatTopCurrent, .4);
        const double first        = simulator._state.magnetCurrent;
        const Trace  limited      = run(simulator, kFlatTopCurrent, .2);
        const double missed       = static_cast<double>(std::ranges::count(limited.missed, true)) / static_cast<double>(limited.missed.size()); // share of the samples, so of the chopper periods
        const double average      = mean(limited.magnet);
        const double die          = average / Simulator::kChopperParallelDevices;
        const double freewheeling = Simulator::kIgbtOnState.voltage(simulator._state.chopper.igbtJunctions[1], die) + Simulator::kDiodeOnState.voltage(simulator._state.chopper.diodeJunctions[0], die);
        const double resistance   = static_cast<double>(simulator.magnet_resistance.value);
        const double stored       = .5 * static_cast<double>(simulator.magnet_inductance.value) * (limited.magnet.back() * limited.magnet.back() - first * first) / .2; // [W] the window is shorter than the slow wander the random misses cause
        const double available    = (1. - missed) * static_cast<double>(simulator.rated_power.value) - stored;
        const double expected     = (-missed * freewheeling + std::sqrt(missed * missed * freewheeling * freewheeling + 4. * resistance * available)) / (2. * resistance);
        expect(approx(average, expected, .005 * expected)) << std::format("{:.3f} of the pulses missed: {:.2f} A, expected {:.2f} A", missed, average, expected);
    };

    "legs held between their gate edges carry bit for bit the currents of legs compared with the carrier on every sample"_test = [] {
        struct Row {
            float  sampleRate;
            double magnetCurrent;      // [A] asked for, and 0 A from half way on
            float  switchingFrequency; // [Hz]
            float  gridFrequency;      // [Hz]
            float  dcLinkVoltage;      // [V] 500: overmodulated
            float  inductanceError;    // of phase A
            float  missedShare;        // of S2's and S7's pulses
        };
        constexpr std::array kRows{
            Row{1e6f, 160., 11.5e3f, 50.f, 700.f, 0.f, 0.f},  //
            Row{10e6f, 160., 11.5e3f, 50.f, 700.f, 0.f, 0.f}, //
            Row{10e6f, 20., 11.5e3f, 50.f, 700.f, 0.f, 0.f},  //
            Row{4e6f, 160., 11.5e3f, 50.f, 700.f, .25f, .5f}, //
            Row{4e6f, 160., 11.5e3f, 50.f, 700.f, 0.f, 1.f},  //
            Row{4e6f, 160., 2e3f, 400.f, 700.f, 0.f, 0.f},    //
            Row{4e6f, 160., 11.5e3f, 50.f, 500.f, 0.f, 0.f},  //
        };
        for (const Row& row : kRows) {
            const auto currents = [&row](bool compareEverySample) {
                Simulator simulator;
                simulator.sample_rate                         = row.sampleRate;
                simulator.switching_frequency                 = row.switchingFrequency;
                simulator.grid_frequency                      = row.gridFrequency;
                simulator.dc_link_voltage                     = row.dcLinkVoltage;
                simulator.phase_errors.value[0UZ, 0UZ]        = row.inductanceError;
                simulator.gate_errors.value[1UZ, 1UZ]         = row.missedShare;
                simulator.chopper_gate_errors.value[1UZ, 0UZ] = row.missedShare;
                simulator.start();
                const auto                         n = static_cast<std::size_t>(.3 * static_cast<double>(row.sampleRate));
                std::vector<std::array<double, 3>> result(n);
                std::size_t                        nHeld = 0UZ;
                for (std::size_t i = 0UZ; i < n; ++i) {
                    nHeld += simulator._state.steadySamplesLeft > 0UZ ? 1UZ : 0UZ;
                    if (compareEverySample) {
                        simulator._state.steadySamplesLeft = 0UZ;
                    }
                    simulator.step(static_cast<float>(i < n / 2UZ ? row.magnetCurrent : 0.));
                    result[i] = simulator._state.phaseCurrents;
                }
                return std::pair{std::move(result), static_cast<double>(nHeld) / static_cast<double>(n)};
            };
            const auto [held, heldShare] = currents(false);
            const auto [compared, _]     = currents(true);
            const auto        differing  = std::ranges::mismatch(held, compared).in1;
            const std::string scenario   = std::format("{} A at {} S/s, carrier {} Hz, grid {} Hz, link {} V, L_A ×{}, {} of S2's and S7's pulses missing", row.magnetCurrent, row.sampleRate, row.switchingFrequency, row.gridFrequency, row.dcLinkVoltage, 1.f + row.inductanceError, row.missedShare);
            expect(differing == held.end()) << std::format("{}: they part at sample {}", scenario, differing - held.begin());
            expect(gt(heldShare, .5)) << std::format("{}: the legs are held for {:.0f} % of the samples", scenario, 100. * heldShare);
        }
    };

    "a gate's share of a sample follows the triangular carrier: +1 at a period's start, −1 half way, its edge late by the delay"_test = [] {
        struct Row {
            double reference;
            double carrierPhase; // [turns]
            double delay;        // [s]
            double samples;      // above the carrier of 1 Hz, which moves by 0.1 per sample of 25 ms
        };
        for (const Row row : {Row{0., .25, 0., .5}, Row{.3, .25, 0., 3.5}, Row{0., .5, 0., 10.5}, Row{0., 0., 0., -9.5}, Row{0., .25, .025, -.5}, Row{0., .75, .025, 1.5}, Row{5., 0., 0., .5}}) {
            const double samples = Simulator::samplesAboveCarrier(row.reference, row.carrierPhase, 1., row.delay, .025);
            expect(approx(samples, row.samples, 1e-12)) << std::format("reference {} at {} turns, {} s late: {}", row.reference, row.carrierPhase, row.delay, samples);
        }
    };

    "an edge dissipates the datasheet's energies at 25 A and 600 V, in proportion to current and voltage; the diode's only at turn-on"_test = [] {
        struct Row {
            bool   turnsOn;
            double current;  // [A]
            double voltage;  // [V]
            double junction; // [°C]
            double igbt;     // [J]
            double diode;    // [J]
        };
        for (const Row row : {Row{true, 25., 600., 25., 1.90e-3, .90e-3}, Row{true, 25., 600., 150., 2.90e-3, 1.70e-3}, Row{false, 25., 600., 25., 1.40e-3, 0.}, Row{false, 25., 600., 150., 2.20e-3, 0.}, Row{false, 50., 300., 87.5, 1.80e-3, 0.}}) {
            const auto [igbt, diode] = Simulator::edgeEnergy(row.turnsOn, row.current, row.voltage, row.junction, row.junction);
            expect(approx(igbt, row.igbt, 1e-12) and approx(diode, row.diode, 1e-12)) << std::format("{} A, {} V, {} °C, turn-{}: {} J and {} J", row.current, row.voltage, row.junction, row.turnsOn ? "on" : "off", igbt, diode);
        }
    };

    "a PI loop answers a constant error e after n steps with gain·e·(1 + n·dt/Ti), its integral's part within the limit"_test = [] {
        const auto after = [](std::size_t nSteps, double error) {
            double integral = 0.;
            double output   = 0.;
            for (std::size_t i = 0UZ; i < nSteps; ++i) {
                output = Simulator::proportionalIntegral(error, integral, .1, 4., 2., 10.);
            }
            return output;
        };
        expect(approx(after(1UZ, .5), 4. * .5 * (1. + .1 / 2.), 1e-12));
        expect(approx(after(20UZ, .5), 4. * .5 * (1. + 2. / 2.), 1e-12));
        expect(approx(after(1000UZ, .5), 4. * .5 + 10., 1e-12)) << "wound up to the limit";
        expect(approx(after(1000UZ, -.5), -4. * .5 - 10., 1e-12));
    };

    "a first-order rise approaches its settled value as 1 − e^(−t/τ)"_test = [] {
        expect(approx(Simulator::approached(0., 1., 1., 1.), 1. - std::exp(-1.), 1e-15));
        expect(approx(Simulator::approached(10., 0., 2., 1.), 10. * std::exp(-2.), 1e-14)) << "a decay";
        expect(eq(Simulator::approached(3., 3., 5., .1), 3.)) << "the settled value stays";
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
