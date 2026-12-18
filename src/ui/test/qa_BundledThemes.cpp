#include "common/Theme.hpp"

#include <boost/ut.hpp>
#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <set>
#include <string>

CMRC_DECLARE(ui_themes);

namespace {
using namespace gr::od::theme;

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
        auto       parsed = parseTheme(text);
        boost::ut::expect(parsed.has_value()) << entry.filename() << (parsed ? "" : ": " + parsed.error().message);
        if (parsed) {
            result.push_back({entry.filename(), std::move(*parsed)});
        }
    }
    return result;
}

[[nodiscard]] const ParsedTheme* find(const std::vector<BundledTheme>& themes, std::string_view name, Mode mode) {
    const auto it = std::ranges::find_if(themes, [&](const BundledTheme& theme) { return theme.parsed.name == name && theme.parsed.mode == mode; });
    return it == themes.end() ? nullptr : &it->parsed;
}

// unset by design: the host keeps ImPlot's own look and the graph preview settings the user chose unless a theme says otherwise
constexpr std::array kOptionalKeys{"colors.chart.plotBackground", "colors.chart.axis", "colors.chart.grid", "style.chart.lineWidth", "style.chart.gridAlpha", "style.chart.axisAlpha", "style.flowgraph.graphPreviewStyle", "style.flowgraph.graphPreviewMaxCount"};

[[nodiscard]] bool isResolved(const ResolvedTheme& theme, const KeyInfo& key) {
    switch (key.kind) {
    case ValueKind::colour:
    case ValueKind::colourOrText:
    case ValueKind::colourOrAuto:
    case ValueKind::rampColour: return theme.colour(key.path).has_value();
    case ValueKind::size:
    case ValueKind::alpha: return theme.number(key.path).has_value();
    case ValueKind::size2: return theme.vector(key.path).has_value();
    case ValueKind::choice:
    case ValueKind::text: return theme.text(key.path).has_value();
    case ValueKind::boolean: return theme.boolean(key.path).has_value();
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
        const std::set<std::string> expected{"Default.dark.yaml", "Default.light.yaml", "LCARS.dark.yaml"};
        expect(files == expected);
    };

    "the bundled themes parse without warnings, are named after their files, and Default exists in both modes"_test = [&] {
        for (const auto& theme : themes) {
            expect(theme.parsed.warnings.empty()) << theme.file << (theme.parsed.warnings.empty() ? "" : ": " + theme.parsed.warnings.front().path + ": " + theme.parsed.warnings.front().message);
            expect(theme.file == std::format("{}.{}.yaml", theme.parsed.name, modeName(theme.parsed.mode))) << theme.file;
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
            for (const KeyInfo& key : themeKeys()) {
                if (std::ranges::find(kOptionalKeys, key.path) != kOptionalKeys.end()) {
                    continue;
                }
                expect(isResolved(resolved, key)) << modeName(mode) << ' ' << key.path;
            }
        }
    };

    "a theme that sets only ramps recolours Default's derived colours"_test = [&] {
        const ParsedTheme* defaultTheme = find(themes, "Default", Mode::Dark);
        expect(defaultTheme != nullptr);
        if (defaultTheme == nullptr) {
            return;
        }
        const auto tint = parseTheme("schema: 1\nname: Tint\nmode: dark\nramps:\n  gray:\n    100: \"#102030\"\n");
        expect(tint.has_value()) << fatal;
        const auto plain  = resolveTheme(*defaultTheme, nullptr);
        const auto tinted = resolveTheme(*tint, defaultTheme);
        expect(plain.colour("colors.imgui.WindowBg").value().rgba != tinted.colour("colors.imgui.WindowBg").value().rgba);
        expect(tinted.colour("colors.imgui.WindowBg").value().rgba == Rgba{0x10, 0x20, 0x30, 0xFF}) << "WindowBg points at gray.100";
        expect(tinted.warnings.empty());
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
