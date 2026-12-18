#include "SvgLayout.hpp"

#include <gnuradio-4.0/meta/reflection.hpp>
#include <lunasvg.h>
#include <stdex/trim.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <ranges>
#include <set>
#include <span>
#include <utility>

namespace gr::od::layout {

using namespace detail;

namespace {

constexpr std::string_view kDataPrefix = "data-";
constexpr std::string_view kWhitespace = " \t\r\n";

constexpr std::array<std::string_view, 5UZ> kPlainRectAttributes{"id", "x", "y", "width", "height"};
constexpr std::array<std::string_view, 9UZ> kPlainRectAncestorAttributes{"id", "class", "x", "y", "width", "height", "viewBox", "version", "preserveAspectRatio"};

[[nodiscard]] std::string_view attributeValue(const Attributes& attributes, std::string_view name) {
    const auto found = std::ranges::find(attributes, name, &Attributes::value_type::first);
    return found == attributes.end() ? std::string_view{} : found->second;
}

[[nodiscard]] std::vector<std::string_view> trimmedItemsOfCommaSeparatedList(std::string_view list) {
    return list | std::views::split(',') | std::views::transform([](auto item) { return digitizer::utils::trim_whitespace(std::string_view{item.begin(), item.end()}); }) | std::ranges::to<std::vector>();
}

[[nodiscard]] std::string locationOf(const SvgElement& element) { return std::format("line {}, <{}>", element.line, element.name); }

[[nodiscard]] std::string_view localNameOf(std::string_view qualifiedName) { return qualifiedName.substr(qualifiedName.rfind(':') + 1UZ); }

[[nodiscard]] std::string_view hrefOf(const Attributes& attributes) {
    const auto found = std::ranges::find_if(attributes, [](const auto& attribute) { return localNameOf(attribute.first) == "href"; });
    return found == attributes.end() ? std::string_view{} : digitizer::utils::trim_whitespace(found->second);
}

[[nodiscard]] bool isInSubtreeOf(std::span<const SvgElement> elements, std::size_t element, std::size_t subtreeRoot) {
    for (std::optional<std::size_t> ancestor = element; ancestor; ancestor = elements[*ancestor].parent) {
        if (*ancestor == subtreeRoot) {
            return true;
        }
    }
    return false;
}

struct DataAttributeReader {
    const SvgElement&         element;
    std::vector<std::string>& warnings;

    void warn(std::string_view attribute, std::string_view value, std::string_view problem) const { warnings.push_back(std::format("{}: {}=\"{}\" {}", locationOf(element), attribute, value, problem)); }

    [[nodiscard]] LayoutSize layoutSize(std::string_view attribute, std::string_view text) const {
        if (const std::optional<LayoutSize> size = parseLayoutSize(text)) {
            return *size;
        }
        warn(attribute, text, std::format("is not content, auto, <N>px or <N>% with N up to {}, using content", kMaxLayoutPixels));
        return LayoutSize{};
    }

    [[nodiscard]] std::vector<LayoutSize> layoutSizeList(std::string_view attribute, std::string_view list) const {
        return trimmedItemsOfCommaSeparatedList(list) | std::views::transform([this, attribute](std::string_view item) { return layoutSize(attribute, item); }) | std::ranges::to<std::vector>();
    }

