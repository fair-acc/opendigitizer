#ifndef OPENDIGITIZER_UI_THEME_H
#define OPENDIGITIZER_UI_THEME_H

#include "ThemeKeys.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

/**
 * A theme is a YAML document (schema 1) that sets any subset of the keys in ThemeKeys.hpp for one mode, light or dark.
 * Loading is two steps and needs no ImGui:
 *  1. parseTheme(): syntax and per-key validation. Bad keys and values are dropped with a ThemeWarning, never fatal;
 *     only a bad `schema` or `mode` rejects the document.
 *  2. resolveTheme(): overlay on a fallback theme (the bundled Advanced of the same mode) key by key, then resolve
 *     colour references against the final ramps. References are late-bound, so editing one ramp step recolours every
 *     value that still points at it.
 */
namespace gr::od::theme {

enum class Mode { light, dark };

[[nodiscard]] constexpr std::string_view modeName(Mode mode) noexcept { return mode == Mode::dark ? "dark" : "light"; }

struct Rgba {
    std::uint8_t r = 0U;
    std::uint8_t g = 0U;
    std::uint8_t b = 0U;
    std::uint8_t a = 0xFFU;

    friend bool operator==(const Rgba&, const Rgba&) = default;
};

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

using ThemeValue = std::variant<ColourSpec, float, std::array<float, 2UZ>, std::string>;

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
    Mode                                           mode = Mode::light;
    std::map<std::string, ThemeValue, std::less<>> values; ///< by dotted path, including "ramps.<ramp>.<step>"
    std::vector<ThemeWarning>                      warnings;
};

struct ResolvedColour {
    enum class Kind { value, text, automatic };

    Kind kind = Kind::value;
    Rgba rgba{};
};

/// every key resolved to a final value; a key neither the theme nor the fallback sets is absent
struct ResolvedTheme {
    std::string                                                name;
    Mode                                                       mode = Mode::light;
    std::map<std::string, ResolvedColour, std::less<>>         colours;
    std::map<std::string, float, std::less<>>                  numbers;
    std::map<std::string, std::array<float, 2UZ>, std::less<>> vectors;
    std::map<std::string, std::string, std::less<>>            texts;
    std::vector<ThemeWarning>                                  warnings;

    [[nodiscard]] std::optional<ResolvedColour>         colour(std::string_view path) const;
    [[nodiscard]] std::optional<float>                  number(std::string_view path) const;
    [[nodiscard]] std::optional<std::array<float, 2UZ>> vector(std::string_view path) const;
    [[nodiscard]] std::optional<std::string>            text(std::string_view path) const;
};

[[nodiscard]] std::string themeKey(std::string_view name);

/// "#RRGGBB", "#RRGGBBAA", "@ramp.step", "@ramp.step/NN%", "@ramp.step/#NN", and `text`/`auto` where `kind` allows
[[nodiscard]] std::expected<ColourSpec, std::string> parseColour(std::string_view text, ValueKind kind);

[[nodiscard]] std::expected<ParsedTheme, ThemeError> parseTheme(std::string_view yaml);

/// `fallback` may be null: then only what `theme` sets is resolved
[[nodiscard]] ResolvedTheme resolveTheme(const ParsedTheme& theme, const ParsedTheme* fallback);

} // namespace gr::od::theme

#endif
