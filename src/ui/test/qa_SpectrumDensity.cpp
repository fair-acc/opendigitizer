#include "ImGuiTestApp.hpp"
#include "TestSinks.hpp"

#include <boost/ut.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace gr::od;

using namespace boost;
using namespace boost::ut;

namespace {
constexpr ImVec2      kChartPos{50.f, 50.f};
constexpr ImVec2      kChartSize{640.f, 400.f};
constexpr std::size_t kBinCount               = 16UZ;
constexpr float       kBinWidth               = 100.f;
constexpr double      kMinAmplitude           = -100.0;
constexpr double      kMaxAmplitude           = 0.0;
constexpr gr::Size_t  kAmplitudeRows          = 10U; // 10 dB each
constexpr float       kAmplitude              = -35.f;
constexpr std::size_t kRowForAmplitude        = 3UZ; // counted from the maximum
constexpr std::size_t kHeldSpectra            = 10UZ;
constexpr int         kFramesUntilAxesFitData = 2; // ImPlot fits the axes to the data one frame after it is drawn

gr::DataSet<float> makeSpectrum(const std::array<float, kBinCount>& amplitudes) {
    gr::DataSet<float> spectrum;
    spectrum.axis_names = {"frequency"};
    spectrum.axis_units = {"Hz"};
    spectrum.axis_values.resize(1UZ);
    for (std::size_t bin = 1UZ; bin <= kBinCount; ++bin) {
        spectrum.axis_values[0].push_back(kBinWidth * static_cast<float>(bin));
    }
    spectrum.extents           = {static_cast<std::int32_t>(kBinCount)};
    spectrum.signal_names      = {"magnitude"};
    spectrum.signal_quantities = {"magnitude"};
    spectrum.signal_units      = {"dB"};
    spectrum.signal_values.assign(amplitudes.begin(), amplitudes.end());
    return spectrum;
}

std::array<float, kBinCount> constantAmplitudes(float amplitude) {
    std::array<float, kBinCount> amplitudes{};
    amplitudes.fill(amplitude);
    return amplitudes;
}

struct TestState {
    std::shared_ptr<SignalSink>              sink; // the registry does not keep it
    std::unique_ptr<charts::SpectrumDensity> chart;
    std::size_t                              numCharts = 0UZ;

    void pushSpectra(std::size_t count, float amplitude = kAmplitude) {
        const auto guard = sink->dataGuard();
        for (std::size_t i = 0UZ; i < count; ++i) {
            sink->pushDataSet(makeSpectrum(constantAmplitudes(amplitude)));
        }
    }

    /// a chart which never forgets, so that its cells count spectra
    void showChart() {
        ++numCharts;
        sink                                    = test::makeTestDataSetSink(std::format("spectrum{}", numCharts), kHeldSpectra);
        std::ignore                             = charts::SinkRegistry::instance().registerSink(sink);
        chart                                   = std::make_unique<charts::SpectrumDensity>();
        chart->chart_name.value                 = std::format("density{}", numCharts);
        chart->data_sinks.value                 = {std::string(sink->name())};
        chart->amplitude_bins.value             = kAmplitudeRows;
        chart->histogram_decay_tau_frames.value = 0U;
        chart->trace_decay_tau_frames.value     = 0U;
        chart->y_min.value                      = kMinAmplitude;
        chart->y_max.value                      = kMaxAmplitude;
    }

    [[nodiscard]] const charts::DensityGrid& densityGrid() const { return chart->_density._grid; }

    [[nodiscard]] std::size_t countedValues() const { return static_cast<std::size_t>(std::accumulate(densityGrid().cells.begin(), densityGrid().cells.end(), 0.f)); }

    [[nodiscard]] std::size_t countedValuesInRow(std::size_t row) const {
        const auto cells = std::span(densityGrid().cells).subspan(row * densityGrid().columns, densityGrid().columns);
        return static_cast<std::size_t>(std::accumulate(cells.begin(), cells.end(), 0.f));
    }
};

TestState* gState = nullptr;
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* densityTest = IM_REGISTER_TEST(engine(), "spectrum_density", "density of successive spectra");

        densityTest->GuiFunc = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(kChartPos);
            ImGui::SetNextWindowSize(kChartSize);
            imw::Window window("Chart", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            if (gState->chart) {
                std::ignore = gState->chart->draw(charts::makeChartDrawConfig(charts::ChartMode::View));
            }
        };

