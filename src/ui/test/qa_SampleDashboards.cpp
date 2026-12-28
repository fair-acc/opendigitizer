#include "App.hpp"
#include "DashboardBlocks.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"
#include "WavFixture.hpp"
#include <fair/picoscope/Picoscope.hpp>
#include <fair/picoscope/SimulatedPicoscope.hpp>

#include <gnuradio-4.0/fileio/WavBlocks.hpp>

#include <boost/ut.hpp>

#include <Dashboard.hpp>
#include <DashboardPage.hpp>
#include <ToolbarView.hpp>
#include <charts/SinkRegistry.hpp>
#include <charts/TextChart.hpp>
#include <utils/ShaderHelper.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

CMRC_DECLARE(sample_dashboards);

using namespace gr::od;
using namespace boost::ut;

namespace {

// their sources need hardware or a service: a PicoScope, an RTL-SDR, a camera, a microphone array, an OpenCMW service
constexpr std::array kNeedsHardware{"FMRadio.grc", "PulsedPowerDemo.grc", "ExAcousticCamera.grc", "ExCameraDemo.grc", "ExLocalisationActive.grc"};

struct TestState : test::TestDashboardRunner {
    std::shared_ptr<DashboardPage> dashboardPage;
    ToolbarView                    toolbar;
    GLint                          framebufferAfterDraw = 0; // read on the render thread: the test function runs where no GL context is current
};

TestState* gState = nullptr;

std::vector<std::string> sampleDashboards() {
    std::vector<std::string> dashboards;
    for (const auto& entry : cmrc::sample_dashboards::get_filesystem().iterate_directory("assets/sampleDashboards")) {
        if (entry.is_file() && entry.filename().ends_with(".grc")) {
            dashboards.push_back(entry.filename());
        }
    }
    std::ranges::sort(dashboards);
    return dashboards;
}

// the localisation dashboards' phase layer runs in the "fork 440 Hz" band only, not in the default broadband one
constexpr std::string_view kIdleByDefault = "phase";

std::vector<std::string> chartSourcesWithoutData(const Dashboard& dashboard, std::string_view dashboardName) {
    std::vector<std::string> missing;
    for (const auto& uiWindow : dashboard.uiWindows) {
        for (const std::string& name : grc_compat::getBlockSinkNames(uiWindow.block.get())) {
            if (dashboardName.starts_with("ExLocalisation") && name == kIdleByDefault) {
                continue;
            }
            const auto sink = charts::SinkRegistry::instance().findSink([&name](const auto& s) { return s.name() == name; });
            if (sink == nullptr) {
                missing.push_back(std::format("{}: '{}' (no sink)", uiWindow.window->name, name));
                continue;
            }
            const DataGuard guard = sink->dataGuard();
            if (sink->totalSampleCount() == 0UZ && !sink->hasDataSets() && sink->events().empty()) {
                missing.push_back(std::format("{}: '{}'", uiWindow.window->name, name));
            }
        }
    }
    return missing;
}

/// `read` of the sink of that name while its data is held; `missing` where there is none
template<typename Read>
std::invoke_result_t<Read, SignalSink&> ofSink(std::string_view sinkName, std::invoke_result_t<Read, SignalSink&> missing, Read read) {
    const auto sink = charts::SinkRegistry::instance().findSink([sinkName](const auto& s) { return s.name() == sinkName; });
    if (sink == nullptr) {
        return missing;
    }
    const DataGuard guard = sink->dataGuard();
    return read(*sink);
}

std::size_t frameCount(std::string_view sinkName) {
    return ofSink(sinkName, 0UZ, [](SignalSink& sink) -> std::size_t { return sink.totalSampleCount(); });
}

std::string newestCaption(std::string_view sinkName) {
    return ofSink(sinkName, {}, [&](SignalSink& sink) -> std::string {
        const DatedMap* holder = charts::TextChart::holderOf(sink.events(), "text");
        return holder == nullptr ? std::string{} : charts::TextChart::textOf(*holder, "text").value_or("");
    });
}

std::size_t unsettledPopulations(std::string_view sinkName) { // of the newest frame, r below 2.9: x deviates from the fixed point 1 - 1/r (May, 1976)
    return ofSink(sinkName, 0UZ, [&](SignalSink& sink) -> std::size_t {
        if (!sink.hasDataSets()) {
            return 0UZ;
        }
        const gr::DataSet<float>& newest = sink.dataSets().back();
        if (newest.axis_values.empty()) { // the empty value the scheduler primes a feedback loop with
            return 0UZ;
        }
        const auto  rs    = std::span(newest.axis_values[0]);
        const auto  xs    = newest.signalValues(0UZ);
        std::size_t count = 0UZ;
        for (std::size_t i = 0UZ; i < rs.size(); ++i) {
            const double r = static_cast<double>(rs[i]);
            count += r < 2.9 && std::abs(static_cast<double>(xs[i]) - (1.0 - 1.0 / r)) > 1e-3 ? 1UZ : 0UZ;
        }
        return count;
    });
}

double crossingFrequency(std::string_view sinkName, double sampleRate, std::size_t count) { // [Hz] of a sine from its sign changes among the newest `count` samples; NaN before they arrived
    return ofSink(sinkName, std::numeric_limits<double>::quiet_NaN(), [&](SignalSink& sink) -> double {
        const SampleWindow newest = sink.samples().newest(count);
        if (newest.size() < count) {
            return std::numeric_limits<double>::quiet_NaN();
        }
        const std::vector<double> values    = SampleWindow::doubles(newest.y, count);
        const auto                crossings = std::ranges::count_if(std::views::zip(values, values | std::views::drop(1)), [](const auto& pair) { return std::signbit(std::get<0>(pair)) != std::signbit(std::get<1>(pair)); });
        return static_cast<double>(crossings) * sampleRate / (2. * static_cast<double>(count));
    });
}

bool outputsCarry(std::array<double, 3UZ> frequencies) { // the patch bay's three outputs; 20 ms at 48 kHz: a sign change more or less is 25 Hz
    return std::ranges::all_of(std::views::zip(std::array{"outputA", "outputB", "outputC"}, frequencies), [](const auto& output) { return std::abs(crossingFrequency(std::get<0>(output), 48000., 960UZ) - std::get<1>(output)) <= 30.; });
}

double newestPeak(std::string_view sinkName, std::size_t count) { // largest of the newest `count` samples; NaN before they arrived
    return ofSink(sinkName, std::numeric_limits<double>::quiet_NaN(), [&](SignalSink& sink) -> double {
        const SampleWindow        newest = sink.samples().newest(count);
        const std::vector<double> values = newest.size() < count ? std::vector<double>{} : SampleWindow::doubles(newest.y, count);
        const auto                peak   = std::ranges::max_element(values);
        return peak == values.end() ? std::numeric_limits<double>::quiet_NaN() : *peak;
    });
}

bool plotSpans(double voltageHalfRange, double currentHalfRange) { // a plot shows ±voltageHalfRange on its left Y axis and ±currentHalfRange on its right
    const auto near = [](const ImPlotRange& range, double halfRange) { return std::abs(range.Min + halfRange) < 1e-3 * halfRange && std::abs(range.Max - halfRange) < 1e-3 * halfRange; };
    return test::ImGuiTestApp::findPlot([&](const ImPlotPlot& plot) { return near(plot.Axes[ImAxis_Y1].Range, voltageHalfRange) && near(plot.Axes[ImAxis_Y2].Range, currentHalfRange); }) != nullptr;
}

double estimateDipRatio(std::string_view sinkName) { // of the newest DataSet's estimate (second signal): its least value between -1 and 1 mm over the lower of its values there; 1 for one hump, below 1 for two
    return ofSink(sinkName, 0., [&](SignalSink& sink) -> double {
        if (!sink.hasDataSets() || sink.dataSets().back().size() < 2UZ || sink.dataSets().back().axis_values.empty()) {
            return 0.;
        }
        const gr::DataSet<float>& newest   = sink.dataSets().back();
        const auto                axis     = std::span(newest.axis_values[0]);
        const auto                estimate = newest.signalValues(1UZ);
        const auto                indexAt  = [&](float position) { return static_cast<std::size_t>(std::ranges::lower_bound(axis, position) - axis.begin()); };
        const std::size_t         left     = indexAt(-1.f);
        const std::size_t         right    = indexAt(1.f);
        const float               least    = std::ranges::min(estimate.subspan(left, right - left + 1UZ));
        return static_cast<double>(least / std::min(estimate[left], estimate[right]));
    });
}

double newestFramePeak(std::string_view sinkName) { // largest magnitude of the newest DataSet's first signal; 0 before one arrived
    return ofSink(sinkName, 0., [&](SignalSink& sink) -> double {
        if (!sink.hasDataSets() || sink.dataSets().back().signal_values.empty()) {
            return 0.;
        }
        return static_cast<double>(std::ranges::max(sink.dataSets().back().signalValues(0UZ) | std::views::transform([](float x) { return std::abs(x); })));
    });
}

std::vector<float> newestCurve(std::string_view sinkName) { // the newest DataSet's first signal; empty before one arrived
    return ofSink(sinkName, {}, [&](SignalSink& sink) -> std::vector<float> {
        if (!sink.hasDataSets() || sink.dataSets().back().signal_values.empty()) {
            return {};
        }
        const auto values = sink.dataSets().back().signalValues(0UZ);
        return {values.begin(), values.end()};
    });
}

bool errorTurnsWhileMisfitSettles() { // the error against the truth is least well inside the passes; the misfit to the data falls to just below the noise's rms, 0.005: 0.0043 to 0.0045 in a numpy model over five noise draws
    const std::vector<float> error  = newestCurve("errorSink");
    const std::vector<float> misfit = newestCurve("misfitSink");
    if (error.size() != 3000UZ || misfit.size() != 3000UZ) {
        return false;
    }
    const auto best = static_cast<std::size_t>(std::ranges::min_element(error) - error.begin());
    return best > 50UZ && best < 2000UZ && error.back() > 1.2f * error[best] && misfit.front() > 5.f * misfit.back() && misfit.back() > .003f && misfit.back() < .0055f;
}

bool foldsFull(std::string_view sinkName) { // the newest average combines a full window of 32 rotations
    return ofSink(sinkName, false, [&](SignalSink& sink) -> bool { return sink.hasDataSets() && !sink.dataSets().back().meta_information.empty() && sink.dataSets().back().meta_information[0].value_or<gr::Size_t>(gr::kDataSetCountKey, gr::Size_t{0U}) >= 32U; });
}

bool beamsTop(std::array<double, 3UZ> tops) { // of the beam panels, over the newest 300 samples: the plateau after each beam's 0.5 s ramp
    return std::ranges::all_of(std::views::zip(std::array{"beamASink", "beamBSink", "beamCSink"}, tops), [](const auto& beam) { return std::abs(newestPeak(std::get<0>(beam), 300UZ) - std::get<1>(beam)) <= .5; });
}

bool differenceTop(double expected) { // B − A over the last 0.3 s of its 0.9 s, both tops reached: the pickup's hum, a quarter turn further each cycle, cancels over the four averaged cycles
    const std::vector<float> difference = newestCurve("differenceSink");
    if (difference.size() < 900UZ) {
        return false;
    }
    const auto plateau = std::span(difference).subspan(600UZ, 300UZ);
    return std::abs(std::ranges::fold_left(plateau, 0., std::plus{}) / 300. - expected) <= .5;
}

bool differenceDrawnInItsColour() { // the B − A plot, the one with a y range of -15 to 10: its line and its band in the sink's 0xF4A261, none in ImPlot's own colours
    const ImPlotPlot* plot = test::ImGuiTestApp::findPlot([](const ImPlotPlot& candidate) { return candidate.Axes[ImAxis_Y1].Range.Min == -15. && candidate.Axes[ImAxis_Y1].Range.Max == 10.; });
    if (plot == nullptr) {
        return false;
    }
    const std::vector<ImU32> itemColours = plot->Items.ItemPool.Buf | std::views::transform([](const ImPlotItem& item) { return item.Color & 0x00FFFFFFU; }) | std::ranges::to<std::vector>();
    return !itemColours.empty() && std::ranges::all_of(itemColours, [](ImU32 colour) { return colour == 0x0061A2F4U; }); // ImU32 is 0xAABBGGRR
}

bool receivesWithGain(double gain) { // the antenna dashboard's received 5 Hz tone over 1 s peaks at the picked antenna's gain plus at most its uniform noise, sqrt(3)·0.05
    const double peak = newestPeak("receivedSink", 1000UZ);
    return peak > gain - .03 && peak < gain + .1;
}

double meanLevel(std::string_view sinkName, double fromHz, double toHz) { // over the newest spectrum's bins in [fromHz, toHz); NaN before a spectrum arrives
    return ofSink(sinkName, std::numeric_limits<double>::quiet_NaN(), [&](SignalSink& sink) -> double {
        if (!sink.hasDataSets()) {
            return std::numeric_limits<double>::quiet_NaN();
        }
        const gr::DataSet<float>& newest      = sink.dataSets().back();
        const auto                frequencies = std::span(newest.axis_values[0]);
        const auto                levels      = newest.signalValues(0UZ);
        double                    sum         = 0.;
        std::size_t               count       = 0UZ;
        for (std::size_t i = 0UZ; i < std::min(frequencies.size(), levels.size()); ++i) {
            const double frequency = static_cast<double>(frequencies[i]);
            if (frequency >= fromHz && frequency < toHz) {
                sum += static_cast<double>(levels[i]);
                ++count;
            }
        }
        return count == 0UZ ? std::numeric_limits<double>::quiet_NaN() : sum / static_cast<double>(count);
    });
}

void writeRecording(const std::filesystem::path& file, std::span<const double> amplitudes, float range) { // 0.5 s at the demo's 1 MS/s, a 50 Hz sine of the given amplitude per channel, in counts of `range` over 32767
    constexpr double   kSampleRate = 1e6;
    const std::size_t  nChannels   = amplitudes.size();
    const std::size_t  nFrames     = static_cast<std::size_t>(.5 * kSampleRate);
    std::vector<float> interleaved(nFrames * nChannels);
    for (std::size_t i = 0UZ; i < nFrames; ++i) {
        const double sine = std::sin(2. * std::numbers::pi * 50. * static_cast<double>(i) / kSampleRate);
        for (std::size_t c = 0UZ; c < nChannels; ++c) {
            interleaved[i * nChannels + c] = static_cast<float>(amplitudes[c] * sine);
        }
    }
    std::filesystem::create_directories(file.parent_path());
    test::writeWav(file, std::vector<float>(nChannels, range / 32767.f), static_cast<std::uint32_t>(kSampleRate), interleaved);
}

bool gSimulatedScope = false; // `--simulated-scope`: gr-digitizers' simulated PicoScope 4000A stands in for the device

struct ScratchWorkingDirectory { // the pulsed-power demo records into and replays from `recordings/` of the working directory
    test::TemporaryFolder folder;
    std::filesystem::path startedIn = std::filesystem::current_path();
    ScratchWorkingDirectory() { std::filesystem::current_path(folder.path); }
    ~ScratchWorkingDirectory() { std::filesystem::current_path(startedIn); }
};

struct Recording {
    std::uint16_t      channels   = 0U;
    std::uint32_t      sampleRate = 0U;
    std::vector<float> countScales; // [V] per count
    std::vector<float> interleaved; // [V]
};

Recording readRecording(const std::filesystem::path& file) { // the header WavSink writes, then 16-bit counts
    using gr::blocks::fileio::detail::readLe16;
    using gr::blocks::fileio::detail::readLe32;
    const auto                headerBytes = [](std::size_t channels) { return gr::blocks::fileio::detail::wavHeader({.blockAlign = 1U}, std::vector<float>(channels), 0U).size(); };
    std::ifstream             stream(file, std::ios::binary);
    std::vector<std::uint8_t> header(headerBytes(8UZ)); // room for 8 channels
    stream.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()));
    const std::span<const std::uint8_t> bytes(header);
    Recording                           recording{.channels = readLe16(bytes.subspan(58UZ, 2UZ)), .sampleRate = readLe32(bytes.subspan(60UZ, 4UZ)), .countScales = {}, .interleaved = {}};
    for (std::size_t c = 0UZ; c < recording.channels; ++c) {
        recording.countScales.push_back(std::bit_cast<float>(readLe32(bytes.subspan(80UZ + 4UZ * c, 4UZ))));
    }
    const std::size_t         dataAt = headerBytes(recording.channels);
    std::vector<std::int16_t> counts(readLe32(bytes.subspan(dataAt - 4UZ, 4UZ)) / sizeof(std::int16_t));
    stream.seekg(static_cast<std::streamoff>(dataAt));
    stream.read(reinterpret_cast<char*>(counts.data()), static_cast<std::streamsize>(counts.size() * sizeof(std::int16_t)));
    recording.interleaved = std::views::iota(0UZ, counts.size()) | std::views::transform([&](std::size_t i) { return static_cast<float>(counts[i]) * recording.countScales[i % recording.channels]; }) | std::ranges::to<std::vector>();
    return recording;
}

