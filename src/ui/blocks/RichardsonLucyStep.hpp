#ifndef OPENDIGITIZER_BLOCKS_RICHARDSON_LUCY_STEP_HPP
#define OPENDIGITIZER_BLOCKS_RICHARDSON_LUCY_STEP_HPP

#include "Curve.hpp"

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <gnuradio-4.0/DataSet.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <vector>

namespace gr::od {

template<typename T>
struct RichardsonLucyPass {
    std::vector<T> estimate;
    T              misfit; // rms of K u − d over the estimate the pass started from, d clipped at zero
};

/// u_j ← u_j Σ_i K_ij d_i / (K u)_i on a uniform grid of spacing `dx`, K a Gaussian of rms width `psfSigma` cut at 4 σ with each column summing to one, so the pass keeps Σ d;
/// a negative measured value counts as zero, which keeps the estimate non-negative
template<typename T>
[[nodiscard]] RichardsonLucyPass<T> richardsonLucyPass(std::span<const T> measured, std::span<const T> estimate, T dx, T psfSigma) {
    const std::size_t n      = measured.size();
    const std::size_t radius = psfSigma > T(0) && dx > T(0) ? static_cast<std::size_t>(std::min(std::ceil(T(4) * psfSigma / dx), static_cast<T>(n))) : 0UZ; // no two of n values are further apart
    std::vector<T>    response(radius + 1UZ, T(1));
    for (std::size_t k = 1UZ; k <= radius; ++k) {
        const T offset = static_cast<T>(k) * dx / psfSigma;
        response[k]    = std::exp(-offset * offset / T(2));
    }
    const auto rows = [&](std::size_t j) { return std::pair{j > radius ? j - radius : 0UZ, std::min(n, j + radius + 1UZ)}; };
    const auto at   = [&](std::size_t i, std::size_t j) { return response[i > j ? i - j : j - i]; };

    std::vector<T> columnSum(n, T(0));
    for (std::size_t j = 0UZ; j < n; ++j) {
        const auto [first, last] = rows(j);
        for (std::size_t i = first; i < last; ++i) {
            columnSum[j] += at(i, j);
        }
    }
    std::vector<T> blurred(n, T(0));
    for (std::size_t j = 0UZ; j < n; ++j) {
        const auto [first, last] = rows(j);
        for (std::size_t i = first; i < last; ++i) {
            blurred[i] += at(i, j) / columnSum[j] * estimate[j];
        }
    }
    std::vector<T> next(n, T(0));
    for (std::size_t j = 0UZ; j < n; ++j) {
        const auto [first, last] = rows(j);
        T correction             = T(0);
        for (std::size_t i = first; i < last; ++i) {
            correction += blurred[i] > T(0) ? at(i, j) / columnSum[j] * std::max(measured[i], T(0)) / blurred[i] : T(0);
        }
        next[j] = estimate[j] * correction;
    }
    T squaredMisfit = T(0);
    for (std::size_t i = 0UZ; i < n; ++i) {
        const T residual = blurred[i] - std::max(measured[i], T(0));
        squaredMisfit += residual * residual;
    }
    return {.estimate = std::move(next), .misfit = n == 0UZ ? T(0) : std::sqrt(squaredMisfit / static_cast<T>(n))};
}

template<typename T>
struct RichardsonLucyStep : gr::Block<RichardsonLucyStep<T>> {
    using Description = gr::Doc<R""(@brief one Richardson–Lucy deconvolution pass, the body of a Loop: sharpens the estimate of a measured profile against a Gaussian monitor response.

| port        | carries                                                                            |
| ----------- | ---------------------------------------------------------------------------------- |
| `in`, `out` | a DataSet of the measured profile and the estimate, sharpened on `out`             |
| `reference` | optional: the true profile, the latest one counts                                  |
| `shown`     | the estimate that pass `shown_pass` starts from                                    |
| `error`     | the rms distance of that estimate to `reference`, over the passes                  |
| `misfit`    | the rms distance of that estimate, seen through the monitor, to the data, likewise |

`error` and `misfit` describe one invocation and are sent when the next one starts.)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kFunction>;
    template<typename U, gr::meta::fixed_string description = "", typename... Arguments>
    using A = gr::Annotated<U, description, Arguments...>;

    gr::PortIn<gr::DataSet<T>>                          in;
    gr::PortIn<gr::DataSet<T>, gr::Async, gr::Optional> reference;
    gr::PortOut<gr::DataSet<T>>                         out;
    gr::PortOut<gr::DataSet<T>, gr::Async>              shown;
    gr::PortOut<gr::DataSet<T>, gr::Async>              error;  // rms of u − reference per pass; NaN without a reference of the profile's size
    gr::PortOut<gr::DataSet<T>, gr::Async>              misfit; // rms of K u − d per pass

    A<T, "psf sigma", gr::Visible, gr::Doc<"rms width of the monitor response the fit assumes, in axis units">>                       psf_sigma  = T(1);
    A<gr::Size_t, "shown pass", gr::Visible, gr::Doc<"the pass whose starting estimate is sent on `shown`; 0: the measured profile">> shown_pass = 200U;

    GR_MAKE_REFLECTABLE(RichardsonLucyStep, in, reference, out, shown, error, misfit, psf_sigma, shown_pass);

    std::vector<T> _reference;
    gr::Size_t     _pass = 0U; // of the running invocation, from 0
    std::vector<T> _errors;    // of the running invocation, per pass
    std::vector<T> _misfits;

