#pragma once

#include "Dashboard.hpp"
#include "FlowgraphLayout.hpp"
#include "GraphModel.hpp"
#include "GraphPreview.hpp"
#include "LinkRouting.hpp"

#include "components/Block.hpp"
#include "components/BlockOutline.hpp"
#include "components/ComputeDomainTag.hpp"
#include "components/LegibleText.hpp"
#include "components/NewBlockSelector.hpp"
#include "components/Node.hpp"
#include "components/SignalSelector.hpp"
#include "components/Splitter.hpp"
#include "components/UiControlInteractionComponents.hpp"

#include "common/TouchHandler.hpp"

#include <imgui_node_editor.h>

#include <array>
#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace gr::od {

struct CanvasLink {
    const UiGraphEdge* edge;
    UiGraphPort*       source; // a region's member port in place of the region's port that exports it
    UiGraphPort*       sink;
};
[[nodiscard]] std::vector<CanvasLink> canvasLinks(const UiGraphBlock& root); // the root's links and those inside a Loop or Case region drawn inline

struct FlowGraphUndo {
    std::string label;     // the menu item, "Undo delete", after an undo "Redo delete"
    std::string flowGraph; // the running graph's file before that edit
};

struct FlowgraphEditor {
    struct ExportPortMessageData {
        std::string uniqueBlockName;
        std::string portDirection;
        std::string portName;
        std::string exportedName;
        bool        exportFlag;
    };

    struct BoundingBox {
        float minX = 0;
        float minY = 0;
        float maxX = 0;
        float maxY = 0;

        constexpr void addRectangle(ImVec2 position, ImVec2 size) {
            minX = std::min(minX, position[0]);
            minY = std::min(minY, position[1]);
            maxX = std::max(maxX, position[0] + size[0]);
            maxY = std::max(maxY, position[1] + size[1]);
        }

        [[nodiscard]] constexpr bool contains(ImVec2 position) const { //
            return position.x >= minX && position.y >= minY && position.x <= maxX && position.y <= maxY;
        }
    };
    constexpr static BoundingBox kDefaultBoundingBox{.minX = 0, .minY = 0, .maxX = 100, .maxY = 100};

    enum class EdgeConflict { InputHasInternalConnection, UnexportingPortHasExternalConnection };

    struct UnexportPortRequest {
        ExportPortMessageData      message; // exportFlag = false
        std::string                exportedName;
        std::optional<gr::Message> thenEmplaceEdge{}; // edge to create once the port is unexported
    };

    struct GraphPreviewDrawResult {
        std::uint64_t           previewId = 0;
        GraphPreviewInteraction interaction;
    };

    struct NodeDrawResult {
        ImVec2                        topLeft;
        float                         pinAreaHeight = 0.F; // the pins are placed in the top part, clear of the other contents
        std::vector<ImRect>           inputPortRects;
        std::vector<ImRect>           outputPortRects;
        std::optional<ImRect>         incomingConnectionIndicatorsRect;
        ImVec2                        nodeTopLeft;
        std::optional<PortAnchors>    portAnchors; // relative to nodeTopLeft; nullopt: at the pitch of the pin area
        flowgraph_layout::Orientation orientation = flowgraph_layout::Orientation::leftToRight;
        ImRect                        glyph; // empty: the block has none

        [[nodiscard]] bool mirrored() const noexcept { return orientation == flowgraph_layout::Orientation::rightToLeft; }
    };

    struct Buttons {
        bool openNewBlockDialog : 1       = false;
        bool openNewSubGraphDialog : 1    = false;
        bool openRemoteSignalSelector : 1 = false;
        bool rearrangeBlocks : 1          = false;
        bool exportAllUnusedPorts : 1     = false;
    };

    /// an inline preview is drawn over the canvas below its block, in screen space, so that the block keeps its size
    struct InlinePreviewAnchor {
        std::uint64_t previewId = 0;
        std::string   targetBlockUniqueName;
        ImRect        blockOnScreen;
    };

    struct DrawGraphResult {
        std::optional<components::BlockDragConnectOverlay> dragConnectOverlay;
        std::optional<GraphPreviewDrawResult>              inlineGraphPreviewDrawResult;
        std::vector<InlinePreviewAnchor>                   inlinePreviews;
    };

    struct GraphDrawContext {
        struct HoveredMultiSelectProperty {
            std::string_view    property;
            const UiGraphBlock& control;
        };

        struct UiControlDrag {
            const UiGraphBlock&                                     sourceControl;
            std::vector<UiGraphModel::BlockPointerPropertyNamePair> propertiesControlledBySource;
            const UiGraphBlock*                                     dropTarget = nullptr;
        };

        std::string_view                             graphPreviewHoveredTarget;
        std::optional<HoveredMultiSelectProperty>    hoveredMultiSelectProperty;
        std::optional<UiControlDrag>                 uiControlDrag;
        std::optional<std::set<const UiGraphBlock*>> signalPath; // of the pinned filter, else of the block hovered long enough

