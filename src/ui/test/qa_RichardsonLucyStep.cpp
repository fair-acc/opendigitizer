#include "../blocks/RichardsonLucyStep.hpp"

#include <boost/ut.hpp>

#include <cmath>
#include <format>
#include <numeric>
#include <random>
#include <ranges>
#include <vector>

using namespace boost::ut;
using namespace gr::od;

namespace {

[[nodiscard]] std::vector<double> gridOf(double first, double last, double dx) {
    const auto n = static_cast<std::size_t>(std::lround((last - first) / dx)) + 1UZ;
    return std::views::iota(0UZ, n) | std::views::transform([&](std::size_t i) { return first + static_cast<double>(i) * dx; }) | std::ranges::to<std::vector>();
}

[[nodiscard]] std::vector<double> gaussianOn(std::span<const double> x, double centre, double sigma) {
    return x | std::views::transform([&](double t) { return std::exp(-(t - centre) * (t - centre) / (2. * sigma * sigma)); }) | std::ranges::to<std::vector>();
}

[[nodiscard]] double rmsWidth(std::span<const double> x, std::span<const double> u) {
    const double secondMoment = std::inner_product(x.begin(), x.end(), u.begin(), 0., std::plus{}, [](double t, double value) { return t * t * value; });
    return std::sqrt(secondMoment / std::reduce(u.begin(), u.end()));
}

} // namespace