        densityTest->TestFunc = [](ImGuiTestContext* ctx) {
            "each spectrum is counted once, however often the chart is drawn, in the row of its amplitude"_test = [ctx] {
                gState->showChart();
                ctx->Yield(kFramesUntilAxesFitData);
                expect(gState->densityGrid().cells.empty()) << "nothing to count yet";

                gState->pushSpectra(3UZ);
                ctx->Yield(kFramesUntilAxesFitData);
                expect(eq(gState->countedValues(), 3UZ * kBinCount));
                gState->pushSpectra(2UZ);
                ctx->Yield(kFramesUntilAxesFitData);
                expect(eq(gState->countedValues(), 5UZ * kBinCount));
                expect(eq(gState->countedValuesInRow(kRowForAmplitude), gState->countedValues())) << "every value has the same amplitude";
                captureScreenshot(*ctx, "//Chart");
            };

            "another amplitude range or number of rows starts the density anew"_test = [ctx] {
                gState->showChart();
                gState->pushSpectra(4UZ);
                ctx->Yield(kFramesUntilAxesFitData);
                gState->chart->y_min = kMinAmplitude / 2.0;
                ctx->Yield(kFramesUntilAxesFitData);
                gState->pushSpectra(1UZ);
                ctx->Yield(kFramesUntilAxesFitData);
                expect(eq(gState->countedValues(), kBinCount)) << "the earlier counts belong to other amplitudes";

                gState->chart->amplitude_bins = 2U * kAmplitudeRows;
                gState->pushSpectra(1UZ);
                ctx->Yield(kFramesUntilAxesFitData);
                expect(eq(gState->densityGrid().rows, std::size_t{2U * kAmplitudeRows}));
                expect(eq(gState->countedValues(), kBinCount));
            };

            "a reset counts the spectra which the signal still holds"_test = [ctx] {
                gState->showChart();
                for (std::size_t i = 0UZ; i < 2UZ; ++i) {
                    gState->pushSpectra(kHeldSpectra);
                    ctx->Yield(kFramesUntilAxesFitData);
                }
                expect(eq(gState->countedValues(), 2UZ * kHeldSpectra * kBinCount));
                gState->chart->reset();
                ctx->Yield(kFramesUntilAxesFitData);
                expect(eq(gState->countedValues(), kHeldSpectra * kBinCount));
            };

            "the hold and average traces cover every spectrum"_test = [ctx] {
                constexpr float kLow  = -80.f;
                constexpr float kHigh = -20.f;
                gState->showChart();
                gState->chart->show_max_hold = true;
                gState->chart->show_min_hold = true;
                gState->chart->show_average  = true;
                gState->pushSpectra(1UZ, kLow);
                gState->pushSpectra(1UZ, kHigh);
                ctx->Yield(kFramesUntilAxesFitData);
                const auto isConstant = [](std::span<const float> trace, float value) { return trace.size() == kBinCount && std::ranges::all_of(trace, [value](float sample) { return std::abs(sample - value) < 1e-3f; }); };
                expect(isConstant(gState->chart->_traces.maxHold(), kHigh)) << "max hold";
                expect(isConstant(gState->chart->_traces.minHold(), kLow)) << "min hold";
                expect(isConstant(gState->chart->_traces.average(), .5f * (kLow + kHigh))) << "average";
            };

            "a logarithmic frequency axis spreads the bins over the columns of its range"_test = [ctx] {
                gState->showChart();
                gState->chart->setAxisScale(charts::AxisKind::X, charts::AxisScale::Log10);
                gState->chart->setAxisConstraintField(charts::AxisKind::X, 0UZ, "min", kBinWidth);
                gState->chart->setAxisConstraintField(charts::AxisKind::X, 0UZ, "max", kBinWidth * static_cast<float>(kBinCount));
                gState->pushSpectra(1UZ);
                ctx->Yield(kFramesUntilAxesFitData);
                expect(eq(gState->densityGrid().columns, charts::kLogSpectrumColumns));
                expect(eq(gState->countedValuesInRow(kRowForAmplitude), charts::kLogSpectrumColumns)) << "columns between two bins are filled";
            };

            "zooming in with the wheel ends the automatic amplitude range and keeps the zoomed one"_test = [ctx] {
                gState->showChart();
                gState->chart->y_auto_scale = true;
                gState->pushSpectra(1UZ);
                ctx->Yield(kFramesUntilAxesFitData);
                expect(gState->chart->y_auto_scale.value) << "drawing alone changes nothing";
                ctx->MouseMoveToPos(kChartPos + kChartSize * .5f);
                ctx->MouseWheelY(1.f);
                test::waitUntil(ctx, "the amplitude range is no longer automatic", [] { return !gState->chart->y_auto_scale.value; });
                expect(lt(gState->chart->y_max.value - gState->chart->y_min.value, kMaxAmplitude - kMinAmplitude)) << "a smaller range is shown";
            };
            gState->chart.reset();
            gState->sink.reset();
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "spectrum_density";
    TestApp app(options);
    app.initImGui();

    TestState state;
    gState            = std::addressof(state);
    const bool result = app.runTests();
    state.chart.reset(); // its textures need the GL context
    gState = nullptr;
    return result ? 0 : 1;
}
