#include "common/Theme.hpp"

#include <boost/ut.hpp>
#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <array>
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

// unset by design: the host keeps ImPlot's own look unless a theme says otherwise
constexpr std::array kOptionalKeys{"colors.chart.plotBackground", "colors.chart.axis", "colors.chart.grid", "style.chart.lineWidth", "style.chart.gridAlpha", "style.chart.axisAlpha"};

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
    }
    return false;
}

[[nodiscard]] bool setsKeyIn(const ParsedTheme& theme, std::string_view group) {
    return std::ranges::any_of(theme.values, [group](const auto& entry) { return entry.first.starts_with(std::string(group) + "."); });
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
        const std::set<std::string> expected{"Advanced.dark.yaml", "Advanced.light.yaml", "Classic.dark.yaml", "Classic.light.yaml", "EInk.light.yaml", "HighContrast.dark.yaml", "HighContrast.light.yaml", "SoftRounded.dark.yaml", "SoftRounded.light.yaml", "Solarized.dark.yaml", "Solarized.light.yaml"};
        expect(files == expected);
    };

    "every theme parses without warnings and has its expected modes"_test = [&] {
        for (const auto& theme : themes) {
            expect(theme.parsed.warnings.empty()) << theme.file << (theme.parsed.warnings.empty() ? "" : ": " + theme.parsed.warnings.front().path + ": " + theme.parsed.warnings.front().message);
            expect(!theme.parsed.name.empty()) << theme.file;
            expect(theme.file.find(std::string(modeName(theme.parsed.mode))) != std::string::npos) << theme.file;
            expect(find(themes, theme.parsed.name, Mode::light) != nullptr) << theme.file;
            expect((find(themes, theme.parsed.name, Mode::dark) != nullptr) == (theme.parsed.name != "E-Ink")) << theme.file;
        }
    };

    "Advanced is complete, since it is the fallback of every other theme"_test = [&] {
        for (const Mode mode : {Mode::light, Mode::dark}) {
            const ParsedTheme* advanced = find(themes, "Advanced", mode);
            expect(advanced != nullptr);
            if (advanced == nullptr) {
                continue;
            }
            const auto resolved = resolveTheme(*advanced, nullptr);
            expect(resolved.warnings.empty());
            for (const KeyInfo& key : themeKeys()) {
                if (std::ranges::find(kOptionalKeys, key.path) != kOptionalKeys.end()) {
                    continue;
                }
                expect(isResolved(resolved, key)) << modeName(mode) << ' ' << key.path;
            }
        }
    };

    "every theme resolves against Advanced without warnings"_test = [&] {
        for (const auto& theme : themes) {
            const ParsedTheme* advanced = find(themes, "Advanced", theme.parsed.mode);
            const auto         resolved = resolveTheme(theme.parsed, advanced);
            expect(resolved.warnings.empty()) << theme.file << (resolved.warnings.empty() ? "" : ": " + resolved.warnings.front().path + ": " + resolved.warnings.front().message);
        }
    };

    "E-Ink is light-only with monochrome colours and outlined controls"_test = [&] {
        const auto* eInk = find(themes, "E-Ink", Mode::light);
        expect(eInk != nullptr);
        expect(find(themes, "E-Ink", Mode::dark) == nullptr);
        if (eInk == nullptr) {
            return;
        }
        const auto resolved = resolveTheme(*eInk, find(themes, "Advanced", Mode::light));
        for (const auto& [path, colour] : resolved.colours) {
            if (colour.kind == ResolvedColour::Kind::value) {
                expect(colour.rgba.r == colour.rgba.g && colour.rgba.g == colour.rgba.b) << path;
            }
        }
        expect(resolved.colour("colors.imgui.WindowBg")->rgba == Rgba{255, 255, 255, 255});
        expect(resolved.colour("colors.imgui.Text")->rgba == Rgba{0, 0, 0, 255});
        expect(resolved.number("style.imgui.frameBorderSize") == 2.f);
        expect(resolved.number("style.imgui.frameRounding") == 0.f);
        expect(resolved.text("style.widget.variant") == "native");
        expect(resolved.text("signalPalette") == "e-ink");
    };

    "High Contrast sets a key in every group, so loading it touches the whole schema"_test = [&] {
        constexpr std::array kGroups{"ramps", "colors.imgui", "colors.implot", "colors.window", "colors.widget", "colors.header", "colors.status", "colors.notification", "colors.flowgraph", "colors.layoutMode", "colors.legend", "colors.keypad", "colors.chart", "style.imgui", "style.widget", "style.flowgraph", "style.chart", "style.dashboard", "style.dashboardPage"};
        for (const Mode mode : {Mode::light, Mode::dark}) {
            const ParsedTheme* highContrast = find(themes, "High Contrast", mode);
            expect(highContrast != nullptr);
            if (highContrast == nullptr) {
                continue;
            }
            for (const char* group : kGroups) {
                expect(setsKeyIn(*highContrast, group)) << modeName(mode) << ' ' << group;
            }
        }
    };

    "Solarized changes only ramps and Soft Rounded only style"_test = [&] {
        for (const Mode mode : {Mode::light, Mode::dark}) {
            const ParsedTheme* solarized = find(themes, "Solarized", mode);
            const ParsedTheme* soft      = find(themes, "Soft Rounded", mode);
            expect(solarized != nullptr && soft != nullptr);
            if (solarized == nullptr || soft == nullptr) {
                continue;
            }
            expect(std::ranges::all_of(solarized->values, [](const auto& entry) { return entry.first.starts_with("ramps.") || entry.first == "signalPalette"; }));
            expect(std::ranges::all_of(soft->values, [](const auto& entry) { return entry.first.starts_with("style."); }));
        }
    };

    "late-bound ramps recolour Solarized's derived colours"_test = [&] {
        const ParsedTheme* advanced  = find(themes, "Advanced", Mode::dark);
        const ParsedTheme* solarized = find(themes, "Solarized", Mode::dark);
        expect(advanced != nullptr && solarized != nullptr);
        if (advanced == nullptr || solarized == nullptr) {
            return;
        }
        const auto plain  = resolveTheme(*advanced, nullptr);
        const auto tinted = resolveTheme(*solarized, advanced);
        expect(plain.colour("colors.imgui.WindowBg").value().rgba != tinted.colour("colors.imgui.WindowBg").value().rgba);
        expect(tinted.colour("colors.imgui.WindowBg").value().rgba == tinted.colour("ramps.gray.100").value().rgba);
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
