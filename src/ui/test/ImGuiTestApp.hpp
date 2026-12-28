#ifndef OPENDIGITIZER_UI_TEST_IMGUI_TEST_APP_HPP_
#define OPENDIGITIZER_UI_TEST_IMGUI_TEST_APP_HPP_

#include "../common/ImGuiHelperSDL.hpp"
#include "../common/Imw.hpp"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#include "imgui_test_engine/imgui_te_context.h"
#include "imgui_test_engine/imgui_te_engine.h"
#include "imgui_test_engine/imgui_te_internal.h"
#include <implot_internal.h>
#pragma GCC diagnostic pop

#include <boost/ut.hpp>

#include <chrono>
#include <format>
#include <memory>
#include <print>
#include <source_location>
#include <string>
#include <string_view>
#include <vector>

class ImGuiApp;
struct ImGuiTestEngine;
struct ImGuiTestEngineIO;

namespace gr::od::test {

inline constexpr ImVec2 kLandscapeScreenSize{1600.f, 1000.f};
inline constexpr ImVec2 kPortraitScreenSize{700.f, 1000.f};

[[nodiscard]] inline std::string formatImRect(const ImRect& rect) { return std::format("({}, {})-({}, {})", rect.Min.x, rect.Min.y, rect.Max.x, rect.Max.y); }

struct TestOptions {
    // the tests start from a dialog, for debugging a test
    bool useInteractiveMode = false;

    // after the tests, for visual debugging
    bool keepGui = false;

    // the cursor teleports or moves at human speed
    ImGuiTestRunSpeed speedMode = ImGuiTestRunSpeed::ImGuiTestRunSpeed_Fast;

    // e.g. the test name
    const char* screenshotPrefix = "";

    // run only the tests whose name matches this imgui-test-engine filter pattern
    std::string testFilter{};

    ImVec2 windowSize{1600.f, 1000.f};

    static TestOptions fromArgs(int argc, char** argv);
};

// ImGui, ImGuiTestEngine and SDL set-up, clean-up and main loop shared by the tests: they register in registerTests(), then runTests() runs them
struct ImGuiTestApp {
    struct CapturedPixels {
        int                       width  = 0;
        int                       height = 0;
        std::vector<unsigned int> rgba; // RGBA8, row-major

        struct Rgb {
            int red;
            int green;
            int blue;
        };
        [[nodiscard]] static constexpr Rgb rgb(unsigned int pixel) noexcept { return {static_cast<int>(pixel & 0xFFU), static_cast<int>((pixel >> 8U) & 0xFFU), static_cast<int>((pixel >> 16U) & 0xFFU)}; }
    };

    std::unique_ptr<ImGuiApp> _app;
    ImGuiTestEngine*          _engine  = nullptr;
    const TestOptions         _options = {};

    explicit ImGuiTestApp(const TestOptions& = {});

    virtual ~ImGuiTestApp();

    // true on success
    bool runTests();

    ImGuiTestContext* testContext() const;

    // implicit in runTests(); public for an earlier ImGui context
    void initImGui();

    // like ImGuiTestContext::CaptureScreenshotWindow, but stored where this app decides; `ref` is an ImGuiID or a path of the widget, by default the window
    static void captureScreenshot(ImGuiTestContext& ctx, ImGuiTestRef ref = "/", int captureFlags = ImGuiCaptureFlags_HideMouseCursor | ImGuiCaptureFlags_IncludePopups | ImGuiCaptureFlags_IncludeOtherWindows);

    static void captureScreenshot(ImGuiTestContext& ctx, const ImRect& screenRect);

    [[nodiscard]] static CapturedPixels capturePixels(ImGuiTestContext& ctx, const ImRect& screenRect);
    // the first capture equal to the one of the frame before: the drawing has settled
    [[nodiscard]] static CapturedPixels captureSettledPixels(ImGuiTestContext& ctx, const ImRect& screenRect);

    /// the first of ImPlot's plots that `matches`, by its axes (a "##" title leaves no text to match); ImPlot keeps a plot's
    /// last frame after it ends
    [[nodiscard]] static const ImPlotPlot* findPlot(auto matches) {
        ImPlotContext& context = *ImPlot::GetCurrentContext();
        for (int i = 0; i < context.Plots.GetBufSize(); ++i) {
            if (const ImPlotPlot* plot = context.Plots.GetByIndex(i); plot != nullptr && matches(*plot)) {
                return plot;
            }
        }
        return nullptr;
    }

    [[nodiscard]] static ImGuiWindow* frontmostPopupWindow() {
        const ImGuiContext& context = *ImGui::GetCurrentContext();
        return context.OpenPopupStack.Size > 0 ? context.OpenPopupStack.back().Window : nullptr;
    }

    [[nodiscard]] static ImGuiID frontmostPopupId() {
        const ImGuiWindow* window = frontmostPopupWindow();
        return window != nullptr ? window->ID : 0;
    }

    // for debugging
    static void printWindows();

    virtual void registerTests() = 0;

    ImGuiTestEngine* engine() const;
};

inline constexpr std::chrono::seconds kWaitDeadline{60}; // far above any wait on a loaded machine

/// true once `condition` holds, processing UI frames; past kWaitDeadline, or after an earlier error, the test fails and ends here
template<typename Condition>
bool waitUntil(ImGuiTestContext* ctx, std::string_view what, Condition&& condition, std::source_location location = std::source_location::current()) {
    std::println("\twaiting until {} ({}:{})", what, location.file_name(), location.line());
    const auto deadline = std::chrono::steady_clock::now() + kWaitDeadline;
    while (!ctx->IsError() && !condition()) {
        if (std::chrono::steady_clock::now() > deadline) {
            ImGuiTestEngine_Error(location.file_name(), location.function_name(), static_cast<int>(location.line()), ImGuiTestCheckFlags_None, "%s", std::format("gave up waiting until {}", what).c_str());
        }
        ctx->Yield();
    }
    if (ctx->IsError()) {
        throw boost::ut::events::fatal_assertion{};
    }
    return true;
}

/// resizes the SDL window to trigger also resizing of the main viewport and re-layout-ing of the UI
inline void resizeViewport(ImGuiTestContext* ctx, ImVec2 size) {
    SDL_SetWindowSize(sdl::gWindow, static_cast<int>(size.x), static_cast<int>(size.y));
    waitUntil(ctx, "the viewport has the requested size", [size] {
        const ImVec2 viewportSize = ImGui::GetMainViewport()->Size;
        return viewportSize.x == size.x && viewportSize.y == size.y;
    });
}
} // namespace gr::od::test

#endif
