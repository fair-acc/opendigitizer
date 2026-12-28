#include "BlockOutline.hpp"

#include "../common/LookAndFeel.hpp"
#include "../layout/SvgLayout.hpp"
#include "../layout/SvgLayoutDecorations.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <functional>
#include <iterator>
#include <numbers>
#include <span>
#include <string>
#include <system_error>
#include <utility>

namespace gr::od {

namespace {

constexpr float kFrameUnits = 48.f;

struct CommonOutline {
    ImVec2 size;        // frame units
    ImVec2 glyphCentre; // fraction of the size
    float  glyphSide = 0.f;
};

[[nodiscard]] constexpr CommonOutline commonOutline(gr::BlockShape shape) noexcept {
    using enum gr::BlockShape;
    switch (shape) {
    case circle: return {{44.f, 44.f}, {.5f, .5f}, 30.f};
    case triangle: return {{48.f, 48.f}, {14.f / 48.f, .5f}, 22.f};
    case merging:
    case splitting: return {{44.f, 48.f}, {.5f, .5f}, 30.f};
    case pill: return {{56.f, 36.f}, {.5f, .5f}, 24.f};
    case cylinder: return {{52.f, 48.f}, {.5f, 28.f / 48.f}, 26.f};
    case diamond: return {{64.f, 56.f}, {.5f, .5f}, 24.f};
    case rectangle:
    case source:
    case sink: return {{kFrameUnits, kFrameUnits}, {.5f, .5f}, 36.f};
    }
    return {{kFrameUnits, kFrameUnits}, {.5f, .5f}, 36.f};
}

using Polyline = std::vector<ImVec2>;

[[nodiscard]] float distance(ImVec2 from, ImVec2 to) { return std::hypot(to.x - from.x, to.y - from.y); }

[[nodiscard]] float lengthOf(std::span<const ImVec2> polyline) {
    float length = 0.f;
    for (std::size_t i = 1UZ; i < polyline.size(); ++i) {
        length += distance(polyline[i - 1UZ], polyline[i]);
    }
    return length;
}

[[nodiscard]] ImVec2 pointAlong(std::span<const ImVec2> polyline, float fraction) {
    float remaining = fraction * lengthOf(polyline);
    for (std::size_t i = 1UZ; i < polyline.size(); ++i) {
        const float segment = distance(polyline[i - 1UZ], polyline[i]);
        if (remaining <= segment || i + 1UZ == polyline.size()) {
            return segment > 0.f ? ImLerp(polyline[i - 1UZ], polyline[i], std::min(1.f, remaining / segment)) : polyline[i];
        }
        remaining -= segment;
    }
    return polyline.empty() ? ImVec2{} : polyline.front();
}

[[nodiscard]] std::vector<PortAnchor> spreadAlong(std::span<const ImVec2> polyline, std::size_t count, ImVec2 direction) {
    std::vector<PortAnchor> anchors;
    anchors.reserve(count);
    for (std::size_t i = 0UZ; i < count; ++i) {
        anchors.push_back({pointAlong(polyline, (static_cast<float>(i) + .5f) / static_cast<float>(count)), direction});
    }
    return anchors;
}

[[nodiscard]] std::vector<PortAnchor> spreadOnArc(ImVec2 centre, float radius, float fromDegrees, float toDegrees, std::size_t count) {
    std::vector<PortAnchor> anchors;
    anchors.reserve(count);
    for (std::size_t i = 0UZ; i < count; ++i) {
        const float  angle = (fromDegrees + (toDegrees - fromDegrees) * (static_cast<float>(i) + .5f) / static_cast<float>(count)) * std::numbers::pi_v<float> / 180.f;
        const ImVec2 direction{std::cos(angle), std::sin(angle)};
        anchors.push_back({centre + direction * radius, direction});
    }
    return anchors;
}

struct SidesOfOutline {
    Polyline inputs;
    Polyline outputs;
};

[[nodiscard]] float cylinderCapOf(ImVec2 size) {
    const LookAndFeel::Flowgraph& flowgraph = LookAndFeel::instance().flowgraph;
    return std::min(size.y * flowgraph.cylinderCapPerHeight, size.x * flowgraph.cylinderMaxCapPerWidth);
}

[[nodiscard]] SidesOfOutline sidesOf(gr::BlockShape shape, ImVec2 size) {
    const LookAndFeel::Flowgraph& flowgraph = LookAndFeel::instance().flowgraph;
    const float                   w         = size.x;
    const float                   h         = size.y;
    const float                   inset     = h * flowgraph.routingInsetPerHeight;
    const float                   point     = std::min(flowgraph.sourcePointDepth, w / 2.f);
    const Polyline                left{{0.f, 0.f}, {0.f, h}};
    const Polyline                right{{w, 0.f}, {w, h}};
    using enum gr::BlockShape;
    switch (shape) {
    case triangle: return {left, {{w, h / 2.f}, {w, h / 2.f}}};
    case merging: return {left, {{w, inset}, {w, h - inset}}};
    case splitting: return {{{0.f, inset}, {0.f, h - inset}}, right};
    case source: return {left, {{w - point, 0.f}, {w, h / 2.f}, {w - point, h}}};
    case sink: return {{{0.f, 0.f}, {point, h / 2.f}, {0.f, h}}, right};
    case cylinder: {
        const float cap = cylinderCapOf(size);
        return {{{0.f, 2.f * cap}, {0.f, h - cap}}, {{w, 2.f * cap}, {w, h - cap}}};
    }
    case rectangle:
    case circle:
    case pill:
    case diamond: return {left, right};
    }
    return {left, right};
}

constexpr float kLeft   = 180.f;
constexpr float kBottom = 90.f;
constexpr float kTop    = 270.f;
constexpr float kRight  = 0.f;

/// anchors_rule.py of GR4's block style mockup: in degrees, 0 at the right, 90 at the bottom
[[nodiscard]] std::array<std::vector<float>, 2UZ> roundAnchorAngles(bool isDiamond, std::size_t nInputs, std::size_t nOutputs) {
    constexpr std::array                kFree{kBottom, kTop};
    std::size_t                         nextFree = 0UZ;
    std::array<std::vector<float>, 2UZ> angles;
    const std::array                    counts{nInputs, nOutputs};
    const std::array                    firsts{kLeft, kRight};
    for (std::size_t side = 0UZ; side < 2UZ; ++side) {
        if (counts[side] > 0UZ) {
            angles[side].push_back(firsts[side]);
        }
        while (angles[side].size() < counts[side] && nextFree < kFree.size()) {
            angles[side].push_back(kFree[nextFree++]);
        }
    }
    const std::array<std::array<float, 2UZ>, 2UZ> lower{{{kBottom, kLeft}, {kBottom, 0.f}}};
    const std::array<std::array<float, 2UZ>, 2UZ> upper{{{kLeft, kTop}, {0.f, -kBottom}}};
    for (std::size_t side = 0UZ; side < 2UZ; ++side) {
        const std::size_t extra = counts[side] - angles[side].size();
        if (isDiamond) {
            angles[side].insert(angles[side].end(), extra, firsts[side]);
            continue;
        }
        const std::size_t nLower = (extra + 1UZ) / 2UZ;
        const std::size_t nUpper = extra / 2UZ;
        const auto        at     = [](const std::array<float, 2UZ>& range, std::size_t j, std::size_t n) { return range[0] + (range[1] - range[0]) * static_cast<float>(j + 1UZ) / static_cast<float>(n + 1UZ); };
        for (std::size_t j = 0UZ; j < nLower; ++j) {
            angles[side].push_back(at(lower[side], j, nLower));
            if (j < nUpper) {
                angles[side].push_back(at(upper[side], j, nUpper));
            }
        }
    }
    return angles;
}

[[nodiscard]] PortAnchors roundAnchors(bool isDiamond, ImVec2 size, std::size_t nInputs, std::size_t nOutputs) {
    const ImVec2 centre = size / 2.f;
    const auto   anchor = [&](float degrees) {
        const float  radians = degrees * std::numbers::pi_v<float> / 180.f;
        const ImVec2 unit{std::cos(radians), std::sin(radians)};
        if (isDiamond) {
            const ImVec2 axis{std::round(unit.x), std::round(unit.y)};
            return PortAnchor{centre + axis * centre, axis};
        }
        const ImVec2 normal{unit.x / centre.x, unit.y / centre.y};
        return PortAnchor{centre + unit * centre, normal / std::max(distance(ImVec2{}, normal), 1e-6f)};
    };
    const auto  angles = roundAnchorAngles(isDiamond, nInputs, nOutputs);
    PortAnchors anchors;
    std::ranges::transform(angles[0], std::back_inserter(anchors.inputs), anchor);
    std::ranges::transform(angles[1], std::back_inserter(anchors.outputs), anchor);
    return anchors;
}

[[nodiscard]] bool isPathCommand(char c) { return std::string_view{"MmLlHhVvCcSsQqTtAaZz"}.contains(c); }

/// the points of the path data `d`, curves sampled
[[nodiscard]] Polyline flattenedPath(std::string_view d) {
    Polyline    points;
    ImVec2      current{};
    ImVec2      start{};
    char        command        = 'M';
    std::size_t at             = 0UZ;
    const auto  skipSeparators = [&] {
        while (at < d.size() && (d[at] == ' ' || d[at] == ',' || d[at] == '\t' || d[at] == '\n' || d[at] == '\r')) {
            ++at;
        }
    };
    const auto number = [&]() -> std::optional<float> {
        skipSeparators();
        float value             = 0.f;
        const auto [end, error] = std::from_chars(d.data() + at, d.data() + d.size(), value);
        if (error != std::errc{}) {
            return std::nullopt;
        }
        at = static_cast<std::size_t>(end - d.data());
        return value;
    };
    const auto numbers = [&](std::size_t count) -> std::optional<std::vector<float>> {
        std::vector<float> values;
        for (std::size_t i = 0UZ; i < count; ++i) {
            const auto value = number();
            if (!value) {
                return std::nullopt;
            }
            values.push_back(*value);
        }
        return values;
    };
    constexpr int kCurveSamples = 8;
    while (true) {
        skipSeparators();
        if (at >= d.size()) {
            break;
        }
        if (isPathCommand(d[at])) {
            command = d[at++];
        }
        const bool   relative = std::islower(static_cast<unsigned char>(command)) != 0;
        const ImVec2 origin   = relative ? current : ImVec2{};
        const char   upper    = static_cast<char>(std::toupper(static_cast<unsigned char>(command)));
        if (upper == 'Z') {
            current = start;
            points.push_back(current);
            continue;
        }
        const std::size_t arity = upper == 'H' || upper == 'V' ? 1UZ : upper == 'C' ? 6UZ : upper == 'S' || upper == 'Q' ? 4UZ : upper == 'A' ? 7UZ : 2UZ;
        const auto        v     = numbers(arity);
        if (!v) {
            break;
        }
        const std::vector<float>& n = *v;
        switch (upper) {
        case 'M':
            current = origin + ImVec2{n[0], n[1]};
            start   = current;
            command = relative ? 'l' : 'L';
            break;
        case 'H': current.x = (relative ? current.x : 0.f) + n[0]; break;
        case 'V': current.y = (relative ? current.y : 0.f) + n[0]; break;
        case 'C': {
            const ImVec2 from = current;
            const ImVec2 to   = origin + ImVec2{n[4], n[5]};
            for (int i = 1; i < kCurveSamples; ++i) {
                points.push_back(ImBezierCubicCalc(from, origin + ImVec2{n[0], n[1]}, origin + ImVec2{n[2], n[3]}, to, static_cast<float>(i) / kCurveSamples));
            }
            current = to;
            break;
        }
        case 'Q': {
            const ImVec2 from = current;
            const ImVec2 to   = origin + ImVec2{n[2], n[3]};
            for (int i = 1; i < kCurveSamples; ++i) {
                points.push_back(ImBezierQuadraticCalc(from, origin + ImVec2{n[0], n[1]}, to, static_cast<float>(i) / kCurveSamples));
            }
            current = to;
            break;
        }
        default: current = origin + ImVec2{n[n.size() - 2UZ], n[n.size() - 1UZ]}; break; // L, T, and the end points of S and A
        }
        points.push_back(current);
    }
    return points;
}

[[nodiscard]] std::optional<float> parsedFloat(std::string_view text) {
    float value             = 0.f;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size() ? std::optional{value} : std::nullopt;
}

[[nodiscard]] std::optional<std::string_view> attributeOf(const layout::detail::Attributes& attributes, std::string_view key) {
    const auto found = std::ranges::find(attributes, key, &std::pair<std::string_view, std::string_view>::first);
    return found == attributes.end() ? std::nullopt : std::optional{found->second};
}

[[nodiscard]] ImVec2 mapped(ImVec2 point, const ImRect& viewBox, ImVec2 nodeSize) { return (point - viewBox.Min) * nodeSize / viewBox.GetSize(); }

/// the reference size scaled to show the glyph at `glyphSide`, but at most `maxHeight` high
[[nodiscard]] ImVec2 scaledAroundGlyph(ImVec2 referenceSize, float referenceGlyphSide, float glyphSide, float maxHeight) { return referenceSize * std::min(glyphSide / referenceGlyphSide, maxHeight / referenceSize.y); }

[[nodiscard]] float ownSymbolSide(const OwnOutline& outline) { return outline.symbol ? std::min(outline.symbol->GetWidth(), outline.symbol->GetHeight()) : outline.viewBox.GetHeight() * 36.f / kFrameUnits; }

[[nodiscard]] ImRect centredSquare(ImVec2 centre, float side) { return ImRect{centre - ImVec2{side, side} / 2.f, centre + ImVec2{side, side} / 2.f}; }

} // namespace

std::optional<OwnOutline> parseOwnOutline(std::string_view svg) {
    const std::vector<layout::detail::SvgElement> elements = layout::detail::parseSvgElements(svg);
    if (elements.empty() || elements.front().name != "svg") {
        return std::nullopt;
    }
    OwnOutline         outline;
    const auto         root = layout::detail::parseAttributesFromStartTag(elements.front().startTag);
    std::vector<float> box;
    if (const auto viewBox = attributeOf(root, "viewBox")) {
        for (std::size_t at = 0UZ; at < viewBox->size();) {
            const std::size_t end = std::min(viewBox->find_first_of(" ,", at), viewBox->size());
            if (const auto value = parsedFloat(viewBox->substr(at, end - at))) {
                box.push_back(*value);
            }
            at = end + 1UZ;
        }
    }
    if (box.size() != 4UZ) {
        const auto width  = attributeOf(root, "width").and_then(parsedFloat);
        const auto height = attributeOf(root, "height").and_then(parsedFloat);
        box               = {0.f, 0.f, width.value_or(kFrameUnits), height.value_or(kFrameUnits)};
    }
    if (box[2] <= 0.f || box[3] <= 0.f) {
        return std::nullopt;
    }
    outline.viewBox = ImRect{ImVec2{box[0], box[1]}, ImVec2{box[0] + box[2], box[1] + box[3]}};

    constexpr std::array<std::string_view, 4UZ> kSideIds{"gr-left", "gr-right", "gr-top", "gr-bottom"};
    for (const layout::detail::SvgElement& element : elements) {
        const auto attributes = layout::detail::parseAttributesFromStartTag(element.startTag);
        const auto id         = attributeOf(attributes, "id");
        if (!id) {
            continue;
        }
        if (*id == "gr-symbol" && element.name == "rect") {
            const auto   number = [&](std::string_view key) { return attributeOf(attributes, key).and_then(parsedFloat).value_or(0.f); };
            const ImVec2 min{number("x"), number("y")};
            outline.symbol = ImRect{min, min + ImVec2{number("width"), number("height")}};
        } else if (const auto side = std::ranges::find(kSideIds, *id); side != kSideIds.end() && element.name == "path") {
            outline.sides[static_cast<std::size_t>(side - kSideIds.begin())] = flattenedPath(attributeOf(attributes, "d").value_or(""));
        }
    }
    return outline;
}

ImVec2 glyphOnlyOutlineSize(gr::BlockShape shape, std::size_t nInputs, std::size_t nOutputs, float glyphSide, float maxHeight, float portPitch) {
    const CommonOutline reference = commonOutline(shape);
    ImVec2              size      = scaledAroundGlyph(reference.size, reference.glyphSide, glyphSide, maxHeight);
    if (shape == gr::BlockShape::circle || shape == gr::BlockShape::diamond) {
        return size;
    }
    const SidesOfOutline sides = sidesOf(shape, size);
    for (const auto& [side, count] : {std::pair{std::cref(sides.inputs), nInputs}, std::pair{std::cref(sides.outputs), nOutputs}}) {
        const float spanY = std::abs(side.get().back().y - side.get().front().y);
        if (spanY > 0.f && static_cast<float>(count) * portPitch > spanY) {
            size.y *= static_cast<float>(count) * portPitch / spanY;
        }
    }
    return size;
}

ImVec2 ownOutlineSize(const OwnOutline& outline, float glyphSide, float maxHeight) { return scaledAroundGlyph(outline.viewBox.GetSize(), std::max(ownSymbolSide(outline), 1e-3f), glyphSide, maxHeight); }

ImRect glyphBoxOfOutline(gr::BlockShape shape, ImVec2 nodeSize, float glyphSide) { return centredSquare(commonOutline(shape).glyphCentre * nodeSize, glyphSide); }

ImRect glyphBoxOfOutline(const OwnOutline& outline, ImVec2 nodeSize, float glyphSide) {
    if (!outline.symbol) {
        return centredSquare(nodeSize / 2.f, glyphSide);
    }
    const ImRect symbol{mapped(outline.symbol->Min, outline.viewBox, nodeSize), mapped(outline.symbol->Max, outline.viewBox, nodeSize)};
    return centredSquare(symbol.GetCenter(), glyphSide);
}

PortAnchors portAnchorsOfOutline(gr::BlockShape shape, ImVec2 nodeSize, std::size_t nInputs, std::size_t nOutputs) {
    using enum gr::BlockShape;
    if (shape == circle || shape == diamond) {
        return roundAnchors(shape == diamond, nodeSize, nInputs, nOutputs);
    }
    if (shape == pill) {
        const float radius = nodeSize.y / 2.f;
        return {
            .inputs  = spreadOnArc(ImVec2{radius, radius}, radius, 270.f, 90.f, nInputs),
            .outputs = spreadOnArc(ImVec2{nodeSize.x - radius, radius}, radius, -90.f, 90.f, nOutputs),
        };
    }
    const SidesOfOutline sides = sidesOf(shape, nodeSize);
    return {.inputs = spreadAlong(sides.inputs, nInputs, ImVec2{-1.f, 0.f}), .outputs = spreadAlong(sides.outputs, nOutputs, ImVec2{1.f, 0.f})};
}

PortAnchors portAnchorsOfOutline(const OwnOutline& outline, ImVec2 nodeSize, std::size_t nInputs, std::size_t nOutputs) {
    const auto sideOf = [&](OwnOutline::Side side, float edgeX) {
        const std::vector<ImVec2>& drawn = outline.sides[side];
        if (drawn.size() < 2UZ) {
            return Polyline{{edgeX, 0.f}, {edgeX, nodeSize.y}};
        }
        Polyline placed;
        std::ranges::transform(drawn, std::back_inserter(placed), [&](ImVec2 point) { return mapped(point, outline.viewBox, nodeSize); });
        return placed;
    };
    return {.inputs = spreadAlong(sideOf(OwnOutline::left, 0.f), nInputs, ImVec2{-1.f, 0.f}), .outputs = spreadAlong(sideOf(OwnOutline::right, nodeSize.x), nOutputs, ImVec2{1.f, 0.f})};
}

namespace {
[[nodiscard]] layout::IconTones iconTonesWithInk(ImU32 ink) {
    const Palette& palette = LookAndFeel::instance().palette();
    return {.ink = ink, .accent = ImGui::GetColorU32(palette.flowgraph.glyphAccent), .secondAccent = ImGui::GetColorU32(palette.flowgraph.glyphSecondAccent)};
}
} // namespace

void drawBlockGlyph(ImDrawList& drawList, std::string_view glyph, const ImRect& box, ImU32 ink) {
    if (!glyph.empty()) {
        layout::drawSvgInTones(drawList, glyph, box, iconTonesWithInk(ink));
        return;
    }
    const LookAndFeel::Flowgraph& flowgraph = LookAndFeel::instance().flowgraph;
    const float                   side      = std::min(box.GetWidth(), box.GetHeight());
    const float                   line      = std::max(1.f, side * flowgraph.placeholderGlyphLinePerSide);
    drawList.AddRect(box.Min + ImVec2{line, line}, box.Max - ImVec2{line, line}, ink, side * flowgraph.placeholderGlyphRoundingPerSide, ImDrawFlags_None, line);
}

void drawOwnBlockOutline(ImDrawList& drawList, std::string_view outline, const ImRect& node, ImU32 border, flowgraph_layout::Orientation orientation) {
    const layout::ImageTurn turn = [orientation] {
        switch (orientation) {
        case flowgraph_layout::Orientation::rightToLeft: return layout::ImageTurn::mirrored;
        case flowgraph_layout::Orientation::topToBottom: return layout::ImageTurn::diagonal;
        case flowgraph_layout::Orientation::bottomToTop: return layout::ImageTurn::diagonalUpsideDown;
        default: return layout::ImageTurn::none;
        }
    }();
    layout::drawSvgInTones(drawList, outline, node, iconTonesWithInk(border), turn);
}

PortAnchors mirroredAnchors(PortAnchors anchors, float nodeWidth) {
    for (auto* side : {&anchors.inputs, &anchors.outputs}) {
        for (PortAnchor& anchor : *side) {
            anchor.position.x  = nodeWidth - anchor.position.x;
            anchor.direction.x = -anchor.direction.x;
        }
    }
    return anchors;
}

ImRect mirroredBox(const ImRect& box, float nodeWidth) { return {ImVec2{nodeWidth - box.Max.x, box.Min.y}, ImVec2{nodeWidth - box.Min.x, box.Max.y}}; }

} // namespace gr::od
