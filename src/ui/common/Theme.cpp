#include "Theme.hpp"

#include <gnuradio-4.0/YamlPmt.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <format>
#include <limits>
#include <ranges>

namespace gr::od::theme {

namespace {

constexpr std::uint32_t kSupportedSchema     = 1U;
constexpr std::size_t   kMaxThemeIndentation = 64UZ;
constexpr std::size_t   kMaxThemeFlowEntries = 128UZ;
constexpr Rgba          kMissingColour{0xFFU, 0x00U, 0xFFU, 0xFFU}; // magenta: a reference to a ramp step the theme does not have

[[nodiscard]] std::optional<std::uint8_t> parseHexByte(std::string_view digits) {
    unsigned value       = 0U;
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), value, 16);
    if (digits.size() != 2UZ || ec != std::errc{} || end != digits.data() + digits.size()) {
        return std::nullopt;
    }
    return static_cast<std::uint8_t>(value);
}

[[nodiscard]] bool isDigits(std::string_view text) {
    return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

[[nodiscard]] std::expected<ColourSpec, std::string> parseHexColour(std::string_view text) {
    const std::string_view digits = text.substr(1UZ);
    if (digits.size() != 6UZ && digits.size() != 8UZ) {
        return std::unexpected(std::format("colour '{}' must be #RRGGBB or #RRGGBBAA", text));
    }
    std::array<std::uint8_t, 4UZ> channels{0U, 0U, 0U, 0xFFU};
    for (std::size_t i = 0UZ; i < digits.size() / 2UZ; ++i) {
        const auto byte = parseHexByte(digits.substr(2UZ * i, 2UZ));
        if (!byte.has_value()) {
            return std::unexpected(std::format("colour '{}' has a non-hexadecimal digit", text));
        }
        channels[i] = *byte;
    }
    return ColourSpec{.kind = ColourSpec::Kind::literal, .literal = Rgba{channels[0], channels[1], channels[2], channels[3]}};
}

[[nodiscard]] std::expected<ColourSpec, std::string> parseReference(std::string_view text) {
    std::string_view body      = text.substr(1UZ);
    std::string_view alphaText = {};
    const auto       slash     = body.find('/');
    if (slash != std::string_view::npos) {
        alphaText = body.substr(slash + 1UZ);
        body      = body.substr(0UZ, slash);
    }
    const auto dot = body.find('.');
    if (dot == std::string_view::npos || dot == 0UZ || !isDigits(body.substr(dot + 1UZ))) {
        return std::unexpected(std::format("reference '{}' must look like @ramp.step, e.g. @blue.500", text));
    }
    ColourSpec spec;
    spec.kind = ColourSpec::Kind::reference;
    spec.ramp = std::string(body.substr(0UZ, dot));
    spec.step = std::string(body.substr(dot + 1UZ));
    if (slash == std::string_view::npos) {
        return spec;
    }
    if (alphaText.starts_with('#')) {
        const auto byte = parseHexByte(alphaText.substr(1UZ));
        if (!byte.has_value()) {
            return std::unexpected(std::format("alpha '{}' must be /#NN with two hexadecimal digits", alphaText));
        }
        spec.alpha = *byte;
        return spec;
    }
    if (!alphaText.ends_with('%') || alphaText.size() < 2UZ) {
        return std::unexpected(std::format("alpha '{}' must be /NN% or /#NN", alphaText));
    }
    const std::string number(alphaText.substr(0UZ, alphaText.size() - 1UZ));
    char*             end     = nullptr;
    const double      percent = std::strtod(number.c_str(), &end);
    if (end != number.c_str() + number.size() || !std::isfinite(percent) || percent < 0. || percent > 100.) {
        return std::unexpected(std::format("alpha '{}' must be between 0% and 100%", alphaText));
    }
    spec.alpha = static_cast<std::uint8_t>(std::lround(percent * 255. / 100.));
    return spec;
}

[[nodiscard]] std::optional<double> numberOf(const gr::pmt::ValueView& value) {
    if (const auto* p = value.get_if<double>()) {
        return *p;
    }
    if (const auto* p = value.get_if<float>()) {
        return static_cast<double>(*p);
    }
    if (const auto* p = value.get_if<std::int64_t>()) {
        return static_cast<double>(*p);
    }
    if (const auto* p = value.get_if<std::int32_t>()) {
        return static_cast<double>(*p);
    }
    if (const auto* p = value.get_if<std::int16_t>()) {
        return static_cast<double>(*p);
    }
    if (const auto* p = value.get_if<std::int8_t>()) {
        return static_cast<double>(*p);
    }
    if (const auto* p = value.get_if<std::uint64_t>()) {
        return static_cast<double>(*p);
    }
    if (const auto* p = value.get_if<std::uint32_t>()) {
        return static_cast<double>(*p);
    }
    if (const auto* p = value.get_if<std::uint16_t>()) {
        return static_cast<double>(*p);
    }
    if (const auto* p = value.get_if<std::uint8_t>()) {
        return static_cast<double>(*p);
    }
    return std::nullopt;
}

[[nodiscard]] bool isChoice(std::string_view choices, std::string_view text) {
    return std::ranges::any_of(std::views::split(choices, '|'), [text](const auto& range) { return std::string_view(range.begin(), range.end()) == text; });
}

struct Collector {
    Collector(const Collector&)            = delete;
    Collector& operator=(const Collector&) = delete;

    explicit Collector(ParsedTheme& outTheme) : out(outTheme) {}
    ParsedTheme& out;

    void warn(std::string_view path, std::string message) { out.warnings.emplace_back(std::string(path), std::move(message)); }

    /// clamps to [lo, hi]; warns when it had to
    [[nodiscard]] std::optional<float> clamped(std::string_view path, double value, double lo, double hi) {
        if (!std::isfinite(value)) {
            warn(path, "value is not a finite number (ignored)");
            return std::nullopt;
        }
        const double result = std::clamp(value, lo, hi);
        if (result != value) {
            warn(path, hi < std::numeric_limits<double>::max() ? std::format("{} is outside {}..{}, clamped to {}", value, lo, hi, result) : std::format("{} is negative, clamped to {}", value, result));
        }
        return static_cast<float>(result);
    }

    void leaf(const KeyInfo& info, const gr::pmt::ValueView& value) {
        const std::string path(info.path);
        switch (info.kind) {
        case ValueKind::colour:
        case ValueKind::colourOrText:
        case ValueKind::colourOrAuto:
        case ValueKind::rampColour: {
            if (!value.is_string()) {
                warn(path, "expected a quoted colour string such as \"#RRGGBB\" (an unquoted # starts a YAML comment; ignored)");
                return;
            }
            const std::string text   = value.value_or(std::string{});
            auto              parsed = parseColour(text, info.kind);
            if (!parsed) {
                warn(path, parsed.error() + " (ignored)");
                return;
            }
            ColourSpec spec = std::move(*parsed);
            out.values.insert_or_assign(path, std::move(spec));
            return;
        }
        case ValueKind::size:
        case ValueKind::alpha: {
            const auto number = numberOf(value);
            if (!number) {
                warn(path, "expected a number (ignored)");
                return;
            }
            if (const auto result = clamped(path, *number, 0., info.kind == ValueKind::alpha ? 1. : kMaxThemeGeometry)) {
                out.values.insert_or_assign(path, *result);
            }
            return;
        }
        case ValueKind::size2: {
            const auto nested = value.is_map() ? value.get_if<gr::property_map>() : std::nullopt;
            if (!nested) {
                warn(path, "expected {x: .., y: ..} (ignored)");
                return;
            }
            std::array<float, 2UZ> result{};
            std::size_t            found = 0UZ;
            for (const auto& [key, element] : *nested) {
                const std::size_t index  = key == "x" ? 0UZ : key == "y" ? 1UZ : 2UZ;
                const auto        number = numberOf(element);
                if (index == 2UZ || !number) {
                    warn(path, std::format("'{}' is not a numeric x or y (ignored)", key));
                    continue;
                }
                if (const auto clampedValue = clamped(path, *number, 0., kMaxThemeGeometry)) {
                    result[index] = *clampedValue;
                    ++found;
                }
            }
            if (found != 2UZ) {
                warn(path, "needs both x and y (ignored)");
                return;
            }
            out.values.insert_or_assign(path, result);
            return;
        }
        case ValueKind::choice:
        case ValueKind::text: {
            if (!value.is_string()) {
                warn(path, "expected a string (ignored)");
                return;
            }
            std::string text = value.value_or(std::string{});
            if (info.kind == ValueKind::choice) {
                if (!isChoice(info.choices, text)) {
                    warn(path, std::format("'{}' is not one of {} (ignored)", text, info.choices));
                    return;
                }
            }
            out.values.insert_or_assign(path, std::move(text));
            return;
        }
        case ValueKind::boolean: {
            const auto* flag = value.get_if<bool>();
            if (flag == nullptr) {
                warn(path, "expected true or false (ignored)");
                return;
            }
            out.values.insert_or_assign(path, *flag);
            return;
        }
        }
    }

    void walk(const gr::property_map& map, std::string_view prefix) {
        for (const auto& [key, value] : map) {
            if (prefix.empty() && (key == "schema" || key == "mode" || key == "name")) {
                continue; // read by parseTheme()
            }
            const std::string path = prefix.empty() ? std::string(key) : std::format("{}.{}", prefix, key);
            if (const KeyInfo* info = findThemeKey(path)) {
                leaf(*info, value);
            } else if (isThemeKeyGroup(path)) {
                const auto nested = value.is_map() ? value.get_if<gr::property_map>() : std::nullopt;
                if (!nested) {
                    warn(path, "expected a group of keys (ignored)");
                    continue;
                }
                walk(*nested, path);
            } else {
                warn(path, "unknown key (ignored)");
            }
        }
    }
};

[[nodiscard]] Rgba withAlpha(Rgba colour, const std::optional<std::uint8_t>& alpha) {
    if (alpha.has_value()) {
        colour.a = *alpha;
    }
    return colour;
}

} // namespace

