#include "ImGuiTestApp.hpp"
#include "TestSinks.hpp"

#include <boost/ut.hpp>

#include "charts/YYChart.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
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
constexpr std::size_t kSampleCount = 400UZ;
constexpr double      kSampleRate  = 100.0;

struct SignalDescription {
    std::string quantity;
    std::string unit;
    std::size_t sampleCount = kSampleCount;
};

struct TestState {
    std::vector<std::shared_ptr<SignalSink>> sinks; // the registry does not keep them
    std::unique_ptr<charts::YYChart>         chart;
    std::size_t                              numCharts = 0UZ;

    /// the chart marks every point it draws, so that the test can count them
    void showChartOfSignals(const std::vector<SignalDescription>& signals) {
        ++numCharts;
        auto newChart              = std::make_unique<charts::YYChart>();
        newChart->chart_name.value = std::format("chart{}", numCharts);
        newChart->scatter.value    = true;
        sinks.clear();
        for (const SignalDescription& signal : signals) {
            auto sink                     = test::makeTestStreamingSink(std::format("chart{}_signal{}", numCharts, sinks.size()));
            sink->metadata.signalQuantity = signal.quantity;
            sink->metadata.signalUnit     = signal.unit;
            for (std::size_t i = 0UZ; i < signal.sampleCount; ++i) {
                const double seconds = static_cast<double>(i) / kSampleRate;
                sink->pushSample(seconds, static_cast<float>(std::sin(seconds + static_cast<double>(sinks.size()))));
            }
            std::ignore = charts::SinkRegistry::instance().registerSink(sink);
            newChart->data_sinks.value.emplace_back(sink->name());
            sinks.push_back(std::move(sink));
        }
        chart = std::move(newChart);
    }

    [[nodiscard]] std::size_t drawChartAndCountMarkers(ImGuiTestContext* ctx) const {
        ctx->Yield(2); // ImPlot fits the axes to the data one frame after it is drawn
        return chart->drawnMarkers();
    }

    [[nodiscard]] std::size_t numEnabledYAxes() const {
        const ImPlotPlot* plot = ImPlot::GetCurrentContext()->Plots.GetByKey(chart->_lastDrawnPlotId);
        if (plot == nullptr) {
            return 0UZ;
        }
        return static_cast<std::size_t>(std::ranges::count_if(std::array{ImAxis_Y1, ImAxis_Y2, ImAxis_Y3}, [plot](ImAxis axis) { return plot->Axes[axis].Enabled; }));
    }
};

