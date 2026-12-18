#ifndef OPENDIGITIZER_UI_COMPONENTS_SIGNAL_COLOURS_HPP
#define OPENDIGITIZER_UI_COMPONENTS_SIGNAL_COLOURS_HPP

#include "../common/LookAndFeel.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace gr::od {

/// 0xRRGGBB colours handed to signals by slot: the theme's chart signal colours (palette.chart.signals), then from
/// kFirstExtraSlot explicit and overflow colours; a slot in use is not handed out again until it is released.
struct SignalColours {
    static constexpr std::size_t kFirstExtraSlot = theme::kMaxThemeListItems;

    static inline std::vector<std::uint32_t> _themedColours;
    static inline std::mutex                 _themedColoursMutex; // LookAndFeel::applyTheme sets them on the UI thread
    std::vector<std::uint32_t>               _extraSlotColours;
    std::vector<std::size_t>                 _used;
    mutable std::mutex                       _mutex; // ImPlotSink::settingsChanged acquires on the scheduler's threads

    enum class Brightness { Any, Bright, Dark };

    static constexpr std::string_view kBrightnessUiConstraintsKey = "color_brightness";

    static SignalColours& instance() {
        static SignalColours colours;
        return colours;
    }

    static void setThemedColours(std::vector<std::uint32_t> colours) {
        const std::scoped_lock lock(_themedColoursMutex);
        _themedColours = std::move(colours);
    }

    [[nodiscard]] static std::vector<std::uint32_t> themedColours() {
        const std::scoped_lock lock(_themedColoursMutex);
        return _themedColours;
    }

    [[nodiscard]] static std::uint32_t rgbOf(const ImVec4& colour) {
        const auto channel = [](float value) { return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.f, 1.f) * 255.f)); };
        return (channel(colour.x) << 16U) | (channel(colour.y) << 8U) | channel(colour.z);
    }

    [[nodiscard]] static bool hasBrightness(std::uint32_t colour, Brightness brightness) {
        const ImVec4 rgb{static_cast<float>((colour >> 16U) & 0xFFU) / 255.f, static_cast<float>((colour >> 8U) & 0xFFU) / 255.f, static_cast<float>(colour & 0xFFU) / 255.f, 1.f};
        using enum Brightness;
        switch (brightness) {
        case Any: return true;
        case Bright: return luminance(rgb) > .7f;
        case Dark: return luminance(rgb) < .3f;
        }
        std::unreachable();
    }

    [[nodiscard]] bool isUsed(std::size_t slot) const {
        const std::scoped_lock lock(_mutex);
        return isUsedUnlocked(slot);
    }

    [[nodiscard]] std::uint32_t colour(std::size_t slot) const {
        const std::scoped_lock lock(_mutex);
        return colourOfUnlocked(slot, themedColours());
    }

    [[nodiscard]] std::size_t acquire(Brightness brightness = Brightness::Any) {
        const std::scoped_lock           lock(_mutex);
        const std::vector<std::uint32_t> themed = themedColours();
        for (std::size_t slot = 0UZ; slot < themed.size(); ++slot) {
            if (!isUsedUnlocked(slot) && hasBrightness(themed[slot], brightness)) {
                _used.push_back(slot);
                return slot;
            }
        }
        return appendUnlocked(overflowColourUnlocked(brightness, themed));
    }

    [[nodiscard]] std::size_t acquire(std::uint32_t colourOfSignal) {
        const std::scoped_lock           lock(_mutex);
        const std::vector<std::uint32_t> themed = themedColours();
        for (std::size_t slot = 0UZ; slot < themed.size(); ++slot) {
            if (!isUsedUnlocked(slot) && themed[slot] == colourOfSignal) {
                _used.push_back(slot);
                return slot;
            }
        }
        return appendUnlocked(colourOfSignal);
    }

    void release(std::size_t slot) {
        const std::scoped_lock lock(_mutex);
        std::erase(_used, slot);
    }

    [[nodiscard]] std::uint32_t overflowColour(Brightness brightness = Brightness::Any) const {
        const std::scoped_lock lock(_mutex);
        return overflowColourUnlocked(brightness, themedColours());
    }

    [[nodiscard]] bool isUsedUnlocked(std::size_t slot) const { return std::ranges::contains(_used, slot); }

    [[nodiscard]] std::uint32_t colourOfUnlocked(std::size_t slot, std::span<const std::uint32_t> themed) const {
        if (slot >= kFirstExtraSlot) {
            return slot - kFirstExtraSlot < _extraSlotColours.size() ? _extraSlotColours[slot - kFirstExtraSlot] : 0U;
        }
        return themed.empty() ? 0U : themed[slot % themed.size()];
    }

    std::size_t appendUnlocked(std::uint32_t colourOfSignal) {
        _extraSlotColours.push_back(colourOfSignal);
        _used.push_back(kFirstExtraSlot + _extraSlotColours.size() - 1UZ);
        return _used.back();
    }

    /// deterministic, never 0 (unset for sinks), and none of the colours handed out so far
    [[nodiscard]] std::uint32_t overflowColourUnlocked(Brightness brightness, std::span<const std::uint32_t> themed) const {
        const auto    isTaken   = [this, themed](std::uint32_t candidate) { return std::ranges::contains(_extraSlotColours, candidate) || std::ranges::contains(themed, candidate); };
        std::uint32_t candidate = 0U;
        for (auto seed = static_cast<std::uint32_t>(_extraSlotColours.size()) + 1U; candidate == 0U || isTaken(candidate) || !hasBrightness(candidate, brightness); ++seed) {
            candidate = (seed * 0x9E3779B9U) >> 8U;
        }
        return candidate;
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
