#include "DashboardView.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

#include "charts/TextChart.hpp"
#include "common/Imw.hpp"
#include "common/LookAndFeel.hpp"

#include <gnuradio-4.0/meta/utils.hpp>

namespace gr::od {

namespace {
constexpr inline std::size_t kGridCells = 16UZ;
} // namespace

void alignForWidth(float width, float alignment) noexcept {
    const float avail  = ImGui::GetContentRegionAvail().x;
    const float offset = (avail - width) * alignment;
    if (offset > 0.0f) {
        // whole pixels, like ImGui's own line starts: otherwise the measured width of the aligned items changes with the fractional start, which moves the start again in the next frame
        const ImVec2 cursor = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2{std::floor(cursor.x + offset), cursor.y});
    }
}

DashboardView::DashboardView() = default;

DashboardView::~DashboardView() {
    if (charts::gChartRequests == std::addressof(_chartRequests)) {
        charts::gChartRequests = nullptr;
    }
}

void DashboardView::applyChartRequests() {
    if (_pendingTransmutation) {
        const auto request    = std::move(*_pendingTransmutation);
        _pendingTransmutation = std::nullopt;
        if (auto* uiWindow = _dashboard->findUIWindowByName(request.chartId)) {
            std::ignore = _dashboard->transmuteUIWindow(*uiWindow, request.newChartType);
        }
    }

    for (const auto& chartId : _pendingRemovals) {
        if (auto* uiWindow = _dashboard->findUIWindowByName(chartId)) {
            _dashboard->deleteChart(uiWindow);
        }
    }
    _pendingRemovals.clear();
}

DockingLayoutType DashboardView::shownLayoutType(DockingLayoutType stored) {
    if (!gAppState.compact) {
        return stored;
    }
    return gAppState.portrait ? DockingLayoutType::Column : DockingLayoutType::Grid;
}

DashboardView::Result DashboardView::draw(Dashboard& dashboard, Mode mode) { return draw(dashboard, mode, Options{}); }

void DashboardView::setLayout(DockingLayoutType type, const std::optional<gr::property_map>& freeLayoutDescription) {
    _dockSpace.setLayoutType(type);
    if (freeLayoutDescription) {
        _dockSpace.loadFreeLayout(*freeLayoutDescription);
    }
    _layoutApplied = true;
}

