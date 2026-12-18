#ifndef OPENDIGITIZER_UI_BLOCKS_TARGETMAP_HPP
#define OPENDIGITIZER_UI_BLOCKS_TARGETMAP_HPP

#include <algorithm>
#include <array>
#include <cassert>
#include <expected>
#include <format>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <stdex/trim.hpp>

namespace gr::od {

enum class TargetRelationship { NotTargeting, TargetingSpecifically, TargetingViaGlob };

/// an entry of a UI control's target_map
struct TargetEntry {
    std::string blockTarget;
    std::string propertyName;

    [[nodiscard]] bool isGlob() const { return blockTarget.empty() || blockTarget == "*"; }

    [[nodiscard]] TargetRelationship relationshipToTarget(std::string_view specificBlockName, std::string_view blockPropertyName) const {
        using enum TargetRelationship;
        if (propertyName != blockPropertyName) {
            return NotTargeting;
        }
        if (isGlob()) {
            return TargetingViaGlob;
        }
        return blockTarget == specificBlockName ? TargetingSpecifically : NotTargeting;
    }

    [[nodiscard]] bool operator==(const TargetEntry& other) const { //
        return propertyName == other.propertyName && (blockTarget == other.blockTarget || (isGlob() && other.isGlob()));
    }
};

namespace detail {
/// commas and semicolons belong to the TargetMap grammar, and the UI keeps them out of names,
/// but GR4 may name a block after its type, whose <Template, Arguments> contain commas: std::views::split(',') would cut them
[[nodiscard]] inline std::expected<std::vector<std::string_view>, std::string> splitStringOutsideOfAngleBrackets(std::string_view text, char separator) {
    std::vector<std::string_view> parts;
    std::size_t                   depth     = 0UZ;
    std::size_t                   partStart = 0UZ;
    for (std::size_t i = 0UZ; i < text.size(); ++i) {
        if (text[i] == '<') {
            ++depth;
        } else if (text[i] == '>') {
            if (depth == 0UZ) {
                return std::unexpected(std::format("unbalanced < and >", text));
            }
            --depth;
        } else if (text[i] == separator && depth == 0UZ) {
            parts.push_back(text.substr(partStart, i - partStart));
            partStart = i + 1UZ;
        }
    }
    if (depth != 0UZ) {
        return std::unexpected(std::format("unbalanced < and >", text));
    }
    parts.push_back(text.substr(partStart));
    return parts;
}

[[nodiscard]] inline std::expected<std::vector<TargetEntry>, std::string> parseTargetEntries(std::string_view entryText) {
    if (entryText.empty()) {
        return std::unexpected("empty entry between ';'");
    }
    const std::size_t colon = entryText.rfind(':');
    if (colon == std::string_view::npos) {
        return std::unexpected(std::format("'{}': expected a ':' between blocks and property", entryText));
    }
    const std::string property(digitizer::utils::trim_whitespace(entryText.substr(colon + 1UZ)));
    if (property.empty()) {
        return std::unexpected(std::format("'{}': empty property", entryText));
    }
    const std::string blocksText(digitizer::utils::trim_whitespace(entryText.substr(0UZ, colon)));
    if (blocksText.empty()) {
        return std::unexpected(std::format("'{}': no block named", entryText));
    }
    if (blocksText == "*") {
        return std::vector{TargetEntry{.blockTarget = blocksText, .propertyName = property}};
    }
    const auto nameTexts = splitStringOutsideOfAngleBrackets(blocksText, ',');
    if (!nameTexts) {
        return std::unexpected(nameTexts.error());
    }
    std::vector<TargetEntry> entries;
    for (const std::string_view nameText : *nameTexts) {
        std::string name(digitizer::utils::trim_whitespace(nameText));
        if (name.empty() || name == "*") {
            return std::unexpected(std::format("'{}': {}", entryText, name.empty() ? "empty block name" : "'*' mixed with block names"));
        }
        entries.push_back(TargetEntry{.blockTarget = std::move(name), .propertyName = property});
    }
    return entries;
}
} // namespace detail

[[nodiscard]] inline bool isValidBlockName(std::string_view name) { //
    return !name.contains(';')                                      //
           && !name.contains('*')                                   //
           && digitizer::utils::trim_whitespace(name) == name       //
           && detail::splitStringOutsideOfAngleBrackets(name, ',').transform([](const auto& parts) { return parts.size() == 1UZ; }).value_or(false);
}

/// trim whitespace and replace special characters with underscores (;*,<>)
[[nodiscard]] inline std::string sanitizeUserInputtedName(std::string_view name) {
    static constexpr std::string_view kTargetMapGrammarCharacters = ";*,<>";
    std::string                       sanitized(digitizer::utils::trim_whitespace(name));
    std::ranges::replace_if(sanitized, [](char c) { return kTargetMapGrammarCharacters.contains(c); }, '_');
    assert(isValidBlockName(sanitized));
    return sanitized;
}

/// A parsed version of target_map which supports finding the strongest connection, and adding and removing items with deduplication
struct TargetMap {
    std::vector<TargetEntry> _entries;

