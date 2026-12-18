#include "common/LookAndFeel.hpp"
#include "common/Theme.hpp"

#include <boost/ut.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <string>

namespace {
using namespace gr::od::theme;

const std::span<const KeyInfo> kSchema = gr::od::LookAndFeel::themeSchema();

[[nodiscard]] ParsedTheme parseOrFail(std::string_view yaml) {
    auto parsed = parseTheme(yaml, kSchema);
    boost::ut::expect(parsed.has_value()) << (parsed ? "" : parsed.error().message);
    return parsed ? std::move(*parsed) : ParsedTheme{};
}

[[nodiscard]] bool hasWarning(const ParsedTheme& theme, std::string_view path) {
    return std::ranges::any_of(theme.warnings, [path](const ThemeWarning& warning) { return warning.path == path; });
}

constexpr std::string_view kHeader = "schema: 1\nname: Test\nmode: dark\n";

[[nodiscard]] std::string withHeader(std::string_view body) { return std::string(kHeader) + std::string(body); }
} // namespace

const boost::ut::suite<"ThemeKeys"> themeKeysTests = [] {
    using namespace boost::ut;

    "the key table is sorted and unique"_test = [] {
        expect(!kSchema.empty());
        expect(std::ranges::adjacent_find(kSchema, [](const KeyInfo& a, const KeyInfo& b) { return !(a.path < b.path); }) == kSchema.end());
    };

    "keys and groups are told apart"_test = [] {
        expect(findThemeKey(kSchema, "palette.window.clear") != nullptr);
        expect(findThemeKey(kSchema, "palette.window") == nullptr);
        expect(isThemeKeyGroup(kSchema, "palette.window"));
        expect(isThemeKeyGroup(kSchema, "palette"));
        expect(!isThemeKeyGroup(kSchema, "palette.window.clear"));
        expect(!isThemeKeyGroup(kSchema, "palette.windo"));
    };
};

const boost::ut::suite<"ThemeColour"> themeColourTests = [] {
    using namespace boost::ut;

    "hex colours"_test = [] {
        const auto opaque = parseColour("#FF8000", ValueKind::colour);
        expect(opaque.has_value() && opaque->literal == Rgba{0xFF, 0x80, 0x00, 0xFF});
        const auto translucent = parseColour("#FF800033", ValueKind::colour);
        expect(translucent.has_value() && translucent->literal == Rgba{0xFF, 0x80, 0x00, 0x33});
    };

    "malformed hex colours are rejected"_test = [] {
        for (const char* text : {"#", "#12", "#GG0000", "#FF80000", "FF8000", ""}) {
            expect(!parseColour(text, ValueKind::colour).has_value()) << text;
        }
    };

    "ramp references with and without alpha"_test = [] {
        const auto plain = parseColour("@blue.500", ValueKind::colour);
        expect(plain.has_value() && plain->kind == ColourSpec::Kind::reference && plain->ramp == "blue" && plain->step == "500" && !plain->alpha.has_value());
        const auto hexAlpha = parseColour("@blue.400/#55", ValueKind::colour);
        expect(hexAlpha.has_value() && hexAlpha->alpha == std::uint8_t{0x55});
        const auto percentAlpha = parseColour("@gray.50/40%", ValueKind::colour);
        expect(percentAlpha.has_value() && percentAlpha->alpha == std::uint8_t{102});
    };

    "malformed references are rejected"_test = [] {
        for (const char* text : {"@blue", "@.500", "@blue.", "@blue.x", "@blue.500/", "@blue.500/40", "@blue.500/101%", "@blue.500/#5", "@blue.500/#GG"}) {
            expect(!parseColour(text, ValueKind::colour).has_value()) << text;
        }
    };

    "text and auto only where allowed"_test = [] {
        expect(parseColour("text", ValueKind::colourOrText).has_value());
        expect(!parseColour("text", ValueKind::colour).has_value());
        expect(parseColour("auto", ValueKind::colourOrAuto).has_value());
        expect(!parseColour("auto", ValueKind::colourOrText).has_value());
    };

    "ramps hold literals only"_test = [] {
        expect(parseColour("#102030", ValueKind::rampColour).has_value());
        expect(!parseColour("@blue.500", ValueKind::rampColour).has_value());
    };
};

