#include "Theme.hpp"

#include <gnuradio-4.0/YamlPmt.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <format>
#include <limits>
#include <memory>
#include <ranges>

namespace gr::od::theme {

const KeyInfo* findThemeKey(std::span<const KeyInfo> schema, std::string_view path) {
    const auto it = std::ranges::lower_bound(schema, path, {}, &KeyInfo::path);
    return it != schema.end() && it->path == path ? std::to_address(it) : nullptr;
}

bool isThemeKeyGroup(std::span<const KeyInfo> schema, std::string_view path) {
    const auto prefix = std::string(path) + '.';
    const auto it     = std::ranges::lower_bound(schema, std::string_view(prefix), {}, &KeyInfo::path);
    return it != schema.end() && it->path.starts_with(prefix);
}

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

// a theme may come from an untrusted URL: its layouts must not reach other hosts, schemes or files; '%' could encode a ".."
[[nodiscard]] bool isEmbeddedOrBelowThemeDocument(std::string_view location) {
    if (location.empty() || location.starts_with("embedded:")) {
        return true;
    }
    if (location.starts_with('/') || location.find_first_of(":\\%#") != std::string_view::npos) {
        return false;
    }
    std::ptrdiff_t depth = 0;
    for (const auto segment : std::views::split(location, '/')) {
        const std::string_view name(segment.begin(), segment.end());
        depth += name == ".." ? -1 : (name.empty() || name == ".") ? 0 : 1;
        if (depth < 0) {
            return false;
        }
    }
    return true;
}

struct Collector {
    Collector(const Collector&)            = delete;
    Collector& operator=(const Collector&) = delete;

    Collector(ParsedTheme& outTheme, std::span<const KeyInfo> keys) : out(outTheme), schema(keys) {}
    ParsedTheme&             out;
    std::span<const KeyInfo> schema;

    void warn(std::string_view path, std::string message) { out.warnings.emplace_back(std::string(path), std::move(message)); }

