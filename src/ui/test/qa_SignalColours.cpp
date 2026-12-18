#include "components/SignalColours.hpp"
#include <boost/ut.hpp>

#include <imgui.h>
#include <implot.h>

#include <set>

namespace {
void applyMode(gr::od::theme::Mode mode) {
    auto& lookAndFeel     = gr::od::LookAndFeel::mutableInstance();
    lookAndFeel.themeMode = mode;
    lookAndFeel.applyTheme();
}
} // namespace

int main() {
    using namespace boost::ut;
    using namespace gr::od;
    ImGui::CreateContext();
    ImPlot::CreateContext();
    applyMode(theme::Mode::Light);

    "slots are handed out in the theme's order and reused after release"_test = [] {
        SignalColours colours;
        const auto    themed = SignalColours::themedColours();

        const std::size_t s1 = colours.acquire();
        const std::size_t s2 = colours.acquire();
        expect(eq(s1, 0UZ));
        expect(eq(s2, 1UZ));
        expect(eq(colours.colour(s1), themed[0]));
        expect(eq(colours.colour(s2), themed[1]));

        colours.release(s1);
        expect(eq(colours.acquire(), s1)) << "a released slot is handed out first";
        expect(eq(colours.acquire(), 2UZ));
    };

    "a slot shows the colour of the current theme and mode"_test = [] {
        SignalColours       colours;
        const std::size_t   slot        = colours.acquire();
        const std::uint32_t lightColour = colours.colour(slot);
        applyMode(theme::Mode::Dark);
        const std::uint32_t darkColour = colours.colour(slot);
        applyMode(theme::Mode::Light);
        expect(eq(lightColour, 0x0000C8U)) << "Default's first light colour";
        expect(eq(darkColour, 0x42C6D1U)) << "Default's first dark colour";
    };

    "an explicit colour claims its themed slot, or takes an extra one"_test = [] {
        SignalColours       colours;
        const std::uint32_t second = SignalColours::themedColours()[1];

        expect(eq(colours.acquire(second), 1UZ)) << "a free themed colour keeps its slot";
        expect(eq(colours.acquire(), 0UZ));
        expect(eq(colours.acquire(), 2UZ)) << "the claimed slot is skipped";

        const std::size_t extra = colours.acquire(second);
        expect(eq(extra, SignalColours::kFirstExtraSlot)) << "a colour already in use takes an extra slot";
        expect(eq(colours.colour(extra), second));

        const std::size_t offTheme = colours.acquire(0xFF00FFU + 1U);
        expect(eq(offTheme, SignalColours::kFirstExtraSlot + 1UZ));
        expect(eq(colours.colour(offTheme), 0xFF00FFU + 1U));
    };

    "overflow colours are deterministic, distinct and never 0"_test = [] {
        SignalColours first;
        SignalColours second;

        const std::vector<std::uint32_t> themed      = SignalColours::themedColours();
        const std::size_t                themedCount = themed.size();
        std::set<std::uint32_t>          seen(themed.begin(), themed.end());
        for (std::size_t i = 0UZ; i < themedCount + 10UZ; ++i) {
            const std::size_t slot = first.acquire();
            expect(eq(second.acquire(), slot));
            expect(eq(first.colour(slot), second.colour(slot))) << "same colour in every instance";
            if (i < themedCount) {
                expect(eq(slot, i));
                continue;
            }
            expect(eq(slot, SignalColours::kFirstExtraSlot + i - themedCount));
            expect(neq(first.colour(slot), 0U)) << "0 means 'unset' for sinks";
            expect(seen.insert(first.colour(slot)).second) << "an overflow colour differs from all others";
        }
    };

    "a bright or dark request skips themed colours of the other brightness"_test = [] {
        SignalColours     colours;
        const std::size_t slot = colours.acquire(SignalColours::Brightness::Bright);
        expect(SignalColours::hasBrightness(colours.colour(slot), SignalColours::Brightness::Bright));
    };

    "ManagedColour holds a slot of the shared instance"_test = [] {
        {
            const ManagedColour sc1;
            const ManagedColour sc2;
            expect(neq(sc1.colour(), 0U));
            expect(neq(sc2.colour(), 0U));
            expect(neq(sc1.colour(), sc2.colour()));
            expect(neq(sc1._localSlot, sc2._localSlot));
        }
        const ManagedColour sc3;
        expect(eq(sc3._localSlot, 0UZ)) << "the destructors released their slots";
    };

    "ManagedColour::setColour"_test = [] {
        ManagedColour sc;
        sc.setColour(0xFF00FF);
        expect(eq(sc.colour(), 0xFF00FFU));
    };

    return 0;
}
