#include "SvgLayout.hpp"

#include <lunasvg.h>
#include <magic_enum.hpp>
#include <stdex/trim.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <ranges>
#include <set>
#include <utility>

namespace gr::od::layout {

using namespace detail;

namespace {

constexpr std::string_view kDataPrefix = "data-";
constexpr std::string_view kWhitespace = " \t\r\n";

constexpr std::array<std::string_view, 12UZ> kDataTagKeys{
    "display-mode",
    "grid-rows",
    "grid-columns",
    "h-size",
    "v-size",
    "align-in",
    "aspect-ratio",
    "display-conditions",
    "widget",
    "fill-color",
    "text-color",
    "statusbar",
};

[[nodiscard]] std::string_view attributeValue(const Attributes& attributes, std::string_view name) {
    const auto found = std::ranges::find(attributes, name, &Attributes::value_type::first);
    return found == attributes.end() ? std::string_view{} : found->second;
}

[[nodiscard]] bool hasLayoutDataTag(const Attributes& attributes) {
    return std::ranges::any_of(attributes, [](const auto& attribute) { return attribute.first.starts_with(kDataPrefix) && std::ranges::contains(kDataTagKeys, attribute.first.substr(kDataPrefix.size())); });
}

[[nodiscard]] std::vector<std::string_view> trimmedItemsOfCommaSeparatedList(std::string_view list) {
    return list | std::views::split(',') | std::views::transform([](auto item) { return digitizer::utils::trimWhitespace(std::string_view{item.begin(), item.end()}); }) | std::ranges::to<std::vector>();
}

/// reads the `data-*` attributes of one element into its layout node, warning about invalid values
struct DataAttributeReader {
    std::string_view          elementName;
    std::size_t               line = 0UZ;
    std::vector<std::string>& warnings;

    void warn(std::string_view attribute, std::string_view value, std::string_view problem) const { warnings.push_back(std::format("line {}, <{}>: {}=\"{}\" {}", line, elementName, attribute, value, problem)); }

    [[nodiscard]] LayoutSize layoutSize(std::string_view attribute, std::string_view text) const {
        if (const std::optional<LayoutSize> size = parseLayoutSize(text)) {
            return *size;
        }
        warn(attribute, text, "is not content, auto, <N>px or <N>%, using content");
        return LayoutSize{};
    }

    [[nodiscard]] std::vector<LayoutSize> layoutSizeList(std::string_view attribute, std::string_view list) const {
        return trimmedItemsOfCommaSeparatedList(list) | std::views::transform([this, attribute](std::string_view item) { return layoutSize(attribute, item); }) | std::ranges::to<std::vector>();
    }

    template<typename TEnum>
    [[nodiscard]] TEnum enumValue(std::string_view attribute, std::string_view text, TEnum fallback) const {
        if (const std::optional<TEnum> value = magic_enum::enum_cast<TEnum>(kebabToPascalCase(text))) {
            return *value;
        }
        warn(attribute, text, "is not a known value, using the default");
        return fallback;
    }

