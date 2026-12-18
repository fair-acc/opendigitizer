#ifndef OPENDIGITIZER_UI_THEME_KEYS_H
#define OPENDIGITIZER_UI_THEME_KEYS_H

#include <span>
#include <string_view>

namespace gr::od::theme {

/// what a theme key holds, and therefore how its YAML value is parsed and clamped
enum class ValueKind {
    colour,       ///< "#RRGGBB", "#RRGGBBAA" or "@ramp.step[/alpha]"
    colourOrText, ///< a colour, or the literal `text` (follow ImGuiCol_Text)
    colourOrAuto, ///< a colour, or the literal `auto` (follow ImGui, as ImPlot::StyleColorsAuto)
    rampColour,   ///< a literal colour only; ramps cannot refer to ramps
    size,         ///< pixels, ratios or thicknesses: clamped to >= 0
    alpha,        ///< clamped to 0..1
    size2,        ///< {x: .., y: ..}, both clamped to >= 0
    choice,       ///< one of KeyInfo::choices
    text,         ///< free text
    boolean       ///< true or false
};

struct KeyInfo {
    std::string_view path; ///< dotted YAML path, e.g. "colors.flowgraph.nodeBorder"
    ValueKind        kind;
    std::string_view choices = {}; ///< '|' separated, for ValueKind::choice
};

[[nodiscard]] std::span<const KeyInfo> themeKeys();

[[nodiscard]] const KeyInfo* findThemeKey(std::string_view path);

[[nodiscard]] bool isThemeKeyGroup(std::string_view path);

} // namespace gr::od::theme

#endif