    [[nodiscard]] std::optional<float> clamped(const KeyInfo& info, double value) {
        if (!std::isfinite(value)) {
            warn(info.path, "value is not a finite number (ignored)");
            return std::nullopt;
        }
        const double result = std::clamp(value, static_cast<double>(info.min), static_cast<double>(info.max));
        if (result != value) {
            warn(info.path, std::format("{} is outside {}..{}, clamped to {}", value, info.min, info.max, result));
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
        case ValueKind::number: {
            const auto number = numberOf(value);
            if (!number) {
                warn(path, "expected a number (ignored)");
                return;
            }
            if (const auto result = clamped(info, *number)) {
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
                if (const auto clampedValue = clamped(info, *number)) {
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
        case ValueKind::text:
        case ValueKind::file: {
            if (!value.is_string()) {
                warn(path, "expected a string (ignored)");
                return;
            }
            std::string text = value.value_or(std::string{});
            if (info.kind == ValueKind::choice && !isChoice(info.choices, text)) {
                warn(path, std::format("'{}' is not one of {} (ignored)", text, info.choices));
                return;
            }
            if (info.kind == ValueKind::file) {
                if (!isEmbeddedOrBelowThemeDocument(text)) {
                    warn(path, std::format("'{}' is neither embedded: nor a path below the theme's own directory (ignored)", text));
                    return;
                }
                out.filePaths.insert(path);
            }
            out.values.insert_or_assign(path, std::move(text));
            return;
        }
        case ValueKind::colourList: {
            const gr::pmt::Value colours(value); // `items` only views it
            const auto           items = colours.get_if<gr::TensorView<gr::pmt::Value>>();
            if (!items || items->size() > kMaxThemeListItems) {
                warn(path, std::format("expected a list of at most {} colours (ignored)", kMaxThemeListItems));
                return;
            }
            out.colourListPaths.insert(path);
            std::size_t index = 0UZ;
            for (const gr::pmt::Value& item : *items) {
                leaf(KeyInfo{std::format("{}.{}", path, index++), ValueKind::colour}, item);
            }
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

    void walkList(const gr::pmt::Value& list, std::string_view prefix) {
        const auto items = list.get_if<gr::TensorView<gr::pmt::Value>>();
        if (!items) {
            warn(prefix, "expected a list of values (ignored)");
            return;
        }
        std::size_t index = 0UZ;
        for (const gr::pmt::Value& item : *items) {
            const std::string path = std::format("{}.{}", prefix, index++);
            if (const KeyInfo* info = findThemeKey(schema, path)) {
                leaf(*info, item);
            } else {
                warn(path, "beyond the end of the list (ignored)");
            }
        }
    }

    void walk(const gr::property_map& map, std::string_view prefix) {
        for (const auto& [key, value] : map) {
            if (prefix.empty() && (key == "schema" || key == "mode" || key == "name")) {
                continue; // read by parseTheme()
            }
            const std::string path = prefix.empty() ? std::string(key) : std::format("{}.{}", prefix, key);
            if (const KeyInfo* info = findThemeKey(schema, path)) {
                leaf(*info, value);
            } else if (isThemeKeyGroup(schema, path)) {
                if (value.is_tensor()) {
                    walkList(gr::pmt::Value(value), path);
                    continue;
                }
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

std::expected<ParsedTheme, ThemeError> parseTheme(std::string_view yaml, std::span<const KeyInfo> schema) {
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

    const auto schemaValue  = map.find_value("schema");
    const auto schemaNumber = schemaValue ? numberOf(*schemaValue) : std::nullopt;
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

    Collector collector{result, schema};
    if (const auto nameValue = map.find_value("name"); nameValue && nameValue->is_string()) {
        result.name = nameValue->value_or(std::string{});
    }
    if (result.name.empty()) {
        collector.warn("name", "missing or empty (the theme cannot be saved without a name)");
    }

    collector.walk(root.value(), {});
    return result;
}

std::expected<ParsedTheme, std::string> parseNamedTheme(std::string_view yaml, std::span<const KeyInfo> schema) {
    auto parsed = parseTheme(yaml, schema);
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
    for (const std::string& list : theme.colourListPaths) {
        std::erase_if(merged, [prefix = list + '.'](const auto& entry) { return entry.first.starts_with(prefix); });
    }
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
[[nodiscard]] bool givenAsFallback(const ParsedTheme& theme, const ParsedTheme& fallback, const std::string& path) {
    const auto mine   = theme.values.find(path);
    const auto theirs = fallback.values.find(path);
    return mine != theme.values.end() && theirs != fallback.values.end() && mine->second == theirs->second;
}

[[nodiscard]] gr::property_map differing(const gr::property_map& map, std::string_view prefix, const ParsedTheme& theme, const ParsedTheme& fallback) {
    gr::property_map kept;
    for (const auto& [key, value] : map) {
        const std::string path = prefix.empty() ? std::string(key) : std::format("{}.{}", prefix, key);
        if (const auto nested = value.is_map() && !theme.values.contains(path) ? value.get_if<gr::property_map>() : std::nullopt) { // a size2 is one value
            if (auto inner = differing(*nested, path, theme, fallback); !inner.empty()) {
                std::ignore = kept.insert_or_assign(key, std::move(inner));
            }
            continue;
        }
        const gr::pmt::Value owned(value);
        bool                 same = givenAsFallback(theme, fallback, path);
        if (const auto items = owned.is_tensor() ? owned.get_if<gr::TensorView<gr::pmt::Value>>() : std::nullopt) {
            // a colour list replaces the fallback's whole list, so it is the same only with no fallback entry beyond it
            same = !(theme.colourListPaths.contains(path) && fallback.values.contains(std::format("{}.{}", path, items->size())));
            for (std::size_t index = 0UZ; same && index < items->size(); ++index) {
                same = givenAsFallback(theme, fallback, std::format("{}.{}", path, index));
            }
        }
        if (!same) {
            std::ignore = kept.insert_or_assign(key, owned);
        }
    }
    return kept;
}

// GR4 tags a value right after its "key: " or "- " and pads untagged ones; a "!!" anywhere else belongs to a quoted string
[[nodiscard]] std::string withoutTypeTag(std::string_view line) {
    const auto  firstNonSpaceFrom = [line](std::size_t from) { return std::min(line.find_first_not_of(' ', from), line.size()); };
    std::size_t value             = firstNonSpaceFrom(0UZ);
    while (line.substr(value).starts_with("- ")) {
        value += 2UZ;
    }
    if (!line.substr(firstNonSpaceFrom(value)).starts_with("!!")) {
        if (const std::size_t separator = line.find(": ", value); separator != std::string_view::npos) {
            value = separator + 2UZ;
        }
    }
    std::size_t end = firstNonSpaceFrom(value);
    if (line.substr(end).starts_with("!!")) {
        end = firstNonSpaceFrom(std::min(line.find(' ', end), line.size()));
    }
    std::string result = std::format("{}{}", line.substr(0UZ, value), line.substr(end));
    while (result.ends_with(' ')) {
        result.pop_back();
    }
    return result;
}

// a theme reads any number, so it is written as plain YAML
[[nodiscard]] std::string plainYaml(const gr::property_map& document) {
    const std::string tagged = gr::pmt::yaml::serialize(document);
    std::string       yaml;
    for (std::size_t start = 0UZ; start < tagged.size();) {
        const std::size_t end = std::min(tagged.find('\n', start), tagged.size());
        yaml += withoutTypeTag(std::string_view(tagged).substr(start, end - start));
        yaml += '\n';
        start = end + 1UZ;
    }
    return yaml;
}

[[nodiscard]] gr::property_map withValueAt(const gr::property_map& map, std::string_view path, const std::optional<gr::pmt::Value>& value) {
    gr::property_map  result = map;
    const std::size_t dot    = path.find('.');
    const std::string key(path.substr(0UZ, dot));
    if (dot == std::string_view::npos) {
        value ? std::ignore = result.insert_or_assign(key, *value) : std::ignore = result.erase(key);
        return result;
    }
    gr::property_map nested;
    if (const auto found = map.find_value(key)) {
        if (const auto inner = found->is_map() ? found->get_if<gr::property_map>() : std::nullopt) {
            nested = *inner;
        } else if (const auto items = found->is_tensor() ? found->get_if<gr::TensorView<gr::pmt::Value>>() : std::nullopt) {
            std::size_t index = 0UZ; // a list given by index from here on, so its other items stay
            for (const gr::pmt::Value& item : *items) {
                std::ignore = nested.insert_or_assign(std::to_string(index++), item);
            }
        }
    }
    nested = withValueAt(nested, path.substr(dot + 1UZ), value);
    nested.empty() ? std::ignore = result.erase(key) : std::ignore = result.insert_or_assign(key, std::move(nested));
    return result;
}
} // namespace

std::string differingYaml(const ParsedTheme& theme, const ParsedTheme& fallback) {
    const auto root = gr::pmt::yaml::deserialize(theme.source);
    return root ? plainYaml(differing(*root, {}, theme, fallback)) : theme.source;
}

std::expected<std::string, std::string> withThemeValue(std::string_view yaml, std::string_view path, const ThemeEdit& value) {
    const auto root = gr::pmt::yaml::deserialize(yaml);
    if (!root) {
        return std::unexpected(root.error().message);
    }
    const auto written = std::visit(
        []<typename T>(const T& edit) -> std::optional<gr::pmt::Value> {
            if constexpr (std::same_as<T, std::monostate>) {
                return std::nullopt;
            } else if constexpr (std::same_as<T, std::array<float, 2UZ>>) {
                gr::property_map vector;
                std::ignore = vector.insert_or_assign("x", static_cast<double>(edit[0]));
                std::ignore = vector.insert_or_assign("y", static_cast<double>(edit[1]));
                return gr::pmt::Value(vector);
            } else if constexpr (std::same_as<T, std::vector<std::string>>) {
                std::vector<gr::pmt::Value> items(edit.begin(), edit.end());
                return gr::pmt::Value(gr::Tensor<gr::pmt::Value>(items.begin(), items.end()));
            } else {
                return gr::pmt::Value(edit);
            }
        },
        value);
    return plainYaml(withValueAt(*root, path, written));
}

namespace {
template<typename TMap>
[[nodiscard]] auto lookup(const TMap& map, std::string_view path) -> std::optional<typename TMap::mapped_type> {
    const auto it = map.find(path);
    return it == map.end() ? std::nullopt : std::optional<typename TMap::mapped_type>(it->second);
}
} // namespace

std::optional<ResolvedColour> ResolvedTheme::colour(std::string_view path) const { return lookup(colours, path); }
std::vector<Rgba>             ResolvedTheme::colourList(std::string_view path) const {
    std::vector<Rgba> items;
    for (auto item = colour(std::format("{}.0", path)); item && item->kind == ResolvedColour::Kind::value; item = colour(std::format("{}.{}", path, items.size()))) {
        items.push_back(item->rgba);
    }
    return items;
}
std::optional<float>                  ResolvedTheme::number(std::string_view path) const { return lookup(numbers, path); }
std::optional<std::array<float, 2UZ>> ResolvedTheme::vector(std::string_view path) const { return lookup(vectors, path); }
std::optional<std::string>            ResolvedTheme::text(std::string_view path) const { return lookup(texts, path); }
std::optional<bool>                   ResolvedTheme::boolean(std::string_view path) const { return lookup(booleans, path); }

void resolveLayoutPathsAgainstDocument(ParsedTheme& theme, std::string_view documentUri) {
    const std::size_t directoryEnd = documentUri.rfind('/');
    for (const std::string& path : theme.filePaths) {
        const auto   found = theme.values.find(path);
        std::string* file  = found == theme.values.end() ? nullptr : std::get_if<std::string>(&found->second);
        if (file == nullptr || file->empty() || file->starts_with("embedded:")) {
            continue;
        }
        if (directoryEnd == std::string_view::npos) {
            theme.warnings.emplace_back(path, std::format("'{}' is relative, but the theme has no document it could be relative to (ignored)", *file));
            theme.values.erase(found);
        } else {
            *file = std::format("{}{}", documentUri.substr(0UZ, directoryEnd + 1UZ), *file);
        }
    }
}
} // namespace gr::od::theme