DashboardView::Result DashboardView::draw(Dashboard& dashboard, Mode mode, const Options& options) {
    if (_dashboard != std::addressof(dashboard)) {
        _pendingTransmutation.reset();
        _pendingRemovals.clear();
        _layoutApplied = _layoutApplied && _dashboard == nullptr;
        _dashboard     = std::addressof(dashboard);
    }
    dashboard.session.receiveMessages();

    ImGui::PushID(this);
    gr::on_scope_exit popId = [] { ImGui::PopID(); };

    const DashboardStyle& style                   = LookAndFeel::instance().dashboardStyle;
    const bool            isTransparent           = !style.background;
    const auto            colourUnlessTransparent = [isTransparent](ImGuiCol colour) { return isTransparent ? ImVec4{} : ImGui::GetStyleColorVec4(colour); };
    imw::StyleColor       windowBackground(ImGuiCol_WindowBg, isTransparent ? ImVec4{} : style.paneBackground);
    imw::StyleColor       childBackground(ImGuiCol_ChildBg, colourUnlessTransparent(ImGuiCol_ChildBg));
    imw::StyleColor       border(ImGuiCol_Border, colourUnlessTransparent(ImGuiCol_Border));
    imw::StyleColor       borderShadow(ImGuiCol_BorderShadow, colourUnlessTransparent(ImGuiCol_BorderShadow));
    if (isTransparent) {
        ImPlot::PushStyleColor(ImPlotCol_FrameBg, ImVec4{});
    }
    gr::on_scope_exit popPlotFrameBackground = [isTransparent] {
        if (isTransparent) {
            ImPlot::PopStyleColor();
        }
    };

    Result     result;
    imw::Child plotsChild("##plots", options.size, false, ImGuiWindowFlags_NoScrollbar);
    if (!dashboard.isInitialised) {
        const char*  text     = "loading dashboard ...";
        const ImVec2 textSize = ImGui::CalcTextSize(text);
        ImGui::SetCursorPos((ImGui::GetWindowSize() - textSize) * 0.5f);
        ImGui::TextDisabled("%s", text);
        return result;
    }
    if (!_layoutApplied) {
        setLayout(dashboard.layoutType, dashboard.windowLayout.empty() ? std::nullopt : std::optional<gr::property_map>(dashboard.windowLayout));
    }
    _dockSpace.setLayoutType(shownLayoutType(dashboard.layoutType));
    charts::gChartRequests = std::addressof(_chartRequests);
    applyChartRequests();

    result.backgroundClicked = ImGui::IsWindowHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left);

    // SetCursorPos alone does not restore the cursor after SameLine(): insert a dummy item first
    const auto alignBarStart = [] {
        ImGui::ItemSize(ImVec2{}, 0.f);
        ImGui::SameLine();
    };

    ImVec2 chartPaneSize;
    switch (style.legend) {
    case LegendPosition::Bottom:
        chartPaneSize = ImGui::GetContentRegionAvail() - ImVec2(0.f, _legendBox.y);
        drawCharts(mode, options, chartPaneSize);
        ImGui::SetCursorPos(ImVec2(0, ImGui::GetWindowHeight() - _legendBox.y));
        alignBarStart();
        drawBar(mode, options, result);
        break;
    case LegendPosition::Top:
        alignBarStart();
        drawBar(mode, options, result);
        chartPaneSize = ImGui::GetContentRegionAvail();
        drawCharts(mode, options, chartPaneSize);
        break;
    case LegendPosition::Left:
    case LegendPosition::Right: {
        const ImVec2 avail   = ImGui::GetContentRegionAvail();
        const float  spacing = ImGui::GetStyle().ItemSpacing.x;
        chartPaneSize        = ImVec2(std::max(1.f, avail.x - _legendColumnWidth - spacing), avail.y);
        if (style.legend == LegendPosition::Left) {
            drawLegendColumn(mode, avail.y, options, result);
            ImGui::SameLine();
            drawCharts(mode, options, chartPaneSize);
        } else {
            drawCharts(mode, options, chartPaneSize);
            ImGui::SameLine();
            drawLegendColumn(mode, avail.y, options, result);
        }
        break;
    }
    case LegendPosition::None:
        chartPaneSize = ImGui::GetContentRegionAvail();
        drawCharts(mode, options, chartPaneSize);
        break;
    }
    return result;
}

void DashboardView::drawCharts(Mode mode, const Options& options, ImVec2 paneSize) {
    imw::Group group;

    if (mode == Mode::Layout) {
        const uint32_t gridLineColor = ImGui::ColorConvertFloat4ToU32(LookAndFeel::instance().palette().chart.gridLines);
        const ImVec2   pos           = ImGui::GetCursorScreenPos();
        for (std::size_t i = 0UZ; i < kGridCells; ++i) {
            const float x = pos.x + paneSize.x * static_cast<float>(i) / static_cast<float>(kGridCells);
            const float y = pos.y + paneSize.y * static_cast<float>(i) / static_cast<float>(kGridCells);
            ImGui::GetWindowDrawList()->AddLine({x, pos.y}, {x, pos.y + paneSize.y}, gridLineColor);
            ImGui::GetWindowDrawList()->AddLine({pos.x, y}, {pos.x + paneSize.x, y}, gridLineColor);
        }
    }

    _dashboard->bindChartWindows();
    DockSpace::Windows windows;
    for (auto& uiWindow : _dashboard->uiWindows) {
        if (!uiWindow.window || !uiWindow.block) {
            continue;
        }
        const std::shared_ptr<gr::BlockModel>& blockPtr = uiWindow.block;
        windows.push_back(uiWindow.window);
        // the block is captured by value so that it stays alive while it draws
        uiWindow.window->renderFunc                   = [block = blockPtr, mode] { std::ignore = block->draw(charts::makeChartDrawConfig(mode)); };
        uiWindow.window->renderDockingContextMenuFunc = [block = blockPtr] {
            charts::drawDuplicateChartMenuItem(block->uniqueName());
            charts::drawRemoveChartMenuItem(block->uniqueName());
        };
    }
    if (options.addDockWindows) {
        options.addDockWindows(windows);
    }

    _dockSpace.render(windows, paneSize, mode == Mode::Layout);
}