    struct Report {
        gr::DataSet<T>                next;
        std::optional<gr::DataSet<T>> shown;
        std::optional<gr::DataSet<T>> error; // of the invocation before, at the first pass of the next
        std::optional<gr::DataSet<T>> misfit;
    };

    [[nodiscard]] Report pass(gr::DataSet<T> dataSet) {
        const auto scoreCurve = [&dataSet](std::vector<T>& scores, const char* name, const char* quantity) {
            auto           passes = std::views::iota(0UZ, scores.size()) | std::views::transform([](std::size_t k) { return static_cast<T>(k); }) | std::ranges::to<std::pmr::vector<T>>();
            gr::DataSet<T> result = curve<T>({.axis = "passes", .axisUnit = "", .signal = name, .quantity = quantity, .unit = ""}, std::move(passes), std::pmr::vector<T>(scores.begin(), scores.end()));
            result.timestamp      = dataSet.timestamp;
            scores.clear();
            return result;
        };
        std::optional<gr::DataSet<T>> errorCurve;
        std::optional<gr::DataSet<T>> misfitCurve;
        if (dataSet.size() == 1UZ && !_errors.empty()) {
            errorCurve  = scoreCurve(_errors, "error against the true profile", "rms error");
            misfitCurve = scoreCurve(_misfits, "misfit to the data", "rms misfit");
        }
        if (dataSet.size() == 1UZ) {
            const std::size_t nValues = dataSet.signal_values.size();
            dataSet.signal_values.resize(2UZ * nValues);
            std::ranges::transform(dataSet.signal_values.begin(), std::next(dataSet.signal_values.begin(), static_cast<std::ptrdiff_t>(nValues)), std::next(dataSet.signal_values.begin(), static_cast<std::ptrdiff_t>(nValues)), [](T value) { return std::max(value, T(0)); });
            dataSet.signal_names.emplace_back("estimate");
            dataSet.signal_quantities.resize(2UZ, dataSet.signal_quantities.empty() ? std::pmr::string{} : dataSet.signal_quantities.front());
            dataSet.signal_units.resize(2UZ, dataSet.signal_units.empty() ? std::pmr::string{} : dataSet.signal_units.front());
            _pass = 0U;
        } else {
            ++_pass;
        }
        if (dataSet.size() < 2UZ || dataSet.signal_values.empty()) {
            return {.next = std::move(dataSet), .shown = std::nullopt, .error = std::move(errorCurve), .misfit = std::move(misfitCurve)};
        }
        const std::span<const T>      axis     = dataSet.axis_values.empty() ? std::span<const T>{} : std::span<const T>(dataSet.axis_values.front());
        const T                       dx       = axis.size() > 1UZ ? axis[1] - axis[0] : T(1);
        const std::span<T>            estimate = dataSet.signalValues(1UZ);
        std::optional<gr::DataSet<T>> shownNow = _pass == shown_pass.value ? std::optional(dataSet) : std::nullopt;
        T                             rmsError = std::numeric_limits<T>::quiet_NaN();
        if (_reference.size() == estimate.size()) {
            const T squaredError = std::transform_reduce(estimate.begin(), estimate.end(), _reference.begin(), T(0), std::plus{}, [](T u, T truth) { return (u - truth) * (u - truth); });
            rmsError             = std::sqrt(squaredError / static_cast<T>(estimate.size()));
        }
        RichardsonLucyPass<T> sharper = richardsonLucyPass<T>(dataSet.signalValues(0UZ), estimate, dx, psf_sigma.value);
        std::ranges::copy(sharper.estimate, estimate.begin());
        const auto [lowest, highest] = std::ranges::minmax(dataSet.signal_values);
        dataSet.signal_ranges.assign(dataSet.size(), {lowest, highest});
        _errors.push_back(rmsError);
        _misfits.push_back(sharper.misfit);
        return {.next = std::move(dataSet), .shown = std::move(shownNow), .error = std::move(errorCurve), .misfit = std::move(misfitCurve)};
    }

    gr::work::Status processBulk(gr::InputSpanLike auto& inSpan, gr::InputSpanLike auto& referenceSpan, gr::OutputSpanLike auto& outSpan, gr::OutputSpanLike auto& shownSpan, gr::OutputSpanLike auto& errorSpan, gr::OutputSpanLike auto& misfitSpan) {
        if (!referenceSpan.empty()) {
            const gr::DataSet<T>& newest = referenceSpan[referenceSpan.size() - 1UZ];
            _reference.assign(newest.signal_values.begin(), newest.signal_values.end());
            std::ignore = referenceSpan.consume(referenceSpan.size());
        }
        if (inSpan.empty()) {
            return gr::work::Status::INSUFFICIENT_INPUT_ITEMS;
        }
        if (outSpan.empty() || shownSpan.empty() || errorSpan.empty() || misfitSpan.empty()) {
            return gr::work::Status::INSUFFICIENT_OUTPUT_ITEMS;
        }
        Report report = pass(inSpan[0UZ]);
        std::ignore   = inSpan.consume(1UZ);
        outSpan[0UZ]  = std::move(report.next);
        outSpan.publish(1UZ);
        const auto publishIf = [](auto& span, std::optional<gr::DataSet<T>>& value) {
            if (value) {
                span[0UZ] = std::move(*value);
            }
            span.publish(value ? 1UZ : 0UZ);
        };
        publishIf(shownSpan, report.shown);
        publishIf(errorSpan, report.error);
        publishIf(misfitSpan, report.misfit);
        return gr::work::Status::OK;
    }
};

} // namespace gr::od

#endif // OPENDIGITIZER_BLOCKS_RICHARDSON_LUCY_STEP_HPP
