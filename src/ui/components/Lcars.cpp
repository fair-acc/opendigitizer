#include "Lcars.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>

namespace gr::od::lcars {

namespace {

[[nodiscard]] ImDrawFlags cornersBetweenBands(const Bands& bands) {
    ImDrawFlags corners = ImDrawFlags_RoundCornersNone;
    if (bands.left > 0.f && bands.top > 0.f) {
        corners |= ImDrawFlags_RoundCornersTopLeft;
    }
    if (bands.top > 0.f && bands.right > 0.f) {
        corners |= ImDrawFlags_RoundCornersTopRight;
    }
    if (bands.right > 0.f && bands.bottom > 0.f) {
        corners |= ImDrawFlags_RoundCornersBottomRight;
    }
    if (bands.bottom > 0.f && bands.left > 0.f) {
        corners |= ImDrawFlags_RoundCornersBottomLeft;
    }
    return corners;
}

[[nodiscard]] ImDrawFlags cornersTowardsOpenSides(const Bands& bands) {
    ImDrawFlags corners = ImDrawFlags_RoundCornersNone;
    if (bands.left <= 0.f) {
        corners |= ImDrawFlags_RoundCornersLeft;
    }
    if (bands.top <= 0.f) {
        corners |= ImDrawFlags_RoundCornersTop;
    }
    if (bands.right <= 0.f) {
        corners |= ImDrawFlags_RoundCornersRight;
    }
    if (bands.bottom <= 0.f) {
        corners |= ImDrawFlags_RoundCornersBottom;
    }
    return corners;
}

[[nodiscard]] float pixelAligned(float coordinate) { return ImFloor(coordinate + .5f); }

} // namespace

ImRect Frame::inner() const {
    const ImRect bandsInner{outer.Min + ImVec2{bands.left, bands.top}, outer.Max - ImVec2{bands.right, bands.bottom}};
    return ImRect{
        ImVec2{bands.left > 0.f ? bandsInner.Min.x : outer.Min.x, bands.top > 0.f ? bandsInner.Min.y : outer.Min.y},
        ImVec2{bands.right > 0.f ? bandsInner.Max.x : outer.Max.x, bands.bottom > 0.f ? bandsInner.Max.y : outer.Max.y},
    };
}

void drawFrame(ImDrawList* drawList, const Frame& frame, std::span<const Segment> segments, ImU32 insideColor) {
    const ImDrawFlags outerCorners = cornersBetweenBands(frame.bands);
    for (const Segment& segment : segments) {
        if (segment.region.GetWidth() <= 0.f || segment.region.GetHeight() <= 0.f) {
            continue;
        }
        if (segment.roundedEnd) {
            const float pillRounding = .5f * std::min(segment.region.GetWidth(), segment.region.GetHeight());
            drawList->AddRectFilled(segment.region.Min, segment.region.Max, segment.color, pillRounding, cornersTowardsOpenSides(frame.bands));
            continue;
        }
        // the whole outer shape, clipped to the segment: neighbouring segments then meet along straight cuts
        drawList->PushClipRect(segment.region.Min, segment.region.Max, true);
        drawList->AddRectFilled(frame.outer.Min, frame.outer.Max, segment.color, frame.outerRounding, outerCorners);
        drawList->PopClipRect();
    }
    const ImRect inside = frame.inner();
    drawList->AddRectFilled(inside.Min, inside.Max, insideColor, frame.innerRounding, cornersBetweenBands(frame.bands));
}

ImRect pixelAligned(const ImRect& rect) { return ImRect{ImVec2{pixelAligned(rect.Min.x), pixelAligned(rect.Min.y)}, ImVec2{pixelAligned(rect.Max.x), pixelAligned(rect.Max.y)}}; }

std::vector<ImRect> regionsBetweenGaps(float left, float right, float top, float bottom, std::span<const std::pair<float, float>> gaps, float margin) {
    std::vector<std::pair<float, float>> sortedGaps(gaps.begin(), gaps.end());
    std::ranges::sort(sortedGaps);
    std::vector<ImRect> regions;
    float               regionTop = top;
    for (const auto& [gapTop, gapBottom] : sortedGaps) {
        if (const float regionBottom = std::min(gapTop - margin, bottom); regionBottom > regionTop) {
            regions.push_back(pixelAligned(ImRect{ImVec2{left, regionTop}, ImVec2{right, regionBottom}}));
        }
        regionTop = std::max(regionTop, gapBottom + margin);
    }
    if (bottom > regionTop) {
        regions.push_back(pixelAligned(ImRect{ImVec2{left, regionTop}, ImVec2{right, bottom}}));
    }
    return regions;
}

ImVec2 calcCondensedTextSize(std::string_view text, float fontSize, float horizontalScale) {
    const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(fontSize, FLT_MAX, 0.f, text.data(), text.data() + text.size());
    return ImVec2{size.x * horizontalScale, size.y};
}

void drawCondensedText(ImDrawList* drawList, ImVec2 position, ImU32 color, std::string_view text, float fontSize, float horizontalScale) {
    // AddText() leaves out the glyphs outside the clip rectangle at their uncondensed positions: it gets one as much wider
    // as the glyphs are narrowed. Glyphs cut by the edge of the clip rectangle overhang it.
    const ImVec4 clip = drawList->_CmdHeader.ClipRect;
    drawList->PushClipRect(ImVec2{position.x + (clip.x - position.x) / horizontalScale, clip.y}, ImVec2{position.x + (clip.z - position.x) / horizontalScale, clip.w}, false);
    const int firstVertex = drawList->VtxBuffer.Size;
    drawList->AddText(ImGui::GetFont(), fontSize, position, color, text.data(), text.data() + text.size());
    drawList->PopClipRect();
    for (int index = firstVertex; index < drawList->VtxBuffer.Size; ++index) {
        ImDrawVert& vertex = drawList->VtxBuffer[index];
        vertex.pos.x       = position.x + (vertex.pos.x - position.x) * horizontalScale;
    }
}

std::string upperCase(std::string_view text) {
    std::string result(text);
    std::ranges::transform(result, result.begin(), [](char character) { return static_cast<char>(std::toupper(static_cast<unsigned char>(character))); });
    return result;
}

void drawLabel(ImDrawList* drawList, const ImRect& region, std::string_view text, ImU32 color, ImVec2 align) {
    const float  horizontalScale = LookAndFeel::instance().lcars.labelHorizontalScale;
    const ImVec2 padding         = ImGui::GetStyle().FramePadding;
    const ImVec2 textSize        = calcCondensedTextSize(text, ImGui::GetFontSize(), horizontalScale);
    const ImVec2 available       = region.GetSize() - padding * 2.f - textSize;
    const ImVec2 position        = region.Min + padding + ImVec2{std::max(0.f, available.x) * align.x, std::max(0.f, available.y) * align.y};
    drawList->PushClipRect(region.Min, region.Max, true);
    drawCondensedText(drawList, ImVec2{pixelAligned(position.x), pixelAligned(position.y)}, color, text, ImGui::GetFontSize(), horizontalScale);
    drawList->PopClipRect();
}

ImU32 colorU32(ImVec4 LcarsPalette::*color) { return ImGui::GetColorU32(LookAndFeel::instance().lcarsPalette().*color); }

SegmentButton segmentButton(const char* id, const ImRect& region, bool selected) {
    ImGui::SetCursorScreenPos(region.Min);
    const bool clicked = ImGui::InvisibleButton(id, ImMax(region.GetSize(), ImVec2{1.f, 1.f}));
    const bool hovered = ImGui::IsItemHovered();
    const bool held    = ImGui::IsItemActive();
    const auto color   = [hovered, held, selected] {
        if (held && hovered) {
            return &LcarsPalette::tabActive;
        }
        if (hovered) {
            return &LcarsPalette::tabHovered;
        }
        return selected ? &LcarsPalette::tabSelected : &LcarsPalette::tab;
    }();
    return SegmentButton{.clicked = clicked, .color = colorU32(color)};
}

Frame popupFrame(const ImRect& windowRect) {
    const auto& sizes = LookAndFeel::instance().lcars;
    return Frame{
        .outer         = windowRect,
        .bands         = Bands{.left = sizes.popupSideThickness, .top = sizes.popupEdgeThickness, .right = sizes.popupSideThickness, .bottom = sizes.popupEdgeThickness},
        .outerRounding = sizes.popupOuterRounding,
        .innerRounding = sizes.popupInnerRounding,
    };
}

void drawPopupFrame() {
    const auto&  sizes = LookAndFeel::instance().lcars;
    const ImRect windowRect{ImGui::GetWindowPos(), ImGui::GetWindowPos() + ImGui::GetWindowSize()};
    const Frame  frame = popupFrame(windowRect);

    // two cuts across the middle: an upside down U above, a short middle segment and a U below
    const float  middleHeight = sizes.popupMiddleSegmentFraction * windowRect.GetHeight();
    const float  middleTop    = windowRect.GetCenter().y - .5f * middleHeight;
    const float  middleBottom = windowRect.GetCenter().y + .5f * middleHeight;
    const float  halfGap      = .5f * sizes.segmentGap;
    const ImRect top          = pixelAligned(ImRect{windowRect.Min, ImVec2{windowRect.Max.x, middleTop - halfGap}});
    const ImRect middle       = pixelAligned(ImRect{ImVec2{windowRect.Min.x, middleTop + halfGap}, ImVec2{windowRect.Max.x, middleBottom - halfGap}});
    const ImRect bottom       = pixelAligned(ImRect{ImVec2{windowRect.Min.x, middleBottom + halfGap}, windowRect.Max});

    const std::array segments{
        Segment{.region = top, .color = colorU32(&LcarsPalette::frame)},
        Segment{.region = middle, .color = colorU32(&LcarsPalette::frameAccent)},
        Segment{.region = bottom, .color = colorU32(&LcarsPalette::frameAlternate)},
    };
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->PushClipRect(windowRect.Min, windowRect.Max, false); // the bands lie in the window padding, outside the window's clip rectangle
    drawFrame(drawList, frame, segments, ImGui::GetColorU32(ImGuiCol_PopupBg));
    drawList->PopClipRect();
}

PopupFrameStyle::PopupFrameStyle() {
    const auto& sizes = LookAndFeel::instance().lcars;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImGui::GetStyle().WindowPadding + ImVec2{sizes.popupSideThickness, sizes.popupEdgeThickness});
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, sizes.popupOuterRounding);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0.f);
}