bool blockFlag(std::string_view block, std::string_view setting) {
    const auto found = gState->dashboard->session.graphModel.recursiveFindBlockByName(block);
    return found.block != nullptr && found.block->blockSettings.value_or<bool>(std::string(setting), false);
}

bool isDisabled(ImGuiTestContext* ctx, ImGuiTestRef item) { return (ctx->ItemInfo(item).ItemFlags & ImGuiItemFlags_Disabled) != 0; }

ImGuiID toolbarControl(ImGuiTestContext* ctx, std::string_view block, const char* label) { return test::controlItemId(ctx, "//Test Window/##Toolbar", gState->dashboard->session.graphModel.recursiveFindBlockByName(block).block->blockUniqueName, label); }

ImGuiID durationField(ImGuiTestContext* ctx) { return toolbarControl(ctx, "durationControl", "##duration"); }

void drawDashboard(ImGuiTestContext*) {
    imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
    ImGui::SetWindowPos({0, 0});
    ImGui::SetWindowSize(ImVec2(1024, 768));
    if (gState->dashboard) {
        if (gState->dashboard->isInitialised) {
            test::drawToolbarAtCursor(gState->toolbar, gState->dashboard->session, false);
        }
        if (!gState->dashboardPage) {
            gState->dashboardPage = std::make_shared<DashboardPage>();
            gState->dashboardPage->setDashboard(*gState->dashboard);
        }
        gState->dashboardPage->draw();
        gState->dashboard->session.receiveMessages();
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &gState->framebufferAfterDraw);
    }
}

