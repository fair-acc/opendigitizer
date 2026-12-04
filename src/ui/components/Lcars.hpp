#ifndef OPENDIGITIZER_UI_COMPONENTS_LCARS_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_LCARS_HPP_

#include <imgui.h>
#include <imgui_internal.h>

#include <concepts>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../common/LookAndFeel.hpp"

/// Drawing in the style of the LCARS theme: rectangles inside a frame of coloured bands with rounded corners, the bands
/// split into segments of different colours. The vertical bands of a frame are its sides, the horizontal ones its edges.
namespace gr::od::lcars {

/// the thickness of each band of a frame; 0: the frame is open on that side
struct Bands {
    float left   = 0.f;
    float top    = 0.f;
    float right  = 0.f;
    float bottom = 0.f;
};

struct Frame {
    ImRect outer;
    Bands  bands;
    float  outerRounding = 0.f; // of the corners where two bands meet
    float  innerRounding = 0.f;

    /// the rectangle inside the bands; towards an open side it reaches the outer edge
    [[nodiscard]] ImRect inner() const;
};

/// a part of a frame's bands drawn in one colour
struct Segment {
    ImRect region; // the bands inside it are drawn, so a region may reach across the inside of the frame
    ImU32  color;
    // the segment holds the end of a band at an open side of the frame and is rounded off there like a pill; its region
    // must lie inside that band
    bool roundedEnd = false;
};

/// fills the bands of `frame` which lie in `segments`, and the inside of the frame with `insideColor`
void drawFrame(ImDrawList* drawList, const Frame& frame, std::span<const Segment> segments, ImU32 insideColor);

/// a rectangle with its boundaries on whole pixels, so that the cuts between segments are sharp
[[nodiscard]] ImRect pixelAligned(const ImRect& rect);

/// the parts of the column [`left`, `right`] between `top` and `bottom` which `gaps` leave free, each gap widened by `margin`
[[nodiscard]] std::vector<ImRect> regionsBetweenGaps(float left, float right, float top, float bottom, std::span<const std::pair<float, float>> gaps, float margin);

/// the size of `text` in the current font at `fontSize`, with its glyphs narrowed to `horizontalScale` of their width
[[nodiscard]] ImVec2 calcCondensedTextSize(std::string_view text, float fontSize, float horizontalScale);
void                 drawCondensedText(ImDrawList* drawList, ImVec2 position, ImU32 color, std::string_view text, float fontSize, float horizontalScale);

/// `text` in upper case, as LCARS labels are written
[[nodiscard]] std::string upperCase(std::string_view text);

/// `text` in the current font, condensed by LookAndFeel::Lcars::labelHorizontalScale, placed in `region` at `align`
/// (0: left or top, 1: right or bottom) inside a padding of ImGuiStyle::FramePadding
void drawLabel(ImDrawList* drawList, const ImRect& region, std::string_view text, ImU32 color, ImVec2 align);

struct SegmentButton {
    bool  clicked = false;
    ImU32 color   = 0; // the tab colour for its state: LcarsPalette::tab, tabHovered, tabActive or tabSelected
};

/// an invisible button covering `region`, to be drawn as a segment in the returned colour
[[nodiscard]] SegmentButton segmentButton(const char* id, const ImRect& region, bool selected);

/// LookAndFeel colour as drawn now, with the current ImGuiStyle::Alpha
[[nodiscard]] ImU32 colorU32(ImVec4 LcarsPalette::*color);

/// the frame drawn around popups
[[nodiscard]] Frame popupFrame(const ImRect& windowRect);
/// draws the popup frame around the current window, which must have been begun inside a PopupFrameStyle
void drawPopupFrame();

/// the style a popup needs to leave room for its frame: in scope while the popup's window begins, not inside it
struct PopupFrameStyle {
    PopupFrameStyle();
    ~PopupFrameStyle();
    PopupFrameStyle(const PopupFrameStyle&)            = delete;
    PopupFrameStyle& operator=(const PopupFrameStyle&) = delete;
};

/// begins a popup with `beginPopup` and, in the LCARS theme, draws the popup frame around its contents
template<std::invocable BeginPopup>
bool beginFramedPopup(BeginPopup&& beginPopup) {
    if (!LookAndFeel::instance().isLcars()) {
        return std::forward<BeginPopup>(beginPopup)();
    }
    const bool isOpen = [&beginPopup] {
        PopupFrameStyle frameStyle;
        return std::forward<BeginPopup>(beginPopup)();
    }();
    if (isOpen) {
        drawPopupFrame();
    }
    return isOpen;
}

/// the frame around a graph preview in the dock, which reaches `rect`; the preview goes inside it
[[nodiscard]] Frame graphPreviewFrame(const ImRect& rect);
/// `highlightColor` unset: the segments in their frame colours
void drawGraphPreviewFrame(ImDrawList* drawList, const Frame& frame, std::optional<ImU32> highlightColor, ImU32 insideColor);

} // namespace gr::od::lcars

#endif
