#ifndef OPENDIGITIZER_UI_COMPONENTS_LCARS_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_LCARS_HPP_

#include <imgui.h>
#include <imgui_internal.h>

#include <concepts>
#include <cstddef>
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

/// `text` in upper case, as LCARS labels are written
[[nodiscard]] std::string upperCase(std::string_view text);

/// `text` in the current font and `color`, placed in `region` at `align` (0: left or top, 1: right or bottom) inside a
/// padding of ImGuiStyle::FramePadding, cut off with an ellipsis where it is too wide
void drawLabel(ImDrawList* drawList, const ImRect& region, std::string_view text, ImU32 color, ImVec2 align);

/// the width of a segment holding `text` in a drawLabel() padding
[[nodiscard]] float calcLabelSegmentWidth(std::string_view text);

/// the size of LookAndFeel::fontLcarsLabel() for the labels of tabs
[[nodiscard]] float labelFontSize();

/// pushes LookAndFeel::fontLcarsLabel() at labelFontSize()
struct LabelFont {
    LabelFont();
    ~LabelFont();
    LabelFont(const LabelFont&)            = delete;
    LabelFont& operator=(const LabelFont&) = delete;
};

/// a tab segment of drawTabbedFrame()
struct Tab {
    const char* id;
    const char* label; // in upper case
    bool        selected = false;
};

struct TabbedFrameResult {
    std::optional<std::size_t> clickedTab; // index into the tabs
    ImRect                     inside;     // inside the bands, less LookAndFeel::Lcars::TabbedFrame::contentGap
};

/// a frame reaching `outer`, open on the right: a band along the top as high as a frame, with a tab segment for each of
/// `tabs`, down the left side and along the bottom
[[nodiscard]] TabbedFrameResult drawTabbedFrame(ImDrawList* drawList, const ImRect& outer, std::span<const Tab> tabs, const LookAndFeel::Lcars::TabbedFrame& sizes, ImU32 insideColor);

struct SegmentButton {
    bool  clicked = false;
    ImU32 color   = 0; // the tab colour for its state: LcarsPalette::tab, tabHovered, tabActive or tabSelected
};

/// an invisible button covering `region`, to be drawn as a segment in the returned colour
[[nodiscard]] SegmentButton segmentButton(const char* id, const ImRect& region, bool selected);

/// LookAndFeel colour as drawn now, with the current ImGuiStyle::Alpha
[[nodiscard]] ImU32 colorU32(ImVec4 LcarsPalette::*color);

/// the style a popup needs to leave room for its frame: in scope while the popup's window begins, not inside it
struct PopupFrameStyle {
    PopupFrameStyle();
    ~PopupFrameStyle();
    PopupFrameStyle(const PopupFrameStyle&)            = delete;
    PopupFrameStyle& operator=(const PopupFrameStyle&) = delete;
};

/// the sizes the contents of a framed popup may take, from the size and the constraints set for the popup's window
struct FramedPopupContentsSizing {
    ImVec2 size{}; // 0 on an axis: sized to the contents
    bool   isSizeSetEveryFrame = false;
    ImVec2 minSize{};
    ImVec2 maxSize{};
};

/// to be called before the popup's window begins, which takes the size and the constraints set for it
[[nodiscard]] FramedPopupContentsSizing framedPopupContentsSizing();

/// draws the popup frame around the current window and begins the child window inside it which holds the contents
void beginFramedPopupContents(const FramedPopupContentsSizing& sizing);

/// begins a popup with `beginPopup`, which gets the window flags to add, and in the LCARS theme draws the popup frame
/// around a child window holding its contents, so that their scrollbar and their padding lie inside the frame
///
/// end it with endFramedPopup()
template<std::invocable<ImGuiWindowFlags> BeginPopup>
bool beginFramedPopup(BeginPopup&& beginPopup) {
    if (!LookAndFeel::instance().isLcars()) {
        return std::forward<BeginPopup>(beginPopup)(ImGuiWindowFlags_None);
    }
    const FramedPopupContentsSizing contentsSizing = framedPopupContentsSizing();
    const bool                      isOpen         = [&beginPopup] {
        PopupFrameStyle frameStyle;
        return std::forward<BeginPopup>(beginPopup)(ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse); // the child window scrolls
    }();
    if (isOpen) {
        beginFramedPopupContents(contentsSizing);
    }
    return isOpen;
}

/// ends a popup begun by beginFramedPopup() which is open, with `endPopup`
void endFramedPopup(void (*endPopup)() = &ImGui::EndPopup);

/// the frame around a graph preview in the dock, which reaches `rect`; the preview goes inside it
[[nodiscard]] Frame graphPreviewFrame(const ImRect& rect);
/// `highlightColor` unset: the segments in their frame colours
void drawGraphPreviewFrame(ImDrawList* drawList, const Frame& frame, std::optional<ImU32> highlightColor, ImU32 insideColor);

} // namespace gr::od::lcars

#endif
