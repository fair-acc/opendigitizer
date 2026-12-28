#include "App.hpp"
#include "DashboardBlocks.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>

#include <charts/SinkRegistry.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <memory>
#include <string>

CMRC_DECLARE(sample_dashboards);

using namespace gr::od;
using namespace boost::ut;

namespace {
test::TestDashboardRunner* gState = nullptr;
}

struct TestApp : test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "apply_graph", "the YAML tab's Apply rebuilds the dashboard around the graph");
        t->TestFunc  = [](ImGuiTestContext* ctx) {
            "Apply rebuilds the dashboard once the old scheduler has stopped, its charts bound to the new graph's blocks and sinks"_test = [ctx] {
                auto app = std::make_unique<App>();
                gState->reload(cmrc::sample_dashboards::get_filesystem(), "assets/sampleDashboards/DemoDashboard.grc", "DemoDashboard");
                gState->waitForScheduler(ctx);
                app->dashboard              = std::move(gState->dashboard);
                const Dashboard*  before    = app->dashboard.get();
                const std::size_t nCharts   = before->uiWindows.size();
                const std::string graphYaml = gr::pmt::yaml::serialize(app->dashboard->serialise().second);
                expect(gt(nCharts, 0UZ)) << fatal << "DemoDashboard has charts";

                app->applyGraph(graphYaml);
                expect(app->dashboard.get() == before) << "the running dashboard stays until its scheduler has stopped: Apply does not wait on the frame thread";
                for (int poll = 0; poll < 10'000; ++poll) { // each requested a stop, until the scheduler's message buffer was full and a write blocked
                    app->loadAwaitedDashboard();
                }
                test::waitUntil(ctx, "the new dashboard replaces the stopped one", [&app, before] {
                    app->loadAwaitedDashboard();
                    return app->dashboard.get() != before;
                });
                expect(app->dashboard->isInitialised.load()) << fatal << "a new dashboard, loaded from the graph";
                test::waitUntil(ctx, "the new graph runs", [&app] {
                    app->dashboard->session.receiveMessages();
                    return gr::lifecycle::isActive(app->dashboard->session.state());
                });

                expect(eq(app->dashboard->uiWindows.size(), nCharts)) << "the layout's charts";
                const auto blocks = app->dashboard->session.graph().blocks();
                for (const Dashboard::UIWindow& window : app->dashboard->uiWindows) {
                    expect(std::ranges::contains(blocks, window.block)) << window.window->name << ": its chart is a block of the new graph";
                    for (const std::string& sinkName : grc_compat::getBlockSinkNames(window.block.get())) {
                        const auto sink = charts::SinkRegistry::instance().findSink([&sinkName](const auto& s) { return s.name() == sinkName; });
                        expect(sink != nullptr) << window.window->name << ": sink '" << sinkName << "' is registered";
                    }
                }
                app->closeDashboard();
            };

            "a dashboard saved by OpenDigitizer 1.0 loads the block types that moved to GR4 since, warning of their new names"_test = [] {
                const auto  file = cmrc::sample_dashboards::get_filesystem().open("assets/sampleDashboards/DemoDashboard.grc");
                std::string saved(file.begin(), file.end());
                const auto  at = saved.find("gr::basic::StridedWindow<float32>");
                expect(fatal(at != std::string::npos)) << "DemoDashboard cuts windows for its spectra";
                saved.replace(at, std::string_view("gr::basic::").size(), "opendigitizer::");
                logHistory().clear();
                gState->reloadFromYamlString(saved, "saved by 1.0");
                std::size_t nWindows = 0UZ;
                gr::graph::forEachBlock<gr::block::Category::NormalBlock>(gState->dashboard->session.graph(), [&nWindows](const auto& block) { nWindows += block->typeName().starts_with("gr::basic::StridedWindow<") ? 1UZ : 0UZ; });
                expect(eq(nWindows, 1UZ));
                expect(std::ranges::any_of(logHistory().snapshot(), [](const gr::log::LogRecord& record) { return std::string_view(record.text, record.textLength).contains("is now gr::basic::StridedWindow<"); }));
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
