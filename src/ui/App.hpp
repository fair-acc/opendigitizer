#ifndef APP_H
#define APP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/Events.hpp"
#include "common/FramePacer.hpp"
#include "common/Imw.hpp"
#include "common/LookAndFeel.hpp"
#include "common/SplashScreen.hpp"
#include "common/SystemTheme.hpp"
#include "common/TouchHandler.hpp"

#include "common/FileIoThemeBackend.hpp"
#include "common/ThemeStore.hpp"
#include "components/AppHeader.hpp"
#include "components/ThemesDialog.hpp"
#include "components/ViewModeBlocker.hpp"
#include "components/YesNoPopup.hpp"

#include "Dashboard.hpp"
#include "DashboardBlocks.hpp"
#include "DashboardPage.hpp"
#include "FlowgraphPage.hpp"
#include "LogHistory.hpp"
#include "OpenDashboardPage.hpp"
#include "StatusBarView.hpp"
#include "ToolbarView.hpp"

#include "charts/SinkRegistry.hpp"
#include "settings.hpp"
#include "utils/Browser.hpp"
#include "utils/WebGpuRuntime.hpp"

#include <IoSerialiserYaS.hpp>
#include <LoadTest.hpp>

#include <implot.h>
#include <magic_enum.hpp>

#include <gnuradio-4.0/CircularBuffer.hpp>
#include <gnuradio-4.0/Message.hpp>
#include <gnuradio-4.0/YamlPmt.hpp>

#include "common/ViewMode.hpp"

namespace gr::od {

/// for browser tests, when they asked for the hooks: `globalThis.odSinks[signal name]` = {value, count},
/// the newest value and the total sample count of every streaming sink, at most once a second
inline void publishSinksForBrowserTests() {
    if (!browserTestHooks()) {
        return;
    }
    static double lastPublished = -1.0;
    if (const double now = ImGui::GetTime(); now - lastPublished >= 1.0) {
        lastPublished = now;
    } else {
        return;
    }
    const auto sinks = charts::SinkRegistry::instance().findSinks([](const SignalSink& sink) { return sink.signalKind() == SignalKind::Streaming; });
    for (const auto& sink : sinks) {
        const auto         guard  = sink->dataGuard();
        const SampleWindow window = sink->samples();
        if (window.size() == 0UZ) {
            continue;
        }
        const double value = window.yAt(window.size() - 1UZ);
        publishForBrowserTests("odSinks", sink->signalName(), std::format(R"({{"value":{},"count":{}}})", std::isfinite(value) ? std::format("{}", value) : std::string("null"), sink->totalSampleCount()));
    }
}

void registerAppBlocks(gr::BlockRegistry& registry);

struct SDLState;

struct App {
    static constexpr std::string_view kBuiltinSamplesSource = "example://builtin-samples";

    std::unique_ptr<Dashboard>                   dashboard;
    std::shared_ptr<opencmw::client::RestClient> restClient = std::make_unique<opencmw::client::RestClient>(opencmw::client::VerifyServerCertificates(digitizer::Settings::instance().checkCertificates));

    Dashboard*                     loadedDashboard = nullptr;
    std::unique_ptr<DashboardPage> dashboardPage;
    ToolbarView                    toolbarView;
    StatusBarView                  statusBarView;

    FlowgraphPage     flowgraphPage;
    OpenDashboardPage openDashboardPage;

    std::atomic<bool> isRunning        = true;
    ViewMode          mainViewMode     = ViewMode::INTERACTION;
    ViewMode          previousViewMode = ViewMode::INTERACTION;

    // loading a dashboard blocks the main thread: one frame shows "Loading...", the next loads
    bool                                  prepareForANewDashboardToLoad = false;
    std::shared_ptr<DashboardDescription> dashboardToLoad;
    std::optional<std::string>            deferredDashboardUrl;
    std::optional<std::string>            graphToApply; // the flow graph's YAML tab, applied at the next frame's start

    struct AwaitedDashboard {
        std::shared_ptr<DashboardDescription> description;
        std::optional<std::string>            grc;
    };
    std::optional<AwaitedDashboard> _awaitedDashboard; // loaded once the running dashboard's scheduler has stopped
    Dashboard*                      _stopRequestedFor = nullptr;
    std::atomic<bool>               fetchingDashboard = false;