        [[nodiscard]] bool isFilteredOut(const UiGraphBlock& block) const { return signalPath && !signalPath->contains(&block); }

        [[nodiscard]] bool                                                   isPendingMultiSelectTarget(const UiGraphBlock& block) const;
        [[nodiscard]] bool                                                   isCompatibleWithDragSource(const UiGraphBlock& candidate) const;
        [[nodiscard]] bool                                                   isUiControlDropTarget(const UiGraphBlock& block) const { return uiControlDrag && uiControlDrag->dropTarget == &block; }
        [[nodiscard]] std::optional<components::PropertyConnectionIndicator> pendingMultiSelectConnectionIndicator(const UiGraphBlock& block) const;
    };

    struct GraphPreviewDockResult {
        std::optional<GraphPreviewDrawResult> drawResult;
        std::string                           hoveredTargetBlockUniqueName;
    };

    std::function<void()> requestLeave;

    std::function<void(UiGraphModel*)> openNewBlockSelectorCallback;
    std::function<void(UiGraphModel*)> openNewSubGraphSelectorCallback;
    std::function<void(UiGraphModel*)> openAddRemoteSignalCallback;

    std::string                          exportPortTextField;
    std::optional<ExportPortMessageData> exportPortRequest;
    std::optional<UnexportPortRequest>   unexportPortRequest;

    // export deferred until the user confirms disconnecting the internal edge of the input port
    std::optional<ExportPortMessageData> exportConflictRequest;

    bool showEditorControls  = true;
    bool showUiControlBlocks = true;

    std::function<void(components::BlockControlsPanelContext&, const ImVec2&, const ImVec2&)> requestBlockControlsPanel;

    std::function<void(UiGraphBlock*)> requestGraphEdit;

    enum class FlowGraphChange { None, ByMessages, ApplyFile }; // ByMessages: the edit sent the change to the running graph itself
    using FlowGraphEdit = std::function<std::expected<FlowGraphChange, std::string>(gr::property_map&)>;
    struct PendingFlowGraphEdit {
        std::string                           undoLabel;
        FlowGraphEdit                         edit;
        std::chrono::steady_clock::time_point requested;
        std::optional<std::string>            fileIfUnanswered{};     // an undo's snapshot, applied without a redo when the graph no longer answers, as after its last sink went
        std::optional<gr::property_map>       fileAwaitingDefaults{}; // applied once its blocks with stored contexts sent their default context's values
        std::vector<std::string>              blocksWithContexts{};
        double                                defaultsAskedSeconds = 0.; // on the ImGui::GetTime() clock
    };
    std::function<void()>               requestFlowGraphFile; // the running graph's file, into the model's localFlowgraphGrc
    std::function<void(std::string)>    requestApplyGraph;
    std::optional<PendingFlowGraphEdit> _pendingFlowGraphEdit;        // applied to the running graph's file once it arrives
    std::optional<FlowGraphUndo>*       undo               = nullptr; // the page's, which outlives the editor a reload replaces
    std::map<std::string, std::string>* contextsToActivate = nullptr; // the page's, as undo
    /// a paste waits for a pending file edit, whose copy may still be filling the clipboard, then reads the clipboard, which a browser answers later
    enum class PasteState { Idle, Wanted, Reading };
    PasteState _paste = PasteState::Idle;

    std::function<void(const UiGraphBlock&, float)> drawUiControlWidget;

    GraphPreviews* graphPreviews = nullptr;

    ax::NodeEditor::Config _editorConfig;
    std::string            _editorName;
    std::size_t            _editorLevel = 0UZ;

    UiGraphModel* _graphModel = nullptr;
    std::string   _rootBlockUniqueName;
    std::string   _exportPortTargetBlockUniqueName;

    ax::NodeEditor::EditorContext* _editorPtr = nullptr;

    /// Fitted: the node editor restores the previous view when the canvas resizes, so the fit repeats
    enum class Relayout : std::uint8_t { Idle, Measuring, CheckingStored, Fitting, Fitted }; // CheckingStored: laid out only if stored blocks overlap

    bool                            _firstDraw       = true;
    Relayout                        _relayout        = Relayout::Idle;
    std::size_t                     _measuringFrames = 0UZ;
    bool                            _ownsLayout      = false; // laid out here and no block moved by hand since: edits lay the graph out again
    bool                            _keepLayoutOrder = false;
    bool                            _keepViewIfShown = false; // after an edit the view moves only if the graph left it
    std::size_t                     _layoutStructure = 0UZ;   // hash of the blocks and connections laid out
    std::unordered_set<std::string> _laidOutBlocks;
    ImVec2                          _lastCanvasSize;