void runDashboard(ImGuiTestContext* ctx, std::string_view dashboard) {
    gState->dashboardPage.reset();
    const auto  file = cmrc::sample_dashboards::get_filesystem().open(std::format("assets/sampleDashboards/{}", dashboard));
    std::string graph(file.begin(), file.end());
    using Edits       = std::vector<std::pair<std::string_view, std::string_view>>; // shipped text, tested text
    const Edits edits = [dashboard] -> Edits {
        if (dashboard == "ExAcLoad.grc") { // at a tenth of its rates, which a Debug build computes far slower than real time, and with an eighth of the power's 20 s window
            return {{"n: !!uint32 500,", "n: !!uint32 50,"}, {"n\": !!uint32 500", "n\": !!uint32 50"}, {"n\": !!uint32 1000", "n\": !!uint32 100"}, {"n_frames: !!uint32 10, decimation: !!uint32 10 ", "n_frames: !!uint32 1, decimation: !!uint32 1 "}, {"n_frames\": !!uint32 10", "n_frames\": !!uint32 1"}, {"n_frames\": !!uint32 20", "n_frames\": !!uint32 2"}, {"decimation\": !!uint32 10", "decimation\": !!uint32 1"}, {"decimation\": !!uint32 20", "decimation\": !!uint32 2"}, {"1250000", "125000"}, {"stride\": !!uint32 2500000", "stride\": !!uint32 250000"}, {"input_chunk_size: 1048576", "input_chunk_size: 65536"}, {"value: \"2^20\"", "value: \"2^16\""}, {"input_chunk_size: 1024,", "input_chunk_size: 128,"}};
        }
        if (dashboard == "PulsedPowerDemo.grc" && !gSimulatedScope) { // a scope connected to the test machine stays unused
            return {{"auto_arm: true", "auto_arm: true\n            serial_number: \"no scope\""}};
        }
        return {};
    }();
    for (const auto& [shipped, tested] : edits) {
        expect(graph.contains(shipped)) << shipped;
        graph = std::ranges::to<std::string>(std::views::join_with(std::views::split(graph, shipped), tested));
    }
    gState->reloadFromYamlString(graph);
    gState->waitForScheduler(ctx);
}

} // namespace

