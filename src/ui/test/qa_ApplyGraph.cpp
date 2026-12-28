#include "App.hpp"
#include "DashboardBlocks.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>

#include <GraphModel.hpp>
#include <charts/SinkRegistry.hpp>

#include <cmrc/cmrc.hpp>
#include <gnuradio-4.0/Scheduler.hpp>

#include <algorithm>
#include <map>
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
                const auto chartSettings = [](const Dashboard& ofDashboard) { // as text, in which a NaN equals another
                    std::map<std::string, std::string> settingOf;
                    for (const Dashboard::UIWindow& window : ofDashboard.uiWindows) {
                        for (const auto& [key, value] : window.block->settings().get()) {
                            settingOf.emplace(std::format("{}: {}", window.window->name, std::string_view(key)), std::format("{}", value));
                        }
                        settingOf.erase(std::format("{}: unique_name", window.window->name));
                    }
                    return settingOf;
                };
                const auto settingsBefore = chartSettings(*before);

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

                const bool typesKnown = test::waitUntil(ctx, "the new graph knows its block types, for the next paste or group", [&app] {
                    app->dashboard->session.receiveMessages();
                    return !app->dashboard->session.graphModel.knownBlockTypes.empty();
                });
                expect(typesKnown) << "the block types are requested again for the new graph";
                expect(eq(app->dashboard->uiWindows.size(), nCharts)) << "the layout's charts";
                for (const auto& [setting, value] : chartSettings(*app->dashboard)) {
                    expect(eq(settingsBefore.contains(setting) ? settingsBefore.at(setting) : std::string("none"), value)) << setting;
                }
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

            "removing a loop region through Apply keeps the dashboard's charts, each fed again"_test = [ctx] {
                auto app = std::make_unique<App>();
                gState->reload(cmrc::sample_dashboards::get_filesystem(), "assets/sampleDashboards/Regions.grc", "Regions");
                gState->waitForScheduler(ctx);
                app->dashboard              = std::move(gState->dashboard);
                const Dashboard*  before    = app->dashboard.get();
                const std::size_t nCharts   = before->uiWindows.size();
                gr::property_map  graph     = app->dashboard->serialise().second;
                const auto        isRegion  = [](const gr::pmt::Value& block) { return block.value_or(gr::property_map{}).value_or<gr::property_map>("parameters", {}).value_or<std::string>("name", {}) == "attenuate"; };
                const auto        blockList = graph.get_if<gr::TensorView<gr::pmt::Value>>("blocks");
                expect(blockList.has_value()) << fatal;
                const gr::Tensor<gr::pmt::Value> blocks = blockList->owned();
                const auto                       region = std::ranges::find_if(blocks, isRegion);
                expect(region != blocks.end()) << fatal << "Regions has the loop region 'attenuate'";
                const RegionRemoval removal{.regionUniqueName = region->value_or(gr::property_map{}).value_or<std::string>("unique_name", {}), .droppedNames = {"loop"}, .links = {{{"sine", "out"}, {"gain", "in"}}, {{"gain", "out"}, {"attenuated", "in"}}}};
                expect(withoutRegion(graph, removal).has_value()) << fatal;
                graph.erase("dashboard");

                app->applyGraph(gr::pmt::yaml::serialize(graph));
                test::waitUntil(ctx, "the new dashboard replaces the stopped one", [&app, before] {
                    app->loadAwaitedDashboard();
                    return app->dashboard.get() != before;
                });
                test::waitUntil(ctx, "the new graph runs", [&app] {
                    app->dashboard->session.receiveMessages();
                    return gr::lifecycle::isActive(app->dashboard->session.state());
                });
                expect(eq(app->dashboard->uiWindows.size(), nCharts)) << "the layout's charts";
                test::waitUntil(ctx, "every chart's sources have data again", [&app] {
                    app->dashboard->session.receiveMessages();
                    return std::ranges::all_of(app->dashboard->uiWindows, [](const Dashboard::UIWindow& window) {
                        return std::ranges::all_of(grc_compat::getBlockSinkNames(window.block.get()), [](const std::string& sinkName) {
                            const auto sink = charts::SinkRegistry::instance().findSink([&sinkName](const auto& s) { return s.name() == sinkName; });
                            return sink != nullptr && sink->totalSampleCount() > 0UZ;
                        });
                    });
                });
                app->closeDashboard();
            };

            "an undone delete of a plotted sink feeds its chart again, survives the reload it causes, and is gone once the user loads a dashboard"_test = [ctx] {
                auto app = std::make_unique<App>();
                gState->reload(cmrc::sample_dashboards::get_filesystem(), "assets/sampleDashboards/DemoDashboard.grc", "DemoDashboard");
                gState->waitForScheduler(ctx);
                app->dashboard                = std::move(gState->dashboard);
                Dashboard*       beforeDelete = app->dashboard.get();
                gr::property_map graph        = beforeDelete->serialise().second;
                graph.erase("dashboard");
                const std::string flowGraphBeforeDelete = gr::pmt::yaml::serialize(graph);
                expect(!beforeDelete->uiWindows.empty()) << fatal;
                const std::vector<std::string> plotted = grc_compat::getBlockSinkNames(beforeDelete->uiWindows.front().block.get());
                expect(!plotted.empty()) << fatal << "the first chart plots a sink";
                const auto blocks = app->dashboard->session.graph().blocks();
                const auto sink   = std::ranges::find(blocks, plotted.front(), &gr::BlockModel::name);
                expect(sink != blocks.end()) << fatal;
                app->dashboard->session.sendToScheduler(gr::scheduler::property::kRemoveBlock, {{gr::message::key::kUniqueName, std::string((*sink)->uniqueName())}});
                test::waitUntil(ctx, "the sink is deleted", [&app, &plotted] {
                    app->dashboard->session.receiveMessages();
                    return !std::ranges::contains(app->dashboard->session.graph().blocks(), plotted.front(), &gr::BlockModel::name);
                });

                app->flowgraphPage.undo = FlowgraphUndo{.label = "Undo delete", .flowGraph = flowGraphBeforeDelete};
                app->applyGraph(flowGraphBeforeDelete);
                test::waitUntil(ctx, "the restored dashboard replaces the stopped one", [&app, beforeDelete] {
                    app->loadAwaitedDashboard();
                    return app->dashboard.get() != beforeDelete;
                });
                expect(app->flowgraphPage.undo.has_value()) << "the undo, as a redo, survives the reload";
                const bool fedAgain = test::waitUntil(ctx, "the chart's sink has data again", [&app, &plotted] {
                    app->dashboard->session.receiveMessages();
                    const auto restored = charts::SinkRegistry::instance().findSink([&plotted](const auto& s) { return s.name() == plotted.front(); });
                    return restored != nullptr && restored->totalSampleCount() > 0UZ && std::ranges::contains(grc_compat::getBlockSinkNames(app->dashboard->uiWindows.front().block.get()), plotted.front());
                });
                expect(fedAgain) << "the chart plots the restored sink";

                app->loadDashboard(app->dashboard->description);
                expect(!app->flowgraphPage.undo.has_value()) << "a dashboard the user loads starts without an undo";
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