    void readDataAttribute(LayoutNode& node, std::string_view attribute, std::string_view valueAsWritten) const {
        const std::string_view key   = attribute.substr(kDataPrefix.size());
        const std::string_view value = digitizer::utils::trimWhitespace(valueAsWritten);
        if (key == "display-mode") {
            node.displayMode = enumValue(attribute, value, DisplayMode::None);
        } else if (key == "grid-rows") {
            node.gridRows = layoutSizeList(attribute, value);
        } else if (key == "grid-columns") {
            node.gridColumns = layoutSizeList(attribute, value);
        } else if (key == "h-size") {
            node.horizontalSize = layoutSize(attribute, value);
        } else if (key == "v-size") {
            node.verticalSize = layoutSize(attribute, value);
        } else if (key == "align-in") {
            node.alignIn = enumValue(attribute, value, AlignIn::Cell);
        } else if (key == "aspect-ratio") {
            node.aspectRatio = enumValue(attribute, value, AspectRatio::Free);
        } else if (key == "display-conditions") {
            node.displayConditions = parseDisplayConditionsList(value);
        } else if (key == "widget") {
            node.widget = value;
        } else if (key == "fill-color") {
            node.fillColor = value;
        } else if (key == "text-color") {
            node.textColor = value;
        } else if (key == "statusbar") {
            node.isStatusBar = true;
        }
    }
};

[[nodiscard]] std::size_t lineOfOffset(std::string_view text, std::size_t offset) { return static_cast<std::size_t>(std::ranges::count(text.substr(0UZ, offset), '\n')) + 1UZ; }

/// an id that no element of the text has, different for each node index
[[nodiscard]] std::string generatedIdOfNode(std::size_t nodeIndex, const std::set<std::string_view, std::less<>>& usedIds) {
    std::string id = std::format("layout-node-{}", nodeIndex);
    while (usedIds.contains(id)) {
        id += '_';
    }
    return id;
}

[[nodiscard]] std::optional<std::size_t> nearestLayoutElementAncestor(const std::vector<SvgElement>& elements, const std::vector<bool>& isLayoutElement, std::size_t element) {
    std::optional<std::size_t> ancestor = elements[element].parent;
    while (ancestor && !isLayoutElement[*ancestor]) {
        ancestor = elements[*ancestor].parent;
    }
    return ancestor;
}

} // namespace

namespace detail {

std::size_t findEndOfSvgTag(std::string_view source, std::size_t offsetOfTag) {
    char quote = '\0';
    for (std::size_t at = offsetOfTag; at < source.size(); ++at) {
        const char character = source[at];
        if (quote == '\0' && character == '>') {
            return at;
        }
        if (quote == '\0' && (character == '"' || character == '\'')) {
            quote = character;
        } else if (character == quote) {
            quote = '\0';
        }
    }
    return std::string_view::npos;
}

std::vector<SvgElement> parseSvgElements(std::string_view source) {
    std::vector<SvgElement>  elements;
    std::vector<std::size_t> openElements;
    for (std::size_t at = source.find('<'); at != std::string_view::npos; at = source.find('<', at + 1UZ)) {
        const std::string_view rest = source.substr(at);
        if (rest.starts_with("<!") || rest.starts_with("<?")) {
            at = source.find(rest.starts_with("<!--") ? "-->" : ">", at);
            if (at == std::string_view::npos) {
                break;
            }
            continue;
        }
        const std::size_t tagEnd = findEndOfSvgTag(source, at);
        if (tagEnd == std::string_view::npos) {
            break;
        }
        if (rest[1] == '/') {
            if (!openElements.empty()) {
                openElements.pop_back();
            }
        } else {
            const std::string_view startTag = source.substr(at + 1UZ, tagEnd - at - 1UZ);
            elements.push_back(SvgElement{.name = startTag.substr(0UZ, startTag.find_first_of(" \t\r\n/")), .startTag = startTag, .offsetOfStartTag = at, .parent = openElements.empty() ? std::nullopt : std::optional(openElements.back())});
            if (!startTag.ends_with('/')) {
                openElements.push_back(elements.size() - 1UZ);
            }
        }
        at = tagEnd;
    }
    return elements;
}

Attributes parseAttributesFromStartTag(std::string_view startTag) {
    Attributes  attributes;
    std::size_t at = startTag.find_first_of(kWhitespace);
    while (at != std::string_view::npos) {
        const std::size_t nameStart = startTag.find_first_not_of(" \t\r\n/", at);
        const std::size_t equals    = startTag.find('=', nameStart);
        if (nameStart == std::string_view::npos || equals == std::string_view::npos) {
            break;
        }
        const std::size_t open = startTag.find_first_of("\"'", equals);
        if (open == std::string_view::npos) {
            break;
        }
        const std::size_t close = startTag.find(startTag[open], open + 1UZ);
        if (close == std::string_view::npos) {
            break;
        }
        attributes.emplace_back(digitizer::utils::trimWhitespace(startTag.substr(nameStart, equals - nameStart)), startTag.substr(open + 1UZ, close - open - 1UZ));
        at = close + 1UZ;
    }
    return attributes;
}

std::optional<LayoutSize> parseLayoutSize(std::string_view text) {
    if (text == "content") {
        return LayoutSize{.kind = LayoutSize::Kind::Content, .value = 0.f};
    }
    if (text == "auto") {
        return LayoutSize{.kind = LayoutSize::Kind::Auto, .value = 0.f};
    }
    float value                    = 0.f;
    const auto [numberEnd, status] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (status != std::errc{} || !std::isfinite(value) || value < 0.f) {
        return std::nullopt;
    }
    const std::string_view unit{numberEnd, text.data() + text.size()};
    if (unit == "px") {
        return LayoutSize{.kind = LayoutSize::Kind::Pixels, .value = value};
    }
    if (unit == "%") {
        return LayoutSize{.kind = LayoutSize::Kind::Percent, .value = value};
    }
    return std::nullopt;
}

std::string kebabToPascalCase(std::string_view kebab) {
    std::string pascal;
    bool        isWordStart = true;
    for (const char character : kebab) {
        if (character == '-') {
            isWordStart = true;
            continue;
        }
        pascal += isWordStart ? static_cast<char>(std::toupper(static_cast<unsigned char>(character))) : character;
        isWordStart = false;
    }
    return pascal;
}

std::vector<DisplayCondition> parseDisplayConditionsList(std::string_view list) {
    return trimmedItemsOfCommaSeparatedList(list) | std::views::transform([](std::string_view item) {
        const bool negated = item.starts_with('!');
        return DisplayCondition{.name = std::string{negated ? item.substr(1UZ) : item}, .negated = negated};
    }) | std::ranges::to<std::vector>();
}

} // namespace detail

std::expected<SvgLayout, std::string> parseSvgLayout(std::string_view svgText) {
    // lunasvg drops unknown attributes and has no traversal, so the tree and the data-* attributes are read from the text
    const std::vector<SvgElement>                 elements            = parseSvgElements(svgText);
    const std::vector<Attributes>                 attributesOfElement = elements | std::views::transform([](const SvgElement& element) { return parseAttributesFromStartTag(element.startTag); }) | std::ranges::to<std::vector>();
    const std::vector<bool>                       isLayoutElement     = attributesOfElement | std::views::transform(&hasLayoutDataTag) | std::ranges::to<std::vector>();
    const std::set<std::string_view, std::less<>> usedIds             = attributesOfElement | std::views::transform([](const Attributes& attributes) { return attributeValue(attributes, "id"); }) | std::ranges::to<std::set<std::string_view, std::less<>>>();

    SvgLayout                               layout;
    std::vector<std::optional<std::size_t>> nodeOfElement(elements.size());
    for (std::size_t element = 0UZ; element < elements.size(); ++element) {
        if (!isLayoutElement[element]) {
            continue;
        }
        const std::size_t                line     = lineOfOffset(svgText, elements[element].offsetOfStartTag);
        const std::optional<std::size_t> ancestor = nearestLayoutElementAncestor(elements, isLayoutElement, element);
        if (!ancestor && !layout.nodes.empty()) {
            layout.warnings.push_back(std::format("line {}, <{}>: outside of the root layout node, ignoring it", line, elements[element].name));
            continue;
        }
        if (ancestor && !nodeOfElement[*ancestor]) {
            continue; // inside an element that is ignored already
        }
        const std::optional<std::size_t> parent = ancestor ? nodeOfElement[*ancestor] : std::nullopt;
        if (parent && !layout.nodes[*parent].widget.empty()) {
            layout.warnings.push_back(std::format("line {}, <{}>: inside the widget \"{}\", which cannot have children, ignoring it", line, elements[element].name, layout.nodes[*parent].widget));
            continue;
        }

        LayoutNode node;
        node.id     = attributeValue(attributesOfElement[element], "id");
        node.parent = parent;
        const DataAttributeReader reader{.elementName = elements[element].name, .line = line, .warnings = layout.warnings};
        for (const auto& [attribute, value] : attributesOfElement[element]) {
            if (attribute.starts_with(kDataPrefix)) {
                reader.readDataAttribute(node, attribute, value);
            }
        }
        if (node.id.empty()) {
            node.id = generatedIdOfNode(layout.nodes.size(), usedIds);
        }
        nodeOfElement[element] = layout.nodes.size();
        if (parent) {
            layout.nodes[*parent].children.push_back(layout.nodes.size());
        }
        layout.nodes.push_back(std::move(node));
    }

    for (LayoutNode& node : layout.nodes) {
        if (node.children.empty()) {
            continue;
        }
        if (!node.fillColor.empty()) {
            layout.warnings.push_back(std::format("layout node \"{}\" has children, so its data-fill-color is ignored, a stack can put a decoration behind them", node.id));
            node.fillColor.clear();
        }
        if (node.displayMode == DisplayMode::None) {
            layout.warnings.push_back(std::format("layout node \"{}\" has children but no data-display-mode, stacking them", node.id));
            node.displayMode = DisplayMode::Stack;
        }
    }

    // lunasvg finds elements only by their id
    std::string textWithIds{svgText};
    for (std::size_t element = elements.size(); element-- > 0UZ;) {
        if (nodeOfElement[element] && attributeValue(attributesOfElement[element], "id").empty()) {
            textWithIds.insert(elements[element].offsetOfStartTag + 1UZ + elements[element].name.size(), std::format(" id=\"{}\"", layout.nodes[*nodeOfElement[element]].id));
        }
    }
    layout.document = lunasvg::Document::loadFromData(textWithIds);
    if (layout.document == nullptr) {
        return std::unexpected(std::string{"the text is not an SVG document"});
    }
    if (layout.nodes.empty()) {
        return std::unexpected(std::string{"the SVG document has no layout node: no element has a layout data tag"});
    }
    return layout;
}

NodeIsDisplayedBools resolveDisplayedNodes(const SvgLayout& layout, const LayoutConditions& conditions) {
    NodeIsDisplayedBools                    result{.isDisplayed = std::vector<bool>(layout.nodes.size(), false), .warnings = {}};
    std::set<std::string_view, std::less<>> displayedWidgets;
    for (std::size_t nodeIndex = 0UZ; nodeIndex < layout.nodes.size(); ++nodeIndex) {
        const LayoutNode& node           = layout.nodes[nodeIndex];
        bool              conditionsHold = true;
        for (const DisplayCondition& condition : node.displayConditions) {
            const auto found = conditions.find(condition.name);
            if (found == conditions.end()) {
                result.warnings.push_back(std::format("layout node \"{}\": the display condition \"{}\" is unknown, so it is false", node.id, condition.name));
            }
            conditionsHold = conditionsHold && (found != conditions.end() && found->second) != condition.negated;
        }
        const bool parentDisplayed = !node.parent || result.isDisplayed[*node.parent];
        if (!parentDisplayed || !conditionsHold) {
            continue;
        }
        if (!node.widget.empty() && !displayedWidgets.insert(node.widget).second) {
            result.warnings.push_back(std::format("layout node \"{}\": the widget \"{}\" is displayed by an earlier node already, ignoring it", node.id, node.widget));
            continue;
        }
        result.isDisplayed[nodeIndex] = true;
    }
    return result;
}

} // namespace gr::od::layout