    enum class LaunchStep { startingWebGpu, fetchingDashboard, startingDashboard, running };
    std::optional<LaunchStep> _reportedLaunchStep;

    components::AppHeader header;

    std::optional<bool> _forcedEditable; // Settings::deprecatedEditable until the user locks or unlocks; never saved to the .grc

    theme::ThemeStore          themeStore{std::make_unique<theme::FileIoThemeBackend>(theme::FileIoThemeBackend::defaultDirectory()), LookAndFeel::bundledThemeNames(), LookAndFeel::themeSchema()};
    components::ThemesDialog   themesDialog;
    std::uint64_t              _appliedThemeStoreGeneration = 0U;
    std::optional<std::string> _externalThemeSource;             // the theme document being read, whose theme is applied once it is
    bool                       _remembersThemeSelection = false; // only once init()ed: App-based tests leave the user's theme directory alone
    bool                       _restoresThemeSelection  = false;

    App() : openDashboardPage(restClient) {
        std::ignore                         = logHistory(); // the history becomes the log backend on first use; a dashboard may log at load
        const digitizer::Settings& settings = digitizer::Settings::instance();

        LookAndFeel::mutableInstance().themeLookup = [this](std::string_view name, theme::Mode mode) { return themeStore.find(name, mode); };
        themeStore.refresh();
        if (theme::isThemeSource(settings.theme)) {
            _externalThemeSource = externalThemeLocation(settings.theme);
            themeStore.loadExternal(*_externalThemeSource);
        } else {
            LookAndFeel::mutableInstance().themeName = settings.theme;
        }
        setThemeMode(settings.darkMode.value_or(systemThemeMode().value_or(theme::Mode::Light) == theme::Mode::Dark) ? theme::Mode::Dark : theme::Mode::Light);
    }

    ~App() { LookAndFeel::mutableInstance().themeLookup = nullptr; }

    /// a relative path of a theme document is relative to the working directory (in the browser Settings made it a URL already)
    [[nodiscard]] static std::string externalThemeLocation(const std::string& themeSetting) {
#ifdef __EMSCRIPTEN__
        return themeSetting;
#else
        return themeSetting.contains("://") ? themeSetting : std::filesystem::absolute(themeSetting).string();
#endif
    }

    void loadEmptyDashboard() { loadDashboard(DashboardDescription::createEmpty("New dashboard")); }

    /// `grc`: the dashboard's .grc as text, else fetched from its storage; with one running, at a later frame, once its
    /// scheduler has stopped: waiting here would block the browser's main thread, which the scheduler may need to stop
    void loadDashboard(const std::shared_ptr<DashboardDescription>& desc, std::optional<std::string> grc = std::nullopt) {
        if (!grc) {
            flowgraphPage.undo.reset(); // an applied graph keeps it: the undo of the edit that caused the reload
        }
        _awaitedDashboard = AwaitedDashboard{.description = desc, .grc = std::move(grc)};
        loadAwaitedDashboard();
    }

    void loadAwaitedDashboard() {
        if (!_awaitedDashboard) {
            return;
        }
        if (dashboard) {
            if (dashboard->isInUse) {
                return;
            }
            const gr::lifecycle::State state = dashboard->session ? dashboard->session.state() : gr::lifecycle::State::STOPPED;
            if (state != gr::lifecycle::State::STOPPED && state != gr::lifecycle::State::IDLE && state != gr::lifecycle::State::ERROR) {
                if (std::exchange(_stopRequestedFor, dashboard.get()) != dashboard.get()) {
                    dashboard->session.stop(); // once: each request queues a message the scheduler has yet to read
                }
                return;
            }
        }
        auto [desc, grc]  = *std::exchange(_awaitedDashboard, std::nullopt);
        _stopRequestedFor = nullptr;

        flowgraphPage.setDashboard(nullptr);
        dashboard = std::make_unique<Dashboard>(restClient, desc);
        if (grc) {
            dashboard->loadAndThen(*grc, [loaded = dashboard.get()](gr::Graph&& graph) { loaded->session.emplaceGraph(std::move(graph)); });
        } else {
            dashboard->load();
        }
        dashboard->requestClose = [this](Dashboard*) { closeDashboard(); };

        flowgraphPage.setDashboard(dashboard.get());

#ifdef __EMSCRIPTEN__
        if (desc && desc->storageInfo && !desc->storageInfo->isInMemoryDashboardStorage()) {
            setBrowserDashboardFragment(desc->name);
        } else {
            setBrowserDashboardFragment({});
        }
#endif
    }

