#include "common/LookAndFeel.hpp"

#include <boost/ut.hpp>

#include <imgui.h>
#include <implot.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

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

void apply(std::string_view name, theme::Mode themeMode) {
    auto& lookAndFeel     = LookAndFeel::mutableInstance();
    lookAndFeel.themeName = std::string(name);
    lookAndFeel.themeMode = themeMode;
    lookAndFeel.applyTheme();
}

constexpr auto kLight = theme::Mode::Light;
constexpr auto kDark  = theme::Mode::Dark;
} // namespace

const boost::ut::suite<"LookAndFeelThemes"> lookAndFeelThemeTests = [] {
    using namespace boost::ut;
    const auto& look = LookAndFeel::instance();

    "Default is bundled for both modes, LCARS for the dark mode"_test = [] {
        const auto names = LookAndFeel::bundledThemeNames();
        expect(std::set<std::string>(names.begin(), names.end()) == std::set<std::string>{"Default", "LCARS"});
        const auto entries      = LookAndFeel::bundledThemeEntries();
        const auto defaultEntry = std::ranges::find(entries, "Default", &theme::ThemeEntry::name);
        expect(defaultEntry != entries.end() && defaultEntry->light != nullptr && defaultEntry->dark != nullptr);
        if (defaultEntry != entries.end() && defaultEntry->light != nullptr && defaultEntry->dark != nullptr) {
            expect(defaultEntry->light->mode == theme::Mode::Light && defaultEntry->dark->mode == theme::Mode::Dark);
        }
        const auto lcarsEntry = std::ranges::find(entries, "LCARS", &theme::ThemeEntry::name);
        expect(lcarsEntry != entries.end() && lcarsEntry->light == nullptr && lcarsEntry->dark != nullptr);
        for (const char* name : {"Default", "default", "DEFAULT"}) {
            expect(LookAndFeel::findBundledTheme(name, theme::Mode::Light) != nullptr) << name;
            expect(LookAndFeel::findBundledTheme(name, theme::Mode::Dark) != nullptr) << name;
        }
        expect(LookAndFeel::findBundledTheme("nothing", theme::Mode::Light) == nullptr);
    };

    "Default is derived from the ramps"_test = [&] {
        apply("Default", kLight);
        expect(look.spectrumColours().gray400 == 0xCACACAU);
        expect(rgb(look.palette().gridLines) == 0xCACACAU);
        expect(rgb(look.palette().errorColor) == look.spectrumColours().red500);
        expect(alpha(look.palette().flowgraphBoundingBoxExteriorSelection) == 0x22U);
        apply("Default", kDark);
        expect(look.spectrumColours().gray400 == 0x4D4D4DU);
        expect(rgb(look.palette().gridLines) == 0x4D4D4DU);
    };

    "compute domain colours follow the ramps"_test = [&] {
        for (const auto mode : {kLight, kDark}) {
            apply("Default", mode);
            expect(rgb(look.palette().flowgraphNodeBorder) == look.spectrumColours().gray900);
            expect(rgb(look.palette().flowgraphHostLink) == look.spectrumColours().gray700);
            expect(rgb(look.palette().flowgraphGpuError) == look.spectrumColours().red700);
        }
        apply("Default", kLight);
        expect(rgb(look.palette().flowgraphGpu) == 0xF84000U);
        expect(rgb(look.palette().flowgraphTpu) == 0x0097A7U);
        apply("Default", kDark);
        expect(rgb(look.palette().flowgraphTpu) == 0x26C6DAU);
    };

    "geometry and the widget variant come from the theme"_test = [&] {
        apply("Default", kLight);
        expect(look.flowgraph.nodeBorderWidth == 1.f);
        expect(look.widgetVariant == LookAndFeel::WidgetVariant::spectrum);
        expect(look.keypadRounding == 4.f);

        UserThemes users;
        users.add("schema: 1\nname: Flat\nmode: light\nstyle:\n  widget:\n    variant: native\n    keypadRounding: 0\n  flowgraph:\n    nodeBorderWidth: 3\n");
        users.install();
        apply("Flat", kLight);
        expect(look.flowgraph.nodeBorderWidth == 3.f);
        expect(look.widgetVariant == LookAndFeel::WidgetVariant::native);
        expect(look.keypadRounding == 0.f);
    };

    "the look of the title and of the tabs' labels comes from the theme"_test = [&] {
        UserThemes users;
        users.add(R"(schema: 1
name: Bands
mode: dark
style:
  header:
    titleTypeface: condensed
    titleCapitalsFillHeight: true
    uppercase: true
  tab:
    labelTypeface: condensed
    labelFontScale: 1.5
    labelAlign:
      x: 1
      y: 0.5
)");
        users.install();
        apply("Bands", kDark);
        expect(look.titleStyle.typeface == Typeface::Condensed && look.titleStyle.capitalsFillHeight && look.titleStyle.uppercase);
        expect(look.tabLabelStyle.typeface == Typeface::Condensed && look.tabLabelStyle.fontScale == 1.5f);
        expect(look.tabLabelStyle.align.x == 1.f && look.tabLabelStyle.align.y == .5f);
        apply("Default", kDark);
        expect(look.titleStyle.typeface == Typeface::Regular && !look.titleStyle.capitalsFillHeight && !look.titleStyle.uppercase) << "Default sets them back";
        expect(look.tabLabelStyle.typeface == Typeface::Regular && look.tabLabelStyle.fontScale == 1.f);
    };

    "the signal palette follows the theme and mode"_test = [&] {
        apply("Default", kLight);
        expect(look.signalPalette == "tuneviewer");
        apply("Default", kDark);
        expect(look.signalPalette == "matlab-dark");
    };

    "LCARS lays the application out in its own layout, in the dark mode only"_test = [&] {
        apply("LCARS", kLight);
        expect(look.themeMode == kDark) << "the theme has only the dark mode";
        expect(look.appLayoutUri.contains("LCARS"));
        apply("Default", kDark);
        expect(!look.appLayoutUri.contains("LCARS"));
    };

    "every key of the schema reaches the look"_test = [] {
        for (const theme::KeyInfo& key : theme::themeKeys()) {
            expect(LookAndFeel::isThemeKeyBound(key.path)) << key.path;
        }
        expect(!LookAndFeel::isThemeKeyBound("colors.nothing.here"));
    };

    "an unknown theme falls back to Default"_test = [&] {
        apply("Default", kLight);
        const auto defaultNode = rgb(look.palette().flowgraphNodeBg);
        apply("No Such Theme", kLight);
        expect(rgb(look.palette().flowgraphNodeBg) == defaultNode);
        expect(look.widgetVariant == LookAndFeel::WidgetVariant::spectrum);
    };

    "theme names match ignoring case, spaces and hyphens"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: My Theme\nmode: light\ncolors:\n  window:\n    clear: \"#0A0B0C\"\n");
        users.install();
        for (const char* name : {"My Theme", "my theme", "MY-THEME", "mytheme"}) {
            apply("Default", kLight);
            apply(name, kLight);
            expect(rgb(look.palette().clearColor) == 0x0A0B0CU) << name;
        }
    };

    "a theme that sets only style keeps Default's colours"_test = [&] {
        apply("Default", kLight);
        const auto defaultNode = rgb(look.palette().flowgraphNodeBg);
        UserThemes users;
        users.add("schema: 1\nname: Round\nmode: light\nstyle:\n  flowgraph:\n    nodeRounding: 12\n  widget:\n    variant: native\n");
        users.install();
        apply("Round", kLight);
        expect(rgb(look.palette().flowgraphNodeBg) == defaultNode);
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
        expect(look.widgetVariant == LookAndFeel::WidgetVariant::spectrum) << "the rest is Default";

        apply("mine", kDark);
        expect(look.themeMode == kLight) << "no dark variant: the theme's own light one is applied, and the mode follows";
        expect(rgb(look.palette().clearColor) == 0xABCDEFU);
    };

    "a theme sets the graph preview mode only where it gives one"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: Docked\nmode: dark\nstyle:\n  flowgraph:\n    graphPreviewStyle: bottomDock\n");
        users.install();
        GraphPreviewStyle& graphPreviewStyle = LookAndFeel::mutableInstance().flowgraph.graphPreviewStyle;

        graphPreviewStyle = GraphPreviewStyle::Inline;
        apply("Default", kDark);
        expect(graphPreviewStyle == GraphPreviewStyle::Inline) << "Default keeps the style chosen at runtime";
        apply("Docked", kDark);
        expect(graphPreviewStyle == GraphPreviewStyle::BottomDock);

        graphPreviewStyle = GraphPreviewStyle::Disabled;
        apply("Default", kDark);
    };

    "a theme sets the maximum number of graph previews only where it gives one"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: Many Previews\nmode: dark\nstyle:\n  flowgraph:\n    graphPreviewMaxCount: 7\n");
        users.install();
        std::size_t&      graphPreviewMaxCount = LookAndFeel::mutableInstance().flowgraph.graphPreviewMaxCount;
        const std::size_t initialMaxCount      = graphPreviewMaxCount;

        graphPreviewMaxCount = 5UZ;
        apply("Default", kDark);
        expect(graphPreviewMaxCount == 5UZ) << "Default keeps the maximum chosen at runtime";
        apply("Many Previews", kDark);
        expect(graphPreviewMaxCount == 7UZ);

        graphPreviewMaxCount = initialMaxCount;
        apply("Default", kDark);
    };

    "a theme that is not found keeps the requested mode"_test = [&] {
        apply("No Such Theme", kDark);
        expect(look.themeMode == kDark);
        expect(look.spectrumColours().gray400 == 0x4D4D4DU) << "Default dark";
    };

    "a single mode theme inherits defaults from its effective mode"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: Light Only\nmode: light\n");
        users.add("schema: 1\nname: Dark Only\nmode: dark\n");
        users.install();
        for (const auto& [name, requested, effective, expectedGray] : {std::tuple{"Light Only", kDark, kLight, 0xCACACAU}, std::tuple{"Dark Only", kLight, kDark, 0x4D4D4DU}}) {
            apply(name, requested);
            expect(look.themeMode == effective);
            expect(look.spectrumColours().gray400 == expectedGray);
            expect(look.signalPalette == (effective == kLight ? "tuneviewer" : "matlab-dark"));
        }
    };

    "a user theme does not shadow a bundled one in the lookup order"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: Default\nmode: light\ncolors:\n  window:\n    clear: \"#010203\"\n");
        users.install();
        apply("Default", kLight);
        expect(rgb(look.palette().clearColor) == 0x010203U) << "the lookup is asked first; the store renames such themes so it never answers for a bundled name";
    };

    "optional colours accept text and colours"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: Buttons\nmode: light\ncolors:\n  widget:\n    buttonText: \"#FF0000\"\n  header:\n    devIcon: text\n");
        users.install();
        apply("Buttons", kLight);
        expect(look.palette().buttonContents.has_value() && rgb(*look.palette().buttonContents) == 0xFF0000U);
        expect(!look.palette().headerIconButtonIcon.has_value());
        apply("Default", kLight);
        expect(!look.palette().buttonContents.has_value());
    };

    "chart values a theme sets are reset when it is replaced, a host's are not"_test = [&] {
        auto&      mutableLook = LookAndFeel::mutableInstance();
        UserThemes users;
        users.add("schema: 1\nname: Lines\nmode: light\nstyle:\n  chart:\n    lineWidth: 3\n    gridAlpha: 0.5\ncolors:\n  chart:\n    axis: \"#00FF00\"\n");
        users.install();
        apply("Default", kLight);
        mutableLook.chartStyle.axisAlpha = .3f; // a host's own setting
        apply("Lines", kLight);
        expect(look.chartStyle.lineWidth.has_value() && *look.chartStyle.lineWidth == 3.f);
        expect(look.chartStyle.gridAlpha.has_value() && *look.chartStyle.gridAlpha == .5f);
        expect(look.chartStyle.axisColour.has_value() && rgb(*look.chartStyle.axisColour) == 0x00FF00U);
        apply("Default", kLight);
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

        apply("Default", kDark);
        expect(ImGui::GetStyle().WindowRounding == 4.f);
        expect(rgb(ImGui::GetStyle().Colors[ImGuiCol_Text]) == LookAndFeel::instance().spectrumColours().gray800);
        expect(ImGui::GetStyle().Colors[ImGuiCol_WindowBg].w == 1.f) << "the window background is always opaque";
        expect(ImPlot::GetStyle().Colors[ImPlotCol_Line].w == -1.f) << "auto: follows ImGui";

        apply("Default", kLight);
        expect(ImGui::GetStyle().WindowRounding == 4.f);
        expect(ImGui::GetStyle().FramePadding.x == 8.f && ImGui::GetStyle().FramePadding.y == 4.f);
        expect(rgb(ImGui::GetStyle().Colors[ImGuiCol_WindowBg]) == LookAndFeel::instance().spectrumColours().gray100);
        expect(rgb(ImPlot::GetStyle().Colors[ImPlotCol_FrameBg]) == LookAndFeel::instance().spectrumColours().gray100);
        expect(rgb(ImPlot::GetStyle().Colors[ImPlotCol_AxisGrid]) == LookAndFeel::instance().spectrumColours().gray400);

        UserThemes users;
        users.add("schema: 1\nname: Pills\nmode: dark\nstyle:\n  widget:\n    pillShapedFrames: true\n");
        users.install();
        apply("Pills", kDark);
        const ImGuiStyle& style = ImGui::GetStyle();
        expect(eq(style.FrameRounding, .5f * (style.FontSizeBase + 2.f * style.FramePadding.y))) << "pill shaped frames: rounded by half their height";
        expect(eq(style.GrabRounding, style.FrameRounding));
        apply("Default", kDark);
        expect(eq(style.FrameRounding, 4.f));

        ImPlot::DestroyContext();
        ImGui::DestroyContext();
        LookAndFeel::mutableInstance().themeName = "Default";
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