    /// groups opened here push aside what their frames need; closing them puts it back exactly, unless it was moved by hand or laid out since
    struct OpenedGroup {
        std::string blockUniqueName;
        ImVec2      closedSize;
    };
    std::vector<OpenedGroup>                                _openedGroups;           // in the order opened
    std::unordered_map<std::string, UiGraphBlock::StoredXY> _placesWithGroupsClosed; // of the blocks and groups pushed aside
    struct OpeningGroup {
        std::string blockUniqueName;
        bool        areMembersPlaced; // else they are laid out
        bool        areMembersTurned = false;
    };
    std::optional<OpeningGroup> _openingGroup; // until its members are measured and its frame is drawn around them
    struct Slide {
        double                                  startedAtSeconds; // on the ImGui::GetTime() clock
        std::unordered_map<std::string, ImVec2> offsets;          // where each pushed block or group came from, seen from where it goes
    };
    std::optional<Slide> _slide; // the stored positions are where the blocks go

    const UiGraphBlock* _filterBlock         = nullptr;
    const UiGraphBlock* _hoveredBlock        = nullptr; // compared, never dereferenced
    double              _hoveredSinceSeconds = 0.;      // on the ImGui::GetTime() clock
    struct Rename {
        std::string blockUniqueName;
        std::string newName;
        bool        focusPending = true;
        std::string portName{}; // of the block's exported port to rename; empty: the block itself
    };
    std::optional<Rename> _rename;
    struct LabelClick {
        std::string blockUniqueName;
        double      releasedAtSeconds = -1.; // on the ImGui::GetTime() clock; negative: still pressed
    };
    std::optional<LabelClick>               _labelClick;     // on a block already selected: renames it once no double-click followed, unless it dragged
    std::optional<std::vector<std::string>> _multiSelection; // touch Select mode, by unique name: a tap adds or removes a block instead of replacing the selection
    struct TouchActions {
        bool group   = false;
        bool ungroup = false;
        bool rename  = false;
    };
    TouchActions drawTouchActionBar(ImVec2 canvasScreenTopLeft, ImVec2 canvasSize);
    std::string  _selectedBlockUniqueName;
    std::string  _inlinePreviewHoveredTarget; // of the previous frame

    // a changed count refreshes NodeIds that may dangle
    std::uint64_t _seenBlockDestructionCount = 0;

    components::BlockControlsPanelContext _editPaneContext;
    components::SplitterState             _splitter;
    ImVec2                                _contextMenuPosition;

    float                                _timeSpentHoldingPin = 0.0;
    std::optional<ExportPortMessageData> _draggingPinExportRequest;

    std::optional<components::BlockDragConnectInteraction> _blockDragConnect;
    std::optional<components::UiControlPropertyLinkPopup>  _uiControlPropertyLinkPopup;
    std::optional<components::UiControlMultiSelectPopup>   _uiControlMultiSelectPopup;
    std::optional<components::ModifyUiConnectionsPopup>    _modifyUiConnectionsPopup;

    std::optional<std::string> _focusBlockRequest;
    std::optional<ImVec2>      _focusedNodeSize;

    std::unordered_map<std::string, ImVec2>                        _measuredNodeSizes;
    std::unordered_map<std::string, std::vector<std::size_t>>      _inputOrders;    // per block with interchangeable inputs, set by the layout
    std::unordered_map<std::string, flowgraph_layout::Orientation> _orientedBlocks; // drawn other than left to right
    std::size_t                                                    _orientationStructure = 0UZ;
    float                                                          _settingsTextAlpha    = 1.f;
    std::optional<Pinch>                                           _pinch;
    struct OneFingerPan {
        ImVec2 canvasPointUnderFinger;
        ImVec2 pressedAt;
        bool   pressedOnEmptyCanvas;
        bool   dragging = false;
    };
    std::optional<OneFingerPan>  _oneFingerPan;
    std::optional<float>         _pinchDistanceAtZoomLimit; // pixels between the fingers when the pinch reached the closest or farthest view
    static constexpr std::size_t kMaximumMeasuringFrames = 4UZ;
    void                         applyPinchZoom();
    [[nodiscard]] bool           zoomThroughGroups(float zoomSteps, ImVec2 screenPosition); // positive zooms in; true when it entered or left a group
    void                         applyOneFingerPan();
    [[nodiscard]] ImVec2         measuredNodeSize(const UiGraphBlock& block) const;
    [[nodiscard]] ImVec2         reservedNodeSize(const UiGraphBlock& block) const; // as large as the same block of each other tab
    [[nodiscard]] bool           isEveryNodeMeasured(const UiGraphBlock& rootBlock, bool withHiddenTabs = false) const;
    [[nodiscard]] bool           anyNodesOverlap(const UiGraphBlock& rootBlock) const;
    [[nodiscard]] float          reservedBottomPixels() const;
    [[nodiscard]] float          reservedTopPixels() const;

    UiGraphBlock* _blockContextMenuRequest = nullptr;
    UiGraphBlock* _regionFoldRequest       = nullptr; // its frame's fold button was clicked: folds it instead of selecting it
    bool          _regionButtonPressed     = false;   // a button of a region's title row or lanes took this frame's click, which selects nothing

    std::uint64_t _graphPreviewContextMenuId = 0;

