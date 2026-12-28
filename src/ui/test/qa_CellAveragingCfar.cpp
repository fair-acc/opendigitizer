#include "../blocks/CellAveragingCfar.hpp"

#include <boost/ut.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <numeric>
#include <random>
#include <vector>

using namespace boost::ut;
using namespace gr::od;

namespace {

[[nodiscard]] CellAveragingCfar<double> cfarOf(gr::Size_t referenceCells, gr::Size_t guardCells, gr::Size_t cellSpacing, double falseAlarmProbability) {
    CellAveragingCfar<double> cfar;
    cfar.reference_cells         = referenceCells;
    cfar.guard_cells             = guardCells;
    cfar.cell_spacing            = cellSpacing;
    cfar.false_alarm_probability = falseAlarmProbability;
    cfar.start();
    return cfar;
}

} // namespace

const suite<"CellAveragingCfar"> cfarTests = [] {
    "the upper tail of Student's t matches the closed forms for one and two degrees of freedom"_test = [] {
        for (const double t : {0., .5, 1., 2.5, 4., 40.}) {
            const double cauchy = .5 - std::atan(t) / std::numbers::pi;
            const double twoDof = .5 * (1. - t / std::sqrt(t * t + 2.));
            expect(approx(studentTUpperTail(t, 1UZ), cauchy, 1e-12)) << std::format("nu = 1, t = {}", t);
            expect(approx(studentTUpperTail(t, 2UZ), twoDof, 1e-12)) << std::format("nu = 2, t = {}", t);
        }
    };

    "the threshold factor is the t quantile of printed tables"_test = [] {
        struct Row {
            std::size_t nu;
            double      p;
            double      tableValue;
        };
        for (const Row& row : {Row{2UZ, .05, 2.920}, Row{8UZ, 1e-3, 4.501}, Row{16UZ, 1e-2, 2.583}, Row{16UZ, 1e-3, 3.686}, Row{30UZ, 1e-3, 3.385}}) {
            expect(approx(studentTUpperQuantile(row.nu, row.p), row.tableValue, 1e-3)) << std::format("t(1 - {}; {})", row.p, row.nu);
        }
    };

    // ground truth: for independent zero-mean Gaussian cells, a cell over the rms of N others is t-distributed with N degrees of freedom, whatever their variance
    "noise alone crosses the threshold with the false-alarm probability, at any noise level"_test = [] {
        for (const double sigma : {1., 1000.}) {
            CellAveragingCfar<double>        cfar = cfarOf(16U, 2U, 1U, 1e-2);
            std::mt19937_64                  rng(7U);
            std::normal_distribution<double> noise(0., sigma);
            constexpr std::size_t            kSamples   = 400'000UZ;
            std::size_t                      detections = 0UZ;
            for (std::size_t i = 0UZ; i < kSamples; ++i) {
                detections += std::get<2>(cfar.processOne(noise(rng))) > 0. ? 1UZ : 0UZ;
            }
            const double rate = static_cast<double>(detections) / static_cast<double>(kSamples);
            expect(approx(rate, 1e-2, 1e-3)) << std::format("sigma {}: false-alarm rate {}", sigma, rate);
        }
    };

    "a matched filter's noise crosses at the false-alarm probability only when the reference cells are spaced beyond its correlation"_test = [] {
        std::vector<double> reference; // a Gaussian pulse of rms width 2 samples, cut at 4 widths
        for (int i = -8; i <= 8; ++i) {
            reference.push_back(std::exp(-.5 * (i / 2.) * (i / 2.)));
        }
        struct Row {
            gr::Size_t cellSpacing;
            double     lowest;
            double     highest;
        };
        for (const Row& row : {Row{8U, .009, .011}, Row{1U, .015, 1.}}) {
            CellAveragingCfar<double>        cfar = cfarOf(32U, 12U, row.cellSpacing, 1e-2);
            std::mt19937_64                  rng(11U);
            std::normal_distribution<double> noise(0., 1.);
            std::vector<double>              history(reference.size(), 0.);
            constexpr std::size_t            kSamples   = 1'000'000UZ;
            std::size_t                      detections = 0UZ;
            for (std::size_t i = 0UZ; i < kSamples; ++i) {
                std::ranges::rotate(history, history.begin() + 1);
                history.back()        = noise(rng);
                const double filtered = std::inner_product(history.begin(), history.end(), reference.begin(), 0.);
                detections += std::get<2>(cfar.processOne(filtered)) > 0. ? 1UZ : 0UZ;
            }
            const double rate = static_cast<double>(detections) / static_cast<double>(kSamples);
            expect(rate >= row.lowest && rate <= row.highest) << std::format("cells every {} samples: false-alarm rate {}", row.cellSpacing, rate);
        }
    };

    "a pulse well above the noise is detected at its own sample, half a window later, and its neighbours in the guard cells do not raise its threshold"_test = [] {
        CellAveragingCfar<double>        cfar = cfarOf(16U, 2U, 1U, 1e-3);
        std::mt19937_64                  rng(3U);
        std::normal_distribution<double> noise(0., 1.);
        std::vector<double>              input;
        std::vector<double>              delayed;
        std::vector<double>              detected;
        for (std::size_t i = 0UZ; i < 200UZ; ++i) {
            const double pulse = i == 100UZ ? 20. : (i == 99UZ || i == 101UZ ? 15. : 0.);
            input.push_back(pulse + noise(rng));
            const auto [out, threshold, detection] = cfar.processOne(input.back());
            delayed.push_back(out);
            detected.push_back(detection);
        }
        constexpr std::size_t kLag = 2UZ + 1UZ + (16UZ / 2UZ - 1UZ);
        expect(eq(delayed[100UZ + kLag], input[100UZ])) << "the output is the input, half a window later";
        expect(eq(detected[100UZ + kLag], 1.)) << "the pulse";
        expect(eq(detected[99UZ + kLag], 1.) && eq(detected[101UZ + kLag], 1.)) << "its neighbours, guarded from each other";
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
