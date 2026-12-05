#include "LookAndFeel.hpp"
#include "ProcessorGlyphs.hpp"

#include "Imw.hpp"
#include "TouchHandler.hpp"

#include <cmrc/cmrc.hpp>

#include <vector>

CMRC_DECLARE(fonts);
CMRC_DECLARE(ui_assets);

enum FontSizeIndex { FontSizeTiny = 0, FontSizeSmall, FontSizeNormal, FontSizeBig, FontSizeBigger, FontSizeLarge, FontSizeCount };

constexpr std::array<float, FontSizeCount> kFontSizes{12, 17, 20, 24, 28, 46};

namespace gr::od {

LookAndFeel& LookAndFeel::mutableInstance() {
    static LookAndFeel lookAndFeel;
    return lookAndFeel;
}

const LookAndFeel& LookAndFeel::instance() { return mutableInstance(); }

namespace {
ImVec4 rgba(std::uint32_t rgb, std::uint8_t alpha = 0xFF) { return ImGui::ColorConvertU32ToFloat4(rgbToImGuiABGR(rgb, alpha)); }

Palette classicPalette(LookAndFeel::Style style) {
    const bool          dark                    = style == LookAndFeel::Style::Dark;
    const ImVec4        quarterTransparentWhite = {1.0f, 1.0f, 1.0f, 0.25f};
    const ImVec4        quarterTransparentBlack = {0.0f, 0.0f, 0.0f, 0.25f};
    const ImVec4        black                   = {0.0f, 0.0f, 0.0f, 1.f};
    const ImVec4        white                   = {1.0f, 1.0f, 1.0f, 1.f};
    const std::uint32_t uiControlHighlight      = 0x1E90FF;
    const std::uint32_t nodeEditorHover         = 0x32B0FF;
    const std::uint32_t nodeEditorSelection     = 0xFFB032;
    const std::uint32_t nodeEditorSelectionRect = 0x0582FF;
    const std::uint32_t nodeEditorPinRect       = 0x3CB4FF;
    return Palette{
        .gridLines = dark ? quarterTransparentWhite : quarterTransparentBlack,

        .buttonContents = std::nullopt,

        .mainWindowButtonIcon       = dark ? std::make_optional(rgba(0xCCCCCC)) : std::nullopt,
        .mainWindowButtonBgInactive = dark ? rgba(0xFFFFFF, 0x00) : rgba(0x000000, 0x00),
        .mainWindowButtonBgHovered  = dark ? rgba(0xFFFFFF, 0x20) : rgba(0x000000, 0x20),
        .mainWindowButtonBgActive   = dark ? rgba(0xFFFFFF, 0x33) : rgba(0x000000, 0x33),

        .notificationWindowBg = dark ? rgba(0x202020) : rgba(0xFFFFFF),
        .toolbarLineColor     = dark ? quarterTransparentWhite : quarterTransparentBlack,

        .widgetTrackInactive = dark ? rgba(0x5A5A5A) : rgba(0xBDBDBD),
        .toggleKnob          = white,

        .flowgraphBg                             = dark ? rgba(0x202020) : rgba(0xFFFFFF),
        .flowgraphNodeBg                         = dark ? rgba(0x333333) : rgba(0xEFEAFF),
        .flowgraphNodeBorder                     = dark ? rgba(0xB3B3B3) : black,
        .flowgraphGpu                            = rgba(0xF84000), // GR4's graph_core_structure.svg
        .flowgraphTpu                            = dark ? rgba(0x26C6DA) : rgba(0x0097A7),
        .flowgraphHostLink                       = dark ? rgba(0xA0A0A0) : rgba(0x707070),
        .flowgraphUiControlHighlight             = rgba(uiControlHighlight),
        .flowgraphUiControlConnectionIndicator   = dark ? rgba(0xA0A0A0) : rgba(0x555555),
        .flowgraphUiControlPendingConnection     = rgba(uiControlHighlight),
        .flowgraphGpuError                       = rgba(0xD9534F),
        .flowgraphUiControlUnlink                = rgba(0xD32F2F),
        .flowgraphUiControlUnlinkPressed         = rgba(0xFF8A80),
        .flowgraphNodeMenuButtonHovered          = dark ? rgba(0xFFFFFF, 0x20) : rgba(0x000000, 0x14),
        .flowgraphNodeMenuButtonActive           = dark ? rgba(0xFFFFFF, 0x33) : rgba(0x000000, 0x26),
        .flowgraphGraphPreviewTarget             = rgba(uiControlHighlight),
        .flowgraphGraphPreviewBg                 = dark ? rgba(0x2A2A2A) : rgba(0xF7F8FA),
        .flowgraphGraphPreviewCloseButton        = rgba(0xD32F2F),
        .flowgraphGraphPreviewCloseButtonHovered = rgba(0xF44336),
        .flowgraphGraphPreviewCloseButtonIcon    = white,

        .flowgraphBoundingBoxExteriorSelection               = rgba(0x8684F5, 0x33),
        .flowgraphBoundingBoxExteriorSelectionOutline        = rgba(0x806AF7),
        .flowgraphBoundingBoxExteriorSelectionHovered        = rgba(0x7B69FF, 0x55),
        .flowgraphBoundingBoxExteriorSelectionOutlineHovered = rgba(0x563AE0),

        .flowgraphGrid                = rgba(0x787878, 40),
        .flowgraphNodeBorderHovered   = rgba(nodeEditorHover),
        .flowgraphNodeBorderSelected  = rgba(nodeEditorSelection),
        .flowgraphSelectionRect       = rgba(nodeEditorSelectionRect, 64),
        .flowgraphSelectionRectBorder = rgba(nodeEditorSelectionRect, 128),
        .flowgraphLinkHovered         = rgba(nodeEditorHover),
        .flowgraphLinkSelected        = rgba(nodeEditorSelection),
        .flowgraphLinkHighlighted     = rgba(0xCC6900),
        .flowgraphPinRect             = rgba(nodeEditorPinRect, 100),
        .flowgraphPinRectBorder       = rgba(nodeEditorPinRect, 128),

        .rowBgAlt                   = dark ? rgba(0x333333) : rgba(0xCCCCCC),
        .highlightedSearchResultsBg = dark ? rgba(0x1A94F0, 0x66) : rgba(0xFFFF00, 0x88), // dark: saturated but transparent blue, goes behind white text
        .errorColor                 = rgba(0xFF0000),
        .warningColor               = {1.f, .65f, 0.f, 1.f},
        .successColor               = {.2f, .75f, .2f, 1.f},
        .currentDashboardPanelBg    = dark ? rgba(0xFFFFFF, 0x33) : rgba(0x000000, 0x33),
        .clearColor                 = white,

        .appHeaderFAIRLogoButton        = {0, 0, 0, 0},
        .appHeaderFAIRLogoButtonHovered = {.8f, .8f, .8f, .4f},
        .appHeaderFAIRLogoButtonActive  = {0, 0, 0, 0},
        .headerMenuButton               = rgba(0x7EBC89),
        .devMenuIcon                    = dark ? std::make_optional(ImVec4{.8f, .8f, .8f, 1.f}) : std::nullopt,
        .devMenuButton                  = {.3f, .3f, 1.f, 1.f},
        .popupMenuButtonIcon            = std::nullopt,
        .devMenuQuitButton              = rgba(0xFF0000),

        .legendButton        = {0.f, 0.f, 0.f, 0.f},
        .legendButtonHovered = {0.f, 0.f, 0.f, .1f},
        .legendButtonActive  = {0.f, 0.f, 0.f, .2f},

        .keypadButtonColor                      = rgba(0x0B59BF),
        .keypadTextColor                        = white,
        .keypadFunctionKeyButtonColorMultiplier = {.6f, .6f, .8f, 1.f},

        .notificationSuccess = rgba(0x00FF00),
        .notificationWarning = rgba(0xFFFF00),
        .notificationError   = rgba(0xFF0000),
        .notificationInfo    = rgba(0x009DFF),
        .notificationDefault = white,

        .chartTagFishy          = rgba(0xFF00FF),
        .chartTagDroppedSamples = {1.f, .2f, .2f, 1.f},
    };
}

constexpr SpectrumSchemeKeywordColors kSpectrumLight{
    .gray50     = 0xFFFFFF,
    .gray75     = 0xFAFAFA,
    .gray100    = 0xF5F5F5,
    .gray200    = 0xEAEAEA,
    .gray300    = 0xE1E1E1,
    .gray400    = 0xCACACA,
    .gray500    = 0xB3B3B3,
    .gray600    = 0x8E8E8E,
    .gray700    = 0x707070,
    .gray800    = 0x4B4B4B,
    .gray900    = 0x2C2C2C,
    .blue400    = 0x2680EB,
    .blue500    = 0x1473E6,
    .blue600    = 0x0D66D0,
    .blue700    = 0x095ABA,
    .red500     = 0xD7373F,
    .red700     = 0xBB121A,
    .orange500  = 0xDA7B11,
    .green500   = 0x268E6C,
    .magenta500 = 0xCE2783,
};

constexpr SpectrumSchemeKeywordColors kSpectrumDark{
    .gray50     = 0x252525,
    .gray75     = 0x2F2F2F,
    .gray100    = 0x323232,
    .gray200    = 0x393939,
    .gray300    = 0x3E3E3E,
    .gray400    = 0x4D4D4D,
    .gray500    = 0x5C5C5C,
    .gray600    = 0x7B7B7B,
    .gray700    = 0x999999,
    .gray800    = 0xCDCDCD,
    .gray900    = 0xFFFFFF,
    .blue400    = 0x2680EB,
    .blue500    = 0x378EF0,
    .blue600    = 0x4B9CF5,
    .blue700    = 0x5AA9FA,
    .red500     = 0xEC5B62,
    .red700     = 0xFF7B82,
    .orange500  = 0xF29423,
    .green500   = 0x33AB84,
    .magenta500 = 0xE2499D,
};

// Spectrum's ramp in the LCARS colours: grays are tinted purple, blue (the accent) is pastel orange
constexpr SpectrumSchemeKeywordColors kLcarsLight{
    .gray50     = 0xFCFAFF,
    .gray75     = 0xF7F3FD,
    .gray100    = 0xF1ECF9,
    .gray200    = 0xE5DEF2,
    .gray300    = 0xD8CEEA,
    .gray400    = 0xBDB1D7,
    .gray500    = 0xA194BF,
    .gray600    = 0x7E70A0,
    .gray700    = 0x605282,
    .gray800    = 0x3A2E59,
    .gray900    = 0x1A1231,
    .blue400    = 0xE88B2C,
    .blue500    = 0xDB7B1B,
    .blue600    = 0xC96C11,
    .blue700    = 0xB55F0B,
    .red500     = 0xCC3B3B,
    .red700     = 0xA82424,
    .orange500  = 0xB88A00,
    .green500   = 0x2E9466,
    .magenta500 = 0xA650B8,
};

constexpr SpectrumSchemeKeywordColors kLcarsDark{
    .gray50     = 0x0B0918,
    .gray75     = 0x0F0C20,
    .gray100    = 0x130F28,
    .gray200    = 0x1D1838,
    .gray300    = 0x282247,
    .gray400    = 0x3A3260,
    .gray500    = 0x4F4678,
    .gray600    = 0x6E6599,
    .gray700    = 0x958DBF,
    .gray800    = 0xDCD6F5,
    .gray900    = 0xFFFFFF,
    .blue400    = 0xF7A04B,
    .blue500    = 0xFFAD5C,
    .blue600    = 0xFFBA75,
    .blue700    = 0xFFC78F,
    .red500     = 0xF0645F,
    .red700     = 0xFF8A85,
    .orange500  = 0xFFD25C,
    .green500   = 0x5CCB8B,
    .magenta500 = 0xD585E0,
};

const SpectrumSchemeKeywordColors& spectrumRamp(LookAndFeel::Theme theme, LookAndFeel::Style style) {
    const bool dark = style == LookAndFeel::Style::Dark;
    if (theme == LookAndFeel::Theme::Lcars) {
        return dark ? kLcarsDark : kLcarsLight;
    }
    return dark ? kSpectrumDark : kSpectrumLight;
}

LcarsPalette makeLcarsPalette(LookAndFeel::Style style) {
    if (style == LookAndFeel::Style::Dark) {
        return LcarsPalette{
            .frame             = rgba(0x8F8CF2),
            .frameAlternate    = rgba(0xCC99CC),
            .frameAccent       = rgba(0xFFAA4D),
            .tab               = rgba(0x8F8CF2),
            .tabHovered        = rgba(0xBDB9FF),
            .tabActive         = rgba(0xFFD2A0),
            .tabSelected       = rgba(0xFFAA4D),
            .segmentText       = rgba(kLcarsDark.gray50),
            .title             = rgba(0xFFAA4D),
            .logLevelDotSocket = rgba(kLcarsDark.gray50),
            .nodeHovered       = rgba(0xBDB9FF),
            .nodeSelected      = rgba(kLcarsDark.gray900),
        };
    }
    return LcarsPalette{
        .frame             = rgba(0x6B66D9),
        .frameAlternate    = rgba(0xA9659F),
        .frameAccent       = rgba(0xDB7B1B),
        .tab               = rgba(0x6B66D9),
        .tabHovered        = rgba(0x8F8BEA),
        .tabActive         = rgba(0xF0A860),
        .tabSelected       = rgba(0xDB7B1B),
        .segmentText       = rgba(kLcarsLight.gray50),
        .title             = rgba(0xD9741A),
        .logLevelDotSocket = rgba(kLcarsLight.gray900),
        .nodeHovered       = rgba(0x8F8BEA),
        .nodeSelected      = rgba(kLcarsLight.gray900), // white would hardly stand out from the light canvas
    };
}

Palette spectrumPalette(LookAndFeel::Theme theme, LookAndFeel::Style style) {
    const bool                         dark = style == LookAndFeel::Style::Dark;
    const SpectrumSchemeKeywordColors& c    = spectrumRamp(theme, style);
    const ImVec4                       white{1.f, 1.f, 1.f, 1.f};
    return Palette{
        .gridLines = rgba(c.gray400),

        // white with a bright highlight would be nicer, but the ImGui date picker cannot use this part of the style, which leaves its buttons illegible
        .buttonContents = std::nullopt,

        .mainWindowButtonIcon       = dark ? std::make_optional(rgba(c.gray700)) : std::nullopt,
        .mainWindowButtonBgInactive = rgba(c.gray200, 0x00),
        .mainWindowButtonBgHovered  = rgba(c.gray200),
        .mainWindowButtonBgActive   = rgba(c.gray300),

        .notificationWindowBg = rgba(c.gray50),
        .toolbarLineColor     = rgba(c.gray300),

        .widgetTrackInactive = rgba(c.gray500),
        .toggleKnob          = white,

        .flowgraphBg                             = dark ? rgba(c.gray50) : rgba(c.gray200),
        .flowgraphNodeBg                         = dark ? rgba(c.gray200) : rgba(c.gray50),
        .flowgraphNodeBorder                     = rgba(c.gray900),
        .flowgraphGpu                            = rgba(0xF84000),
        .flowgraphTpu                            = dark ? rgba(0x26C6DA) : rgba(0x0097A7),
        .flowgraphHostLink                       = rgba(c.gray700),
        .flowgraphUiControlHighlight             = rgba(c.blue500),
        .flowgraphUiControlConnectionIndicator   = rgba(c.gray800),
        .flowgraphUiControlPendingConnection     = rgba(c.blue500),
        .flowgraphGpuError                       = rgba(c.red700),
        .flowgraphUiControlUnlink                = rgba(c.red500),
        .flowgraphUiControlUnlinkPressed         = rgba(c.red700),
        .flowgraphNodeMenuButtonHovered          = dark ? rgba(c.gray400) : rgba(c.gray200),
        .flowgraphNodeMenuButtonActive           = dark ? rgba(c.gray500) : rgba(c.gray300),
        .flowgraphGraphPreviewTarget             = rgba(c.blue500),
        .flowgraphGraphPreviewBg                 = dark ? rgba(c.gray100) : rgba(c.gray75),
        .flowgraphGraphPreviewCloseButton        = rgba(c.red500),
        .flowgraphGraphPreviewCloseButtonHovered = rgba(c.red700),
        .flowgraphGraphPreviewCloseButtonIcon    = white,

        .flowgraphBoundingBoxExteriorSelection               = rgba(c.blue400, 0x22),
        .flowgraphBoundingBoxExteriorSelectionOutline        = rgba(c.blue500),
        .flowgraphBoundingBoxExteriorSelectionHovered        = rgba(c.blue400, 0x44),
        .flowgraphBoundingBoxExteriorSelectionOutlineHovered = rgba(c.blue700),

        .flowgraphGrid                = rgba(c.gray400, 0x80),
        .flowgraphNodeBorderHovered   = rgba(c.gray600),
        .flowgraphNodeBorderSelected  = rgba(c.blue500),
        .flowgraphSelectionRect       = rgba(c.blue400, 0x26),
        .flowgraphSelectionRectBorder = rgba(c.blue500, 0x99),
        .flowgraphLinkHovered         = rgba(c.blue400),
        .flowgraphLinkSelected        = rgba(c.blue500),
        .flowgraphLinkHighlighted     = rgba(c.orange500),
        .flowgraphPinRect             = rgba(c.blue400, 0x40),
        .flowgraphPinRectBorder       = rgba(c.blue500, 0x80),

        .rowBgAlt                   = rgba(c.gray200),
        .highlightedSearchResultsBg = rgba(c.blue400, 0x55),
        .errorColor                 = rgba(c.red500),
        .warningColor               = rgba(c.orange500),
        .successColor               = rgba(c.green500),
        .currentDashboardPanelBg    = dark ? rgba(c.gray200) : rgba(c.gray50),
        .clearColor                 = rgba(c.gray100),

        .appHeaderFAIRLogoButton        = {},
        .appHeaderFAIRLogoButtonHovered = rgba(c.gray200),
        .appHeaderFAIRLogoButtonActive  = {},
        .headerMenuButton               = rgba(c.blue500),
        .devMenuIcon                    = dark ? std::make_optional(rgba(c.gray700)) : std::nullopt,
        .devMenuButton                  = rgba(c.blue500),
        .popupMenuButtonIcon            = dark ? std::nullopt : std::make_optional(white),
        .devMenuQuitButton              = rgba(c.red500),

        .legendButton        = {0, 0, 0, 0},
        .legendButtonHovered = rgba(c.gray900, 0x14),
        .legendButtonActive  = rgba(c.gray900, 0x29),

        .keypadButtonColor                      = rgba(c.blue500),
        .keypadTextColor                        = white,
        .keypadFunctionKeyButtonColorMultiplier = {.9f, .9f, 1.f, 1.f},

        .notificationSuccess = rgba(c.green500),
        .notificationWarning = rgba(c.orange500),
        .notificationError   = rgba(c.red500),
        .notificationInfo    = rgba(c.blue500),
        .notificationDefault = rgba(c.gray800),

        .chartTagFishy          = rgba(c.magenta500),
        .chartTagDroppedSamples = rgba(c.red500),
    };
}

void applySpectrumColours(ImGuiStyle& imStyle, LookAndFeel::Theme theme, LookAndFeel::Style style) {
    const bool                         dark             = style == LookAndFeel::Style::Dark;
    const SpectrumSchemeKeywordColors& c                = spectrumRamp(theme, style);
    ImVec4*                            col              = imStyle.Colors;
    const ImVec4                       highlight        = rgba(c.blue400, 0x55);
    const ImVec4                       hoveredHighlight = rgba(c.blue400, 0x88);

    col[ImGuiCol_Text]                      = rgba(c.gray800);
    col[ImGuiCol_TextDisabled]              = rgba(c.gray500);
    col[ImGuiCol_WindowBg]                  = rgba(c.gray100);
    col[ImGuiCol_ChildBg]                   = rgba(c.gray100, 0x00);
    col[ImGuiCol_PopupBg]                   = rgba(c.gray50);
    col[ImGuiCol_Border]                    = rgba(c.gray300);
    col[ImGuiCol_BorderShadow]              = rgba(c.gray300, 0x00);
    col[ImGuiCol_FrameBg]                   = rgba(c.gray75);
    col[ImGuiCol_FrameBgHovered]            = rgba(c.gray50);
    col[ImGuiCol_FrameBgActive]             = rgba(c.gray200);
    col[ImGuiCol_TitleBg]                   = rgba(c.gray300);
    col[ImGuiCol_TitleBgActive]             = rgba(c.gray200);
    col[ImGuiCol_TitleBgCollapsed]          = rgba(c.gray400);
    col[ImGuiCol_MenuBarBg]                 = rgba(c.gray100);
    col[ImGuiCol_ScrollbarBg]               = rgba(c.gray100);
    col[ImGuiCol_ScrollbarGrab]             = rgba(c.gray400);
    col[ImGuiCol_ScrollbarGrabHovered]      = rgba(c.gray600);
    col[ImGuiCol_ScrollbarGrabActive]       = rgba(c.gray700);
    col[ImGuiCol_CheckMark]                 = rgba(c.blue500);
    col[ImGuiCol_SliderGrab]                = highlight;
    col[ImGuiCol_SliderGrabActive]          = rgba(c.gray800);
    col[ImGuiCol_Button]                    = highlight;
    col[ImGuiCol_ButtonHovered]             = hoveredHighlight;
    col[ImGuiCol_ButtonActive]              = rgba(c.gray200);
    col[ImGuiCol_Header]                    = highlight;
    col[ImGuiCol_HeaderHovered]             = hoveredHighlight;
    col[ImGuiCol_HeaderActive]              = rgba(c.gray300);
    col[ImGuiCol_Separator]                 = rgba(c.gray400);
    col[ImGuiCol_SeparatorHovered]          = rgba(c.gray600);
    col[ImGuiCol_SeparatorActive]           = rgba(c.gray700);
    col[ImGuiCol_ResizeGrip]                = rgba(c.gray400);
    col[ImGuiCol_ResizeGripHovered]         = rgba(c.gray600);
    col[ImGuiCol_ResizeGripActive]          = rgba(c.gray700);
    col[ImGuiCol_InputTextCursor]           = rgba(c.gray900);
    col[ImGuiCol_TabHovered]                = rgba(c.gray50);
    col[ImGuiCol_Tab]                       = rgba(c.gray200);
    col[ImGuiCol_TabSelected]               = rgba(c.gray50);
    col[ImGuiCol_TabSelectedOverline]       = rgba(c.blue500);
    col[ImGuiCol_TabDimmed]                 = rgba(c.gray200);
    col[ImGuiCol_TabDimmedSelected]         = rgba(c.gray75);
    col[ImGuiCol_TabDimmedSelectedOverline] = rgba(c.gray500);
    col[ImGuiCol_DockingPreview]            = rgba(c.blue400, 0x66);
    col[ImGuiCol_DockingEmptyBg]            = rgba(c.gray200);
    col[ImGuiCol_PlotLines]                 = rgba(c.blue400);
    col[ImGuiCol_PlotLinesHovered]          = rgba(c.blue600);
    col[ImGuiCol_PlotHistogram]             = rgba(c.blue400);
    col[ImGuiCol_PlotHistogramHovered]      = rgba(c.blue600);
    col[ImGuiCol_TableHeaderBg]             = rgba(c.gray200);
    col[ImGuiCol_TableBorderStrong]         = rgba(c.gray400);
    col[ImGuiCol_TableBorderLight]          = rgba(c.gray300);
    col[ImGuiCol_TableRowBg]                = rgba(c.gray50, 0x00);
    col[ImGuiCol_TableRowBgAlt]             = rgba(c.gray900, 0x08);
    col[ImGuiCol_TextLink]                  = rgba(c.blue600);
    col[ImGuiCol_TextSelectedBg]            = rgba(c.blue400, 0x33);
    col[ImGuiCol_TreeLines]                 = rgba(c.gray400);
    col[ImGuiCol_DragDropTarget]            = rgba(c.blue400);
    col[ImGuiCol_DragDropTargetBg]          = rgba(c.blue400, 0x1A);
    col[ImGuiCol_UnsavedMarker]             = rgba(c.orange500);
    col[ImGuiCol_NavCursor]                 = rgba(c.blue400);
    col[ImGuiCol_NavWindowingHighlight]     = {1.f, 1.f, 1.f, .7f};
    col[ImGuiCol_NavWindowingDimBg]         = {.8f, .8f, .8f, .2f};
    col[ImGuiCol_ModalWindowDimBg]          = {0.f, 0.f, 0.f, dark ? .6f : .4f};
}

void applySpectrumPlotColours(ImPlotStyle& plotStyle, LookAndFeel::Theme theme, LookAndFeel::Style style) {
    const SpectrumSchemeKeywordColors& c   = spectrumRamp(theme, style);
    ImVec4*                            col = plotStyle.Colors;

    col[ImPlotCol_PlotBorder]   = rgba(c.gray300);
    col[ImPlotCol_LegendBg]     = rgba(c.gray50, 0xE6);
    col[ImPlotCol_LegendBorder] = rgba(c.gray300);
    col[ImPlotCol_LegendText]   = rgba(c.gray800);
    col[ImPlotCol_TitleText]    = rgba(c.gray900);
    col[ImPlotCol_InlayText]    = rgba(c.gray800);
    col[ImPlotCol_AxisText]     = rgba(c.gray700);
    col[ImPlotCol_AxisGrid]     = rgba(c.gray400);
    col[ImPlotCol_AxisTick]     = rgba(c.gray500);
    col[ImPlotCol_Selection]    = rgba(c.blue500);
    col[ImPlotCol_Crosshairs]   = rgba(c.gray800, 0x80);
}
Palette lcarsThemePalette(LookAndFeel::Style style) {
    const SpectrumSchemeKeywordColors& c       = spectrumRamp(LookAndFeel::Theme::Lcars, style);
    const LcarsPalette                 lcars   = makeLcarsPalette(style);
    Palette                            palette = spectrumPalette(LookAndFeel::Theme::Lcars, style);
    // the menu buttons are filled with the accent colour: icons in the background colour stay legible on it
    palette.popupMenuButtonIcon = rgba(c.gray50);
    palette.headerMenuButton    = lcars.tab;
    palette.devMenuButton       = lcars.tab;
    palette.flowgraphNodeBg     = rgba(c.gray75);
    palette.flowgraphNodeBorder = lcars.frame;
    return palette;
}

/// ImGui's colours which the LCARS theme draws differently from Spectrum, on top of applySpectrumColours()
void applyLcarsColours(ImGuiStyle& imStyle, LookAndFeel::Style style) {
    const SpectrumSchemeKeywordColors& c     = spectrumRamp(LookAndFeel::Theme::Lcars, style);
    const LcarsPalette                 lcars = makeLcarsPalette(style);
    ImVec4*                            col   = imStyle.Colors;

    // ImGui draws its tabs' labels in ImGuiCol_Text: they keep dark backgrounds, with the LCARS colours in the overline
    col[ImGuiCol_Border]                    = rgba(c.gray400);
    col[ImGuiCol_TabSelectedOverline]       = lcars.tabSelected;
    col[ImGuiCol_TabDimmedSelectedOverline] = lcars.tab;
    col[ImGuiCol_SeparatorHovered]          = lcars.tabHovered;
    col[ImGuiCol_SeparatorActive]           = lcars.tabSelected;
}
} // namespace

const SpectrumSchemeKeywordColors& LookAndFeel::spectrumColours() const noexcept { return spectrumRamp(theme, style); }

const LcarsPalette& LookAndFeel::lcarsPalette() const noexcept {
    static const LcarsPalette light = makeLcarsPalette(Style::Light);
    static const LcarsPalette dark  = makeLcarsPalette(Style::Dark);
    return style == Style::Light ? light : dark;
}

const Palette& LookAndFeel::palette() const noexcept {
    static const Palette classicLight  = classicPalette(Style::Light);
    static const Palette classicDark   = classicPalette(Style::Dark);
    static const Palette spectrumLight = spectrumPalette(Theme::Advanced, Style::Light);
    static const Palette spectrumDark  = spectrumPalette(Theme::Advanced, Style::Dark);
    static const Palette lcarsLight    = lcarsThemePalette(Style::Light);
    static const Palette lcarsDark     = lcarsThemePalette(Style::Dark);
    switch (theme) {
    case Theme::Classic: return style == Style::Light ? classicLight : classicDark;
    case Theme::Advanced: return style == Style::Light ? spectrumLight : spectrumDark;
    case Theme::Lcars: return style == Style::Light ? lcarsLight : lcarsDark;
    }
    std::unreachable();
}

void LookAndFeel::applyTheme() {
    const bool        classic = theme == Theme::Classic;
    const auto        pick    = [classic]<typename T>(T classicValue, T themedValue) { return classic ? classicValue : themedValue; };
    const ImGuiStyle  imDefaults;
    const LookAndFeel lookAndFeelDefaults;

    ImGuiStyle& im             = ImGui::GetStyle();
    im.WindowPadding           = pick(imDefaults.WindowPadding, ImVec2{10.f, 10.f});
    im.WindowRounding          = pick(imDefaults.WindowRounding, 4.f);
    im.ChildRounding           = pick(imDefaults.ChildRounding, 4.f);
    im.PopupRounding           = pick(imDefaults.PopupRounding, 4.f);
    im.FramePadding            = pick(imDefaults.FramePadding, ImVec2{8.f, 4.f});
    im.FrameRounding           = pick(imDefaults.FrameRounding, 4.f);
    im.FrameBorderSize         = pick(imDefaults.FrameBorderSize, 1.f);
    im.ItemSpacing             = pick(imDefaults.ItemSpacing, ImVec2{8.f, 6.f});
    im.ItemInnerSpacing        = pick(imDefaults.ItemInnerSpacing, ImVec2{6.f, 4.f});
    im.CellPadding             = pick(imDefaults.CellPadding, ImVec2{6.f, 4.f});
    im.ScrollbarSize           = pick(imDefaults.ScrollbarSize, 12.f);
    im.ScrollbarRounding       = pick(imDefaults.ScrollbarRounding, 6.f);
    im.ScrollbarPadding        = pick(imDefaults.ScrollbarPadding, 3.f);
    im.GrabRounding            = pick(imDefaults.GrabRounding, 4.f);
    im.ImageRounding           = pick(imDefaults.ImageRounding, 4.f);
    im.TabRounding             = pick(imDefaults.TabRounding, 4.f);
    im.TabBarOverlineSize      = pick(imDefaults.TabBarOverlineSize, 2.f);
    im.TreeLinesRounding       = pick(imDefaults.TreeLinesRounding, 4.f);
    im.DragDropTargetRounding  = pick(imDefaults.DragDropTargetRounding, 4.f);
    im.SeparatorTextBorderSize = pick(imDefaults.SeparatorTextBorderSize, 1.f);
    im.DisabledAlpha           = pick(imDefaults.DisabledAlpha, .45f);

    if (classic) {
        style == Style::Dark ? ImGui::StyleColorsDark(&im) : ImGui::StyleColorsLight(&im);
    } else {
        applySpectrumColours(im, theme, style);
    }
    if (isLcars()) {
        applyLcarsColours(im, style);
        // pill shaped frames, like the ends of the frames' bands
        im.FrameRounding     = .5f * (im.FontSizeBase + 2.f * im.FramePadding.y);
        im.GrabRounding      = im.FrameRounding;
        im.ScrollbarRounding = .5f * im.ScrollbarSize;
        im.TabRounding       = lcars.panel.innerRounding;
        im.WindowRounding    = lcars.panel.innerRounding;
        im.ChildRounding     = lcars.panel.innerRounding;
    }
    im.Colors[ImGuiCol_WindowBg].w = 1.f;

    ImPlotStyle& plot = ImPlot::GetStyle();
    ImPlot::StyleColorsAuto(&plot);
    if (!classic) {
        applySpectrumPlotColours(plot, theme, style);
    }
    // dark style: the plot frame would match a button
    plot.Colors[ImPlotCol_FrameBg] = im.Colors[ImGuiCol_WindowBg];

    const Flowgraph& fgDefaults      = lookAndFeelDefaults.flowgraph;
    flowgraph.nodeBorderWidth        = isLcars() ? 0.f : pick(fgDefaults.nodeBorderWidth, 1.f); // the frame outlines LCARS nodes
    flowgraph.nodeRounding           = isLcars() ? lcars.nodeOuterRounding : fgDefaults.nodeRounding;
    flowgraph.subgraphBorderWidth    = isLcars() ? 0.f : pick(fgDefaults.subgraphBorderWidth, 2.f);
    flowgraph.minimumPinGap          = isLcars() ? lcars.nodeMinimumPinGap : fgDefaults.minimumPinGap;
    flowgraph.previewBorderThickness = pick(fgDefaults.previewBorderThickness, 1.f);
    keypadRounding                   = pick(lookAndFeelDefaults.keypadRounding, 4.f);
    popupMenuButtonRounding          = pick(lookAndFeelDefaults.popupMenuButtonRounding, 4.f);
    notificationRounding             = pick(lookAndFeelDefaults.notificationRounding, 4.f);

    ImGui::GetIO().FontDefault = fontNormal(); // the theme picks the typeface while Lcars::allTextInLabelFont
}

void LookAndFeel::readTouchscreenDevices() { //
    _isTouchscreenPrimaryPointer = isTouchscreenPrimaryPointer();
}

void LookAndFeel::updateFormFactor(ImVec2 viewportSize) {
    if (std::min(viewportSize.x, viewportSize.y) <= 0.f) {
        return;
    }
    // the LCARS frame's left band takes room from the page: it becomes compact at a wider window
    const float pageWidth           = isLcars() ? viewportSize.x - lcars.appLeftBandWidthOutsideCompact : viewportSize.x;
    const float shortSide           = std::min(pageWidth, viewportSize.y);
    gAppState.compact               = shortSide < (gAppState.compact ? compactLeaveShortSide : compactEnterShortSide);
    gAppState.portrait              = viewportSize.y > viewportSize.x;
    ImGui::GetStyle().FontScaleMain = contentFontScale();
}

[[nodiscard]] float LookAndFeel::mainWindowIconButtonSize() const noexcept { return kFontSizes[FontSizeBig] * 1.7f; }

bool LookAndFeel::usesSheetPopups() const {
    using enum ChoiceMenuStyle;
    if (choiceMenuStyle == Automatic || choiceMenuStyle == Radial) {
        return _isTouchscreenPrimaryPointer;
    }
    return choiceMenuStyle == Sheet;
}

void LookAndFeel::loadFonts() {
    static const std::vector<ImWchar> rangeLatin             = {0x0020, 0x0080, // Basic Latin
                    0, 0};
    static const std::vector<ImWchar> rangeLatinExtended     = {0x80, 0xFFFF, 0}; // Latin-1 Supplement
    static const std::vector<ImWchar> rangeLatinPlusExtended = {0x0020, 0x00FF,   // Basic Latin + Latin-1 Supplement (standard + extended ASCII)
        0x2200, 0x22FF,                                                           // Mathematical Operators (√, ∑, ∫, ≤, ≥, ≠, ∞, etc.)
        0, 0};
    static const std::vector<ImWchar> rangeSubscripts        = {0x2080, 0x209C, 0}; // ₀…₉ ₊ ₋ ₌ ₍ ₎ ₐ…ₜ, from Roboto 2.138 (the imgui copy has none)
    static const std::vector<ImWchar> rangeLetterlike        = {0x2100, 0x214F, 0}; // ℃ ℓ Ω ℱ ℒ …, from Noto Sans (Roboto has none)
    static const ImWchar              glyphRanges[]          = {                    // pick individual glyphs and specific sub-ranges rather than full range
        0XF002, 0XF2ED,                                       // 0xf002 is "magnifying glass", 0xf005 is "", 0xf2ed is "trash can"
        0X2B, 0X2B,                                           // plus
        0XF055, 0XF055,                                       // circle-plus
        0XF201, 0XF83E,                                       // fa-chart-line, fa-wave-square
        0xF58D, 0xF58D,                                       // grid layout
        0XF7A5, 0XF7A5,                                       // horizontal layout,
        0xF248, 0xF248,                                       // free layout,
        0XF7A4, 0XF7A4,                                       // vertical layout
        0XEF808D, 0XEF808D,                                   // notification ICON_FA_XMARK
        0XEF8198, 0XEF8198,                                   // notification ICON_FA_CIRCLE_CHECK
        0XEF81B1, 0XEF81B1,                                   // notification ICON_FA_TRIANGLE_EXCLAMATION
        0XEF81AA, 0XEF81AA,                                   // notification ICON_FA_CIRCLE_EXCLAMATION
        0XEF819A, 0XEF819A,                                   // notification ICON_FA_CIRCLE_INFO
        0, 0};

    static ImFontConfig config;
    // oversampling 2, not 4: 4 looks good at every zoom level, but its texture atlases are too large for mobile
    config.OversampleH          = 2;
    config.OversampleV          = 2;
    config.PixelSnapH           = true;
    config.FontDataOwnedByAtlas = false;

    auto loadDefaultFont = [](auto primaryFont, auto secondaryFont, std::size_t index, const std::vector<ImWchar>& primaryRanges = {}, const std::vector<ImWchar>& secondaryRanges = {}) {
        auto loadFont = [&primaryFont, &secondaryFont, &primaryRanges, &secondaryRanges](float loadFontSize) {
            const auto resultFont = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(primaryFont.begin()), static_cast<int>(primaryFont.size()), loadFontSize, &config, primaryRanges.empty() ? nullptr : primaryRanges.data());
            if (!secondaryRanges.empty()) {
                config.MergeMode = true;
                ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(secondaryFont.begin()), static_cast<int>(secondaryFont.size()), loadFontSize, &config, secondaryRanges.data());
                config.MergeMode = false;
            }
            config.MergeMode = true;
            for (const auto& [path, ranges] : {std::pair{"assets/roboto/Roboto-Medium-subscripts.ttf", &rangeSubscripts}, std::pair{"assets/noto/NotoSans-Medium-letterlike.ttf", &rangeLetterlike}}) {
                const auto supplement = cmrc::ui_assets::get_filesystem().open(path);
                ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(supplement.begin()), static_cast<int>(supplement.size()), loadFontSize, &config, ranges->data());
            }
            config.MergeMode = false;
            return resultFont;
        };

        auto& lookAndFeel              = LookAndFeel::mutableInstance();
        lookAndFeel._fontTiny[index]   = loadFont(kFontSizes[FontSizeTiny]);
        lookAndFeel._fontSmall[index]  = loadFont(kFontSizes[FontSizeSmall]);
        lookAndFeel._fontNormal[index] = loadFont(kFontSizes[FontSizeNormal]);
        lookAndFeel._fontBig[index]    = loadFont(kFontSizes[FontSizeBig]);
        lookAndFeel._fontBigger[index] = loadFont(kFontSizes[FontSizeBigger]);
        lookAndFeel._fontLarge[index]  = loadFont(kFontSizes[FontSizeLarge]);
    };

    loadDefaultFont(cmrc::fonts::get_filesystem().open("Roboto-Medium.ttf"), cmrc::fonts::get_filesystem().open("Roboto-Medium.ttf"), FontFamilyProduction, rangeLatinPlusExtended);
    loadDefaultFont(cmrc::ui_assets::get_filesystem().open("assets/xkcd/xkcd-script.ttf"), cmrc::fonts::get_filesystem().open("Roboto-Medium.ttf"), FontFamilyPrototype, {}, rangeLatinExtended);
    loadDefaultFont(cmrc::ui_assets::get_filesystem().open("assets/antonio/Antonio-Bold.ttf"), cmrc::fonts::get_filesystem().open("Roboto-Medium.ttf"), FontFamilyLcars, {}, rangeLatinPlusExtended);
    ImGui::GetIO().FontDefault = LookAndFeel::instance().fontNormal();

    auto loadIconsFont = [](auto name, float iconFontSize) {
        auto file = cmrc::ui_assets::get_filesystem().open(name);
        return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(file.begin()), static_cast<int>(file.size()), iconFontSize, &config, glyphRanges);
    };

    auto& lookAndFeel               = LookAndFeel::mutableInstance();
    lookAndFeel.fontIcons           = loadIconsFont("assets/fontawesome/fa-regular-400.otf", kFontSizes[FontSizeTiny]);
    lookAndFeel.fontIconsBig        = loadIconsFont("assets/fontawesome/fa-regular-400.otf", kFontSizes[FontSizeSmall]);
    lookAndFeel.fontIconsSolid      = loadIconsFont("assets/fontawesome/fa-solid-900.otf", kFontSizes[FontSizeTiny]);
    lookAndFeel.fontIconsSolidBig   = loadIconsFont("assets/fontawesome/fa-solid-900.otf", kFontSizes[FontSizeSmall]);
    lookAndFeel.fontIconsSolidLarge = loadIconsFont("assets/fontawesome/fa-solid-900.otf", kFontSizes[FontSizeBig]);

    static constexpr std::array<ImWchar, 3> kGlyphRange = {static_cast<ImWchar>(glyphs::kFirstCodepoint), static_cast<ImWchar>(glyphs::kLastCodepoint), 0};
    const auto                              glyphFont   = cmrc::ui_assets::get_filesystem().open("assets/odglyphs/od-glyphs.ttf");
    lookAndFeel.fontGlyphs                              = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(glyphFont.begin()), static_cast<int>(glyphFont.size()), kFontSizes[FontSizeTiny], &config, kGlyphRange.data());
}
} // namespace gr::od