    template<typename TEnum>
    [[nodiscard]] TEnum enumValue(std::string_view attribute, std::string_view text, TEnum fallback) const {
        if (const std::optional<TEnum> value = gr::meta::parseEnum<TEnum>(text)) {
            return *value;
        }
        warn(attribute, text, "is not a known value, using the default");
        return fallback;
    }
};

struct DataAttribute {
    std::string_view key;
    void (*read)(const DataAttributeReader& reader, LayoutNode& node, std::string_view attribute, std::string_view value);
};

constexpr std::array kDataAttributes{
    DataAttribute{"display-mode", [](const DataAttributeReader& reader, LayoutNode& node, std::string_view attribute, std::string_view value) { node.displayMode = reader.enumValue(attribute, value, DisplayMode::none); }},
    DataAttribute{"grid-rows", [](const DataAttributeReader& reader, LayoutNode& node, std::string_view attribute, std::string_view value) { node.gridRows = reader.layoutSizeList(attribute, value); }},
    DataAttribute{"grid-columns", [](const DataAttributeReader& reader, LayoutNode& node, std::string_view attribute, std::string_view value) { node.gridColumns = reader.layoutSizeList(attribute, value); }},
    DataAttribute{"h-size", [](const DataAttributeReader& reader, LayoutNode& node, std::string_view attribute, std::string_view value) { node.horizontalSize = reader.layoutSize(attribute, value); }},
    DataAttribute{"v-size", [](const DataAttributeReader& reader, LayoutNode& node, std::string_view attribute, std::string_view value) { node.verticalSize = reader.layoutSize(attribute, value); }},
    DataAttribute{"align-in", [](const DataAttributeReader& reader, LayoutNode& node, std::string_view attribute, std::string_view value) { node.alignIn = reader.enumValue(attribute, value, AlignIn::cell); }},
    DataAttribute{"aspect-ratio", [](const DataAttributeReader& reader, LayoutNode& node, std::string_view attribute, std::string_view value) { node.aspectRatio = reader.enumValue(attribute, value, AspectRatio::free); }},
    DataAttribute{"display-conditions", [](const DataAttributeReader&, LayoutNode& node, std::string_view, std::string_view value) { node.displayConditions = parseDisplayConditionsList(value); }},
    DataAttribute{"widget", [](const DataAttributeReader&, LayoutNode& node, std::string_view, std::string_view value) { node.widget = value; }},
    DataAttribute{"fill-color", [](const DataAttributeReader&, LayoutNode& node, std::string_view, std::string_view value) { node.fillColor = value; }},
    DataAttribute{"text-color", [](const DataAttributeReader&, LayoutNode& node, std::string_view, std::string_view value) { node.textColor = value; }},
    DataAttribute{"statusbar", [](const DataAttributeReader&, LayoutNode& node, std::string_view, std::string_view) { node.isStatusBar = true; }},
};

[[nodiscard]] const DataAttribute* dataAttributeOfName(std::string_view attribute) {
    if (!attribute.starts_with(kDataPrefix)) {
        return nullptr;
    }
    const auto found = std::ranges::find(kDataAttributes, attribute.substr(kDataPrefix.size()), &DataAttribute::key);
    return found == kDataAttributes.end() ? nullptr : std::to_address(found);
}

[[nodiscard]] bool hasLayoutDataTag(const Attributes& attributes) {
    return std::ranges::any_of(attributes, [](const auto& attribute) { return dataAttributeOfName(attribute.first) != nullptr; });
}

[[nodiscard]] std::string generatedIdOfNode(std::size_t nodeIndex, const std::map<std::string_view, std::size_t, std::less<>>& idCounts) {
    std::string id = std::format("layout-node-{}", nodeIndex);
    while (idCounts.contains(id)) {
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

[[nodiscard]] std::optional<float> numberOfAttribute(const Attributes& attributes, std::string_view name) {
    const std::string_view text  = digitizer::utils::trim_whitespace(attributeValue(attributes, name));
    float                  value = 0.f;
    if (text.empty() || std::from_chars(text.data(), text.data() + text.size(), value).ec != std::errc{}) {
        return std::nullopt;
    }
    return value;
}

[[nodiscard]] bool isPositiveNumber(std::optional<float> number) { return number && std::isfinite(*number) && *number > 0.f; }

[[nodiscard]] bool isPlainRectElement(const std::vector<SvgElement>& elements, const std::vector<Attributes>& attributesOfElement, std::size_t element) {
    const Attributes& attributes = attributesOfElement[element];
    if (elements[element].name != "rect" || !isPositiveNumber(numberOfAttribute(attributes, "width")) || !isPositiveNumber(numberOfAttribute(attributes, "height"))) {
        return false;
    }
    if (!std::ranges::all_of(attributes, [](const auto& attribute) { return attribute.first.starts_with(kDataPrefix) || std::ranges::contains(kPlainRectAttributes, attribute.first); })) {
        return false;
    }
    for (std::optional<std::size_t> ancestor = elements[element].parent; ancestor; ancestor = elements[*ancestor].parent) {
        if (!std::ranges::all_of(attributesOfElement[*ancestor], [](const auto& attribute) { return attribute.first.starts_with(kDataPrefix) || attribute.first.starts_with("xmlns") || attribute.first.contains(':') || std::ranges::contains(kPlainRectAncestorAttributes, attribute.first); })) {
            return false;
        }
    }
    return true;
}

constexpr std::array<std::string_view, 4UZ> kSolvedSizeAttributes{"data-h-size", "data-v-size", "data-aspect-ratio", "data-align-in"};

[[nodiscard]] bool isStretchBand(const Attributes& attributes) { return std::ranges::contains(attributes, std::string_view{"data-stretch"}, &Attributes::value_type::first); }

[[nodiscard]] bool isDrawing(const std::vector<Attributes>& attributesOfElement) { return std::ranges::any_of(attributesOfElement, &isStretchBand); }

[[nodiscard]] std::vector<StretchBand> validBands(std::vector<StretchBand> bands, float drawnLength, char axis, std::vector<std::string>& warnings) {
    for (StretchBand& band : bands) {
        band.from = std::clamp(band.from, 0.f, drawnLength);
        band.to   = std::clamp(band.to, 0.f, drawnLength);
    }
    std::ranges::sort(bands, {}, &StretchBand::from);
    std::vector<StretchBand> valid;
    for (const StretchBand& band : bands) {
        if (band.to <= band.from || (!valid.empty() && band.from < valid.back().to)) {
            warnings.push_back(std::format("the stretch band along {} from {} to {} is empty or overlaps another, ignoring it", axis, band.from, band.to));
            continue;
        }
        valid.push_back(band);
    }
    return valid;
}

[[nodiscard]] ImRect rectOfBox(const lunasvg::Box& box) { return ImRect{box.x, box.y, box.x + box.w, box.y + box.h}; }

struct DrawingElements {
    const std::vector<SvgElement>&                 elements;
    const std::vector<Attributes>&                 attributesOfElement;
    const std::vector<std::optional<std::size_t>>& nodeOfElement;
    const std::vector<std::string>&                idOfElement;

    [[nodiscard]] std::string location(std::size_t element) const { return locationOf(elements[element]); }

    /// a region lies in its x, y, width and height, which the transforms of its ancestors apply to, anything else where it is drawn
    [[nodiscard]] ImRect drawnRectOfElement(const lunasvg::Document& document, std::size_t element, bool isRegion, std::vector<std::string>& warnings) const {
        const lunasvg::Element drawn = document.getElementById(idOfElement[element]);
        if (!isRegion) {
            return rectOfBox(drawn.getGlobalBoundingBox());
        }
        const Attributes&          attributes = attributesOfElement[element];
        const std::optional<float> x = numberOfAttribute(attributes, "x"), y = numberOfAttribute(attributes, "y"), width = numberOfAttribute(attributes, "width"), height = numberOfAttribute(attributes, "height");
        if (!width || !height) {
            warnings.push_back(std::format("{}: a region of the drawing needs a width and a height, taking where it is drawn", location(element)));
            return rectOfBox(drawn.getGlobalBoundingBox());
        }
        return rectOfBox(lunasvg::Box(x.value_or(0.f), y.value_or(0.f), *width, *height).transformed(drawn.parentElement().getGlobalMatrix()));
    }

    void completeDrawing(SvgLayout& layout, std::string source) const {
        auto drawing  = std::make_shared<Drawing>();
        drawing->size = ImVec2{layout.document->width(), layout.document->height()};
        std::array<std::vector<StretchBand>, 2UZ> bands;
        for (std::size_t element = 0UZ; element < elements.size(); ++element) {
            const Attributes& attributes = attributesOfElement[element];
            if (isStretchBand(attributes)) {
                const ImRect           drawn   = rectOfBox(layout.document->getElementById(idOfElement[element]).getGlobalBoundingBox());
                const std::string_view stretch = digitizer::utils::trim_whitespace(attributeValue(attributes, "data-stretch"));
                float                  share   = -1.f;
                if (const std::string_view shareText = attributeValue(attributes, "data-share"); !shareText.empty()) {
                    if (const std::optional<LayoutSize> size = parseLayoutSize(shareText); size && size->kind == LayoutSize::Kind::Percent) {
                        share = size->value / 100.f;
                    } else {
                        layout.warnings.push_back(std::format("{}: data-share=\"{}\" is not <N>%, sharing by drawn length", location(element), shareText));
                    }
                }
                if (stretch != "x" && stretch != "y" && stretch != "xy") {
                    layout.warnings.push_back(std::format("{}: data-stretch=\"{}\" is not x, y or xy, ignoring it", location(element), stretch));
                }
                if (stretch.contains('x')) {
                    bands[indexOfAxis(ImGuiAxis_X)].push_back(StretchBand{.from = drawn.Min.x, .to = drawn.Max.x, .share = share});
                }
                if (stretch.contains('y')) {
                    bands[indexOfAxis(ImGuiAxis_Y)].push_back(StretchBand{.from = drawn.Min.y, .to = drawn.Max.y, .share = share});
                }
                drawing->bandAndAreaIds.push_back(idOfElement[element]);
                continue;
            }
            if (!nodeOfElement[element] || !detail::liesWhereDrawn(layout.nodes, *nodeOfElement[element])) {
                continue;
            }
            for (const std::string_view attribute : kSolvedSizeAttributes) {
                if (std::ranges::contains(attributes, attribute, &Attributes::value_type::first)) {
                    layout.warnings.push_back(std::format("{}: {} has no meaning on an element of the drawing, which lies where it is drawn", location(element), attribute));
                }
            }
            LayoutNode& node     = layout.nodes[*nodeOfElement[element]];
            const bool  isRegion = node.displayMode != DisplayMode::none;
            node.drawnRect       = drawnRectOfElement(*layout.document, element, isRegion, layout.warnings);
            node.isPartOfDrawing = !isRegion && node.widget.empty();
            if (!node.isPartOfDrawing) {
                drawing->bandAndAreaIds.push_back(node.id);
            }
        }
        drawing->bands[indexOfAxis(ImGuiAxis_X)] = validBands(std::move(bands[indexOfAxis(ImGuiAxis_X)]), drawing->size.x, 'x', layout.warnings);
        drawing->bands[indexOfAxis(ImGuiAxis_Y)] = validBands(std::move(bands[indexOfAxis(ImGuiAxis_Y)]), drawing->size.y, 'y', layout.warnings);
        drawing->source                          = std::move(source);
        layout.drawing                           = std::move(drawing);
    }
};

} // namespace

namespace detail {

bool liesWhereDrawn(std::span<const LayoutNode> nodes, std::size_t node) {
    for (std::optional<std::size_t> parent = nodes[node].parent; parent; parent = nodes[*parent].parent) {
        if (*parent == 0UZ) {
            return true;
        }
        if (nodes[*parent].displayMode != DisplayMode::none) {
            return false;
        }
    }
    return false;
}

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
    std::size_t              line          = 1UZ;
    std::size_t              lineCountedTo = 0UZ;
    for (std::size_t at = source.find('<'); at != std::string_view::npos; at = source.find('<', at + 1UZ)) {
        const std::string_view rest = source.substr(at);
        if (rest.starts_with("<!") || rest.starts_with("<?")) {
            const std::string_view terminator = rest.starts_with("<!--") ? "-->" : rest.starts_with("<![CDATA[") ? "]]>" : ">";
            at                                = source.find(terminator, at);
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
                elements[openElements.back()].offsetAfterEnd = tagEnd + 1UZ;
                openElements.pop_back();
            }
        } else {
            const std::string_view startTag  = source.substr(at + 1UZ, tagEnd - at - 1UZ);
            const bool             hasEndTag = !startTag.ends_with('/');
            line += static_cast<std::size_t>(std::ranges::count(source.substr(lineCountedTo, at - lineCountedTo), '\n'));
            lineCountedTo = at;
            elements.push_back(SvgElement{.name = startTag.substr(0UZ, startTag.find_first_of(" \t\r\n/")), .startTag = startTag, .offsetOfStartTag = at, .line = line, .parent = openElements.empty() ? std::nullopt : std::optional(openElements.back()), .depth = openElements.size(), .offsetAfterEnd = hasEndTag ? std::string_view::npos : tagEnd + 1UZ});
            if (hasEndTag) {
                openElements.push_back(elements.size() - 1UZ);
            }
        }
        at = tagEnd;
    }
    return elements;
}

std::optional<std::string> unsafeContentOfSvgElements(std::span<const SvgElement> elements) {
    if (elements.size() > kMaxSvgElements) {
        return std::format("the SVG document has more than {} elements", kMaxSvgElements);
    }
    const std::vector<Attributes> attributesOfElement = elements | std::views::transform([](const SvgElement& element) { return parseAttributesFromStartTag(element.startTag); }) | std::ranges::to<std::vector>();
    std::vector<std::size_t>      uses;
    for (std::size_t element = 0UZ; element < elements.size(); ++element) {
        if (localNameOf(elements[element].name) == "image") {
            return std::format("{}: an image would be read from outside of the document", locationOf(elements[element]));
        }
        if (const std::string_view href = hrefOf(attributesOfElement[element]); !href.empty() && !href.starts_with('#')) {
            return std::format("{}: href=\"{}\" refers outside of the document", locationOf(elements[element]), href);
        }
        if (localNameOf(elements[element].name) == "use") {
            uses.push_back(element);
        }
    }
    if (uses.size() > kMaxSvgUseElements) {
        return std::format("the SVG document has more than {} <use> elements", kMaxSvgUseElements);
    }
    // each nested <use> would multiply the copies of what the outer one copies
    for (const std::size_t use : uses) {
        const std::string_view href   = hrefOf(attributesOfElement[use]);
        const auto             target = std::ranges::find(attributesOfElement, href.substr(std::min(href.size(), 1UZ)), [](const Attributes& attributes) { return attributeValue(attributes, "id"); });
        if (href.empty() || target == attributesOfElement.end()) {
            continue;
        }
        const auto targetIndex = static_cast<std::size_t>(std::distance(attributesOfElement.begin(), target));
        if (std::ranges::any_of(uses, [&elements, targetIndex](std::size_t other) { return isInSubtreeOf(elements, other, targetIndex); })) {
            return std::format("{}: copies a <use>, which a layout must not nest", locationOf(elements[use]));
        }
    }
    return std::nullopt;
}

std::expected<std::string, std::string> svgDocumentOfElementWithId(std::string_view source, std::string_view id) {
    const std::vector<SvgElement> elements = parseSvgElements(source);
    const auto                    found    = std::ranges::find_if(elements, [id](const SvgElement& element) { return attributeValue(parseAttributesFromStartTag(element.startTag), "id") == id; });
    if (found == elements.end() || found->name != "svg" || found->offsetAfterEnd == std::string_view::npos || found->startTag.ends_with('/')) {
        return std::unexpected(std::format("the document has no <svg id=\"{}\"> with contents", id));
    }
    const auto  textOf = [source](const SvgElement& element) { return source.substr(element.offsetOfStartTag, element.offsetAfterEnd - element.offsetOfStartTag); };
    std::string document{textOf(*found)};
    std::string shared;
    for (const SvgElement& element : elements) {
        // those of the root are in the document already when the root is the layout
        if (found->depth > 0UZ && element.depth == 1UZ && (element.name == "style" || element.name == "defs") && element.offsetAfterEnd != std::string_view::npos && &element != std::to_address(found)) {
            shared += textOf(element);
        }
    }
    document.insert(found->startTag.size() + 2UZ, shared);
    if (!std::ranges::contains(parseAttributesFromStartTag(found->startTag), std::string_view{"xmlns"}, &Attributes::value_type::first)) {
        document.insert(4UZ, R"( xmlns="http://www.w3.org/2000/svg")");
    }
    return document;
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
        attributes.emplace_back(digitizer::utils::trim_whitespace(startTag.substr(nameStart, equals - nameStart)), startTag.substr(open + 1UZ, close - open - 1UZ));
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
    if (status != std::errc{} || !std::isfinite(value) || value < 0.f || value > kMaxLayoutPixels) {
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

std::vector<DisplayCondition> parseDisplayConditionsList(std::string_view list) {
    return trimmedItemsOfCommaSeparatedList(list) | std::views::transform([](std::string_view item) {
        const bool negated = item.starts_with('!');
        return DisplayCondition{.name = std::string{negated ? item.substr(1UZ) : item}, .negated = negated};
    }) | std::ranges::to<std::vector>();
}

} // namespace detail

std::expected<SvgLayout, std::string> parseSvgLayout(std::string_view svgText) {
    // lunasvg drops unknown attributes and has no traversal, so the tree and the data-* attributes are read from the text
    const std::vector<SvgElement> elements = parseSvgElements(svgText);
    if (std::ranges::any_of(elements, [](const SvgElement& element) { return element.depth >= kMaxSvgElementDepth; })) {
        return std::unexpected(std::format("the SVG document nests elements more than {} levels deep", kMaxSvgElementDepth));
    }
    if (const std::optional<std::string> unsafe = detail::unsafeContentOfSvgElements(elements)) {
        return std::unexpected(*unsafe);
    }
    const std::vector<Attributes>                        attributesOfElement = elements | std::views::transform([](const SvgElement& element) { return parseAttributesFromStartTag(element.startTag); }) | std::ranges::to<std::vector>();
    const bool                                           isDrawn             = isDrawing(attributesOfElement);
    const std::vector<bool>                              isLayoutElement     = attributesOfElement | std::views::transform([isDrawn](const Attributes& attributes) { return hasLayoutDataTag(attributes) && !(isDrawn && isStretchBand(attributes)); }) | std::ranges::to<std::vector>();
    const bool                                           hasStyleSheet       = std::ranges::contains(elements, std::string_view{"style"}, &SvgElement::name);
    std::map<std::string_view, std::size_t, std::less<>> idCounts;
    for (const Attributes& attributes : attributesOfElement) {
        if (const std::string_view id = attributeValue(attributes, "id"); !id.empty()) {
            ++idCounts[id];
        }
    }

    SvgLayout layout;
    if (isDrawn) {
        LayoutNode& root = layout.nodes.emplace_back();
        root.id          = "drawing";
        root.displayMode = DisplayMode::stack;
    }
    std::vector<std::optional<std::size_t>> nodeOfElement(elements.size());
    for (std::size_t element = 0UZ; element < elements.size(); ++element) {
        if (!isLayoutElement[element]) {
            continue;
        }
        const std::optional<std::size_t> ancestor = nearestLayoutElementAncestor(elements, isLayoutElement, element);
        if (!ancestor && !layout.nodes.empty() && !isDrawn) {
            layout.warnings.push_back(std::format("{}: outside of the root layout node, ignoring it", locationOf(elements[element])));
            continue;
        }
        if (ancestor && !nodeOfElement[*ancestor]) {
            continue; // inside an element that is ignored already
        }
        const std::optional<std::size_t> parent = ancestor ? nodeOfElement[*ancestor] : isDrawn ? std::optional{0UZ} : std::nullopt;
        if (parent && !layout.nodes[*parent].widget.empty()) {
            layout.warnings.push_back(std::format("{}: inside the widget \"{}\", which cannot have children, ignoring it", locationOf(elements[element]), layout.nodes[*parent].widget));
            continue;
        }

        LayoutNode node;
        node.id          = attributeValue(attributesOfElement[element], "id");
        node.parent      = parent;
        node.isPlainRect = !hasStyleSheet && isPlainRectElement(elements, attributesOfElement, element);
        const DataAttributeReader reader{.element = elements[element], .warnings = layout.warnings};
        for (const auto& [attribute, value] : attributesOfElement[element]) {
            if (const DataAttribute* dataAttribute = dataAttributeOfName(attribute)) {
                dataAttribute->read(reader, node, attribute, digitizer::utils::trim_whitespace(value));
            }
        }
        if (node.id.empty()) {
            node.id = generatedIdOfNode(layout.nodes.size(), idCounts);
        } else if (idCounts.at(node.id) > 1UZ) {
            layout.warnings.push_back(std::format("{}: id=\"{}\" is not unique, its decoration may be drawn from another element", locationOf(elements[element]), node.id));
        }
        nodeOfElement[element] = layout.nodes.size();
        if (parent) {
            layout.nodes[*parent].children.push_back(layout.nodes.size());
        }
        layout.nodes.push_back(std::move(node));
    }

    for (std::size_t index = 0UZ; index < layout.nodes.size(); ++index) {
        LayoutNode& node = layout.nodes[index];
        if (node.children.empty() || (isDrawn && detail::liesWhereDrawn(layout.nodes, index))) {
            continue; // a group of a drawing is drawn as a whole
        }
        if (!node.fillColor.empty()) {
            layout.warnings.push_back(std::format("layout node \"{}\" has children, so its data-fill-color is ignored, a stack can put a decoration behind them", node.id));
            node.fillColor.clear();
        }
        if (node.displayMode == DisplayMode::none) {
            layout.warnings.push_back(std::format("layout node \"{}\" has children but no data-display-mode, stacking them", node.id));
            node.displayMode = DisplayMode::stack;
        }
    }

    // lunasvg finds elements only by their id
    std::vector<std::string> idOfElement(elements.size());
    std::string              textWithIds{svgText};
    for (std::size_t element = elements.size(); element-- > 0UZ;) {
        const std::string_view ownId = attributeValue(attributesOfElement[element], "id");
        if (nodeOfElement[element]) {
            idOfElement[element] = layout.nodes[*nodeOfElement[element]].id;
        } else if (isDrawn && isStretchBand(attributesOfElement[element])) {
            idOfElement[element] = ownId.empty() ? generatedIdOfNode(layout.nodes.size() + element, idCounts) : std::string{ownId};
        }
        if (!idOfElement[element].empty() && ownId.empty()) {
            textWithIds.insert(elements[element].offsetOfStartTag + 1UZ + elements[element].name.size(), std::format(" id=\"{}\"", idOfElement[element]));
        }
    }
    layout.document = lunasvg::Document::loadFromData(textWithIds);
    if (layout.document == nullptr) {
        return std::unexpected(std::string{"the text is not an SVG document"});
    }
    if (layout.nodes.empty()) {
        return std::unexpected(std::string{"the SVG document has no layout node: no element has a layout data tag"});
    }
    if (isDrawn) {
        const DrawingElements drawingElements{.elements = elements, .attributesOfElement = attributesOfElement, .nodeOfElement = nodeOfElement, .idOfElement = idOfElement};
        drawingElements.completeDrawing(layout, std::move(textWithIds));
    }
    if (layout.warnings.size() > kMaxLayoutWarnings) {
        const std::size_t omitted = layout.warnings.size() - kMaxLayoutWarnings;
        layout.warnings.resize(kMaxLayoutWarnings);
        layout.warnings.push_back(std::format("and {} more warnings", omitted));
    }
    return layout;
}

DisplayedNodes resolveDisplayedNodes(const SvgLayout& layout, const LayoutConditions& conditions) {
    DisplayedNodes                          result{.isDisplayed = std::vector<bool>(layout.nodes.size(), false), .warnings = {}};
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