    void loadDashboard(std::string_view url) {
        namespace fs = std::filesystem;
        fs::path path(url);

        auto storageInfo = DashboardStorageInfo::get(path.parent_path().native());
        fetchingDashboard.store(true, std::memory_order_release);
        DashboardDescription::loadAndThen(restClient, storageInfo, path.filename(), [this, storageInfo](std::shared_ptr<DashboardDescription>&& desc) {
            fetchingDashboard.store(false, std::memory_order_release);
            if (desc) {
                loadDashboard(desc);
                openDashboardPage.addDashboard(storageInfo->path);
            }
        });
    }

    /// the dashboard rebuilt around `graphYaml` with its layout, as if loaded from a file: its charts bind the new graph's sinks
    void applyGraph(std::string_view graphYaml) {
        auto grc = gr::pmt::yaml::deserialize(graphYaml);
        if (!grc) {
            components::Notification::error(std::format("Cannot apply the flow graph: {}:{}", grc.error().message, grc.error().line));
            return;
        }
        if (const auto blocks = grc->get_if<gr::TensorView<gr::pmt::Value>>("blocks")) {
            gr::Tensor<gr::pmt::Value> withoutCharts;
            for (const gr::pmt::Value& block : blocks->owned()) {
                if (!isChartTypeName(block.value_or(gr::property_map{}).value_or<std::string>("id", {}))) {
                    withoutCharts.emplace_back(block);
                }
            }
            (*grc)["blocks"] = std::move(withoutCharts); // the layout's plots create them
        }
        const gr::property_map saved                     = dashboard->serialise().second;
        (*grc)["dashboard"]                              = saved.find_value("dashboard").value_or(gr::pmt::Value{});
        const std::shared_ptr<DashboardDescription> desc = dashboard->description;
        loadDashboard(desc, gr::pmt::yaml::serialize(*grc));
    }

    void closeDashboard() {
        if (dashboard && dashboard->session && dashboard->session.state() != gr::lifecycle::State::STOPPED) {
            dashboard->session.stop();
        }
        dashboardPage.reset();
        flowgraphPage.setDashboard(nullptr);
        flowgraphPage.undo.reset();
        loadedDashboard = nullptr;
        dashboard       = {};
    }

    void setThemeMode(theme::Mode mode) {
        applyThemeMode(mode);
        flowgraphPage.updateStyle();
    }

    void setTheme(std::string_view themeName) {
        applyTheme(themeName);
        flowgraphPage.updateStyle();
    }

    void rememberThemeSelection() {
        if (_remembersThemeSelection) {
            themeStore.rememberSelection({.name = LookAndFeel::instance().themeName, .mode = LookAndFeel::instance().themeMode});
        }
    }

    // a theme or mode given by the settings wins; "Default" is the settings' own default, so it does not count as given
    void restoreRememberedThemeSelection() {
        const auto& remembered = themeStore.rememberedSelection();
        if (!remembered) {
            return;
        }
        const auto                 isKnown  = [this](const std::string& name) { return std::ranges::any_of(std::array{theme::Mode::Light, theme::Mode::Dark}, [&](theme::Mode mode) { return themeStore.find(name, mode) != nullptr || LookAndFeel::findBundledTheme(name, mode) != nullptr; }); };
        const digitizer::Settings& settings = digitizer::Settings::instance();
        if (settings.theme == "Default" && isKnown(remembered->name)) {
            LookAndFeel::mutableInstance().themeName = remembered->name;
        }
        setThemeMode(settings.darkMode ? LookAndFeel::instance().themeMode : remembered->mode);
    }

