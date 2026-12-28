#ifndef OPENDIGITIZER_UI_LOOK_AND_FEEL_H
#define OPENDIGITIZER_UI_LOOK_AND_FEEL_H

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Theme.hpp"

#include <gnuradio-4.0/meta/reflection.hpp>

#include <imgui.h>
#include <implot.h>

#include "AppState.hpp"

enum class ChoiceMenuStyle {
    Automatic, // Sheet while a touchscreen is the primary pointing device (isTouchscreenPrimaryPointer()), otherwise Desktop
    Desktop,   // normal imgui style
    Sheet,
    Radial, // choice menus with ChoiceMenuFlags::SupportsRadialMenu are radial menus, all other popups are drawn as with Automatic
};

enum class SheetEdge { Bottom, Right };

constexpr std::uint32_t rgbToImGuiABGR(std::uint32_t rgb, std::uint8_t alpha = 0xFF) {
    const std::uint32_t r = (rgb >> 16) & 0xFF;
    const std::uint32_t g = (rgb >> 8) & 0xFF;
    const std::uint32_t b = (rgb >> 0) & 0xFF;
    return (static_cast<std::uint32_t>(alpha) << 24) | (b << 16) | (g << 8) | r;
}

constexpr std::uint32_t float3ToRGB(const float (&rgb)[3]) { return (static_cast<std::uint32_t>(rgb[0] * 255.0f) << 16) | (static_cast<std::uint32_t>(rgb[1] * 255.0f) << 8) | static_cast<std::uint32_t>(rgb[2] * 255.0f); }

constexpr std::uint32_t float4ToRGBA(ImVec4 float4) {
    const auto saturate = [](float f) { return std::clamp(f, 0.0f, 1.0f); };
    auto       r        = static_cast<std::uint32_t>(saturate(float4.x) * 255.0f + 0.5f);
    auto       g        = static_cast<std::uint32_t>(saturate(float4.y) * 255.0f + 0.5f);
    auto       b        = static_cast<std::uint32_t>(saturate(float4.z) * 255.0f + 0.5f);
    auto       a        = static_cast<std::uint32_t>(saturate(float4.w) * 255.0f + 0.5f);
    return (r << 24) | (g << 16) | (b << 8) | a;
}

inline ImVec4 scaledHsv(const ImVec4& color, float saturationScale, float valueScale) {
    float h;
    float s;
    float v;
    ImGui::ColorConvertRGBtoHSV(color.x, color.y, color.z, h, s, v);
    float r;
    float g;
    float b;
    ImGui::ColorConvertHSVtoRGB(h, std::max(0.0f, s * saturationScale), std::max(0.0f, v * valueScale), r, g, b);
    return {r, g, b, color.w};
}

/// ITU-R BT.601 luma: 0 for black to 1 for white
constexpr float luminance(const ImVec4& color) { return 0.299f * color.x + 0.587f * color.y + 0.114f * color.z; }

/// black on a light `background`, white on a dark one
constexpr ImVec4 contrastingText(const ImVec4& background) { return luminance(background) > .5f ? ImVec4{0.f, 0.f, 0.f, 1.f} : ImVec4{1.f, 1.f, 1.f, 1.f}; }

inline ImVec4 overlayTransparentOverOpaque(ImVec4 color, ImVec4 opaqueBackground) {
    const float a = color.w;
    return {color.x * a + opaqueBackground.x * (1.f - a), color.y * a + opaqueBackground.y * (1.f - a), color.z * a + opaqueBackground.z * (1.f - a), 1.f};
}

struct ImFont;

namespace gr::od {

/// colours ImGuiStyle lacks
struct Palette {
    std::array<ImVec4, 4> highlights; // accents, by position: the bands of outlines and layouts

    struct Chart {
        ImVec4              gridLines;
        ImVec4              tagFishy;
        ImVec4              tagDroppedSamples;
        std::vector<ImVec4> signals;

        GR_MAKE_REFLECTABLE(Chart, gridLines, tagFishy, tagDroppedSamples, signals);
    } chart;

    struct Widget {
        std::optional<ImVec4> buttonContents; // text on buttons, selectables and checkboxes; unset: ImGuiCol_Text
        ImVec4                trackInactive;  // slider track right of the knob, toggle switch track when off
        ImVec4                toggleKnob;

        GR_MAKE_REFLECTABLE(Widget, buttonContents, trackInactive, toggleKnob);
    } widget;

    struct Header {
        std::optional<ImVec4> mainWindowButtonIcon; // unset: ImGuiCol_Text
        ImVec4                mainWindowButtonBackground;
        ImVec4                mainWindowButtonBackgroundHovered;
        ImVec4                mainWindowButtonBackgroundActive;
        ImVec4                logoButton;
        ImVec4                logoButtonHovered;
        ImVec4                logoButtonActive;
        ImVec4                menuButton;
        ImVec4                iconButtonBackground; // of the menu button and the developer menu button
        ImVec4                iconButtonBackgroundHovered;
        ImVec4                iconButtonBackgroundActive;
        std::optional<ImVec4> developerIcon; // unset: ImGuiCol_Text
        ImVec4                developerMenuButton;
        std::optional<ImVec4> popupMenuButtonIcon; // unset: ImGuiCol_Text
        ImVec4                developerMenuQuitButton;

        GR_MAKE_REFLECTABLE(Header, mainWindowButtonIcon, mainWindowButtonBackground, mainWindowButtonBackgroundHovered, mainWindowButtonBackgroundActive, logoButton, logoButtonHovered, logoButtonActive, menuButton, iconButtonBackground, iconButtonBackgroundHovered, iconButtonBackgroundActive, developerIcon, developerMenuButton, popupMenuButtonIcon, developerMenuQuitButton);
    } header;

    struct Notification {
        ImVec4 background;
        ImVec4 success;
        ImVec4 warning;
        ImVec4 error;
        ImVec4 info;
        ImVec4 none;

