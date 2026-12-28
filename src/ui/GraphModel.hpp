#ifndef GRAPHMODEL_H
#define GRAPHMODEL_H

#include <chrono>
#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockRegistry.hpp>
#include <gnuradio-4.0/Graph.hpp>

#include "UniqueNameRegistry.hpp"
#include "blocks/DrawableBlockConfig.hpp"
#include "blocks/TargetMap.hpp"

namespace gr::od {

/// e.g. "opendigitizer::ImPlotSink" for "opendigitizer::ImPlotSink<float32>"
[[nodiscard]] constexpr std::string_view withoutTemplateArguments(std::string_view typeName) { return typeName.substr(0UZ, typeName.find('<')); }

/// the C++ type name without its template parameters, e.g. "gr::od::ImPlotSink" for ImPlotSink<float>
template<typename TBlock>
[[nodiscard]] consteval std::string_view baseTypeName() {
    return withoutTemplateArguments(gr::meta::type_name<TBlock>());
}

/// accept the registered id as well as the C++ type name

[[nodiscard]] bool isChartTypeName(std::string_view typeName);
[[nodiscard]] bool isPlotSinkTypeName(std::string_view typeName);
[[nodiscard]] bool isDataSetPlotSinkTypeName(std::string_view typeName);

/// the UI ignores a block whose ui_constraints map kHiddenBlockUiConstraintsKey to true and kGraphPreviewIdUiConstraintsKey to an id
/// its UiGraphModel issued, and shows a block hidden by another session or file
inline constexpr std::string_view kHiddenBlockUiConstraintsKey    = "hidden";
inline constexpr std::string_view kGraphPreviewIdUiConstraintsKey = "graph_preview";

void removeHiddenBlocksAndConnections(gr::property_map& serializedGraph, const std::set<std::uint64_t>& issuedGraphPreviewIds);

[[nodiscard]] std::uint64_t randomGraphPreviewIdStart();

struct UiGraphModel;
struct UiGraphBlock;

struct UiGraphPort {
    enum class Role { Source, Destination };

    UiGraphBlock* ownerBlock = nullptr;

    std::string                portName; // "name#i" for member i of a port collection, as GR4 names it
    std::string                portType;
    gr::PortDirection          portDirection;
    std::size_t                topLevel = 0UZ;
    std::optional<std::size_t> subIndex;

    UiGraphPort(UiGraphBlock* owner) : ownerBlock(owner) {}

    /// the exported name in `exportedTo`, the root block (graph or scheduler); nullopt when not exported
    [[nodiscard]] std::optional<std::string> getExportedName(const UiGraphBlock* exportedTo) const;
    [[nodiscard]] bool                       isExportedTo(const UiGraphBlock* exportedTo) const { return getExportedName(exportedTo).has_value(); }
};

struct UiGraphEdge {
    UiGraphPort* edgeSourcePort      = nullptr;
    UiGraphPort* edgeDestinationPort = nullptr;

    std::string        edgeSourceBlockUniqueName;
    gr::PortDefinition edgeSourcePortDefinition;
    std::string        edgeDestinationBlockUniqueName;
    gr::PortDefinition edgeDestinationPortDefinition;

    std::int32_t edgeWeight        = 0;
    gr::Size_t   edgeMinBufferSize = 0;
    gr::Size_t   edgeBufferSize    = 0;
    gr::Size_t   edgeNReaders      = 0;
    gr::Size_t   edgeNWriters      = 0;
    std::string  edgeName;
    std::string  edgeState;
    std::string  edgeType;

    UiGraphEdge() : edgeSourcePortDefinition(std::string()), edgeDestinationPortDefinition(std::string()) {}

    UiGraphBlock* getBlock(UiGraphPort::Role role) const {
        if (role == UiGraphPort::Role::Source) {
            return edgeSourcePort ? edgeSourcePort->ownerBlock : nullptr;
        } else {
            return edgeDestinationPort ? edgeDestinationPort->ownerBlock : nullptr;
        }
    }
};

struct UiGraphBlock {
    struct NormalBlockInfo {
        std::string ownerGraphUniqueName;
        std::string ownerSchedulerUniqueName;
    };
    struct GraphBlockInfo {
        std::string ownerSchedulerUniqueName;
    };
    struct SchedulerBlockInfo {
        bool childrenLoaded = false;
    };

    enum class SearchProperty { UniqueName, Name };

    struct ContextTime {
        std::string   context;
        std::uint64_t time = 1;
    };

    enum class SettingsControlType {
        Color,
        Checkbox,
        Slider,
        Keypad,
        Combo,
        TextInput,
    };

    struct SettingsMetaInformation {
        std::string              unit;
        std::string              description;
        bool                     isVisible = false;
        std::optional<double>    minValue;
        std::optional<double>    maxValue;
        std::vector<std::string> enumValues;

        SettingsControlType controlType(const gr::pmt::Value& value) const;
    };

    struct PortNameMapper {
        std::string internalName;
        std::string exportedName;
        auto        operator<=>(const PortNameMapper&) const = default;
        bool        operator==(const PortNameMapper&) const  = default;
    };