    void init(int argc, char** argv) {
        digitizer::Settings& settings = digitizer::Settings::instance();

        openDashboardPage.requestCloseDashboard = [&] { closeDashboard(); };
        openDashboardPage.requestLoadDashboard  = [&](const auto& desc) {
            if (!desc) {
                loadEmptyDashboard();
            } else {
                prepareForANewDashboardToLoad = true;
                dashboardToLoad               = desc;
            }
        };
        openDashboardPage.addDashboard(settings.serviceUrl().path("/dashboards").build().str());
#ifndef OD_DISABLE_DEMO_FLOWGRAPHS
        openDashboardPage.addDashboard(kBuiltinSamplesSource);
#endif

        flowgraphPage.requestApplyGraph         = [this](std::string graphYaml) { graphToApply = std::move(graphYaml); };
        flowgraphPage.requestBlockControlsPanel = &components::blockControlsPanel;

        _remembersThemeSelection       = true;
        _restoresThemeSelection        = true;
        themesDialog.requestApplyTheme = [this](const std::string& themeName, theme::Mode mode) {
            EventLoop::instance().executeLater([this, themeName, mode] {
                LookAndFeel::mutableInstance().themeName = themeName;
                setThemeMode(mode);
                rememberThemeSelection();
                globalFramePacer().requestFrame();
            });
        };
        themesDialog.requestPreviewTheme = [](const theme::ResolvedTheme& resolved) {
            EventLoop::instance().executeLater([resolved] {
                LookAndFeel::mutableInstance().applyTheme(resolved);
                globalFramePacer().requestFrame();
            });
        };
        header.loadAssets();

        auto resolveDefaultDashboardPath = [&settings]() -> std::string {
            std::string dashboardPath = settings.defaultDashboard;
            if (!isRemotePath(dashboardPath)) {
                std::string basePath = settings.basePath.empty() ? "" : settings.basePath; // needed in case the dashboard page is loaded via a redirect
                if (!basePath.empty() && !basePath.ends_with("/")) {
                    basePath += "/";
                }
                for (const std::string& bindAddress : settings.bindAddresses) {
                    if (isRemotePath(bindAddress)) {
                        const auto bindUri = opencmw::URI<>(std::string(bindAddress));
                        dashboardPath      = std::format("{}://{}:{}/{}dashboards/{}", bindUri.scheme().value(), settings.hostname, bindUri.port().value(), basePath, dashboardPath);
                        break;
                    }
                }
            }
            return dashboardPath;
        };

#ifdef __EMSCRIPTEN__
        auto builtinSampleUrl = []([[maybe_unused]] std::string_view name) -> std::optional<std::string> {
#ifndef OD_DISABLE_DEMO_FLOWGRAPHS
            if (cmrc::sample_dashboards::get_filesystem().is_file(std::format("assets/sampleDashboards/{}.grc", name))) {
                return std::format("{}/{}", kBuiltinSamplesSource, name);
            }
#endif
            return std::nullopt;
        };

        // argv and #dashboard= load after the first ImGui frame, so the SIDE_MODULE dlopen (~60 MB) does not race the first paint.
        // The stock RemoteDemo is not auto-loaded against the static file server (404, a noisy fetch): the built-in demo opens instead.
        if (argc > 1) {
            const char* url = argv[1];
            if (strlen(url) > 0) {
                std::print("Loading dashboard from '{}' (deferred)\n", url);
                deferredDashboardUrl          = url;
                prepareForANewDashboardToLoad = true;
            }
        } else if (settings.dashboardFromUrlFragment && !settings.defaultDashboard.empty()) {
            deferredDashboardUrl          = builtinSampleUrl(settings.defaultDashboard).value_or(resolveDefaultDashboardPath());
            prepareForANewDashboardToLoad = true;
            std::print("Loading dashboard from '{}' (deferred)\n", *deferredDashboardUrl);
        } else if (auto demoUrl = builtinSampleUrl("DemoDashboard")) {
            deferredDashboardUrl          = std::move(demoUrl);
            prepareForANewDashboardToLoad = true;
            std::print("Loading dashboard from '{}' (deferred)\n", *deferredDashboardUrl);
        } else if (dashboard == nullptr) {
            mainViewMode = ViewMode::OPEN_SAVE_DASHBOARD;
        }
#else
        if (argc > 1) {
            const char* url = argv[1];
            if (strlen(url) > 0) {
                std::print("Loading dashboard from '{}'\n", url);
                loadDashboard(url);
            }
        } else if (!settings.defaultDashboard.empty()) {
            loadDashboard(resolveDefaultDashboardPath());
        }
        if (auto firstDashboard = openDashboardPage.get(0); dashboard == nullptr && firstDashboard != nullptr) {
            loadDashboard(firstDashboard);
        }
#endif
    }