        GR_MAKE_REFLECTABLE(Notification, background, success, warning, error, info, none);
    } notification;

    struct Window {
        ImVec4 toolbarLine;
        ImVec4 rowBackgroundAlternate;
        ImVec4 searchResultHighlight;
        ImVec4 currentDashboardPanelBackground;
        ImVec4 clear;

        GR_MAKE_REFLECTABLE(Window, toolbarLine, rowBackgroundAlternate, searchResultHighlight, currentDashboardPanelBackground, clear);
    } window;

    struct Flowgraph {
        ImVec4              background;
        ImVec4              nodeBackground;
        ImVec4              nodeBorder;
        ImVec4              gpu;
        ImVec4              tpu;
        ImVec4              hostLink;
        ImVec4              uiControlHighlight;
        ImVec4              uiControlConnectionIndicator;
        ImVec4              uiControlPendingConnection;
        ImVec4              gpuError;
        ImVec4              uiControlUnlink;
        ImVec4              uiControlUnlinkPressed;
        ImVec4              nodeMenuButtonHovered;
        ImVec4              nodeMenuButtonActive;
        ImVec4              graphPreviewTarget;
        ImVec4              graphPreviewBackground;
        ImVec4              graphPreviewCloseButton;
        ImVec4              graphPreviewCloseButtonHovered;
        ImVec4              graphPreviewCloseButtonActive;
        ImVec4              graphPreviewCloseButtonIcon;
        ImVec4              boundingBoxExteriorSelection;
        ImVec4              boundingBoxExteriorSelectionOutline;
        ImVec4              boundingBoxExteriorSelectionHovered;
        ImVec4              boundingBoxExteriorSelectionOutlineHovered;
        ImVec4              grid;
        ImVec4              nodeBorderHovered;
        ImVec4              nodeBorderSelected;
        ImVec4              selectionRect;
        ImVec4              selectionRectBorder;
        ImVec4              linkHovered;
        ImVec4              linkSelected;
        ImVec4              linkHighlighted;
        ImVec4              pinRect;
        ImVec4              pinRectBorder;
        ImVec4              glyphAccent;       // for #1a73e8 in a block glyph
        ImVec4              glyphSecondAccent; // for #d9480f in a block glyph
        std::vector<ImVec4> caseLanes;         // a case's branches take these in turn; clear of the error, selection and device hues
        ImVec4              loopRegion;        // an open loop's frame, and its fill made transparent
        ImVec4              caseRegion;

        GR_MAKE_REFLECTABLE(Flowgraph, background, nodeBackground, nodeBorder, gpu, tpu, hostLink, uiControlHighlight, uiControlConnectionIndicator, uiControlPendingConnection, gpuError, uiControlUnlink, uiControlUnlinkPressed, nodeMenuButtonHovered, nodeMenuButtonActive, graphPreviewTarget, graphPreviewBackground, graphPreviewCloseButton, graphPreviewCloseButtonHovered, graphPreviewCloseButtonActive, graphPreviewCloseButtonIcon, boundingBoxExteriorSelection, boundingBoxExteriorSelectionOutline, boundingBoxExteriorSelectionHovered, boundingBoxExteriorSelectionOutlineHovered, grid, nodeBorderHovered, nodeBorderSelected, selectionRect, selectionRectBorder, linkHovered, linkSelected, linkHighlighted, pinRect, pinRectBorder, glyphAccent, glyphSecondAccent, caseLanes, loopRegion, caseRegion);
    } flowgraph;

    struct Status {
        ImVec4 error;
        ImVec4 warning;
        ImVec4 success;
        ImVec4 trafficLightBackground;
        ImVec4 logPreviewHovered;
        ImVec4 logPreviewActive;

        GR_MAKE_REFLECTABLE(Status, error, warning, success, trafficLightBackground, logPreviewHovered, logPreviewActive);
    } status;

    struct Tooltip {
        ImVec4 background;
        ImVec4 text;

        GR_MAKE_REFLECTABLE(Tooltip, background, text);
    } tooltip;

    struct Legend {
        ImVec4 button;
        ImVec4 buttonHovered;
        ImVec4 buttonActive;

        GR_MAKE_REFLECTABLE(Legend, button, buttonHovered, buttonActive);
    } legend;

    struct Keypad {
        ImVec4 button;
        ImVec4 text;
        ImVec4 functionKeyButtonMultiplier; // multiplied with ImGuiCol_Button

        GR_MAKE_REFLECTABLE(Keypad, button, text, functionKeyButtonMultiplier);
    } keypad;

    GR_MAKE_REFLECTABLE(Palette, highlights, chart, widget, header, notification, window, flowgraph, status, tooltip, legend, keypad);
};

// from https://github.com/adobe/imgui imgui_spectrum.h
struct SpectrumSchemeKeywordColors {
    std::uint32_t gray50, gray75, gray100, gray200, gray300, gray400, gray500, gray600, gray700, gray800, gray900;
    std::uint32_t blue400, blue500, blue600, blue700;
    std::uint32_t red400, red500, red600, red700;
    std::uint32_t orange400, orange500, orange600, orange700;
    std::uint32_t green400, green500, green600, green700;
    std::uint32_t magenta500;

    GR_MAKE_REFLECTABLE(SpectrumSchemeKeywordColors, gray50, gray75, gray100, gray200, gray300, gray400, gray500, gray600, gray700, gray800, gray900, blue400, blue500, blue600, blue700, red400, red500, red600, red700, orange400, orange500, orange600, orange700, green400, green500, green600, green700, magenta500);
};

/// chart look a host may set process-wide; an unset field keeps ImPlot's current style
struct ChartStyle {
    std::optional<ImVec4>         plotBackground; // alpha 0: transparent
    std::optional<float>          gridAlpha;
    std::optional<float>          axisAlpha;
    std::optional<float>          colormapFloorAlpha; // of the lowest colour of every continuous colour map: 0 shows the plot background under a waterfall's floor
    std::optional<float>          lineWidth;          // px, for every series
    bool                          colourAxesBySignal = true;
    std::optional<ImPlotLocation> legendLocation;
    std::optional<float>          legendAlpha;
    ImFont*                       labelFont = nullptr; // not owned: ticks, axis titles, legend, tags and tooltips
    std::optional<float>          labelFontSize;       // unscaled base size, as ImGui::PushFont takes it
    std::optional<ImVec4>         axisColour;
    std::optional<ImVec4>         gridColour;