    struct StoredXY {
        float x = 0;
        float y = 0;
    };

    UiGraphModel* ownerGraph  = nullptr;
    UiGraphBlock* parentBlock = nullptr;

    std::string blockUniqueName;

    std::variant<std::monostate, NormalBlockInfo, GraphBlockInfo, SchedulerBlockInfo> blockCategoryInfo;

    std::string blockName;
    std::string blockTypeName;

    // of the block's type, as registered here
    std::string    typeDescription; // Markdown; empty: none
    gr::UICategory drawableCategory = gr::UICategory::None;
    std::string    iconGlyphSvg;   // empty: none
    std::string    iconOutlineSvg; // the block's own outline, in place of iconShape; empty: none
    gr::BlockShape iconShape = gr::BlockShape::rectangle;

    // searched by name: linear search suffices for graphs of few blocks
    std::vector<std::unique_ptr<UiGraphBlock>> childBlocks;
    std::vector<UiGraphEdge>                   childEdges;

    bool newGraphDataBeingSet = false;

    std::optional<gr::property_map> unconfirmedUiConstraints; // the editor's latest, until a GR4 reply reports the same

    ContextTime              activeContext;
    double                   activeContextReadSeconds = -1.; // on the ImGui::GetTime() clock
    ContextTime              liveContext;                    // of the latest context tag; empty: none seen
    std::vector<std::string> liveContextsSeen;               // every context a reply named as the latest, in the order first seen
    std::vector<ContextTime> contexts;                       // every stored version, as GR4 last listed them

    struct StoredSettings {
        std::optional<gr::property_map> settings;               // the context's latest version; nullopt: asked, not answered yet
        gr::property_map                refused;                // the last edit's values GR4 refused
        double                          askedSinceSeconds = 0.; // on the ImGui::GetTime() clock
    };
    std::map<std::string, StoredSettings, std::less<>> storedSettings; // by context name, "" the default

    gr::property_map blockSettings;

    std::string computeDomainFallbackReason; // GR4's ComputeDomainFallback for the current run: ran on the host instead; empty: none
    std::string errorText;                   // of the last error reply naming this block; empty: none since it was last selected
    double      errorSinceSeconds    = 0.;   // on the ImGui::GetTime() clock
    double      settingsSinceSeconds = 0.;   // when its settings last arrived, on the ImGui::GetTime() clock

    std::map<std::string, SettingsMetaInformation> blockSettingsMetaInformation;

    std::map<std::string, std::set<PortNameMapper>> exportedInputPorts;
    std::map<std::string, std::set<PortNameMapper>> exportedOutputPorts;

    std::optional<StoredXY> storedXY;

    std::string storedEditorSettings;

    std::vector<UiGraphPort> _inputPorts;
    std::vector<UiGraphPort> _outputPorts;

    UiGraphBlock(UiGraphModel* ownerGraph_, UiGraphBlock* parentBlock_) : ownerGraph(ownerGraph_), parentBlock(parentBlock_) {}

    ~UiGraphBlock();

    UiGraphBlock(const UiGraphBlock&)            = delete;
    UiGraphBlock& operator=(const UiGraphBlock&) = delete;
    UiGraphBlock(UiGraphBlock&&)                 = delete;
    UiGraphBlock& operator=(UiGraphBlock&&)      = delete;

    std::string ownerSchedulerUniqueName() const {
        return std::visit(gr::meta::overloaded{[this](const SchedulerBlockInfo&) { return blockUniqueName; }, //
                              [](std::monostate) {
                                  assert(false && "monostate can not be info for an initialized block");
                                  return std::string();
                              }, //
                              [](const auto& info) { return info.ownerSchedulerUniqueName; }},
            blockCategoryInfo);
    }

    const std::vector<UiGraphPort>& inputPorts() { return _inputPorts; }
    const std::vector<UiGraphPort>& outputPorts() { return _outputPorts; }

    void setSetting(std::string_view keyToUpdate, gr::pmt::Value&& updatedValue);
    void setUiConstraints(gr::property_map constraints); // takes effect now, before GR4 applies the Set
    void setUiConstraint(std::string_view key, gr::pmt::Value value);
    void resetDefaults();
    void keepUnconfirmedUiConstraints(); // a reply that predates the Set still reports the old value
    void setBlockData(const gr::property_map& data);
    void setBasicBlockData(const gr::property_map& blockData);
    void setBlockName(std::string newBlockName);
    /// rebuilds _inputPorts and _outputPorts: graphs and schedulers from their children's exported ports, other blocks from their own port list;
    /// true when derived from exported ports, i.e. when the ports may have changed
    [[nodiscard]] bool         updatePorts(const gr::property_map& blockData);
    void                       setGraphChildren(const gr::property_map& data);
    void                       setSchedulerGraph(const gr::property_map& data);
    std::optional<UiGraphEdge> parseEdgeData(const gr::property_map& edgeData);

    /// subgraph blocks change their ports with their exported and imported ports
    void graphResolveEdgePortPointersAndRemoveIfInvalid();

