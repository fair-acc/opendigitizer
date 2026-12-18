#ifndef OPENDIGITIZER_UI_COMPONENTS_SIGNAL_COLOURS_HPP
#define OPENDIGITIZER_UI_COMPONENTS_SIGNAL_COLOURS_HPP

#include "../common/LookAndFeel.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace gr::od {

/// 0xRRGGBB colours assigned to signals by slot; a colour in use is not handed out again until released.
struct SignalColours {
    using Mode = theme::Mode;

    Mode                                      themeMode = Mode::Light;
    std::array<std::vector<std::uint32_t>, 2> palettes{{
        {0x0000C8, 0xC80000, 0x00C800, 0xFFA500, 0xFF00FF, 0x00FFFF, 0xA9A9A9, 0xFFC0CB, 0x000000},
        {0x5995BD, 0xD97347, 0xEDB120, 0xDA51F5, 0x77AC30, 0x4DBEEE, 0xA2898D},
    }};
    std::vector<std::uint32_t>                _used;

    enum class Brightness { Any, Bright, Dark };

    /// the key in the ui_constraints of a sink which says what Brightness its automatically assigned color should have
    static constexpr std::string_view kBrightnessUiConstraintsKey = "color_brightness";

    static SignalColours& instance() {
        static SignalColours colours;
        return colours;
    }

    [[nodiscard]] std::vector<std::uint32_t>&       palette() { return palettes[static_cast<std::size_t>(std::to_underlying(themeMode))]; }
    [[nodiscard]] const std::vector<std::uint32_t>& palette() const { return palettes[static_cast<std::size_t>(std::to_underlying(themeMode))]; }

    [[nodiscard]] bool setModePalette(Mode mode, std::string_view themeName) {
        static const std::array<std::pair<std::string_view, std::vector<std::uint32_t>>, 7> kNamedPalettes{{
            {"misc", {0x5DA5DA, 0xF15854, 0xFAA43A, 0x60BD68, 0xF17CB0, 0xB2912F, 0xB276B2, 0xDECF3F, 0x4D4D4D}},
            {"adobe", {0x00A4E4, 0xFF0000, 0xFBB034, 0xFFDD00, 0xC1D82F, 0x8A7967, 0x6A737B}},
            {"dell", {0x0085C3, 0x7AB800, 0xF2AF00, 0xDC5034, 0x6E2585, 0x71C6C1, 0x009BBB, 0x444444}},
            {"equidistant", {0x003F5C, 0x2F4B7C, 0x665191, 0xA05195, 0xD45087, 0xF95D6A, 0xFF7C43, 0xFFA600}},
            {"tuneviewer", {0x0000C8, 0xC80000, 0x00C800, 0xFFA500, 0xFF00FF, 0x00FFFF, 0xA9A9A9, 0xFFC0CB, 0x000000}},
            {"matlab-light", {0x0072BD, 0xD95319, 0xEDB120, 0x7E2F8E, 0x77AC30, 0x4DBEEE, 0xA2142F}},
            {"matlab-dark", {0x5995BD, 0xD97347, 0xEDB120, 0xDA51F5, 0x77AC30, 0x4DBEEE, 0xA2898D}},
        }};
        const auto                                                                          found = std::ranges::find(kNamedPalettes, themeName, &std::pair<std::string_view, std::vector<std::uint32_t>>::first);
        if (found == kNamedPalettes.end()) {
            return false;
        }
        auto& slots = palettes[static_cast<std::size_t>(std::to_underlying(mode))];
        if (!std::ranges::equal(slots, found->second)) {
            slots = found->second;
        }
        return true;
    }

    [[nodiscard]] bool isUsed(std::uint32_t colour) const { return std::ranges::contains(_used, colour); }

    void markUsed(std::uint32_t colour) {
        if (!isUsed(colour)) {
            _used.push_back(colour);
        }
    }

    [[nodiscard]] static bool isDark(std::uint32_t colour) {
        const ImVec4 rgb{static_cast<float>((colour >> 16U) & 0xFFU) / 255.f, static_cast<float>((colour >> 8U) & 0xFFU) / 255.f, static_cast<float>(colour & 0xFFU) / 255.f, 1.f};
        return luminance(rgb) < .3f;
    }
    [[nodiscard]] static bool isBright(std::uint32_t colour) {
        const ImVec4 rgb{static_cast<float>((colour >> 16U) & 0xFFU) / 255.f, static_cast<float>((colour >> 8U) & 0xFFU) / 255.f, static_cast<float>(colour & 0xFFU) / 255.f, 1.f};
        return luminance(rgb) > .7f;
    }

    [[nodiscard]] static bool hasBrightness(std::uint32_t colour, Brightness brightness) {
        using enum Brightness;
        switch (brightness) {
        case Any: return true;
        case Bright: return isBright(colour);
        case Dark: return isDark(colour);
        }
        std::unreachable();
    }

    [[nodiscard]] std::size_t acquire(Brightness brightness = Brightness::Any) {
        auto& slots = palette();
        if (const auto free = std::ranges::find_if(slots, [this, brightness](std::uint32_t colour) { return !isUsed(colour) && hasBrightness(colour, brightness); }); free != slots.end()) {
            markUsed(*free);
            return static_cast<std::size_t>(free - slots.begin());
        }
        return append(overflowColour(slots.size(), brightness));
    }

    [[nodiscard]] std::size_t acquire(std::uint32_t colour) {
        const auto& slots = palette();
        if (const auto slot = std::ranges::find(slots, colour); slot != slots.end() && !isUsed(colour)) {
            markUsed(colour);
            return static_cast<std::size_t>(slot - slots.begin());
        }
        return append(colour);
    }

    void release(std::size_t slot) {
        if (const auto& slots = palette(); slot < slots.size()) {
            std::erase(_used, slots[slot]);
        }
    }

    [[nodiscard]] std::uint32_t colour(std::size_t slot) const {
        const auto& slots = palette();
        return slots.empty() ? 0U : slots[slot % slots.size()];
    }

    std::size_t append(std::uint32_t colour) {
        auto& slots = palette();
        slots.push_back(colour);
        markUsed(colour);
        return slots.size() - 1UZ;
    }

    [[nodiscard]] std::uint32_t overflowColour(std::size_t slot, Brightness brightness = Brightness::Any) const {
        std::uint32_t colour = 0U;
        for (auto seed = static_cast<std::uint32_t>(slot) + 1U; colour == 0U || std::ranges::contains(palette(), colour) || isUsed(colour) || !hasBrightness(colour, brightness); ++seed) {
            colour = (seed * 0x9E3779B9U) >> 8U;
        }
        return colour;
    }
};

/// a slot of SignalColours::instance(), released on destruction
struct ManagedColour {
    std::size_t _localSlot = SignalColours::instance().acquire();

    ManagedColour() = default;
    explicit ManagedColour(std::uint32_t initialColour) : _localSlot(SignalColours::instance().acquire(initialColour)) {}
    ManagedColour(const ManagedColour&)            = delete;
    ManagedColour& operator=(const ManagedColour&) = delete;
    ~ManagedColour() { SignalColours::instance().release(_localSlot); }

    void updateColour(SignalColours::Brightness brightness = SignalColours::Brightness::Any) {
        SignalColours::instance().release(_localSlot);
        _localSlot = SignalColours::instance().acquire(brightness);
    }

    void setColour(std::uint32_t newColour) {
        SignalColours::instance().release(_localSlot);
        _localSlot = SignalColours::instance().acquire(newColour);
    }

    [[nodiscard]] std::uint32_t colour() const { return SignalColours::instance().colour(_localSlot); }
};

} // namespace gr::od

#endif