    float  tagAlpha               = .35f; // multiplied with the signal colour
    float  maxHoldTraceAlpha      = .9f;
    float  minHoldTraceAlpha      = .5f;
    float  averageTraceAlpha      = .7f;
    ImVec2 spectrumFitPadding     = {0.f, .05f};
    ImVec4 frequencyMarkerColour  = {.95f, .55f, .1f, 1.f}; // spectrum charts' frequency range and f0: orange, legible on light and dark
    float  rangeFillAlpha         = .2f;                    // the range's shaded area: 80 % translucent
    float  errorSurfaceAlpha      = .25f;                   // multiplies the signal colour's alpha
    float  errorBarAlpha          = .8f;
    float  rangeLineWidth         = 2.f; // px, the range's edges and the f0 line
    float  f0DashLength           = 6.f; // px, dash and gap of a dashed f0
    double markerInitialInset     = .05; // an unset range starts this fraction of the visible span inside its edges
    float  menuSpinnerSpacing     = 2.f; // between the spinner buttons and their drag field
    float  canvasAxisLabelPadding = 2.f; // px between a canvas axis' tick and its label
    float  canvasAxisColumnGap    = 6.f; // px between two canvas axes on one edge
    float  menuAxisLimitDragWidth = 70.f;
    float  menuAxisComboWidth     = 80.f;
    float  menuSettingWidgetWidth = 140.f;
    float  historyDepthDragWidth  = 60.f;
    float  historyDepthComboWidth = 65.f;
    int    colormapPreviewSteps   = 32;

    float  imageTileGap       = .04f;       // between ImageChart tiles, as a fraction of the larger tile extent
    ImVec2 imageStatusPadding = {6.f, 4.f}; // skipped-frame indicator, from the plot's top-left corner

    float scatterMarkerSize       = 2.f; // px, YYChart scatter markers
    float scatterNewestMarkerSize = 5.f; // px, the newest point

    float  localisationCurveWidth             = 1.5f;       // px
    float  localisationSensorMarkerSize       = 5.f;        // px, receivers and transmitters
    float  localisationIntersectionMarkerSize = 3.f;        // px
    float  localisationMeanMarkerSize         = 9.f;        // px, the detected mean, alternatives and the reference
    float  localisationMeanMarkerWeight       = 2.f;        // px
    float  localisationLabelOffset            = 10.f;       // px above a marker
    float  localisationTagEdgeMargin          = .1f;        // a curve's annotation keeps this fraction of the roi from its edge
    ImVec2 localisationStatusPadding          = {6.f, 6.f}; // status line, from the plot's top-left corner

    float rdsProgrammeAlpha   = .07f;
    float rdsLineWidth        = 2.f;
    float rdsGraphHeightLines = 5.f;
    float rdsGroupHeightLines = 8.f;
    float rdsBarWidth         = .75f;
    float tunerTouchSize      = 44.f; // px, the least button height in compact mode
    float tunerLabelSpacing   = 56.f; // px, the least distance between dial labels
    float tunerDialMaxLines   = 6.f;  // dial height above the axis, in label lines
    float tunerNeedleRadius   = 4.f;
    float tunerNeedleWidth    = 3.f;
    float tunerMajorTick      = .4f; // of the dial height

    GR_MAKE_REFLECTABLE(ChartStyle, axisColour, frequencyMarkerColour, gridColour, plotBackground, averageTraceAlpha, axisAlpha, colormapFloorAlpha, gridAlpha, lineWidth, localisationCurveWidth, maxHoldTraceAlpha, minHoldTraceAlpha, rangeFillAlpha, rangeLineWidth, scatterMarkerSize, scatterNewestMarkerSize, tagAlpha);
};

/// dashboard look a host may set process-wide, for every DashboardView
struct DashboardStyle {
    enum class LegendPosition { Bottom, Top, Left, Right, None }; // None: no shared bar, charts may show their own legend
    LegendPosition legend     = LegendPosition::Bottom;
    bool           background = true; // false: chart windows and frames, plots area, bar and toolbar draw no background or border
    ImVec4         paneBackground{};  // with a background, the fill of the chart panes: transparent shows the layout's drawing behind them

    float toolbarRowHeight               = 36.f;
    float toolbarLeftPadding             = 16.f;
    float toolbarItemSpacing             = 24.f;
    float layoutModeChartInset           = 5.f;
    float legendSwatchBorderThickness    = 2.f;
    float legendAddButtonIconScale       = .7f; // icon font size relative to the button size
    float legendSwatchRounding           = 0.f;
    int   legendNumRowsBeforeShrinking   = 2;
    float legendMinFontScale             = .6f; // the legend will accept shrinking down to this size before starting to ellipsize the text
    float layoutModePanelRounding        = 0.f;
    float statusDotRadiusEms             = .3f; // relative to the font size
    float trafficLightRingThicknessEms   = 0.f;
    float infoTextAlpha                  = .6f; // multiplied with ImGuiCol_TextDisabled
    float statusDotUnlitAlpha            = .3f; // multiplied with ImGuiCol_TextDisabled
    float toolbarControlInputWidth       = 110.f;
    float toolbarControlMinimumWidth     = 60.f;
    float toolbarControlSliderTrackWidth = 115.f;
    float newChartPopupWidth             = 300.f;
    float newChartPopupMinWidth          = 200.f;