    [[nodiscard]] bool isPlotSink() const { return isPlotSinkTypeName(blockTypeName); }
    [[nodiscard]] bool isChart() const { return isChartTypeName(blockTypeName); }
    [[nodiscard]] bool isHidden() const;
    [[nodiscard]] bool isUiControl() const;
    [[nodiscard]] bool isViewOnlyUiControl() const;
    [[nodiscard]] bool usesTargetMap() const { return blockSettings.contains("target_map"); }
    /// a setting other than those every gr::Block has
    [[nodiscard]] bool           hasOwnSettings() const;
    [[nodiscard]] constexpr bool isScheduler() const { return std::holds_alternative<SchedulerBlockInfo>(blockCategoryInfo); }
    [[nodiscard]] constexpr bool isGraph() const { return std::holds_alternative<GraphBlockInfo>(blockCategoryInfo); } // unmanaged/unscheduled

    [[nodiscard]] std::string                           uiControlCompatibleTypeMap() const;
    [[nodiscard]] std::expected<TargetMap, std::string> uiControlTargetMap() const {
        if (!usesTargetMap()) {
            return std::unexpected("Attempt to get target map for a block which does not implement it");
        }
        return TargetMap::fromString(blockSettings.value_or<std::string>("target_map", std::string{}));
    }
    /// "enum" instead of "string" when the meta information lists enumValues
    [[nodiscard]] std::string              propertyTypeName(std::string_view property) const;
    [[nodiscard]] bool                     isConnectableProperty(std::string_view property, std::string_view compatibleTypeMap) const;
    [[nodiscard]] std::vector<std::string> connectableProperties(std::string_view compatibleTypeMap) const;
    [[nodiscard]] BlockPropertyHints       propertyHints(std::string_view property) const;

    void emplaceChild(const gr::property_map& blockData);
    void emplaceEdge(const gr::property_map& data);
    bool removeChild(const std::string& uniqueName);
    void applySettings(const gr::property_map& data);

    UiGraphBlock* findBlockByUniqueName(const std::string& uniqueName);

    auto         findBlockIteratorBy(std::initializer_list<SearchProperty>, std::string_view value);
    auto         findPortIteratorByName(auto& ports, const std::string& portName);
    UiGraphPort* resolveChildPort(const std::string& childNameOrUniqueName, gr::PortDirection direction, const gr::PortDefinition& portDefinition);

    void removeEdgesForBlock(UiGraphBlock& block);

    void updateBlockSettingsMetaInformation();

    void requestBlockUpdate();

    void getAllContexts();
    void refreshContexts(); // the stored versions, the active context and, when asked again, their settings

    void setActiveContext(const ContextTime& contextTime);
    void getActiveContext();

