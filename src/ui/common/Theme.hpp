#ifndef OPENDIGITIZER_UI_THEME_H
#define OPENDIGITIZER_UI_THEME_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

/**
 * A theme is a YAML document (schema 1) that sets any subset of the keys of a schema (LookAndFeel::themeSchema()) for one mode, light or dark.
 * Loading is two steps and needs no ImGui:
 *  1. parseTheme(): syntax and per-key validation. Bad keys and values are dropped with a ThemeWarning, never fatal;
 *     syntax, header or input budget errors reject the document.
 *  2. resolveTheme(): overlay on a fallback theme (the bundled Default of the same mode) key by key, then resolve
 *     colour references against the final ramps. References are late-bound, so editing one ramp step recolours every
 *     value that still points at it.
 */
namespace gr::od::theme {

inline constexpr std::size_t kMaxThemeBytes     = 64UZ * 1024UZ;
inline constexpr double      kMaxThemeGeometry  = 1024.; // validation bound before narrowing to renderer coordinates
inline constexpr std::size_t kMaxThemeListItems = 64UZ;

/// what a theme key holds, and therefore how its YAML value is parsed and clamped
enum class ValueKind {
    colour,       ///< "#RRGGBB", "#RRGGBBAA" or "@ramp.step[/alpha]"
    colourOrText, ///< a colour, or the literal `text` (follow ImGuiCol_Text)
    colourOrAuto, ///< a colour, or the literal `auto` (follow ImGui, as ImPlot::StyleColorsAuto)
    rampColour,   ///< a literal colour only; ramps cannot refer to ramps
    number,       ///< clamped to KeyInfo::min..max
    size2,        ///< {x: .., y: ..}, both clamped to KeyInfo::min..max
    choice,       ///< one of KeyInfo::choices
    text,         ///< free text
    file,         ///< "embedded:<path>", or a path below the theme document's directory
    boolean,
    colourList ///< a YAML list of colours, given as "<path>.<index>"; a theme's list replaces the fallback's whole list
};

struct KeyInfo {
    std::string path; ///< dotted YAML path, e.g. "palette.flowgraph.nodeBorder"
    ValueKind   kind;
    std::string choices = {}; ///< '|' separated, for ValueKind::choice
    float       min     = 0.f;
    float       max     = static_cast<float>(kMaxThemeGeometry);
};

struct KeyRange {
    std::string_view path;
    float            min;
    float            max;
};

/// `schema` sorted by path
[[nodiscard]] const KeyInfo* findThemeKey(std::span<const KeyInfo> schema, std::string_view path);

[[nodiscard]] bool isThemeKeyGroup(std::span<const KeyInfo> schema, std::string_view path);

enum class Mode { Light, Dark };

[[nodiscard]] constexpr std::string_view modeName(Mode mode) noexcept { return mode == Mode::Dark ? "dark" : "light"; }

struct Rgba {
    std::uint8_t r = 0U;
    std::uint8_t g = 0U;
    std::uint8_t b = 0U;
    std::uint8_t a = 0xFFU;

    friend bool operator==(const Rgba&, const Rgba&) = default;
};

[[nodiscard]] constexpr std::uint32_t packedRgb(Rgba colour) noexcept { return (static_cast<std::uint32_t>(colour.r) << 16U) | (static_cast<std::uint32_t>(colour.g) << 8U) | colour.b; }

/// a colour as written in a theme, before references are resolved
struct ColourSpec {
    enum class Kind { literal, reference, text, automatic };

    Kind                        kind = Kind::literal;
    Rgba                        literal{};
    std::string                 ramp{};  ///< reference: "blue"
    std::string                 step{};  ///< reference: "500"
    std::optional<std::uint8_t> alpha{}; ///< reference: replaces the ramp colour's alpha

