#include "../common/TouchHandler.hpp" // first: the header must compile standalone

#include <boost/ut.hpp>

#include <algorithm>
#include <chrono>
#include <ostream>
#include <vector>

using namespace gr::od;

using namespace boost::ut;
using namespace std::chrono_literals;

namespace {

template<int instance> // distinct instance => distinct TouchHandler static state per test
struct ManualClock {
    using duration                  = std::chrono::milliseconds;
    using rep                       = duration::rep;
    using period                    = duration::period;
    using time_point                = std::chrono::time_point<ManualClock>;
    static constexpr bool is_steady = true;

    static inline time_point current{1s};
    static time_point        now() { return current; }
    static void              advance(duration step) { current += step; }
};

SDL_Event fingerEvent(SDL_EventType type, SDL_FingerID fingerId, float x = 0.5f, float y = 0.5f) {
    SDL_Event event{};
    event.type             = type;
    event.tfinger.type     = type;
    event.tfinger.fingerID = fingerId;
    event.tfinger.x        = x;
    event.tfinger.y        = y;
    return event;
}

struct ButtonEvent {
    int  button;
    bool down;
    bool operator==(const ButtonEvent&) const = default;

    friend std::ostream& operator<<(std::ostream& os, const ButtonEvent& event) { return os << std::format("{{button:{} down:{}}}", event.button, event.down); }
};

std::vector<ButtonEvent> queuedButtonEvents() {
    std::vector<ButtonEvent> events;
    for (const ImGuiInputEvent& event : GImGui->InputEventsQueue) {
        if (event.Type == ImGuiInputEventType_MouseButton) {
            events.push_back({event.MouseButton.Button, event.MouseButton.Down});
        }
    }
    return events;
}

void startWithEmptyInputQueue() {
    if (ImGui::GetCurrentContext() == nullptr) {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImGui::GetIO().DisplaySize = {1000.f, 1000.f};
    }
    GImGui->InputEventsQueue.resize(0);
}

constexpr SDL_FingerID kFirstFinger  = 101;
constexpr SDL_FingerID kSecondFinger = 202;

const suite<"TouchHandler finger lifecycle"> lifecycleTests = [] {
    "short tap is a left click"_test = [] {
        using Clock   = ManualClock<0>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kFirstFinger));
        expect(eq(Handler::nFingers, 1UZ));
        Clock::advance(100ms);
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_UP, kFirstFinger));

        expect(eq(Handler::nFingers, 0UZ));
        expect(Handler::fingerUp);
        expect(queuedButtonEvents() == std::vector<ButtonEvent>{{ImGuiMouseButton_Left, true}, {ImGuiMouseButton_Left, false}});
    };

    "a finger made from mouse events is not counted, so one real finger never makes a two-finger gesture"_test = [] {
        using Clock   = ManualClock<22>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kFirstFinger));
        SDL_Event fromMouse       = fingerEvent(SDL_EVENT_FINGER_DOWN, kSecondFinger, .6f, .6f);
        fromMouse.tfinger.touchID = SDL_MOUSE_TOUCHID;
        Handler::onSdlEvent(fromMouse);
        expect(eq(Handler::nFingers, 1UZ));
        expect(!Handler::gestureActive);
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_UP, kFirstFinger));
        expect(eq(Handler::nFingers, 0UZ));
    };

    "long press is a right click"_test = [] {
        using Clock   = ManualClock<1>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kFirstFinger));
        Clock::advance(600ms);
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_UP, kFirstFinger));

        expect(eq(Handler::nFingers, 0UZ));
        expect(queuedButtonEvents() == std::vector<ButtonEvent>{{ImGuiMouseButton_Left, true}, {ImGuiMouseButton_Left, false}, {ImGuiMouseButton_Right, true}, {ImGuiMouseButton_Right, false}});
    };

    "two-finger gesture releases the single-finger press and never clicks"_test = [] {
        using Clock   = ManualClock<2>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kFirstFinger, 0.2f));
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kSecondFinger, 0.8f));
        expect(eq(Handler::nFingers, 2UZ));
        expect(Handler::gestureActive);

        Clock::advance(100ms);
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_UP, kSecondFinger, 0.8f));
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_UP, kFirstFinger, 0.2f));
        Handler::updateGestures();

        expect(eq(Handler::nFingers, 0UZ));
        expect(!Handler::gestureActive);
        expect(queuedButtonEvents() == std::vector<ButtonEvent>{{ImGuiMouseButton_Left, true}, {ImGuiMouseButton_Left, false}});
    };

    "finger silent for more than 5 s is released"_test = [] {
        using Clock   = ManualClock<3>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kFirstFinger));
        Clock::advance(4s);
        Handler::updateGestures();
        expect(eq(Handler::nFingers, 1UZ)) << "still within the grace period";

        Clock::advance(2s);
        Handler::updateGestures();
        expect(eq(Handler::nFingers, 0UZ));
        expect(!Handler::fingerPressed[0]);
        expect(queuedButtonEvents() == std::vector<ButtonEvent>{{ImGuiMouseButton_Left, true}, {ImGuiMouseButton_Left, false}});
    };
};