    void addContext(const std::string& context);
    void removeContext(const ContextTime& contextTime);
    void getStoredSettings(const std::string& context);
    void setStoredSetting(const std::string& context, std::string_view key, gr::pmt::Value&& value);
};

[[nodiscard]] inline gr::Message makeMessage(gr::message::Command cmd, std::string serviceName, std::string endpoint, gr::property_map data = {}, std::string clientRequestID = {}) { //
    return gr::message::make(cmd, {.endpoint = endpoint, .serviceName = serviceName, .clientRequestID = clientRequestID}, std::move(data));
}

[[nodiscard]] inline gr::Message subscriptionMessageForAllBlocksSettings() { return makeMessage(gr::message::Command::Subscribe, "", gr::block::property::kSetting, {}, "UI"); }

struct SchedulerGraphPair {
    std::string scheduler;
    std::string graph;
};

[[nodiscard]] inline gr::Message toScheduler(const SchedulerGraphPair& owner, std::string endpoint, gr::property_map data, std::string blockMarkedOnError = {}) {
    data.insert_or_assign(std::string_view(gr::message::key::kTargetGraph), owner.graph);
    return makeMessage(gr::message::Command::Set, owner.scheduler, std::move(endpoint), std::move(data), std::move(blockMarkedOnError));
}

/// `block` with every block upstream and every block downstream of it along `links`
[[nodiscard]] std::set<const UiGraphBlock*> signalPathOf(const UiGraphBlock& block, std::span<const std::pair<const UiGraphBlock*, const UiGraphBlock*>> links); // links: source and sink block

// whether the group enclosing `group` exports `group`'s port `portName` in turn; under a scheduler group its exports sit on the scheduler, above the graph
[[nodiscard]] bool isExportedFurther(const UiGraphBlock& group, std::string_view portName);

// how a group of this type runs, in the user's words ("own thread", "with parent")
[[nodiscard]] std::string runnerTypeOf(const UiGraphBlock& group); // gr::Graph for a group that runs with its parent
[[nodiscard]] std::string runnerName(std::string_view groupType);

// an exported port with its partners outside the group: "in · from source", "out · to fft and 2 more", "out · unconnected"
[[nodiscard]] std::string exportedPortLabel(std::string_view exportedName, gr::PortDirection direction, std::span<const std::string> partnerNames);

template<typename TBlock>
requires std::same_as<std::remove_const_t<TBlock>, UiGraphBlock>
[[nodiscard]] TBlock& graphOf(TBlock& group) { // which holds the group's blocks and links: a scheduler's one child, else the group itself
    return group.isScheduler() && !group.childBlocks.empty() ? *group.childBlocks.front() : group;
}

[[nodiscard]] const UiGraphBlock* regionHead(const UiGraphBlock& group); // what makes a group a region: the Loop or Case member of a compute-domain group, or a context Demux taking a plain group's input

enum class RegionKind { Loop, Case, PerContext };
[[nodiscard]] RegionKind               regionKindOf(const UiGraphBlock& head);
[[nodiscard]] std::string_view         regionNounOf(RegionKind kind);            // as the user reads it, and as a new region and its head are named
[[nodiscard]] std::vector<std::string> laneContextsOf(const UiGraphBlock& head); // a context Demux's `contexts`, one per lane in lane order; empty for another head
struct BlockPort {
    std::string block; // the block's name, as a flow-graph file refers to it
    std::string port;
    bool        operator==(const BlockPort&) const = default;
};
struct RegionPlan {
    struct Branch {
        std::vector<std::string> members;
        std::vector<BlockPort>   entries{};
        BlockPort                exit{};
    };
    RegionKind               kind;
    std::string              memberUniqueName; // finds the graph holding the members; empty: the top graph
    std::string              headType{};
    std::string              regionName;
    BlockPort                source;
    std::vector<BlockPort>   sinks{};        // what branch 0's exit linked outside, now linked from the region's result
    std::vector<Branch>      branches{};     // branch 0 is the one linked outside, so a case's constant selector keeps the output
    std::vector<std::string> liveContexts{}; // the contexts the members saw live, sorted, for lanes whose blocks store none
    bool                     folded = true;
};
/// the blocks become the body of a loop, each chain of them one branch of a case, or their chain one lane per context; the error says why they cannot, in the user's words
[[nodiscard]] std::expected<RegionPlan, std::string> regionPlanOf(std::span<const UiGraphBlock* const> members, RegionKind kind, const std::map<std::string, std::set<std::string>>& knownBlockTypes);
[[nodiscard]] std::expected<void, std::string>       withRegion(gr::property_map& flowGraph, const RegionPlan& plan);
/// an open loop running one pass-through block, or a case or per-context lanes with two, of float32 samples, at canvas (x, y), its input and results not yet linked
[[nodiscard]] std::expected<void, std::string> withNewRegion(gr::property_map& flowGraph, RegionKind kind, const std::string& memberUniqueName, float x, float y, const std::map<std::string, std::set<std::string>>& knownBlockTypes);
struct RegionRemoval {
    std::string                                  regionUniqueName;
    std::vector<std::string>                     droppedNames; // the head, and the constant selector Group as case added
    std::vector<std::pair<BlockPort, BlockPort>> links{};      // in place of the head's and of the region's ports
};
/// the head goes and the region's other blocks join its parent graph, the source feeding every branch and branch 0 taking the region's outside links, each lane its own
[[nodiscard]] std::expected<RegionRemoval, std::string> regionRemovalOf(const UiGraphBlock& region);
[[nodiscard]] std::expected<void, std::string>          withoutRegion(gr::property_map& flowGraph, const RegionRemoval& removal);

[[nodiscard]] UiGraphPort*                                       memberPortOf(const UiGraphPort& regionPort); // the member's port a group exports under this port's name, nullptr if none
[[nodiscard]] std::vector<std::pair<UiGraphPort*, UiGraphPort*>> regionLinksOf(const UiGraphBlock& region);   // its links and those of its ports, a member's port in place of the region's
[[nodiscard]] std::vector<std::vector<const UiGraphBlock*>>      branchesOf(const UiGraphBlock& region);      // per `out#k` of a Case or context Demux head: the members downstream of it, empty for a loop

inline constexpr std::string_view kUnstackedUiConstraintsKey = "unstacked"; // a region's ui_constraints flag: each branch in a row of its own
[[nodiscard]] inline bool         isUnstacked(const UiGraphBlock& region) { return gr::getProperty<bool>(region.blockSettings, "ui_constraints", kUnstackedUiConstraintsKey).value_or(false); }
inline constexpr std::string_view kShownTabUiConstraintsKey = "shown_tab"; // the ui_constraints flag of a stacked branch's first block: its tab is the one shown
/// a region's branches by stack: those with the same blocks and links among them, names and settings aside, in branch order; a case's branch of only a pass-through Copy, as "+ branch" adds it, stacks with none
[[nodiscard]] std::vector<std::vector<std::size_t>> branchStacksOf(const UiGraphBlock& region);
/// the blocks in the same place of the other branches stacked with its own, which a value edited on it reaches too; none while its region shows each branch in a row of its own
[[nodiscard]] std::vector<UiGraphBlock*> stackTwinsOf(const UiGraphBlock& member);
/// of a stack's branches, the one whose blocks are drawn: the one whose tab was chosen, else the one a constant selector chooses, else the first
[[nodiscard]] std::size_t shownBranchOf(const UiGraphBlock& region, std::span<const std::size_t> stack);

struct RegionEnd {
    std::string                block; // its name in the region's body when `inside`, else in the region's parent graph
    std::string                port;  // GR4's name, "out#1" for a member of a port collection
    std::size_t                topLevel = 0UZ;
    std::optional<std::size_t> subIndex{};
    bool                       inside                             = false;
    bool                       operator==(const RegionEnd&) const = default;
};
/// a change of a region's body made on its parent graph and body as one graph, then written back: links across the border become exported ports
struct RegionEdit {
    struct Move {
        std::string block;
        bool        inside; // where the block goes, without its links
        float       x;
        float       y;
    };
    struct Setting {
        std::string    member;
        std::string    key;
        gr::pmt::Value value;
    };
    std::string                                  regionUniqueName;
    std::vector<std::string>                     removedMembers{}; // with their links
    std::vector<Move>                            moved{};
    std::vector<gr::pmt::Value>                  addedMembers{}; // blocks as a flow-graph file holds them
    std::vector<RegionEnd>                       unlinkedSinks{};
    std::vector<std::pair<RegionEnd, RegionEnd>> links{};
    std::vector<Setting>                         settings{};
};
/// why a link the user draws between these ports cannot be, in the user's words; nullopt when it can, or when no region's member is at either end; the data types are linkCheck's
[[nodiscard]] std::optional<std::string>             regionLinkRefusal(const UiGraphPort& source, const UiGraphPort& sink);
[[nodiscard]] std::expected<RegionEdit, std::string> regionLinkOf(const UiGraphPort& source, const UiGraphPort& sink);
/// a member's removal or its move out of the region joins the blocks it linked when it had one linked input and one linked output
[[nodiscard]] std::expected<RegionEdit, std::string> regionMemberRemovalOf(const UiGraphBlock& member);
[[nodiscard]] std::expected<RegionEdit, std::string> regionMoveOutOf(const UiGraphBlock& member, float x, float y);
/// the block leaves its links outside, which join as above, and goes into the region's link from `splicedSource` to `splicedSink`
[[nodiscard]] std::expected<RegionEdit, std::string> regionMoveInOf(const UiGraphBlock& block, const UiGraphPort& splicedSource, const UiGraphPort& splicedSink, float x, float y);
[[nodiscard]] std::expected<RegionEdit, std::string> branchAddedOf(const UiGraphBlock& region, const std::map<std::string, std::set<std::string>>& knownBlockTypes, float x, float y);
[[nodiscard]] std::expected<RegionEdit, std::string> branchRemovalOf(const UiGraphBlock& region, std::size_t branch);
struct LaneCopy {
    std::string              regionUniqueName;
    std::vector<std::string> copiedMembers; // the copied lane's blocks, by name
    RegionEnd                copiedStart;   // the head's port feeding the copied lane
    std::string              copiedContext;
    std::string              context; // the new lane's
};
/// a lane for one more context, a copy of `copiedLane`: for the live context when no lane claims it, else the first unused letter
[[nodiscard]] std::expected<LaneCopy, std::string> laneAddedOf(const UiGraphBlock& region, std::size_t copiedLane);
[[nodiscard]] std::expected<void, std::string>     withLaneAdded(gr::property_map& flowGraph, const LaneCopy& copy);
struct LaneRename {
    std::string              regionUniqueName;
    std::size_t              lane;
    std::vector<std::string> members; // the lane's blocks, by name
    std::string              context; // the lane's new one
};
/// refused for no valid context, one another lane's context matches too, a name the region holds, or a result the enclosing group exports further
[[nodiscard]] std::expected<LaneRename, std::string> laneRenamedOf(const UiGraphBlock& region, std::size_t lane, const std::string& context);
/// the lane's entry in the head's contexts, its blocks' stored context and `·<context>` names, its result's export and the outside links to it
[[nodiscard]] std::expected<void, std::string> withLaneRenamed(gr::property_map& flowGraph, const LaneRename& rename);
[[nodiscard]] std::optional<std::size_t>       constantBranchOf(const UiGraphBlock& region); // the branch a constant selector inside the region always chooses, branch 0 for a negative or NaN constant; nullopt for any other selector
[[nodiscard]] std::expected<void, std::string> withRegionEdited(gr::property_map& flowGraph, const RegionEdit& edit);
/// the edit, repeated on the same blocks and head ports of each other branch stacked with the one it changes; as it was when it moves, adds or sets blocks, or reaches outside its branch
[[nodiscard]] RegionEdit mirroredInStack(const UiGraphBlock& region, RegionEdit edit);

/// the blocks, a group with its body, and the links among them as a flow-graph file's `blocks` and `connections`
[[nodiscard]] std::expected<gr::property_map, std::string> copyOf(gr::property_map flowGraph, std::span<const std::string> uniqueNames);
struct PastePlace {
    std::string memberUniqueName; // a block of the graph pasted into; empty: the top graph
    float       top = 0.f;        // canvas y of the highest pasted block, the others keeping their distance to it
};
/// appends `copied` to the graph `place` names under names unused there, a pasted group's blocks keeping theirs; refuses links to blocks it does not hold and unknown block types
[[nodiscard]] std::expected<void, std::string> withPasted(gr::property_map& flowGraph, const PastePlace& place, const gr::property_map& copied, const std::map<std::string, std::set<std::string>>& knownBlockTypes);

[[nodiscard]] std::vector<std::string> blocksWithStoredContexts(gr::property_map flowGraph); // by unique name
/// the blocks named by unique name take those values as their parameters, so a file saved while another context applied loads with the default context's;
/// no stored context carries a block's name or place, which stay as last set
void withDefaultContextValues(gr::property_map& flowGraph, const std::map<std::string, gr::property_map, std::less<>>& valuesByUniqueName);

[[nodiscard]] gr::Message exportPortMessage(const std::string& groupUniqueName, const std::string& innerBlock, gr::PortDirection direction, const std::string& portName, const std::string& exportedName); // an empty `exportedName` unexports
[[nodiscard]] gr::Message replaceBlockMessage(const SchedulerGraphPair& owner, const UiGraphBlock& block, std::string type, gr::property_map settings);

[[nodiscard]] inline std::optional<SchedulerGraphPair> ownersFor(const UiGraphBlock& block) {
    if (!block.parentBlock) {
        return {};
    }
    return SchedulerGraphPair{block.parentBlock->ownerSchedulerUniqueName(), block.parentBlock->blockUniqueName};
}

/// the kEmplaceEdge payload the UI sends: minimum buffer 4096, weight 1, name "edge"
[[nodiscard]] gr::property_map emplaceEdgeData(std::string sourceBlock, std::string sourcePort, std::string destinationBlock, std::string destinationPort);

struct DeclaredPort {
    std::string name; // "name#i" for member i of a port collection, as GR4 names it
    std::string type;
};
struct DeclaredPorts {
    std::vector<DeclaredPort> inputs;
    std::vector<DeclaredPort> outputs;
};
/// read from a block the registry makes for the purpose; nullopt when it cannot make one
[[nodiscard]] std::optional<DeclaredPorts> portsOf(const gr::BlockRegistry& registry, std::string_view type);
/// the registered gr::blocks::type::converter blocks with one input, of type `from`, and one output, of type `to`: Convert first, then by name
[[nodiscard]] std::vector<std::string> convertersOf(const gr::BlockRegistry& registry, const std::map<std::string, std::set<std::string>>& knownBlockTypes, std::string_view from, std::string_view to);
/// the converters a link from `source` to `sink` would go through, none when their data types match or one is unknown; else why it cannot be, in the user's words
[[nodiscard]] std::expected<std::vector<std::string>, std::string> linkCheck(const UiGraphPort& source, const UiGraphPort& sink, const std::function<std::vector<std::string>(std::string_view from, std::string_view to)>& convertersBetween);
[[nodiscard]] bool                                                 isOwnSetting(const UiGraphBlock& block, std::string_view key); // one the user gives: not its name, unique name or place
/// the block's own settings that a block of `type` also has, other than its defaults, for its replacement; nullopt when the registry cannot make one
[[nodiscard]] std::optional<gr::property_map> settingsKeptOf(const gr::BlockRegistry& registry, const UiGraphBlock& block, std::string_view type);
/// a member replaced by a block of `type`, with its name, place and `kept` settings, and its links to the ports of the same name `ports` holds
[[nodiscard]] std::expected<RegionEdit, std::string> regionMemberReplacementOf(const UiGraphBlock& member, const std::string& type, const gr::property_map& kept, const DeclaredPorts& ports);

using BlockPath = std::vector<std::string>;                     // the names of the groups holding a block, outermost first, then its own: GR4 keeps a name unique only within its graph
[[nodiscard]] BlockPath blockPathOf(const UiGraphBlock& block); // what a reload of the flow-graph file keeps, unlike the unique name

struct UiGraphModel {
    struct AvailableParametrizationsResult {
        std::string baseType;
        std::string parametrization;
        // no std::optional of references yet
        const std::set<std::string>* availableParametrizations;
    };

