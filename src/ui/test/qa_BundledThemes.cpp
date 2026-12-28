#include "common/LookAndFeel.hpp"
#include "common/Theme.hpp"

#include <boost/ut.hpp>
#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <ranges>
#include <set>
#include <string>

CMRC_DECLARE(ui_themes);

namespace {
using namespace gr::od::theme;

const std::span<const KeyInfo> kSchema = gr::od::LookAndFeel::themeSchema();

constexpr std::string_view kThemeDirectory = "assets/themes";

struct BundledTheme {
    std::string file;
    ParsedTheme parsed;
};

[[nodiscard]] std::vector<BundledTheme> loadBundledThemes() {
    std::vector<BundledTheme> result;
    const auto                filesystem = cmrc::ui_themes::get_filesystem();
    for (const auto& entry : filesystem.iterate_directory(std::string(kThemeDirectory))) {
        if (!entry.is_file()) {
            continue;
        }
        const auto file   = filesystem.open(std::string(kThemeDirectory) + "/" + entry.filename());
        const auto text   = std::string(file.begin(), file.end());
        auto       parsed = parseTheme(text, kSchema);
        boost::ut::expect(parsed.has_value()) << entry.filename() << (parsed ? "" : ": " + parsed.error().message);
        if (parsed) {
            result.push_back({entry.filename(), std::move(*parsed)});
        }
    }
    return result;
}

[[nodiscard]] double contrastRatio(Rgba first, Rgba second) {
    const auto luminance = [](Rgba colour) {
        const auto linear = [](std::uint8_t channel) {
            const double value = channel / 255.0;
            return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(colour.r) + 0.7152 * linear(colour.g) + 0.0722 * linear(colour.b);
    };
    const auto [darker, lighter] = std::minmax({luminance(first), luminance(second)});
    return (lighter + 0.05) / (darker + 0.05);
}

[[nodiscard]] const ParsedTheme* find(const std::vector<BundledTheme>& themes, std::string_view name, Mode mode) {
    const auto it = std::ranges::find_if(themes, [&](const BundledTheme& theme) { return theme.parsed.name == name && theme.parsed.mode == mode; });
    return it == themes.end() ? nullptr : &it->parsed;
}

// unset by design: the host keeps ImPlot's own look unless a theme says otherwise
constexpr std::array kOptionalKeys{"chartStyle.plotBackground", "chartStyle.axisColour", "chartStyle.gridColour", "chartStyle.lineWidth", "chartStyle.gridAlpha", "chartStyle.axisAlpha"};

[[nodiscard]] bool isResolved(const ResolvedTheme& theme, const KeyInfo& key) {
    switch (key.kind) {
    case ValueKind::colour:
    case ValueKind::colourOrText:
    case ValueKind::colourOrAuto:
    case ValueKind::rampColour: return theme.colour(key.path).has_value();
    case ValueKind::number: return theme.number(key.path).has_value();
    case ValueKind::size2: return theme.vector(key.path).has_value();
    case ValueKind::choice:
    case ValueKind::text:
    case ValueKind::file: return theme.text(key.path).has_value();
    case ValueKind::boolean: return theme.boolean(key.path).has_value();
    case ValueKind::colourList: return theme.colour(key.path + ".0").has_value();
    }
    return false;
}
} // namespace

const boost::ut::suite<"BundledThemes"> bundledThemesTests = [] {
    using namespace boost::ut;

    const auto themes = loadBundledThemes();

    "the expected files are bundled"_test = [&] {
        std::set<std::string> files;
        for (const auto& theme : themes) {
            files.insert(theme.file);
        }
        const std::set<std::string> expected{"Aurora.dark.yaml", "Aurora.light.yaml", "Benchtop.dark.yaml", "Benchtop.light.yaml", "Default.dark.yaml", "Default.light.yaml", "Graphite.dark.yaml", "Graphite.light.yaml", "LCARS.dark.yaml", "LCARS.light.yaml", "NeonDusk.dark.yaml", "NeonDusk.light.yaml"};
        expect(files == expected);
    };

    "the bundled themes parse without warnings, are named after their files (without spaces), and Default exists in both modes"_test = [&] {
        for (const auto& theme : themes) {
            expect(theme.parsed.warnings.empty()) << theme.file << (theme.parsed.warnings.empty() ? "" : ": " + theme.parsed.warnings.front().path + ": " + theme.parsed.warnings.front().message);
            expect(theme.file == std::format("{}.{}.yaml", theme.parsed.name | std::views::filter([](char c) { return c != ' '; }) | std::ranges::to<std::string>(), modeName(theme.parsed.mode))) << theme.file;
        }
        expect(find(themes, "Default", Mode::Light) != nullptr);
        expect(find(themes, "Default", Mode::Dark) != nullptr);
    };

    "Default is complete, since it is the fallback of every other theme"_test = [&] {
        for (const Mode mode : {Mode::Light, Mode::Dark}) {
            const ParsedTheme* defaultTheme = find(themes, "Default", mode);
            expect(defaultTheme != nullptr);
            if (defaultTheme == nullptr) {
                continue;
            }
            const auto resolved = resolveTheme(*defaultTheme, nullptr);
            expect(resolved.warnings.empty());
            for (const KeyInfo& key : kSchema) {
                if (std::ranges::find(kOptionalKeys, key.path) != kOptionalKeys.end()) {
                    continue;
                }
                expect(isResolved(resolved, key)) << modeName(mode) << ' ' << key.path;
            }
        }
    };

    "a bundled theme sets only what differs from Default of its mode"_test = [&] {
        for (const BundledTheme& theme : themes) {
            const ParsedTheme* defaultTheme = find(themes, "Default", theme.parsed.mode);
            if (theme.parsed.name == "Default" || defaultTheme == nullptr) {
                continue;
            }
            for (const auto& [path, value] : theme.parsed.values) {
                const auto inDefault = defaultTheme->values.find(path);
                expect(inDefault == defaultTheme->values.end() || inDefault->second != value) << theme.file << " repeats Default's " << path;
            }
        }
    };

    "an accent mixed half with the ink, as Markdown sets it, reads on every theme's window and popups by WCAG's 4.5:1 for text"_test = [&] {
        const auto over = [](Rgba colour, Rgba background) {
            const auto channel = [alpha = colour.a / 255.0](std::uint8_t above, std::uint8_t below) { return static_cast<std::uint8_t>(std::lround(alpha * above + (1.0 - alpha) * below)); };
            return Rgba{channel(colour.r, background.r), channel(colour.g, background.g), channel(colour.b, background.b), 255U};
        };
        for (const BundledTheme& theme : themes) {
            const auto resolved = resolveTheme(theme.parsed, find(themes, "Default", theme.parsed.mode));
            const auto ink      = resolved.colour("colors.imgui.Text").value().rgba;
            const auto window   = over(resolved.colour("colors.imgui.WindowBg").value().rgba, resolved.colour("palette.window.clear").value().rgba);
            const auto popup    = over(resolved.colour("colors.imgui.PopupBg").value().rgba, window);
            for (std::size_t index = 0UZ; index < 4UZ; ++index) {
                Rgba accent = resolved.colour(std::format("palette.highlights.{}", index)).value().rgba;
                accent.a    = 128U;
                accent      = over(accent, ink);
                expect(ge(contrastRatio(accent, window), 4.5) and ge(contrastRatio(accent, popup), 4.5)) << theme.file << index;
            }
        }
    };

    "Default's dark signal colours stand out from its window background by WCAG's 3:1 for graphics"_test = [&] {
        const ParsedTheme* defaultTheme = find(themes, "Default", Mode::Dark);
        expect(defaultTheme != nullptr);
        if (defaultTheme == nullptr) {
            return;
        }
        const auto resolved   = resolveTheme(*defaultTheme, nullptr);
        const auto background = resolved.colour("colors.imgui.WindowBg");
        expect(background.has_value());
        for (std::size_t index = 0UZ; background; ++index) {
            const auto signal = resolved.colour(std::format("palette.chart.signals.{}", index));
            if (!signal) {
                expect(index > 0UZ);
                break;
            }
            expect(ge(contrastRatio(signal->rgba, background->rgba), 3.0)) << "signal" << index;
        }
    };

    "a theme written out keeps only what differs from its fallback"_test = [&] {
        const ParsedTheme* defaultTheme = find(themes, "Default", Mode::Dark);
        expect(defaultTheme != nullptr);
        if (defaultTheme == nullptr) {
            return;
        }
        const auto parsed = parseTheme("schema: 1\nname: Mine\nmode: dark\n# a comment\nramps:\n  gray:\n    900: \"#FFFFFF\"\n    800: \"#123456\"\n"
                                       "palette:\n  highlights: [\"@blue.500\", \"@blue.400\", \"@blue.600\", \"@blue.700\"]\n"
                                       "  chart:\n    signals: [\"#4EA8FF\", \"#FF7F50\"]\nwidget:\n  pillShapedFrames: false\n  developerMenuButtonAlpha: 0.25\n"
                                       "tabLabelStyle:\n  align: { x: 0.5, y: 0.5 }\n  fontScale: 1\nstyle:\n  imgui:\n    cellPadding: { x: 13, y: 7 }\nflowgraph:\n  nodeRounding: 9\n",
            kSchema);
        expect(parsed.has_value());
        if (!parsed) {
            return;
        }
        const auto written = parseTheme(differingYaml(*parsed, *defaultTheme), kSchema);
        expect(written.has_value());
        if (!written) {
            return;
        }
        expect(written->name == "Mine" && written->mode == Mode::Dark);
        expect(!written->values.contains("ramps.gray.900")) << "as Default's";
        expect(written->values.contains("ramps.gray.800"));
        expect(written->values.contains("palette.highlights.3")) << "a list with one change is kept whole";
        expect(written->values.contains("palette.chart.signals.1")) << "a shorter colour list replaces Default's";
        expect(!written->values.contains("widget.pillShapedFrames")) << "as Default's";
        expect(written->values.contains("widget.developerMenuButtonAlpha"));
        expect(!written->values.contains("tabLabelStyle.align")) << "as Default's";
        expect(!written->values.contains("tabLabelStyle.fontScale")) << "as Default's";
        expect(written->values.contains("style.imgui.cellPadding"));
        expect(written->values.contains("flowgraph.nodeRounding"));
        const std::string yaml = differingYaml(*parsed, *defaultTheme);
        expect(!yaml.contains("!!")) << "plain YAML to edit by hand:\n" << yaml;
        expect(written->warnings.empty());
    };

    "an editor sets and removes a theme's keys, by index in a list"_test = [] {
        const std::string yaml = "schema: 1\nname: Edited\nmode: dark\npalette:\n  highlights: [\"#111111\", \"#222222\"]\n";
        const auto        set  = withThemeValue(yaml, "palette.highlights.1", ThemeEdit{std::string("#333333")});
        expect(set.has_value());
        const auto listed  = set.and_then([](const std::string& text) { return withThemeValue(text, "palette.chart.signals", ThemeEdit{std::vector<std::string>{"#FF0000", "#00FF00"}}); });
        const auto widened = listed.and_then([](const std::string& text) { return withThemeValue(text, "style.imgui.cellPadding", ThemeEdit{std::array{4.f, 2.f}}); });
        expect(widened.has_value());
        if (!widened) {
            return;
        }
        const auto parsed = parseTheme(*widened, kSchema);
        expect(parsed.has_value() && parsed->warnings.empty());
        if (!parsed) {
            return;
        }
        expect(std::get<ColourSpec>(parsed->values.at("palette.highlights.0")).literal == Rgba{0x11, 0x11, 0x11, 0xFF}) << "the other items stay";
        expect(std::get<ColourSpec>(parsed->values.at("palette.highlights.1")).literal == Rgba{0x33, 0x33, 0x33, 0xFF});
        expect(parsed->values.contains("palette.chart.signals.1") && parsed->colourListPaths.contains("palette.chart.signals"));
        expect(parsed->values.contains("style.imgui.cellPadding"));
        expect(!widened->contains("!!"));
        const auto removed = withThemeValue(*widened, "style.imgui.cellPadding", ThemeEdit{});
        expect(removed.has_value() && !removed->contains("style")) << "a group left empty goes too";
    };

    "an edit keeps a !! inside a quoted value"_test = [] {
        for (const std::string_view name : {"Bang!!", "a: !!b", "!!c d", "- !!e"}) {
            const std::string yaml   = std::format("schema: 1\nname: \"{}\"\nmode: dark\npalette:\n  chart:\n    signals: [\"#4EA8FF\"]\n", name);
            const auto        edited = withThemeValue(yaml, "widget.pillShapedFrames", ThemeEdit{true});
            expect(edited.has_value()) << name;
            const auto parsed = edited.and_then([](const std::string& text) { return parseNamedTheme(text, kSchema); });
            expect(parsed.has_value()) << name << '\n' << edited.value_or("");
            if (parsed) {
                expect(parsed->name == name);
                expect(parsed->values.contains("palette.chart.signals.0") && parsed->values.contains("widget.pillShapedFrames")) << name;
            }
        }
    };

    "a theme that sets only ramps recolours Default's derived colours"_test = [&] {
        const ParsedTheme* defaultTheme = find(themes, "Default", Mode::Dark);
        expect(defaultTheme != nullptr);
        if (defaultTheme == nullptr) {
            return;
        }
        const auto tint = parseTheme("schema: 1\nname: Tint\nmode: dark\nramps:\n  gray:\n    100: \"#102030\"\n", kSchema);
        expect(tint.has_value()) << fatal;
        const auto plain  = resolveTheme(*defaultTheme, nullptr);
        const auto tinted = resolveTheme(*tint, defaultTheme);
        expect(plain.colour("colors.imgui.WindowBg").value().rgba != tinted.colour("colors.imgui.WindowBg").value().rgba);
        expect(tinted.colour("colors.imgui.WindowBg").value().rgba == Rgba{0x10, 0x20, 0x30, 0xFF}) << "WindowBg points at gray.100";
        expect(tinted.warnings.empty());
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
