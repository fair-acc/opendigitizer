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
        auto parsed = theme::parseTheme(yaml, LookAndFeel::themeSchema());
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

    "the bundled themes have both modes and are listed with Default first and LCARS last"_test = [] {
        const auto names = LookAndFeel::bundledThemeNames();
        expect(names == std::vector<std::string>{"Default", "Aurora", "Graphite", "Benchtop", "Neon Dusk", "LCARS"});
        for (const theme::ThemeEntry& entry : LookAndFeel::bundledThemeEntries()) {
            expect(entry.light != nullptr && entry.dark != nullptr) << entry.name;
        }
        const auto entries      = LookAndFeel::bundledThemeEntries();
        const auto defaultEntry = std::ranges::find(entries, "Default", &theme::ThemeEntry::name);
        expect(defaultEntry != entries.end() && defaultEntry->light != nullptr && defaultEntry->dark != nullptr);
        if (defaultEntry != entries.end() && defaultEntry->light != nullptr && defaultEntry->dark != nullptr) {
            expect(defaultEntry->light->mode == theme::Mode::Light && defaultEntry->dark->mode == theme::Mode::Dark);
        }
        const auto lcarsEntry = std::ranges::find(entries, "LCARS", &theme::ThemeEntry::name);
        expect(lcarsEntry != entries.end() && lcarsEntry->light != nullptr && lcarsEntry->dark != nullptr);
        for (const char* name : {"Default", "default", "DEFAULT"}) {
            expect(LookAndFeel::findBundledTheme(name, theme::Mode::Light) != nullptr) << name;
            expect(LookAndFeel::findBundledTheme(name, theme::Mode::Dark) != nullptr) << name;
        }
        expect(LookAndFeel::findBundledTheme("nothing", theme::Mode::Light) == nullptr);
    };

    "Default is derived from the ramps"_test = [&] {
        apply("Default", kLight);
        expect(look.spectrumColours().gray400 == 0xCACACAU);
        expect(rgb(look.palette().chart.gridLines) == 0xCACACAU);
        expect(rgb(look.palette().status.error) == look.spectrumColours().red500);
        expect(alpha(look.palette().flowgraph.boundingBoxExteriorSelection) == 0x22U);
        apply("Default", kDark);
        expect(look.spectrumColours().gray400 == 0x4D4D4DU);
        expect(rgb(look.palette().chart.gridLines) == 0x4D4D4DU);
    };

    "compute domain colours follow the ramps"_test = [&] {
        for (const auto mode : {kLight, kDark}) {
            apply("Default", mode);
            expect(rgb(look.palette().flowgraph.nodeBorder) == look.spectrumColours().gray900);
            expect(rgb(look.palette().flowgraph.hostLink) == look.spectrumColours().gray700);
            expect(rgb(look.palette().flowgraph.gpuError) == look.spectrumColours().red700);
        }
        apply("Default", kLight);
        expect(rgb(look.palette().flowgraph.gpu) == 0xF84000U);
        expect(rgb(look.palette().flowgraph.tpu) == 0x0097A7U);
        apply("Default", kDark);
        expect(rgb(look.palette().flowgraph.tpu) == 0x26C6DAU);
    };

    "geometry and the widget variant come from the theme"_test = [&] {
        apply("Default", kLight);
        expect(look.flowgraph.nodeBorderWidth == 1.f);
        expect(look.widget.variant == LookAndFeel::WidgetVariant::spectrum);
        expect(look.widget.keypadRounding == 4.f);

        UserThemes users;
        users.add("schema: 1\nname: Flat\nmode: light\nwidget:\n  variant: native\n  keypadRounding: 0\nflowgraph:\n  nodeBorderWidth: 3\n");
        users.install();
        apply("Flat", kLight);
        expect(look.flowgraph.nodeBorderWidth == 3.f);
        expect(look.widget.variant == LookAndFeel::WidgetVariant::native);
        expect(look.widget.keypadRounding == 0.f);
    };

    "the look of the title and of the tabs' labels comes from the theme"_test = [&] {
        UserThemes users;
        users.add(R"(schema: 1
name: Bands
mode: dark
titleStyle:
  typeface: condensed
  capitalsFillHeight: true
  uppercase: true
tabLabelStyle:
  typeface: condensed
  fontScale: 1.5
  align: {x: 1, y: 0.5}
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

    "the chart signal colours follow the theme and mode, a theme's list replacing Default's"_test = [&] {
        apply("Default", kLight);
        expect(eq(look.palette().chart.signals.size(), 9UZ));
        expect(eq(ImGui::ColorConvertFloat4ToU32(look.palette().chart.signals.front()), IM_COL32(0, 0, 200, 255)));
        apply("Default", kDark);
        expect(eq(look.palette().chart.signals.size(), 9UZ));
        UserThemes users;
        users.add("schema: 1\nname: Two Signals\nmode: dark\npalette:\n  chart:\n    signals: [\"#FF0000\", \"@blue.500\"]\n");
        users.install();
        apply("Two Signals", kDark);
        expect(eq(look.palette().chart.signals.size(), 2UZ));
        expect(eq(ImGui::ColorConvertFloat4ToU32(look.palette().chart.signals.front()), IM_COL32(255, 0, 0, 255)));
        expect(look.colorOfPaletteKey("chart.signals.1").has_value()) << "an entry of the list is a palette key";
        expect(!look.colorOfPaletteKey("chart.signals.2").has_value());
    };

    "LCARS lays the application out in its own layout, in both modes"_test = [&] {
        apply("LCARS", kLight);
        expect(look.themeMode == kLight);
        expect(look.layouts.file.contains("LCARS"));
        apply("Default", kDark);
        expect(!look.layouts.file.contains("LCARS"));
    };

    "the schema is the reflected look: a key per member, its kind from the member's type, its range from kThemeKeyRanges"_test = [] {
        const auto schema = LookAndFeel::themeSchema();
        const auto kindOf = [schema](std::string_view path) {
            const theme::KeyInfo* key = theme::findThemeKey(schema, path);
            expect(key != nullptr) << path;
            return key != nullptr ? std::optional(key->kind) : std::nullopt;
        };
        using enum theme::ValueKind;
        expect(kindOf("palette.highlights.3") == colour);
        expect(kindOf("palette.header.developerIcon") == colourOrText);
        expect(kindOf("chartStyle.plotBackground") == colour);
        expect(kindOf("chartStyle.gridAlpha") == number);
        expect(kindOf("flowgraph.graphPreviewMaxCount") == number);
        expect(kindOf("tabLabelStyle.align") == size2);
        expect(kindOf("widget.pillShapedFrames") == boolean);
        expect(kindOf("layouts.file") == file);
        expect(kindOf("ramps.green.700") == rampColour);
        expect(kindOf("palette.chart.signals") == colourList);
        expect(kindOf("style.imgui.disabledAlpha") == number);
        expect(kindOf("style.imgui.cellPadding") == size2);
        expect(kindOf("colors.imgui.WindowBg") == colour);
        expect(kindOf("colors.implot.Line") == colourOrAuto);
        expect(theme::findThemeKey(schema, "widget.variant")->choices == "native|spectrum");
        expect(theme::findThemeKey(schema, "flowgraph.graphPreviewStyle")->choices == "disabled|inline|bottomDock");
        expect(theme::findThemeKey(schema, "palette.highlights.4") == nullptr);
        expect(theme::findThemeKey(schema, "flowgraph.pinWidth") == nullptr) << "unreflected members are no keys";

        for (const theme::KeyRange& range : kThemeKeyRanges) {
            const theme::KeyInfo* key = theme::findThemeKey(schema, range.path);
            expect(key != nullptr) << range.path << " is a key of the schema";
            if (key != nullptr) {
                expect(key->kind == number || key->kind == size2) << range.path;
                expect(key->min == range.min && key->max == range.max) << range.path;
            }
        }
        const theme::KeyInfo* size = theme::findThemeKey(schema, "flowgraph.nodeRounding");
        expect(size != nullptr && size->min == 0.f && size->max == static_cast<float>(theme::kMaxThemeGeometry)) << "a key outside kThemeKeyRanges";
    };

    "an unknown theme falls back to Default"_test = [&] {
        apply("Default", kLight);
        const auto defaultNode = rgb(look.palette().flowgraph.nodeBackground);
        apply("No Such Theme", kLight);
        expect(rgb(look.palette().flowgraph.nodeBackground) == defaultNode);
        expect(look.widget.variant == LookAndFeel::WidgetVariant::spectrum);
    };

    "theme names match ignoring case, spaces and hyphens"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: My Theme\nmode: light\npalette:\n  window:\n    clear: \"#0A0B0C\"\n");
        users.install();
        for (const char* name : {"My Theme", "my theme", "MY-THEME", "mytheme"}) {
            apply("Default", kLight);
            apply(name, kLight);
            expect(rgb(look.palette().window.clear) == 0x0A0B0CU) << name;
        }
    };

    "a theme that sets only style keeps Default's colours"_test = [&] {
        apply("Default", kLight);
        const auto defaultNode = rgb(look.palette().flowgraph.nodeBackground);
        UserThemes users;
        users.add("schema: 1\nname: Round\nmode: light\nwidget:\n  variant: native\nflowgraph:\n  nodeRounding: 12\n");
        users.install();
        apply("Round", kLight);
        expect(rgb(look.palette().flowgraph.nodeBackground) == defaultNode);
        expect(look.flowgraph.nodeRounding == 12.f);
        expect(look.widget.variant == LookAndFeel::WidgetVariant::native);
    };

    "user themes are found through themeLookup and are validated"_test = [&] {
        UserThemes users;
        users.add(R"(schema: 1
name: Mine
mode: light
ramps:
  gray:
    400: "#123456"
palette:
  window:
    clear: "#ABCDEF"
  nothing:
    here: "#000000"
flowgraph:
  nodeRounding: -5
)");
        users.install();
        apply("mine", kLight);
        expect(rgb(look.palette().window.clear) == 0xABCDEFU);
        expect(rgb(look.palette().chart.gridLines) == 0x123456U) << "derived from the user's ramp";
        expect(look.flowgraph.nodeRounding == 0.f) << "clamped";
        expect(look.widget.variant == LookAndFeel::WidgetVariant::spectrum) << "the rest is Default";

        apply("mine", kDark);
        expect(look.themeMode == kLight) << "no dark variant: the theme's own light one is applied, and the mode follows";
        expect(rgb(look.palette().window.clear) == 0xABCDEFU);
    };

    "Default shows graph previews inline, LCARS and a theme that says so dock them; the session's choice is kept"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: Docked\nmode: dark\nflowgraph:\n  graphPreviewStyle: bottomDock\n");
        users.install();
        const GraphPreviewStyle& graphPreviewStyle = look.flowgraph.graphPreviewStyle;
        gAppState.graphPreviewStyle                = GraphPreviewStyle::Disabled;

        apply("Default", kDark);
        expect(graphPreviewStyle == GraphPreviewStyle::Inline);
        apply("Docked", kDark);
        expect(graphPreviewStyle == GraphPreviewStyle::BottomDock);
        apply("Default", kLight);
        expect(graphPreviewStyle == GraphPreviewStyle::Inline);
        apply("LCARS", kDark);
        expect(graphPreviewStyle == GraphPreviewStyle::BottomDock);
        apply("Default", kDark);
        expect(gAppState.graphPreviewStyle == GraphPreviewStyle::Disabled);
        gAppState.graphPreviewStyle.reset();
    };

    "a theme sets the maximum number of graph previews within its bounds; the session's choice is kept"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: Many Previews\nmode: dark\nflowgraph:\n  graphPreviewMaxCount: 7\n");
        users.add("schema: 1\nname: Too Many Previews\nmode: dark\nflowgraph:\n  graphPreviewMaxCount: 999\n");
        users.add("schema: 1\nname: No Previews\nmode: dark\nflowgraph:\n  graphPreviewMaxCount: -5\n");
        users.install();
        const std::size_t& graphPreviewMaxCount = look.flowgraph.graphPreviewMaxCount;
        gAppState.graphPreviewMaxCount          = 3UZ;

        apply("Default", kDark);
        expect(graphPreviewMaxCount == 3UZ);
        apply("Many Previews", kDark);
        expect(graphPreviewMaxCount == 7UZ);
        apply("Too Many Previews", kDark);
        expect(graphPreviewMaxCount == kMaxGraphPreviewCount);
        apply("No Previews", kDark);
        expect(graphPreviewMaxCount == 1UZ);
        expect(gAppState.graphPreviewMaxCount == 3UZ);

        gAppState.graphPreviewMaxCount.reset();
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
            expect(eq(look.palette().chart.signals.size(), 9UZ));
        }
    };

    "a user theme does not shadow a bundled one in the lookup order"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: Default\nmode: light\npalette:\n  window:\n    clear: \"#010203\"\n");
        users.install();
        apply("Default", kLight);
        expect(rgb(look.palette().window.clear) == 0x010203U) << "the lookup is asked first; the store renames such themes so it never answers for a bundled name";
    };

    "optional colours accept text and colours"_test = [&] {
        UserThemes users;
        users.add("schema: 1\nname: Buttons\nmode: light\npalette:\n  widget:\n    buttonContents: \"#FF0000\"\n  header:\n    developerIcon: text\n");
        users.install();
        apply("Buttons", kLight);
        expect(look.palette().widget.buttonContents.has_value() && rgb(*look.palette().widget.buttonContents) == 0xFF0000U);
        expect(!look.palette().header.developerIcon.has_value());
        apply("Default", kLight);
        expect(!look.palette().widget.buttonContents.has_value());
    };

    "chart values a theme sets are reset when it is replaced, a host's are not"_test = [&] {
        auto&      mutableLook = LookAndFeel::mutableInstance();
        UserThemes users;
        users.add("schema: 1\nname: Lines\nmode: light\nchartStyle:\n  lineWidth: 3\n  gridAlpha: 0.5\n  axisColour: \"#00FF00\"\n");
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
        expect(eq(ImPlot::GetStyle().PlotBorderSize, 0.f)) << "the plot area is not framed";

        apply("Default", kLight);
        expect(ImGui::GetStyle().WindowRounding == 4.f);
        expect(ImGui::GetStyle().FramePadding.x == 8.f && ImGui::GetStyle().FramePadding.y == 4.f);
        expect(rgb(ImGui::GetStyle().Colors[ImGuiCol_WindowBg]) == LookAndFeel::instance().spectrumColours().gray100);
        expect(rgb(ImPlot::GetStyle().Colors[ImPlotCol_FrameBg]) == LookAndFeel::instance().spectrumColours().gray100);
        expect(rgb(ImPlot::GetStyle().Colors[ImPlotCol_AxisGrid]) == LookAndFeel::instance().spectrumColours().gray400);

        UserThemes users;
        users.add("schema: 1\nname: Pills\nmode: dark\nwidget:\n  pillShapedFrames: true\n");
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