std::string themeKey(std::string_view name) {
    std::string result;
    for (const char c : name) {
        if (c != ' ' && c != '-' && c != '_') {
            result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    return result;
}

std::expected<ColourSpec, std::string> parseColour(std::string_view text, ValueKind kind) {
    if (kind == ValueKind::colourOrText && text == "text") {
        return ColourSpec{.kind = ColourSpec::Kind::text};
    }
    if (kind == ValueKind::colourOrAuto && text == "auto") {
        return ColourSpec{.kind = ColourSpec::Kind::automatic};
    }
    if (text.starts_with('#')) {
        return parseHexColour(text);
    }
    if (text.starts_with('@') && kind != ValueKind::rampColour) {
        return parseReference(text);
    }
    return std::unexpected(std::format("'{}' is not a valid colour here", text));
}

std::expected<ParsedTheme, ThemeError> parseTheme(std::string_view yaml) {
    if (yaml.size() > kMaxThemeBytes) {
        return std::unexpected(ThemeError{.message = std::format("theme exceeds the {} byte limit", kMaxThemeBytes)});
    }
    // Raw budgets also count comments and quoted text: they cannot undercount GR4's recursive YAML parser.
    if (std::ranges::count_if(yaml, [](char c) { return c == '{' || c == '['; }) > static_cast<std::ptrdiff_t>(kMaxThemeFlowEntries)) {
        return std::unexpected(ThemeError{.message = std::format("theme exceeds the {} flow collection complexity limit", kMaxThemeFlowEntries)});
    }
    std::size_t line = 0UZ;
    for (auto text : std::views::split(yaml, '\n')) {
        ++line;
        const std::string_view content(text.begin(), text.end());
        if (content.find_first_not_of(" \t\r") == std::string_view::npos) {
            continue;
        }
        const std::size_t indentation = content.find_first_not_of(" \t");
        if (indentation > kMaxThemeIndentation) {
            return std::unexpected(ThemeError{.line = line, .message = std::format("theme exceeds the {} character indentation limit", kMaxThemeIndentation)});
        }
    }
    const auto root = gr::pmt::yaml::deserialize(yaml);
    if (!root) {
        return std::unexpected(ThemeError{.line = root.error().line == std::numeric_limits<std::size_t>::max() ? 0UZ : root.error().line, .message = std::format("YAML syntax error: {}", root.error().message)});
    }
    const gr::property_map& map = root.value();

    const auto schema       = map.find_value("schema");
    const auto schemaNumber = schema ? numberOf(*schema) : std::nullopt;
    if (!schemaNumber || *schemaNumber != static_cast<double>(kSupportedSchema)) {
        return std::unexpected(ThemeError{.message = std::format("missing or unsupported 'schema' (this version reads schema {})", kSupportedSchema)});
    }

    const auto modeValue = map.find_value("mode");
    const auto modeText  = modeValue && modeValue->is_string() ? modeValue->value_or(std::string{}) : std::string{};
    if (modeText != "light" && modeText != "dark") {
        return std::unexpected(ThemeError{.message = "missing or invalid 'mode' (must be light or dark)"});
    }

    ParsedTheme result;
    result.mode   = modeText == "dark" ? Mode::Dark : Mode::Light;
    result.source = std::string(yaml);

    Collector collector{result};
    if (const auto nameValue = map.find_value("name"); nameValue && nameValue->is_string()) {
        result.name = nameValue->value_or(std::string{});
    }
    if (result.name.empty()) {
        collector.warn("name", "missing or empty (the theme cannot be saved without a name)");
    }

    collector.walk(root.value(), {});
    return result;
}

std::expected<ParsedTheme, std::string> parseNamedTheme(std::string_view yaml) {
    auto parsed = parseTheme(yaml);
    if (!parsed) {
        return std::unexpected(parsed.error().line > 0UZ ? std::format("line {}: {}", parsed.error().line, parsed.error().message) : parsed.error().message);
    }
    if (parsed->name.empty()) {
        return std::unexpected("the theme needs a name: it is what the theme is listed under");
    }
    return std::move(*parsed); // the other error type: the value is moved over, not the expected
}

ResolvedTheme resolveTheme(const ParsedTheme& theme, const ParsedTheme* fallback) {
    std::map<std::string, ThemeValue, std::less<>> merged = fallback ? fallback->values : std::map<std::string, ThemeValue, std::less<>>{};
    for (const auto& [path, value] : theme.values) {
        merged.insert_or_assign(path, value);
    }

    ResolvedTheme result;
    result.name     = theme.name;
    result.mode     = theme.mode;
    result.warnings = theme.warnings;

    std::map<std::string, Rgba, std::less<>> ramps;
    for (const auto& [path, value] : merged) {
        if (const auto* spec = std::get_if<ColourSpec>(&value); spec && path.starts_with("ramps.") && spec->kind == ColourSpec::Kind::literal) {
            ramps.try_emplace(path, spec->literal);
        }
    }

    for (const auto& [path, value] : merged) {
        if (const auto* spec = std::get_if<ColourSpec>(&value)) {
            ResolvedColour colour;
            switch (spec->kind) {
            case ColourSpec::Kind::literal: colour = {ResolvedColour::Kind::value, spec->literal}; break;
            case ColourSpec::Kind::text: colour.kind = ResolvedColour::Kind::text; break;
            case ColourSpec::Kind::automatic: colour.kind = ResolvedColour::Kind::automatic; break;
            case ColourSpec::Kind::reference: {
                const auto it = ramps.find(std::format("ramps.{}.{}", spec->ramp, spec->step));
                if (it == ramps.end()) {
                    result.warnings.emplace_back(path, std::format("refers to missing ramp step @{}.{}", spec->ramp, spec->step));
                    colour = {ResolvedColour::Kind::value, withAlpha(kMissingColour, spec->alpha)};
                } else {
                    colour = {ResolvedColour::Kind::value, withAlpha(it->second, spec->alpha)};
                }
                break;
            }
            }
            result.colours.insert_or_assign(path, colour);
        } else if (const auto* number = std::get_if<float>(&value)) {
            result.numbers.insert_or_assign(path, *number);
        } else if (const auto* pair = std::get_if<std::array<float, 2UZ>>(&value)) {
            result.vectors.insert_or_assign(path, *pair);
        } else if (const auto* text = std::get_if<std::string>(&value)) {
            result.texts.insert_or_assign(path, *text);
        } else if (const auto* flag = std::get_if<bool>(&value)) {
            result.booleans.insert_or_assign(path, *flag);
        }
    }
    return result;
}

namespace {
template<typename TMap>
[[nodiscard]] auto lookup(const TMap& map, std::string_view path) -> std::optional<typename TMap::mapped_type> {
    const auto it = map.find(path);
    return it == map.end() ? std::nullopt : std::optional<typename TMap::mapped_type>(it->second);
}
} // namespace

std::optional<ResolvedColour>         ResolvedTheme::colour(std::string_view path) const { return lookup(colours, path); }
std::optional<float>                  ResolvedTheme::number(std::string_view path) const { return lookup(numbers, path); }
std::optional<std::array<float, 2UZ>> ResolvedTheme::vector(std::string_view path) const { return lookup(vectors, path); }
std::optional<std::string>            ResolvedTheme::text(std::string_view path) const { return lookup(texts, path); }
std::optional<bool>                   ResolvedTheme::boolean(std::string_view path) const { return lookup(booleans, path); }

} // namespace gr::od::theme