// SDL3 SDL_EVENT_FINGER_CANCELED: the touch ended without a lift (e.g. browser 'touchcancel'), hence it is no click
const suite<"TouchHandler cancelled touch"> cancelTests = [] {
    "cancel releases the finger without clicking or signalling a lift"_test = [] {
        using Clock   = ManualClock<10>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kFirstFinger));
        Handler::endFrame();
        Clock::advance(600ms); // would be a right click had the finger been lifted
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_CANCELED, kFirstFinger));

        expect(eq(Handler::nFingers, 0UZ));
        expect(!Handler::fingerPressed[0]);
        expect(!Handler::fingerUp);
        expect(Handler::fingerIdToIndex.empty());
        expect(queuedButtonEvents() == std::vector<ButtonEvent>{{ImGuiMouseButton_Left, true}, {ImGuiMouseButton_Left, false}}) << "press released, no right click";
    };

    "cancelled touch is no longer active in the next frame"_test = [] {
        using Clock   = ManualClock<11>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kFirstFinger));
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_CANCELED, kFirstFinger));
        Clock::advance(10s);
        Handler::updateGestures();

        expect(eq(Handler::nFingers, 0UZ)) << "no inactivity recovery needed";
        Handler::endFrame();
        expect(!Handler::touchActive);
        expect(!Handler::fingerDown);
    };

    "cancelling one of two fingers keeps the gesture until the other lifts"_test = [] {
        using Clock   = ManualClock<12>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kFirstFinger, 0.2f));
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kSecondFinger, 0.8f));
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_CANCELED, kSecondFinger, 0.8f));
        Handler::updateGestures();
        expect(eq(Handler::nFingers, 1UZ));
        expect(Handler::gestureActive);

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_UP, kFirstFinger, 0.2f));
        Handler::updateGestures();
        expect(eq(Handler::nFingers, 0UZ));
        expect(!Handler::gestureActive);
        expect(std::ranges::none_of(queuedButtonEvents(), [](const ButtonEvent& event) { return event.button == ImGuiMouseButton_Right; }));
    };

    "cancel or lift of an unknown finger is ignored"_test = [] {
        using Clock   = ManualClock<13>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_CANCELED, kFirstFinger));
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_UP, kSecondFinger));

        expect(eq(Handler::nFingers, 0UZ));
        expect(Handler::fingerIdToIndex.empty());
        expect(queuedButtonEvents().empty());
    };
};

// ImGui knows ImGuiMouseButton_COUNT (5) buttons; a lone finger is the primary pointer, whatever slot it occupies
const suite<"TouchHandler finger slots"> slotTests = [] {
    "lone finger in a high slot presses the left button"_test = [] {
        using Clock   = ManualClock<20>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        constexpr SDL_FingerID kFingers = 6;
        for (SDL_FingerID finger = 1; finger <= kFingers; ++finger) {
            Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, finger));
        }
        for (SDL_FingerID finger = 1; finger <= kFingers; ++finger) {
            Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_UP, finger));
        }
        Handler::updateGestures();
        Handler::endFrame();
        GImGui->InputEventsQueue.resize(0);

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kFirstFinger));
        expect(eq(Handler::fingerIdToIndex.at(kFirstFinger), std::size_t{kFingers - 1})) << "reuses the most recently released slot";
        Clock::advance(100ms);
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_UP, kFirstFinger));

        expect(queuedButtonEvents() == std::vector<ButtonEvent>{{ImGuiMouseButton_Left, true}, {ImGuiMouseButton_Left, false}});
    };

    "a finger beyond kMaxFingers is ignored, not given a slot"_test = [] {
        using Clock   = ManualClock<23>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        for (SDL_FingerID finger = 1; finger <= static_cast<SDL_FingerID>(Handler::kMaxFingers) + 1; ++finger) {
            Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, finger));
        }
        expect(eq(Handler::nFingers, Handler::kMaxFingers));
        expect(eq(Handler::fingerIdToIndex.size(), Handler::kMaxFingers));
        expect(!Handler::fingerIdToIndex.contains(static_cast<SDL_FingerID>(Handler::kMaxFingers) + 1));

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_UP, 1));
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, 99));
        expect(eq(Handler::fingerIdToIndex.at(99), 0UZ)) << "a lifted finger's slot is free again";
    };

    "motion of an unknown finger is ignored"_test = [] {
        using Clock   = ManualClock<21>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_MOTION, kFirstFinger));
        expect(Handler::fingerIdToIndex.empty());
        expect(std::ranges::none_of(Handler::fingerPressed, std::identity{}));

        Clock::advance(6s);
        Handler::updateGestures();
        expect(eq(Handler::nFingers, 0UZ)) << "no phantom finger to recover";
    };
};

