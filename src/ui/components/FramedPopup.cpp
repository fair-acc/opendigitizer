#include "FramedPopup.hpp"

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "ThemeLayout.hpp"

#include <imgui_internal.h>

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace gr::od {

namespace {

constexpr const char*      kFramedPopupContentsId = "##framedPopupContents";
constexpr std::string_view kPopupContentsWidget   = "popupContents";

[[nodiscard]] std::vector<bool> displayedNodesOfFrame(const layout::SvgLayout& frame) { return layout::resolveDisplayedNodes(frame, {}).isDisplayed; }

[[nodiscard]] layout::NodeRegionRects placeFrameInRect(const layout::SvgLayout& frame, const ImRect& rect) { return layout::resolveLayout(frame, displayedNodesOfFrame(frame), rect, {}); }

[[nodiscard]] ImRect rectOfPopupContents(const layout::SvgLayout& frame, const layout::NodeRegionRects& placed) { //
    return components::rectOfWidgetInPlacedLayout(frame, placed, kPopupContentsWidget).value_or(ImRect{});
}

[[nodiscard]] bool isCurrentWindowAlwaysAutoResized() { return (ImGui::GetCurrentWindow()->Flags & ImGuiWindowFlags_AlwaysAutoResize) != 0; }

[[nodiscard]] bool isCurrentWindowFramedPopupContents() { return std::string_view(ImGui::GetCurrentWindow()->Name).contains(kFramedPopupContentsId); }

[[nodiscard]] ImVec2 measureCurrentWindowFittingContents() {
    // as CalcWindowContentSizes() and CalcWindowAutoFitSize() in imgui.cpp fit a window to ContentSizeIdeal
    const ImGuiWindow& window = *ImGui::GetCurrentWindow();
    return ImTrunc(ImMax(window.DC.CursorMaxPos, window.DC.IdealMaxPos) - window.DC.CursorStartPos) + window.WindowPadding * 2.f + window.ScrollbarSizes;
}

/// a selectable or a menu item closes the popups only when its window is marked as a popup
void markCurrentWindowAsPopup() { ImGui::GetCurrentWindow()->Flags |= ImGuiWindowFlags_Popup; }
void unmarkCurrentWindowAsPopup() { ImGui::GetCurrentWindow()->Flags &= ~ImGuiWindowFlags_Popup; }

struct FramedPopupContentsSizing {
    ImVec2 size{}; // 0 == sized to the contents
    bool   isSizeSetEveryFrame = false;
    ImVec2 minSize{};
    ImVec2 maxSize{};
};

/// to be called before the popup's window begins, which takes the size and the constraints set for it
[[nodiscard]] FramedPopupContentsSizing calculateFramedPopupContentsSizing(const layout::SvgLayout& frame) {
    const ImRect viewport(ImVec2{}, ImGui::GetMainViewport()->Size);
    const ImVec2 frameAroundContents = viewport.GetSize() - rectOfPopupContents(frame, placeFrameInRect(frame, viewport)).GetSize();
    // ImGui has no getters for what SetNextWindowSize() and SetNextWindowSizeConstraints() set
    const ImGuiNextWindowData& next = ImGui::GetCurrentContext()->NextWindowData;
    // as ImGui limits the size of popups in CalcWindowAutoFitSize()
    ImVec2 maxSize = ImGui::GetMainViewport()->WorkSize - ImGui::GetStyle().DisplaySafeAreaPadding * 2.f;
    ImVec2 minSize{};
    if ((next.HasFlags & ImGuiNextWindowDataFlags_HasSizeConstraint) != 0) {
        maxSize = ImMin(maxSize, next.SizeConstraintRect.Max);
        minSize = next.SizeConstraintRect.Min;
    }
    FramedPopupContentsSizing sizing{
        .size                = ImVec2{},
        .isSizeSetEveryFrame = false,
        .minSize             = ImMax(minSize - frameAroundContents, ImVec2{}),
        .maxSize             = ImMax(maxSize - frameAroundContents, ImVec2{}),
    };
    if ((next.HasFlags & ImGuiNextWindowDataFlags_HasSize) != 0) {
        sizing.size                = ImMax(next.SizeVal - frameAroundContents, ImVec2{});
        sizing.isSizeSetEveryFrame = next.SizeCond == ImGuiCond_Always;
    }
    sizing.maxSize = ImMax(sizing.maxSize, sizing.minSize);
    return sizing;
}

/// draws `frame` in the current window and begins the child window inside it which holds the contents
void beginFramedPopupContents(const layout::SvgLayout& frame, const FramedPopupContentsSizing& sizing) {
    const ImRect                  window(ImGui::GetWindowPos(), ImGui::GetWindowPos() + ImGui::GetWindowSize());
    const layout::NodeRegionRects placed = placeFrameInRect(frame, window);
    components::drawPlacedLayout(frame, placed, [](std::size_t, const ImRect&) {});
    const ImRect  contents     = rectOfPopupContents(frame, placed);
    const ImGuiID popupIdScope = ImGui::GetCurrentWindow()->IDStack.back();
    ImGui::SetCursorScreenPos(contents.Min);
    if (!isCurrentWindowAlwaysAutoResized()) {
        ImGui::BeginChild(kFramedPopupContentsId, ImMax(contents.GetSize(), ImVec2{1.f, 1.f}), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
    } else {
        // like the popup, sized to the contents, except where a size was set for the popup at this frame
        const ImVec2 size = sizing.isSizeSetEveryFrame || ImGui::IsWindowAppearing() ? sizing.size : ImVec2{};
        ImGui::SetNextWindowSizeConstraints(sizing.minSize, sizing.maxSize);
        ImGui::BeginChild(kFramedPopupContentsId, size, ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
    }
    // the contents have the IDs they would have in a popup without a frame, and behave as in one
    ImGui::PushOverrideID(popupIdScope);
    markCurrentWindowAsPopup();
}

} // namespace

const layout::SvgLayout* popupFrameLayoutOfTheme() {
    const std::string& uri = LookAndFeel::instance().popupFrameLayoutUri;
    if (uri.empty()) {
        return nullptr;
    }
    static components::LayoutOfUri loader("", kPopupContentsWidget);
    const layout::SvgLayout&       frame = loader.layoutOfUri(uri);
    return &frame == &loader.defaultLayout() ? nullptr : &frame;
}

bool beginFramedPopup(const std::function<bool(ImGuiWindowFlags)>& beginPopup) {
    const layout::SvgLayout* frame = popupFrameLayoutOfTheme();
    if (frame == nullptr) {
        return beginPopup(ImGuiWindowFlags_None);
    }
    const FramedPopupContentsSizing contentsSizing = calculateFramedPopupContentsSizing(*frame);
    const bool                      isOpen         = [&beginPopup] {
        // the frame draws the popup's background and border, the child window pads and scrolls the contents
        imw::StyleVar      padding(ImGuiStyleVar_WindowPadding, ImVec2{});
        imw::StyleFloatVar borderSize(ImGuiStyleVar_PopupBorderSize, 0.f);
        ImGui::SetNextWindowBgAlpha(0.f); // also for a menu's window, which takes no flags
        return beginPopup(ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    }();
    if (isOpen) {
        beginFramedPopupContents(*frame, contentsSizing);
    }
    return isOpen;
}

void endFramedPopup(void (*endPopup)()) {
    if (isCurrentWindowFramedPopupContents()) {
        const ImVec2 contentsSize = measureCurrentWindowFittingContents();
        unmarkCurrentWindowAsPopup();
        ImGui::PopID();
        ImGui::EndChild();
        const layout::SvgLayout* frame = popupFrameLayoutOfTheme();
        if (frame != nullptr && (isCurrentWindowAlwaysAutoResized() || ImGui::IsWindowAppearing())) {
            // the popup is sized to the contents at this frame, as if they were not in a child window, which would take
            // on their size a frame later than the popup: the popup would take another frame to fit them
            ImGui::SetCursorScreenPos(ImGui::GetWindowPos());
            ImGui::Dummy(layout::calculateLayoutPreferredSize(*frame, displayedNodesOfFrame(*frame), {{std::string(kPopupContentsWidget), {.size = contentsSize, .widthPerHeight = 0.f}}}));
        }
    }
    endPopup();
}

} // namespace gr::od