    friend bool operator==(const ColourSpec&, const ColourSpec&) = default;
};

using ThemeValue = std::variant<ColourSpec, float, std::array<float, 2UZ>, std::string, bool>;

struct ThemeWarning {
    std::string path; ///< dotted key path, empty for the document
    std::string message;
};

struct ThemeError {
    std::size_t line = 0UZ; ///< 0: unknown
    std::string message;
};

/// the keys a document set, validated and clamped
struct ParsedTheme {
    std::string                                    name;
    Mode                                           mode = Mode::Light;
    std::string                                    source; ///< the document as written
    std::map<std::string, ThemeValue, std::less<>> values; ///< by dotted path, including "ramps.<ramp>.<step>"
    std::set<std::string, std::less<>>             colourListPaths;
    std::set<std::string, std::less<>>             filePaths;
    std::vector<ThemeWarning>                      warnings;
};

/// a theme by name with the documents of the modes it has; the pointers are valid until the list they come from changes
struct ThemeEntry {
    std::string        name;
    const ParsedTheme* light = nullptr;
    const ParsedTheme* dark  = nullptr;
};

struct ResolvedColour {
    enum class Kind { value, text, automatic };

    Kind kind = Kind::value;
    Rgba rgba{};
};

/// every key resolved to a final value; a key neither the theme nor the fallback sets is absent
struct ResolvedTheme {
    std::string                                                name;
    Mode                                                       mode = Mode::Light;
    std::map<std::string, ResolvedColour, std::less<>>         colours;
    std::map<std::string, float, std::less<>>                  numbers;
    std::map<std::string, std::array<float, 2UZ>, std::less<>> vectors;
    std::map<std::string, std::string, std::less<>>            texts;
    std::map<std::string, bool, std::less<>>                   booleans;
    std::vector<ThemeWarning>                                  warnings;

    [[nodiscard]] std::optional<ResolvedColour>         colour(std::string_view path) const;
    [[nodiscard]] std::vector<Rgba>                     colourList(std::string_view path) const;
    [[nodiscard]] std::optional<float>                  number(std::string_view path) const;
    [[nodiscard]] std::optional<std::array<float, 2UZ>> vector(std::string_view path) const;
    [[nodiscard]] std::optional<std::string>            text(std::string_view path) const;
    [[nodiscard]] std::optional<bool>                   boolean(std::string_view path) const;
};

[[nodiscard]] std::string themeKey(std::string_view name);

/// "#RRGGBB", "#RRGGBBAA", "@ramp.step", "@ramp.step/NN%", "@ramp.step/#NN", and `text`/`auto` where `kind` allows
[[nodiscard]] std::expected<ColourSpec, std::string> parseColour(std::string_view text, ValueKind kind);

/// `schema`: the keys a theme may set, sorted by path (LookAndFeel::themeSchema())
[[nodiscard]] std::expected<ParsedTheme, ThemeError> parseTheme(std::string_view yaml, std::span<const KeyInfo> schema);

/// parseTheme() for a document that must also have a name, with the error as one line of text ("line 3: ...")
[[nodiscard]] std::expected<ParsedTheme, std::string> parseNamedTheme(std::string_view yaml, std::span<const KeyInfo> schema);

void resolveLayoutPathsAgainstDocument(ParsedTheme& theme, std::string_view documentUri);

/// `fallback` may be null: then only what `theme` sets is resolved
[[nodiscard]] ResolvedTheme resolveTheme(const ParsedTheme& theme, const ParsedTheme* fallback);

/// the theme's document without the values it gives as its fallback does; comments are dropped
[[nodiscard]] std::string differingYaml(const ParsedTheme& theme, const ParsedTheme& fallback);

/// a value as a theme editor writes it; std::monostate removes the key, so the fallback's value applies
using ThemeEdit = std::variant<std::monostate, std::string, double, bool, std::array<float, 2UZ>, std::vector<std::string>>;

/// the document with the key at the dotted path set or removed; comments are dropped
[[nodiscard]] std::expected<std::string, std::string> withThemeValue(std::string_view yaml, std::string_view path, const ThemeEdit& value);

} // namespace gr::od::theme

#endif
