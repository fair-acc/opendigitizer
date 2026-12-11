#include "common/LookAndFeel.hpp"

#include <boost/ut.hpp>

#include <imgui.h>
#include <implot.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <string>

namespace {
using namespace gr::od;

[[nodiscard]] std::uint32_t rgb(const ImVec4& colour) {
    const auto channel = [](float value) { return static_cast<std::uint32_t>(std::lround(value * 255.f)); };
    return (channel(colour.x) << 16) | (channel(colour.y) << 8) | channel(colour.z);
}

[[nodiscard]] std::uint32_t alpha(const ImVec4& colour) { return static_cast<std::uint32_t>(std::lround(colour.w * 255.f)); }

/// the user themes of one test, found through LookAndFeel::themeLookup
struct UserThemes {
    std::vector<theme::ParsedTheme> themes;

    void add(std::string_view yaml) {
        auto parsed = theme::parseTheme(yaml);
        boost::ut::expect(parsed.has_value());
        if (parsed) {
            themes.push_back(std::move(*parsed));
        }
    }
    void install() {
        LookAndFeel::mutableInstance().themeLookup = [this](std::string_view name, theme::Mode mode) -> const theme::ParsedTheme* {
            for (const auto& candidate : themes) {
                if (candidate.mode == mode && theme::themeKey(candidate.name) == theme::themeKey(name)) {
                    return &candidate;
                }
            }
            return nullptr;
        };
    }
    ~UserThemes() { LookAndFeel::mutableInstance().themeLookup = nullptr; }
};

void apply(std::string_view name, LookAndFeel::Style style) {
    auto& lookAndFeel     = LookAndFeel::mutableInstance();
    lookAndFeel.themeName = std::string(name);
    lookAndFeel.style     = style;
    lookAndFeel.applyTheme();
}

constexpr auto kLight = LookAndFeel::Style::Light;
constexpr auto kDark  = LookAndFeel::Style::Dark;
} // namespace