    [[nodiscard]] LaunchStep launchStep() const {
        if (deferredDashboardUrl) {
            return LaunchStep::startingWebGpu;
        }
        if (fetchingDashboard.load(std::memory_order_acquire)) {
            return LaunchStep::fetchingDashboard;
        }
        if (dashboard == nullptr) {
            return LaunchStep::running; // also when loading failed: the page says why
        }
        if (!dashboard->isInitialised) {
            return LaunchStep::startingDashboard;
        }
        const gr::lifecycle::State state = dashboard->session.state();
        return state == gr::lifecycle::State::IDLE || state == gr::lifecycle::State::INITIALISED ? LaunchStep::startingDashboard : LaunchStep::running;
    }

    void reportLaunch() {
        const LaunchStep step = launchStep();
        if (_reportedLaunchStep == LaunchStep::running || _reportedLaunchStep == step) {
            return;
        }
        _reportedLaunchStep = step;
        switch (step) {
        case LaunchStep::startingWebGpu: splash::report(0.25f, "starting WebGPU"); break;
        case LaunchStep::fetchingDashboard: splash::report(0.5f, "loading the dashboard"); break;
        case LaunchStep::startingDashboard: splash::report(0.75f, std::format("starting {}", dashboard->description->name)); break;
        case LaunchStep::running:
            splash::report(1.f, "");
            splash::dismiss();
            break;
        }
    }

    [[nodiscard]] bool locked() const noexcept { return dashboard != nullptr && !_forcedEditable.value_or(dashboard->editable); }