    GR_MAKE_REFLECTABLE(DashboardStyle, paneBackground, infoTextAlpha, layoutModePanelRounding, legendSwatchBorderThickness, legendSwatchRounding, statusDotUnlitAlpha, trafficLightRingThicknessEms);
};

struct OpenDashboardPageStyle {
    float  dashboardPreviewRounding                = 4.f;
    float  dashboardPreviewChartRounding           = 0.f;
    float  currentDashboardPanelPadding            = 15.f;
    float  currentDashboardPanelSpacing            = 10.f;
    float  loadedDashboardIndicatorBorderThickness = 2.f;
    float  dashboardPreviewLineThickness           = 1.f;
    float  dashboardPreviewChartPadding            = 2.f;
    float  dashboardPreviewSpectrumWaterfallGap    = 2.f;
    float  sidebarWidthRatio                       = .25f; // of the available width
    float  sidebarMaxWidth                         = 320.f;
    float  compactFiltersMaxHeightRatio            = .5f; // of the height below the search field
    ImVec2 saveAsPopupSize                         = {600.f, 300.f};
    float  oauthPopupWidth                         = 500.f;
    float  addSourcePopupWidth                     = 600.f;

    GR_MAKE_REFLECTABLE(OpenDashboardPageStyle, dashboardPreviewChartRounding, dashboardPreviewLineThickness, dashboardPreviewRounding, loadedDashboardIndicatorBorderThickness);
};

struct ThemesDialogStyle {
    ImVec2 size                      = {920.f, 640.f}; // clamped to the viewport; the whole viewport when compact or portrait
    float  listWidthRatio            = .36f;           // of the dialogue's width, when side by side
    float  compactListHeight         = 160.f;
    float  pasteBoxMinHeight         = 160.f;
    float  modeSwatchDiameter        = 14.f;
    float  modeSwatchGap             = 4.f;
    float  modeSwatchBorderThickness = 1.f;
};

enum class Typeface {
    Regular,
    Condensed,
};

struct TitleStyle {
    Typeface typeface           = Typeface::Regular;
    bool     capitalsFillHeight = false;
    bool     uppercase          = false;

    GR_MAKE_REFLECTABLE(TitleStyle, capitalsFillHeight, typeface, uppercase);
};

struct TabLabelStyle {
    Typeface typeface  = Typeface::Regular;
    float    fontScale = 1.f;
    ImVec2   align{.5f, .5f}; // like ImGuiStyle::ButtonTextAlign

    GR_MAKE_REFLECTABLE(TabLabelStyle, align, fontScale, typeface);
};

inline constexpr std::array kThemeKeyRanges{
    theme::KeyRange{"chartStyle.averageTraceAlpha", 0.f, 1.f},
    theme::KeyRange{"chartStyle.axisAlpha", 0.f, 1.f},
    theme::KeyRange{"chartStyle.colormapFloorAlpha", 0.f, 1.f},
    theme::KeyRange{"chartStyle.gridAlpha", 0.f, 1.f},
    theme::KeyRange{"chartStyle.maxHoldTraceAlpha", 0.f, 1.f},
    theme::KeyRange{"chartStyle.minHoldTraceAlpha", 0.f, 1.f},
    theme::KeyRange{"chartStyle.rangeFillAlpha", 0.f, 1.f},
    theme::KeyRange{"chartStyle.tagAlpha", 0.f, 1.f},
    theme::KeyRange{"dashboardStyle.infoTextAlpha", 0.f, 1.f},
    theme::KeyRange{"dashboardStyle.statusDotUnlitAlpha", 0.f, 1.f},
    theme::KeyRange{"flowgraph.filteredOutBlockAlpha", 0.f, 1.f},
    theme::KeyRange{"flowgraph.graphPreviewMaxCount", 1.f, static_cast<float>(kMaxGraphPreviewCount)},
    theme::KeyRange{"flowgraph.graphPreviewOutlineMiddleFraction", 0.f, 1.f},
    theme::KeyRange{"flowgraph.nodeOutlineMiddleFraction", 0.f, 1.f},
    theme::KeyRange{"style.imgui.disabledAlpha", 0.f, 1.f},
    theme::KeyRange{"tabLabelStyle.align", 0.f, 1.f},
    theme::KeyRange{"tabLabelStyle.fontScale", .25f, 4.f},
    theme::KeyRange{"widget.developerMenuButtonAlpha", 0.f, 1.f},
    theme::KeyRange{"widget.popupMenuButtonAlpha", 0.f, 1.f},
    theme::KeyRange{"widget.selectedLabelRoundingFraction", 0.f, 1.f},
};

struct LookAndFeel {
    enum class WidgetVariant { native, spectrum };

    struct Flowgraph {
        float  pinWidth      = 16;
        float  pinHeight     = 16;
        float  minimumPinGap = 10; // edge to edge, between vertically neighbouring pins
        ImVec2 minimumBlockSize{80.0f, 0.0f};

        float boundingBoxExteriorSelectionOutlineThickness        = 1.f;
        float boundingBoxExteriorSelectionOutlineThicknessHovered = 3.f;

