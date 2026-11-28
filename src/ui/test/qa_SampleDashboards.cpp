#include "App.hpp"
#include "DashboardBlocks.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>

#include <Dashboard.hpp>
#include <DashboardPage.hpp>
#include <charts/SinkRegistry.hpp>
#include <utils/ShaderHelper.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <memory>
#include <print>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

CMRC_DECLARE(sample_dashboards);

using namespace gr::od;
using namespace boost::ut;

namespace {

// their sources need hardware or a service: a PicoScope, an RTL-SDR, a camera, a microphone array, an OpenCMW service
constexpr std::array kNeedsHardware{"dashboard.grc", "FMRadio.grc", "PulsedPowerDemo.grc", "XtraAcousticCamera.grc", "XtraCameraDemo.grc", "XtraLocalisationActive.grc"};

struct TestState : test::TestDashboardRunner {
    std::shared_ptr<DashboardPage> dashboardPage;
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
            if (dashboardName.starts_with("XtraLocalisation") && name == kIdleByDefault) {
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

} // namespace

struct TestApp : test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "sample_dashboards", "each sample dashboard runs and draws");

        t->GuiFunc = [](ImGuiTestContext*) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowPos({0, 0});
            ImGui::SetWindowSize(ImVec2(1024, 768));
            if (gState->dashboard) {
                if (!gState->dashboardPage) {
                    gState->dashboardPage = std::make_shared<DashboardPage>();
                    gState->dashboardPage->setDashboard(*gState->dashboard);
                }
                gState->dashboardPage->draw();
                gState->dashboard->session.receiveMessages();
                glGetIntegerv(GL_FRAMEBUFFER_BINDING, &gState->framebufferAfterDraw);
            }
        };

        t->TestFunc = [](ImGuiTestContext* ctx) {
            ctx->SetRef("Test Window");
            const auto dashboards = sampleDashboards();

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
                gState->dashboardPage.reset();
                gState->reload(cmrc::sample_dashboards::get_filesystem(), std::format("assets/sampleDashboards/{}", dashboard).c_str());
                gState->waitForScheduler(ctx);
                expect(!gState->dashboard->uiWindows.empty()) << dashboard << ": charts";
                std::vector<std::string> lastMissing;
                gState->waitUntil(ctx, std::format("{}: every chart's sources have data", dashboard), [&lastMissing, &dashboard] {
                    std::vector<std::string> missing = chartSourcesWithoutData(*gState->dashboard, dashboard);
                    if (missing != lastMissing) {
                        std::println(stderr, "\twithout data: {}", missing);
                        lastMissing = missing;
                    }
                    return missing.empty();
                });
                test::waitForStableCharts(ctx, *gState->dashboard);
                expect(eq(gState->framebufferAfterDraw, 0)) << dashboard << ": a chart left its offscreen framebuffer bound, so the frame is drawn into it";
                captureScreenshot(*ctx);
                gState->stopScheduler();
            }
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "sample_dashboards";

    auto& registry = gr::globalBlockRegistry();
    registerDashboardBlocks(registry);
    registerAppBlocks(registry);

    options.speedMode = ImGuiTestRunSpeed_Fast;
    TestApp app(options);
    app.initImGui();
    TestState state;
    gState = std::addressof(state);

    auto result = app.runTests();
    return result ? 0 : 1;
}
