#ifndef OPENDIGITIZER_UI_COMPONENTS_LCARS_OUTLINE_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_LCARS_OUTLINE_HPP_

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <span>
#include <vector>

namespace gr::od::lcars {

struct Outline {
    ImRect outer;
    float  sideBandThickness = 0.f;
    float  edgeBandThickness = 0.f;
    float  outerRounding     = 0.f;
    float  innerRounding     = 0.f;

    [[nodiscard]] ImRect inner() const { //
        return ImRect{outer.Min + ImVec2{sideBandThickness, edgeBandThickness}, outer.Max - ImVec2{sideBandThickness, edgeBandThickness}};
    }
};

struct Segment {
    ImRect region;
    ImU32  color;
};

void                                  drawOutline(ImDrawList* drawList, const Outline& outline, std::span<const Segment> segments);
[[nodiscard]] std::array<ImRect, 3UZ> regionsOfThreeSegmentsAlongAxis(const ImRect& outer, ImGuiAxis axis, float middleFraction, float gap);
[[nodiscard]] std::vector<ImRect>     regionsOfColumnBetweenGaps(const ImRect& column, std::span<const ImRect> gaps, float margin);
[[nodiscard]] ImRect                  makeRectPixelAligned(const ImRect& rect);

} // namespace gr::od::lcars

#endif