    std::unordered_map<const UiGraphPort*, ImVec2>              _pinPivots;
    std::unordered_map<const UiGraphEdge*, std::vector<ImVec2>> _linkPaths;      // as drawn last, in canvas coordinates
    std::map<std::string, ImRect, std::less<>>                  _laneButtons;    // a region's tabs and crosses as drawn last, in canvas coordinates, by "<region> tab <k>" and "<region> remove <k>"
    std::vector<ImRect>                                         _laneFrames;     // each row's frame, tabs included, as drawn last, in canvas coordinates
    std::map<std::string, ImRect, std::less<>>                  _regionContents; // an open region's blocks and lanes as drawn last, in canvas coordinates, by unique name: its return links run around them
    std::unordered_map<const UiGraphPort*, ImVec2>              _pinDirections;  // outwards, where the link leaves or arrives
    struct LinkBus {                                                             // links from three or more output ports of one side of a block, drawn as one where their routes run together
        std::vector<std::size_t> links;                                          // into the routed links, in link order
        std::vector<ImVec2>      trunk{};                                        // the run they share, from the joint
        ImVec2                   mark;                                           // midway along the trunk's longest run, else where the ports' stubs meet
        std::size_t              signalCount = 0UZ;                              // distinct output ports
        bool                     isExpanded  = false;
    };
    struct RoutedLinks {
        std::vector<link_routing::Link>       links{};
        std::vector<link_routing::Box>        blocks{};
        link_routing::Style                   style{};
        link_routing::Options                 options{};
        std::vector<std::vector<std::size_t>> busCandidates{}; // per source block not expanded
        std::vector<link_routing::Route>      routes{};
        std::vector<LinkBus>                  buses{}; // merged, then expanded ones, whose mark merges them again
    };
    std::optional<RoutedLinks>                                       _routedLinks;
    std::unordered_map<const UiGraphEdge*, std::vector<std::string>> _busPortsOfLink; // per frame: a merged bus's source ports, by each of its links   // reused while no port or block moves
    std::unordered_map<const UiGraphBlock*, ImVec4>                  _deviceColours;  // per frame: the blocks running on a device

    // set from within a context menu, handled once the menu popup is closed (a modal opened from inside a popup would be nested in it)

    float        _timeSpentHoveringBoundingBoxExterior    = 0.0;
    bool         _wasHoveringBoundingBoxExteriorThisFrame = false;
    EdgeConflict _popupEdgeConflict{};

    FlowgraphEditor(std::string name, UiGraphModel& graphModel, UiGraphBlock* rootBlock, std::size_t level) : _editorConfig(defaultEditorConfig()), _editorName(std::move(name)), _editorLevel(level), _graphModel(&graphModel), _rootBlockUniqueName(rootBlock->blockUniqueName), _exportPortTargetBlockUniqueName(rootBlock->blockUniqueName), _editorPtr(ax::NodeEditor::CreateEditor(std::addressof(_editorConfig))) {
        makeCurrent();
        _editPaneContext.showNeighboursPreview = true;
        _editPaneContext.focusBlockRequest     = [this](const std::string& uniqueName) { requestFocusOnBlock(uniqueName); };
        _editPaneContext.stackTwinsOf          = [this](const UiGraphBlock& member) { return member.parentBlock == this->rootBlock() ? std::vector<UiGraphBlock*>{} : stackTwinsOf(member); }; // an entered region shows each branch in a row of its own

        if (rootBlock->isScheduler()) {
            if (!rootBlock->childBlocks.empty()) {
                assert(std::get_if<UiGraphBlock::SchedulerBlockInfo>(&rootBlock->blockCategoryInfo) && std::get_if<UiGraphBlock::SchedulerBlockInfo>(&rootBlock->blockCategoryInfo)->childrenLoaded);
                _rootBlockUniqueName = rootBlock->childBlocks.front()->blockUniqueName;
            }
            // otherwise the children of the scheduler block are not loaded yet, we check every draw() to see if they are
        }
    }

    ~FlowgraphEditor() {
        makeCurrent();
        ax::NodeEditor::DestroyEditor(_editorPtr);
    }
    FlowgraphEditor(const FlowgraphEditor&)            = delete;
    FlowgraphEditor& operator=(const FlowgraphEditor&) = delete;

    void dropReferencesToDeletedBlocks();
    void focusOnBlockWithDefaultZoomLevel(const UiGraphBlock& block) const;
    void drawUiControlPopups();

    /// how the user drags a connection from a UI block and which blocks are valid targets: what to draw
    [[nodiscard]] std::optional<components::BlockDragConnectOverlay> updateUiControlDragConnect(std::span<UiGraphBlock* const> drawnBlocks);

    void makeCurrent() { ax::NodeEditor::SetCurrentEditor(_editorPtr); }

