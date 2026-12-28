#ifndef OPENDIGITIZER_BLOCKS_DEVICE_CHANNELS_HPP
#define OPENDIGITIZER_BLOCKS_DEVICE_CHANNELS_HPP

#include <gnuradio-4.0/Tag.hpp>
#include <gnuradio-4.0/Value.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

namespace gr::od {

/// ±, the larger of |signal_min| and |signal_max| in `map`, else `previous`
[[nodiscard]] inline float rangeIn(const gr::property_map& map, float previous) {
    const std::string minKey(gr::tag::kSignalMin.key());
    const std::string maxKey(gr::tag::kSignalMax.key());
    if (!map.contains(minKey) && !map.contains(maxKey)) {
        return previous;
    }
    return std::max(std::abs(map.template value_or<float>(minKey, 0.f)), std::abs(map.template value_or<float>(maxKey, 0.f)));
}

/// the channels of one device, read in step: a channel silent for longer than kSilentAfter is not waited for, as the device may not use it
struct DeviceChannels {
    using TimePoint = std::chrono::steady_clock::time_point;

    static constexpr auto kSilentAfter = std::chrono::milliseconds(100); // above the gap between two deliveries of a device, below what the input buffers hold

    std::optional<TimePoint> lastDelivery; // of any channel
    std::optional<TimePoint> silentSince;  // the first call after `lastDelivery` that found no samples
    std::vector<TimePoint>   lastDeliveryOf;

    /// how many samples to read from every channel that has them, `available` counting them per channel
    [[nodiscard]] std::size_t samplesInStep(std::ranges::random_access_range auto&& available, TimePoint now) {
        lastDeliveryOf.resize(std::ranges::size(available));
        if (std::ranges::any_of(available, [](std::size_t count) { return count > 0UZ; })) {
            const bool resumes = !lastDelivery || (silentSince && now - *silentSince > kSilentAfter); // the device may use other channels now: all are awaited
            for (const auto& [count, last] : std::views::zip(available, lastDeliveryOf)) {
                last = resumes || count > 0UZ ? now : last;
            }
            lastDelivery = now;
            silentSince.reset();
        } else if (!silentSince) {
            silentSince = now;
        }
        const auto isAwaited = [now](const auto& countAndLast) { return now - std::get<1>(countAndLast) <= kSilentAfter; };
        auto       awaited   = std::views::zip(available, lastDeliveryOf) | std::views::filter(isAwaited) | std::views::keys;
        return awaited.empty() ? 0UZ : std::ranges::min(awaited);
    }
};

} // namespace gr::od

#endif // OPENDIGITIZER_BLOCKS_DEVICE_CHANNELS_HPP