const suite<"RichardsonLucyStep"> richardsonLucyTests = [] {
    "every pass keeps the measured sum and a non-negative estimate, also of a noisy profile with negative samples"_test = [] {
        const std::vector<double> x = gridOf(-10., 10., .1);
        std::vector<double>       measured(x.size());
        std::mt19937              rng(1U);
        std::normal_distribution  noise(0., .02);
        std::ranges::transform(gaussianOn(x, -1., 1.118), gaussianOn(x, 1., 1.118), measured.begin(), [&](double a, double b) { return a + .6 * b + noise(rng); });
        expect(std::ranges::any_of(measured, [](double d) { return d < 0.; })) << fatal << "the noise reaches below zero";
        const double measuredSum = std::transform_reduce(measured.begin(), measured.end(), 0., std::plus{}, [](double d) { return std::max(d, 0.); });

        std::vector<double> estimate = measured | std::views::transform([](double d) { return std::max(d, 0.); }) | std::ranges::to<std::vector>();
        for (int pass = 1; pass <= 200; ++pass) {
            estimate = richardsonLucyPass<double>(measured, estimate, .1, 1.).estimate;
            expect(approx(std::reduce(estimate.begin(), estimate.end()), measuredSum, 1e-9 * measuredSum)) << std::format("sum after pass {}", pass);
            expect(std::ranges::all_of(estimate, [](double u) { return u >= 0.; })) << std::format("non-negative after pass {}", pass);
        }
    };

    // ground truth: a Gaussian of rms width 2 blurred by a Gaussian response of rms width 2 is a Gaussian of width √8, which the passes sharpen back toward 2;
    // the widths after 1, 5 and 10 passes are those of a second, numpy implementation of the same grid
    "a noise-free Gaussian blurred by the monitor response narrows with every pass toward its true width"_test = [] {
        const std::vector<double> x        = gridOf(-30., 30., .1);
        const std::vector<double> measured = gaussianOn(x, 0., std::sqrt(8.));
        expect(approx(rmsWidth(x, measured), std::sqrt(8.), 1e-9)) << fatal << "the blurred width";
        struct Checkpoint {
            int    pass;
            double width;
            double tolerance;
        };
        std::vector<double> estimate = measured;
        double              previous = rmsWidth(x, estimate);
        int                 pass     = 0;
        for (const Checkpoint& checkpoint : {Checkpoint{1, 2.4945, 1e-3}, Checkpoint{5, 2.1129, 1e-3}, Checkpoint{10, 2.0251, 1e-3}, Checkpoint{30, 2., 2e-3}}) {
            while (pass < checkpoint.pass) {
                estimate          = richardsonLucyPass<double>(measured, estimate, .1, 2.).estimate;
                const double next = rmsWidth(x, estimate);
                expect(lt(next, previous)) << std::format("narrower after pass {}", pass + 1);
                previous = next;
                ++pass;
            }
            expect(approx(previous, checkpoint.width, checkpoint.tolerance)) << std::format("width after {} passes", checkpoint.pass);
        }
    };

    "the misfit is the rms of the blurred estimate against the data: the data's own rms for an empty estimate, near zero for the true profile of noise-free data"_test = [] {
        const std::vector<double> x        = gridOf(-30., 30., .1);
        const std::vector<double> measured = gaussianOn(x, 0., std::sqrt(8.));
        const double              rmsData  = std::sqrt(std::transform_reduce(measured.begin(), measured.end(), 0., std::plus{}, [](double d) { return d * d; }) / static_cast<double>(measured.size()));
        expect(approx(richardsonLucyPass<double>(measured, std::vector<double>(x.size(), 0.), .1, 2.).misfit, rmsData, 1e-12));
        const std::vector<double> truth = gaussianOn(x, 0., 2.) | std::views::transform([](double u) { return u * std::sqrt(2.); }) | std::ranges::to<std::vector>(); // a blur of width 2 lowers the peak by 2/√8
        expect(lt(richardsonLucyPass<double>(measured, truth, .1, 2.).misfit, 1e-4 * rmsData));
    };

    "each pass scores the estimate it started from; the next invocation's first pass sends the scores over the passes, and the pass named by shown_pass sends its estimate"_test = [] {
        gr::DataSet<float> dataSet;
        dataSet.axis_values   = {std::pmr::vector<float>{0.f, .5f, 1.f, 1.5f, 2.f}};
        dataSet.extents       = {5};
        dataSet.signal_names  = {"measured"};
        dataSet.signal_values = {0.f, 1.f, 4.f, 1.f, 0.f};
        RichardsonLucyStep<float> step;
        step.psf_sigma  = .5f;
        step.shown_pass = 2U;
        auto report     = step.pass(dataSet);
        expect(!report.error.has_value() && !report.misfit.has_value()) << "the first invocation has no invocation before it";
        report = step.pass(std::move(report.next));

        step._reference = {0.f, 0.f, 6.f, 0.f, 0.f};
        report          = step.pass(dataSet);
        expect(report.error.has_value() && report.misfit.has_value()) << fatal << "a new invocation sends the scores of the one before";
        expect(eq(report.error->signalValues(0UZ).size(), 2UZ) && eq(report.misfit->signalValues(0UZ).size(), 2UZ)) << "one score per pass";
        expect(std::ranges::all_of(report.error->signalValues(0UZ), [](float e) { return std::isnan(e); })) << "without a reference the error is NaN";
        expect(std::ranges::equal(report.error->axis_values[0], std::vector{0.f, 1.f})) << "over the passes, from 0";
        expect(!report.shown.has_value());
        report = step.pass(std::move(report.next));
        expect(!report.shown.has_value());
        const std::vector<float> afterTwoPasses = [&] {
            const std::span<const float> u = report.next.signalValues(1UZ);
            return std::vector<float>(u.begin(), u.end());
        }();
        report = step.pass(std::move(report.next));
        expect(report.shown.has_value()) << fatal << "pass 2 sends its starting estimate";
        expect(std::ranges::equal(report.shown->signalValues(1UZ), afterTwoPasses));
        expect(!step.pass(std::move(report.next)).shown.has_value()) << "and only pass 2";

        report = step.pass(dataSet);
        expect(report.error.has_value()) << fatal;
        expect(eq(report.error->signalValues(0UZ).size(), 4UZ)) << "four passes ran";
        const float uEqualsD = std::sqrt((1.f + 4.f + 1.f) / 5.f); // u = d against the reference: (0, 1, -2, 1, 0)
        expect(approx(report.error->signalValues(0UZ)[0], uEqualsD, 1e-6f)) << "pass 0 scores u = d";
    };

    "a monitor response far wider than the profile spreads its sum evenly"_test = [] {
        const auto pass = richardsonLucyPass<double>(std::vector{4., 0., 0., 0.}, std::vector{4., 0., 0., 0.}, 1e-12, 1e6); // 4e18 grid steps wide
        expect(approx(pass.misfit, std::sqrt((3. * 3. + 3. * 1.) / 4.), 1e-9)) << "seen through it, 4 at one of four points is 1 at each";
    };

    "without a monitor response a pass returns the measured profile"_test = [] {
        const std::vector<double> measured{0., 1., 3., 1., 0.};
        const std::vector<double> estimate{1., 1., 1., 1., 1.};
        expect(richardsonLucyPass<double>(measured, estimate, .1, 0.).estimate == measured);
    };

    "a DataSet of the measured profile alone gains the estimate as its second signal, one pass on from u = d"_test = [] {
        gr::DataSet<float> dataSet;
        dataSet.axis_values       = {std::pmr::vector<float>{0.f, .5f, 1.f, 1.5f, 2.f}};
        dataSet.extents           = {5};
        dataSet.signal_names      = {"measured"};
        dataSet.signal_quantities = {"charge"};
        dataSet.signal_units      = {"C"};
        dataSet.signal_values     = {0.f, 1.f, 4.f, 1.f, 0.f};
        RichardsonLucyStep<float> step;
        step.psf_sigma                    = .5f;
        const gr::DataSet<float> once     = step.pass(dataSet).next;
        const std::vector<float> measured = {0.f, 1.f, 4.f, 1.f, 0.f};
        expect(eq(once.size(), 2UZ)) << fatal;
        expect(eq(std::string_view(once.signal_names[1]), std::string_view("estimate")));
        expect(eq(std::string_view(once.signal_units[1]), std::string_view("C")));
        expect(std::ranges::equal(once.signalValues(0UZ), measured)) << "the measured profile is kept";
        expect(std::ranges::equal(once.signalValues(1UZ), richardsonLucyPass<float>(measured, measured, .5f, .5f).estimate)) << "the estimate is one pass from u = d";
        const gr::DataSet<float> twice = step.pass(once).next;
        expect(eq(twice.size(), 2UZ)) << "a second pass adds no signal";
        expect(gt(twice.signalValues(1UZ)[2], once.signalValues(1UZ)[2])) << "and sharpens the peak further";
    };

    "a negative measured sample starts its estimate at zero, and passes keep every estimate non-negative"_test = [] {
        gr::DataSet<float> dataSet;
        dataSet.axis_values   = {std::pmr::vector<float>{0.f, .5f, 1.f, 1.5f, 2.f}};
        dataSet.extents       = {5};
        dataSet.signal_names  = {"measured"};
        dataSet.signal_values = {.2f, -.5f, 4.f, 1.f, -.1f};
        RichardsonLucyStep<float> step;
        step.psf_sigma         = .5f;
        gr::DataSet<float> out = step.pass(dataSet).next;
        for (int pass = 1; pass <= 20; ++pass) {
            expect(std::ranges::all_of(out.signalValues(1UZ), [](float u) { return u >= 0.f; })) << std::format("non-negative after pass {}", pass);
            out = step.pass(std::move(out)).next;
        }
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
