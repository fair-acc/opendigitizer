#ifndef OPENDIGITIZER_UI_LAYOUT_SVG_LAYOUT_HPP_
#define OPENDIGITIZER_UI_LAYOUT_SVG_LAYOUT_HPP_

#include <imgui.h>
#include <imgui_internal.h>

#include <cstddef>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lunasvg {
class Document;
} // namespace lunasvg

namespace gr::od::layout {

struct LayoutSize {
    enum class Kind {
        Content,
        Auto,
        Pixels,
        Percent,
    };
    Kind  kind  = Kind::Content;
    float value = 0.f; // unused for Content and Auto

    bool operator==(const LayoutSize&) const = default;
};

enum class DisplayMode {
    None, // used for leaf nodes
    Grid,
    Hbox,
    Vbox,
    Stack, // stacked in the Z direction, ie. draw each item on top of the previous
};

enum class AspectRatio { Free, Square };

enum class AlignIn {
    Cell,
    Parent,
};

struct DisplayCondition {
    std::string name;
    bool        negated = false; // e.g. "!compact"

    bool operator==(const DisplayCondition&) const = default;
};

struct LayoutNode {
    std::string                   id;
    std::string                   widget; // name of the opendigitizer widget which should be drawn inside this element
    DisplayMode                   displayMode = DisplayMode::None;
    std::vector<LayoutSize>       gridRows;
    std::vector<LayoutSize>       gridColumns;
    LayoutSize                    horizontalSize;
    LayoutSize                    verticalSize;
    AspectRatio                   aspectRatio = AspectRatio::Free;
    AlignIn                       alignIn     = AlignIn::Cell;
    std::vector<DisplayCondition> displayConditions;
    std::string                   fillColor;
    std::string                   textColor;
    bool                          isStatusBar = false;

    std::optional<std::size_t> parent;
    std::vector<std::size_t>   children;
};

struct SvgLayout {
    std::vector<LayoutNode>                  nodes; // nodes[0] is the root
    std::shared_ptr<const lunasvg::Document> document;
    std::vector<std::string>                 warnings;
};

struct NodeIsDisplayedBools {
    std::vector<bool>        isDisplayed;
    std::vector<std::string> warnings;
};

struct PreferredSize {
    ImVec2 size{};
    /// width/height aspect ratio. only relevant if > 0
    float widthPerHeight = 0.f;
};

using PreferredSizes   = std::map<std::string, PreferredSize, std::less<>>;
using NodeRegionRects  = std::vector<std::optional<ImRect>>;
using LayoutConditions = std::map<std::string, bool, std::less<>>;

[[nodiscard]] std::expected<SvgLayout, std::string> parseSvgLayout(std::string_view svgText);
[[nodiscard]] NodeIsDisplayedBools                  resolveDisplayedNodes(const SvgLayout& layout, const LayoutConditions& conditions);
[[nodiscard]] NodeRegionRects                       resolveLayout(const SvgLayout& layout, const std::vector<bool>& displayed, const ImRect& root, const PreferredSizes& preferredSizes);
[[nodiscard]] ImVec2                                calculateLayoutPreferredSize(const SvgLayout& layout, const std::vector<bool>& displayed, const PreferredSizes& preferredSizes);

namespace detail {

struct SvgElement {
    std::string_view           name;
    std::string_view           startTag;
    std::size_t                offsetOfStartTag = 0UZ;
    std::optional<std::size_t> parent;
};

using Attributes = std::vector<std::pair<std::string_view, std::string_view>>;

[[nodiscard]] std::size_t                   findEndOfSvgTag(std::string_view source, std::size_t offsetOfTag);
[[nodiscard]] std::vector<SvgElement>       parseSvgElements(std::string_view source);
[[nodiscard]] Attributes                    parseAttributesFromStartTag(std::string_view startTag);
[[nodiscard]] std::optional<LayoutSize>     parseLayoutSize(std::string_view text);
[[nodiscard]] std::string                   kebabToPascalCase(std::string_view kebab);
[[nodiscard]] std::vector<DisplayCondition> parseDisplayConditionsList(std::string_view list);

} // namespace detail

} // namespace gr::od::layout

#endif