    struct FindBlockResult {
        UiGraphBlock* parentGraph = nullptr;
        UiGraphBlock* block       = nullptr;

        operator bool() const { return block != nullptr; }
    };

    enum class VisitorResult {
        Recurse,
        Continue, // to the sibling, skipping the children
        Break,
    };

    struct ParsedUiControlTargetMap {
        UiGraphBlock* control = nullptr;
        TargetMap     targets;
    };

    using ControlledPropertyMap = std::map<std::string, std::vector<UiGraphBlock*>, std::less<>>;

    struct BlockPointerPropertyNamePair {
        const UiGraphBlock* block = nullptr;
        std::string         property;
    };

    std::function<void(gr::Message)> sendMessage;

    UiGraphBlock rootBlock;

    UniqueNameRegistry nameRegistry;

    std::string localFlowgraphGrc;
    bool        requestedFullUpdate  = false;
    bool        rootSchedulerRunning = false; // as last notified; a stopped or paused block applies no staged setting

    // not a multimap, as filtered lists like sequence collections
    std::map<std::string, std::set<std::string>> knownBlockTypes;
    std::map<std::string, std::set<std::string>> knownSchedulerTypes;

    UiGraphBlock* selectedBlock = nullptr;

    // one change made of several requests, each sent once the previous one is confirmed; a refusal sends the inverses of the confirmed ones, newest first
    struct RequestSequence {
        enum class Phase { awaitingReply, awaitingApplied, rollingBack }; // awaitingApplied: a staged setting's reply came, its notification has not
        struct Step {
            gr::Message request;
            gr::Message inverse;
            bool        confirmedWhenApplied = false; // a staged setting: confirmed by the block's settings notification, not by the reply
        };
        std::string              markedOnRefusal; // unique name of the block a refusal marks
        std::deque<Step>         steps;
        std::vector<gr::Message> confirmedInverses{};
        Phase                    phase = Phase::awaitingReply;
        std::string              awaitedRequestID{};
        std::optional<double>    awaitedSinceSeconds{}; // the reply's or the applied setting's, from the first deadline check
    };
    std::optional<RequestSequence> requestSequence;
    std::uint64_t                  _lastRequestSequenceId = 0;