const boost::ut::suite<"LookAndFeelThemes"> lookAndFeelThemeTests = [] {
    using namespace boost::ut;
    const auto& look = LookAndFeel::instance();

    "the bundled themes are known"_test = [] {
        const auto names = LookAndFeel::bundledThemeNames();
        for (const char* expected : {"Classic", "Advanced", "High Contrast", "Solarized", "Soft Rounded", "E-Ink"}) {
            expect(std::ranges::find(names, std::string(expected)) != names.end()) << expected;
        }
        expect(LookAndFeel::findBundledTheme("high-contrast", theme::Mode::dark) != nullptr);
        expect(LookAndFeel::findBundledTheme("HIGHCONTRAST", theme::Mode::light) != nullptr);
        expect(LookAndFeel::findBundledTheme("nothing", theme::Mode::light) == nullptr);
        expect(LookAndFeel::findBundledTheme("eink", theme::Mode::light) != nullptr);
        expect(LookAndFeel::findBundledTheme("E-Ink", theme::Mode::dark) == nullptr);
    };

    "Classic keeps its hard-coded colours"_test = [&] {
        apply("Classic", kLight);
        expect(rgb(look.palette().flowgraphNodeBg) == 0xEFEAFFU);
        expect(rgb(look.palette().errorColor) == 0xFF0000U);
        expect(rgb(look.palette().keypadButtonColor) == 0x0B59BFU);
        expect(!look.palette().buttonContents.has_value()) << "`text` leaves the optional colour unset";
        apply("Classic", kDark);
        expect(rgb(look.palette().flowgraphNodeBg) == 0x333333U);
        expect(rgb(look.palette().mainWindowButtonIcon.value()) == 0xCCCCCCU);
    };

    "Advanced is derived from the ramps"_test = [&] {
        apply("Advanced", kLight);
        expect(look.spectrumColours().gray400 == 0xCACACAU);
        expect(rgb(look.palette().gridLines) == 0xCACACAU);
        expect(rgb(look.palette().errorColor) == look.spectrumColours().red500);
        expect(alpha(look.palette().flowgraphBoundingBoxExteriorSelection) == 0x22U);
        apply("Advanced", kDark);
        expect(look.spectrumColours().gray400 == 0x4D4D4DU);
        expect(rgb(look.palette().gridLines) == 0x4D4D4DU);
    };

    "compute domain colours keep the upstream light and dark defaults"_test = [&] {
        apply("Classic", kLight);
        expect(rgb(look.palette().flowgraphNodeBorder) == 0x000000U);
        expect(rgb(look.palette().flowgraphGpu) == 0xF84000U);
        expect(rgb(look.palette().flowgraphTpu) == 0x0097A7U);
        expect(rgb(look.palette().flowgraphHostLink) == 0x707070U);
        expect(rgb(look.palette().flowgraphGpuError) == 0xD9534FU);
        apply("Classic", kDark);
        expect(rgb(look.palette().flowgraphTpu) == 0x26C6DAU);
        expect(rgb(look.palette().flowgraphHostLink) == 0xA0A0A0U);
        for (const auto mode : {kLight, kDark}) {
            apply("Advanced", mode);
            expect(rgb(look.palette().flowgraphNodeBorder) == look.spectrumColours().gray900);
            expect(rgb(look.palette().flowgraphHostLink) == look.spectrumColours().gray700);
            expect(rgb(look.palette().flowgraphGpuError) == look.spectrumColours().red700);
        }
    };

    "geometry and the widget variant come from the theme"_test = [&] {
        apply("Classic", kLight);
        expect(look.flowgraph.nodeBorderWidth == 1.5f);
        expect(look.widgetVariant == LookAndFeel::WidgetVariant::native);
        expect(look.keypadRounding == 6.f);
        apply("Advanced", kLight);
        expect(look.flowgraph.nodeBorderWidth == 1.f);
        expect(look.widgetVariant == LookAndFeel::WidgetVariant::spectrum);
        expect(look.keypadRounding == 4.f);
        apply("High Contrast", kDark);
        expect(look.flowgraph.nodeBorderWidth == 3.f);
        expect(look.flowgraph.nodeRounding == 0.f);
        expect(look.widgetVariant == LookAndFeel::WidgetVariant::native);
    };

    "the signal palette follows the theme and mode"_test = [&] {
        apply("Advanced", kLight);
        expect(look.signalPalette == "tuneviewer");
        apply("Advanced", kDark);
        expect(look.signalPalette == "matlab-dark");
    };

    "every applied theme is counted"_test = [&] {
        const auto before = look.themeGeneration;
        apply("Classic", kLight);
        apply("Solarized", kLight);
        expect(look.themeGeneration == before + 2U);
    };

    "an unknown theme falls back to Advanced"_test = [&] {
        apply("Advanced", kLight);
        const auto advanced = rgb(look.palette().flowgraphNodeBg);
        apply("No Such Theme", kLight);
        expect(rgb(look.palette().flowgraphNodeBg) == advanced);
        expect(look.widgetVariant == LookAndFeel::WidgetVariant::spectrum);
    };

    "theme names match ignoring case, spaces and hyphens"_test = [&] {
        apply("high contrast", kLight);
        const auto spaced = rgb(look.palette().flowgraphNodeBorder);
        apply("HIGH-CONTRAST", kLight);
        expect(rgb(look.palette().flowgraphNodeBorder) == spaced);
        apply("Advanced", kLight);
        expect(rgb(look.palette().flowgraphNodeBorder) != spaced);
    };

    "a theme that sets only ramps recolours what is derived from them"_test = [&] {
        apply("Advanced", kLight);
        const auto advancedGrid = rgb(look.palette().gridLines);
        apply("Solarized", kLight);
        expect(rgb(look.palette().gridLines) != advancedGrid);
        expect(rgb(look.palette().gridLines) == look.spectrumColours().gray400);
        expect(look.spectrumColours().gray400 == 0x93A1A1U);
        expect(look.themeWarnings.empty());
    };

    "a theme that sets only style keeps Advanced's colours"_test = [&] {
        apply("Advanced", kLight);
        const auto advancedNode = rgb(look.palette().flowgraphNodeBg);
        apply("Soft Rounded", kLight);
        expect(rgb(look.palette().flowgraphNodeBg) == advancedNode);
        expect(look.flowgraph.nodeRounding == 12.f);
        expect(look.widgetVariant == LookAndFeel::WidgetVariant::native);
    };

    "user themes are found through themeLookup and are validated"_test = [&] {
        UserThemes users;
        users.add(R"(schema: 1
name: Mine
mode: light
ramps:
  gray:
    400: "#123456"
colors:
  window:
    clear: "#ABCDEF"
  nothing:
    here: "#000000"
style:
  flowgraph:
    nodeRounding: -5
)");
        users.install();
        apply("mine", kLight);
        expect(rgb(look.palette().clearColor) == 0xABCDEFU);
        expect(rgb(look.palette().gridLines) == 0x123456U) << "derived from the user's ramp";
        expect(look.flowgraph.nodeRounding == 0.f) << "clamped";
        expect(look.themeWarnings.size() >= 2UZ) << "the unknown group and the clamp";
        expect(look.widgetVariant == LookAndFeel::WidgetVariant::spectrum) << "the rest is Advanced";

        apply("mine", kDark);
        expect(rgb(look.palette().clearColor) != 0xABCDEFU) << "no dark variant: Advanced dark";
        expect(look.themeWarnings.empty());
    };

    "a user theme does not shadow a bundled one in the lookup order"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: Classic\nmode: light\ncolors:\n  window:\n    clear: \"#010203\"\n");
        users.install();
        apply("Classic", kLight);
        expect(rgb(look.palette().clearColor) == 0x010203U) << "the lookup is asked first; the store renames such themes so it never answers for a bundled name";
    };

    "optional colours accept text and colours"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: Buttons\nmode: light\ncolors:\n  widget:\n    buttonText: \"#FF0000\"\n  header:\n    devIcon: text\n");
        users.install();
        apply("Buttons", kLight);
        expect(look.palette().buttonContents.has_value() && rgb(*look.palette().buttonContents) == 0xFF0000U);
        expect(!look.palette().devMenuIcon.has_value());
        apply("Advanced", kLight);
        expect(!look.palette().buttonContents.has_value());
    };

    "chart values a theme sets are reset when it is replaced, a host's are not"_test = [&] {
        auto&      mutableLook = LookAndFeel::mutableInstance();
        UserThemes users;
        users.add("schema: 1\nname: Lines\nmode: light\nstyle:\n  chart:\n    lineWidth: 3\n    gridAlpha: 0.5\ncolors:\n  chart:\n    axis: \"#00FF00\"\n");
        users.install();
        apply("Advanced", kLight);
        mutableLook.chartStyle.axisAlpha = .3f; // a host's own setting
        apply("Lines", kLight);
        expect(look.chartStyle.lineWidth.has_value() && *look.chartStyle.lineWidth == 3.f);
        expect(look.chartStyle.gridAlpha.has_value() && *look.chartStyle.gridAlpha == .5f);
        expect(look.chartStyle.axisColour.has_value() && rgb(*look.chartStyle.axisColour) == 0x00FF00U);
        apply("Advanced", kLight);
        expect(!look.chartStyle.lineWidth.has_value());
        expect(!look.chartStyle.gridAlpha.has_value());
        expect(!look.chartStyle.axisColour.has_value());
        expect(look.chartStyle.axisAlpha.has_value() && *look.chartStyle.axisAlpha == .3f) << "not the theme's to reset";
        mutableLook.chartStyle.axisAlpha.reset();
    };
};

