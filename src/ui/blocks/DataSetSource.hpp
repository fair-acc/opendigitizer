#ifndef OPENDIGITIZER_BLOCKS_DATA_SET_SOURCE_HPP
#define OPENDIGITIZER_BLOCKS_DATA_SET_SOURCE_HPP

#include "Curve.hpp"

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <gnuradio-4.0/DataSet.hpp>
#include <gnuradio-4.0/algorithm/Expression.hpp>
#include <gnuradio-4.0/algorithm/rng/Xoshiro256pp.hpp>

#include <algorithm>
#include <cstdint>
#include <expected>
#include <limits>
#include <string>
#include <vector>

namespace gr::od {

template<typename T>
requires gr::algorithm::ExpressionValueType<T>
struct DataSetSource : gr::Block<DataSetSource<T>> {
    using Description = gr::Doc<R""(@brief makes one DataSet per clock tick: `n_points` values of `expr_string`.

| variable      | value                                                             |
| ------------- | ----------------------------------------------------------------- |
| `t`           | the axis position, from `axis_min` to `axis_max`                  |
| `i`, `n`      | the value's index, and the number of values                       |
| `random`      | a uniform random number in [0, 1), the same sequence for a `seed` |
| `a`, `b`, `c` | the parameters `param_a`, `param_b` and `param_c`                 |)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kFunction, gr::BlockShape::source>;
    template<typename U, gr::meta::fixed_string description = "", typename... Arguments>
    using A = gr::Annotated<U, description, Arguments...>;

    gr::PortIn<std::uint8_t>    in;
    gr::PortOut<gr::DataSet<T>> out;

    A<std::string, "expr string", gr::Visible, gr::Doc<"ExprTk, e.g. 'a * random' or 'sin(2 * pi * t)'">>     expr_string       = "random";
    A<gr::Size_t, "n points", gr::Visible, gr::Limits<gr::Size_t{1}, std::numeric_limits<gr::Size_t>::max()>> n_points          = 1000U;
    A<T, "axis min">                                                                                          axis_min          = T(0);
    A<T, "axis max">                                                                                          axis_max          = T(1);
    A<std::string, "abscissa quantity">                                                                       abscissa_quantity = "t";
    A<std::string, "abscissa unit">                                                                           abscissa_unit     = "";
    A<std::pmr::string, "signal name">                                                                        signal_name       = "y";
    A<std::pmr::string, "signal unit">                                                                        signal_unit       = "";
    A<T, "a", gr::Doc<"free parameter 'a' for use in expressions">, gr::Visible>                              param_a           = T(1);
    A<T, "b", gr::Doc<"free parameter 'b' for use in expressions">>                                           param_b           = T(0);
    A<T, "c", gr::Doc<"free parameter 'c' for use in expressions">>                                           param_c           = T(0);
    A<std::uint64_t, "seed", gr::Doc<"of `random`, for reproducible sequences">>                              seed              = 42ULL;

    GR_MAKE_REFLECTABLE(DataSetSource, in, out, expr_string, n_points, axis_min, axis_max, abscissa_quantity, abscissa_unit, signal_name, signal_unit, param_a, param_b, param_c, seed);

    gr::algorithm::Expression<T> _expression;
    gr::rng::Xoshiro256pp        _rng{seed};
    T                            _t{};
    T                            _i{};
    T                            _n{};
    T                            _random{};

    std::expected<void, gr::Error> start() {
        _rng = gr::rng::Xoshiro256pp(seed);
        return initExpression();
    }

    [[nodiscard]] gr::DataSet<T> processOne(std::uint8_t /*tick*/) {
        const std::size_t   N    = n_points.value;
        const T             step = N > 1UZ ? (axis_max.value - axis_min.value) / static_cast<T>(N - 1UZ) : T(0);
        std::pmr::vector<T> axisValues(N);
        std::pmr::vector<T> values(N);
        _n = static_cast<T>(N);
        for (std::size_t index = 0UZ; index < N; ++index) {
            _i                = static_cast<T>(index);
            _t                = axis_min.value + step * _i;
            _random           = static_cast<T>(static_cast<double>(_rng() >> 11U) * 0x1.0p-53);
            axisValues[index] = _t;
            values[index]     = _expression.evaluate();
        }
        return curve<T>({.axis = std::pmr::string(abscissa_quantity.value), .axisUnit = std::pmr::string(abscissa_unit.value), .signal = signal_name.value, .quantity = signal_name.value, .unit = signal_unit.value}, std::move(axisValues), std::move(values));
    }
    std::expected<void, gr::Error> settingsChanged(const gr::property_map& oldSettings, const gr::property_map& newSettings) {
        if (gr::settings::changesValue(oldSettings, newSettings, "seed")) {
            _rng = gr::rng::Xoshiro256pp(seed);
        }
        if (gr::lifecycle::isActive(this->state()) && gr::settings::changesValue(oldSettings, newSettings, "expr_string")) {
            return initExpression();
        }
        return {};
    }

    std::expected<void, gr::Error> initExpression() {
        gr::algorithm::Expression<T> expression;
        expression.bindVariable("t", _t);
        expression.bindVariable("i", _i);
        expression.bindVariable("n", _n);
        expression.bindVariable("random", _random);
        gr::algorithm::bindSettings(expression, *this);
        return expression.compile(expr_string.value).transform([&] { _expression = std::move(expression); });
    }
};

} // namespace gr::od

#endif // OPENDIGITIZER_BLOCKS_DATA_SET_SOURCE_HPP