    ax::NodeEditor::Config defaultEditorConfig() {
        ax::NodeEditor::Config config;
        config.SettingsFile = nullptr;
        config.UserPointer  = this;

        config.SaveSettings = [](const char* data, size_t size, ax::NodeEditor::SaveReasonFlags /*reason*/, void* userPointer) -> bool {
            auto* editor = static_cast<FlowgraphEditor*>(userPointer);
            if (auto root = editor->rootBlock()) {
                root->storedEditorSettings.assign(data, size);
            }
            return true;
        };

        config.LoadSettings = [](char* data, void* userPointer) -> size_t {
            auto*       editor   = static_cast<FlowgraphEditor*>(userPointer);
            const auto  root     = editor->rootBlock();
            const auto& settings = root ? root->storedEditorSettings : std::string{};
            if (data) {
                settings.copy(data, settings.size());
            }
            return settings.size();
        };

        return config;
    }

    void requestExportPort(const ExportPortMessageData& request);
    void exportAllUnusedPorts();

    [[nodiscard]] std::vector<const UiGraphEdge*> externalEdgesForExportedPort(const std::string& exportedName) const;
    struct PortOnFrame {
        const UiGraphPort* port;
        std::string        name; // as shown: the port's own name for GR4's default exported name
        std::string        label;
    };
    [[nodiscard]] std::vector<PortOnFrame> portsOnFrame() const;
    [[nodiscard]] gr::Message              exportPortMessage(const ExportPortMessageData& request) const;
    void                                   drawGroupFrame(const BoundingBox& frame);
    [[nodiscard]] bool                     hasExternalEdgesForExportedPort(const std::string& exportedName) const { return !externalEdgesForExportedPort(exportedName).empty(); }
    [[nodiscard]] const UiGraphEdge*       internalEdgeForInputPort(const ExportPortMessageData& request) const;
    void                                   requestEdgeRemoval(const UiGraphEdge& edge);

    [[nodiscard]] static std::optional<ImVec4> canvasBackgroundColor() {
        if (!LookAndFeel::instance().flowgraph.canvasBackground) {
            return std::nullopt; // transparent, let caller default to whatever is behind the canvas
        }
        return LookAndFeel::instance().palette().flowgraph.background;
    }

    void updateStyle() {
        makeCurrent();

        const auto& flowgraphLookAndFeel = LookAndFeel::instance().flowgraph;
        const auto& palette              = LookAndFeel::instance().palette();

        auto& style = ax::NodeEditor::GetStyle();
        applyNodeStyle(style);
        style.PinRounding   = flowgraphLookAndFeel.imguiNodeEditorPortRounding;
        style.GroupRounding = flowgraphLookAndFeel.imguiNodeEditorGroupNodeRounding;
        style.LinkStrength  = flowgraphLookAndFeel.linkStrength;

        using enum ax::NodeEditor::StyleColor;
        style.Colors[StyleColor_Bg]                  = canvasBackgroundColor().value_or(ImVec4{});
        style.Colors[StyleColor_Grid]                = flowgraphLookAndFeel.canvasGrid ? palette.flowgraph.grid : ImVec4{};
        style.Colors[StyleColor_NodeSelRect]         = palette.flowgraph.selectionRect;
        style.Colors[StyleColor_NodeSelRectBorder]   = palette.flowgraph.selectionRectBorder;
        style.Colors[StyleColor_HovLinkBorder]       = palette.flowgraph.linkHovered;
        style.Colors[StyleColor_SelLinkBorder]       = palette.flowgraph.linkSelected;
        style.Colors[StyleColor_HighlightLinkBorder] = palette.flowgraph.linkHighlighted;
        style.Colors[StyleColor_LinkSelRect]         = palette.flowgraph.selectionRect;
        style.Colors[StyleColor_LinkSelRectBorder]   = palette.flowgraph.selectionRectBorder;
        style.Colors[StyleColor_PinRect]             = palette.flowgraph.pinRect;
        style.Colors[StyleColor_PinRectBorder]       = palette.flowgraph.pinRectBorder;
    }

    /// `graphPreviewDock` was drawn before the editor
    void draw(const ImVec2& contentTopLeft, const ImVec2& contentSize, const GraphPreviewDockResult& graphPreviewDock);

    [[nodiscard]] UiGraphBlock* rootBlockOrAdoptExchangedGraph();
    [[nodiscard]] Buttons       availableButtons() const;
    void                        applyClickedButtons(const Buttons& clicked);
    void                        drawExportPortNamePopup();
    void                        drawEdgeConflictPopup();
    void                        drawOneOfStackedEditPopup();
    void                        drawLaneRenamePopup();
    void                        applyEdgeConflictResolution();
    void                        selectOrOpenMenuOnCanvasClick(const std::optional<GraphPreviewDrawResult>& graphPreviewDrawResult);
    void                        drawBackgroundContextMenu();
    void                        requestBlockControlsPanelInSplitPane(ImVec2 contentScreenTopLeft, ImVec2 contentSize, bool horizontalSplit, float splitRatio);

    void requestRelayout() {
        _relayout        = Relayout::Measuring;
        _keepLayoutOrder = false;
        _measuredNodeSizes.clear();
    }

