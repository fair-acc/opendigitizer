#ifndef OPENDIGITIZER_UI_COMPONENTS_BLOCKSHAPE_HPP
#define OPENDIGITIZER_UI_COMPONENTS_BLOCKSHAPE_HPP

#include "../FlowgraphLayout.hpp"
#include "../common/LookAndFeel.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <gnuradio-4.0/annotated.hpp>

#include <algorithm>
#include <initializer_list>
#include <utility>
#include <vector>

namespace gr::od {

/// turned as the block's ports: a box turned top to bottom holds the shape drawn left to right in its swapped box, mirrored at the diagonal
inline void drawBlockShape(ImDrawList& drawList, const ImRect& rect, gr::BlockShape shape, ImU32 fill, ImU32 border, float borderWidth, float rounding, flowgraph_layout::Orientation orientation = flowgraph_layout::Orientation::leftToRight) {
    using enum flowgraph_layout::Orientation;
    const LookAndFeel::Flowgraph& flowgraph = LookAndFeel::instance().flowgraph;
    const ImVec2                  min       = rect.Min;
    const ImVec2                  max       = flowgraph_layout::isTurned(orientation) ? min + ImVec2{rect.GetHeight(), rect.GetWidth()} : rect.Max; // of the shape drawn left to right
    const ImVec2                  mid       = (min + max) / 2.f;
    const auto                    placed    = [&](ImVec2 point) {
        switch (orientation) {
        case rightToLeft: return ImVec2{min.x + max.x - point.x, point.y};
        case topToBottom: return ImVec2{min.x + point.y - min.y, min.y + point.x - min.x};
        case bottomToTop: return ImVec2{min.x + point.y - min.y, rect.Max.y - (point.x - min.x)};
        default: return point;
        }
    };
    const auto polygon = [&](std::initializer_list<ImVec2> points) {
        std::vector<ImVec2> drawn(points);
        std::ranges::transform(drawn, drawn.begin(), placed);
        if (orientation == rightToLeft || orientation == topToBottom) {
            std::ranges::reverse(drawn); // keeps the winding AddConcavePolyFilled expects
        }
        drawList.AddConcavePolyFilled(drawn.data(), static_cast<int>(drawn.size()), fill);
        drawList.AddPolyline(drawn.data(), static_cast<int>(drawn.size()), border, ImDrawFlags_Closed, borderWidth);
    };
    const auto roundedRect = [&](float corner) {
        drawList.AddRectFilled(rect.Min, rect.Max, fill, corner);
        drawList.AddRect(rect.Min, rect.Max, border, corner, ImDrawFlags_None, borderWidth);
    };
    const auto closingBar = [&](float x) {
        const float  half = flowgraph.sourceBarWidth / 2.f;
        const ImVec2 from = placed(ImVec2{x - half, min.y});
        const ImVec2 to   = placed(ImVec2{x + half, max.y});
        drawList.AddRectFilled(ImMin(from, to), ImMax(from, to), border);
    };
    const float inset = (max.y - min.y) * flowgraph.routingInsetPerHeight;
    const float point = std::min(flowgraph.sourcePointDepth, (max.x - min.x) / 2.f);
    using enum gr::BlockShape;
    switch (shape) {
    case rectangle: roundedRect(rounding); return;
    case pill: roundedRect(std::min(rect.GetWidth(), rect.GetHeight()) / 2.f); return;
    case circle:
        drawList.AddEllipseFilled(rect.GetCenter(), rect.GetSize() / 2.f, fill);
        drawList.AddEllipse(rect.GetCenter(), rect.GetSize() / 2.f, border, 0.f, 0, borderWidth);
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
    case cylinder: { // a drum standing upright in its box, however turned
        const ImVec2 topLeft     = rect.Min;
        const ImVec2 bottomRight = rect.Max;
        const ImVec2 centre      = rect.GetCenter();
        const ImVec2 cap{rect.GetWidth() / 2.f, std::min(rect.GetHeight() * flowgraph.cylinderCapPerHeight, rect.GetWidth() * flowgraph.cylinderMaxCapPerWidth)};
        drawList.AddRectFilled(ImVec2{topLeft.x, topLeft.y + cap.y}, ImVec2{bottomRight.x, bottomRight.y - cap.y}, fill);
        drawList.AddEllipseFilled(ImVec2{centre.x, bottomRight.y - cap.y}, cap, fill);
        drawList.AddEllipseFilled(ImVec2{centre.x, topLeft.y + cap.y}, cap, fill);
        drawList.AddEllipse(ImVec2{centre.x, topLeft.y + cap.y}, cap, border, 0.f, 0, borderWidth);
        drawList.PathEllipticalArcTo(ImVec2{centre.x, bottomRight.y - cap.y}, cap, 0.f, 0.f, IM_PI);
        drawList.PathStroke(border, ImDrawFlags_None, borderWidth);
        drawList.AddLine(ImVec2{topLeft.x, topLeft.y + cap.y}, ImVec2{topLeft.x, bottomRight.y - cap.y}, border, borderWidth);
        drawList.AddLine(ImVec2{bottomRight.x, topLeft.y + cap.y}, ImVec2{bottomRight.x, bottomRight.y - cap.y}, border, borderWidth);
        return;
    }
    }
    std::unreachable();
}

} // namespace gr::od

#endif // OPENDIGITIZER_UI_COMPONENTS_BLOCKSHAPE_HPP