    // GR4 names a regrouped group's exports itself and exports only linked ports: the user's exports are restored one at a time once the new group shows
    struct ExportsToRestore {
        struct Export {
            std::string                  blockUniqueName;
            gr::PortDirection            direction;
            UiGraphBlock::PortNameMapper names;
        };
        struct OuterExport { // the enclosing group's export of a port of the group, removed with its outside links before the group is ungrouped
            std::string                        holderUniqueName;
            gr::PortDirection                  direction;
            UiGraphBlock::PortNameMapper       names; // `internalName`: the group's port
            std::vector<RequestSequence::Step> relinks;
            bool                               exportSent = false;
        };
        std::string                           groupUniqueName{}; // the group's until a regrouping reply names the new one; empty while there is none
        std::optional<UiGraphBlock::StoredXY> groupPlace{};      // the new group's settings may arrive after it
        std::vector<Export>                   exports{};
        std::vector<OuterExport>              outerExports{};
        std::vector<gr::Message>              resumeDisconnectOnDone{}; // sent once nothing is left to restore: an outer link is missing until then
    };
    std::optional<ExportsToRestore> exportsToRestore;

    // incremented by destroyed child blocks: a generation that tells the editor its NodeId pointers are invalid
    std::uint64_t blockDestructionCount      = 0;
    std::uint64_t settingsEditCount          = 0; // incremented by each setting, stored setting or context the user edits: a change the flow-graph undo cannot undo
    std::uint64_t knownBlockTypesUpdateCount = 0; // incremented by each registry answer, which may change knownBlockTypes

