#include "Lcars.hpp"

#include "../common/Imw.hpp"

#include <algorithm>
#include <array>
#include <cctype>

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

std::string upperCase(std::string_view text) {
    std::string result(text);
    std::ranges::transform(result, result.begin(), [](char character) { return static_cast<char>(std::toupper(static_cast<unsigned char>(character))); });
    return result;
}

void drawLabel(ImDrawList* drawList, const ImRect& region, std::string_view text, ImU32 color, ImVec2 align) {
    const ImVec2 padding   = ImGui::GetStyle().FramePadding;
    const ImVec2 textSize  = ImGui::CalcTextSize(text.data(), text.data() + text.size());
    const ImVec2 available = region.GetSize() - padding * 2.f - textSize;
    // a line taller than the region is still centered: the glyphs take up less than the line's height
    const ImVec2         position = region.Min + padding + ImVec2{std::max(0.f, available.x) * align.x, available.y * align.y};
    const float          right    = region.Max.x - padding.x;
    imw::StyleNamedColor textColor(ImGuiCol_Text, color);
    ImGui::RenderTextEllipsis(drawList, ImVec2{pixelAligned(position.x), pixelAligned(position.y)}, ImVec2{right, region.Max.y}, right, text.data(), text.data() + text.size(), &textSize);
}

float calcLabelSegmentWidth(std::string_view text) { return ImGui::CalcTextSize(text.data(), text.data() + text.size()).x + 2.f * ImGui::GetStyle().FramePadding.x; }

float labelFontSize() { return LookAndFeel::instance().fontLcarsLabel()->LegacySize * LookAndFeel::instance().lcars.labelFontScale; }

LabelFont::LabelFont() { ImGui::PushFont(LookAndFeel::instance().fontLcarsLabel(), labelFontSize()); }

LabelFont::~LabelFont() { ImGui::PopFont(); }

TabbedFrameResult drawTabbedFrame(ImDrawList* drawList, const ImRect& outer, std::span<const Tab> tabs, const LookAndFeel::Lcars::TabbedFrame& sizes, ImU32 insideColor) {
    const float topBand    = ImGui::GetFrameHeight();
    const float gap        = LookAndFeel::instance().lcars.segmentGap;
    const float elbowRight = outer.Min.x + sizes.sideThickness + sizes.innerRounding; // the cut just after the band curves
    const Frame frame{
        .outer         = outer,
        .bands         = Bands{.left = sizes.sideThickness, .top = topBand, .right = 0.f, .bottom = sizes.bottomThickness},
        .outerRounding = sizes.outerRounding,
        .innerRounding = sizes.innerRounding,
    };
    const ImRect topElbow{outer.Min, ImVec2{elbowRight, outer.Min.y + topBand + sizes.innerRounding + sizes.elbowExtension}};
    const ImRect bottomElbow{ImVec2{outer.Min.x, outer.Max.y - sizes.bottomThickness - sizes.innerRounding - sizes.elbowExtension}, ImVec2{elbowRight, outer.Max.y}};

    TabbedFrameResult    result{.inside = ImRect{ImVec2{outer.Min.x + sizes.sideThickness + sizes.contentGap, outer.Min.y + topBand + sizes.contentGap}, ImVec2{outer.Max.x, outer.Max.y - sizes.bottomThickness - sizes.contentGap}}};
    std::vector<Segment> segments;
    std::vector<ImRect>  tabRegions;
    float                tabLeft = elbowRight + gap;
    for (std::size_t index = 0UZ; index < tabs.size(); ++index) {
        const float tabWidth = [&tabs, &sizes, index] {
            LabelFont labelFont;
            return std::max(calcLabelSegmentWidth(tabs[index].label), sizes.tabMinWidthEms * ImGui::GetFontSize());
        }();
        const ImRect region = pixelAligned(ImRect{ImVec2{tabLeft, outer.Min.y}, ImVec2{tabLeft + tabWidth, outer.Min.y + topBand}});
        const auto   tab    = segmentButton(tabs[index].id, region, tabs[index].selected);
        if (tab.clicked) {
            result.clickedTab = index;
        }
        segments.push_back(Segment{.region = region, .color = tab.color});
        tabRegions.push_back(region);
        tabLeft = region.Max.x + gap;
    }

    const ImU32 frameColor          = colorU32(&LcarsPalette::frame);
    const ImU32 frameAlternateColor = colorU32(&LcarsPalette::frameAlternate);
    segments.push_back(Segment{.region = pixelAligned(topElbow), .color = frameColor});
    segments.push_back(Segment{.region = pixelAligned(ImRect{ImVec2{outer.Min.x, topElbow.Max.y + gap}, ImVec2{outer.Min.x + sizes.sideThickness, bottomElbow.Min.y - gap}}), .color = frameAlternateColor});
    segments.push_back(Segment{.region = pixelAligned(bottomElbow), .color = frameColor});
    if (tabLeft < outer.Max.x) {
        segments.push_back(Segment{.region = pixelAligned(ImRect{ImVec2{tabLeft, outer.Min.y}, ImVec2{outer.Max.x, outer.Min.y + topBand}}), .color = frameAlternateColor, .roundedEnd = true});
    }
    segments.push_back(Segment{.region = pixelAligned(ImRect{ImVec2{elbowRight + gap, outer.Max.y - sizes.bottomThickness}, outer.Max}), .color = frameAlternateColor, .roundedEnd = true});

    drawList->PushClipRect(outer.Min, outer.Max, false);
    drawFrame(drawList, frame, segments, insideColor);
    LabelFont labelFont;
    for (std::size_t index = 0UZ; index < tabs.size(); ++index) {
        drawLabel(drawList, tabRegions[index], tabs[index].label, colorU32(&LcarsPalette::segmentText), ImVec2{1.f, .5f});
    }
    drawList->PopClipRect();
    return result;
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

namespace {

constexpr const char* kFramedPopupContentsId = "##framedPopupContents";

[[nodiscard]] ImVec2 popupBandsSize() {
    const auto& sizes = LookAndFeel::instance().lcars;
    return ImVec2{2.f * sizes.popupSideThickness, 2.f * sizes.popupEdgeThickness};
}

/// whether ImGui sizes the current window to its contents every frame
[[nodiscard]] bool isCurrentWindowAlwaysAutoResized() { return (ImGui::GetCurrentWindow()->Flags & ImGuiWindowFlags_AlwaysAutoResize) != 0; }

void drawPopupFrame() {
    const auto&  sizes = LookAndFeel::instance().lcars;
    const ImRect windowRect{ImGui::GetWindowPos(), ImGui::GetWindowPos() + ImGui::GetWindowSize()};
    const Frame  frame{
         .outer         = windowRect,
         .bands         = Bands{.left = sizes.popupSideThickness, .top = sizes.popupEdgeThickness, .right = sizes.popupSideThickness, .bottom = sizes.popupEdgeThickness},
         .outerRounding = sizes.popupOuterRounding,
         .innerRounding = sizes.popupInnerRounding,
    };

    // two cuts across the middle: an upside down U above, a short middle segment and a U below
    const float  middleHeight = sizes.popupMiddleSegmentFraction * windowRect.GetHeight();
    const float  middleTop    = windowRect.GetCenter().y - .5f * middleHeight;
    const float  middleBottom = windowRect.GetCenter().y + .5f * middleHeight;
    const float  halfGap      = .5f * sizes.segmentGap;
    const ImRect top          = lcars::pixelAligned(ImRect{windowRect.Min, ImVec2{windowRect.Max.x, middleTop - halfGap}});
    const ImRect middle       = lcars::pixelAligned(ImRect{ImVec2{windowRect.Min.x, middleTop + halfGap}, ImVec2{windowRect.Max.x, middleBottom - halfGap}});
    const ImRect bottom       = lcars::pixelAligned(ImRect{ImVec2{windowRect.Min.x, middleBottom + halfGap}, windowRect.Max});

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

} // namespace

PopupFrameStyle::PopupFrameStyle() {
    const auto& sizes = LookAndFeel::instance().lcars;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{sizes.popupSideThickness, sizes.popupEdgeThickness});
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, sizes.popupOuterRounding);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0.f);
}

