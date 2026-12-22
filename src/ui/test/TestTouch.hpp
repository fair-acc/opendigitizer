#ifndef OPENDIGITIZER_TESTTOUCH_HPP
#define OPENDIGITIZER_TESTTOUCH_HPP

#include <SDL3/SDL_events.h>
#include <chrono>

namespace gr::od::test {

template<int instance> // distinct instance => distinct TouchHandler static state per test
struct ManualClock {
    using duration                  = std::chrono::milliseconds;
    using rep                       = duration::rep;
    using period                    = duration::period;
    using time_point                = std::chrono::time_point<ManualClock>;
    static constexpr bool is_steady = true;

    static inline time_point current{std::chrono::seconds{1}};
    static time_point        now() { return current; }
    static void              advance(duration step) { current += step; }
};

inline SDL_Event fingerEvent(SDL_EventType type, SDL_FingerID fingerId, float x = 0.5f, float y = 0.5f) {
    SDL_Event event{};
    event.type             = type;
    event.tfinger.type     = type;
    event.tfinger.fingerID = fingerId;
    event.tfinger.x        = x;
    event.tfinger.y        = y;
    return event;
}

constexpr SDL_FingerID kFirstFinger  = 101;
constexpr SDL_FingerID kSecondFinger = 202;

} // namespace gr::od::test

#endif