    void requestFocusOnBlock(std::string uniqueName) {
        _focusBlockRequest = std::move(uniqueName);
        _focusedNodeSize.reset();
    }

    void drawPortExportToggleSubmenu(const char* submenuLabel, const char* submenuIcon, const std::vector<UiGraphPort>& ports, const char* portDirection);

    void requestPortExportChange(const UiGraphPort& port, const char* portDirection, bool exported);

    [[nodiscard]] bool hasGraphPreviews() const { return graphPreviews != nullptr && areGraphPreviewsEnabled(); }
    [[nodiscard]] bool showsGraphPreviewDock() const { return hasGraphPreviews() && effectiveGraphPreviewStyle() == GraphPreviewStyle::BottomDock && graphPreviews->previewCount() > 0UZ; }

    void                                                selectBlock(UiGraphBlock& block);
    [[nodiscard]] std::optional<GraphPreviewDrawResult> drawInlineGraphPreviews(std::span<const InlinePreviewAnchor> anchors, ImRect canvas);

    [[nodiscard]] ImRect                 nodeRectInCanvas(const UiGraphBlock& block);
    [[nodiscard]] bool                   isBlockHoveredOrSelected(std::string_view blockUniqueName);
    [[nodiscard]] GraphPreviewDockResult drawGraphPreviewDock(ImVec2 screenTopLeft, ImVec2 size);
    void                                 drawGraphPreviewTargetHighlight(const UiGraphBlock& block);
    void                                 drawGraphPreviewPortHighlight(const UiGraphBlock& block);
    void                                 applyGraphPreviewInteraction(const GraphPreviewDrawResult& drawResult);
    void                                 drawGraphPreviewContextMenu();

    /// `graphPreviewHoveredTarget`: the block highlighted as the target of a hovered preview in the dock
    [[nodiscard]] DrawGraphResult drawGraph(const ImVec2& size, std::string_view graphPreviewHoveredTarget = {});
    /// this only makes sense during a call to drawGraph()
    [[nodiscard]] GraphDrawContext makeGraphDrawContext(std::span<UiGraphBlock* const> drawnBlocks, std::string_view graphPreviewHoveredTarget);
    void                           restoreStoredNodePositions(std::span<UiGraphBlock* const> graphBlocks);
    void                           drawGraphBlock(UiGraphBlock& block, const UiGraphModel::ControlledPropertyMap& controlledProperties, const GraphDrawContext& context);
    [[nodiscard]] bool             applyRequestedNodeLayout(UiGraphBlock& rootBlock);
    void                           applyFocusBlockRequest(bool canvasResized);
    void                           setRegionFolded(UiGraphBlock& region, bool folded); // saved in its `ui_constraints`, so in the flow-graph file
    void                           finishOpening(const UiGraphBlock& rootBlock);
    void                           makeRoomForOpenedGroups(const UiGraphBlock* closing = nullptr);
    void                           placeBlock(UiGraphBlock& block, ImVec2 position);
    void                           moveMembers(UiGraphBlock& group, ImVec2 by);
    void                           drawRegionFrame(UiGraphBlock& region); // a group node around its members, titled with its name and kind: selected and dragged like a block
    struct RegionLiveState {
        std::optional<gr::Size_t>  passes;         // a loop's: the running invocation's, else the last
        std::optional<std::size_t> litBranch;      // the case branch running, or the lane of the latest context
        bool                       isLive = false; // the head answered within kLiveStateStaleSeconds
    };
    [[nodiscard]] RegionLiveState    regionLiveStateOf(const UiGraphBlock& region); // asks the head while called, at most at kLiveStatePollSeconds
    void                             drawPeekLoupe();
    void                             drawEdges(std::span<const CanvasLink> links, std::span<UiGraphBlock* const> drawnBlocks, const GraphDrawContext& context);
    [[nodiscard]] const RoutedLinks& routeLinks(std::span<const CanvasLink> canvasLinks, std::span<UiGraphBlock* const> drawnBlocks);
    void                             updateBoundingBoxExteriorHoverTime();

    void           drawDescriptionTooltip(const UiGraphBlock& block, const ImRect& glyph);
    NodeDrawResult drawGlyphOnlyNode(UiGraphBlock& block, std::span<const UiGraphPort* const> inputPorts, std::span<const UiGraphPort* const> outputPorts, float maxHeight);
    void           registerPins(std::span<const UiGraphPort* const> inputPorts, std::span<const UiGraphPort* const> outputPorts, ImVec2 nodeSize, NodeDrawResult& result);
    NodeDrawResult drawNode(                                                         //
        UiGraphBlock&                                          block,                //
        const UiGraphModel::ControlledPropertyMap&             controlledProperties, //
        std::span<const UiGraphPort* const>                    inputPorts,           //
        std::span<const UiGraphPort* const>                    outputPorts,          //
        std::optional<components::PropertyConnectionIndicator> connectionPreview);

    void updatePinDrag(BoundingBox boundingBox, ImVec4 linkColor);