struct TestApp : test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "sample_dashboards", "each sample dashboard runs and draws");

        t->GuiFunc = drawDashboard;

        t->TestFunc = [](ImGuiTestContext* ctx) {
            ctx->SetRef("Test Window");
            const auto dashboards = sampleDashboards();

            "the browser's pulsed-power demo resolves with the application's blocks, as the others do"_test = [] {
                const auto file = cmrc::ui_test_assets::get_filesystem().open("dashboards/browser/PulsedPowerDemo.grc");
                test::expectGrcResolves(gr::globalBlockRegistry(), std::string_view(file.begin(), file.end()), "browser/PulsedPowerDemo.grc");
            };

            "every sample dashboard is embedded"_test = [&dashboards] { expect(ge(dashboards.size(), 11UZ)) << "dashboards found"; };

            "a sample dashboard's blocks, settings and connections resolve with the application's blocks"_test = [](const std::string& dashboard) {
                const auto             file = cmrc::sample_dashboards::get_filesystem().open("assets/sampleDashboards/" + dashboard);
                const std::string_view source(file.begin(), file.end());
                std::println(stderr, "resolving {}", dashboard);
                test::expectGrcResolves(gr::globalBlockRegistry(), source, dashboard);
            } | dashboards;

            const char* const selectedNames = std::getenv("OD_SAMPLE_DASHBOARDS"); // e.g. "FMRadio.grc" with an RTL-SDR attached
            const auto        selected      = selectedNames == nullptr ? std::vector<std::string>{} : std::string_view(selectedNames) | std::views::split(' ') | std::ranges::to<std::vector<std::string>>();
            for (const std::string& dashboard : dashboards) {
                if (selectedNames != nullptr ? !std::ranges::contains(selected, dashboard) : std::ranges::contains(kNeedsHardware, dashboard)) {
                    continue;
                }
                std::println(stderr, "running {}", dashboard);
                runDashboard(ctx, dashboard);
                expect(!gState->dashboard->uiWindows.empty()) << dashboard << ": charts";
                std::vector<std::string> lastMissing;
                const bool               hasData = gState->waitUntil(ctx, std::format("{}: every chart's sources have data", dashboard), [&lastMissing, &dashboard] {
                    std::vector<std::string> missing = chartSourcesWithoutData(*gState->dashboard, dashboard);
                    if (missing != lastMissing) {
                        std::println(stderr, "\twithout data: {}", missing);
                        lastMissing = missing;
                    }
                    return missing.empty();
                });
                expect(hasData) << std::format("{}: sources without data: {}", dashboard, lastMissing);
                test::waitForStableCharts(ctx, *gState->dashboard);
                expect(eq(gState->framebufferAfterDraw, 0)) << dashboard << ": a chart left its offscreen framebuffer bound, so the frame is drawn into it";
                captureScreenshot(*ctx);
                gState->stopScheduler();
            }
        };

        ImGuiTest* pulsedPower = IM_REGISTER_TEST(engine(), "sample_dashboards", "the pulsed-power demo shows the simulation without a scope or recordings, and replays every recording without a scope");
        pulsedPower->GuiFunc   = drawDashboard;
        pulsedPower->TestFunc  = [](ImGuiTestContext* ctx) {
            ctx->SetRef("Test Window");
            if (gSimulatedScope) {
                return;
            }
            const ScratchWorkingDirectory scratch;
            const std::filesystem::path   recordings{"recordings"};
            runDashboard(ctx, "PulsedPowerDemo.grc");
            expect(gState->waitUntil(ctx, "the simulated A cycle's flat top", [] { return newestPeak("PlotVoltage", 2000UZ) > 250. && newestPeak("PlotCurrent", 2000UZ) > 15.; })) << "no scope and no recording: the grid's 325 V peak, and 18.9 A for 9.2 kW at 160 A";
            expect(gState->waitUntil(ctx, "a later cycle drawing less", [] { return newestPeak("PlotCurrent", 2000UZ) < 8.; })) << "the next cycle restarts from 0 A, and C draws only 1 kW: 2.1 A plus the switching ripple";
            expect(gState->waitUntil(ctx, "the axes at the simulation's range", [] { return plotSpans(1000., 25.); })) << "simulation_range ±10 V times 100 V/V and 2.5 A/V";
            ctx->ItemInputValue(toolbarControl(ctx, "gainBControl", "##B gain"), "5");
            expect(gState->waitUntil(ctx, "the current axis following the gain", [] { return plotSpans(1000., 50.); })) << "±10 V times the new 5 A/V";
            ctx->Yield(2);
            expect(isDisabled(ctx, "**/record")) << "only the live scope can be recorded";
            gState->stopScheduler();

            std::filesystem::remove_all(recordings);
            constexpr std::array kAmplitudes{300., 20., 5., 1.};                         // [V], [A] after the demo's gains of 100 V/V, 2.5 A/V, 1 A/V and 1 A/V
            writeRecording(recordings / "fixture.wav", std::array{3., 8., 5., 1.}, 9.f); // [V] as the scope measured them, in a ±9 V range unlike the simulation's
            runDashboard(ctx, "PulsedPowerDemo.grc");
            std::vector<std::string> missing;
            expect(gState->waitUntil(ctx, "the recording on every chart", [&missing] {
                if (auto now = chartSourcesWithoutData(*gState->dashboard, "PulsedPowerDemo.grc"); now != missing) {
                    std::println(stderr, "\twithout data: {}", now);
                    missing = std::move(now);
                }
                return missing.empty();
            })) << "without a scope the recording is replayed";
            for (const auto& [sink, amplitude] : std::views::zip(std::array{"PlotVoltage", "PlotCurrent", "PlotC", "PlotD"}, kAmplitudes)) {
                const bool peaks = gState->waitUntil(ctx, std::format("{} peaks at {}", sink, amplitude), [sink, amplitude] { return std::abs(newestPeak(sink, 2000UZ) - amplitude) < .02 * amplitude; }); // 20 ms at 100 kHz: one period of 50 Hz
                expect(peaks) << sink << ": each channel of the file on its own chart, 50 Hz passing the 40 kHz decimation filter unchanged";
            }
            expect(gState->waitUntil(ctx, "the axes at the recording's range", [] { return plotSpans(900., 22.5); })) << "the file's ±9 V times 100 V/V and 2.5 A/V";
            ctx->Yield(2);
            expect(isDisabled(ctx, "**/record")) << "nothing to record while replaying";
            captureScreenshot(*ctx);
            gState->stopScheduler();
        };
        ImGuiTest* liveScope = IM_REGISTER_TEST(engine(), "sample_dashboards", "the pulsed-power demo records the live scope for its duration, re-enables its controls by itself, adds a file per press and records four channels when chosen");
        liveScope->GuiFunc   = drawDashboard;
        liveScope->TestFunc  = [](ImGuiTestContext* ctx) {
            if (!gSimulatedScope) {
                return;
            }
            ctx->SetRef("Test Window");
            const ScratchWorkingDirectory scratch;
            runDashboard(ctx, "PulsedPowerDemo.grc");
            constexpr float kDebugBuildRate = 100'000.f; // [Hz] the demo's 4 MS/s outruns a Debug build's read-out: it drops samples
            gState->sendSetting(gState->dashboard->session.graphModel.recursiveFindBlockByName("PicoPulsedPower").block->blockUniqueName, {{"sample_rate", kDebugBuildRate}});
            expect(gState->waitUntil(ctx, "the chart at the scope's rate over 10", [] { return ofSink("PlotVoltage", false, [](SignalSink& sink) { return sink.sampleRate() == .1f * kDebugBuildRate; }); }));
            ctx->ItemInputValue(durationField(ctx), "1");
            const auto recordOnce = [ctx](std::string_view what) {
                expect(gState->waitUntil(ctx, std::format("the live signals before recording {}", what), [] { return blockFlag("chooser", "forwards_live") && newestPeak("PlotVoltage", 100UZ) > 0.; }));
                expect(gState->waitUntil(ctx, "the axes at the scope's ranges", [] { return plotSpans(1000., 25.); })) << "each channel's ±10 V times 100 V/V and 2.5 A/V";
                ctx->ItemClick("**/record");
                expect(gState->waitUntil(ctx, std::format("recording {}", what), [] { return blockFlag("recorder", "recording"); }));
                ctx->Yield(2);
                expect(isDisabled(ctx, durationField(ctx))) << what << ": the duration is locked while recording";
                expect(isDisabled(ctx, "**/record")) << what << ": a second press cannot start another";
                expect(!isDisabled(ctx, "**/stop")) << what << ": stop stays enabled";
                expect(gState->waitUntil(ctx, std::format("the end of recording {}", what), [] { return !blockFlag("recorder", "recording"); }));
                ctx->Yield(2);
                expect(!isDisabled(ctx, durationField(ctx))) << what << ": the controls come back by themselves";
            };
            const auto newestRecording = [] {
                std::vector<std::filesystem::path> files = std::filesystem::directory_iterator("recordings") | std::views::transform([](const auto& entry) { return entry.path(); }) | std::ranges::to<std::vector>();
                std::ranges::sort(files, {}, [](const auto& file) { return std::filesystem::last_write_time(file); });
                return std::pair{files.size(), files.empty() ? Recording{} : readRecording(files.back())};
            };
            const auto channel = [](const Recording& recording, std::size_t c) { return std::views::iota(0UZ, recording.interleaved.size() / recording.channels) | std::views::transform([&recording, c](std::size_t frame) { return recording.interleaved[frame * recording.channels + c]; }) | std::ranges::to<std::vector>(); };

            // gr-digitizers' simulated bench (benchVolts) puts a 1 V, 1 ms pulse each second on the device's first and last channel, a 1 V, 1 Hz sine on the second and its cosine on the third
            recordOnce("two channels");
            const auto [nFirst, two] = newestRecording();
            expect(eq(two.channels, std::uint16_t{2U}));
            expect(eq(two.sampleRate, std::uint32_t{100'000U}));
            expect(eq(two.interleaved.size(), 2UZ * 100'000UZ)) << "1 s of two channels";
            expect(two.countScales == std::vector(2UZ, 10.f / 32767.f)) << std::format("a count is each channel's range, 10 V, over 32767: {}", two.countScales);
            expect(le(std::ranges::max(channel(two, 0UZ) | std::views::transform([](float v) { return std::min(std::abs(v), std::abs(v - 1.f)); })), .01f)) << "A is 0 or 1 V as the scope measured it, before the gain";
            expect(approx(std::ranges::count_if(channel(two, 0UZ), [](float v) { return v > .5f; }), 100, 2)) << "one 1 ms pulse in 1 s";
            expect(approx(std::ranges::max(channel(two, 1UZ)), 1.f, .01f) && approx(std::ranges::min(channel(two, 1UZ)), -1.f, .01f)) << "B: a full period of the 1 V sine";

            recordOnce("two channels again");
            expect(eq(newestRecording().first, nFirst + 1UZ)) << "a second press adds a file";

            ctx->ItemClick(toolbarControl(ctx, "channelsControl", "##channels"));
            ctx->ItemClick("//$FOCUSED/4");
            expect(gState->waitUntil(ctx, "the live signals of four channels", [] { return !std::isnan(newestPeak("PlotD", 2000UZ)); }));
            recordOnce("four channels");
            const Recording four = newestRecording().second;
            expect(eq(four.channels, std::uint16_t{4U}) >> fatal);
            expect(eq(four.interleaved.size(), 4UZ * 100'000UZ)) << "1 s of four channels";
            const auto unitCircle = std::views::zip(channel(four, 1UZ), channel(four, 2UZ)) | std::views::transform([](const auto& bc) { return std::abs(std::pow(std::get<0>(bc), 2.f) + std::pow(std::get<1>(bc), 2.f) - 1.f); });
            expect(le(std::ranges::max(unitCircle), .02f)) << "B and C are the bench's sine and cosine at every frame: sin^2 + cos^2 = 1";
            const auto steps = std::views::zip(channel(four, 1UZ), channel(four, 1UZ) | std::views::drop(1), channel(four, 2UZ), channel(four, 2UZ) | std::views::drop(1)) | std::views::transform([](const auto& bc) { return std::hypot(std::get<1>(bc) - std::get<0>(bc), std::get<3>(bc) - std::get<2>(bc)); });
            expect(le(std::ranges::max(steps), .005f)) << "no gap: 1 ms missing would turn the 1 Hz circle by 6.3 mrad, one sample by 0.06";
            captureScreenshot(*ctx);
            gState->stopScheduler();
        };
        ImGuiTest* controls = IM_REGISTER_TEST(engine(), "sample_dashboards", "an example dashboard's toolbar control changes what its chart shows, through a region");
        controls->GuiFunc   = drawDashboard;
        controls->TestFunc  = [](ImGuiTestContext* ctx) {
            ctx->SetRef("Test Window");
            enum class ControlKind { number, choice, toggle, trigger };
            struct ControlStep {
                ControlKind                            kind;
                std::string_view                       control; // its label
                std::string_view                       value;
                std::string_view                       expectation;
                std::function<bool(ImGuiTestContext*)> holds;
            };
            struct ControlRow {
                std::string_view         dashboard;
                std::vector<ControlStep> steps;
            };
            const auto waitFor                        = [](std::string_view expectation, auto condition) { return [expectation, condition](ImGuiTestContext* context) { return gState->waitUntil(context, expectation, condition); }; };
            const auto noBeatInWhileRegularOnesArrive = [](std::vector<std::string_view> otherLanes) {
                return [otherLanes](ImGuiTestContext* context) {
                    const auto        inOtherLanes = [&otherLanes] { return std::ranges::fold_left(otherLanes | std::views::transform(frameCount), 0UZ, std::plus{}); };
                    const std::size_t settledFrom  = frameCount("normalSink") + 2UZ; // a beat already on its way may still be early
                    const bool        settled      = gState->waitUntil(context, "two regular beats", [settledFrom] { return frameCount("normalSink") >= settledFrom; });
                    const std::size_t otherBefore  = inOtherLanes();
                    const bool        observed     = gState->waitUntil(context, "twelve more regular beats", [settledFrom] { return frameCount("normalSink") >= settledFrom + 12UZ; });
                    return settled && observed && inOtherLanes() == otherBefore;
                };
            };
            const auto cameraShareSettlesAt = [](double expectedRatio) { // camera samples per housekeeping sample, after a transient from the previous share
                return [expectedRatio](ImGuiTestContext* context) {
                    std::optional<std::pair<std::size_t, std::size_t>> from;
                    return gState->waitUntil(context, "the camera's share of the link", [&from, expectedRatio] {
                        const std::size_t camera       = frameCount("cameraSink");
                        const std::size_t housekeeping = frameCount("housekeepingSink");
                        if (!from || housekeeping - from->second >= 300UZ) {
                            from = {camera, housekeeping};
                            return false;
                        }
                        const std::size_t housekeepingSamples = housekeeping - from->second;
                        return housekeepingSamples >= 100UZ && std::abs(static_cast<double>(camera - from->first) / static_cast<double>(housekeepingSamples) - expectedRatio) < 0.1 * expectedRatio;
                    });
                };
            };
            const std::vector<ControlRow> rows{
                 {"ExSelectorPatchBay.grc", {{ControlKind::choice, "patch", "4, 3, 2", "the outputs carry tones 4, 3 and 2: 770, 550 and 330 Hz", waitFor("tones 4, 3 and 2", [] { return outputsCarry({770., 550., 330.}); })}, {ControlKind::choice, "patch", "all hear 1", "every output carries tone 1: 220 Hz", waitFor("tone 1 everywhere", [] { return outputsCarry({220., 220., 220.}); })}, {ControlKind::choice, "patch", "1, 2, 3", "the outputs carry tones 1, 2 and 3: 220, 330 and 550 Hz", waitFor("tones 1, 2 and 3", [] { return outputsCarry({220., 330., 550.}); })}}},
                 {"ExContextBeams.grc", {{ControlKind::number, "beam B top", "35", "only beam B ramps to its new top", waitFor("beam B alone at 35 A, 5 A above beam A", [] { return beamsTop({30., 35., 10.}) && differenceTop(5.); })}, {ControlKind::number, "beam B top", "20", "beam B is back at 20 A, the others untouched", waitFor("beam B back at 20 A, 10 A below beam A, drawn in its colour", [] { return beamsTop({30., 20., 10.}) && differenceTop(-10.) && differenceDrawnInItsColour(); })}}},
                 {"ExSelectorAntenna.grc", {{ControlKind::number, "transmitter bearing", "20", "antenna 2 at 0 deg is the strongest and passed on with cos^4(20 deg)", waitFor("antenna 2 received", [] { return receivesWithGain(std::pow(std::cos(20. * std::numbers::pi / 180.), 4.)); })}, {ControlKind::number, "transmitter bearing", "-50", "antenna 1 at -60 deg takes over with cos^4(10 deg)", waitFor("antenna 1 received", [] { return receivesWithGain(std::pow(std::cos(10. * std::numbers::pi / 180.), 4.)); })}}},
                 {"ExIfElsePulseDetector.grc", {{ControlKind::number, "noise", "0.1", "every rotation is detected, and the pulse lane's fold peaks at the matched filter's gain, the sum of its squared taps, 3.545", waitFor("the full pulse fold at the filter's gain", [] { return foldsFull("pulseSink") && std::abs(newestFramePeak("pulseSink") - 3.545) < .15; })}, {ControlKind::number, "noise", "1", "at d = 1.88 most pulses are missed, and the quiet lane's fold shows them", waitFor("missed pulses in the full quiet fold", [] { return foldsFull("quietSink") && newestFramePeak("quietSink") > 2.5; })}}},
                 {"ExLogCaption.grc", {{ControlKind::trigger, "error", "", "the error replaces the warning logged at load, formatted", waitFor("the error as a caption", [] { return newestCaption("captionSink").starts_with("### error\n\n**interlock**"); })}, {ControlKind::trigger, "warning", "", "the warning replaces it", waitFor("the warning as a caption", [] { return newestCaption("captionSink").starts_with("### warning\n\ncoolant flow"); })}, {ControlKind::trigger, "info", "", "and the info replaces that", waitFor("the info as a caption", [] { return newestCaption("captionSink").starts_with("### info\n\ncoolant flow at 96 %"); })}}},
                 {"ExLoopSquareWave.grc", {{ControlKind::number, "harmonics", "1", "one pass leaves the fundamental, peaking at 4/pi", waitFor("the fundamental alone", [] { return std::abs(newestFramePeak("partialSumSink") - 4. / std::numbers::pi) < .01; })}, {ControlKind::number, "harmonics", "60", "sixty harmonics overshoot to (2/pi) Si(pi) = 1.179, the Gibbs limit", waitFor("the Gibbs overshoot", [] { return std::abs(newestFramePeak("partialSumSink") - 1.179) < .015; })}}},
                 {"ExLoopRoadToChaos.grc", {{ControlKind::number, "max generations", "5", "five generations at most leave the populations below r = 2.9 unsettled", waitFor("unsettled populations", [] { return unsettledPopulations("populationSink") > 100UZ; })}, {ControlKind::number, "max generations", "200", "the sweep reaches 200 generations, which settle every population below r = 2.9 on 1 - 1/r", waitFor("settled populations", [] { return frameCount("populationSink") > 0UZ && unsettledPopulations("populationSink") == 0UZ; })}, {ControlKind::number, "max generations", "200", "past 200 generations the sweep starts over on new seeds, unsettled again", waitFor("a restarted sweep", [] { return unsettledPopulations("populationSink") > 100UZ; })}}},
                 {"ExLoopBeamProfile.grc", {{ControlKind::number, "assumed response", "1", "assuming the true 1 mm response, the error against the true profile is least between 50 and 2000 passes and has risen by pass 3000, the misfit to the data settles just below the noise, and the shown pass 200 parts the beamlets below 80 % of their height (0.72 in a numpy model without noise)", waitFor("a turning error curve and two beamlets", [] { return errorTurnsWhileMisfitSettles() && estimateDipRatio("estimateSink") > 0. && estimateDipRatio("estimateSink") < .8; })}, {ControlKind::number, "assumed response", "0.5", "assuming half the true response leaves one hump at pass 200 (1.0 in the numpy model)", waitFor("a one-hump estimate", [] { return estimateDipRatio("estimateSink") > .95; })}}},
                 {"ExCaseHeartbeats.grc", {{ControlKind::number, "early beats", "0", "without early beats every detected beat is normal", noBeatInWhileRegularOnesArrive({"prematureSink", "afterPauseSink"})}, {ControlKind::number, "early beats", "0.5", "early beats come premature, each followed by one after its compensatory pause",
                                                                                                                                                                                                                   [](ImGuiTestContext* context) {
                                                                                                                                                                                                                       const std::size_t premature  = frameCount("prematureSink");
                                                                                                                                                                                                                       const std::size_t afterPause = frameCount("afterPauseSink");
                                                                                                                                                                                                                       return gState->waitUntil(context, "a premature beat and one after a pause", [=] { return frameCount("prematureSink") > premature && frameCount("afterPauseSink") > afterPause; });
                                                                                                                                                                                                                   }}}},
                 {"ExMuxPulseOximeter.grc", {{ControlKind::number, "SpO2", "70", "the ratio of ratios gives back the saturation set: 70 %", waitFor("70 % estimated", [] { return std::abs(newestPeak("saturationSink", 300UZ) - 70.) < .5; })}, {ControlKind::toggle, "subtract dark slot", "", "with the room light left in the steady parts the estimate reads 76.4 % (a numpy model of the chain)", waitFor("the room light's bias", [] { return std::abs(newestPeak("saturationSink", 300UZ) - 76.4) < 1.; })}}},
                 {"ExMuxDownlink.grc", {{ControlKind::choice, "camera share", "25 of 75", "the camera gets as many samples as housekeeping", cameraShareSettlesAt(1.0)}, {ControlKind::choice, "camera share", "60 of 75", "the camera gets twelve samples per housekeeping sample", cameraShareSettlesAt(12.0)}}},
                 {"ExAcLoad.grc", {{ControlKind::number, "ambient temperature", "40", "on the 160 A flat top the magnet takes R*I^2 = 9.216 kW, and the grid delivers it plus the converter's losses", waitFor("the grid's power above the magnet's", [] { return std::abs(newestPeak("magnetPowerSink", 5UZ) - 9216.) < 50. && newestPeak("gridPowerSink", 5UZ) > 9700. && newestPeak("gridPowerSink", 5UZ) < 10700.; })}, {ControlKind::number, "switching frequency", "8000", "the reading follows the slider, up to 8.7 % lower under load, and the mains stay at 50 Hz", waitFor("8 kHz read", [] { return newestPeak("switchingFrequencySink", 2UZ) < 8100. && newestPeak("switchingFrequencySink", 2UZ) > 7200. && std::abs(newestPeak("mainsFrequencySink", 2UZ) - 50.) < .05; })}, {ControlKind::choice, "fault", "open IGBT", "without S2 phase A loses a half-wave: at full power it carries 2.97 kVA, less than its third of 10.34 kW", waitFor("phase A below nine tenths of a third", [] { return std::abs(newestPeak("magnetPowerSink", 5UZ) - 9216.) < 50. && newestPeak("apparentPowerSink", 5UZ) < .9 * newestPeak("gridPowerSink", 5UZ) / 3.; })}, {ControlKind::choice, "fault", "none", "a healthy converter loads the phases alike, so phase A's apparent power is at least a third of the power", waitFor("phase A at a third", [] { return std::abs(newestPeak("magnetPowerSink", 5UZ) - 9216.) < 50. && newestPeak("apparentPowerSink", 5UZ) >= newestPeak("gridPowerSink", 5UZ) / 3.; })}, {ControlKind::choice, "magnet current", "4 Hz cycle", "R*I^2 + L*I*dI/dt between 20 and 100 A at 1000 A/s has a 3.3 kW line at 4 Hz, to which the converter adds its losses", waitFor("a 4 Hz line", [] { return meanLevel("powerSpectrumSink", 3.9, 4.1) > 3300. && meanLevel("powerSpectrumSink", 3.9, 4.1) < 4000. && meanLevel("powerSpectrumSink", 5.9, 6.1) < 330.; })},
                                     {ControlKind::choice, "magnet current", "constant", "160 A all the time leave the mean power alone, R*I^2 and the converter's losses", waitFor("no 4 Hz line", [] { return meanLevel("powerSpectrumSink", 3.9, 4.1) < 50. && meanLevel("powerSpectrumSink", 0., .2) > 9700. && meanLevel("powerSpectrumSink", 0., .2) < 10700.; })}, {ControlKind::choice, "sampling rate", "10 MS\\/s", "at a tenth of the shipped rates the spectrum then ends at 500 kHz, and the meters still read 9.216 kW and 8 kHz", waitFor("a spectrum above 400 kHz", [] { return std::isfinite(meanLevel("spectrumSink", 400e3, 500e3)) && std::abs(newestPeak("magnetPowerSink", 5UZ) - 9216.) < 50. && newestPeak("gridPowerSink", 5UZ) > 9700. && newestPeak("gridPowerSink", 5UZ) < 10700. && newestPeak("switchingFrequencySink", 2UZ) < 8100. && newestPeak("switchingFrequencySink", 2UZ) > 7200.; })}, {ControlKind::choice, "FFT size", "2^17", "a real FFT of N samples has N/2 + 1 bins", waitFor("65537 bins", [] { return newestCurve("spectrumSink").size() == 65537UZ; })}}},
                 {"ExSwitchABFilters.grc", {{ControlKind::choice, "listen to", "B: high-pass 3 kHz", "B passes the hiss above 6 kHz at least 20 dB over the rumble below 400 Hz", waitFor("a high-pass spectrum", [] { return meanLevel("spectrumSink", 6000., 20000.) - meanLevel("spectrumSink", 50., 400.) > 20.; })}, {ControlKind::choice, "listen to", "A: low-pass 800 Hz", "A passes the rumble below 400 Hz at least 20 dB over the hiss above 6 kHz", waitFor("a low-pass spectrum", [] { return meanLevel("spectrumSink", 50., 400.) - meanLevel("spectrumSink", 6000., 20000.) > 20.; })}, {ControlKind::toggle, "sound", "on", "the speaker gets the signal at unit gain", waitFor("the volume at 1", [] { return gState->setting("volume", "value").value_or(0.f) == 1.f; })}, {ControlKind::toggle, "sound", "off", "and silence again", waitFor("the volume at 0", [] { return gState->setting("volume", "value").value_or(1.f) == 0.f; })}}},
            };
            for (const ControlRow& row : rows) {
                runDashboard(ctx, row.dashboard);
                for (const ControlStep& step : row.steps) {
                    if (step.kind == ControlKind::number) {
                        ctx->ItemInputValue(std::format("**/##{}/##value", step.control).c_str(), std::string(step.value).c_str());
                    } else if (step.kind == ControlKind::trigger) {
                        ctx->ItemClick(std::format("**/{}", step.control).c_str());
                    } else {
                        std::string uniqueName;
                        gState->dashboard->session.graphModel.recursiveForEachBlock([&](const UiGraphModel::FindBlockResult& found) {
                            if (found.block->blockSettings.value_or<std::string>("label", std::string()) == step.control) {
                                uniqueName = found.block->blockUniqueName;
                            }
                        });
                        const std::string label = std::format("##{}", step.control);
                        ctx->ItemClick(test::controlItemId(ctx, "//Test Window/##Toolbar", uniqueName, label.c_str()));
                        if (step.kind == ControlKind::choice) {
                            ctx->ItemClick(std::format("//$FOCUSED/{}", step.value).c_str());
                        }
                    }
                    expect(step.holds(ctx)) << row.dashboard << ": " << step.expectation;
                }
                captureScreenshot(*ctx);
                gState->stopScheduler();
            }
        };
    }
};

int main(int argc, char* argv[]) {
    gSimulatedScope          = std::ranges::contains(std::span(argv + 1, static_cast<std::size_t>(argc - 1)), std::string_view("--simulated-scope"));
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = gSimulatedScope ? "sample_dashboards_simulated_scope" : "sample_dashboards";

    auto& registry = gr::globalBlockRegistry();
    if (gSimulatedScope) { // registered first, it takes the device's name: the registry creates the earliest registered of a name
        std::ignore = registry.insert<fair::picoscope::Picoscope<float, fair::picoscope::Simulated4000a>, "fair::picoscope::Picoscope<float32, fair::picoscope::Picoscope4000a>">();
    }
    registerDashboardBlocks(registry);
    registerAppBlocks(registry);

    std::ignore       = logHistory(); // as App() does, before any dashboard logs at load
    options.speedMode = ImGuiTestRunSpeed_Fast;
    TestApp app(options);
    app.initImGui();
    TestState state;
    gState = std::addressof(state);

    auto result = app.runTests();
    return result ? 0 : 1;
}