const boost::ut::suite<"LookAndFeelImGui"> lookAndFeelImGuiTests = [] {
    using namespace boost::ut;

    "the theme reaches ImGui's and ImPlot's styles"_test = [] {
        ImGui::CreateContext();
        ImPlot::CreateContext();

        apply("Classic", kDark);
        expect(ImGui::GetStyle().WindowRounding == 0.f);
        expect(ImGui::GetStyle().FramePadding.x == 4.f && ImGui::GetStyle().FramePadding.y == 3.f);
        const ImVec4 classicText = ImGui::GetStyle().Colors[ImGuiCol_Text];
        expect(rgb(classicText) == 0xFFFFFFU);
        expect(ImGui::GetStyle().Colors[ImGuiCol_WindowBg].w == 1.f) << "the window background is always opaque";
        expect(ImPlot::GetStyle().Colors[ImPlotCol_Line].w == -1.f) << "auto: follows ImGui";

        apply("Advanced", kLight);
        expect(ImGui::GetStyle().WindowRounding == 4.f);
        expect(ImGui::GetStyle().FramePadding.x == 8.f && ImGui::GetStyle().FramePadding.y == 4.f);
        expect(rgb(ImGui::GetStyle().Colors[ImGuiCol_WindowBg]) == LookAndFeel::instance().spectrumColours().gray100);
        expect(rgb(ImPlot::GetStyle().Colors[ImPlotCol_FrameBg]) == LookAndFeel::instance().spectrumColours().gray100);
        expect(rgb(ImPlot::GetStyle().Colors[ImPlotCol_AxisGrid]) == LookAndFeel::instance().spectrumColours().gray400);

        ImPlot::DestroyContext();
        ImGui::DestroyContext();
        LookAndFeel::mutableInstance().themeName = "Classic";
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
