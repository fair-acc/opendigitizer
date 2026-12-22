#ifndef OPENDIGITIZER_UI_COMPONENTS_BLOCKSHAPE_HPP
#define OPENDIGITIZER_UI_COMPONENTS_BLOCKSHAPE_HPP

#include "../common/LookAndFeel.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <gnuradio-4.0/annotated.hpp>

#include <algorithm>
#include <initializer_list>
#include <utility>
#include <vector>

namespace gr::od {

/// `mirrored`: flipped left to right, for a block drawn right to left
inline void drawBlockShape(ImDrawList& drawList, const ImRect& rect, gr::BlockShape shape, ImU32 fill, ImU32 border, float borderWidth, float rounding, bool mirrored = false) {
    const LookAndFeel::Flowgraph& flowgraph = LookAndFeel::instance().flowgraph;
    const ImVec2                  min       = rect.Min;
    const ImVec2                  max       = rect.Max;
    const ImVec2                  mid       = rect.GetCenter();
    const auto                    flippedX  = [&](float x) { return mirrored ? min.x + max.x - x : x; };
    const auto                    polygon   = [&](std::initializer_list<ImVec2> points) {
        std::vector<ImVec2> placed(points);
        for (ImVec2& point : placed) {
            point.x = flippedX(point.x);
        }
        if (mirrored) {
            std::ranges::reverse(placed); // keeps the winding AddConcavePolyFilled expects
        }
        drawList.AddConcavePolyFilled(placed.data(), static_cast<int>(placed.size()), fill);
        drawList.AddPolyline(placed.data(), static_cast<int>(placed.size()), border, ImDrawFlags_Closed, borderWidth);
    };
    const auto roundedRect = [&](float corner) {
        drawList.AddRectFilled(min, max, fill, corner);
        drawList.AddRect(min, max, border, corner, ImDrawFlags_None, borderWidth);
    };
    const auto closingBar = [&](float x) {
        const float half = flowgraph.sourceBarWidth / 2.f;
        drawList.AddRectFilled(ImVec2{flippedX(x) - half, min.y}, ImVec2{flippedX(x) + half, max.y}, border);
    };
    const float inset = rect.GetHeight() * flowgraph.routingInsetPerHeight;
    const float point = std::min(flowgraph.sourcePointDepth, rect.GetWidth() / 2.f);
    using enum gr::BlockShape;
    switch (shape) {
    case rectangle: roundedRect(rounding); return;
    case pill: roundedRect(std::min(rect.GetWidth(), rect.GetHeight()) / 2.f); return;
    case circle:
        drawList.AddEllipseFilled(mid, rect.GetSize() / 2.f, fill);
        drawList.AddEllipse(mid, rect.GetSize() / 2.f, border, 0.f, 0, borderWidth);
        return;
    case triangle: polygon({min, ImVec2{max.x, mid.y}, ImVec2{min.x, max.y}}); return;
    case merging: polygon({min, ImVec2{max.x, min.y + inset}, ImVec2{max.x, max.y - inset}, ImVec2{min.x, max.y}}); return;
    case splitting: polygon({ImVec2{min.x, min.y + inset}, ImVec2{max.x, min.y}, max, ImVec2{min.x, max.y - inset}}); return;
    case source:
        polygon({min, ImVec2{max.x - point, min.y}, ImVec2{max.x, mid.y}, ImVec2{max.x - point, max.y}, ImVec2{min.x, max.y}});
        closingBar(min.x + flowgraph.sourceBarWidth / 2.f);
        return;
    case sink:
        polygon({min, ImVec2{max.x, min.y}, max, ImVec2{min.x, max.y}, ImVec2{min.x + point, mid.y}});
        closingBar(max.x - flowgraph.sourceBarWidth / 2.f);
        return;
    case diamond: polygon({ImVec2{mid.x, min.y}, ImVec2{max.x, mid.y}, ImVec2{mid.x, max.y}, ImVec2{min.x, mid.y}}); return;
    case cylinder: {
        const ImVec2 cap{rect.GetWidth() / 2.f, std::min(rect.GetHeight() * flowgraph.cylinderCapPerHeight, rect.GetWidth() * flowgraph.cylinderMaxCapPerWidth)};
        drawList.AddRectFilled(ImVec2{min.x, min.y + cap.y}, ImVec2{max.x, max.y - cap.y}, fill);
        drawList.AddEllipseFilled(ImVec2{mid.x, max.y - cap.y}, cap, fill);
        drawList.AddEllipseFilled(ImVec2{mid.x, min.y + cap.y}, cap, fill);
        drawList.AddEllipse(ImVec2{mid.x, min.y + cap.y}, cap, border, 0.f, 0, borderWidth);
        drawList.PathEllipticalArcTo(ImVec2{mid.x, max.y - cap.y}, cap, 0.f, 0.f, IM_PI);
        drawList.PathStroke(border, ImDrawFlags_None, borderWidth);
        drawList.AddLine(ImVec2{min.x, min.y + cap.y}, ImVec2{min.x, max.y - cap.y}, border, borderWidth);
        drawList.AddLine(ImVec2{max.x, min.y + cap.y}, ImVec2{max.x, max.y - cap.y}, border, borderWidth);
        return;
    }
    }
    std::unreachable();
}

} // namespace gr::od

#endif // OPENDIGITIZER_UI_COMPONENTS_BLOCKSHAPE_HPP
