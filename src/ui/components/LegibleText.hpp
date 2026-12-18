#ifndef OPENDIGITIZER_UI_COMPONENTS_LEGIBLETEXT_HPP
#define OPENDIGITIZER_UI_COMPONENTS_LEGIBLETEXT_HPP

#include <algorithm>

namespace gr::od {

/// 0 while text renders below legiblePixels on screen, 1 from legiblePixels + fadePixels on, fading linearly in between
[[nodiscard]] constexpr float legibleTextAlpha(float fontPixelsOnScreen, float legiblePixels, float fadePixels) noexcept {
    if (fadePixels <= 0.f) {
        return fontPixelsOnScreen < legiblePixels ? 0.f : 1.f;
    }
    if (fontPixelsOnScreen >= legiblePixels + fadePixels) {
        return 1.f;
    }
    return std::clamp((fontPixelsOnScreen - legiblePixels) / fadePixels, 0.f, 1.f);
}

} // namespace gr::od

#endif // OPENDIGITIZER_UI_COMPONENTS_LEGIBLETEXT_HPP