    std::uint64_t topologyGeneration = 0;

    std::set<std::uint64_t> issuedGraphPreviewIds;
    std::uint64_t           _lastGraphPreviewId = randomGraphPreviewIdStart(); // the ids of a loaded graph or of another session do not collide

    /// only for tests waiting for a scheduler reply
    std::unordered_map<std::size_t, std::function<void(const gr::Message&)>> _testResponseSubscriptions;
    std::size_t                                                              _lastResponseSubscriptionId = 0;

    std::map<std::string, std::chrono::steady_clock::time_point, std::less<>> _lastErrorTimes;
    std::vector<std::string>                                                  _unconnectedInputs; // GR4's warnings at start, until the block each names is known

    UiGraphModel() : rootBlock(this, nullptr) {}

    void send(gr::message::Command cmd, std::string serviceName, std::string endpoint, gr::property_map data = {}, std::string clientRequestID = {}) { sendMessage(makeMessage(cmd, std::move(serviceName), std::move(endpoint), std::move(data), std::move(clientRequestID))); }

    bool                      apply(const gr::Message& message);                                                                                                   // true if consumed
    bool                      sendRequestSequence(std::string markedOnRefusal, std::vector<RequestSequence::Step> steps);                                          // false: refused while another is applied
    bool                      renameExportedPort(const UiGraphBlock& group, const UiGraphPort& innerPort, const std::string& oldName, const std::string& newName); // an empty `oldName` exports the port; false: nothing sent
    bool                      changeRunner(const UiGraphBlock& group, std::string runnerType);                                                                     // false: refused, nothing sent
    void                      restoreExportsAfterRegroup();
    [[nodiscard]] std::string producingBlockOf(const UiGraphBlock* block, std::string outputPortName); // through the exports of nested groups
    // a block left without downstream for a moment, as while its link is made anew, finishes if `disconnect_on_done`: it is turned off around `steps`
    [[nodiscard]] std::vector<RequestSequence::Step> turningOffDisconnectOnDone(const std::set<std::string>& upstreamUniqueNames); // of those that have it on; the inverse turns it on again
    [[nodiscard]] std::vector<RequestSequence::Step> keepingUpstreamRunning(const std::set<std::string>& upstreamUniqueNames, std::vector<RequestSequence::Step> steps);
    void                                             sendNextRequestOfSequence();
    void                                             rollBackRequestSequence(std::string_view reason);
    void                                             expireAwaitedRequest(double nowSeconds);
    bool                                             isRepeatedError(const gr::Message& message, std::string_view text, std::chrono::steady_clock::time_point now);