        float     nodeRounding                         = 6.f;
        float     nodePadding                          = 13.f;
        float     nodeBorderWidth                      = 1.5f;
        float     subgraphBorderWidth                  = 3.f;
        float     imguiNodeEditorPortRounding          = 2.f;
        float     imguiNodeEditorGroupNodeRounding     = 6.f;
        float     rectangularPortRounding              = 2.f;
        float     dataTypeIconLineThickness            = 1.f;
        float     float64IconRingGapWidthPixels        = 1.f;
        float     float64InnerRingRadiusRatio          = .55f; // of the dot radius
        float     pinHoverHaloWidth                    = 2.f;
        float     eventLinkDashLength                  = 6.f;
        float     eventLinkGapLength                   = 4.f;
        float     complexNumbersIconDotWidthFactor     = 1.5f; // relative to the regular single dot diameter
        float     complexNumbersIconDotPairGap         = 1.f;
        float     containerIconsCornerRingRadiusFactor = 0.25f; // relative to shape size
        float     containerIconsCornerRingInsetFactor  = 0.1f;  // relative to shape size
        float     dataSetIconWaveAmplitudeFactor       = 0.1f;
        int       dataSetIconNumLineSegmentsPerWave    = 16;
        float     pinArrowSize                         = 10.f;
        float     pinArrowWidth                        = 10.f;
        float     linkStrength                         = 60.f;
        LinkStyle linkStyle                            = LinkStyle::Auto;
        float     angledLinkStub                       = 12.f; // straight run out of a port before the first bend
        float     angledLinkHopRadius                  = 4.f;  // of the half circle where a horizontal run crosses a vertical one
        float     newLinkThickness                     = 1.f;
        float     linkThickness                        = 1.f;
        float     highlightThickness                   = 2.f; // drop target outline, pending connection line
        float     dropTargetOutlineThickness           = 4.f;
        float     menuButtonInset                      = .15f; // fraction of the block menu button inside the node's corner, on each axis
        float     menuButtonRounding                   = 4.f;
        float     uiControlRegionBorderThickness       = 2.f;
        float     uiControlNotchLengthInwards          = 5.f;
        float     uiControlNotchLengthOutwards         = 5.f;
        float     uiControlTargetLineThickness         = 1.f;
        float     uiControlTargetDotRadius             = 3.f;
        float     uiControlTargetRowSpacing            = 2.f;
        float     previewBorderThickness               = 2.f;
        float     filteredOutBlockAlpha                = .25f;
        float     controlsBarPadding                   = 16.f;
        float     nestedEditorInset                    = 16.f;
        float     computeDomainTagMaxOffset            = 30.f; // from the left edge of the subgraph
        float     computeDomainTagOffsetRatio          = .2f;  // of the space available for the tag
        float     computeDomainGlyphSize               = 14.f; // canvas units
        float     computeDomainGlyphSlashWidth         = .12f; // of the glyph's size
        float     uiControlRegionGap                   = 16.f; // around the UI control block region and between its blocks
        float     uiControlDragHandleRadius            = 5.f;
        float     uiControlDragHandleHoveredRadius     = 6.f;
        float     unplacedBlockGap                     = 32.f; // px
        float     makeRoomSeconds                      = .2f;  // blocks glide aside for a group that opens; 0: at once

        float  previewBlockInnerPadding              = 5.f; // per side
        float  previewBlockHeight                    = 35.f;
        float  previewBlockSpacing                   = 40.f;
        float  previewVerticalSpacing                = 10.f;
        ImVec2 previewPortSize                       = {6.f, 6.f};
        float  previewCenterBlockSize                = 50.f;
        float  compactPreviewCenterBlockFontMultiple = 1.f;
        ImVec2 previewMargin                         = {10.f, 10.f};
        ImVec2 previewArrowSize                      = {9.f, 9.f};
        float  previewLinkThickness                  = 1.f;

        float exportAreaHoverFadeSeconds = .4f;
        float exportAreaFadeInSeconds    = 1.f;
        float exportAreaFadeInSpeedup    = 4.f; // while a pin is held

        float errorPulseSeconds = 3.f; // then the error outline stays steady until the block is selected

        GraphPreviewStyle graphPreviewStyle               = GraphPreviewStyle::Inline;
        std::size_t       graphPreviewMaxCount            = 3UZ;
        float             graphPreviewRemovalDelaySeconds = 30.f;
        ImVec2            graphPreviewInlineSize{240.f, 100.f};
        float             graphPreviewDockHeight         = 150.f;
        float             graphPreviewRounding           = 4.f;
        float             graphPreviewTitleBackdropAlpha = .75f; // over the chart
        float             compactDockMaxHeightFraction   = .25f;
        float             compactLandscapeDockGrowth     = 1.5f;
        float             compactBlockPanelMinShare      = .5f;

        bool  bandOutlines                         = false; // nodes and graph previews are framed by bands of segments, not by a border
        float outlineSegmentGap                    = 4.f;
        float graphPreviewOutlineSideBandThickness = 6.f;
        float graphPreviewOutlineEdgeBandThickness = 2.f;
        float graphPreviewOutlineOuterRounding     = 8.f;
        float graphPreviewOutlineInnerRounding     = 4.f;
        float graphPreviewOutlineMiddleFraction    = .3f;
        float nodeOutlineSideBandThickness         = 12.f;
        float nodeOutlineEdgeBandThickness         = 4.f;
        float nodeOutlineInnerRounding             = 5.f; // the outer rounding is nodeRounding
        float nodeOutlineInnerPadding              = 8.f;
        float nodeOutlinePortGap                   = 6.f; // between a port and the side segments above and below it, and between those and the notches of connected UI controls
        float nodeOutlineMiddleFraction            = .5f;
        float nodeOutlineMenuButtonSize            = 20.f;
        float nodeOutlineHoveredGrowth             = 2.f;
        float nodeOutlineSelectedGrowth            = 4.f;

        float minimumZoom                     = .1f;
        float maximumZoom                     = 8.f;
        float glyphSideEms                    = 2.f;
        float placeholderGlyphLinePerSide     = 1.f / 20.f;
        float placeholderGlyphRoundingPerSide = 1.f / 5.f;
        float routingInsetPerHeight           = 11.f / 48.f; // the narrow side of a merging or splitting outline
        float sourcePointDepth                = 12.f;        // of the point of a source and the notch of a sink
        float sourceBarWidth                  = 4.f;         // closing the far side of a source or a sink
        float cylinderCapPerHeight            = 1.f / 6.f;
        float cylinderMaxCapPerWidth          = 1.f / 4.f;
        float legibleFontPixels               = 6.f * 96.f / 72.f; // 6 pt
        float legibleFadePixels               = 1.f * 96.f / 72.f; // 1 pt