const suite<"TouchHandler two-finger gesture"> twoFingerTests = [] {
    "two pressed fingers make a gesture until one of them falls silent"_test = [] {
        using Clock   = ManualClock<30>;
        using Handler = TouchHandler<Clock>;
        startWithEmptyInputQueue();

        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kFirstFinger, 0.2f));
        expect(!Handler::isTwoFingerGesture(Clock::now())) << "one finger";
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_DOWN, kSecondFinger, 0.8f));
        expect(Handler::isTwoFingerGesture(Clock::now()));

        Clock::advance(Handler::kLostFingerTimeout - 1s);
        Handler::onSdlEvent(fingerEvent(SDL_EVENT_FINGER_MOTION, kSecondFinger, 0.7f));
        expect(Handler::isTwoFingerGesture(Clock::now())) << "a finger held still is still pressed";
        Clock::advance(2s);
        expect(!Handler::isTwoFingerGesture(Clock::now())) << "the first finger was silent for longer than kLostFingerTimeout";
    };

    "pinchedView scales by the ratio of the finger distances about the canvas point between them"_test = [] {
        const ImRect canvas{{100.f, 50.f}, {1100.f, 850.f}};
        const ImRect view{{0.f, 0.f}, {1000.f, 800.f}}; // one canvas unit per pixel
        const ImRect zoomed = pinchedView(view, canvas, Pinch{.distance = 100.f, .centre = {600.f, 450.f}}, Pinch{.distance = 200.f, .centre = {600.f, 450.f}}, .1f, 8.f);
        expect(approx(zoomed.Min.x, 250.f, 1e-3f) && approx(zoomed.Min.y, 200.f, 1e-3f)) << std::format("({}, {})", zoomed.Min.x, zoomed.Min.y);
        expect(approx(zoomed.Max.x, 750.f, 1e-3f) && approx(zoomed.Max.y, 600.f, 1e-3f)) << std::format("({}, {})", zoomed.Max.x, zoomed.Max.y);
    };

    "pinchedView pans by the centre's movement at the current zoom"_test = [] {
        const ImRect canvas{{0.f, 0.f}, {1000.f, 800.f}};
        const ImRect view{{0.f, 0.f}, {500.f, 400.f}}; // zoom 2
        const ImRect panned = pinchedView(view, canvas, Pinch{.distance = 100.f, .centre = {500.f, 400.f}}, Pinch{.distance = 100.f, .centre = {530.f, 380.f}}, .1f, 8.f);
        expect(approx(panned.Min.x, -15.f, 1e-3f) && approx(panned.Min.y, 10.f, 1e-3f)) << std::format("({}, {})", panned.Min.x, panned.Min.y);
        expect(approx(panned.GetWidth(), 500.f, 1e-3f) && approx(panned.GetHeight(), 400.f, 1e-3f)) << "the zoom stays";
    };

    "pinchedView clamps the zoom"_test = [] {
        const ImRect canvas{{0.f, 0.f}, {800.f, 800.f}};
        const ImRect view{{0.f, 0.f}, {800.f, 800.f}};
        const ImRect zoomedIn = pinchedView(view, canvas, Pinch{.distance = 10.f, .centre = {400.f, 400.f}}, Pinch{.distance = 1000.f, .centre = {400.f, 400.f}}, .1f, 8.f);
        expect(approx(zoomedIn.GetWidth(), 100.f, 1e-3f)) << "at most 8x";
        const ImRect zoomedOut = pinchedView(view, canvas, Pinch{.distance = 1000.f, .centre = {400.f, 400.f}}, Pinch{.distance = 10.f, .centre = {400.f, 400.f}}, .1f, 8.f);
        expect(approx(zoomedOut.GetWidth(), 8000.f, 1e-2f)) << "at least 0.1x";
    };
};

} // namespace

// suites run here, not at exit, where the static state they use may already be destroyed
int main() { return boost::ut::cfg<boost::ut::override>.run(); }