    void                        onTopologyChanged();
    void                        markUnconnectedInputs();
    void                        rebuildNameRegistry();
    void                        requestFullUpdate(std::source_location location = std::source_location::current());
    void                        requestAvailableBlocksTypesUpdate();
    void                        saveUiConstraints(gr::property_map& graphData);
    [[nodiscard]] std::uint64_t issueGraphPreviewId();

    AvailableParametrizationsResult availableParametrizationsFor(const std::string& fullBlockType) const;

    /// breadth-first from rootBlock (included); `fn` returns a VisitorResult or nothing (= Recurse)
    template<typename Fn>
    void recursiveForEachBlock(Fn&& fn) {
        const auto visit = [&fn](const FindBlockResult& element) {
            if constexpr (std::is_void_v<std::invoke_result_t<Fn&, const FindBlockResult&>>) {
                fn(element);
                return VisitorResult::Recurse;
            } else {
                return fn(element);
            }
        };
        if (visit({.block = std::addressof(rootBlock)}) != VisitorResult::Recurse) {
            return;
        }
        std::deque<UiGraphBlock*> toProcess{std::addressof(rootBlock)};
        while (!toProcess.empty()) {
            UiGraphBlock* currentGraph = toProcess.front();
            toProcess.pop_front();
            for (const auto& block : currentGraph->childBlocks) {
                switch (visit({.parentGraph = currentGraph, .block = block.get()})) {
                case VisitorResult::Break: return;
                case VisitorResult::Continue: continue;
                case VisitorResult::Recurse: break;
                }
                if (!block->childBlocks.empty()) {
                    toProcess.push_back(block.get());
                }
            }
        }
    }
    FindBlockResult recursiveFindBlockByUniqueName(std::string_view uniqueName);
    FindBlockResult recursiveFindBlockByName(std::string_view name);
    FindBlockResult findBlockByPath(const BlockPath& path);

    [[nodiscard]] UiGraphBlock* rootGraphBlock();

    [[nodiscard]] std::vector<ParsedUiControlTargetMap> parseAllUiControlTargetMaps();

    /// the target block's properties, each with the UI control blocks connected to it
    [[nodiscard]] static ControlledPropertyMap uiControlledProperties(const UiGraphBlock& targetBlock, std::span<const ParsedUiControlTargetMap> parsedUiControlTargetMaps);
    [[nodiscard]] ControlledPropertyMap        uiControlledProperties(const UiGraphBlock& targetBlock) { return uiControlledProperties(targetBlock, parseAllUiControlTargetMaps()); }

    /// every property of every block whose type the control's "compatible_type_map" setting lists
    [[nodiscard]] std::vector<std::string> globConnectableProperties(const UiGraphBlock& control);

    /// every block property the target map refers to, except those of `control`
    [[nodiscard]] std::vector<BlockPointerPropertyNamePair> resolveControlledProperties(const UiGraphBlock& control, const TargetMap& targets);

    /// parses the control's TargetMap and searches the graph for matching properties; an error when the TargetMap does not parse
    [[nodiscard]] auto resolveControlledProperties(const UiGraphBlock& control) {
        return control.uiControlTargetMap().transform([this, &control](const TargetMap& targets) { return resolveControlledProperties(control, targets); });
    }

    /// fills first_controlled_property of `config` and combines the hints and type information of all controlled properties into the acceptable min/max range and choices
    void aggregateAndApplyControlledProperties(DrawableBlockConfig& config, const UiGraphBlock& control);

    /// whether the control, with the controlled properties from resolveControlledProperties(), can control the given property
    [[nodiscard]] static bool isCompatibleWithControlledProperties(const UiGraphBlock& control, std::span<const BlockPointerPropertyNamePair> controlled, const BlockPointerPropertyNamePair& property);

    /// whether any property of `candidate` passes isCompatibleWithControlledProperties
    [[nodiscard]] static bool doesBlockHaveACompatibleProperty(const UiGraphBlock& control, std::span<const BlockPointerPropertyNamePair> controlled, const UiGraphBlock& candidate);

    void removeUiControlConnection(const std::string& controlUniqueName, std::string_view blockSelector, const std::string& property);

    std::vector<UiGraphBlock*> recursiveGatherPlotSinks();

    std::unique_ptr<UiGraphBlock> makeGraphBlock(UiGraphBlock* parent, const gr::property_map& blockData, const std::string& ownerSchedulerUniqueName, const std::string& ownerGraphUniqueName);

    std::size_t subscribeToResponses(std::function<void(const gr::Message& incoming)> listener);

    // used by tests
    [[nodiscard]] static DrawableBlockConfig::ControlledProperty firstControlledPropertyConfig(std::span<const BlockPointerPropertyNamePair> controlled);
};

} // namespace gr::od
#endif // include guard