        bool canvasBackground = true;
        bool canvasGrid       = true;
        bool canvasBorder     = true;

        GR_MAKE_REFLECTABLE(Flowgraph, bandOutlines, boundingBoxExteriorSelectionOutlineThickness, boundingBoxExteriorSelectionOutlineThicknessHovered, dataTypeIconLineThickness, dropTargetOutlineThickness, filteredOutBlockAlpha, graphPreviewDockHeight, graphPreviewInlineSize, graphPreviewMaxCount, graphPreviewOutlineEdgeBandThickness, graphPreviewOutlineInnerRounding, graphPreviewOutlineMiddleFraction, graphPreviewOutlineOuterRounding, graphPreviewOutlineSideBandThickness, graphPreviewRemovalDelaySeconds, graphPreviewRounding, graphPreviewStyle, highlightThickness, imguiNodeEditorGroupNodeRounding, imguiNodeEditorPortRounding, angledLinkHopRadius, angledLinkStub, linkStrength, linkStyle, linkThickness, menuButtonRounding, minimumPinGap, newLinkThickness, nodeBorderWidth, nodeOutlineEdgeBandThickness, nodeOutlineHoveredGrowth, nodeOutlineInnerPadding, nodeOutlineInnerRounding, nodeOutlineMenuButtonSize, nodeOutlineMiddleFraction, nodeOutlinePortGap, nodeOutlineSelectedGrowth, nodeOutlineSideBandThickness, nodePadding, nodeRounding, outlineSegmentGap, pinHoverHaloWidth, previewBorderThickness, rectangularPortRounding, subgraphBorderWidth, uiControlRegionBorderThickness);
    };

    struct Widget {
        float         comboChevronThickness         = 2.f;
        float         comboOutlineThickness         = 1.5f;
        float         developerMenuButtonAlpha      = 0.9f;
        float         keypadRounding                = 6.f;
        float         notificationBorderSize        = 1.f;
        float         notificationRounding          = .5f;
        bool          pillShapedFrames              = false;
        float         popupMenuButtonAlpha          = 1.f;
        float         popupMenuButtonRounding       = 6.f;
        float         searchHighlightRounding       = 0.f;
        float         selectedLabelRoundingFraction = 1.f; // of the label height
        float         sliderKnobRingThickness       = 3.f;
        float         sliderTrackThickness          = 4.f;
        float         splitterWidth                 = 6.f;
        float         toggleKnobInset               = 2.f;
        WidgetVariant variant                       = WidgetVariant::native;

        GR_MAKE_REFLECTABLE(Widget, comboChevronThickness, comboOutlineThickness, developerMenuButtonAlpha, keypadRounding, notificationBorderSize, notificationRounding, pillShapedFrames, popupMenuButtonAlpha, popupMenuButtonRounding, searchHighlightRounding, selectedLabelRoundingFraction, sliderKnobRingThickness, sliderTrackThickness, splitterWidth, toggleKnobInset, variant);
    };

    struct Layouts {
        std::string file; // of the SVG of the layouts by id, see LayoutOfTheme; empty: the built-in ones

        GR_MAKE_REFLECTABLE(Layouts, file);
    };

#ifdef __EMSCRIPTEN__
    static constexpr bool kIsDesktop = false;
#else
    static constexpr bool kIsDesktop = true;
#endif
    static constexpr std::chrono::milliseconds kLongPressDuration{500};

    struct PlotSpacing {
        ImVec2 plotPadding;
        ImVec2 labelPadding;
        ImVec2 legendPadding;
        ImVec2 legendInnerPadding;
        ImVec2 legendSpacing;
        ImVec2 mousePosPadding;
        ImVec2 majorTickLen;
        ImVec2 minorTickLen;
        ImVec2 plotMinSize;
    };
    PlotSpacing plotSpacing{.plotPadding = {10.f, 10.f}, .labelPadding = {5.f, 5.f}, .legendPadding = {10.f, 10.f}, .legendInnerPadding = {5.f, 5.f}, .legendSpacing = {5.f, 0.f}, .mousePosPadding = {10.f, 10.f}, .majorTickLen = {10.f, 10.f}, .minorTickLen = {5.f, 5.f}, .plotMinSize = {200.f, 150.f}};
    PlotSpacing compactPlotSpacing{.plotPadding = {4.f, 4.f}, .labelPadding = {2.f, 2.f}, .legendPadding = {4.f, 4.f}, .legendInnerPadding = {3.f, 3.f}, .legendSpacing = {3.f, 0.f}, .mousePosPadding = {4.f, 4.f}, .majorTickLen = {6.f, 6.f}, .minorTickLen = {3.f, 3.f}, .plotMinSize = {60.f, 40.f}};

