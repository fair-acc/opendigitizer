#include "../blocks/PpgSource.hpp"

#include <boost/ut.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <numeric>
#include <vector>

using namespace boost::ut;
using namespace gr::od;

const suite<"PpgSource"> ppgSourceTests = [] {
    "the ratio of ratios follows from Prahl's extinction table: 0.263, 0.339, 0.665 and 1.127 at SpO2 100, 97, 85 and 70 %"_test = [] {
        struct Row {
            double saturation;
            double ratio; // (S 319.6 + (1 - S) 3226.56) / (S 1214 + (1 - S) 693.44), by hand
        };
        for (const Row& row : {Row{1., .2633}, Row{.97, .3395}, Row{.85, .6652}, Row{.70, 1.1265}}) {
            expect(approx(PpgSource::ratioOfRatios(row.saturation), row.ratio, 1e-4)) << std::format("S = {}", row.saturation);
        }
    };

    "the slots' pulsatile over steady parts, red over infrared, is the ratio of ratios, and the dark slot stays dark"_test = [] {
        for (const float spo2 : {70.f, 97.f}) {
            PpgSource ppg;
            ppg.spo2 = spo2;
            ppg.start();
            std::vector<double> red;
            std::vector<double> infrared;
            double              darkest = 0.;
            for (std::size_t frame = 0UZ; frame < 3000UZ; ++frame) { // 10 s at 300 Hz: 12 whole beats at 72 /min
                const auto [r, i, d] = ppg.processOne(1U);
                red.push_back(static_cast<double>(r));
                infrared.push_back(static_cast<double>(i));
                darkest = std::max(darkest, static_cast<double>(std::abs(d)));
            }
            const auto acOverDc = [](const std::vector<double>& x) {
                const double mean   = std::accumulate(x.begin(), x.end(), 0.) / static_cast<double>(x.size());
                const double square = std::inner_product(x.begin(), x.end(), x.begin(), 0.) / static_cast<double>(x.size());
                return std::sqrt(square - mean * mean) / mean;
            };
            const double expected = PpgSource::ratioOfRatios(static_cast<double>(spo2) / 100.);
            expect(approx(acOverDc(red) / acOverDc(infrared), expected, 5e-3 * expected)) << std::format("SpO2 {} %", spo2);
            expect(eq(darkest, 0.));
        }
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
