#include "ImGuiTestApp.hpp"

#include "../common/LookAndFeel.hpp"
#include <boost/ut.hpp>

using namespace gr::od;

using namespace boost;

namespace {
struct FontSizes {
    float legacyTiny        = 0.f;
    float legacySmall       = 0.f;
    float legacyNormal      = 0.f;
    float hostNormalTiny    = 0.f;
    float hostNormalSmall   = 0.f;
    float hostDoubleTiny    = 0.f;
    float hostDoubleSmall   = 0.f;
    float nestedNormal      = 0.f;
    float hostNormalNoFonts = 0.f;
};
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "chart_font_size", "follows host font size");
        t->SetVarsDataType<FontSizes>();

        t->GuiFunc = [](ImGuiTestContext* ctx) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoSavedSettings);
            auto&       sizes      = ctx->GetVars<FontSizes>();
            const auto& lnf        = LookAndFeel::instance();
            const float normalSize = lnf.fontNormal()->LegacySize;

            auto sizeOf = [&](ImFont* face, float hostSize) {
                imw::FontWithSize host(nullptr, hostSize);
                imw::FontWithSize faceWithSize(face, lnf.relativeFontSize(face));
                return ImGui::GetFontSize();
            };
            auto legacySizeOf = [&](ImFont* face) {
                imw::FontWithSize faceWithSize(face, face->LegacySize);
                return ImGui::GetFontSize();
            };

            sizes.legacyTiny      = legacySizeOf(lnf.fontTiny());
            sizes.legacySmall     = legacySizeOf(lnf.fontSmall());
            sizes.legacyNormal    = legacySizeOf(lnf.fontNormal());
            sizes.hostNormalTiny  = sizeOf(lnf.fontTiny(), normalSize);
            sizes.hostNormalSmall = sizeOf(lnf.fontSmall(), normalSize);
            sizes.hostDoubleTiny  = sizeOf(lnf.fontTiny(), 2.f * normalSize);
            sizes.hostDoubleSmall = sizeOf(lnf.fontSmall(), 2.f * normalSize);

            imw::FontWithSize host(nullptr, normalSize);
            {
                imw::FontWithSize small(lnf.fontSmall(), lnf.relativeFontSize(lnf.fontSmall()));
                imw::FontWithSize normal(lnf.fontNormal(), lnf.relativeFontSize(lnf.fontNormal(), ImGui::GetFont()));
                sizes.nestedNormal = ImGui::GetFontSize();
            }
            imw::FontWithSize face(nullptr, LookAndFeel::instance().relativeFontSize(nullptr));
            sizes.hostNormalNoFonts = ImGui::GetFontSize();
        };

        t->TestFunc = [](ImGuiTestContext* ctx) {
            ut::test("chart faces follow the host font size") = [ctx] {
                const auto& sizes = ctx->GetVars<FontSizes>();
                test::waitUntil(ctx, "a frame measured the sizes", [&sizes] { return sizes.hostNormalNoFonts > 0.f; });
                constexpr float kTol = 1e-3f;

                ut::expect(sizes.legacyTiny > 0.f && sizes.legacySmall > sizes.legacyTiny);
                ut::expect(ut::approx(sizes.hostNormalTiny, sizes.legacyTiny, kTol)) << "standalone tiny size unchanged";
                ut::expect(ut::approx(sizes.hostNormalSmall, sizes.legacySmall, kTol)) << "standalone small size unchanged";
                ut::expect(ut::approx(sizes.hostDoubleTiny, 2.f * sizes.legacyTiny, kTol)) << "tiny scales with the host size";
                ut::expect(ut::approx(sizes.hostDoubleSmall, 2.f * sizes.legacySmall, kTol)) << "small scales with the host size";
                ut::expect(ut::approx(sizes.nestedNormal, sizes.legacyNormal, kTol)) << "normal text inside a small-font panel keeps its size";
                ut::expect(ut::approx(sizes.hostNormalNoFonts, sizes.legacyNormal, kTol)) << "unloaded faces keep the current size";
            };
        };
    }
};

int main(int, char**) {
    TestApp app({.useInteractiveMode = false, .screenshotPrefix = "chart_font_size"});
    return app.runTests() ? 0 : 1;
}