    void sendPinsConnectedGraphMessage(ax::NodeEditor::PinId startPinId, ax::NodeEditor::PinId endPinId);

    void drawComputeDomainTag(UiGraphBlock& block, const std::optional<components::ComputeDomainTag>& computeDomain);

    /// only while the editor is active, in canvas (local) space
    void drawBoundingBoxExterior(const BoundingBox& canvasSpacingBoundingBox);

    Buttons drawButtons(const ImVec2& canvasScreenTopLeft, const ImVec2& canvasSize, Buttons buttons);

    void sortNodes(UiGraphBlock* rootBlock);
    /// `drawnY` (NaN: none): interchangeable inputs face their sources as drawn, not as laid out
    [[nodiscard]] std::pair<std::vector<flowgraph_layout::Position>, std::vector<flowgraph_layout::Orientation>> layOut(std::span<UiGraphBlock* const> blocks, const UiGraphBlock& rootBlock, std::span<const float> previousY, std::span<const float> drawnY = {});
    void                                                                                                         rememberOrientations(std::span<UiGraphBlock* const> blocks, const UiGraphBlock& rootBlock, const std::vector<flowgraph_layout::Orientation>& orientations);
    [[nodiscard]] flowgraph_layout::Orientation                                                                  orientationOf(const UiGraphBlock& block) const;
    [[nodiscard]] std::vector<const UiGraphPort*>                                                                orderedInputPorts(UiGraphBlock& block) const;

    void fitIntoView(const UiGraphBlock& rootBlock) const;

    void requestBlockDeletion(const std::string& blockName);

    void requestBlocksGrouping(std::string graphType, const std::vector<std::string>& uniqueNames);

    void requestBlocksUngrouping(const std::string& uniqueName);
    void undoLastEdit();
    void editRunningGraph(std::string undoLabel, std::function<void()> sendChange);             // the change goes as messages, after the file it undoes back to has arrived
    void editRegion(std::string undoLabel, const std::expected<RegionEdit, std::string>& edit); // GR4 edits no region's body by message: the file is rebuilt
    void addLane(LaneCopy copy);
    void applyRegionEdit(std::string undoLabel, const RegionEdit& edit);
    void deleteBlock(const UiGraphBlock& block);
    /// a block dropped on a link inside an open region moves in, a member dropped clearly outside the frame it had when the drag began moves out
    struct MembershipDrag {
        const UiGraphBlock*                                 block;
        std::vector<std::pair<const UiGraphBlock*, ImRect>> framesAtStart;
    };
    std::optional<MembershipDrag>                     _membershipDrag;
    bool                                              _regionEditRestartShown = false;
    std::optional<std::pair<std::string, RegionEdit>> _askedOneOfStackedEdit; // its undo label and edit, until the user answers
    std::optional<LaneRename>                         _renamedLane;           // until the user confirms or cancels
    struct Peek {
        std::string              blockUniqueName;
        std::vector<std::string> portNames{};    // a peeked link's source port, or a merged bus's; empty: the whole block
        std::optional<ImVec2>    at{};           // canvas: where a link was peeked
        bool                     pinned = false; // kept until Esc or a click outside; else until Space is released
    };
    std::optional<Peek>                                                            _peek;                               // a group's interior, else a block's or link's signal, in the loupe
    static inline double                                                           _groupZoomPausedUntilSeconds   = 0.; // shared by the levels a gesture crosses; on the ImGui::GetTime() clock, each zoom step until then extends it
    double                                                                         _selectionContextsAskedSeconds = 0.; // on the ImGui::GetTime() clock
    std::unordered_map<std::string, double>                                        _livePollSeconds;                    // per shown region, when its head's live state was last asked for, on the ImGui::GetTime() clock
    void                                                                           updateMembershipDrag(const UiGraphBlock& root);
    [[nodiscard]] std::optional<std::pair<const UiGraphPort*, const UiGraphPort*>> nearestRegionLink(const UiGraphBlock& region, ImVec2 point) const;

    [[nodiscard]] std::vector<std::string> selectedBlockUniqueNames();

    void drawGroupingChoices(const std::vector<std::string>& uniqueNames);
    enum class ClipboardAction { Copy, Cut, Duplicate };
    void                                                 copyBlocks(ClipboardAction action, std::vector<std::string> uniqueNames);
    [[nodiscard]] std::expected<PastePlace, std::string> pastePlace();                                                                     // below this editor's blocks
    void                                                 editFlowGraph(std::string undoLabel, FlowGraphEdit edit);                         // through the running graph's file: GR4 cannot add a loop or case head to a running graph
    std::optional<std::string>                           chooseRunner(const char* label, const char* icon, std::string_view excludedType); // a submenu of the known runners but `excludedType`
    [[nodiscard]] std::vector<const UiGraphBlock*>       groupableBlocks(const std::vector<std::string>& uniqueNames) const;

    /// the block of _selectedBlockUniqueName, or nullptr when it does not exist (anymore)
    [[nodiscard]] UiGraphBlock* findSelectedBlock();