PopupFrameStyle::~PopupFrameStyle() { ImGui::PopStyleVar(3); }

FramedPopupContentsSizing framedPopupContentsSizing() {
    // ImGui has no getters for what SetNextWindowSize() and SetNextWindowSizeConstraints() set
    const ImGuiNextWindowData& next  = ImGui::GetCurrentContext()->NextWindowData;
    const ImVec2               bands = popupBandsSize();
    // as ImGui limits the size of popups in CalcWindowAutoFitSize()
    ImVec2 maxSize = ImGui::GetMainViewport()->WorkSize - ImGui::GetStyle().DisplaySafeAreaPadding * 2.f;
    ImVec2 minSize{};
    if ((next.HasFlags & ImGuiNextWindowDataFlags_HasSizeConstraint) != 0) {
        maxSize = ImMin(maxSize, next.SizeConstraintRect.Max);
        minSize = next.SizeConstraintRect.Min;
    }
    FramedPopupContentsSizing sizing{
        .minSize = ImMax(minSize - bands, ImVec2{}),
        .maxSize = ImMax(maxSize - bands, ImVec2{}),
    };
    if ((next.HasFlags & ImGuiNextWindowDataFlags_HasSize) != 0) {
        sizing.size                = ImVec2{next.SizeVal.x > 0.f ? next.SizeVal.x - bands.x : 0.f, next.SizeVal.y > 0.f ? next.SizeVal.y - bands.y : 0.f};
        sizing.isSizeSetEveryFrame = next.SizeCond == ImGuiCond_Always;
    }
    sizing.maxSize = ImMax(sizing.maxSize, sizing.minSize);
    return sizing;
}

void beginFramedPopupContents(const FramedPopupContentsSizing& sizing) {
    drawPopupFrame();
    const ImGuiID popupIdScope = ImGui::GetCurrentWindow()->IDStack.back();
    if (!isCurrentWindowAlwaysAutoResized()) {
        ImGui::BeginChild(kFramedPopupContentsId, ImVec2{}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
    } else {
        // like the popup, sized to the contents, except where a size was set for the popup at this frame
        const ImVec2 size = sizing.isSizeSetEveryFrame || ImGui::IsWindowAppearing() ? sizing.size : ImVec2{};
        ImGui::SetNextWindowSizeConstraints(sizing.minSize, sizing.maxSize);
        ImGui::BeginChild(kFramedPopupContentsId, size, ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
    }
    ImGui::PushOverrideID(popupIdScope); // the contents have the IDs they would have in a popup without a frame
    ImGui::BeginGroup();
}

void endFramedPopup(void (*endPopup)()) {
    if (LookAndFeel::instance().isLcars()) {
        ImGui::EndGroup();
        const ImVec2 contentsSize = ImGui::GetItemRectSize() + ImGui::GetStyle().WindowPadding * 2.f;
        ImGui::PopID();
        ImGui::EndChild();
        if (isCurrentWindowAlwaysAutoResized() || ImGui::IsWindowAppearing()) {
            // the popup is sized to the contents at this frame, as if they were not in a child window, which would take
            // on their size a frame later than the popup: the popup would take another frame to fit them
            ImGui::SetCursorScreenPos(ImGui::GetItemRectMin());
            ImGui::Dummy(contentsSize);
        }
    }
    endPopup();
}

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