PopupFrameStyle::~PopupFrameStyle() { ImGui::PopStyleVar(3); }

Frame graphPreviewFrame(const ImRect& rect) {
    const auto& sizes = LookAndFeel::instance().lcars;
    return Frame{
        .outer         = rect,
        .bands         = Bands{.left = sizes.graphPreviewSideThickness, .top = sizes.graphPreviewEdgeThickness, .right = sizes.graphPreviewSideThickness, .bottom = sizes.graphPreviewEdgeThickness},
        .outerRounding = sizes.graphPreviewOuterRounding,
        .innerRounding = sizes.graphPreviewInnerRounding,
    };
}

void drawGraphPreviewFrame(ImDrawList* drawList, const Frame& frame, std::optional<ImU32> highlightColor, ImU32 insideColor) {
    const auto& sizes = LookAndFeel::instance().lcars;
    // two cuts down the middle: a [ on the left, a short middle segment in the edges and a ] on the right
    const ImRect&    outer       = frame.outer;
    const float      middleWidth = sizes.graphPreviewMiddleSegmentFraction * outer.GetWidth();
    const float      middleLeft  = outer.GetCenter().x - .5f * middleWidth;
    const float      middleRight = outer.GetCenter().x + .5f * middleWidth;
    const float      halfGap     = .5f * sizes.segmentGap;
    const std::array segments{
        Segment{.region = pixelAligned(ImRect{outer.Min, ImVec2{middleLeft - halfGap, outer.Max.y}}), .color = highlightColor.value_or(colorU32(&LcarsPalette::frameAlternate))},
        Segment{.region = pixelAligned(ImRect{ImVec2{middleLeft + halfGap, outer.Min.y}, ImVec2{middleRight - halfGap, outer.Max.y}}), .color = highlightColor.value_or(colorU32(&LcarsPalette::frameAccent))},
        Segment{.region = pixelAligned(ImRect{ImVec2{middleRight + halfGap, outer.Min.y}, outer.Max}), .color = highlightColor.value_or(colorU32(&LcarsPalette::frame))},
    };
    drawFrame(drawList, frame, segments, insideColor);
}

} // namespace gr::od::lcars