    float                  compactEnterShortSide = 600.f;
    float                  compactLeaveShortSide = 640.f;
    float                  compactFontScale      = .75f;
    ImFont*                fontIcons             = nullptr;
    ImFont*                fontIconsBig          = nullptr;
    ImFont*                fontIconsSolid        = nullptr;
    ImFont*                fontIconsSolidBig     = nullptr;
    ImFont*                fontIconsSolidLarge   = nullptr;
    ImFont*                fontGlyphs            = nullptr; // OpenDigitizer's own glyphs (ProcessorGlyphs.hpp)
    ImFont*                fontCondensed         = nullptr;
    ImFont*                fontMono              = nullptr; // Markdown code and diagrams; null when its packed face fails to inflate
    std::chrono::seconds   editPaneCloseDelay{15};
    float                  editPaneCloseBarHeight                  = 3.f;
    float                  requiredDragDistanceForWindowUndock     = 30.f;
    float                  floatingWindowMinSizeFractionOfViewport = .25f;
    float                  splitterDefaultRatio                    = .2f;
    float                  splitterRatioDeltaPerFrame              = .02f; // how much of (splitter / rest of screen) fraction to add
    float                  splitterRatioDeltaPerFrameSlow          = .01f;
    std::size_t            minVisibleLabelCharacters               = 4UZ;
    ImVec2                 keypadPortraitSize                      = {400.f, 600.f};
    ImVec2                 keypadLandscapeSize                     = {485.f, 400.f};
    float                  popupMenuRadialButtonRoundingFraction   = .5f; // of the button size, so .5 is a circle
    float                  popupMenuAnimationLengthSeconds         = .25f;
    float                  popupMenuMouseoutCloseDelaySeconds      = .5f;
    float                  popupMenuMouseInactiveCloseDelaySeconds = 5.f;
    float                  popupMenuButtonHoverLighten             = .5f;        // saturation factor
    float                  popupMenuButtonActiveDarken             = .7f;        // value factor
    ImVec2                 buttonFramePaddingMultiplier            = {2.f, 1.f}; // of ImGuiStyle::FramePadding
    float                  appHeaderMenuToLogoGap                  = 12.f;
    int                    appHeaderLogoRasterHeight               = 192; // px, at which the browser rasterises menu_logo.svg
    float                  appHeaderRightMenuStartDegrees          = 90.f;
    float                  appHeaderRightMenuStopDegrees           = 195.f;
    float                  yesNoPopupWidth                         = 300.f;
    ImVec2                 addContextPopupSize                     = {600.f, 0.f}; // height 0: fits its content
    ImVec2                 removeContextPopupSize                  = {600.f, 100.f};
    float                  editableStringListInputWidthEms         = 12.f;
    float                  filterComboTextWidthScale               = 1.3f; // of the label width
    float                  filterComboWrapScale                    = 1.2f; // of the combo width
    ImVec2                 selectionPopupListSize                  = {280.f, 180.f};
    float                  selectionPopupDoneWidth                 = 100.f;
    float                  sortArrowScale                          = .75f;
    float                  sliderKnobRadiusFrameHeightRatio        = .35f;
    float                  sliderTextInputMinWidthEms              = 3.5f;
    float                  sliderNumberLabelMaxWidthEms            = 4.f;
    float                  toggleWidthFrameHeightRatio             = 1.75f;
    float                  toggleHoveredDarkenFraction             = .15f;
    float                  toggleAnimationSeconds                  = .12f;
    float                  comboChevronWidthEms                    = .55f;
    float                  comboTextMaxWidthEms                    = 16.f;  // longer values are drawn with an ellipsis
    float                  comboValuesMargin                       = .05f;  // of a combo sized to its widest value
    float                  autoHideDelaySeconds                    = 2.f;   // developer menu, menu button and dashboard bar controls
    bool                   autoHideLegends                         = true;  // unlocked charts' legends: shown while the mouse moves in the plot, faded after the delay
    float                  autoHideRevealDistance                  = 100.f; // px around an auto-hidden control that brings it back
    float                  autoHideSlideSeconds                    = .5f;
    std::chrono::seconds   infoDotLifetime{5};
    std::chrono::seconds   statusBarWarningHoldTime{10};
    std::chrono::seconds   notificationDismissTime{5};
    std::chrono::seconds   notificationErrorDismissTime{10};
    std::chrono::seconds   notificationRepeatWindow{30};
    double                 plotTooltipDelay         = 1.;  // s
    double                 plotTooltipDuration      = 30.; // s
    float                  plotTooltipStillDistance = 10.f;
    double                 maxFrameRate             = 60.; // Hz
    Flowgraph              flowgraph;
    ChartStyle             chartStyle;
    DashboardStyle         dashboardStyle;
    OpenDashboardPageStyle openDashboardPageStyle;
    TitleStyle             titleStyle;
    TabLabelStyle          tabLabelStyle;
    Widget                 widget;
    Layouts                layouts;
    ChoiceMenuStyle        choiceMenuStyle                          = ChoiceMenuStyle::Automatic;
    float                  radialMenuItemDiameterFrameHeightRatio   = 1.75f;
    float                  radialMenuHoveredScale                   = 1.3f;
    float                  radialMenuRingMinRadiusItemDiameterRatio = 1.25f; // from the center of the menu to the center of an item
    ImVec4                 radialMenuIconColor                      = ImVec4{1.f, 1.f, 1.f, 1.f};
    float                  radialMenuIconMaxWidthItemDiameterRatio  = .8f; // a wider icon is drawn smaller
    float                  radialMenuFadeSeconds                    = .15f;
    float                  radialMenuScaleSeconds                   = .15f; // to shrink a menu into its center, or grow it out of its center
    float                  radialMenuHoverAnimationSeconds          = .1f;
    std::size_t            radialSubmenuMaxChoiceCount              = 11UZ; // a submenu with more choices opens as its own choice menu instead of as a ring
    float                  sheetMaxLengthFractionOfDisplay          = .75f;
    float                  sheetDismissThresholdFraction            = .3f;
    float                  sheetHeaderRoundingEms                   = 1.f;
    float                  sheetHandlePillLengthEms                 = 2.5f;
    float                  sheetHandlePillThicknessEms              = .3f;
    float                  sheetHandlePillAlpha                     = .4f; // multiplied with the alpha of ImGuiCol_Text
    float                  sheetRowHeightFrameHeightRatio           = 1.5f;
    float                  sheetRowMinHeightMillimeters             = 7.6f;              // this is only relevant for emscripten since there is a standard dpi based on css px
    float                  mobileBrowserPixelsPerMillimeter         = 160.f / 25.4f;     // mobile browsers *usually* have css px at 1/160 inch (25.4 to convert to mm)
    ImVec2                 sheetMinContentSizeEms                   = ImVec2{16.f, 3.f}; // the x component for a sheet on the right edge, y for the bottom edge
    float                  sheetAnimationDurationSeconds            = .25f;
    float                  wideBlockMinFontScale                    = .6f;  // a Markdown pane's fenced block or table shrinks down to this to fit, then scrolls sideways
    float                  colorPickerWidthFrameHeightRatio         = 12.f; // default value is taken from ImGui::ColorEdit4() which uses 12*FrameHeight

