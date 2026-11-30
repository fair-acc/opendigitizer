#include "App.hpp"
#include "DashboardBlocks.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>

#include <memory>

using namespace gr::od;
using namespace boost::ut;

namespace {
test::TestDashboardRunner* gState = nullptr;
}

struct TestApp : test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "launch_steps", "the splash screen follows the first dashboard until it runs");
        t->TestFunc  = [](ImGuiTestContext* ctx) {
            "a launch steps from WebGPU through the dashboard's description and start to running"_test = [ctx] {
                auto app = std::make_unique<App>();
                expect(app->launchStep() == App::LaunchStep::running) << "nothing to load";

                app->deferredDashboardUrl = "example://builtin-samples/DemoDashboard";
                expect(app->launchStep() == App::LaunchStep::startingWebGpu);
                app->deferredDashboardUrl.reset();

                app->fetchingDashboard = true;
                expect(app->launchStep() == App::LaunchStep::fetchingDashboard);
                app->fetchingDashboard = false;

                app->dashboard = std::make_unique<Dashboard>(gState->restClient, DashboardDescription::createEmpty("unloaded"));
                expect(app->launchStep() == App::LaunchStep::startingDashboard) << "its graph is not loaded";
                app->reportLaunch();
                expect(app->_reportedLaunchStep == App::LaunchStep::startingDashboard);

                gState->reload();
                gState->waitForScheduler(ctx);
                app->dashboard = std::move(gState->dashboard);
                expect(app->launchStep() == App::LaunchStep::running) << "its scheduler runs";
                app->reportLaunch();
                expect(app->_reportedLaunchStep == App::LaunchStep::running);

                app->fetchingDashboard = true;
                app->reportLaunch();
                expect(app->_reportedLaunchStep == App::LaunchStep::running) << "a dashboard loaded later is not reported: the splash screen is gone";
                app->closeDashboard();
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto    options = test::TestOptions::fromArgs(argc, argv);
    TestApp app(options);
    app.initImGui();
    test::TestDashboardRunner state;
    gState = std::addressof(state);

    auto& registry = gr::globalBlockRegistry();
    registerDashboardBlocks(registry);
    registerAppBlocks(registry);

    return app.runTests() ? 0 : 1;
}
