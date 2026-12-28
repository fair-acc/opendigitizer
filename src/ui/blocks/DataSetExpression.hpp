#ifndef OPENDIGITIZER_BLOCKS_DATA_SET_EXPRESSION_HPP
#define OPENDIGITIZER_BLOCKS_DATA_SET_EXPRESSION_HPP

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <gnuradio-4.0/DataSet.hpp>
#include <gnuradio-4.0/algorithm/Expression.hpp>

#include <algorithm>
#include <expected>
#include <string>

namespace gr::od {

template<typename T>
requires gr::algorithm::ExpressionValueType<T>
struct DataSetExpression : gr::Block<DataSetExpression<T>> {
    using Description = gr::Doc<R""(@brief computes each value of a DataSet anew from `expr_string`; the axis is kept.

| variable      | value                                                                         |
| ------------- | ----------------------------------------------------------------------------- |
| `x`           | the value                                                                     |
| `t`           | its axis position                                                             |
| `i`, `n`      | its index, and the number of values                                           |
| `k`           | the newest pass number on `pass`, e.g. a Loop's `index`; 0 before one arrived |
| `a`, `b`, `c` | the parameters `param_a`, `param_b` and `param_c`                             |)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kFunction>;
    template<typename U, gr::meta::fixed_string description = "", typename... Arguments>
    using A = gr::Annotated<U, description, Arguments...>;

    gr::PortIn<gr::DataSet<T>>                      in;
    gr::PortIn<gr::Size_t, gr::Async, gr::Optional> pass;
    gr::PortOut<gr::DataSet<T>>                     out;

    A<std::string, "expr string", gr::Visible, gr::Doc<"ExprTk, e.g. 't * x * (1 - x)'">> expr_string = "x";
    A<T, "a", gr::Doc<"free parameter 'a' for use in expressions">, gr::Visible>          param_a     = T(1);
    A<T, "b", gr::Doc<"free parameter 'b' for use in expressions">>                       param_b     = T(0);
    A<T, "c", gr::Doc<"free parameter 'c' for use in expressions">>                       param_c     = T(0);

    GR_MAKE_REFLECTABLE(DataSetExpression, in, pass, out, expr_string, param_a, param_b, param_c);

    gr::algorithm::Expression<T> _expression;
    T                            _x{};
    T                            _t{};
    T                            _i{};
    T                            _n{};
    T                            _k{};

    std::expected<void, gr::Error> start() { return initExpression(); }

    gr::work::Status processBulk(gr::InputSpanLike auto& dataSets, gr::InputSpanLike auto& passes, gr::OutputSpanLike auto& results) {
        if (!passes.empty()) {
            _k = static_cast<T>(passes.back());
        }
        std::ignore             = passes.consume(passes.size());
        const std::size_t nSets = std::min(dataSets.size(), results.size());
        for (std::size_t index = 0UZ; index < nSets; ++index) {
            results[index] = evaluated(dataSets[index]);
        }
        std::ignore = dataSets.consume(nSets);
        results.publish(nSets);
        return gr::work::Status::OK;
    }

    [[nodiscard]] gr::DataSet<T> evaluated(gr::DataSet<T> dataSet) {
        const std::span<const T> axis = dataSet.axis_values.empty() ? std::span<const T>{} : std::span<const T>(dataSet.axis_values[0]);
        _n                            = static_cast<T>(dataSet.signal_values.size());
        for (std::size_t index = 0UZ; index < dataSet.signal_values.size(); ++index) {
            _x                           = dataSet.signal_values[index];
            _t                           = axis.empty() ? T(0) : axis[index % axis.size()];
            _i                           = static_cast<T>(index);
            dataSet.signal_values[index] = _expression.evaluate();
        }
        if (!dataSet.signal_values.empty()) {
            const auto [lowest, highest] = std::ranges::minmax(dataSet.signal_values);
            dataSet.signal_ranges.assign(std::max(dataSet.signal_names.size(), 1UZ), {lowest, highest});
        }
        return dataSet;
    }

    std::expected<void, gr::Error> settingsChanged(const gr::property_map& oldSettings, const gr::property_map& newSettings) {
        if (gr::lifecycle::isActive(this->state()) && gr::settings::changesValue(oldSettings, newSettings, "expr_string")) {
            return initExpression();
        }
        return {};
    }

    std::expected<void, gr::Error> initExpression() {
        gr::algorithm::Expression<T> expression;
        expression.bindVariable("x", _x);
        expression.bindVariable("t", _t);
        expression.bindVariable("i", _i);
        expression.bindVariable("n", _n);
        expression.bindVariable("k", _k);
        gr::algorithm::bindSettings(expression, *this);
        return expression.compile(expr_string.value).transform([&] { _expression = std::move(expression); });
    }
};

} // namespace gr::od

#endif // OPENDIGITIZER_BLOCKS_DATA_SET_EXPRESSION_HPP
