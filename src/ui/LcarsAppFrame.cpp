#include "LcarsAppFrame.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <vector>

#include "common/Imw.hpp"
#include "common/LookAndFeel.hpp"
#include "components/Lcars.hpp"
#include "components/PopupMenu.hpp"

namespace gr::od {

namespace {

constexpr const char* kChartsIcon        = "\u{f201}";
constexpr const char* kFlowgraphIcon     = "\u{f542}";
constexpr const char* kDashboardsIcon    = "\u{f802}";
constexpr const char* kDeveloperMenuIcon = "\u{f085}";

constexpr const char* kIdScope          = "LcarsAppFrame";
constexpr const char* kStatusBarIdScope = "##StatusBar";

struct PageTab {
    const char* id;
    const char* icon;
    const char* label;
    const char* tooltip;
    ViewMode    mode;
};

constexpr std::array kPageTabs{
    PageTab{.id = "##chartsTab", .icon = kChartsIcon, .label = "CHARTS", .tooltip = "switch to chart view", .mode = ViewMode::INTERACTION},
    PageTab{.id = "##flowgraphTab", .icon = kFlowgraphIcon, .label = "FLOWGRAPH", .tooltip = "click to edit flow-graph", .mode = ViewMode::FLOWGRAPH},
    PageTab{.id = "##dashboardsTab", .icon = kDashboardsIcon, .label = "DASHBOARDS", .tooltip = "click to open/save new dashboards", .mode = ViewMode::OPEN_SAVE_DASHBOARD},
};

[[nodiscard]] bool isShownBy(const PageTab& tab, ViewMode shownMode) { return tab.mode == shownMode || (tab.mode == ViewMode::INTERACTION && shownMode == ViewMode::LAYOUT); }

[[nodiscard]] ImFont* tabIconFont() { return LookAndFeel::instance().fontIconsSolidLarge; }

[[nodiscard]] float widestTabIcon() {
    imw::Font iconFont(tabIconFont());
    float     widest = 0.f;
    for (const PageTab& tab : kPageTabs) {
        widest = std::max(widest, ImGui::CalcTextSize(tab.icon).x);
    }
    return widest;
}

[[nodiscard]] float widestTabLabel() {
    lcars::LabelFont labelFont;
    float            widest = 0.f;
    for (const PageTab& tab : kPageTabs) {
        widest = std::max(widest, ImGui::CalcTextSize(tab.label).x);
    }
    return widest;
}

/// the title is drawn as tall as the top band: its capital letters reach from the band's top to its bottom
struct TitleFont {
    float size;
    float capitalTop; // of the glyphs, below the position passed to AddText()
};

[[nodiscard]] TitleFont titleFontFor(float bandHeight) {
    ImFont*            font          = LookAndFeel::instance().fontLcarsLabel();
    const float        referenceSize = font->LegacySize;
    imw::FontWithSize  referenceFont(font, referenceSize);
    const ImFontGlyph* capital       = ImGui::GetFontBaked()->FindGlyph('H');
    const float        capitalHeight = capital != nullptr ? capital->Y1 - capital->Y0 : referenceSize;
    const float        scale         = bandHeight / std::max(capitalHeight, 1.f);
    return TitleFont{.size = referenceSize * scale, .capitalTop = (capital != nullptr ? capital->Y0 : 0.f) * scale};
}

struct FrameLayout {
    lcars::Frame                         frame;
    float                                sideGap = 0.f; // between a text in a gap of a band and the segments beside it
    ImRect                               topElbow{};
    ImRect                               titleLead{};
    ImRect                               titleGap{};
    ImRect                               topFiller{};
    ImRect                               clock{};
    ImRect                               developerMenuCap{};
    std::array<ImRect, kPageTabs.size()> tabs{};
    ImRect                               bottomElbow{};
    ImRect                               logLevels{};
    ImRect                               logPreview{};
    ImRect                               statusBlocksGap{};
    ImRect                               version{};
    ImRect                               bottomCap{};
    ImRect                               content{};
};

[[nodiscard]] float logLevelDotSocketRadius() { return StatusBarView::logLevelDotRadius() * LookAndFeel::instance().lcars.logLevelDotSocketScale; }

[[nodiscard]] FrameLayout layOut(const LcarsAppFrameParameters& parameters, float titleWidth, float clockWidth) {
    const auto&  sizes   = LookAndFeel::instance().lcars;
    const auto&  style   = ImGui::GetStyle();
    const ImRect outer   = {ImGui::GetWindowPos() + style.WindowPadding, ImGui::GetWindowPos() + ImGui::GetWindowSize() - style.WindowPadding};
    const float  topBand = components::AppHeader::height();
    const float  gap     = sizes.segmentGap;
    const float  sideGap = sizes.appTitleSideGapEms * ImGui::GetFontSize();

    const float tabLabelsWidth = gAppState.compact ? 0.f : sizes.appSideTabIconLabelGapEms * ImGui::GetFontSize() + widestTabLabel();
    const float leftBand       = 2.f * style.FramePadding.x + widestTabIcon() + tabLabelsWidth;
    const float bottomBand     = sizes.appBottomBandHeightFrameRatio * ImGui::GetFrameHeight();
    const float innerRounding  = sizes.appInnerRoundingTopBandRatio * topBand;
    const float elbowRight     = outer.Min.x + leftBand + innerRounding; // the cut just before the band curves
    const float bottomTop      = outer.Max.y - bottomBand;

    FrameLayout layout{
        .frame =
            lcars::Frame{
                .outer         = outer,
                .bands         = lcars::Bands{.left = leftBand, .top = topBand, .right = 0.f, .bottom = bottomBand},
                .outerRounding = sizes.appOuterRoundingTopBandRatio * topBand,
                .innerRounding = innerRounding,
            },
        .sideGap = sideGap,
    };

    layout.topElbow         = ImRect{outer.Min, ImVec2{elbowRight, outer.Min.y + topBand + innerRounding + sizes.appElbowExtensionTopBandRatio * topBand}};
    layout.titleLead        = ImRect{ImVec2{elbowRight + gap, outer.Min.y}, ImVec2{elbowRight + gap + topBand, outer.Min.y + topBand}};
    layout.developerMenuCap = ImRect{ImVec2{outer.Max.x - topBand, outer.Min.y}, ImVec2{outer.Max.x, outer.Min.y + topBand}};
    layout.clock            = ImRect{ImVec2{layout.developerMenuCap.Min.x - gap - clockWidth - 2.f * style.FramePadding.x, outer.Min.y}, ImVec2{layout.developerMenuCap.Min.x - gap, outer.Min.y + topBand}};
    const float titleRoom   = std::max(0.f, layout.clock.Min.x - gap - sizes.appTopBandFillerMinWidthEms * ImGui::GetFontSize() - layout.titleLead.Max.x - 2.f * sideGap);
    layout.titleGap         = ImRect{ImVec2{layout.titleLead.Max.x, outer.Min.y}, ImVec2{layout.titleLead.Max.x + std::min(titleWidth, titleRoom) + 2.f * sideGap, outer.Min.y + topBand}};
    layout.topFiller        = ImRect{ImVec2{layout.titleGap.Max.x, outer.Min.y}, ImVec2{layout.clock.Min.x - gap, outer.Min.y + topBand}};

    float tabTop = layout.topElbow.Max.y + gap;
    for (ImRect& tab : layout.tabs) {
        tab = ImRect{ImVec2{outer.Min.x, tabTop}, ImVec2{outer.Min.x + leftBand, tabTop + topBand}};
        tabTop += topBand + gap;
    }
    layout.bottomElbow = ImRect{ImVec2{outer.Min.x, tabTop}, ImVec2{elbowRight, outer.Max.y}};

    const float logLevelsWidth = 2.f * style.FramePadding.x + 6.f * logLevelDotSocketRadius() + 2.f * style.ItemInnerSpacing.x;
    layout.logLevels           = ImRect{ImVec2{elbowRight + gap, bottomTop}, ImVec2{elbowRight + gap + logLevelsWidth, outer.Max.y}};
    layout.bottomCap           = ImRect{ImVec2{outer.Max.x - bottomBand, bottomTop}, outer.Max};

    layout.version         = ImRect{ImVec2{layout.bottomCap.Min.x - gap - lcars::calcLabelSegmentWidth(parameters.statusBar.version), bottomTop}, ImVec2{layout.bottomCap.Min.x - gap, outer.Max.y}};
    const bool  withBlocks = parameters.session != nullptr && parameters.statusBar.hasBlocks(*parameters.session);
    const float blocksGap  = withBlocks ? parameters.statusBar._blocksWidth + 2.f * sideGap : gap;
    layout.statusBlocksGap = ImRect{ImVec2{layout.version.Min.x - blocksGap, bottomTop}, ImVec2{layout.version.Min.x, outer.Max.y}};
    layout.logPreview      = ImRect{ImVec2{layout.logLevels.Max.x + gap, bottomTop}, ImVec2{std::max(layout.logLevels.Max.x + gap, layout.statusBlocksGap.Min.x), outer.Max.y}};

    layout.content = ImRect{ImVec2{outer.Min.x + leftBand + sizes.appBandToContentGap, outer.Min.y + topBand + sizes.appBandToContentGap}, ImVec2{outer.Max.x, bottomTop - sizes.appBandToContentGap}};
    return layout;
}

struct SegmentColors {
    std::array<ImU32, kPageTabs.size()> tabs;
    ImU32                               developerMenu;
    ImU32                               logLevels;
    ImU32                               logPreview;
};

void drawTabLabels(ImDrawList* drawList, const FrameLayout& layout) {
    const ImU32  textColor = lcars::colorU32(&LcarsPalette::segmentText);
    const ImVec2 padding   = ImGui::GetStyle().FramePadding;
    for (std::size_t index = 0UZ; index < kPageTabs.size(); ++index) {
        const ImRect& region = layout.tabs[index];
        {
            imw::Font    iconFont(tabIconFont());
            const ImVec2 iconSize = ImGui::CalcTextSize(kPageTabs[index].icon);
            const float  iconLeft = gAppState.compact ? region.GetCenter().x - .5f * iconSize.x : region.Min.x + padding.x;
            drawList->AddText(ImVec2{iconLeft, region.GetCenter().y - .5f * iconSize.y}, textColor, kPageTabs[index].icon);
        }
        if (!gAppState.compact) {
            lcars::LabelFont labelFont;
            lcars::drawLabel(drawList, region, kPageTabs[index].label, textColor, ImVec2{1.f, 1.f});
        }
    }
}

void drawDeveloperMenuIcon(ImDrawList* drawList, const ImRect& cap) {
    imw::Font    iconFont(LookAndFeel::instance().fontIconsSolidBig);
    const ImVec2 iconSize = ImGui::CalcTextSize(kDeveloperMenuIcon);
    drawList->AddText(cap.GetCenter() - iconSize * .5f, lcars::colorU32(&LcarsPalette::segmentText), kDeveloperMenuIcon);
}

void drawLogLevelDots(ImDrawList* drawList, const ImRect& region) {
    const float socketRadius = logLevelDotSocketRadius();
    const ImU32 socketColor  = lcars::colorU32(&LcarsPalette::logLevelDotSocket);
    ImVec2      centre{region.Min.x + ImGui::GetStyle().FramePadding.x + socketRadius, region.GetCenter().y};
    for (const StatusBarView::LogLevelDot& dot : StatusBarView::logLevelDots()) {
        drawList->AddCircleFilled(centre, socketRadius, socketColor);
        StatusBarView::drawLogLevelDot(drawList, centre, dot);
        centre.x += 2.f * socketRadius + ImGui::GetStyle().ItemInnerSpacing.x;
    }
}

void drawTitle(ImDrawList* drawList, const FrameLayout& layout, std::string_view title, const TitleFont& titleFont) {
    const ImRect&     gap = layout.titleGap;
    imw::FontWithSize font(LookAndFeel::instance().fontLcarsLabel(), titleFont.size);
    const std::string text = lcars::upperCase(title);
    drawList->PushClipRect(ImVec2{gap.Min.x + layout.sideGap, gap.Min.y}, ImVec2{gap.Max.x - layout.sideGap, gap.Max.y}, true);
    drawList->AddText(ImVec2{gap.Min.x + layout.sideGap, gap.Min.y - titleFont.capitalTop}, lcars::colorU32(&LcarsPalette::title), text.c_str());
    drawList->PopClipRect();
}

void drawClock(ImDrawList* drawList, const FrameLayout& layout, const components::AppHeader::ClockTexts& clock) {
    const ImU32   color   = lcars::colorU32(&LcarsPalette::segmentText);
    const ImRect& segment = layout.clock;
    const float   right   = segment.Max.x - ImGui::GetStyle().FramePadding.x;
    if (gAppState.compact) {
        const ImVec2 size = ImGui::CalcTextSize(clock.utc.c_str());
        drawList->AddText(ImVec2{right - size.x, segment.GetCenter().y - .5f * size.y}, color, clock.utc.c_str());
        return;
    }
    drawList->AddText(ImVec2{right - ImGui::CalcTextSize(clock.local.c_str()).x, segment.Min.y}, color, clock.local.c_str());
    drawList->AddText(ImVec2{right - ImGui::CalcTextSize(clock.utc.c_str()).x, segment.Max.y - ImGui::GetTextLineHeight()}, color, clock.utc.c_str());
}

void drawLogPreview(ImDrawList* drawList, const ImRect& region) {
    if (const auto latest = StatusBarView::logPreviewRecord()) {
        lcars::drawLabel(drawList, region, StatusBarView::logPreviewText(*latest), lcars::colorU32(&LcarsPalette::segmentText), ImVec2{0.f, .5f});
    }
}

void setLogLevelDotsTooltip() {
    const auto dots = StatusBarView::logLevelDots();
    ImGui::SetItemTooltip("errors: %llu\nwarnings: %llu\nother: %llu", static_cast<unsigned long long>(dots[0].count), static_cast<unsigned long long>(dots[1].count), static_cast<unsigned long long>(dots[2].count));
}

void setLogPreviewTooltip() {
    if (const auto latest = StatusBarView::logPreviewRecord()) {
        ImGui::SetItemTooltip("%s:%u", latest->location, latest->line);
    }
}

/// the frame's buttons: they come before the frame, which is drawn in their colours
[[nodiscard]] SegmentColors submitButtons(const LcarsAppFrameParameters& parameters, const FrameLayout& layout) {
    SegmentColors colors{};
    {
        imw::Disabled inert(!parameters.editable);
        for (std::size_t index = 0UZ; index < kPageTabs.size(); ++index) {
            const auto tab     = lcars::segmentButton(kPageTabs[index].id, layout.tabs[index], isShownBy(kPageTabs[index], parameters.shownMode));
            colors.tabs[index] = tab.color;
            ImGui::SetItemTooltip("%s", kPageTabs[index].tooltip);
            if (tab.clicked && parameters.header.requestApplicationSwitchMode) {
                parameters.header.requestApplicationSwitchMode(kPageTabs[index].mode);
            }
        }
    }

    colors.developerMenu = lcars::colorU32(&LcarsPalette::frameAccent);
    if (parameters.editable) {
        const auto&           lookAndFeel = LookAndFeel::instance();
        RadialCircularMenu<2> developerMenu(layout.developerMenuCap.GetSize(), lookAndFeel.appHeaderRightMenuStartDegrees, lookAndFeel.appHeaderRightMenuStopDegrees);
        const auto            button = lcars::segmentButton("##developerMenu", layout.developerMenuCap, false);
        colors.developerMenu         = button.color;
        if (button.clicked || ImGui::IsItemHovered()) {
            parameters.header.addDeveloperMenuButtons(developerMenu);
        }
    }

    imw::ChangeStrId statusBarScope(kStatusBarIdScope);
    const auto       logLevels = lcars::segmentButton("##logLevels", layout.logLevels, false);
    setLogLevelDotsTooltip();
    const auto logPreview = lcars::segmentButton("##logPreview", layout.logPreview, false);
    setLogPreviewTooltip();
    if (logLevels.clicked || logPreview.clicked) {
        StatusBarView::openLogPopup();
    }
    colors.logLevels  = logLevels.color;
    colors.logPreview = logPreview.color;
    return colors;
}

[[nodiscard]] std::vector<lcars::Segment> segmentsOf(const FrameLayout& layout, const SegmentColors& colors) {
    const ImU32 frame          = lcars::colorU32(&LcarsPalette::frame);
    const ImU32 frameAlternate = lcars::colorU32(&LcarsPalette::frameAlternate);

    std::vector<lcars::Segment> segments{
        lcars::Segment{.region = lcars::pixelAligned(layout.topElbow), .color = frame},
        lcars::Segment{.region = lcars::pixelAligned(layout.titleLead), .color = frameAlternate},
        lcars::Segment{.region = lcars::pixelAligned(layout.topFiller), .color = frame},
        lcars::Segment{.region = lcars::pixelAligned(layout.clock), .color = frameAlternate},
        lcars::Segment{.region = lcars::pixelAligned(layout.developerMenuCap), .color = colors.developerMenu, .roundedEnd = true},
        lcars::Segment{.region = lcars::pixelAligned(layout.bottomElbow), .color = frame},
        lcars::Segment{.region = lcars::pixelAligned(layout.logLevels), .color = colors.logLevels},
        lcars::Segment{.region = lcars::pixelAligned(layout.logPreview), .color = colors.logPreview},
        lcars::Segment{.region = lcars::pixelAligned(layout.version), .color = frameAlternate},
        lcars::Segment{.region = lcars::pixelAligned(layout.bottomCap), .color = frame, .roundedEnd = true},
    };
    for (std::size_t index = 0UZ; index < kPageTabs.size(); ++index) {
        segments.push_back(lcars::Segment{.region = lcars::pixelAligned(layout.tabs[index]), .color = colors.tabs[index]});
    }
    return segments;
}

void drawStatusBlocksAndVersion(const LcarsAppFrameParameters& parameters, const FrameLayout& layout) {
    imw::ChangeStrId statusBarScope(kStatusBarIdScope);
    ImGui::SetCursorScreenPos(ImVec2{layout.statusBlocksGap.Min.x + layout.sideGap, layout.statusBlocksGap.GetCenter().y - .5f * ImGui::GetFrameHeight()});
    parameters.statusBar.drawBlocks(parameters.session);

    lcars::drawLabel(ImGui::GetWindowDrawList(), layout.version, parameters.statusBar.version, lcars::colorU32(&LcarsPalette::segmentText), ImVec2{.5f, .5f});
    ImGui::SetCursorScreenPos(layout.version.Min);
    ImGui::InvisibleButton("##version", ImMax(layout.version.GetSize(), ImVec2{1.f, 1.f}));
    if (!parameters.statusBar.versionDetails.empty()) {
        ImGui::SetItemTooltip("%s", parameters.statusBar.versionDetails.c_str());
    }

    const ImVec2 popupAnchor{layout.logLevels.Min.x, layout.frame.outer.Max.y - layout.frame.bands.bottom - LookAndFeel::instance().lcars.segmentGap};
    parameters.statusBar.drawLogPopup(popupAnchor, layout.frame.outer.Max.x - popupAnchor.x);
}

} // namespace

ImRect drawLcarsAppFrame(const LcarsAppFrameParameters& parameters) {
    imw::ChangeStrId idScope(kIdScope);

    const components::AppHeader::ClockTexts clock      = components::AppHeader::currentClockTexts();
    const TitleFont                         titleFont  = titleFontFor(components::AppHeader::height());
    const float                             titleWidth = [&parameters, &titleFont] {
        imw::FontWithSize font(LookAndFeel::instance().fontLcarsLabel(), titleFont.size);
        return ImGui::CalcTextSize(lcars::upperCase(parameters.title).c_str()).x;
    }();
    const float clockWidth = gAppState.compact ? ImGui::CalcTextSize(clock.utc.c_str()).x : std::max(ImGui::CalcTextSize(clock.local.c_str()).x, ImGui::CalcTextSize(clock.utc.c_str()).x);

    const FrameLayout layout   = layOut(parameters, titleWidth, clockWidth);
    ImDrawList*       drawList = ImGui::GetWindowDrawList();
    drawList->PushClipRect(ImGui::GetWindowPos(), ImGui::GetWindowPos() + ImGui::GetWindowSize(), false);

    const SegmentColors colors = submitButtons(parameters, layout);
    lcars::drawFrame(drawList, layout.frame, segmentsOf(layout, colors), ImGui::GetColorU32(ImGuiCol_WindowBg));

    drawTabLabels(drawList, layout);
    drawTitle(drawList, layout, parameters.title, titleFont);
    drawClock(drawList, layout, clock);
    if (parameters.editable) {
        drawDeveloperMenuIcon(drawList, layout.developerMenuCap);
    }
    drawLogLevelDots(drawList, layout.logLevels);
    drawLogPreview(drawList, layout.logPreview);
    drawList->PopClipRect();

    drawStatusBlocksAndVersion(parameters, layout);
    return layout.content;
}

} // namespace gr::od
