#include "App.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardFiles.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>

#include <gnuradio-4.0/BlockRegistry.hpp>

#include <Dashboard.hpp>
#include <DashboardPage.hpp>

#include <cmrc/cmrc.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace gr::od;

CMRC_DECLARE(ui_test_assets);

using namespace boost;
using namespace boost::ut;

namespace {
using SinksByChartName = std::map<std::string, std::vector<std::string>, std::less<>>;

constexpr const char* kFilename = "saved.ddd";

struct TestState : test::TestDashboardRunner {
    std::unique_ptr<DashboardPage> page;

    void onDashboardLoaded() override {
        page = std::make_unique<DashboardPage>();
        page->setDashboard(*dashboard);
    }
    void onDashboardAboutToBeUnloaded() override { page.reset(); }

    void openStoredDashboard(const std::shared_ptr<DashboardDescription>& description) {
        unloadDashboard();
        dashboard = std::make_unique<Dashboard>(restClient, description);
        dashboard->load();
        onDashboardLoaded();
    }
};

TestState* gState = nullptr;

std::string formatSortedByKey(const DashboardDescription::StringMap& map) { return std::format("{}", std::map<std::string, std::string>(map.begin(), map.end())); }

struct LoadOutcome {
    bool isLoaded = false;
    bool isFailed = false;
};

LoadOutcome loadFlowgraph(const std::shared_ptr<opencmw::client::RestClient>& restClient, const std::shared_ptr<DashboardStorageInfo>& storage, const std::string& filename) {
    LoadOutcome outcome;
    DashboardDescription::loadFlowgraphAndThen(restClient, storage, filename, [&outcome](std::string&&) { outcome.isLoaded = true; }, [&outcome] { outcome.isFailed = true; });
    return outcome;
}

/// null when the file cannot be read
std::shared_ptr<DashboardDescription> readDescription(const std::shared_ptr<DashboardStorageInfo>& storage, const std::string& filename) {
    std::shared_ptr<DashboardDescription> description;
    DashboardDescription::loadAndThen(gState->restClient, storage, filename, [&description](std::shared_ptr<DashboardDescription>&& loaded) { description = std::move(loaded); });
    return description;
}

SinksByChartName chartSinks() {
    SinksByChartName sinks;
    for (const Dashboard::UIWindow& uiWindow : gState->dashboard->uiWindows) {
        sinks.emplace(uiWindow.window->name, grc_compat::getBlockSinkNames(uiWindow.block.get()));
    }
    return sinks;
}

} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* saveTest = IM_REGISTER_TEST(engine(), "dashboard_storage", "saving to a file");
        saveTest->GuiFunc   = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(ImVec2{});
            ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
            imw::Window window("Host", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
            if (gState->page) {
                gState->page->draw(DashboardPage::Mode::Interaction);
            }
        };
        saveTest->TestFunc = [](ImGuiTestContext* ctx) {
            "a dashboard saved to a file is opened again with its description, charts, signals and layout"_test = [ctx] {
                const test::TemporaryDirectory directory("qa_DashboardStorage");
                const auto                     storage = DashboardStorageInfo::get(directory.path.native());

                gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_layout.grc", "to be saved");
                gState->waitForScheduler(ctx);
                test::waitForStableCharts(ctx, *gState->dashboard);

                auto originalDescription = [&storage] {
                    auto description          = std::make_shared<DashboardDescription>(*gState->dashboard->description);
                    description->storageInfo  = storage;
                    description->filename     = kFilename;
                    description->isFavorite   = true;
                    description->tags         = {"beam", "magnets"};
                    description->keyValueTags = {{"machine", "sis18"}, {"department", "rf cavity"}};
                    gState->dashboard->setNewDescription(description);
                    return std::make_shared<DashboardDescription>(std::as_const(*description));
                }();

                const test::RectsByChartName chartRectsBefore = test::chartRects(*gState->dashboard);
                const SinksByChartName       chartSinksBefore = chartSinks();
                const auto [layoutType, windowLayout]         = gState->page->saveLayoutConfiguration();
                gState->dashboard->save(layoutType, windowLayout);

                const auto loadedDescription = readDescription(storage, kFilename);
                if (loadedDescription == nullptr) {
                    expect(false) << fatal << "the saved file is readable";
                    std::unreachable();
                }
                expect(eq(loadedDescription->name, std::filesystem::path(kFilename).stem().native())) << "named after its file";
                expect(eq(loadedDescription->isFavorite, originalDescription->isFavorite));
                expect(loadedDescription->tags == originalDescription->tags) << "the tags";
                expect(eq(formatSortedByKey(loadedDescription->keyValueTags), formatSortedByKey(originalDescription->keyValueTags))) << "the key-value tags";
                expect(loadedDescription->lastUsed == originalDescription->lastUsed) << "the date it was last used";

                gState->openStoredDashboard(loadedDescription);
                expect(gState->dashboard->isInitialised.load()) << fatal << "the saved flowgraph loads";
                gState->waitForScheduler(ctx);
                test::waitForStableCharts(ctx, *gState->dashboard);
                expect(gState->dashboard->layoutType == layoutType);
                expect(eq(std::format("{}", chartSinks()), std::format("{}", chartSinksBefore))) << "the same charts show the same signals";
                test::expectChartsAreBackInPlace(chartRectsBefore, test::chartRects(*gState->dashboard));
                gState->unloadDashboard();
            };
        };

        ImGuiTest* loadTest = IM_REGISTER_TEST(engine(), "dashboard_storage", "reading files");
        loadTest->TestFunc  = [](ImGuiTestContext*) {
            "the date a dashboard was last used is read in both formats, and is unset when it is no date"_test = [] {
                using namespace std::chrono;
                const auto                     kCases = std::to_array<std::pair<std::string_view, std::optional<sys_days>>>({
                    {"2026-03-01", sys_days{2026y / March / 1}},
                    {"01/03/2026", sys_days{2026y / March / 1}},
                    {"2026-02-30", std::nullopt},
                    {"30/02/2026", std::nullopt},
                    {"2026-3-1", std::nullopt},
                    {"yyyy-mm-dd", std::nullopt},
                    {"", std::nullopt},
                });
                const test::TemporaryDirectory directory("qa_DashboardStorage");
                const auto                     storage = DashboardStorageInfo::get(directory.path.native());
                for (const auto& [text, expected] : kCases) {
                    test::writeDashboardFile(directory.path / kFilename, std::format("lastUsed: \"{}\"\n", text), test::kEmptyFlowgraph);
                    const auto description = readDescription(storage, kFilename);
                    if (description == nullptr) {
                        expect(false) << fatal << "the header is readable with the date '" << text << "'";
                        std::unreachable();
                    }
                    expect(eq(description->lastUsed.has_value(), expected.has_value())) << "'" << text << "'";
                    if (description->lastUsed && expected) {
                        expect(*description->lastUsed == *expected) << "'" << text << "'";
                    }
                }
            };

            "a missing or cut off file reports a failure and no content"_test = [] {
                const test::TemporaryDirectory directory("qa_DashboardStorage");
                const auto                     storage = DashboardStorageInfo::get(directory.path.native());
                const auto                     path    = directory.path / kFilename;

                test::writeDashboardFile(path, "favorite: true\n", test::kEmptyFlowgraph);
                const LoadOutcome whole = loadFlowgraph(gState->restClient, storage, kFilename);
                expect(whole.isLoaded && !whole.isFailed) << "the whole file loads";

                const std::uintmax_t wholeSize = std::filesystem::file_size(path);
                for (const std::uintmax_t size : {wholeSize - 1U, wholeSize / 2U, std::uintmax_t{1U}, std::uintmax_t{0U}}) {
                    std::filesystem::resize_file(path, size);
                    const LoadOutcome cutOff = loadFlowgraph(gState->restClient, storage, kFilename);
                    expect(!cutOff.isLoaded && cutOff.isFailed) << std::format("cut off after {} of {} bytes", size, wholeSize);
                }

                std::filesystem::remove(path);
                const LoadOutcome missing = loadFlowgraph(gState->restClient, storage, kFilename);
                expect(!missing.isLoaded && missing.isFailed) << "a missing file";
                expect(readDescription(storage, kFilename) == nullptr);
            };

            "a dashboard which cannot be opened asks to be closed and stays uninitialised"_test = [] {
                const test::TemporaryDirectory directory("qa_DashboardStorage");
                const auto                     storage = DashboardStorageInfo::get(directory.path.native());
                test::writeDashboardFile(directory.path / "unknownBlock.ddd", "favorite: false\n", "blocks:\n  - id: qa::no_such_block\n    parameters:\n      name: unknown\nconnections: []\ndashboard:\n  layout: Grid\n  sources: []\n  plots: []\n");
                test::writeDashboardFile(directory.path / "noPlots.ddd", "favorite: false\n", "blocks: []\nconnections: []\ndashboard:\n  layout: Grid\n");

                for (const char* filename : {"unknownBlock.ddd", "noPlots.ddd", "missing.ddd"}) {
                    auto description         = DashboardDescription::createEmpty(filename);
                    description->storageInfo = storage;
                    description->filename    = filename;
                    Dashboard  dashboard(gState->restClient, description);
                    Dashboard* dashboardToClose = nullptr;
                    dashboard.requestClose      = [&dashboardToClose](Dashboard* requested) { dashboardToClose = requested; };
                    dashboard.load();
                    expect(dashboardToClose == std::addressof(dashboard)) << filename;
                    expect(!dashboard.isInitialised.load()) << filename;
                    expect(!dashboard.isInUse.load()) << filename;
                }
            };

            "without a REST client a remote dashboard reports a failure"_test = [] {
                const auto        remoteStorage = DashboardStorageInfo::get("http://localhost/dashboards");
                const LoadOutcome outcome       = loadFlowgraph(nullptr, remoteStorage, "remote");
                expect(!outcome.isLoaded && outcome.isFailed);
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "dashboard_storage";
    TestApp app(options);
    app.initImGui();

    TestState state;
    gState = std::addressof(state);
    registerAppBlocks(gr::globalBlockRegistry());

    const bool result = app.runTests();
    state.unloadDashboard();
    gState = nullptr;
    return result ? 0 : 1;
}
