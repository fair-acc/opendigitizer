#ifndef OPENDIGITIZER_UI_COMMON_SPLASHSCREEN_HPP
#define OPENDIGITIZER_UI_COMMON_SPLASHSCREEN_HPP

#include <string_view>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

/// the launch screen of a page that loads web/od-splash.js; natively, and on a page without it, nothing
namespace gr::od::splash {

#ifdef __EMSCRIPTEN__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdollar-in-identifier-extension"
#endif
// clang-format off

/// the application's bar at `fraction` of [0, 1], `status` the line beneath it
inline void report([[maybe_unused]] float fraction, [[maybe_unused]] std::string_view status) {
#ifdef __EMSCRIPTEN__
    MAIN_THREAD_EM_ASM({ globalThis.odSplash?.report($0, UTF8ToString($1, $2)); }, fraction, status.data(), static_cast<int>(status.size()));
#endif
}

inline void dismiss() {
#ifdef __EMSCRIPTEN__
    MAIN_THREAD_EM_ASM({ globalThis.odSplash?.dismiss(); });
#endif
}

// clang-format on
#ifdef __EMSCRIPTEN__
#pragma clang diagnostic pop
#endif

} // namespace gr::od::splash

#endif // OPENDIGITIZER_UI_COMMON_SPLASHSCREEN_HPP