TestState* gState = nullptr;
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* signalsTest = IM_REGISTER_TEST(engine(), "yychart", "any number of signals");

        signalsTest->GuiFunc = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(kChartPos);
            ImGui::SetNextWindowSize(kChartSize);
            imw::Window window("Chart", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            if (gState->chart) {
                std::ignore = gState->chart->draw(charts::makeChartDrawConfig(charts::ChartMode::View));
            }
        };

        signalsTest->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            const SignalDescription voltage{.quantity = "voltage", .unit = "V"};
            const SignalDescription current{.quantity = "current", .unit = "A"};
            const SignalDescription power{.quantity = "power", .unit = "W"};
            const SignalDescription temperature{.quantity = "temperature", .unit = "K"};

            "one signal is drawn over time"_test = [ctx, &voltage] {
                gState->showChartOfSignals({voltage});
                expect(eq(gState->drawChartAndCountMarkers(ctx), kSampleCount));
                const std::optional<ImPlotRange> timeRange = gState->chart->lastDrawnAxisRange(ImAxis_X1);
                expect(timeRange.has_value()) << fatal;
                expect(le(timeRange->Min, 0.0) && ge(timeRange->Max, static_cast<double>(kSampleCount - 1UZ) / kSampleRate)) << "the X axis spans the samples' times";
                captureScreenshot(*ctx, "//Chart");
            };

            "every signal after the first is drawn against the first"_test = [ctx, &voltage, &current] {
                gState->showChartOfSignals({voltage, current});
                expect(eq(gState->drawChartAndCountMarkers(ctx), kSampleCount));
                gState->showChartOfSignals({voltage, current, current, current});
                expect(eq(gState->drawChartAndCountMarkers(ctx), 3UZ * kSampleCount));
                const std::optional<ImPlotRange> firstSignalRange = gState->chart->lastDrawnAxisRange(ImAxis_X1);
                expect(firstSignalRange.has_value()) << fatal;
                expect(lt(firstSignalRange->Max, static_cast<double>(kSampleCount - 1UZ) / kSampleRate)) << "the X axis spans the first signal's values, not the time";
                captureScreenshot(*ctx, "//Chart");
            };

            "signals share a Y axis per quantity, and those beyond the third axis are left out"_test = [ctx, &voltage, &current, &power, &temperature] {
                gState->showChartOfSignals({voltage, current, current});
                expect(eq(gState->drawChartAndCountMarkers(ctx), 2UZ * kSampleCount));
                expect(eq(gState->numEnabledYAxes(), 1UZ)) << "one quantity";

                gState->showChartOfSignals({voltage, current, power});
                expect(eq(gState->drawChartAndCountMarkers(ctx), 2UZ * kSampleCount));
                expect(eq(gState->numEnabledYAxes(), 2UZ)) << "two quantities";

                gState->showChartOfSignals({voltage, current, power, temperature, voltage});
                expect(eq(gState->drawChartAndCountMarkers(ctx), 3UZ * kSampleCount)) << "the fourth quantity has no axis";
                expect(eq(gState->numEnabledYAxes(), 3UZ));
            };

            "at most n_history points per signal are drawn, and only as many as both signals have"_test = [ctx, &voltage, &current, &power] {
                constexpr gr::Size_t kHistory = 50U;
                for (const std::vector<SignalDescription>& signals : {std::vector{voltage}, std::vector{voltage, current}, std::vector{voltage, current, power}}) {
                    gState->showChartOfSignals(signals);
                    gState->chart->n_history = kHistory;
                    const std::size_t curves = std::max(signals.size() - 1UZ, 1UZ);
                    expect(eq(gState->drawChartAndCountMarkers(ctx), curves * kHistory)) << signals.size() << "signals";
                }

                constexpr std::size_t kShortSampleCount = 30UZ;
                SignalDescription     shortCurrent      = current;
                shortCurrent.sampleCount                = kShortSampleCount;
                gState->showChartOfSignals({voltage, shortCurrent});
                expect(eq(gState->drawChartAndCountMarkers(ctx), kShortSampleCount));
                gState->showChartOfSignals({voltage, shortCurrent, power});
                expect(eq(gState->drawChartAndCountMarkers(ctx), kShortSampleCount + kSampleCount));
            };

            "a hidden signal takes its curve away, a hidden first signal all of them"_test = [ctx, &voltage, &current, &power] {
                gState->showChartOfSignals({voltage, current, power});
                gState->sinks[1]->metadata.visible = false;
                expect(eq(gState->drawChartAndCountMarkers(ctx), kSampleCount));
                gState->sinks[1]->metadata.visible = true;
                gState->sinks[0]->metadata.visible = false;
                expect(eq(gState->drawChartAndCountMarkers(ctx), 0UZ));

                for (const std::vector<SignalDescription>& signals : {std::vector{voltage}, std::vector{voltage, current}}) {
                    gState->showChartOfSignals(signals);
                    gState->sinks.back()->metadata.visible = false;
                    expect(eq(gState->drawChartAndCountMarkers(ctx), 0UZ)) << signals.size() << "signals";
                }
            };

            "without samples or signals nothing is drawn"_test = [ctx, &voltage, &current, &power] {
                SignalDescription empty = voltage;
                empty.sampleCount       = 0UZ;
                for (const std::vector<SignalDescription>& signals : {std::vector<SignalDescription>{}, std::vector{empty}, std::vector{empty, current}, std::vector{empty, current, power}}) {
                    gState->showChartOfSignals(signals);
                    expect(eq(gState->drawChartAndCountMarkers(ctx), 0UZ)) << signals.size() << "signals";
                }
            };

            "a line instead of markers marks no points"_test = [ctx, &voltage, &current, &power] {
                gState->showChartOfSignals({voltage, current, power});
                gState->chart->scatter = false;
                expect(eq(gState->drawChartAndCountMarkers(ctx), 0UZ));
                captureScreenshot(*ctx, "//Chart");
            };
            gState->chart.reset();
            gState->sinks.clear();
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "yychart";
    TestApp app(options);
    app.initImGui();

    TestState state;
    gState            = std::addressof(state);
    const bool result = app.runTests();
    gState            = nullptr;
    return result ? 0 : 1;
}