    void drawFrame() {
        themeStore.update();
        if (_externalThemeSource && !themeStore.isLoadingExternal(*_externalThemeSource)) {
            if (const auto name = themeStore.externalThemeName(*_externalThemeSource)) {
                setTheme(*name);
            } else {
                std::println(stderr, "theme '{}' could not be loaded, using {}", *_externalThemeSource, LookAndFeel::instance().themeName);
            }
            _externalThemeSource.reset();
        }
        if (themeStore.isReady() && std::exchange(_restoresThemeSelection, false)) {
            restoreRememberedThemeSelection();
        }
        if (themeStore.generation() != _appliedThemeStoreGeneration) {
            _appliedThemeStoreGeneration = themeStore.generation();
            const LookAndFeel& look      = LookAndFeel::instance();
            if (themeStore.isReady() && (themeStore.find(look.themeName, theme::Mode::Light) != nullptr || themeStore.find(look.themeName, theme::Mode::Dark) != nullptr)) {
                setTheme(look.themeName);
            }
        }
        header.receiveMenuLogos();
        components::AppHeaderResult headerResult;
        {
            imw::Window window("Main Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);

            const char* title = prepareForANewDashboardToLoad ? "Loading..." : dashboard ? dashboard->description->name.data() : "OpenDigitizer";

            gAppState.shownPageLabel = labelOfPageShownInMode(mainViewMode);
            gAppState.editable       = !locked();
            const AppLayoutContents contents{
                .header                = header,
                .toolbar               = toolbarView,
                .statusBar             = statusBarView,
                .session               = dashboard && dashboard->isInitialised ? &dashboard->session : nullptr,
                .title                 = title,
                .shownMode             = mainViewMode,
                .showToolbar           = mainViewMode != ViewMode::OPEN_SAVE_DASHBOARD && !prepareForANewDashboardToLoad,
                .showSchedulerControls = dashboard && dashboard->schedulerUi,
            };
            const AppLayoutResult layout = drawAppLayout(appLayoutOfTheme(), contents);
            {
                ImGui::SetCursorScreenPos(layout.pageRegion.Min);
                imw::Child pageArea("##pageArea", layout.pageRegion.GetSize(), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
                drawPage(layout.pageRegion);
            }
            headerResult = layout.header;
            themesDialog.draw(themeStore);
        }
        previousViewMode = mainViewMode;
        applyAppHeaderResult(headerResult); // it is important not to switch these during draw as there would be weird bugs due to style push/pop pairs
        reportLaunch();
    }

    void applyAppHeaderResult(const components::AppHeaderResult& result) {
        header.applyAutoHideOfResult(result);
        if (result.pickedMode) {
            mainViewMode = *result.pickedMode;
        }
        const components::DeveloperMenuResult& developerMenu = result.developerMenu;
        if (developerMenu.themeMode) {
            setThemeMode(*developerMenu.themeMode);
            rememberThemeSelection();
            globalFramePacer().requestFrame();
        }
        if (developerMenu.openThemes) {
            themesDialog.open();
        }
        if (developerMenu.windowMode) {
            gAppState.windowMode = *developerMenu.windowMode;
        }
        if (developerMenu.prototypeMode) {
            gAppState.prototypeMode    = *developerMenu.prototypeMode;
            ImGui::GetIO().FontDefault = LookAndFeel::instance().fontNormal();
        }
        if (developerMenu.touchDiagnostics) {
            TouchHandler<>::diagnostics = *developerMenu.touchDiagnostics;
        }
        if (developerMenu.stop) {
            std::print("requesting exit\n");
            isRunning = false;
        }
    }

    void drawPage(const ImRect& pageRegion) {
        if (prepareForANewDashboardToLoad) {
            prepareForANewDashboardToLoad = false;
            return;
        }

        if (deferredDashboardUrl && webGpuRuntimeSettled()) { // its graph resolves 'gpu' when it starts
            const std::string url = std::move(*deferredDashboardUrl);
            deferredDashboardUrl.reset();
            loadDashboard(url);
        }

        if (dashboardToLoad) {
            loadDashboard(dashboardToLoad);
            dashboardToLoad = nullptr;
        }
        loadAwaitedDashboard();
        if (graphToApply && dashboard) {
            applyGraph(*std::exchange(graphToApply, std::nullopt));
        }
        publishWebGpuStateForBrowserTests();
        publishSinksForBrowserTests();

        if (dashboard != nullptr) {
            dashboard->session.receiveMessages();
            if (loadedDashboard != dashboard.get() && dashboard->isInitialised) {
                loadedDashboard = dashboard.get();
                dashboardPage   = std::make_unique<DashboardPage>();
                dashboardPage->setDashboard(*dashboard.get());
                dashboardPage->setRequestViewOnlyModeHandler([this] {
                    _forcedEditable.reset();
                    dashboard->editable = false;
                    mainViewMode        = ViewMode::INTERACTION;
                });
                _forcedEditable = digitizer::Settings::instance().deprecatedEditable;
                mainViewMode    = ViewMode::INTERACTION;
                dashboardPage->setRequestSetLayoutModeHandler([this](bool isLayout) { mainViewMode = isLayout ? ViewMode::LAYOUT : ViewMode::INTERACTION; });
                flowgraphPage.reset();
            }
        }

        if (mainViewMode == ViewMode::INTERACTION || mainViewMode == ViewMode::LAYOUT) {
            if (dashboard != nullptr && dashboard->isInitialised) {
                const auto mode = [this] {
                    using enum DashboardPage::Mode;
                    if (locked()) {
                        return View;
                    }
                    return mainViewMode == ViewMode::LAYOUT ? Layout : Interaction;
                }();
                dashboardPage->draw(mode);
            }
        } else if (mainViewMode == ViewMode::FLOWGRAPH) {
            if (dashboard != nullptr && dashboard->isInitialised) {
                if (previousViewMode != ViewMode::FLOWGRAPH) {
                    flowgraphPage.undo.reset(); // the dashboard page changes the graph without it
                    dashboard->session.graphModel.requestFullUpdate();
                    dashboard->session.graphModel.requestAvailableBlocksTypesUpdate();
                }

                flowgraphPage.draw();
            }
        } else if (mainViewMode == ViewMode::OPEN_SAVE_DASHBOARD) {
            openDashboardPage.draw(dashboard.get(), dashboardPage.get());
        } else {
            auto msg = std::format("unknown view mode {}", static_cast<int>(mainViewMode));
            components::Notification::warning(msg);
        }
        if (mainViewMode != ViewMode::FLOWGRAPH) {
            flowgraphPage.updateGraphPreviews(std::chrono::steady_clock::now());
        }

        if (locked() && components::drawViewModeBlocker(pageRegion)) {
            _forcedEditable.reset();
            dashboard->editable = true;
        }
    }
};

} // namespace gr::od

#endif
