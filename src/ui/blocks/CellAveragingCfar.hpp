#ifndef OPENDIGITIZER_BLOCKS_CELL_AVERAGING_CFAR_HPP
#define OPENDIGITIZER_BLOCKS_CELL_AVERAGING_CFAR_HPP

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <numbers>
#include <tuple>
#include <vector>

namespace gr::od {

/// P(T > t) of Student's t with `nu` degrees of freedom, from the closed form of P(|T| < t) for an integer `nu` (a series in cos θ, θ = atan(t / √nu))
[[nodiscard]] inline double studentTUpperTail(double t, std::size_t nu) {
    const double      theta    = std::atan(t / std::sqrt(static_cast<double>(nu)));
    const double      cosine   = std::cos(theta);
    const bool        isOdd    = nu % 2UZ == 1UZ;
    const std::size_t lastTerm = isOdd ? (nu < 3UZ ? 0UZ : (nu - 3UZ) / 2UZ) : (nu - 2UZ) / 2UZ;
    double            term     = isOdd ? cosine : 1.;
    double            series   = term;
    for (std::size_t k = 1UZ; k <= lastTerm; ++k) {
        term *= cosine * cosine * (isOdd ? static_cast<double>(2UZ * k) / static_cast<double>(2UZ * k + 1UZ) : static_cast<double>(2UZ * k - 1UZ) / static_cast<double>(2UZ * k));
        series += term;
    }
    const double inside = isOdd ? (nu == 1UZ ? 2. * theta / std::numbers::pi : 2. / std::numbers::pi * (theta + std::sin(theta) * series)) : std::sin(theta) * series;
    return (1. - inside) / 2.;
}

/// the t with P(T > t) = `p`, by bisection
[[nodiscard]] inline double studentTUpperQuantile(std::size_t nu, double p) {
    double lower = 0.;
    double upper = 1e9;
    for (int step = 0; step < 200; ++step) {
        const double middle                                 = (lower + upper) / 2.;
        (studentTUpperTail(middle, nu) > p ? lower : upper) = middle;
    }
    return (lower + upper) / 2.;
}

template<typename T>
requires std::floating_point<T>
struct CellAveragingCfar : gr::Block<CellAveragingCfar<T>> {
    using Description = gr::Doc<R""(@brief a cell-averaging constant-false-alarm-rate (CFAR) detector for a zero-mean Gaussian input, such as a matched filter's output.

A sample is a detection when it exceeds k times the rms of the `reference_cells` around it: half on each side beyond `guard_cells`, one every `cell_spacing` samples.

| output      | carries                                                      |
| ----------- | ------------------------------------------------------------ |
| `out`       | the input, delayed by half the window to align with the rest |
| `threshold` | k times that rms                                             |
| `detection` | 1 for a detection, else 0                                    |

- noise alone over the rms of independent cells is Student-t distributed with `reference_cells` degrees of freedom, so k, the quantile of 1 − p, is crossed with probability p = `false_alarm_probability` per sample, whatever the noise level;
- a filtered input correlates neighbouring samples: a `cell_spacing` of about three correlation lengths keeps the cells independent.)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kFunction>;
    template<typename U, gr::meta::fixed_string description = "", typename... Arguments>
    using A = gr::Annotated<U, description, Arguments...>;

    gr::PortIn<T>  in;
    gr::PortOut<T> out;
    gr::PortOut<T> threshold;
    gr::PortOut<T> detection;

    A<gr::Size_t, "reference cells", gr::Visible, gr::Doc<"both sides together; an odd count uses one fewer">, gr::Limits<2U, 256U>> reference_cells         = 32U;
    A<gr::Size_t, "guard cells", gr::Doc<"each side, keep a pulse's own skirts out of its threshold">, gr::Limits<0U, 256U>>         guard_cells             = 12U;
    A<gr::Size_t, "cell spacing", gr::Unit<"samples">, gr::Limits<1U, 64U>>                                                          cell_spacing            = 8U;
    A<double, "false alarm probability", gr::Visible, gr::Doc<"per sample">, gr::Limits<1e-9, .5>>                                   false_alarm_probability = 1e-3;

    GR_MAKE_REFLECTABLE(CellAveragingCfar, in, out, threshold, detection, reference_cells, guard_cells, cell_spacing, false_alarm_probability);

    std::vector<T> _window; // a ring; _oldest indexes its oldest sample
    std::size_t    _oldest = 0UZ;
    std::size_t    _filled = 0UZ;
    double         _factor = 0.;

    void start() { restartWindow(); }

    void settingsChanged(const gr::property_map& /*oldSettings*/, const gr::property_map& /*newSettings*/) { restartWindow(); }

    [[nodiscard]] std::size_t reach() const { return guard_cells.value + 1UZ + (reference_cells.value / 2UZ - 1UZ) * cell_spacing.value; }

    void restartWindow() {
        _factor = studentTUpperQuantile(reference_cells.value / 2UZ * 2UZ, false_alarm_probability.value);
        _window.assign(2UZ * reach() + 1UZ, T(0));
        _oldest = 0UZ;
        _filled = 0UZ;
    }

    [[nodiscard]] std::tuple<T, T, T> processOne(T sample) {
        const std::size_t length = _window.size();
        _window[_oldest]         = sample;
        _oldest                  = (_oldest + 1UZ) % length;
        _filled                  = std::min(_filled + 1UZ, length);
        if (_filled < length) {
            return {T(0), T(0), T(0)};
        }
        const std::size_t centre  = reach();
        const auto        squared = [&](std::size_t age) {
            const double value = static_cast<double>(_window[(_oldest + age) % length]);
            return value * value;
        };
        const std::size_t side    = reference_cells.value / 2UZ;
        double            squares = 0.;
        for (std::size_t j = 0UZ; j < side; ++j) {
            const std::size_t distance = guard_cells.value + 1UZ + j * cell_spacing.value;
            squares += squared(centre - distance) + squared(centre + distance);
        }
        const T underTest = _window[(_oldest + centre) % length];
        const T level     = static_cast<T>(_factor * std::sqrt(squares / static_cast<double>(2UZ * side)));
        return {underTest, level, underTest > level ? T(1) : T(0)};
    }
};

} // namespace gr::od

#endif // OPENDIGITIZER_BLOCKS_CELL_AVERAGING_CFAR_HPP
