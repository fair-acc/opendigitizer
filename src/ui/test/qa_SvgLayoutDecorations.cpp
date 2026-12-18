#include "ImGuiTestApp.hpp"

#include <boost/ut.hpp>

#include <common/LookAndFeel.hpp>
#include <layout/SvgLayout.hpp>
#include <layout/SvgLayoutDecorations.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <optional>
#include <print>
#include <source_location>
#include <string_view>
#include <tuple>
#include <vector>

CMRC_DECLARE(ui_test_assets);

using namespace gr::od;
using namespace boost::ut;

namespace {

using CapturedPixels = test::ImGuiTestApp::CapturedPixels;

constexpr ImVec2 kRootTopLeft{20.f, 30.f};
constexpr ImVec2 kRootSize{400.f, 80.f};
constexpr float  kWiderRootWidth = 600.f;
constexpr int    kColorTolerance = 1; // rounding of the tint and the blending

struct TestState {
    layout::SvgLayout layout;
    ImRect            root{kRootTopLeft, kRootTopLeft + kRootSize};
    bool              drawDecorations  = true;
    float             framebufferScale = 1.f;
};

TestState* gState = nullptr;

[[nodiscard]] layout::NodeRegionRects placeFixtureLayout(const TestState& state) { return layout::resolveLayout(state.layout, layout::resolveDisplayedNodes(state.layout, {}).isDisplayed, state.root, {}); }

[[nodiscard]] ImRect rectOfFixtureNode(const TestState& state, std::string_view id) {
    const auto node = std::ranges::find(state.layout.nodes, id, &layout::LayoutNode::id);
    expect(node != state.layout.nodes.end()) << fatal << std::format("the fixture has the node {}", id);
    return placeFixtureLayout(state)[static_cast<std::size_t>(std::distance(state.layout.nodes.begin(), node))].value_or(ImRect{});
}

[[nodiscard]] CapturedPixels::Rgb capturedColorAtPosition(const CapturedPixels& pixels, const ImRect& captured, ImVec2 position) {
    const auto x = static_cast<std::size_t>(position.x - captured.Min.x);
    const auto y = static_cast<std::size_t>(position.y - captured.Min.y);
    return CapturedPixels::rgb(pixels.rgba[y * static_cast<std::size_t>(pixels.width) + x]);
}

[[nodiscard]] CapturedPixels::Rgb blendColorOverBackground(ImVec4 color, CapturedPixels::Rgb background) {
    const auto blend = [&color](float channel, int backgroundChannel) { return static_cast<int>(std::lround(channel * color.w * 255.f + static_cast<float>(backgroundChannel) * (1.f - color.w))); };
    return {.red = blend(color.x, background.red), .green = blend(color.y, background.green), .blue = blend(color.z, background.blue)};
}

[[nodiscard]] bool isSameColor(CapturedPixels::Rgb first, CapturedPixels::Rgb second) { return std::abs(first.red - second.red) <= kColorTolerance && std::abs(first.green - second.green) <= kColorTolerance && std::abs(first.blue - second.blue) <= kColorTolerance; }

[[nodiscard]] std::string formatColor(CapturedPixels::Rgb color) { return std::format("#{:02X}{:02X}{:02X}", color.red, color.green, color.blue); }

[[nodiscard]] ImVec4 colorOfFixturePaletteKey(std::string_view paletteKey) {
    const std::optional<ImVec4> color = LookAndFeel::instance().colorOfPaletteKey(paletteKey);
    expect(color.has_value()) << fatal << std::format("the theme has a color for {}", paletteKey);
    return *color;
}

[[nodiscard]] int userTextureCount() { return ImGui::GetCurrentContext()->UserTextures.Size; }

[[nodiscard]] std::vector<int> widthsOfFixtureDecorationsWithTextures(const TestState& state) {
    std::vector<int> widths;
    for (const char* id : {"topLeftTriangle", "overflowing"}) {
        widths.push_back(static_cast<int>(std::lround(rectOfFixtureNode(state, id).GetWidth() * state.framebufferScale)));
    }
    std::ranges::sort(widths);
    return widths;
}

[[nodiscard]] bool areUserTexturesThoseOfFixtureDecorations(const TestState& state) {
    std::vector<int> widths;
    for (const ImTextureData* texture : ImGui::GetCurrentContext()->UserTextures) {
        widths.push_back(texture->Width);
    }
    std::ranges::sort(widths);
    return widths == widthsOfFixtureDecorationsWithTextures(state);
}

/// the hidden test window renders only captured frames, and only a rendered frame lets the backend destroy a released texture
template<typename Condition>
void renderFramesUntil(ImGuiTestContext* ctx, std::string_view what, Condition&& condition, std::source_location location = std::source_location::current()) {
    test::waitUntil(
        ctx, what,
        [ctx, &condition] {
            std::ignore = test::ImGuiTestApp::capturePixels(*ctx, ImRect{ImVec2{}, ImVec2{1.f, 1.f}});
            return condition();
        },
        location);
}

struct TestApp : test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "svg_layout_decorations", "decorations of a layout are drawn from textures of their shapes");
        t->GuiFunc   = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(ImVec2{});
            ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
            imw::Window                   window("Test Window", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
            const layout::NodeRegionRects placed   = placeFixtureLayout(*gState);
            ImGui::GetIO().DisplayFramebufferScale = ImVec2{gState->framebufferScale, gState->framebufferScale};
            for (std::size_t node = 0UZ; gState->drawDecorations && node < gState->layout.nodes.size(); ++node) {
                if (const std::optional<ImVec4> color = LookAndFeel::instance().colorOfPaletteKey(gState->layout.nodes[node].fillColor)) {
                    layout::drawLayoutDecorationOfNode(*ImGui::GetWindowDrawList(), gState->layout, placed, node, *color);
                }
            }
        };
        t->TestFunc = [](ImGuiTestContext* ctx) {
            TestState& state = *gState;

            "a decoration is drawn over its rect in the color of its palette key, its shapes stretched onto the rect"_test = [&] {
                const ImRect         captured = state.root;
                const CapturedPixels pixels   = test::ImGuiTestApp::captureSettledPixels(*ctx, captured);
                const auto           colorAt  = [&pixels, &captured](ImVec2 position) { return capturedColorAtPosition(pixels, captured, position); };

                const CapturedPixels::Rgb background = colorAt(rectOfFixtureNode(state, "contents").GetCenter());
                const CapturedPixels::Rgb filled     = blendColorOverBackground(colorOfFixturePaletteKey("status.success"), background);
                expect(isSameColor(colorAt(rectOfFixtureNode(state, "filled").GetCenter()), filled)) << std::format("the filled decoration is {}", formatColor(filled));

                const ImRect              triangle = rectOfFixtureNode(state, "topLeftTriangle");
                const CapturedPixels::Rgb tab      = blendColorOverBackground(colorOfFixturePaletteKey("imgui.TabSelected"), background);
                expect(isSameColor(colorAt(ImLerp(triangle.Min, triangle.Max, .15f)), tab)) << "the triangle covers the top left of its rect";
                expect(isSameColor(colorAt(ImLerp(triangle.Min, triangle.Max, .85f)), background)) << "the triangle leaves the bottom right of its rect";

                expect(isSameColor(colorAt(rectOfFixtureNode(state, "unknownColor").GetCenter()), background)) << "a decoration whose palette key has no color is not drawn";

                const ImRect halfHeight = rectOfFixtureNode(state, "halfHeight");
                expect(isSameColor(colorAt(halfHeight.GetCenter()), filled)) << "a decoration overflowing its container is drawn inside the container";
                expect(isSameColor(colorAt(ImVec2{halfHeight.GetCenter().x, halfHeight.Max.y + 1.f}), background)) << "and clipped at the end of the container";
            };

            "a size change rasterizes the decorations at the new size and releases the textures of the old one"_test = [&] {
                renderFramesUntil(ctx, "the decorations are drawn", [&state] { return areUserTexturesThoseOfFixtureDecorations(state); });
                state.root.Max.x    = state.root.Min.x + kWiderRootWidth;
                const ImRect filled = rectOfFixtureNode(state, "filled");
                renderFramesUntil(ctx, "only the textures of the new size are left", [&state] { return areUserTexturesThoseOfFixtureDecorations(state); });

                const CapturedPixels pixels  = test::ImGuiTestApp::captureSettledPixels(*ctx, state.root);
                const auto           colorAt = [&pixels, &state](ImVec2 position) { return capturedColorAtPosition(pixels, state.root, position); };
                expect(isSameColor(colorAt(ImVec2{filled.Max.x - 1.f, filled.GetCenter().y}), blendColorOverBackground(colorOfFixturePaletteKey("status.success"), colorAt(rectOfFixtureNode(state, "contents").GetCenter())))) << "the filled decoration reaches the end of its wider rect";
                state.root.Max.x = state.root.Min.x + kRootSize.x;
            };

            "a decoration is rasterized at the size of its rect in framebuffer pixels"_test = [&] {
                // ImGui_ImplSDL3_NewFrame() sets the scale of the window every frame, the GuiFunc overrides it before drawing
                state.framebufferScale = 2.f;
                renderFramesUntil(ctx, "the textures are twice as large as the rects", [&state] { return areUserTexturesThoseOfFixtureDecorations(state); });
                state.framebufferScale = 1.f;
                renderFramesUntil(ctx, "the textures are as large as the rects again", [&state] { return areUserTexturesThoseOfFixtureDecorations(state); });
            };

            "a decoration is rasterized only where it is visible"_test = [&] {
                renderFramesUntil(ctx, "the decorations are drawn", [&state] { return areUserTexturesThoseOfFixtureDecorations(state); });
                expect(gt(rectOfFixtureNode(state, "overflowing").GetHeight(), 1000.f)) << "the fixture overflows its container";
                const int visibleHeight = static_cast<int>(std::lround(state.root.GetHeight() * state.framebufferScale));
                for (const ImTextureData* texture : ImGui::GetCurrentContext()->UserTextures) {
                    expect(le(texture->Height, visibleHeight));
                }
            };

            "the textures of decorations that are no longer drawn are released"_test = [&] {
                state.drawDecorations = false;
                renderFramesUntil(ctx, "no texture is left", [] { return userTextureCount() == 0; });
                state.drawDecorations = true;
            };

            "a palette key is the path of a theme color below palette"_test = [] {
                const LookAndFeel& lookAndFeel = LookAndFeel::instance();
                expect(lookAndFeel.colorOfPaletteKey("window.toolbarLine").transform([&lookAndFeel](ImVec4 color) { return color == lookAndFeel.palette().window.toolbarLine; }).value_or(false)) << "a color of the palette";
                expect(lookAndFeel.colorOfPaletteKey("imgui.TabSelected").transform([](ImVec4 color) { return color == ImGui::GetStyleColorVec4(ImGuiCol_TabSelected); }).value_or(false)) << "a color of ImGui's style";
                expect(!lookAndFeel.colorOfPaletteKey("noSuchGroup.noSuchColor").has_value()) << "no color for an unknown key";
                expect(lookAndFeel.colorOfPaletteKey("highlights.1").transform([&lookAndFeel](ImVec4 color) { return color == lookAndFeel.palette().highlights[1]; }).value_or(false)) << "an entry of a list of colors";
                expect(!lookAndFeel.colorOfPaletteKey("highlights.4").has_value()) << "no color past the end of a list";
                expect(!lookAndFeel.colorOfPaletteKey("window").has_value()) << "no color for a group";
            };
        };
    }
};

} // namespace

int main(int argc, char* argv[]) {
    const auto fixture = cmrc::ui_test_assets::get_filesystem().open("examples/layouts/qa_decorations.svg");
    auto       layout  = layout::parseSvgLayout(std::string_view(fixture.begin(), fixture.size()));
    if (!layout) {
        std::println(stderr, "the fixture does not parse: {}", layout.error());
        return 1;
    }
    TestState state{.layout = std::move(*layout)};
    gState = std::addressof(state);

    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "svg_layout_decorations";
    TestApp    app(options);
    const bool result = app.runTests();
    gState            = nullptr;
    return result ? 0 : 1;
}