const boost::ut::suite<"ThemeParse"> themeParseTests = [] {
    using namespace boost::ut;

    "a document without schema or mode is rejected"_test = [] {
        expect(!parseTheme("name: x\nmode: dark\n", kSchema).has_value());
        expect(!parseTheme("schema: 2\nname: x\nmode: dark\n", kSchema).has_value());
        expect(!parseTheme("schema: 1\nname: x\n", kSchema).has_value());
        expect(!parseTheme("schema: 1\nname: x\nmode: sepia\n", kSchema).has_value());
    };

    "a YAML syntax error is reported, not thrown"_test = [] {
        const auto parsed = parseTheme("schema: 1\nname: [unclosed\n", kSchema);
        expect(!parsed.has_value());
    };

    "documents are bounded before YAML parsing"_test = [] {
        std::string boundary = withHeader("#");
        boundary.resize(kMaxThemeBytes, 'x');
        expect(parseTheme(boundary, kSchema).has_value());
        boundary.push_back('x');
        const auto oversized = parseTheme(boundary, kSchema);
        expect(!oversized.has_value() && oversized.error().message.contains("byte limit"));

        std::string nested = withHeader("unknown: ");
        for (std::size_t i = 0UZ; i < 10'000UZ; ++i) {
            nested += "{a: ";
        }
        nested += '1';
        nested.append(10'000UZ, '}');
        const auto flow = parseTheme(nested, kSchema);
        expect(!flow.has_value() && flow.error().message.contains("complexity limit"));

        std::string block(kHeader);
        for (std::size_t i = 0UZ; i < 40UZ; ++i) {
            block += std::string(i * 2UZ, ' ') + "unknown:\n";
        }
        const auto indented = parseTheme(block, kSchema);
        expect(!indented.has_value() && indented.error().message.contains("indentation limit"));
    };

    "header only"_test = [] {
        const auto theme = parseOrFail(kHeader);
        expect(theme.name == "Test");
        expect(theme.mode == Mode::Dark);
        expect(theme.source == kHeader) << "the document as written is kept";
        expect(theme.values.empty());
        expect(theme.warnings.empty());
    };

    "a document that must have a name reports why it has none as one line of text"_test = [] {
        const auto named = parseNamedTheme(kHeader, kSchema);
        expect(named.has_value() && named->name == "Test");
        const auto nameless = parseNamedTheme("schema: 1\nmode: light\n", kSchema);
        expect(!nameless.has_value() && nameless.error().contains("needs a name"));
        const auto wrongSchema = parseNamedTheme("schema: 9\nname: X\nmode: light\n", kSchema);
        expect(!wrongSchema.has_value() && wrongSchema.error().contains("schema"));
        const auto syntax = parseNamedTheme("schema: 1\nname: [unclosed\n", kSchema);
        expect(!syntax.has_value() && !syntax.error().empty());
    };

    "a missing name warns"_test = [] {
        const auto theme = parseOrFail("schema: 1\nmode: light\n");
        expect(theme.name.empty());
        expect(hasWarning(theme, "name"));
    };

    "colours, ramps, sizes, pairs and choices"_test = [] {
        const auto theme = parseOrFail(withHeader(R"(
ramps:
  blue:
    500: "#0000FF"
palette:
  window:
    clear: "@blue.500"
  widget:
    buttonContents: text
colors:
  imgui:
    Button: "@blue.500/#55"
  implot:
    AxisGrid: auto
style:
  imgui:
    windowRounding: 4
    framePadding:
      x: 8
      y: 4.5
widget:
  variant: spectrum
)"));
        expect(theme.warnings.empty()) << (theme.warnings.empty() ? "" : theme.warnings.front().path + ": " + theme.warnings.front().message);
        const auto resolved = resolveTheme(theme, nullptr);
        expect(resolved.colour("ramps.blue.500").value().rgba == Rgba{0x00, 0x00, 0xFF, 0xFF});
        expect(resolved.colour("palette.window.clear").value().rgba == Rgba{0x00, 0x00, 0xFF, 0xFF});
        expect(resolved.colour("palette.widget.buttonContents").value().kind == ResolvedColour::Kind::text);
        expect(resolved.colour("colors.imgui.Button").value().rgba == Rgba{0x00, 0x00, 0xFF, 0x55});
        expect(resolved.colour("colors.implot.AxisGrid").value().kind == ResolvedColour::Kind::automatic);
        expect(resolved.number("style.imgui.windowRounding").value() == 4.f);
        expect(resolved.vector("style.imgui.framePadding").value() == std::array<float, 2UZ>{8.f, 4.5f});
        expect(resolved.text("widget.variant").value() == "spectrum");
    };

    "unknown keys and groups are ignored with a warning"_test = [] {
        const auto theme = parseOrFail(withHeader(R"(
palette:
  window:
    nothing: "#FFFFFF"
  nothing:
    at: "#FFFFFF"
extra: 1
)"));
        expect(hasWarning(theme, "palette.window.nothing"));
        expect(hasWarning(theme, "palette.nothing"));
        expect(hasWarning(theme, "extra"));
        expect(theme.values.empty());
    };

    "wrong types and bad values are ignored with a warning"_test = [] {
        const auto theme = parseOrFail(withHeader(R"(
palette:
  window:
    clear: "#12"
    rowBackgroundAlternate: 5
    toolbarLine: "red"
style:
  imgui:
    windowRounding: big
    framePadding: 3
widget:
  variant: fancy
)"));
        expect(hasWarning(theme, "palette.window.clear"));
        expect(hasWarning(theme, "palette.window.rowBackgroundAlternate"));
        expect(hasWarning(theme, "palette.window.toolbarLine"));
        expect(hasWarning(theme, "style.imgui.windowRounding"));
        expect(hasWarning(theme, "style.imgui.framePadding"));
        expect(hasWarning(theme, "widget.variant"));
        expect(theme.values.empty());
    };

    "an unquoted # colour is a YAML comment and is reported"_test = [] {
        const auto theme = parseOrFail(withHeader("palette:\n  window:\n    clear: #FFFFFF\n"));
        expect(hasWarning(theme, "palette.window.clear"));
    };

    "numbers are clamped"_test = [] {
        const auto theme = parseOrFail(withHeader(R"(
style:
  imgui:
    windowRounding: -3
    disabledAlpha: 2
    framePadding: {x: -1, y: 2}
tabLabelStyle:
  align: {x: 2, y: 0.5}
)"));
        expect(hasWarning(theme, "style.imgui.windowRounding"));
        expect(hasWarning(theme, "style.imgui.disabledAlpha"));
        expect(hasWarning(theme, "style.imgui.framePadding"));
        expect(hasWarning(theme, "tabLabelStyle.align"));
        const auto resolved = resolveTheme(theme, nullptr);
        expect(resolved.number("style.imgui.windowRounding").value() == 0.f);
        expect(resolved.number("style.imgui.disabledAlpha").value() == 1.f);
        expect(resolved.vector("style.imgui.framePadding").value() == std::array<float, 2UZ>{0.f, 2.f});
        expect(resolved.vector("tabLabelStyle.align").value() == std::array<float, 2UZ>{1.f, .5f}) << "a range of kThemeKeyRanges";
    };

    "large finite geometry is clamped before narrowing to renderer coordinates"_test = [] {
        const auto theme = parseOrFail(withHeader("style:\n  imgui:\n    windowRounding: 1.0e300\n    framePadding: {x: 1.0e100, y: 1.0e20}\n"));
        expect(hasWarning(theme, "style.imgui.windowRounding"));
        expect(hasWarning(theme, "style.imgui.framePadding"));
        const auto  resolved = resolveTheme(theme, nullptr);
        const float scalar   = resolved.number("style.imgui.windowRounding").value();
        const auto  pair     = resolved.vector("style.imgui.framePadding").value();
        expect(std::isfinite(scalar) && scalar == 1024.f);
        expect(pair == std::array<float, 2UZ>{1024.f, 1024.f});
    };

    "a ramp cannot refer to a ramp"_test = [] {
        const auto theme = parseOrFail(withHeader("ramps:\n  blue:\n    500: \"@red.500\"\n"));
        expect(hasWarning(theme, "ramps.blue.500"));
    };

    "layouts given relative to the theme document lie beside it"_test = [] {
        const auto resolved = [](std::string_view file, std::string_view documentUri) -> std::optional<std::string> {
            auto theme = parseOrFail(withHeader(std::format("layouts:\n  file: \"{}\"\n", file)));
            resolveLayoutPathsAgainstDocument(theme, documentUri);
            const auto it = theme.values.find("layouts.file");
            return it == theme.values.end() ? std::nullopt : std::optional(std::get<std::string>(it->second));
        };
        constexpr std::string_view kDocument = "file:/home/me/themes/Mine.dark.yaml";
        expect(resolved("Mine.svg", kDocument) == "file:/home/me/themes/Mine.svg");
        expect(resolved("sub/Mine.svg", kDocument) == "file:/home/me/themes/sub/Mine.svg");
        expect(resolved("sub/../Mine.svg", kDocument) == "file:/home/me/themes/sub/../Mine.svg");
        expect(resolved("Mine.svg", "https://example.org/themes/Mine.dark.yaml") == "https://example.org/themes/Mine.svg");
        expect(resolved("embedded:assets/layouts/Default.svg", kDocument) == "embedded:assets/layouts/Default.svg");
        expect(resolved("", kDocument) == "");
        expect(resolved("Mine.svg", "") == std::nullopt) << "without a document a relative layout is dropped, so the fallback's applies";
        expect(resolved("embedded:assets/layouts/Default.svg", "") == "embedded:assets/layouts/Default.svg");
    };

    "a theme's layouts stay embedded or below its own directory"_test = [] {
        for (const std::string_view file : {"/etc/Mine.svg", "C:Mine.svg", "file:/home/me/Mine.svg", "https://elsewhere.org/Mine.svg", "dialog:/open", "../Mine.svg", "sub/../../Mine.svg", "%2e%2e/Mine.svg", "#mainWindow"}) {
            const auto theme = parseOrFail(withHeader(std::format("layouts:\n  file: \"{}\"\n", file)));
            expect(!theme.values.contains("layouts.file")) << file;
            expect(hasWarning(theme, "layouts.file")) << file;
        }
    };
};

const boost::ut::suite<"ThemeResolve"> themeResolveTests = [] {
    using namespace boost::ut;

    const auto fallback = parseOrFail(withHeader(R"(
ramps:
  blue:
    500: "#0000FF"
palette:
  status:
    success: "@blue.500"
    warning: "@blue.500/#80"
  window:
    clear: "#101010"
style:
  imgui:
    windowRounding: 2
)"));

    "a missing key takes the fallback"_test = [&] {
        const auto resolved = resolveTheme(parseOrFail(kHeader), &fallback);
        expect(resolved.colour("palette.window.clear").value().rgba == Rgba{0x10, 0x10, 0x10, 0xFF});
        expect(resolved.number("style.imgui.windowRounding").value() == 2.f);
    };

    "a set key wins over the fallback"_test = [&] {
        const auto resolved = resolveTheme(parseOrFail(withHeader("palette:\n  window:\n    clear: \"#202020\"\n")), &fallback);
        expect(resolved.colour("palette.window.clear").value().rgba == Rgba{0x20, 0x20, 0x20, 0xFF});
    };

    "references are late-bound against the final ramps"_test = [&] {
        const auto resolved = resolveTheme(parseOrFail(withHeader("ramps:\n  blue:\n    500: \"#FF0000\"\n")), &fallback);
        expect(resolved.colour("palette.status.success").value().rgba == Rgba{0xFF, 0x00, 0x00, 0xFF});
        expect(resolved.colour("palette.status.warning").value().rgba == Rgba{0xFF, 0x00, 0x00, 0x80});
    };

    "a reference to a missing ramp step warns and shows magenta"_test = [] {
        const auto resolved = resolveTheme(parseOrFail(withHeader("palette:\n  status:\n    error: \"@green.500\"\n")), nullptr);
        expect(resolved.colour("palette.status.error").value().rgba == Rgba{0xFF, 0x00, 0xFF, 0xFF});
        expect(std::ranges::any_of(resolved.warnings, [](const ThemeWarning& warning) { return warning.path == "palette.status.error"; }));
    };

    "a key neither side sets is absent"_test = [&] {
        const auto resolved = resolveTheme(parseOrFail(kHeader), &fallback);
        expect(!resolved.colour("palette.window.rowBackgroundAlternate").has_value());
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
