#ifndef OPENDIGITIZER_UI_LAYOUT_SVG_LAYOUT_HPP_
#define OPENDIGITIZER_UI_LAYOUT_SVG_LAYOUT_HPP_

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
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
    none,
    grid,
    hbox,
    vbox,
    stack, // in the Z direction, each item drawn over the previous one
};

enum class AspectRatio { free, square };

enum class AlignIn { cell, parent };

struct DisplayCondition {
    std::string name;
    bool        negated = false; // e.g. "!compact"

    bool operator==(const DisplayCondition&) const = default;
};

struct LayoutNode {
    std::string                   id;
    std::string                   widget;
    DisplayMode                   displayMode = DisplayMode::none;
    std::vector<LayoutSize>       gridRows;
    std::vector<LayoutSize>       gridColumns;
    LayoutSize                    horizontalSize;
    LayoutSize                    verticalSize;
    AspectRatio                   aspectRatio = AspectRatio::free;
    AlignIn                       alignIn     = AlignIn::cell;
    std::vector<DisplayCondition> displayConditions;
    std::string                   fillColor;
    std::string                   textColor;
    bool                          isStatusBar     = false;
    bool                          isPlainRect     = false; // its decoration fills its rect, drawn without a texture
    bool                          isPartOfDrawing = false; // drawn in the picture of its drawing, not as a decoration of its own
    ImRect                        drawnRect;               // in a drawing, where its element lies, in the drawing's units

    std::optional<std::size_t> parent;
    std::vector<std::size_t>   children;
};

/// along one axis, the part of a drawing that stretches; what it crosses must not change along the axis
struct StretchBand {
    float from  = 0.f;
    float to    = 0.f;
    float share = -1.f; // of what the drawing grows by; < 0: of what the shares leave, by drawn length

    bool operator==(const StretchBand&) const = default;
};

/// a layout drawn as a picture: it is stretched only in its stretch bands, and the widgets fill their areas in it
struct Drawing {
    ImVec2                                    size;
    std::array<std::vector<StretchBand>, 2UZ> bands; // along ImGuiAxis_X and ImGuiAxis_Y, in order
    std::vector<std::string>                  bandAndAreaIds;
    std::string                               source; // with an id on each element named above
};

struct SvgLayout {
    std::vector<LayoutNode>                  nodes; // nodes[0] is the root
    std::shared_ptr<const lunasvg::Document> document;
    std::shared_ptr<const Drawing>           drawing; // set: the widgets' areas are stretched with the drawing, not solved
    std::vector<std::string>                 warnings;
};

struct DisplayedNodes {
    std::vector<bool>        isDisplayed;
    std::vector<std::string> warnings;
};

struct PreferredSize {
    ImVec2 size{};
    float  widthPerHeight = 0.f; // <= 0: none
};

using PreferredSizes   = std::map<std::string, PreferredSize, std::less<>>;
using NodeRegionRects  = std::vector<std::optional<ImRect>>;
using LayoutConditions = std::map<std::string, bool, std::less<>>;

inline constexpr std::size_t kMaxSvgElementDepth = 256UZ;
inline constexpr std::size_t kMaxSvgElements     = 4096UZ;
inline constexpr std::size_t kMaxSvgUseElements  = 64UZ;
inline constexpr std::size_t kMaxLayoutWarnings  = 64UZ;
inline constexpr float       kMaxLayoutPixels    = 65536.f;

[[nodiscard]] constexpr std::size_t indexOfAxis(ImGuiAxis axis) { return static_cast<std::size_t>(axis); }

[[nodiscard]] std::expected<SvgLayout, std::string> parseSvgLayout(std::string_view svgText);
[[nodiscard]] DisplayedNodes                        resolveDisplayedNodes(const SvgLayout& layout, const LayoutConditions& conditions);
[[nodiscard]] NodeRegionRects                       resolveLayout(const SvgLayout& layout, const std::vector<bool>& displayed, const ImRect& root, const PreferredSizes& preferredSizes);
[[nodiscard]] ImVec2                                calculateLayoutPreferredSize(const SvgLayout& layout, const std::vector<bool>& displayed, const PreferredSizes& preferredSizes);

namespace detail {

struct SvgElement {
    std::string_view           name;
    std::string_view           startTag;
    std::size_t                offsetOfStartTag = 0UZ;
    std::size_t                line             = 1UZ;
    std::optional<std::size_t> parent;
    std::size_t                depth          = 0UZ;
    std::size_t                offsetAfterEnd = std::string_view::npos; // after its end tag, or its start tag if it has no end tag
};

using Attributes = std::vector<std::pair<std::string_view, std::string_view>>;

[[nodiscard]] std::size_t             findEndOfSvgTag(std::string_view source, std::size_t offsetOfTag);
[[nodiscard]] std::vector<SvgElement> parseSvgElements(std::string_view source);
/// what in `elements` could read outside of the document or multiply its contents; none: safe to render
[[nodiscard]] std::optional<std::string> unsafeContentOfSvgElements(std::span<const SvgElement> elements);
/// the <svg> element of `id` in `source` as a document of its own, with the style sheets and definitions of the root
[[nodiscard]] std::expected<std::string, std::string> svgDocumentOfElementWithId(std::string_view source, std::string_view id);
[[nodiscard]] Attributes                              parseAttributesFromStartTag(std::string_view startTag);
[[nodiscard]] std::optional<LayoutSize>               parseLayoutSize(std::string_view text);
[[nodiscard]] std::vector<DisplayCondition>           parseDisplayConditionsList(std::string_view list);
[[nodiscard]] bool                                    liesWhereDrawn(std::span<const LayoutNode> nodes, std::size_t node);
[[nodiscard]] inline float                            roundToPixel(float coordinate) {
    return std::floor(coordinate + .5f); // not std::round: halves round up also when negative, so a moved interval keeps its length
}
[[nodiscard]] float stretchedCoordinate(std::span<const StretchBand> bands, float drawnLength, float length, float coordinate);

} // namespace detail

} // namespace gr::od::layout

#endif
