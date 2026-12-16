#ifndef OPENDIGITIZER_UI_SYSTEM_THEME_HPP
#define OPENDIGITIZER_UI_SYSTEM_THEME_HPP

#include "Theme.hpp"

#include <optional>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#else
#include <SDL3/SDL_video.h>
#endif

namespace gr::od {

/// whether the desktop (SDL's system theme) or the browser (prefers-color-scheme) is light or dark; empty when it does not say.
/// Read when called: nothing follows later changes.
[[nodiscard]] inline std::optional<theme::Mode> systemThemeMode() {
#ifdef __EMSCRIPTEN__
    const bool dark = EM_ASM_INT({ return globalThis.matchMedia && globalThis.matchMedia('(prefers-color-scheme: dark)').matches ? 1 : 0; }) != 0;
    return dark ? theme::Mode::Dark : theme::Mode::Light;
#else
    switch (SDL_GetSystemTheme()) {
    case SDL_SYSTEM_THEME_DARK: return theme::Mode::Dark;
    case SDL_SYSTEM_THEME_LIGHT: return theme::Mode::Light;
    default: return std::nullopt;
    }
#endif
}

} // namespace gr::od

#endif
