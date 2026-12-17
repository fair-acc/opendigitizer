#include "LookAndFeel.hpp"
#include "ProcessorGlyphs.hpp"

#include "Imw.hpp"
#include "TouchHandler.hpp"

#include <cmrc/cmrc.hpp>
#include <magic_enum.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <memory>
#include <print>
#include <ranges>
#include <string>
#include <vector>

CMRC_DECLARE(fonts);
CMRC_DECLARE(ui_assets);
CMRC_DECLARE(ui_themes);

enum FontSizeIndex { FontSizeTiny = 0, FontSizeSmall, FontSizeNormal, FontSizeBig, FontSizeBigger, FontSizeLarge, FontSizeCount };

constexpr std::array<float, FontSizeCount> kFontSizes{12, 17, 20, 24, 28, 46};

namespace gr::od {

LookAndFeel& LookAndFeel::mutableInstance() {
    static LookAndFeel lookAndFeel;
    return lookAndFeel;
}

const LookAndFeel& LookAndFeel::instance() { return mutableInstance(); }

namespace {

ImVec4 toImVec4(theme::Rgba colour) { return ImGui::ColorConvertU32ToFloat4(rgbToImGuiABGR((static_cast<std::uint32_t>(colour.r) << 16) | (static_cast<std::uint32_t>(colour.g) << 8) | colour.b, colour.a)); }

constexpr std::string_view kThemeDirectory   = "assets/themes";
constexpr std::string_view kDefaultThemeName = "Default";

const std::vector<theme::ParsedTheme>& bundledThemes() {
    static const std::vector<theme::ParsedTheme> themes = [] {
        std::vector<theme::ParsedTheme> result;
        const auto                      filesystem = cmrc::ui_themes::get_filesystem();
        for (const auto& entry : filesystem.iterate_directory(std::string(kThemeDirectory))) {
            if (!entry.is_file()) {
                continue;
            }
            const auto file   = filesystem.open(std::string(kThemeDirectory) + "/" + entry.filename());
            auto       parsed = theme::parseTheme(std::string_view(file.begin(), file.size()));
            if (parsed) {
                result.push_back(std::move(*parsed));
            } else {
                std::println(stderr, "bundled theme {} is invalid: {}", entry.filename(), parsed.error().message);
            }
        }
        return result;
    }();
    return themes;
}

const theme::ParsedTheme* lookupBundledTheme(std::string_view name, theme::Mode mode) {
    const std::string wanted = theme::themeKey(name);
    const auto&       themes = bundledThemes();
    const auto        it     = std::ranges::find_if(themes, [&](const theme::ParsedTheme& candidate) { return candidate.mode == mode && theme::themeKey(candidate.name) == wanted; });
    return it == themes.end() ? nullptr : std::to_address(it);
}

struct ColourBinding {
    std::string_view path;
    ImVec4 Palette::*member;
};
struct OptionalColourBinding {
    std::string_view      path;
    std::optional<ImVec4> Palette::*member;
};
struct RampBinding {
    std::string_view path;
    std::uint32_t SpectrumSchemeKeywordColors::*member;
};
struct NumberBinding {
    std::string_view path;
    void (*set)(LookAndFeel&, float);
};
struct TextBinding {
    std::string_view path;
    std::string LookAndFeel::*member;
};
struct BooleanBinding {
    std::string_view path;
    void (*set)(LookAndFeel&, bool);
};
struct ImGuiNumberBinding {
    std::string_view path;
    float ImGuiStyle::*member;
};
struct ImGuiPairBinding {
    std::string_view path;
    ImVec2 ImGuiStyle::*member;
};

constexpr auto kColourBindings = std::to_array<ColourBinding>({
    {"colors.highlight01", &Palette::highlight01},
    {"colors.highlight02", &Palette::highlight02},
    {"colors.highlight03", &Palette::highlight03},
    {"colors.highlight04", &Palette::highlight04},
    {"colors.chart.gridLines", &Palette::gridLines},
    {"colors.header.mainButtonBg", &Palette::mainWindowButtonBgInactive},
    {"colors.header.mainButtonBgHover", &Palette::mainWindowButtonBgHovered},
    {"colors.header.mainButtonBgActive", &Palette::mainWindowButtonBgActive},
    {"colors.notification.window", &Palette::notificationWindowBg},
    {"colors.window.toolbarLine", &Palette::toolbarLineColor},
    {"colors.widget.trackInactive", &Palette::widgetTrackInactive},
    {"colors.widget.toggleKnob", &Palette::toggleKnob},
    {"colors.flowgraph.background", &Palette::flowgraphBg},
    {"colors.flowgraph.node", &Palette::flowgraphNodeBg},
    {"colors.flowgraph.nodeBorder", &Palette::flowgraphNodeBorder},
    {"colors.flowgraph.gpu", &Palette::flowgraphGpu},
    {"colors.flowgraph.tpu", &Palette::flowgraphTpu},
    {"colors.flowgraph.hostLink", &Palette::flowgraphHostLink},
    {"colors.flowgraph.gpuError", &Palette::flowgraphGpuError},
    {"colors.flowgraph.uiControlHighlight", &Palette::flowgraphUiControlHighlight},
    {"colors.flowgraph.uiControlConnectionIndicator", &Palette::flowgraphUiControlConnectionIndicator},
    {"colors.flowgraph.uiControlPendingConnection", &Palette::flowgraphUiControlPendingConnection},
    {"colors.flowgraph.uiControlUnlink", &Palette::flowgraphUiControlUnlink},
    {"colors.flowgraph.uiControlUnlinkPressed", &Palette::flowgraphUiControlUnlinkPressed},
    {"colors.flowgraph.nodeMenuButtonHover", &Palette::flowgraphNodeMenuButtonHovered},
    {"colors.flowgraph.nodeMenuButtonActive", &Palette::flowgraphNodeMenuButtonActive},
    {"colors.flowgraph.graphPreviewTarget", &Palette::flowgraphGraphPreviewTarget},
    {"colors.flowgraph.graphPreviewBackground", &Palette::flowgraphGraphPreviewBg},
    {"colors.flowgraph.graphPreviewCloseButton", &Palette::flowgraphGraphPreviewCloseButton},
    {"colors.flowgraph.graphPreviewCloseButtonHover", &Palette::flowgraphGraphPreviewCloseButtonHovered},
    {"colors.flowgraph.graphPreviewCloseButtonActive", &Palette::flowgraphGraphPreviewCloseButtonActive},
    {"colors.flowgraph.graphPreviewCloseButtonIcon", &Palette::flowgraphGraphPreviewCloseButtonIcon},
    {"colors.flowgraph.boundingBox", &Palette::flowgraphBoundingBoxExteriorSelection},
    {"colors.flowgraph.boundingBoxOutline", &Palette::flowgraphBoundingBoxExteriorSelectionOutline},
    {"colors.flowgraph.boundingBoxHover", &Palette::flowgraphBoundingBoxExteriorSelectionHovered},
    {"colors.flowgraph.boundingBoxOutlineHover", &Palette::flowgraphBoundingBoxExteriorSelectionOutlineHovered},
    {"colors.flowgraph.grid", &Palette::flowgraphGrid},
    {"colors.flowgraph.nodeBorderHover", &Palette::flowgraphNodeBorderHovered},
    {"colors.flowgraph.nodeBorderSelected", &Palette::flowgraphNodeBorderSelected},
    {"colors.flowgraph.selection", &Palette::flowgraphSelectionRect},
    {"colors.flowgraph.selectionBorder", &Palette::flowgraphSelectionRectBorder},
    {"colors.flowgraph.linkHover", &Palette::flowgraphLinkHovered},
    {"colors.flowgraph.linkSelected", &Palette::flowgraphLinkSelected},
    {"colors.flowgraph.linkHighlighted", &Palette::flowgraphLinkHighlighted},
    {"colors.flowgraph.pin", &Palette::flowgraphPinRect},
    {"colors.flowgraph.pinBorder", &Palette::flowgraphPinRectBorder},
    {"colors.window.rowAlt", &Palette::rowBgAlt},
    {"colors.window.searchHighlight", &Palette::highlightedSearchResultsBg},
    {"colors.status.error", &Palette::errorColor},
    {"colors.status.warning", &Palette::warningColor},
    {"colors.status.success", &Palette::successColor},
    {"colors.status.trafficLightBackground", &Palette::trafficLightBackground},
    {"colors.status.logPreviewHover", &Palette::logPreviewHovered},
    {"colors.status.logPreviewActive", &Palette::logPreviewActive},
    {"colors.window.currentDashboardPanel", &Palette::currentDashboardPanelBg},
    {"colors.window.clear", &Palette::clearColor},
    {"colors.tooltip.background", &Palette::tooltipBackground},
    {"colors.tooltip.text", &Palette::tooltipText},
    {"colors.header.logoButton", &Palette::appHeaderFAIRLogoButton},
    {"colors.header.logoButtonHover", &Palette::appHeaderFAIRLogoButtonHovered},
    {"colors.header.logoButtonActive", &Palette::appHeaderFAIRLogoButtonActive},
    {"colors.header.menuButton", &Palette::headerMenuButton},
    {"colors.header.iconButtonBg", &Palette::headerIconButtonBg},
    {"colors.header.iconButtonBgHover", &Palette::headerIconButtonBgHovered},
    {"colors.header.iconButtonBgActive", &Palette::headerIconButtonBgActive},
    {"colors.header.iconButtonBorder", &Palette::headerIconButtonBorder},
    {"colors.header.devButton", &Palette::devMenuButton},
    {"colors.header.quitButton", &Palette::devMenuQuitButton},
    {"colors.legend.button", &Palette::legendButton},
    {"colors.legend.buttonHover", &Palette::legendButtonHovered},
    {"colors.legend.buttonActive", &Palette::legendButtonActive},
    {"colors.keypad.button", &Palette::keypadButtonColor},
    {"colors.keypad.text", &Palette::keypadTextColor},
    {"colors.keypad.functionKeyTint", &Palette::keypadFunctionKeyButtonColorMultiplier},
    {"colors.notification.success", &Palette::notificationSuccess},
    {"colors.notification.warning", &Palette::notificationWarning},
    {"colors.notification.error", &Palette::notificationError},
    {"colors.notification.info", &Palette::notificationInfo},
    {"colors.notification.default", &Palette::notificationDefault},
    {"colors.chart.tagFishy", &Palette::chartTagFishy},
    {"colors.chart.tagDroppedSamples", &Palette::chartTagDroppedSamples},
});

// "text": follow ImGuiCol_Text
constexpr auto kOptionalColourBindings = std::to_array<OptionalColourBinding>({
    {"colors.widget.buttonText", &Palette::buttonContents},
    {"colors.header.devIcon", &Palette::headerIconButtonIcon},
    {"colors.header.mainButtonIcon", &Palette::mainWindowButtonIcon},
    {"colors.header.popupMenuIcon", &Palette::popupMenuButtonIcon},
});

constexpr auto kRampBindings = std::to_array<RampBinding>({
    {"ramps.gray.50", &SpectrumSchemeKeywordColors::gray50},
    {"ramps.gray.75", &SpectrumSchemeKeywordColors::gray75},
    {"ramps.gray.100", &SpectrumSchemeKeywordColors::gray100},
    {"ramps.gray.200", &SpectrumSchemeKeywordColors::gray200},
    {"ramps.gray.300", &SpectrumSchemeKeywordColors::gray300},
    {"ramps.gray.400", &SpectrumSchemeKeywordColors::gray400},
    {"ramps.gray.500", &SpectrumSchemeKeywordColors::gray500},
    {"ramps.gray.600", &SpectrumSchemeKeywordColors::gray600},
    {"ramps.gray.700", &SpectrumSchemeKeywordColors::gray700},
    {"ramps.gray.800", &SpectrumSchemeKeywordColors::gray800},
    {"ramps.gray.900", &SpectrumSchemeKeywordColors::gray900},
    {"ramps.blue.400", &SpectrumSchemeKeywordColors::blue400},
    {"ramps.blue.500", &SpectrumSchemeKeywordColors::blue500},
    {"ramps.blue.600", &SpectrumSchemeKeywordColors::blue600},
    {"ramps.blue.700", &SpectrumSchemeKeywordColors::blue700},
    {"ramps.red.500", &SpectrumSchemeKeywordColors::red500},
    {"ramps.red.700", &SpectrumSchemeKeywordColors::red700},
    {"ramps.orange.500", &SpectrumSchemeKeywordColors::orange500},
    {"ramps.green.500", &SpectrumSchemeKeywordColors::green500},
    {"ramps.magenta.500", &SpectrumSchemeKeywordColors::magenta500},
});

constexpr auto kNumberBindings = std::to_array<NumberBinding>({
    {"style.widget.sliderTrackThickness", [](LookAndFeel& l, float v) { l.sliderTrackThickness = v; }},
    {"style.widget.sliderKnobRingThickness", [](LookAndFeel& l, float v) { l.sliderKnobRingThickness = v; }},
    {"style.widget.comboOutlineThickness", [](LookAndFeel& l, float v) { l.comboOutlineThickness = v; }},
    {"style.widget.comboChevronThickness", [](LookAndFeel& l, float v) { l.comboChevronThickness = v; }},
    {"style.widget.toggleKnobInset", [](LookAndFeel& l, float v) { l.toggleKnobInset = v; }},
    {"style.widget.searchHighlightRounding", [](LookAndFeel& l, float v) { l.searchHighlightRounding = v; }},
    {"style.widget.selectedLabelRoundingPercentage", [](LookAndFeel& l, float v) { l.selectedLabelRoundingPercentage = v; }},
    {"style.widget.keypadRounding", [](LookAndFeel& l, float v) { l.keypadRounding = v; }},
    {"style.widget.popupMenuButtonRounding", [](LookAndFeel& l, float v) { l.popupMenuButtonRounding = v; }},
    {"style.widget.popupMenuButtonAlpha", [](LookAndFeel& l, float v) { l.popupMenuButtonAlpha = v; }},
    {"style.widget.notificationRounding", [](LookAndFeel& l, float v) { l.notificationRounding = v; }},
    {"style.widget.notificationBorderSize", [](LookAndFeel& l, float v) { l.notificationBorderSize = v; }},
    {"style.widget.devMenuButtonAlpha", [](LookAndFeel& l, float v) { l.devMenuButtonAlpha = v; }},
    {"style.widget.splitterWidth", [](LookAndFeel& l, float v) { l.splitterWidth = v; }},
    {"style.flowgraph.nodeRounding", [](LookAndFeel& l, float v) { l.flowgraph.nodeRounding = v; }},
    {"style.flowgraph.nodePadding", [](LookAndFeel& l, float v) { l.flowgraph.nodePadding = v; }},
    {"style.flowgraph.nodeBorderWidth", [](LookAndFeel& l, float v) { l.flowgraph.nodeBorderWidth = v; }},
    {"style.flowgraph.subgraphBorderWidth", [](LookAndFeel& l, float v) { l.flowgraph.subgraphBorderWidth = v; }},
    {"style.flowgraph.minimumPinGap", [](LookAndFeel& l, float v) { l.flowgraph.minimumPinGap = v; }},
    {"style.flowgraph.portRounding", [](LookAndFeel& l, float v) { l.flowgraph.imguiNodeEditorPortRounding = v; }},
    {"style.flowgraph.groupNodeRounding", [](LookAndFeel& l, float v) { l.flowgraph.imguiNodeEditorGroupNodeRounding = v; }},
    {"style.flowgraph.rectangularPortRounding", [](LookAndFeel& l, float v) { l.flowgraph.rectangularPortRounding = v; }},
    {"style.flowgraph.linkStrength", [](LookAndFeel& l, float v) { l.flowgraph.linkStrength = v; }},
    {"style.flowgraph.newLinkThickness", [](LookAndFeel& l, float v) { l.flowgraph.newLinkThickness = v; }},
    {"style.flowgraph.highlightThickness", [](LookAndFeel& l, float v) { l.flowgraph.highlightThickness = v; }},
    {"style.flowgraph.dropTargetOutlineThickness", [](LookAndFeel& l, float v) { l.flowgraph.dropTargetOutlineThickness = v; }},
    {"style.flowgraph.menuButtonRounding", [](LookAndFeel& l, float v) { l.flowgraph.menuButtonRounding = v; }},
    {"style.flowgraph.uiControlRegionBorderThickness", [](LookAndFeel& l, float v) { l.flowgraph.uiControlRegionBorderThickness = v; }},
    {"style.flowgraph.previewBorderThickness", [](LookAndFeel& l, float v) { l.flowgraph.previewBorderThickness = v; }},
    {"style.flowgraph.graphPreviewMaxCount", [](LookAndFeel& l, float v) { l.flowgraph.graphPreviewMaxCount = static_cast<std::size_t>(std::lround(v)); }},
    {"style.flowgraph.boundingBoxOutlineThickness", [](LookAndFeel& l, float v) { l.flowgraph.flowgraphBoundingBoxExteriorSelectionOutlineThickness = v; }},
    {"style.flowgraph.boundingBoxOutlineThicknessHover", [](LookAndFeel& l, float v) { l.flowgraph.flowgraphBoundingBoxExteriorSelectionOutlineThicknessHovered = v; }},
    {"style.flowgraph.pinHoverHaloWidth", [](LookAndFeel& l, float v) { l.flowgraph.pinHoverHaloWidth = v; }},
    {"style.flowgraph.dataTypeIconLineThickness", [](LookAndFeel& l, float v) { l.flowgraph.dataTypeIconLineThickness = v; }},
    {"style.flowgraph.filteredOutBlockAlpha", [](LookAndFeel& l, float v) { l.flowgraph.filteredOutBlockAlpha = v; }},
    {"style.chart.tagAlpha", [](LookAndFeel& l, float v) { l.chartStyle.tagAlpha = v; }},
    {"style.chart.maxHoldTraceAlpha", [](LookAndFeel& l, float v) { l.chartStyle.maxHoldTraceAlpha = v; }},
    {"style.chart.minHoldTraceAlpha", [](LookAndFeel& l, float v) { l.chartStyle.minHoldTraceAlpha = v; }},
    {"style.chart.averageTraceAlpha", [](LookAndFeel& l, float v) { l.chartStyle.averageTraceAlpha = v; }},
    {"style.chart.rangeFillAlpha", [](LookAndFeel& l, float v) { l.chartStyle.rangeFillAlpha = v; }},
    {"style.chart.rangeLineWidth", [](LookAndFeel& l, float v) { l.chartStyle.rangeLineWidth = v; }},
    {"style.chart.scatterMarkerSize", [](LookAndFeel& l, float v) { l.chartStyle.scatterMarkerSize = v; }},
    {"style.chart.scatterNewestMarkerSize", [](LookAndFeel& l, float v) { l.chartStyle.scatterNewestMarkerSize = v; }},
    {"style.chart.localisationCurveWidth", [](LookAndFeel& l, float v) { l.chartStyle.localisationCurveWidth = v; }},
    {"style.dashboard.legendColorRectBorderThickness", [](LookAndFeel& l, float v) { l.dashboardStyle.legendColorRectBorderThickness = v; }},
    {"style.dashboard.legendSwatchRounding", [](LookAndFeel& l, float v) { l.dashboardStyle.legendSwatchRounding = v; }},
    {"style.dashboard.layoutModePanelRounding", [](LookAndFeel& l, float v) { l.dashboardStyle.layoutModePanelRounding = v; }},
    {"style.dashboard.infoTextAlpha", [](LookAndFeel& l, float v) { l.dashboardStyle.infoTextAlpha = v; }},
    {"style.dashboard.statusDotUnlitAlpha", [](LookAndFeel& l, float v) { l.dashboardStyle.statusDotUnlitAlpha = v; }},
    {"style.dashboard.trafficLightRingThicknessEms", [](LookAndFeel& l, float v) { l.dashboardStyle.trafficLightRingThicknessEms = v; }},
    {"style.tab.labelFontScale", [](LookAndFeel& l, float v) { l.tabLabelStyle.fontScale = v; }},
    {"style.dashboardPage.dashboardPreviewRounding", [](LookAndFeel& l, float v) { l.openDashboardPageStyle.dashboardPreviewRounding = v; }},
    {"style.dashboardPage.dashboardPreviewChartRounding", [](LookAndFeel& l, float v) { l.openDashboardPageStyle.dashboardPreviewChartRounding = v; }},
    {"style.dashboardPage.loadedDashboardIndicatorBorderThickness", [](LookAndFeel& l, float v) { l.openDashboardPageStyle.loadedDashboardIndicatorBorderThickness = v; }},
    {"style.dashboardPage.dashboardPreviewLineThickness", [](LookAndFeel& l, float v) { l.openDashboardPageStyle.dashboardPreviewLineThickness = v; }},
});

constexpr auto kTextBindings = std::to_array<TextBinding>({
    {"layouts.app", &LookAndFeel::appLayoutUri},
    {"layouts.blockPanel", &LookAndFeel::blockPanelLayoutUri},
    {"layouts.flowgraphPage", &LookAndFeel::flowgraphPageLayoutUri},
    {"layouts.popupFrame", &LookAndFeel::popupFrameLayoutUri},
});

constexpr auto kBooleanBindings = std::to_array<BooleanBinding>({
    {"style.header.titleCapitalsFillHeight", [](LookAndFeel& l, bool v) { l.titleStyle.capitalsFillHeight = v; }},
    {"style.header.uppercase", [](LookAndFeel& l, bool v) { l.titleStyle.uppercase = v; }},
    {"style.isLcars", [](LookAndFeel& l, bool v) { l.isLcars = v; }},
});

constexpr auto kImGuiNumberBindings = std::to_array<ImGuiNumberBinding>({
    {"style.imgui.windowRounding", &ImGuiStyle::WindowRounding},
    {"style.imgui.childRounding", &ImGuiStyle::ChildRounding},
    {"style.imgui.popupRounding", &ImGuiStyle::PopupRounding},
    {"style.imgui.frameRounding", &ImGuiStyle::FrameRounding},
    {"style.imgui.frameBorderSize", &ImGuiStyle::FrameBorderSize},
    {"style.imgui.scrollbarSize", &ImGuiStyle::ScrollbarSize},
    {"style.imgui.scrollbarRounding", &ImGuiStyle::ScrollbarRounding},
    {"style.imgui.scrollbarPadding", &ImGuiStyle::ScrollbarPadding},
    {"style.imgui.grabRounding", &ImGuiStyle::GrabRounding},
    {"style.imgui.imageRounding", &ImGuiStyle::ImageRounding},
    {"style.imgui.tabRounding", &ImGuiStyle::TabRounding},
    {"style.imgui.tabBarOverlineSize", &ImGuiStyle::TabBarOverlineSize},
    {"style.imgui.treeLinesRounding", &ImGuiStyle::TreeLinesRounding},
    {"style.imgui.dragDropTargetRounding", &ImGuiStyle::DragDropTargetRounding},
    {"style.imgui.separatorTextBorderSize", &ImGuiStyle::SeparatorTextBorderSize},
    {"style.imgui.disabledAlpha", &ImGuiStyle::DisabledAlpha},
});
constexpr auto kImGuiPairBindings   = std::to_array<ImGuiPairBinding>({
    {"style.imgui.windowPadding", &ImGuiStyle::WindowPadding},
    {"style.imgui.framePadding", &ImGuiStyle::FramePadding},
    {"style.imgui.itemSpacing", &ImGuiStyle::ItemSpacing},
    {"style.imgui.itemInnerSpacing", &ImGuiStyle::ItemInnerSpacing},
    {"style.imgui.cellPadding", &ImGuiStyle::CellPadding},
});

struct ChartOptionalFloat {
    std::string_view     path;
    std::optional<float> ChartStyle::*member;
};
struct ChartOptionalColour {
    std::string_view      path;
    std::optional<ImVec4> ChartStyle::*member;
};
// unset in the bundled themes: the host then keeps ImPlot's own look. A theme that sets them owns them until it is replaced.
constexpr auto kChartOptionalFloats  = std::to_array<ChartOptionalFloat>({{"style.chart.lineWidth", &ChartStyle::lineWidth}, {"style.chart.gridAlpha", &ChartStyle::gridAlpha}, {"style.chart.axisAlpha", &ChartStyle::axisAlpha}});
constexpr auto kChartOptionalColours = std::to_array<ChartOptionalColour>({{"colors.chart.plotBackground", &ChartStyle::plotBackground}, {"colors.chart.axis", &ChartStyle::axisColour}, {"colors.chart.grid", &ChartStyle::gridColour}});

} // namespace

LookAndFeel::LookAndFeel() {
    const theme::ParsedTheme* defaultTheme = findBundledTheme(kDefaultThemeName, themeMode);
    const theme::ParsedTheme* selected     = findBundledTheme(themeName, themeMode);
    if (defaultTheme != nullptr && selected != nullptr) {
        applyThemeData(theme::resolveTheme(*selected, defaultTheme));
    }
}

const theme::ParsedTheme* LookAndFeel::findBundledTheme(std::string_view name, theme::Mode mode) { return lookupBundledTheme(name, mode); }

std::vector<theme::ThemeEntry> LookAndFeel::bundledThemeEntries() {
    std::vector<theme::ThemeEntry> entries;
    for (const theme::ParsedTheme& bundled : bundledThemes()) {
        auto it = std::ranges::find(entries, bundled.name, &theme::ThemeEntry::name);
        if (it == entries.end()) {
            entries.push_back(theme::ThemeEntry{.name = bundled.name});
            it = std::prev(entries.end());
        }
        (bundled.mode == theme::Mode::Dark ? it->dark : it->light) = &bundled;
    }
    return entries;
}

std::vector<std::string> LookAndFeel::bundledThemeNames() { return bundledThemeEntries() | std::views::transform(&theme::ThemeEntry::name) | std::ranges::to<std::vector>(); }

bool LookAndFeel::isThemeKeyBound(std::string_view path) {
    const auto listed = [path](const auto& table) { return std::ranges::any_of(table, [path](const auto& binding) { return binding.path == path; }); };
    return path.starts_with("ramps.") || path.starts_with("colors.imgui.") || path.starts_with("colors.implot.") || path == "colors.chart.frequencyMarker" || path == "style.widget.variant" || path == "style.flowgraph.graphPreviewStyle" || path == "signalPalette" || path == "style.tab.labelAlign" || path == "style.header.titleTypeface" || path == "style.tab.labelTypeface" || path == "style.widget.pillShapedFrames" //
           || listed(kColourBindings) || listed(kOptionalColourBindings) || listed(kNumberBindings) || listed(kTextBindings) || listed(kBooleanBindings) || listed(kImGuiNumberBindings) || listed(kImGuiPairBindings) || listed(kChartOptionalFloats) || listed(kChartOptionalColours);
}

const SpectrumSchemeKeywordColors& LookAndFeel::spectrumColours() const noexcept { return _ramps; }

const Palette& LookAndFeel::palette() const noexcept { return _palette; }

std::optional<ImVec4> LookAndFeel::colorOfPaletteKey(std::string_view paletteKey) const {
    const std::string path = std::format("colors.{}", paletteKey);
    if (const auto binding = std::ranges::find(kColourBindings, path, &ColourBinding::path); binding != kColourBindings.end()) {
        return _palette.*binding->member;
    }
    if (const auto binding = std::ranges::find(kOptionalColourBindings, path, &OptionalColourBinding::path); binding != kOptionalColourBindings.end()) {
        return (_palette.*binding->member).value_or(ImGui::GetStyleColorVec4(ImGuiCol_Text));
    }
    constexpr std::string_view kImGuiColorPrefix = "imgui.";
    if (!paletteKey.starts_with(kImGuiColorPrefix)) {
        return std::nullopt;
    }
    for (int color = 0; color < ImGuiCol_COUNT; ++color) {
        if (paletteKey.substr(kImGuiColorPrefix.size()) == ImGui::GetStyleColorName(color)) {
            return ImGui::GetStyleColorVec4(color);
        }
    }
    return std::nullopt;
}

void LookAndFeel::applyThemeData(const theme::ResolvedTheme& resolved) {
    for (const auto& binding : kColourBindings) {
        if (const auto colour = resolved.colour(binding.path); colour && colour->kind == theme::ResolvedColour::Kind::value) {
            _palette.*binding.member = toImVec4(colour->rgba);
        }
    }
    for (const auto& binding : kOptionalColourBindings) {
        if (const auto colour = resolved.colour(binding.path)) {
            _palette.*binding.member = colour->kind == theme::ResolvedColour::Kind::value ? std::make_optional(toImVec4(colour->rgba)) : std::nullopt;
        }
    }
    for (const auto& binding : kRampBindings) {
        if (const auto colour = resolved.colour(binding.path)) {
            _ramps.*binding.member = (static_cast<std::uint32_t>(colour->rgba.r) << 16) | (static_cast<std::uint32_t>(colour->rgba.g) << 8) | colour->rgba.b;
        }
    }
    for (const auto& binding : kNumberBindings) {
        if (const auto value = resolved.number(binding.path); value.has_value()) {
            binding.set(*this, *value);
        }
    }
    if (const auto colour = resolved.colour("colors.chart.frequencyMarker")) {
        chartStyle.frequencyMarkerColour = toImVec4(colour->rgba);
    }
    for (std::size_t i = 0UZ; i < std::size(kChartOptionalFloats); ++i) {
        const auto value = resolved.number(kChartOptionalFloats[i].path);
        if (value.has_value()) {
            chartStyle.*kChartOptionalFloats[i].member = *value;
        } else if (_themeOwnedChartOptionals[i]) {
            chartStyle.*kChartOptionalFloats[i].member = std::nullopt;
        }
        _themeOwnedChartOptionals[i] = value.has_value();
    }
    for (std::size_t i = 0UZ; i < std::size(kChartOptionalColours); ++i) {
        const auto colour = resolved.colour(kChartOptionalColours[i].path);
        if (colour && colour->kind == theme::ResolvedColour::Kind::value) {
            chartStyle.*kChartOptionalColours[i].member = toImVec4(colour->rgba);
        } else if (_themeOwnedChartOptionals[std::size(kChartOptionalFloats) + i]) {
            chartStyle.*kChartOptionalColours[i].member = std::nullopt;
        }
        _themeOwnedChartOptionals[std::size(kChartOptionalFloats) + i] = colour.has_value();
    }
    for (const auto& binding : kTextBindings) {
        if (const auto text = resolved.text(binding.path)) {
            this->*binding.member = *text;
        }
    }
    if (const auto variant = resolved.text("style.widget.variant")) {
        widgetVariant = *variant == "spectrum" ? WidgetVariant::spectrum : WidgetVariant::native;
    }
    if (const auto palette = resolved.text("signalPalette")) {
        signalPalette = *palette;
    }
    if (const auto style = resolved.text("style.flowgraph.graphPreviewStyle")) {
        flowgraph.graphPreviewStyle = magic_enum::enum_cast<GraphPreviewStyle>(*style, magic_enum::case_insensitive).value_or(GraphPreviewStyle::Disabled);
    }
    for (const auto& binding : kBooleanBindings) {
        if (const auto value = resolved.boolean(binding.path)) {
            binding.set(*this, *value);
        }
    }
    if (const auto typeface = resolved.text("style.header.titleTypeface")) {
        titleStyle.typeface = magic_enum::enum_cast<Typeface>(*typeface, magic_enum::case_insensitive).value_or(Typeface::Regular);
    }
    if (const auto typeface = resolved.text("style.tab.labelTypeface")) {
        tabLabelStyle.typeface = magic_enum::enum_cast<Typeface>(*typeface, magic_enum::case_insensitive).value_or(Typeface::Regular);
    }
    if (const auto align = resolved.vector("style.tab.labelAlign")) {
        tabLabelStyle.align = ImVec2{(*align)[0], (*align)[1]};
    }
}

void LookAndFeel::applyImGuiStyle(const theme::ResolvedTheme& resolved) {
    ImGuiStyle& im = ImGui::GetStyle();
    for (const auto& binding : kImGuiNumberBindings) {
        if (const auto value = resolved.number(binding.path); value.has_value()) {
            im.*binding.member = *value;
        }
    }
    for (const auto& binding : kImGuiPairBindings) {
        if (const auto value = resolved.vector(binding.path)) {
            im.*binding.member = ImVec2{(*value)[0], (*value)[1]};
        }
    }
    for (int i = 0; i < ImGuiCol_COUNT; ++i) {
        if (const auto colour = resolved.colour(std::format("colors.imgui.{}", ImGui::GetStyleColorName(i))); colour && colour->kind == theme::ResolvedColour::Kind::value) {
            im.Colors[i] = toImVec4(colour->rgba);
        }
    }
    if (resolved.boolean("style.widget.pillShapedFrames").value_or(false)) {
        im.FrameRounding = .5f * (im.FontSizeBase + 2.f * im.FramePadding.y);
        im.GrabRounding  = im.FrameRounding;
    }
    im.Colors[ImGuiCol_WindowBg].w = 1.f;

    ImPlotStyle& plot = ImPlot::GetStyle();
    ImPlot::StyleColorsAuto(&plot); // `auto` colours follow ImGui's
    for (int i = 0; i < ImPlotCol_COUNT; ++i) {
        if (const auto colour = resolved.colour(std::format("colors.implot.{}", ImPlot::GetStyleColorName(i))); colour && colour->kind == theme::ResolvedColour::Kind::value) {
            plot.Colors[i] = toImVec4(colour->rgba);
        }
    }
}

void LookAndFeel::applyTheme(const theme::ResolvedTheme& resolved) {
    applyThemeData(resolved);
    if (ImGui::GetCurrentContext() != nullptr) {
        applyImGuiStyle(resolved);
    }
}

void LookAndFeel::applyTheme() {
    const theme::ParsedTheme* defaultTheme = findBundledTheme(kDefaultThemeName, themeMode);
    if (defaultTheme == nullptr) {
        std::println(stderr, "the bundled {} theme is missing: falling back to ImGui's own colours", kDefaultThemeName);
        if (ImGui::GetCurrentContext() != nullptr) {
            themeMode == theme::Mode::Dark ? ImGui::StyleColorsDark() : ImGui::StyleColorsLight();
        }
        return;
    }

    auto findTheme = [this](theme::Mode testThemeMode) {
        const theme::ParsedTheme* result = themeLookup ? themeLookup(themeName, testThemeMode) : nullptr;
        if (result == nullptr) {
            result = findBundledTheme(themeName, testThemeMode);
        }
        return result;
    };

    auto selected = findTheme(themeMode);
    if (selected == nullptr) {
        auto alternativeThemeMode = themeMode == theme::Mode::Dark ? theme::Mode::Light : theme::Mode::Dark;
        selected                  = findTheme(alternativeThemeMode);
        if (selected != nullptr) {
            themeMode    = alternativeThemeMode;
            defaultTheme = findBundledTheme(kDefaultThemeName, themeMode);
        }
    }

    if (selected == nullptr) {
        std::println(stderr, "theme '{}' not found for {} mode: using {}", themeName, theme::modeName(themeMode), kDefaultThemeName);
        selected = defaultTheme;
    }

    applyTheme(theme::resolveTheme(*selected, defaultTheme));
}

void LookAndFeel::readTouchscreenDevices() { //
    _isTouchscreenPrimaryPointer = isTouchscreenPrimaryPointer();
}

void LookAndFeel::updateFormFactor(ImVec2 viewportSize) {
    const float shortSide = std::min(viewportSize.x, viewportSize.y);
    if (shortSide <= 0.f) {
        return;
    }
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
    static const std::vector<ImWchar> kCheckMarkRange        = {0x2713, 0x2713, 0}; // Font Awesome supplies ✓, which Roboto lacks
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
            for (const auto& [path, ranges] : {std::pair{"assets/roboto/Roboto-Medium-subscripts.ttf", &rangeSubscripts}, std::pair{"assets/noto/NotoSans-Medium-letterlike.ttf", &rangeLetterlike}, std::pair{"assets/fontawesome/fa-solid-900.otf", &kCheckMarkRange}}) {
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

    loadDefaultFont(cmrc::fonts::get_filesystem().open("Roboto-Medium.ttf"), cmrc::fonts::get_filesystem().open("Roboto-Medium.ttf"), 0, rangeLatinPlusExtended);
    loadDefaultFont(cmrc::ui_assets::get_filesystem().open("assets/xkcd/xkcd-script.ttf"), cmrc::fonts::get_filesystem().open("Roboto-Medium.ttf"), 1, {}, rangeLatinExtended);
    ImGui::GetIO().FontDefault = LookAndFeel::instance().fontNormal();
    {
        const auto antonio                           = cmrc::ui_assets::get_filesystem().open("assets/antonio/Antonio-Bold.ttf");
        LookAndFeel::mutableInstance().fontCondensed = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(antonio.begin()), static_cast<int>(antonio.size()), kFontSizes[FontSizeNormal], &config, rangeLatinPlusExtended.data());
    }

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
