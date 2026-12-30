#ifndef DASHBOARDPAGE_H
#define DASHBOARDPAGE_H

#include <cfloat>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>

#include "Dashboard.hpp"
#include "DashboardView.hpp"
#include "charts/Chart.hpp"
#include "charts/SinkRegistry.hpp"
#include "common/Imw.hpp"
#include "components/AutoHide.hpp"
#include "components/Block.hpp"
#include "components/Docking.hpp"
#include "components/SignalSelector.hpp"
#include "components/Splitter.hpp"

#include <memory>

namespace gr::od {

struct DashboardPage {
    using Mode = charts::ChartMode;

    static constexpr const char* kAddChartPopupId                    = "New Chart";
    static constexpr const char* kNewChartButtonIcon                 = "\u{f201}";
    static constexpr const char* kEnterLayoutModeButtonIcon          = "\u{f248}";
    static constexpr const char* kFinishLayoutModeButtonIcon         = "\u{f52b}";
    static constexpr const char* kLockButtonIcon                     = "\u{f023}";
    static constexpr const char* kRowLayoutButtonIcon                = "\u{f7a5}";
    static constexpr const char* kColumnLayoutButtonIcon             = "\u{f7a4}";
    static constexpr const char* kGridLayoutButtonIcon               = "\u{f58d}";
    static constexpr const char* kFreeLayoutButtonIcon               = "\u{f248}";
    static constexpr const char* kConfirmLockButtonLabel             = "Lock dashboard";
    static constexpr const char* kEnterViewOnlyModePopupId           = "Set dashboard to locked mode?##lockMode";
    static constexpr const char* kChangeLabelPopupId                 = "##Change property control window label";
    static constexpr const char* kPropertyControlWindowContextMenuId = "propertyControlWindowContextMenu";
    static constexpr ImRect      kNoBarDrawn{FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};

    // source blocks added, until their plot sinks exist
    struct SourceBlockInWaiting {
        SignalData  signalData;
        std::string sourceBlockName;
    };

    struct LegendItemClickResult {
        bool        shouldOpenEnterViewOnlyModeModal = false;
        bool        shouldOpenNewPlotModal           = false;
        std::string sinkForNewPlot;
    };

    enum class PropertyControlWindowContextMenuAction {
        None,
        OpenChangeLabelPopup,
    };

    struct PropertyControlWindowsDrawParams {
        std::size_t               windowId;
        std::vector<std::size_t>& removeList;
    };

    struct AddPropertyControlWindowsParams {
        DockSpace::Windows&                                         output;
        std::function<void(PropertyControlWindowContextMenuAction)> onContextMenuAction;
        std::vector<std::size_t>&                                   removeList;
    };

    std::function<void()>     _requestViewOnlyMode;
    std::function<void(bool)> _requestSetLayoutMode;

    // signals whose source block is requested
    std::unordered_map<std::string, SignalData> _addingRemoteSignals;

    std::unordered_map<std::string, SourceBlockInWaiting> _addedSourceBlocksWaitingForSink;
    std::shared_ptr<bool>                                 _alive = std::make_shared<bool>(true);

    components::BlockControlsPanelContext _editPane;
    components::AutoHide                  _barAutoHide;
    ImRect                                _barHomeLastDrawn;
    ImRect                                _barHomeDrawing = kNoBarDrawn;
    components::SplitterState             _splitter;
    std::unique_ptr<SignalSelector>       _remoteSignalSelector;
    DashboardView                         _view;

    Dashboard* _dashboard = nullptr;

    std::string _sinkForNewPlot;

    std::size_t _propertyControlWindowID;

    DashboardPage();
    ~DashboardPage();

    void drawNewPlotModal();
    void drawBarLeading(LegendItemClickResult& clickResult) noexcept;
    struct BarButton {
        const char*           icon    = nullptr;
        const char*           tooltip = nullptr;
        std::function<void()> action;
    };
    [[nodiscard]] std::vector<BarButton> barTrailingButtons(Mode mode, LegendItemClickResult& clickResult);
    [[nodiscard]] static float           calculateMultipleIconButtonsWidth(std::size_t buttonCount) noexcept; // with the spacing before them
    void                                 drawBarTrailing(Mode mode, std::span<const BarButton> buttons) noexcept;
    void                                 openSignalSelector() noexcept;

    /// laid out in place, painted slid down by the auto-hide fraction and inert while out of sight
    bool barControl(float size, auto draw) {
        const ImVec2 home = ImGui::GetCursorScreenPos();
        _barHomeDrawing.Add(ImRect(home, home + ImVec2{size, size}));
        return components::drawSlidOutOfSight(_barAutoHide.hidden, draw);
    }
    void drawToolbarLayoutButtons(float plotButtonSize) noexcept;
    void addSinkForRemoteSource(const SignalData& selectedRemoteSignal, const std::string& sourceUniqueName, const std::string& remoteSourceType);

    [[nodiscard]] LegendItemClickResult drawChartsLegendAndEditPane(Mode mode, std::vector<std::size_t>& windowRemoveList);

    void addPropertyControlWindows(const AddPropertyControlWindowsParams& params);
    void drawChangeLabelPopup();

    [[nodiscard]] PropertyControlWindowContextMenuAction drawPropertyControlWindow(const PropertyControlWindowsDrawParams& params);
    [[nodiscard]] PropertyControlWindowContextMenuAction drawPropertyControlWindowContextMenu(const PropertyControlWindowsDrawParams& params);

    void draw(Mode mode = Mode::View) noexcept;
    void addSelectedRemoteSignal(const SignalData& selectedRemoteSignal) noexcept;

    void setRequestViewOnlyModeHandler(std::function<void()>&& function) { _requestViewOnlyMode = std::move(function); }
    void setRequestSetLayoutModeHandler(std::function<void(bool)>&& function) { _requestSetLayoutMode = std::move(function); }

    std::pair<DockingLayoutType, gr::property_map> saveLayoutConfiguration() const;

    void newUIBlock(std::string_view chartType = "XYChart", std::string_view initialSignal = {});

    void setDashboard(Dashboard& dashboard) {
        _remoteSignalSelector.reset();
        _dashboard = std::addressof(dashboard);
    }

    [[nodiscard]] bool isEditPaneShown() const noexcept { return _splitter.animState == components::SplitterState::State::Shown; }
};

} // namespace gr::od

#endif // DASHBOARDPAGE_H