    ThemesDialogStyle themesDialogStyle;

    bool _isTouchscreenPrimaryPointer = false; // isTouchscreenPrimaryPointer() at the start of the current frame

    [[nodiscard]] const Palette&                     palette() const noexcept;
    [[nodiscard]] const SpectrumSchemeKeywordColors& spectrumColours() const noexcept; // of the applied theme
    [[nodiscard]] float                              mainWindowIconButtonSize() const noexcept;

    [[nodiscard]] std::optional<ImVec4> colorOfPaletteKey(std::string_view paletteKey) const;

    /// whether popups that can be drawn as a sheet, like Popup and Menu, are drawn as one
    [[nodiscard]] bool usesSheetPopups() const;
    [[nodiscard]] bool touchscreenIsPrimaryPointer() const { return _isTouchscreenPrimaryPointer; }

    [[nodiscard]] SheetEdge sheetEdge() const noexcept {
        const ImVec2 displaySize = ImGui::GetIO().DisplaySize;
        return displaySize.x <= displaySize.y ? SheetEdge::Bottom : SheetEdge::Right;
    }

    [[nodiscard]] ImFont* fontTiny() const noexcept { return _fontTiny[gAppState.prototypeMode]; }
    [[nodiscard]] ImFont* fontSmall() const noexcept { return _fontSmall[gAppState.prototypeMode]; }
    [[nodiscard]] ImFont* fontNormal() const noexcept { return _fontNormal[gAppState.prototypeMode]; }
    [[nodiscard]] ImFont* fontBig() const noexcept { return _fontBig[gAppState.prototypeMode]; }
    [[nodiscard]] ImFont* fontBigger() const noexcept { return _fontBigger[gAppState.prototypeMode]; }
    [[nodiscard]] ImFont* fontLarge() const noexcept { return _fontLarge[gAppState.prototypeMode]; }

    [[nodiscard]] ImFont* fontOfTypeface(Typeface typeface, ImFont* regular) const noexcept { return typeface == Typeface::Condensed ? fontCondensed : regular; }

    [[nodiscard]] float relativeFontSize(const ImFont* face, const ImFont* relativeTo = nullptr) const noexcept {
        const ImFont* base = relativeTo ? relativeTo : fontNormal();
        return face && base ? ImGui::GetStyle().FontSizeBase * face->LegacySize / base->LegacySize : 0.f;
    }

    theme::Mode themeMode = theme::Mode::Light;
    std::string themeName = "Default";

    GR_MAKE_REFLECTABLE(LookAndFeel, flowgraph, chartStyle, dashboardStyle, openDashboardPageStyle, titleStyle, tabLabelStyle, widget, layouts);

    // finds user themes by name and mode; bundled themes are looked up when it is empty or finds nothing
    std::function<const theme::ParsedTheme*(std::string_view, theme::Mode)> themeLookup;

    static LookAndFeel&       mutableInstance();
    static const LookAndFeel& instance();

    static std::uint8_t  getColorAlphaU8(const ImVec4& color) { return std::clamp(static_cast<std::uint8_t>(color.w * 255.f), std::uint8_t{0x00}, std::uint8_t{0xFF}); }
    static std::uint32_t getColorU32ImGui(const ImVec4& color) { return rgbToImGuiABGR(float4ToRGBA(color) >> 8, static_cast<std::uint8_t>(color.w * 0xFF)); }
    static std::uint32_t getColorU32Opaque(const ImVec4& color) { return float4ToRGBA({color.x, color.y, color.z, 1.f}) >> 8; }

    void loadFonts();
    void applyTheme();
    /// this should be called every frame to detect whether to use mobile styles
    void                                                readTouchscreenDevices();
    void                                                applyTheme(const theme::ResolvedTheme& resolved);
    [[nodiscard]] static std::vector<theme::ThemeEntry> bundledThemeEntries();
    [[nodiscard]] static std::vector<std::string>       bundledThemeNames();
    /// every key a theme may set, sorted by path: the reflected members of LookAndFeel and its palette, the ImGui and ImPlot colours and style, the ramps
    [[nodiscard]] static std::span<const theme::KeyInfo> themeSchema();
    [[nodiscard]] static const theme::ParsedTheme*       findBundledTheme(std::string_view name, theme::Mode mode);

    void updateFormFactor(ImVec2 viewportSize);
    /// Desired size of fonts for things like charts and the signal legend which need to fit on smaller screens
    /// This smaller size may result in zooming being needed to look at the affected elements.
    [[nodiscard]] float contentFontScale() const noexcept { return gAppState.compact ? compactFontScale : 1.f; }

private:
    std::array<ImFont*, 2> _fontTiny   = {nullptr, nullptr}; // [0] production, [1] prototype
    std::array<ImFont*, 2> _fontSmall  = {nullptr, nullptr}; // [0] production, [1] prototype
    std::array<ImFont*, 2> _fontNormal = {nullptr, nullptr}; // [0] production, [1] prototype
    std::array<ImFont*, 2> _fontBig    = {nullptr, nullptr}; // [0] production, [1] prototype
    std::array<ImFont*, 2> _fontBigger = {nullptr, nullptr}; // [0] production, [1] prototype
    std::array<ImFont*, 2> _fontLarge  = {nullptr, nullptr}; // [0] production, [1] prototype

    Palette                            _palette;
    SpectrumSchemeKeywordColors        _ramps{};
    std::set<std::string, std::less<>> _themeOwnedOptionals; // set by the applied theme: unset again when the next one leaves them out

    LookAndFeel();
    void applyThemeData(const theme::ResolvedTheme& resolved);
    void applyImGuiStyle(const theme::ResolvedTheme& resolved);
};

} // namespace gr::od

#endif