    [[nodiscard]] static std::expected<TargetMap, std::string> fromString(std::string_view stringRepresentation) {
        TargetMap map;
        if (digitizer::utils::trim_whitespace(stringRepresentation).empty()) {
            return map;
        }
        for (const auto entryRange : stringRepresentation | std::views::split(';')) {
            auto entries = detail::parseTargetEntries(digitizer::utils::trim_whitespace(std::string_view(entryRange.begin(), entryRange.end())));
            if (!entries) {
                return std::unexpected(std::move(entries.error()));
            }
            for (TargetEntry& entry : *entries) {
                map.addTarget(std::move(entry));
            }
        }
        return map;
    }

    [[nodiscard]] std::string toString() const {
        // deduplicate TargetEntries which are targeting the same property of different blocks
        std::vector<std::pair<std::string /* comma separated list of block names */, std::string /* property */>> groups;
        for (const TargetEntry& entry : _entries) {
            const auto sameProperty = std::ranges::find_if(groups, [&entry](const auto& group) { return group.second == entry.propertyName && group.first != "*"; });
            if (entry.isGlob() || sameProperty == groups.end()) {
                groups.emplace_back(entry.isGlob() ? "*" : entry.blockTarget, entry.propertyName);
            } else {
                sameProperty->first += ',' + entry.blockTarget;
            }
        }
        return groups | std::views::transform([](const auto& group) { return std::format("{}:{}", group.first, group.second); }) | std::views::join_with(';') | std::ranges::to<std::string>();
    }

    [[nodiscard]] std::span<const TargetEntry> entries() const { return _entries; }

    [[nodiscard]] bool contains(const TargetEntry& maybeContained) const { return std::ranges::contains(_entries, maybeContained); }

    /// the relationship of the entries to the given block: specific, else TargetingViaGlob, else NotTargeting
    [[nodiscard]] TargetRelationship relationshipToTarget(std::string_view specificBlockName, std::string_view blockPropertyName) const {
        using enum TargetRelationship;
        TargetRelationship strongestRelationship = NotTargeting;
        for (const TargetEntry& entry : _entries) {
            switch (entry.relationshipToTarget(specificBlockName, blockPropertyName)) {
            case TargetingSpecifically: return TargetingSpecifically;
            case TargetingViaGlob: strongestRelationship = TargetingViaGlob; break;
            case NotTargeting: break;
            }
        }
        return strongestRelationship;
    }

    void addTarget(TargetEntry entry) {
        if (!contains(entry)) {
            _entries.push_back(std::move(entry));
        }
    }

    void removeTarget(const TargetEntry& maybeContained) { std::erase(_entries, maybeContained); }
};

/// these units on a std::uint32_t make the editor show a colour picker
inline constexpr std::array<std::string_view, 2> kColorUnits{"Color", "RGB"};

[[nodiscard]] inline bool isColorUnit(std::string_view unit) { return std::ranges::contains(kColorUnits, unit); }

/// whether `typeName` and `unit` are listed in `compatibleTypeMap`, of the form "float64;float32;unit:Hz;unit:kHz";
/// no types listed allows any type, no units any unit
[[nodiscard]] inline bool isCompatibleType(std::string_view compatibleTypeMap, std::string_view typeName, std::string_view unit = {}) {
    constexpr std::string_view kUnitPrefix = "unit:";

    std::vector<std::string> types;
    std::vector<std::string> units;
    for (const auto entryRange : compatibleTypeMap | std::views::split(';')) {
        std::string entry(digitizer::utils::trim_whitespace(std::string_view(entryRange.begin(), entryRange.end())));
        if (entry.starts_with(kUnitPrefix)) {
            units.emplace_back(digitizer::utils::trim_whitespace(std::string_view(entry).substr(kUnitPrefix.size())));
        } else if (!entry.empty()) {
            types.push_back(std::move(entry));
        }
    }

    const bool typeMatches = types.empty() || std::ranges::any_of(types, [typeName](const std::string& type) { return type == "*" || type == typeName; });
    const bool unitMatches = units.empty() || std::ranges::contains(units, unit);
    return typeMatches && unitMatches;
}

} // namespace gr::od

#endif
