#include "components/LegibleText.hpp"

#include <boost/ut.hpp>

const boost::ut::suite<"LegibleText"> legibleTextTests = [] {
    using namespace boost::ut;
    using gr::od::legibleTextAlpha;
    constexpr float kLegible = 6.f * 96.f / 72.f; // 6 pt
    constexpr float kFade    = 1.f * 96.f / 72.f; // 1 pt

    "text below 6 pt is not shown"_test = [] {
        expect(legibleTextAlpha(kLegible - 0.01f, kLegible, kFade) == 0.f);
        expect(legibleTextAlpha(0.f, kLegible, kFade) == 0.f);
    };

    "text fades in over 1 pt above 6 pt and is opaque beyond"_test = [] {
        expect(legibleTextAlpha(kLegible, kLegible, kFade) == 0.f);
        expect(approx(legibleTextAlpha(kLegible + kFade / 2.f, kLegible, kFade), 0.5f, 1e-5f));
        expect(legibleTextAlpha(kLegible + kFade, kLegible, kFade) == 1.f);
        expect(legibleTextAlpha(100.f, kLegible, kFade) == 1.f);
    };

    "the fade rises monotonically, so zooming never flickers"_test = [] {
        float previous = 0.f;
        for (float pixels = kLegible - 1.f; pixels < kLegible + kFade + 1.f; pixels += 0.05f) {
            const float alpha = legibleTextAlpha(pixels, kLegible, kFade);
            expect(alpha >= previous);
            previous = alpha;
        }
    };

    "without a fade band, the text switches at 6 pt"_test = [] {
        expect(legibleTextAlpha(kLegible - 0.01f, kLegible, 0.f) == 0.f);
        expect(legibleTextAlpha(kLegible, kLegible, 0.f) == 1.f);
    };
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
