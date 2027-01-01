#include "common/ImGuiHelperSDL.hpp"

#include "utils/Browser.hpp"

#define FORCE_PERIODIC_TIMERS true
#include "common/FramePacer.hpp"
#include <PeriodicTimer.hpp>

#include <algorithm>
#include <array>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <ranges>
#include <string>

#include "App.hpp"
#include "common/Events.hpp"
#include "common/Imw.hpp"
#include "common/LookAndFeel.hpp"
#include "common/ViewMode.hpp"
#include "components/ImGuiNotify.hpp"

#include <gnuradio-4.0/BlockRegistry.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/device/SyclRuntime.hpp>

#include <version.hpp>

using namespace gr::od;

static inline auto profiler = gr::profiling::null::Profiler{};

void registerDefaultThreadPool() {
    using namespace gr::thread_pool;
    Manager::instance().replacePool(std::string(kDefaultCpuPoolId), std::make_shared<ThreadPoolWrapper>(std::make_unique<BasicThreadPool>(std::string(kDefaultCpuPoolId), TaskType::CPU_BOUND, 1U, 2U), "CPU"));
}

static bool pollEventsAndPace(FramePacer& pacer) {
    const auto [running, hadInput] = sdl::pollEvents();
    if (running && hadInput) {
        pacer.requestFrame();
    }
    return running;
}

static void renderFrameOnly(App* app, gr::profiling::PeriodicTimer& tim) {
    tim.begin();

    sdl::newFrame();

    app->drawFrame();
    tim.snapshot("drawFrame");

    components::Notification::render();

    sdl::renderFrame();
    tim.snapshot("renderFrame");
    tim.snapshot("total", gr::profiling::kBegin);

    const auto  now       = std::chrono::high_resolution_clock::now();
    static auto lastFrame = now;
    gAppState.execTime    = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastFrame);
    lastFrame             = now;
}

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>

static bool gIsVisible = true;

static EM_BOOL emVisibilityCallback([[maybe_unused]] int eventType, const EmscriptenVisibilityChangeEvent* event, void* /*userData*/) {
    gIsVisible = !event->hidden;
    if (gIsVisible) {
        globalFramePacer().requestFrame();
    }
    return EM_TRUE;
}

// the browser calls this at up to 60 Hz via requestAnimationFrame
static void emscriptenMainLoop(void* arg) {
    using namespace std::chrono_literals;
    using namespace gr::profiling;

    thread_local static PeriodicTimer tim{profiler.forThisThread(), "renderFrame-Loop", "diag", 2000ms, true};

    auto* app   = static_cast<App*>(arg);
    auto& pacer = globalFramePacer();

    app->isRunning = pollEventsAndPace(pacer);

    if (!app->isRunning) {
        emscripten_cancel_main_loop();
        return;
    }

    if (!gIsVisible && !pacer.shouldRender()) {
        return;
    }

    if (pacer.shouldRender()) {
        renderFrameOnly(app, tim);
        pacer.rendered();
    }
}
#endif

int main(int argc, char** argv) {
    using namespace std::chrono_literals;

    registerDefaultThreadPool();

    auto basename = [](std::string_view path) {
        if (std::size_t pos = path.rfind('/'); pos != std::string_view::npos) {
            return path.substr(pos + 1);
        }
        return path;
    };
    std::println("[Main] started: {} - {}", basename(argv[0]), kOpendigitizerVersion);

    std::string glslVersion;
    if (!sdl::initSDL(glslVersion, "OpenDigitizer UI", ImVec2{1280.f, 720.f})) {
        std::println(stderr, "[Main] SDL3 initialisation failed.");
        return 1;
    }

    if (!sdl::initImGui(glslVersion)) {
        std::println(stderr, "[Main] ImGui initialisation failed.");
        return 1;
    }

    digitizer::Settings::instance();
    initialise();

    registerAppBlocks(*grGlobalBlockRegistry());
    if constexpr (gr::device::kHasSycl) {
        std::ignore = gr::device::registerSyclRuntime();
    }
    startWebGpuRuntime(); // the first dashboard waits for it (App::drawPage)

    std::ignore = gr::globalBlockRegistry().insert<gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreadedBlocking>>();
    std::ignore = gr::globalBlockRegistry().insert<gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>>();
    std::ignore = gr::globalBlockRegistry().insert<gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::multiThreaded>>();
    std::ignore = gr::globalBlockRegistry().insert<gr::scheduler::BreadthFirst<gr::scheduler::ExecutionPolicy::singleThreaded>>();
    std::ignore = gr::globalBlockRegistry().insert<gr::scheduler::BreadthFirst<gr::scheduler::ExecutionPolicy::multiThreaded>>();
    std::ignore = gr::globalBlockRegistry().insert<gr::scheduler::DepthFirst<gr::scheduler::ExecutionPolicy::singleThreaded>>();
    std::ignore = gr::globalBlockRegistry().insert<gr::scheduler::DepthFirst<gr::scheduler::ExecutionPolicy::multiThreaded>>();

    static App app;

    app.init(argc, argv);
    app.statusBarView.version        = std::string(kOpendigitizerBuildTime.substr(0UZ, 10UZ));
    app.statusBarView.versionDetails = kOpendigitizerVersion | std::views::split(std::string_view(" | ")) | std::views::join_with('\n') | std::ranges::to<std::string>();
    app.reportLaunch(); // before the runtime's postRun, which dismisses a splash screen nobody reported to

#ifdef __EMSCRIPTEN__
    auto& pacer = globalFramePacer();
    pacer.setMinRate(1.0); // Hz, idle or hidden
    pacer.setMaxRate(LookAndFeel::instance().maxFrameRate);

    emscripten_set_visibilitychange_callback(nullptr, EM_FALSE, emVisibilityCallback);

    // 0 fps: the browser paces via requestAnimationFrame; simulate_infinite_loop must be true so that main does not return
    emscripten_set_main_loop_arg(emscriptenMainLoop, &app, 0, EM_TRUE);
#else
    // native: disable driver vsync (we pace ourselves)
    SDL_GL_SetSwapInterval(0);

    // the global pacer, on which data sources call requestFrame()
    auto& pacer = globalFramePacer();
    pacer.setMinRate(1.0); // Hz, idle refresh of the clock
    pacer.setMaxRate(LookAndFeel::instance().maxFrameRate);

    std::println("[Main] Event-driven rendering: min {:.1f}Hz, max {:.1f}Hz", pacer.minRateHz(), pacer.maxRateHz());

    thread_local static gr::profiling::PeriodicTimer tim{profiler.forThisThread(), "renderFrame-Loop", "diag", 2000ms, true};

    pacer.resetMeasurement();

    while (app.isRunning) {
        const int timeout = pacer.getWaitTimeoutMs();
        SDL_WaitEventTimeout(nullptr, timeout);

        app.isRunning = pollEventsAndPace(pacer);

        if (pacer.shouldRender()) {
            renderFrameOnly(&app, tim);
            pacer.rendered();
        }
    }
#endif

    app.closeDashboard();
    app.restClient.reset();
    sdl::teardownSDL();
    return 0;
}