    void drawChangeBlockTypeSubmenu(const UiGraphBlock& block);

    void drawBlockContextMenu();

    void setFilterBlock(const UiGraphBlock* block) { _filterBlock = block; }

    UiGraphModel* graphModel() const { return _graphModel; }

    UiGraphBlock* rootBlock() const {
        if (!_rootBlockUniqueName.empty()) {
            return _graphModel->recursiveFindBlockByUniqueName(_rootBlockUniqueName).block;
        }
        return nullptr;
    }

    UiGraphBlock* exportPortTargetBlock() const {
        if (!_exportPortTargetBlockUniqueName.empty()) {
            return _graphModel->recursiveFindBlockByUniqueName(_exportPortTargetBlockUniqueName).block;
        }
        return nullptr;
    }
    std::optional<SchedulerGraphPair> ownersForRoot() const {
        auto* root = rootBlock();
        if (!root) {
            return {};
        }
        using RetType        = std::optional<SchedulerGraphPair>;
        const auto graphCase = [root](const UiGraphBlock::GraphBlockInfo& graphInfo) -> RetType { //
            return SchedulerGraphPair{graphInfo.ownerSchedulerUniqueName, root->blockUniqueName};
        };
        const auto schedulerCase = [root](const UiGraphBlock::SchedulerBlockInfo&) -> RetType {
            assert(root->childBlocks.size() == 1);
            return SchedulerGraphPair{root->blockUniqueName, root->childBlocks.front()->blockUniqueName};
        };
        const auto elseCase = [](const auto&) -> RetType {
            assert(false && "A normal block can not be editor root because it cannot have children nor edges");
            return {};
        };
        return std::visit(gr::meta::overloaded{graphCase, schedulerCase, elseCase}, root->blockCategoryInfo);
    }
};

struct FlowgraphPage {
    enum class Alignment {
        Left,
        Right,
    };

    bool showEditorControls  = true;
    bool showUiControlBlocks = true;

    std::function<void(components::BlockControlsPanelContext&, const ImVec2&, const ImVec2&)> requestBlockControlsPanel;
    std::function<void(std::string)>                                                          requestApplyGraph; // the YAML tab's Apply; unset: the scheduler exchanges its graph in place

    enum class Tab {
        LocalGraph,
        LocalYaml,
    };

    Dashboard*    _dashboard   = nullptr;
    UiGraphModel* _graphModel  = nullptr;
    Tab           _selectedTab = Tab::LocalGraph;

    std::deque<FlowgraphEditor>           _editors;
    std::optional<FlowGraphUndo>          undo;                // kept across the reload an edit causes, cleared by any change it cannot undo
    std::map<std::string, std::string>    contextsToActivate;  // by block name, after the reload an edit causes: GR4 loads a file with the default context applying
    std::map<std::string, std::string>    _contextsDue;        // those of the graph model that reload brought
    std::optional<std::size_t>            _leaveToEditorLevel; // applied once every editor is drawn: leaving destroys the editor being drawn
    GraphPreviews                         _graphPreviews;
    std::chrono::steady_clock::time_point _graphPreviewsLastShown{};

    std::unique_ptr<SignalSelector> _remoteSignalSelector;
    NewBlockSelector                _newBlockSelector;

    FlowgraphPage() = default;
    ~FlowgraphPage();

    void drawUiControlWidget(const UiGraphBlock& control, float maxWidth);
    void drawNodeEditorTab(ImVec2 contentSize);
    void drawLocalNodeEditor(ImVec2 size);
    void drawLocalYamlTab(const ImRect& rect);
    void drawWidgetOfPageLayout(std::string_view widget, const ImRect& rect);
    void requestLocalYamlRefresh();
    void applyGraph(std::string graphYaml);

    void draw() noexcept;

    /// this should be called every frame even when the flowgraph is not being displayed
    void updateGraphPreviews(std::chrono::steady_clock::time_point now);

    void setDashboard(Dashboard* dashboard) {
        setGraphModel(dashboard ? std::addressof(dashboard->session.graphModel) : nullptr);
        _dashboard = dashboard;
    }
    void setGraphModel(UiGraphModel* graphModel) {
        _dashboard  = nullptr;
        _graphModel = graphModel;
        if (graphModel != nullptr) {
            _contextsDue = std::exchange(contextsToActivate, {});
        }
        _remoteSignalSelector.reset();
        reset();
    }
    void reset();

    auto editorCount() const { return _editors.size(); }
    void pushEditor(std::string name, UiGraphModel& model, UiGraphBlock* rootBlock);
    void popEditor();
    void jumpViewToBlock(std::string_view blockUniqueName);

    void updateStyle(); // reads from LookAndFeel::instance().style

    void requestRelayout() {
        if (!_editors.empty()) {
            currentEditor().requestRelayout();
        }
    }

    FlowgraphEditor& currentEditor() { return _editors.back(); }
};

} // namespace gr::od