std::vector<UiGraphBlock*> DashboardView::legendSinks() const {
    std::vector<std::string> shownAsText;
    std::vector<std::string> shownAsSignal;
    for (const auto& uiWindow : _dashboard->uiWindows) {
        const bool isText = uiWindow.block->typeName().ends_with(charts::TextChart::kChartTypeName);
        std::ranges::copy(grc_compat::getBlockSinkNames(uiWindow.block.get()), std::back_inserter(isText ? shownAsText : shownAsSignal));
    }
    std::vector<UiGraphBlock*> sinks = _dashboard->session.graphModel.recursiveGatherPlotSinks();
    std::erase_if(sinks, [&](const UiGraphBlock* sink) { return std::ranges::contains(shownAsText, sink->blockName) && !std::ranges::contains(shownAsSignal, sink->blockName); });
    return sinks;
}

void DashboardView::takeLegendResult(Mode mode, const GlobalSignalLegend::DrawResult& legendResult, Result& result) {
    if (mode == Mode::Interaction) {
        result.rightClickedSinkName = legendResult.rightClickedSinkName;
    }
    result.isAddSignalButtonPressed = legendResult.isAddSignalButtonPressed;
    result.addSignalButtonRect      = legendResult.addSignalButtonRect;
}

void DashboardView::drawLegendColumn(Mode mode, float height, const Options& options, Result& result) {
    imw::Child column("##legendColumn", ImVec2(_legendColumnWidth, height), false, ImGuiWindowFlags_NoScrollbar);
    if (options.barLeading) {
        options.barLeading();
        ImGui::NewLine();
    }
    _signalLegend.setDragDropEnabled(mode == Mode::Interaction);
    constexpr float                      kUnlimited   = std::numeric_limits<float>::max();
    const GlobalSignalLegend::Layout     layout       = GlobalSignalLegend::fitLayout(legendSinks(), ImVec2{kUnlimited, kUnlimited}, true, options.addSignalButtonHidden.has_value());
    const GlobalSignalLegend::DrawResult legendResult = _signalLegend.draw(_dashboard->session.graphModel, layout, 0.f, options.addSignalButtonHidden);
    takeLegendResult(mode, legendResult, result);
    _legendColumnWidth = std::max(50.f, _signalLegend.legendSize().x + 2.f * ImGui::GetStyle().WindowPadding.x);
    if (options.barTrailing) {
        options.barTrailing();
    }
}

void DashboardView::drawBar(Mode mode, const Options& options, Result& result) {
    imw::Group       group;
    imw::ChangeStrId idScope(kBarIdScope);

    const ImGuiStyle& style  = ImGui::GetStyle();
    const float       barEnd = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (options.barLeading) {
        options.barLeading();
    }

    // centred on the dashboard view, not on the space left after the leading items
    const float  viewCentreX = ImGui::GetWindowPos().x + (ImGui::GetWindowWidth() / 2.f);
    const ImVec2 cursor      = ImGui::GetCursorScreenPos();
    if (options.barCentre) {
        ImGui::SetCursorScreenPos(ImVec2{std::max(cursor.x, std::floor(viewCentreX - (_legendBox.x / 2.f))), cursor.y});
        options.barCentre();
        _legendBox = ImGui::GetItemRectSize();
    } else {
        const float                      buttonSize  = LookAndFeel::instance().mainWindowIconButtonSize();
        const float                      regionEnd   = std::max(cursor.x, barEnd - options.barTrailingWidth);
        const int                        maxRows     = LookAndFeel::instance().dashboardStyle.legendNumRowsBeforeShrinking;
        const float                      maxHeight   = std::max(buttonSize, static_cast<float>(maxRows) * GlobalSignalLegend::legendItemHeight() + static_cast<float>(maxRows - 1) * style.ItemSpacing.y);
        const GlobalSignalLegend::Layout layout      = GlobalSignalLegend::fitLayout(legendSinks(), ImVec2{regionEnd - cursor.x, maxHeight}, false, options.addSignalButtonHidden.has_value());
        const float                      legendStart = std::max(cursor.x, std::min(std::floor(viewCentreX - (layout.size.x / 2.f)), regionEnd - layout.size.x));
        ImGui::SetCursorScreenPos(ImVec2{legendStart, cursor.y});
        _signalLegend.setDragDropEnabled(mode == Mode::Interaction);
        takeLegendResult(mode, _signalLegend.draw(_dashboard->session.graphModel, layout, buttonSize, options.addSignalButtonHidden), result);
        _legendBox = _signalLegend.legendSize();
    }

    if (options.barTrailing) {
        options.barTrailing();
    }
    ImGui::Dummy(ImVec2(0.f, 0.f));

    _legendBox.y = std::max(_legendBox.y, LookAndFeel::instance().mainWindowIconButtonSize());
}

} // namespace gr::od
