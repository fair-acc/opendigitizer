#include "FlowgraphPage.hpp"
#include "FlowgraphLayout.hpp"
#include "LinkRouting.hpp"
#include "common/ProcessorGlyphs.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <numbers>

#include <crude_json.h>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <string_view>
#include <utility>

#include <gnuradio-4.0/ContextSelector.hpp>
#include <gnuradio-4.0/PmtTypeHelpers.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/YamlPmt.hpp>

#include "GraphModel.hpp"
#include "MapUtils.hpp"
#include "PaneBlocks.hpp"
#include "charts/SinkRegistry.hpp"
#include "common/Clipboard.hpp"
#include "common/ImguiNodeEditorWrap.hpp"
#include "common/Imw.hpp"

#include <imgui.h>
#include <imgui_node_editor.h>
#include <imgui_node_editor_internal.h>
#include <misc/cpp/imgui_stdlib.h>

#include "common/LookAndFeel.hpp"

#include "common/FramePacer.hpp"
#include "common/TouchHandler.hpp"
#include "components/ChoiceMenu.hpp"
#include "components/ComputeDomainTag.hpp"
#include "components/DataTypeStyle.hpp"
#include "components/LegibleText.hpp"
#include "components/OverlayButton.hpp"
#include "components/Splitter.hpp"
#include "components/StyledWidgets.hpp"
#include "components/ThemeLayout.hpp"
#include "components/YesNoPopup.hpp"

#include <gnuradio-4.0/meta/utils.hpp>

#include <cmath>

using namespace gr::od;

using namespace std::string_literals;

namespace {
// a UI control fed by a connection, such as a display, is laid out with the flow instead of in the UI-control region
[[nodiscard]] bool isFedUiControl(const UiGraphBlock& block, const UiGraphBlock& root) {
    return block.isUiControl() && std::ranges::any_of(root.childEdges, [&block](const UiGraphEdge& edge) { return edge.edgeDestinationPort != nullptr && edge.edgeDestinationPort->ownerBlock == std::addressof(block); });
}

[[nodiscard]] bool isRegion(const UiGraphBlock& block) { return regionHead(block) != nullptr; }

[[nodiscard]] bool isRegionMember(const UiGraphBlock& block) { return block.parentBlock != nullptr && isRegion(*block.parentBlock); }

[[nodiscard]] bool isGroup(const UiGraphBlock& block) { return block.isGraph() || block.isScheduler(); }

void sendEmplaceBlockMessage(UiGraphModel& graphModel, const SchedulerGraphPair& owner, std::string type) { //
    graphModel.sendMessage(toScheduler(owner, gr::scheduler::property::kEmplaceBlock, {{gr::message::key::kType, type}, {gr::message::key::kProperties, gr::property_map{{"name", graphModel.nameRegistry.ensureNameIsUnique(type)}}}}));
}

[[nodiscard]] bool                     isTouch() { return ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen; }
[[nodiscard]] FlowgraphEditor::LinkEnd linkEndOf(const UiGraphPort& port) { return {.block = port.ownerBlock->blockUniqueName, .port = port.portName}; }

/// what the block linked, joined once it leaves: with one linked input and one linked output port of the same type, that input's source feeds each former sink but itself
[[nodiscard]] std::vector<std::pair<const UiGraphPort*, const UiGraphPort*>> neighbourJoinsOf(const UiGraphBlock& block) {
    const auto  isLink   = [](const UiGraphEdge& edge) { return edge.edgeSourcePort != nullptr && edge.edgeDestinationPort != nullptr; };
    const auto& edges    = block.parentBlock->childEdges;
    const auto  incoming = edges | std::views::filter(isLink) | std::views::filter([&block](const UiGraphEdge& edge) { return edge.edgeDestinationPort->ownerBlock == &block; }) | std::ranges::to<std::vector<std::reference_wrapper<const UiGraphEdge>>>();
    const auto  outgoing = edges | std::views::filter(isLink) | std::views::filter([&block](const UiGraphEdge& edge) { return edge.edgeSourcePort->ownerBlock == &block; }) | std::ranges::to<std::vector<std::reference_wrapper<const UiGraphEdge>>>();
    if (incoming.size() != 1UZ || outgoing.empty()) {
        return {};
    }
    const UiGraphPort* source = incoming.front().get().edgeSourcePort;
    const UiGraphPort* output = outgoing.front().get().edgeSourcePort;
    if (source->ownerBlock == &block || source->portType != output->portType || std::ranges::any_of(outgoing, [output](const UiGraphEdge& edge) { return edge.edgeSourcePort != output; })) {
        return {};
    }
    const auto intoOtherBlock = [source](const UiGraphEdge& edge) { return edge.edgeDestinationPort->ownerBlock != source->ownerBlock; };
    return outgoing | std::views::filter(intoOtherBlock) | std::views::transform([source](const UiGraphEdge& edge) { return std::pair<const UiGraphPort*, const UiGraphPort*>{source, edge.edgeDestinationPort}; }) | std::ranges::to<std::vector>();
}

template<typename T>
[[nodiscard]] bool choiceMenuActionUnlessRefused(const char* label, const ChoiceMenuItemLook& look, const std::expected<T, std::string>& possible) {
    const bool touch  = LookAndFeel::instance().touchscreenIsPrimaryPointer(); // a tap never hovers: a refused item stays tappable there and answers with its reason
    const bool chosen = [&] {
        imw::Disabled      refused(!possible && !touch);
        imw::StyleFloatVar dimmed(ImGuiStyleVar_Alpha, !possible && touch ? ImGui::GetStyle().Alpha * ImGui::GetStyle().DisabledAlpha : ImGui::GetStyle().Alpha);
        return choiceMenuAction(label, look);
    }();
    if (!possible && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        setTooltip("%s", possible.error().c_str());
    }
    if (chosen && !possible) {
        components::Notification::warning(possible.error());
    }
    return chosen && possible.has_value();
}

[[nodiscard]] bool isReturnIntoRegionHead(const UiGraphPort& sink) {
    const UiGraphBlock* owner = sink.ownerBlock;
    return owner != nullptr && owner->parentBlock != nullptr && regionHead(*owner->parentBlock) == owner && sink.portName.starts_with("next");
}

constexpr std::string_view kFoldedUiConstraintsKey        = "folded";
constexpr std::string_view kLinksExpandedUiConstraintsKey = "links_expanded"; // a block's /N bus drawn as separate links
constexpr double           kLiveStatePollSeconds          = .5;               // at most 2 Hz, so a shown region's live state costs little, notably over the network
constexpr double           kLiveStateStaleSeconds         = 2.;

[[nodiscard]] bool isOpenGroup(const UiGraphBlock& block) { return isGroup(block) && !graphOf(block).childBlocks.empty() && !gr::getProperty<bool>(block.blockSettings, "ui_constraints", kFoldedUiConstraintsKey).value_or(!isRegion(block)); }

[[nodiscard]] bool isOpenRegion(const UiGraphBlock& block) { return isRegion(block) && isOpenGroup(block); }

/// drawn as a frame around its members on the canvas of `root`; a group further inside is drawn as one block
[[nodiscard]] bool isFrameOn(const UiGraphBlock& root, const UiGraphBlock& block) { return block.parentBlock == &root && isOpenGroup(block); }

/// what a block is drawn as on the canvas of `root`: itself, or the open group around it
template<typename TBlock>
requires std::same_as<std::remove_const_t<TBlock>, UiGraphBlock>
[[nodiscard]] TBlock* canvasNodeOf(TBlock* block, const UiGraphBlock& root) {
    for (UiGraphBlock* outer = block->parentBlock; outer != nullptr && outer != &root; outer = outer->parentBlock) {
        if (isFrameOn(root, *outer)) {
            return outer;
        }
    }
    return block;
}

/// why the blocks and links of an open group cannot be changed on the canvas showing it; nullopt: they can
[[nodiscard]] std::optional<std::string> structureRefusalOf(const UiGraphBlock& block, const UiGraphBlock& root) {
    const UiGraphBlock* group = canvasNodeOf(&block, root);
    if (group == &block || isRegion(*group) || runnerTypeOf(*group) == "gr::Graph") {
        return std::nullopt;
    }
    return std::format("'{}' runs on its own: enter the group to change its blocks and links.", group->blockName);
}

std::string getDefaultExportedName(const UiGraphPort* port) { return std::format("{}.{}", port->ownerBlock ? port->ownerBlock->blockName : "UNKNOWN", port->portName); }

/// the port a link from outside the open group around `port` ends at: the group's that exports it, else `port`
[[nodiscard]] const UiGraphPort& portSeenFromOutside(const UiGraphPort& port, const UiGraphBlock& root) {
    const UiGraphBlock* group    = canvasNodeOf(port.ownerBlock, root);
    const auto          exported = group == port.ownerBlock || isRegion(*group) ? std::nullopt : port.getExportedName(group);
    const auto&         ports    = port.portDirection == gr::PortDirection::INPUT ? group->_inputPorts : group->_outputPorts;
    const auto          found    = exported ? std::ranges::find(ports, *exported, &UiGraphPort::portName) : ports.end();
    return found == ports.end() ? port : *found;
}

/// the ends of links between those ports, in the graph holding them all, else in the root's, with the group's port for an open group's member
/// a lone port links to a block being added: outside the group if it is exported
[[nodiscard]] std::expected<std::vector<FlowgraphEditor::LinkEnd>, std::string> linkEndsOf(std::span<const UiGraphPort* const> ports, const UiGraphBlock& root) {
    const UiGraphBlock* graph          = ports.front()->ownerBlock->parentBlock;
    const auto          isExported     = [&root](const UiGraphPort* port) { return &portSeenFromOutside(*port, root) != port; };
    const bool          isInOneGroup   = graph != &root && !isRegion(*graph) && std::ranges::all_of(ports, [graph](const UiGraphPort* port) { return port->ownerBlock->parentBlock == graph; });
    const bool          linksToOutside = ports.size() == 1UZ && isExported(ports.front());
    const bool          isInner        = isInOneGroup && !linksToOutside;
    if (const auto refusal = isInner ? structureRefusalOf(*ports.front()->ownerBlock, root) : std::nullopt) {
        return std::unexpected(*refusal);
    }
    std::vector<FlowgraphEditor::LinkEnd> ends;
    for (const UiGraphPort* port : ports) {
        const UiGraphBlock* group    = canvasNodeOf(port->ownerBlock, root);
        const bool          isMember = group != port->ownerBlock && !isRegion(*group);
        if (isInner && isExported(port) && port->portDirection == gr::PortDirection::INPUT) {
            return std::unexpected(std::format("'{}' {} is a port of the group: unexport it first.", port->ownerBlock->blockName, port->portName));
        }
        if (!isMember || isInner) {
            ends.push_back(linkEndOf(*port));
        } else if (isExported(port)) {
            ends.push_back(linkEndOf(portSeenFromOutside(*port, root)));
        } else if (const auto refusal = structureRefusalOf(*port->ownerBlock, root)) {
            return std::unexpected(*refusal);
        } else if (std::ranges::any_of(ports, [](const UiGraphPort* other) { return isRegionMember(*other->ownerBlock); })) {
            return std::unexpected(std::format("'{}' {} is no port of '{}' yet: link it to a block outside the region, or export it in the group, first.", port->ownerBlock->blockName, port->portName, group->blockName));
        } else {
            ends.push_back({.block = group->blockUniqueName, .port = getDefaultExportedName(port), .exportedMember = port->ownerBlock->blockUniqueName, .exportedPort = port->portName});
        }
    }
    return ends;
}

struct GroupFrameInsets {
    float margin; // between the members and the frame's inner edge
    float side;   // from the members to the frame node's left, right and bottom edge
    float top;    // from the members to the frame node's top edge, above its title
};

[[nodiscard]] GroupFrameInsets groupFrameInsets() {
    const float  fontSize    = LookAndFeel::instance().fontSmall()->LegacySize;
    const float  margin      = LookAndFeel::instance().flowgraph.pinWidth + fontSize;
    const ImVec4 nodePadding = ax::NodeEditor::GetStyle().NodePadding;
    return {.margin = margin, .side = margin + nodePadding.x, .top = margin + nodePadding.y + fontSize + ImGui::GetStyle().ItemSpacing.y};
}

constexpr std::string_view kEditStillApplied     = "The previous edit of the flow graph is still being applied: try again in a moment.";
constexpr std::string_view kExpandBusFirst       = "The input is fed by a bus: expand the bus first (click its mark).";
constexpr std::string_view kRegionBodyIsReadOnly = "A region's blocks are not grouped, and keep their type: remove the region, keeping its blocks, to do so.";

struct RegionChoice {
    RegionKind  kind;
    const char* label;
    const char* groupLabel;
    const char* icon;
};
constexpr std::array kRegionChoices{
    RegionChoice{RegionKind::Loop, "Loop", "Group as loop", "\u{f01e}"},
    RegionChoice{RegionKind::Case, "Case", "Group as case", "\u{f126}"},
    RegionChoice{RegionKind::PerContext, "Lanes per context", "Group as lanes per context", "\u{f0c9}"},
};

constexpr auto asFileToApply = [] { return FlowgraphEditor::FlowgraphChange::ApplyFile; };

[[nodiscard]] std::set<const UiGraphBlock*> stackedAwayMembers(const UiGraphBlock& region) { // the blocks of a stack's branches whose tab is not shown
    std::set<const UiGraphBlock*> away;
    if (isUnstacked(region)) {
        return away;
    }
    const auto branches = branchesOf(region);
    for (const auto& stack : branchStacksOf(region)) {
        const std::size_t shown = shownBranchOf(region, stack);
        for (const std::size_t branch : stack | std::views::filter([shown](std::size_t other) { return other != shown; })) {
            away.insert_range(branches[branch]);
        }
    }
    return away;
}

[[nodiscard]] ImVec2 midwayAlongLongestRun(std::span<const ImVec2> points, bool isHorizontal) { // of that axis, else between the ends
    const auto runs = std::views::iota(1UZ, points.size()) | std::views::filter([&](std::size_t i) { return isHorizontal ? std::abs(points[i].y - points[i - 1UZ].y) < .5f : std::abs(points[i].x - points[i - 1UZ].x) < .5f; }) | std::ranges::to<std::vector>();
    if (runs.empty()) {
        return .5f * (points.front() + points.back());
    }
    const std::size_t longest = std::ranges::max(runs, {}, [&](std::size_t i) { return std::abs(points[i].x - points[i - 1UZ].x) + std::abs(points[i].y - points[i - 1UZ].y); });
    return .5f * (points[longest] + points[longest - 1UZ]);
}

[[nodiscard]] bool isBranchPort(const UiGraphPort& port) { return port.subIndex.has_value() && (port.portName.starts_with("out#") || port.portName.starts_with("next#")); } // of a Case head: into or back from branch `subIndex`

[[nodiscard]] std::size_t stackedBranchCount(const UiGraphPort& headPort) { // the branches a link from a Case head's `out#k`, or back into its `next#k`, stands for: more than one for a stack's shown tab
    const UiGraphBlock* region = headPort.ownerBlock->parentBlock;
    if (region == nullptr || regionHead(*region) != headPort.ownerBlock || !isBranchPort(headPort) || isUnstacked(*region)) {
        return 1UZ;
    }
    const auto stacks = branchStacksOf(*region);
    const auto stack  = std::ranges::find_if(stacks, [&](const std::vector<std::size_t>& branches) { return shownBranchOf(*region, branches) == *headPort.subIndex; });
    return stack == stacks.end() ? 1UZ : stack->size();
}

[[nodiscard]] std::vector<std::vector<std::size_t>> branchRowsOf(const UiGraphBlock& region) { // each drawn row's branches, in branch order: a stack's as tabs
    return isUnstacked(region) ? std::views::iota(0UZ, branchesOf(region).size()) | std::views::transform([](std::size_t branch) { return std::vector{branch}; }) | std::ranges::to<std::vector>() : branchStacksOf(region);
}

[[nodiscard]] std::optional<std::size_t> shownFirstRowBranchOf(const UiGraphBlock& region) { // the one "+ lane" copies and "Move into" starts; nullopt without branches
    const auto rows = branchRowsOf(region);
    return rows.empty() ? std::nullopt : std::optional(shownBranchOf(region, rows.front()));
}

[[nodiscard]] float returnChannelWidth(const UiGraphBlock& region) { // right of and below a region's lanes and blocks: a stub, one run back into the head per drawn row, a stub to the region's border
    const auto&       flowgraph = LookAndFeel::instance().flowgraph;
    const std::size_t nReturns  = std::max(1UZ, branchRowsOf(region).size());
    return 2.f * flowgraph.angledLinkStub + 3.f * flowgraph.linkThickness * static_cast<float>(nReturns - 1UZ);
}

[[nodiscard]] std::string branchTitleOf(const UiGraphBlock& region, std::size_t branch) { // as menus and tooltips name it
    const UiGraphBlock* head     = regionHead(region);
    const auto          contexts = head == nullptr ? std::vector<std::string>{} : laneContextsOf(*head);
    if (head == nullptr || regionKindOf(*head) != RegionKind::PerContext) {
        return std::format("branch {}", branch);
    }
    return branch < contexts.size() ? std::format("lane {}", contexts[branch]) : std::format("spare lane {}", branch - contexts.size());
}

[[nodiscard]] ImVec4 laneHueOf(std::size_t branch) {
    const auto& hues = LookAndFeel::instance().palette().flowgraph.caseLanes;
    return hues.empty() ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : hues[branch % hues.size()];
}

struct LaneTab {
    std::string label; // a lane's context, a case's branch number
    std::size_t branch;
    std::size_t settingsGroup;  // the row's lowest branch with the same settings, whose colour the tab takes
    bool        hasOwnSettings; // a setting of a block differs from the same block of the row's lowest branch, its name and place aside
};

[[nodiscard]] std::vector<LaneTab> laneTabsOf(const UiGraphBlock& region, std::span<const std::size_t> row) {
    const auto branches = branchesOf(region);
    const auto differs  = [](const UiGraphBlock* one, const UiGraphBlock* other) {
        return std::ranges::any_of(other->blockSettings, [&](const auto& entry) {
            const auto ours = one->blockSettings.find(entry.first);
            return isOwnSetting(*other, entry.first) && (ours == one->blockSettings.end() || (*ours).second != entry.second);
        });
    };
    const auto          sameSettings = [&](std::size_t one, std::size_t other) { return std::ranges::none_of(std::views::zip(branches[one], branches[other]), [&differs](const auto& pair) { return differs(std::get<0>(pair), std::get<1>(pair)); }); };
    const UiGraphBlock& head         = *regionHead(region);
    const auto          contexts     = laneContextsOf(head);
    const auto          labelOf      = [&](std::size_t branch) {
        if (regionKindOf(head) == RegionKind::PerContext) {
            return branch < contexts.size() ? contexts[branch] : std::format("spare {}", branch - contexts.size());
        }
        return row.size() == 1UZ ? std::format("branch {}", branch) : std::to_string(branch); // a lone tab has no neighbours implying a branch
    };
    return row | std::views::transform([&](std::size_t branch) { return LaneTab{.label = labelOf(branch), .branch = branch, .settingsGroup = *std::ranges::find_if(row, [&](std::size_t other) { return sameSettings(other, branch); }), .hasOwnSettings = !sameSettings(row.front(), branch)}; }) | std::ranges::to<std::vector>();
}

constexpr float kTabHeightInFontSizes          = 1.4f;
constexpr float kSuggestedLinkReachInFontSizes = 6.f; // how near a dragged block's input comes to a free output for a link to be suggested

[[nodiscard]] float tabWidthOf(const LaneTab& tab, ImFont* font, float margin) { // its label, then a dot when it has settings of its own
    const float labelWidth = font->CalcTextSizeA(font->LegacySize, FLT_MAX, 0.f, tab.label.c_str()).x;
    return labelWidth + (tab.hasOwnSettings ? .5f * font->LegacySize : 0.f) + .5f * margin;
}
[[nodiscard]] float tabStripWidthOf(const UiGraphBlock& region, std::span<const std::size_t> row, float margin) { // its tabs, then the cross removing the shown branch
    ImFont*    font = LookAndFeel::instance().fontSmall();
    const auto tabs = laneTabsOf(region, row);
    return std::ranges::fold_left(tabs | std::views::transform([&](const LaneTab& tab) { return tabWidthOf(tab, font, margin) + .15f * margin; }), 0.f, std::plus{}) + font->LegacySize + .25f * margin;
}

[[nodiscard]] std::string passCountText(gr::Size_t passes) { return passes == 1U ? std::string("1 pass") : std::format("{} passes", passes); }

constexpr flowgraph_layout::Position kUnplaced{std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()};

[[nodiscard]] flowgraph_layout::Position storedPositionOf(const UiGraphBlock& block) { return block.storedXY ? flowgraph_layout::Position{block.storedXY->x, block.storedXY->y} : kUnplaced; }

[[nodiscard]] bool isPeekable(const UiGraphBlock& root, const UiGraphBlock& block) { return isGroup(block) && !isFrameOn(root, block); }

[[nodiscard]] std::vector<UiGraphBlock*> nodeBlocks(const UiGraphBlock& root, bool withFedUiControls, bool withHiddenTabs = false) {
    std::vector<UiGraphBlock*> nodes;
    for (const auto& child : root.childBlocks) {
        if (isOpenGroup(*child)) {
            const auto away = withHiddenTabs ? std::set<const UiGraphBlock*>{} : stackedAwayMembers(*child);
            nodes.append_range(graphOf(*child).childBlocks | std::views::filter([&away](const auto& member) { return !member->isHidden() && !away.contains(member.get()); }) | std::views::transform([](const auto& member) { return member.get(); }));
        } else if (!child->isChart() && !child->isHidden() && (!child->isUiControl() || (withFedUiControls && isFedUiControl(*child, root)))) {
            nodes.push_back(child.get());
        }
    }
    return nodes;
}

[[nodiscard]] std::size_t layoutStructureOf(std::span<UiGraphBlock* const> blocks, const UiGraphBlock& root) {
    // a sum of item hashes: the same blocks and connections in another order give the same structure
    const auto hashOf = [](std::initializer_list<std::string_view> texts) {
        std::size_t hash = 0UZ;
        for (const auto text : texts) {
            hash ^= std::hash<std::string_view>{}(text) + 0x9e3779b9UZ + (hash << 6UZ) + (hash >> 2UZ);
        }
        return hash;
    };
    const std::set<std::string_view> shownNames = blocks | std::views::transform([&root](UiGraphBlock* block) { return std::string_view(canvasNodeOf(block, root)->blockUniqueName); }) | std::ranges::to<std::set>();
    std::size_t                      structure  = 0UZ;
    for (const std::string_view name : shownNames) {
        structure += hashOf({name});
    }
    const auto portName = [](const UiGraphPort& port) { return isRegion(*port.ownerBlock) ? std::string_view{} : std::string_view(port.portName); };
    for (const UiGraphEdge& edge : root.childEdges | std::views::filter([](const UiGraphEdge& candidate) { return candidate.edgeSourcePort != nullptr && candidate.edgeDestinationPort != nullptr; })) { // the root's own: opening or folding a group changes nothing
        const std::string_view from = edge.edgeSourcePort->ownerBlock->blockUniqueName;
        const std::string_view to   = edge.edgeDestinationPort->ownerBlock->blockUniqueName;
        if (from != to && shownNames.contains(from) && shownNames.contains(to)) {
            structure += hashOf({from, portName(*edge.edgeSourcePort), to, portName(*edge.edgeDestinationPort)});
        }
    }
    return structure;
}

// UI control blocks only exist in the root graph
[[nodiscard]] std::vector<UiGraphBlock*> uiControlBlocks(UiGraphModel& graphModel) {
    const UiGraphBlock& root = *graphModel.rootGraphBlock();
    return root.childBlocks | std::views::filter([&root](const auto& child) { return child->isUiControl() && !isFedUiControl(*child, root); }) | std::views::transform([](const auto& child) { return child.get(); }) | std::ranges::to<std::vector>();
}

bool isPortConnected(const UiGraphPort& port, const std::vector<UiGraphEdge>& edges) {
    return std::ranges::any_of(edges, [&port](const auto& edge) { //
        return edge.edgeSourcePort == &port || edge.edgeDestinationPort == &port;
    });
}

std::string withoutNamespaceQualifiers(std::string_view rawName) {
    std::string result;
    result.reserve(rawName.size());

    const auto isIdentifierCharacter = [](const char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };

    for (size_t i = 0; i < rawName.size(); ++i) {
        if (i + 1 < rawName.size() && rawName[i] == ':' && rawName[i + 1] == ':') {
            while (!result.empty() && isIdentifierCharacter(result.back())) {
                result.pop_back();
            }
            ++i;
        } else {
            result += rawName[i];
        }
    }
    return result;
}
} // namespace

namespace gr::od {

namespace {

constexpr const char* kFilterIcon                  = "\u{f0b0}";
constexpr const char* kRemoveFilterIcon            = "\u{f12d}";
constexpr const char* kUnknownTypeQuestionMarkIcon = "\u{f059}";

[[nodiscard]] const OwnOutline* ownOutlineOf(const UiGraphBlock& block) {
    if (block.iconOutlineSvg.empty() || isGroup(block)) {
        return nullptr;
    }
    static std::map<std::string, std::optional<OwnOutline>, std::less<>> parsedOutlines;
    auto                                                                 parsed = parsedOutlines.find(block.iconOutlineSvg);
    if (parsed == parsedOutlines.end()) {
        parsed = parsedOutlines.emplace(block.iconOutlineSvg, parseOwnOutline(block.iconOutlineSvg)).first;
    }
    return parsed->second ? std::addressof(*parsed->second) : nullptr;
}

[[nodiscard]] bool hasShapedOutline(const UiGraphBlock& block) { return !block.isGraph() && !block.isScheduler() && (block.iconShape != gr::BlockShape::rectangle || ownOutlineOf(block) != nullptr); }

[[nodiscard]] bool isGlyphOnly(const UiGraphBlock& block) {
    if (isGroup(block)) {
        return false;
    }
    return !showsName(block.iconShape, ownOutlineOf(block) != nullptr) || (!block.iconGlyphSvg.empty() && !block.hasOwnSettings());
}

/// of a rectangle with no settings and one port per side, from the node padding of rectangles
[[nodiscard]] float smallestRectangleHeight(const ImVec4& rectanglePadding) {
    const auto& flowgraph   = LookAndFeel::instance().flowgraph;
    const float headerRow   = std::max(flowgraph.glyphSideEms * ImGui::GetFontSize(), flowgraph.minimumBlockSize.y);
    const float portSpacing = 2.f * (flowgraph.pinHeight + flowgraph.minimumPinGap);
    return std::max(rectanglePadding.y + headerRow + rectanglePadding.w, portSpacing);
}

[[nodiscard]] ImVec2 glyphOnlyNodeSize(const UiGraphBlock& block, std::size_t nInputs, std::size_t nOutputs, float maxHeight) {
    const auto& flowgraph = LookAndFeel::instance().flowgraph;
    const float glyphSide = flowgraph.glyphSideEms * ImGui::GetFontSize();
    if (const OwnOutline* own = ownOutlineOf(block)) {
        return ownOutlineSize(*own, glyphSide, maxHeight);
    }
    return glyphOnlyOutlineSize(block.iconShape, nInputs, nOutputs, glyphSide, maxHeight, flowgraph.pinHeight + flowgraph.minimumPinGap);
}

/// a delay drawn top to bottom in a filter ladder is a rectangle, its adders are round
[[nodiscard]] flowgraph_layout::Frame frameOfBlock(const UiGraphBlock& block) {
    if (!hasShapedOutline(block)) {
        return flowgraph_layout::Frame::rectangle;
    }
    if (ownOutlineOf(block) != nullptr) {
        return flowgraph_layout::Frame::outline;
    }
    if (block.iconShape == gr::BlockShape::circle) {
        return flowgraph_layout::Frame::round;
    }
    if (block.iconShape == gr::BlockShape::rectangle) {
        return flowgraph_layout::Frame::rectangle;
    }
    return showsName(block.iconShape, false) ? flowgraph_layout::Frame::named : flowgraph_layout::Frame::outline;
}

/// the node size drawn in `orientation` from the one drawn left to right, and back: an outline turned whole swaps its box
[[nodiscard]] ImVec2 turnedNodeSize(const UiGraphBlock& block, ImVec2 size, flowgraph_layout::Orientation orientation) {
    const auto turned = flowgraph_layout::isTurned(orientation) ? flowgraph_layout::turnedSize({size.x, size.y}, frameOfBlock(block)) : flowgraph_layout::Size{size.x, size.y};
    return {turned.width, turned.height};
}

/// nullopt: a rectangle drawn left to right, whose ports keep the pitch of the pin area
[[nodiscard]] std::optional<PortAnchors> portAnchorsOfBlock(const UiGraphBlock& block, ImVec2 nodeSize, std::size_t nInputs, std::size_t nOutputs, flowgraph_layout::Orientation orientation = flowgraph_layout::Orientation::leftToRight) {
    using enum flowgraph_layout::Orientation;
    const OwnOutline* own = ownOutlineOf(block);
    if (flowgraph_layout::isTurned(orientation)) {
        const ImVec2 declaredSize = turnedNodeSize(block, nodeSize, orientation);
        const auto   pinPitch     = [&](std::size_t n, float x, float directionX) { return std::views::iota(0UZ, n) | std::views::transform([=](std::size_t i) { return PortAnchor{ImVec2{x, pinLocalPositionY(i, n, declaredSize.y, 0.f)}, ImVec2{directionX, 0.f}}; }) | std::ranges::to<std::vector>(); };
        PortAnchors  declared     = !hasShapedOutline(block) ? PortAnchors{.inputs = pinPitch(nInputs, 0.f, -1.f), .outputs = pinPitch(nOutputs, declaredSize.x, 1.f)} : (own ? portAnchorsOfOutline(*own, declaredSize, nInputs, nOutputs) : portAnchorsOfOutline(block.iconShape, declaredSize, nInputs, nOutputs));
        for (auto* side : {&declared.inputs, &declared.outputs}) {
            for (PortAnchor& anchor : *side) {
                const auto turned = flowgraph_layout::turnedPort({{anchor.position.x, anchor.position.y}, {anchor.direction.x, anchor.direction.y}}, {declaredSize.x, declaredSize.y}, {nodeSize.x, nodeSize.y}, orientation);
                anchor            = PortAnchor{ImVec2{turned.at.x, turned.at.y}, ImVec2{turned.direction.x, turned.direction.y}};
            }
        }
        return declared;
    }
    if (!hasShapedOutline(block)) {
        return std::nullopt;
    }
    const auto  along   = [nodeSize](std::size_t n, float y, float directionY) { return std::views::iota(0UZ, n) | std::views::transform([=](std::size_t i) { return PortAnchor{ImVec2{nodeSize.x * (static_cast<float>(i) + .5f) / static_cast<float>(n), y}, ImVec2{0.f, directionY}}; }) | std::ranges::to<std::vector>(); };
    PortAnchors anchors = own ? portAnchorsOfOutline(*own, nodeSize, nInputs, nOutputs) : portAnchorsOfOutline(block.iconShape, nodeSize, nInputs, nOutputs);
    if (orientation == upward || orientation == upwardMirrored) {
        anchors.outputs = along(nOutputs, 0.f, -1.f);
        return orientation == upward ? anchors : PortAnchors{.inputs = mirroredAnchors({.inputs = std::move(anchors.inputs), .outputs = {}}, nodeSize.x).inputs, .outputs = std::move(anchors.outputs)};
    }
    return orientation == rightToLeft ? mirroredAnchors(std::move(anchors), nodeSize.x) : anchors;
}

/// @returns a string view like "int8", "float32", etc. if the given parametrization contains a single type
[[nodiscard]] std::optional<std::string_view> parametrizationScalarType(std::string_view parametrization) {
    constexpr std::array<std::string_view, 10UZ> kScalarTypes{"int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "uint64", "float32", "float64"};
    if (!parametrization.starts_with('<') || !parametrization.ends_with('>')) {
        return std::nullopt;
    }
    const std::string_view typeName = parametrization.substr(1UZ, parametrization.size() - 2UZ);
    if (std::ranges::find(kScalarTypes, typeName) == kScalarTypes.end()) {
        return std::nullopt;
    }
    return typeName;
}

[[nodiscard]] ImVec4 dataTypeColor(std::string_view type) { return ImGui::ColorConvertU32ToFloat4(styleForDataType(type).color()); }

void drawDataTypeChoiceMenuIcon(std::string_view type) {
    const ChoiceMenuIconParameters icon = choiceMenuIconParameters();
    const ImVec2                   size = icon.max - icon.min;
    styleForDataType(type).drawShape(ImGui::GetWindowDrawList(), (icon.min + icon.max) * .5f, std::min(size.x, size.y), icon.color);
}

/// @returns whether the choice of the block type with the given parametrization was chosen
[[nodiscard]] bool drawParametrizationChoice(const std::string& parametrization) {
    const std::optional<std::string_view> scalarType = parametrizationScalarType(parametrization);
    if (!beginChoiceMenuAction(parametrization.c_str(), {.icon = scalarType.has_value() ? nullptr : kUnknownTypeQuestionMarkIcon, .color = scalarType.transform(dataTypeColor)})) {
        return false;
    }
    if (scalarType.has_value()) {
        drawDataTypeChoiceMenuIcon(*scalarType);
    } else {
        drawDefaultChoiceMenuIcon();
    }
    return endChoiceMenuAction();
}

auto displayedPorts(const UiGraphBlock& block, const std::vector<UiGraphPort>& ports, const UiGraphBlock& root) {
    auto result = ports | std::views::transform([](const auto& port) { return &port; }) | std::ranges::to<std::vector>();
    if (block.isScheduler() || block.isGraph()) {
        std::ranges::sort(result, {}, [](const auto* port) { return std::tie(port->portType, port->portName); });
    }
    const UiGraphBlock* region      = block.parentBlock;
    const auto          firstBranch = std::ranges::find_if(result, [](const UiGraphPort* port) { return isBranchPort(*port); });
    if (region == nullptr || region == &root || regionHead(*region) != &block || !isOpenRegion(*region) || isUnstacked(*region) || firstBranch == result.end()) {
        return result;
    }
    const auto rows  = branchRowsOf(*region); // a Case head's branch ports: one per row, its shown tab's, in row order where the first stood
    const auto rowOf = [&rows](std::size_t branch) { return std::ranges::find_if(rows, [branch](const auto& row) { return std::ranges::contains(row, branch); }) - rows.begin(); };
    auto       shown = result | std::views::filter([&](const UiGraphPort* port) { return isBranchPort(*port) && static_cast<std::size_t>(rowOf(*port->subIndex)) < rows.size() && shownBranchOf(*region, rows[static_cast<std::size_t>(rowOf(*port->subIndex))]) == *port->subIndex; }) | std::ranges::to<std::vector>();
    const auto at    = firstBranch - result.begin();
    std::ranges::stable_sort(shown, {}, [&](const UiGraphPort* port) { return std::pair{port->portName.starts_with("next#"), rowOf(*port->subIndex)}; });
    std::erase_if(result, [](const UiGraphPort* port) { return isBranchPort(*port); });
    result.insert(result.begin() + at, shown.begin(), shown.end());
    return result;
}

// a sum or product: any input may be drawn at any of its ports
[[nodiscard]] bool hasInterchangeableInputs(const UiGraphBlock& block) {
    constexpr std::array<std::string_view, 4UZ> kTypePrefixes{"gr::blocks::math::Add<", "gr::blocks::math::AddPair<", "gr::blocks::math::Multiply<", "gr::blocks::math::MultiplyPair<"};
    return std::ranges::any_of(kTypePrefixes, [&block](std::string_view prefix) { return block.blockTypeName.starts_with(prefix); });
}

bool isPendingMultiSelectConnection(const UiGraphBlock& control, std::string_view hoveredProperty, const UiGraphBlock& block) { //
    return &control != &block && block.isConnectableProperty(hoveredProperty, control.uiControlCompatibleTypeMap());
}

// the node editor's channel between edges and nodes (c_LinkChannel_Links): drawn there, a line passes under the nodes like an edge
constexpr int kImGuiNodeEditorEdgeDrawChannel = 7;

[[nodiscard]] auto drawOnEdgeChannel(ImDrawList* drawList) {
    const int previousDrawChannel = drawList->_Splitter._Current;
    drawList->ChannelsSetCurrent(kImGuiNodeEditorEdgeDrawChannel);
    return gr::on_scope_exit([drawList, previousDrawChannel] { drawList->ChannelsSetCurrent(previousDrawChannel); });
}

void setTooltipOnCanvas(const std::string& text) { // node editor tooltips need a suspended canvas, see imgui-node-editor/examples/widgets-example
    ax::NodeEditor::Suspend();
    setTooltip("%s", text.c_str());
    ax::NodeEditor::Resume();
}

void drawDashedLink(ImDrawList* drawList, ImVec2 start, ImVec2 end, ImU32 color) {
    const auto restoreDrawChannel = drawOnEdgeChannel(drawList);

    const auto&  lookAndFeel  = LookAndFeel::instance().flowgraph;
    const ImVec2 arrowBase    = end - ImVec2{lookAndFeel.pinArrowSize, 0.f};
    const float  halfDistance = ImLength(arrowBase - start) * .5f;
    const float  strength     = halfDistance < lookAndFeel.linkStrength ? lookAndFeel.linkStrength * ImSin(IM_PI * .5f * halfDistance / lookAndFeel.linkStrength) : lookAndFeel.linkStrength;
    const ImVec2 control0     = start + ImVec2{strength, 0.f};
    const ImVec2 control1     = arrowBase - ImVec2{strength, 0.f};
    const float  period       = lookAndFeel.eventLinkDashLength + lookAndFeel.eventLinkGapLength;
    const int    nSamples     = std::max(16, static_cast<int>(halfDistance));
    ImVec2       previous     = start;
    float        travelled    = 0.f;
    for (int i = 1; i <= nSamples; ++i) {
        const ImVec2 point = ImBezierCubicCalc(start, control0, control1, arrowBase, static_cast<float>(i) / static_cast<float>(nSamples));
        if (std::fmod(travelled, period) < lookAndFeel.eventLinkDashLength) {
            drawList->AddLine(previous, point, color);
        }
        travelled += ImLength(point - previous);
        previous = point;
    }
    const ImVec2 halfArrowWidth{0.f, lookAndFeel.pinArrowWidth * .5f};
    drawList->AddTriangleFilled(end, arrowBase + halfArrowWidth, arrowBase - halfArrowWidth, color);
}

namespace {
void drawPinHalo(ImDrawList* drawList, const UiGraphPort& port, const ImRect& pinBounds, ImU32 colour, float thickness) { styleForDataType(port.portType).drawShapeSolid(drawList, pinBounds.GetCenter(), std::min(pinBounds.GetWidth(), pinBounds.GetHeight()) + 2.f * thickness, colour); }
} // namespace

struct PinDrawInfo {
    ImVec2                topLeft;
    ImVec2                size;
    ImVec2                pivot; // where links attach
    std::optional<ImVec2> direction;
};

/// `style` nullptr: drawn client side, which the node editor supports for rectangular port shapes
void addPin(ax::NodeEditor::PinId id, ax::NodeEditor::PinKind kind, const PinDrawInfo& info, const DataTypeStyle* style) {
    const bool input = kind == ax::NodeEditor::PinKind::Input;
    if (input) {
        ax::NodeEditor::PushStyleVar(ax::NodeEditor::StyleVar_PinArrowSize, LookAndFeel::instance().flowgraph.pinArrowSize);
        ax::NodeEditor::PushStyleVar(ax::NodeEditor::StyleVar_PinArrowWidth, LookAndFeel::instance().flowgraph.pinArrowWidth);
        ax::NodeEditor::PushStyleVar(ax::NodeEditor::StyleVar_SnapLinkToPinDir, 1);
    }
    if (info.direction) {
        ax::NodeEditor::PushStyleVar(input ? ax::NodeEditor::StyleVar_TargetDirection : ax::NodeEditor::StyleVar_SourceDirection, *info.direction);
    }

    ax::NodeEditor::BeginPin(id, kind);
    ax::NodeEditor::PinPivotRect(info.pivot, info.pivot);
    ax::NodeEditor::PinRect(info.topLeft, info.topLeft + info.size);
    if (style) {
        ax::NodeEditor::PinDrawCallbacks(&drawPinForNodeEditor, &drawHoveredPinForNodeEditor, const_cast<DataTypeStyle*>(style));
    }
    ax::NodeEditor::EndPin();

    ax::NodeEditor::PopStyleVar((input ? 3 : 0) + (info.direction ? 1 : 0));
};

float minimumPinAreaHeight(std::size_t numPins) {
    const auto& fg = LookAndFeel::instance().flowgraph;
    return numPins == 0 ? 0.f : static_cast<float>(numPins + 1) * (fg.pinHeight + fg.minimumPinGap);
}

/// `anchor` absolute, nullopt: on the edge at `anchorX`, at the pitch of the pin area; `mirrored`: inputs on the right, outputs on the left
PinDrawInfo calculatePinDrawInfo(std::size_t index, std::size_t numPins, float anchorX, float blockTopY, float blockHeight, bool isInput, std::optional<PortAnchor> anchor = std::nullopt, bool mirrored = false) {
    const auto&  fg      = LookAndFeel::instance().flowgraph;
    const float  outward = (isInput != mirrored) ? -1.f : 1.f;
    const ImVec2 size{fg.pinWidth, fg.pinHeight};
    if (anchor) {
        return {.topLeft = anchor->position - size / 2.f, .size = size, .pivot = anchor->position + anchor->direction * (fg.pinWidth / 2.f), .direction = anchor->direction};
    }
    const std::optional<ImVec2> sideways = mirrored ? std::optional{ImVec2{outward, 0.f}} : std::nullopt; // the node editor's default is the unmirrored side
    const float                 y        = blockTopY + pinLocalPositionY(index, numPins, blockHeight, fg.pinHeight);
    return {.topLeft = {anchorX - fg.pinWidth / 2.f, y}, .size = size, .pivot = {anchorX + outward * fg.pinWidth / 2.f, y + fg.pinHeight / 2.f}, .direction = sideways};
}

// NavigateTo widens the rect by half of this fraction of its larger dimension per side
constexpr float kNavigationZoomMargin = 0.1f;

void navigateWithoutMargin(const ImRect& visible, ImVec2 visibleSize, std::optional<float> durationSeconds = std::nullopt) {
    constexpr float kNodeEditorDefaultDuration = -1.f;
    const float     viewMargin                 = std::max(visibleSize.x, visibleSize.y) * kNavigationZoomMargin / (2.f * (1.f + kNavigationZoomMargin));
    auto*           editor                     = imw::node_editor::toEditorContextInternal(ax::NodeEditor::GetCurrentEditor());
    editor->NavigateTo(ImRect(visible.Min + ImVec2(viewMargin, viewMargin), visible.Max - ImVec2(viewMargin, viewMargin)), true, durationSeconds.value_or(kNodeEditorDefaultDuration));
}

constexpr const char* kRearrangeIcon  = "\u{e2ca}"; // wand-magic-sparkles
constexpr const char* kBackIcon       = "\u{f060}"; // arrow-left
constexpr const char* kCrumbSeparator = "\u{f054}"; // chevron-right

constexpr float kNarrowCanvasWidth = 600.f; // below it, the breadcrumb shows only the parent and the touch bar only icons

[[nodiscard]] float controlsButtonSide() { return ImGui::GetFrameHeight(); }

[[nodiscard]] float calculateControlsBarHeight() { return controlsButtonSide() + 2.f * ImGui::GetStyle().WindowPadding.y; }

bool controlsButton(const char* glyph, const char* idAndTooltip, ImFont* font = nullptr) {
    const float side    = controlsButtonSide();
    const bool  pressed = glyphButton(std::format("{}###{}", glyph, idAndTooltip).c_str(), {side, side}, std::nullopt, font);
    setItemTooltip("%s", idAndTooltip);
    return pressed;
}

} // namespace

// drawn on top of the editor: blended over the canvas, without transparency, they stay legible
struct CanvasOverlayColours {
    ImVec4          canvas = FlowgraphEditor::canvasBackgroundColor().value_or(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    imw::StyleColor windowBackground{ImGuiCol_WindowBg, canvas};
    imw::StyleColor button{ImGuiCol_Button, overlayTransparentOverOpaque(ImGui::GetStyleColorVec4(ImGuiCol_Button), canvas)};
    imw::StyleColor buttonHovered{ImGuiCol_ButtonHovered, overlayTransparentOverOpaque(ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered), canvas)};
    imw::StyleColor buttonActive{ImGuiCol_ButtonActive, overlayTransparentOverOpaque(ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive), canvas)};
};

FlowgraphEditor::Buttons FlowgraphEditor::drawButtons(const ImVec2& canvasScreenTopLeft, const ImVec2& canvasSize, Buttons buttons) {
    Buttons result;
    if (!(buttons.openNewBlockDialog || buttons.openNewSubGraphDialog || buttons.openRemoteSignalSelector || buttons.rearrangeBlocks || buttons.exportAllUnusedPorts)) {
        return result; // an overlay window without items is an ImGui error
    }

    imw::PushCursorPosition _;

    const float padding = LookAndFeel::instance().flowgraph.controlsBarPadding;
    const float height  = calculateControlsBarHeight();

    {
        ImGui::SetNextWindowPos({canvasScreenTopLeft.x, canvasScreenTopLeft.y + canvasSize.y - height});
        ImGui::SetNextWindowSize({canvasSize.x, height});
        imw::Window overlay("Button Overlay", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
        {
            const CanvasOverlayColours overlayColours;

            ImGui::SetCursorPosX(padding);

            ImFont* odGlyphs        = LookAndFeel::instance().fontGlyphs;
            auto    placeButtonLeft = [&odGlyphs](bool shown, const char* glyph, const char* name) {
                if (!shown) {
                    return false;
                }
                const bool clicked = controlsButton(glyph, name, odGlyphs);
                ImGui::SameLine();
                return clicked;
            };
            result.openNewBlockDialog       = placeButtonLeft(buttons.openNewBlockDialog, glyphs::kAddBlock, "Add block...");
            result.openNewSubGraphDialog    = placeButtonLeft(buttons.openNewSubGraphDialog, glyphs::kAddSubGraph, "Add sub graph...");
            result.openRemoteSignalSelector = placeButtonLeft(buttons.openRemoteSignalSelector, glyphs::kAddRemoteSignal, "Add remote signal...");

            auto placeButtonRight = [padding, posFromRight = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - padding](bool shown, const char* glyph, const char* name, ImFont* font = nullptr) mutable {
                if (!shown) {
                    return false;
                }
                ImGui::SetCursorPosX(posFromRight - controlsButtonSide());
                posFromRight -= controlsButtonSide() + padding;
                const bool clicked = controlsButton(glyph, name, font);
                ImGui::SameLine();
                return clicked;
            };
            result.exportAllUnusedPorts = placeButtonRight(buttons.exportAllUnusedPorts, glyphs::kExportPorts, "Export all unused ports", odGlyphs);
            result.rearrangeBlocks      = placeButtonRight(buttons.rearrangeBlocks, kRearrangeIcon, "Rearrange blocks");
        }
    }

    return result;
}

namespace {
[[nodiscard]] std::string_view computeDomainSetting(const UiGraphBlock& block) {
    const auto computeDomainIter = block.blockSettings.find("compute_domain");
    return computeDomainIter == std::end(block.blockSettings) ? std::string_view{} : computeDomainIter->second.value_or(std::string_view{});
}

/// nullopt on the host, where an unscheduled sub-graph always runs
[[nodiscard]] std::optional<components::ComputeDomainTag> blockComputeDomain(const UiGraphBlock& block) { return block.isGraph() ? std::nullopt : components::blockComputeDomain(computeDomainSetting(block), block.computeDomainFallbackReason); }

struct DeviceStyle {
    ImVec4      colour;
    const char* glyph;
    const char* name;
};

[[nodiscard]] DeviceStyle deviceStyle(const UiGraphBlock& block) {
    const auto& palette = LookAndFeel::instance().palette();
    const auto  kind    = gr::ComputeDomain::parse(computeDomainSetting(block)).kind;
    if (kind == "tpu") {
        return {palette.flowgraph.tpu, glyphs::kTpuOutline, "TPU"};
    }
    if (kind == "fpga") {
        return {palette.flowgraph.gpu, glyphs::kFpgaOutline, "FPGA"};
    }
    return {palette.flowgraph.gpu, glyphs::kGpuOutline, "GPU"};
}

/// nullopt on the host, also after falling back to it
[[nodiscard]] std::optional<ImVec4> runningDeviceColour(const UiGraphBlock& block, const std::optional<components::ComputeDomainTag>& computeDomain) { //
    return computeDomain && !computeDomain->fellBack ? std::optional(deviceStyle(block).colour) : std::nullopt;
}

[[nodiscard]] ImVec4 withScaledAlpha(ImVec4 colour, float alpha) {
    colour.w *= alpha;
    return colour;
}

[[nodiscard]] ImRect canvasRectOfNode(ax::NodeEditor::NodeId nodeId) {
    const ImVec2 position = ax::NodeEditor::GetNodePosition(nodeId);
    return ImRect(position, position + ax::NodeEditor::GetNodeSize(nodeId));
}

/// the block, or inside a group the first block within it, that an error reply named since it was last selected
UiGraphBlock* blockOrDescendantWithError(UiGraphBlock& block) {
    if (!block.errorText.empty()) {
        return &block;
    }
    for (const auto& child : block.childBlocks) {
        if (UiGraphBlock* failed = child->isHidden() ? nullptr : blockOrDescendantWithError(*child)) {
            return failed;
        }
    }
    return nullptr;
}

/// rounded copies of `rect` grow outwards and fade, one after another, for errorPulseSeconds after the error, keeping frames coming; under the nodes, like a link
void drawAlarmRings(const ImRect& rect, float rounding, double errorSinceSeconds) {
    const auto& flowgraph  = LookAndFeel::instance().flowgraph;
    const float ageSeconds = static_cast<float>(ImGui::GetTime() - errorSinceSeconds);
    if (ageSeconds >= flowgraph.errorPulseSeconds) {
        return;
    }
    globalFramePacer().requestFrame();
    constexpr float kRingSeconds       = 1.8f;
    constexpr int   kRings             = 3;
    const float     reach              = 2.f * ImGui::GetFontSize();
    const ImVec4&   colour             = LookAndFeel::instance().palette().notification.error;
    ImDrawList*     drawList           = ImGui::GetWindowDrawList();
    const auto      restoreDrawChannel = drawOnEdgeChannel(drawList);
    for (const int ring : std::views::iota(0, kRings)) {
        const float ringAgeSeconds = ageSeconds - kRingSeconds * static_cast<float>(ring) / static_cast<float>(kRings);
        if (ringAgeSeconds < 0.f) {
            continue;
        }
        const float  phase = std::fmod(ringAgeSeconds, kRingSeconds) / kRingSeconds;
        const ImVec2 grown{reach * phase, reach * phase};
        const ImU32  faded = ImGui::ColorConvertFloat4ToU32(ImVec4{colour.x, colour.y, colour.z, colour.w * (1.f - phase)});
        drawList->AddRect(rect.Min - grown, rect.Max + grown, faded, rounding + grown.x, ImDrawFlags_None, flowgraph.highlightThickness);
    }
}

void outlineNode(const UiGraphBlock& block, const ImVec4& colour, float thickness) {
    const auto   blockId = ax::NodeEditor::NodeId(std::addressof(block));
    const ImRect node    = canvasRectOfNode(blockId);
    ax::NodeEditor::GetNodeBackgroundDrawList(blockId)->AddRect(node.Min, node.Max, LookAndFeel::getColorU32ImGui(colour), LookAndFeel::instance().flowgraph.nodeRounding, ImDrawFlags_None, thickness);
}

void drawComputeDomainGlyph(const UiGraphBlock& block, const components::ComputeDomainTag& tag) {
    const auto&  lookAndFeel = LookAndFeel::instance();
    const auto&  palette     = lookAndFeel.palette();
    const auto&  flowgraph   = lookAndFeel.flowgraph;
    const auto   blockId     = ax::NodeEditor::NodeId(std::addressof(block));
    const float  size        = flowgraph.computeDomainGlyphSize;
    const ImVec2 nodeMax     = canvasRectOfNode(blockId).Max;
    const ImVec2 min         = ImVec2{nodeMax.x - flowgraph.nodeRounding - size, nodeMax.y - .5f * size};
    const ImVec2 max         = min + ImVec2{size, size};
    const auto   style       = deviceStyle(block);
    const ImU32  colour      = ImGui::ColorConvertFloat4ToU32(tag.fellBack ? palette.flowgraph.gpuError : style.colour);
    auto*        drawList    = ImGui::GetWindowDrawList();
    drawList->AddText(lookAndFeel.fontGlyphs, size, min, colour, style.glyph);
    if (tag.fellBack) {
        drawList->AddLine({min.x, max.y}, {max.x, min.y}, colour, flowgraph.computeDomainGlyphSlashWidth * size);
    }
    if (ImGui::IsMouseHoveringRect(min, max)) {
        setTooltip("%s", components::computeDomainTooltip(style.name, tag).c_str());
    }
}
} // namespace

void FlowgraphEditor::drawComputeDomainTag(UiGraphBlock& block, const std::optional<components::ComputeDomainTag>& computeDomain) {
    if (!block.ownerGraph) {
        assert(false && "block had no owner graph");
        return;
    }
    if (!block.isScheduler() && !block.isGraph()) {
        if (computeDomain) {
            drawComputeDomainGlyph(block, *computeDomain);
        }
        return;
    }
    const auto blockId         = ax::NodeEditor::NodeId(std::addressof(block));
    const auto nodePosition    = ax::NodeEditor::GetNodePosition(blockId);
    const auto availableSpace  = ax::NodeEditor::GetNodeSize(blockId).x;
    const auto textRectPadding = ImGui::GetStyle().ItemInnerSpacing.x;
    const auto fitsOnTopBorder = [&](const std::string& label) { return ImGui::CalcTextSize(label.c_str()).x + (textRectPadding * 2.f) <= availableSpace; };

    const std::string runner     = runnerName(runnerTypeOf(block));
    const bool        fellBack   = computeDomain && computeDomain->fellBack;
    const std::string fullLabel  = computeDomain ? std::format("{} · {}", runner, computeDomain->label) : runner;
    const std::string shortLabel = fellBack ? computeDomain->label : runner;
    const std::string tagLabel   = fitsOnTopBorder(fullLabel) ? fullLabel : (fitsOnTopBorder(shortLabel) || !fellBack ? shortLabel : std::string("!"));
    if (!fitsOnTopBorder(tagLabel)) {
        return;
    }
    const ImVec4 tagColor = fellBack ? LookAndFeel::instance().palette().status.warning : runningDeviceColour(block, computeDomain).value_or(LookAndFeel::instance().palette().flowgraph.nodeBorder);
    const ImVec4 tagText  = contrastingText(tagColor);
    const ImVec2 textSize = ImGui::CalcTextSize(tagLabel.c_str());

    const auto  lineHeight                   = ImGui::GetFrameHeight();
    const float maxLabelSpaceFromLeft        = LookAndFeel::instance().flowgraph.computeDomainTagMaxOffset;
    const float labelSpaceFromLeftPercentage = LookAndFeel::instance().flowgraph.computeDomainTagOffsetRatio;
    const auto  spacingLeft                  = std::min(availableSpace * labelSpaceFromLeftPercentage, maxLabelSpaceFromLeft);
    const auto  topLeftOfRect                = nodePosition + ImVec2{spacingLeft, -(lineHeight / 2.f)};

    const ImVec2 bottomRightOfRect = topLeftOfRect + textSize + ImVec2{textRectPadding * 2.f, 0.f};
    auto*        drawList          = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(topLeftOfRect, bottomRightOfRect, ImGui::ColorConvertFloat4ToU32(tagColor), ImGui::GetStyle().FrameRounding);
    drawList->AddText(topLeftOfRect + ImVec2{textRectPadding, 0.f}, ImGui::ColorConvertFloat4ToU32(tagText), tagLabel.data(), tagLabel.data() + tagLabel.size());
    const bool chipHovered       = ImGui::IsMouseHoveringRect(topLeftOfRect, bottomRightOfRect);
    const bool pressedHere       = ImRect(topLeftOfRect, bottomRightOfRect).Contains(ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left]);
    const bool canvasTakesClicks = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) && !_multiSelection;
    if (chipHovered && pressedHere && canvasTakesClicks && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left)) {
        _blockContextMenuRequest = std::addressof(block);
    }
    if (chipHovered) {
        const std::string fallbackLine = fellBack ? std::format("\n{}", components::computeDomainTooltip(computeDomain->label, *computeDomain)) : std::string{};
        setTooltip("%s%s", block.blockTypeName.c_str(), fallbackLine.c_str());
    }
}

void FlowgraphEditor::drawBoundingBoxExterior(const BoundingBox& canvasSpacingBoundingBox) {
    const float fadeLengthSeconds = LookAndFeel::instance().flowgraph.exportAreaFadeInSeconds;
    const auto  alphaPercentage   = std::clamp(this->_timeSpentHoldingPin, 0.f, fadeLengthSeconds) / fadeLengthSeconds;

    // while in canvas space, ImGui::GetMousePos() returns the canvas space value and does not need to be converted
    if (!canvasSpacingBoundingBox.contains(ImGui::GetMousePos())) {
        this->_wasHoveringBoundingBoxExteriorThisFrame = true;
        if (this->_timeSpentHoldingPin < fadeLengthSeconds) {
            this->_timeSpentHoldingPin += ImGui::GetIO().DeltaTime * LookAndFeel::instance().flowgraph.exportAreaFadeInSpeedup;
        }
        ax::NodeEditor::Suspend();
        if (auto tooltip = Tooltip{}) {
            ImGui::TextUnformatted("Release to export this pin...");
        }
        ax::NodeEditor::Resume();
    }

    auto          outlineAlpha       = static_cast<std::uint8_t>(LookAndFeel::getColorAlphaU8(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionOutline) * alphaPercentage);
    auto          outerAlpha         = static_cast<std::uint8_t>(LookAndFeel::getColorAlphaU8(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelection) * alphaPercentage);
    std::uint32_t outlineOpaqueColor = LookAndFeel::getColorU32Opaque(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionOutline);
    std::uint32_t outerOpaqueColor   = LookAndFeel::getColorU32Opaque(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelection);
    float         outlineThickness   = LookAndFeel::instance().flowgraph.boundingBoxExteriorSelectionOutlineThickness;
    {
        auto       animPercentage = std::clamp(_timeSpentHoveringBoundingBoxExterior, 0.f, LookAndFeel::instance().flowgraph.exportAreaHoverFadeSeconds) / LookAndFeel::instance().flowgraph.exportAreaHoverFadeSeconds;
        const auto lerpColor      = [animPercentage](std::uint32_t coloru32, std::uint32_t targetu32) { //
            return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(coloru32), ImGui::ColorConvertU32ToFloat4(targetu32), animPercentage));
        };
        const auto castLerp = [animPercentage]<typename T>(T color, T target) { //
            return static_cast<T>(std::lerp(static_cast<float>(color), static_cast<float>(target), animPercentage));
        };

        outlineOpaqueColor = lerpColor(outlineOpaqueColor, LookAndFeel::getColorU32Opaque(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionOutlineHovered));
        outerOpaqueColor   = lerpColor(outerOpaqueColor, LookAndFeel::getColorU32Opaque(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionHovered));
        outerAlpha         = castLerp(outerAlpha, LookAndFeel::getColorAlphaU8(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionHovered));
        outlineAlpha       = castLerp(outlineAlpha, LookAndFeel::getColorAlphaU8(LookAndFeel::instance().palette().flowgraph.boundingBoxExteriorSelectionOutlineHovered));
        outlineThickness   = castLerp(outlineThickness, LookAndFeel::instance().flowgraph.boundingBoxExteriorSelectionOutlineThicknessHovered);
    }

    const auto outlineColor = rgbToImGuiABGR(outlineOpaqueColor, outlineAlpha);
    const auto outerColor   = rgbToImGuiABGR(outerOpaqueColor, outerAlpha);

    auto* const drawlist = ImGui::GetWindowDrawList();

    const auto visibleRegionMin = drawlist->GetClipRectMin();
    const auto visibleRegionMax = drawlist->GetClipRectMax();

    const auto& bb = canvasSpacingBoundingBox;
    drawlist->AddRect({bb.minX, bb.minY}, {bb.maxX, bb.maxY}, outlineColor, 0, ImDrawFlags_None, outlineThickness);
    drawlist->AddRectFilled(visibleRegionMin, {bb.minX, visibleRegionMax.y}, outerColor);
    drawlist->AddRectFilled({bb.maxX, visibleRegionMin.y}, visibleRegionMax, outerColor);
    drawlist->AddRectFilled({bb.minX, visibleRegionMin.y}, {bb.maxX, bb.minY}, outerColor);
    drawlist->AddRectFilled({bb.minX, bb.maxY}, {bb.maxX, visibleRegionMax.y}, outerColor);
}

FlowgraphEditor::NodeDrawResult FlowgraphEditor::drawNode(                       //
    UiGraphBlock&                                          block,                //
    const UiGraphModel::ControlledPropertyMap&             controlledProperties, //
    std::span<const UiGraphPort* const>                    inputPorts,           //
    std::span<const UiGraphPort* const>                    outputPorts,          //
    std::optional<components::PropertyConnectionIndicator> connectionPreview     //
) {
    const auto             blockId        = ax::NodeEditor::NodeId(std::addressof(block));
    const auto             computeDomain  = blockComputeDomain(block);
    const auto             deviceColour   = runningDeviceColour(block, computeDomain);
    const ImVec4           borderColor    = deviceColour.value_or(ax::NodeEditor::GetStyle().Colors[ax::NodeEditor::StyleColor_NodeBorder]);
    const bool             isShaped       = hasShapedOutline(block); // drawn after the node, which the node editor leaves unpainted
    const auto             borderWidthVar = imw::node_editor::StyleFloatVar(ax::NodeEditor::StyleVar_NodeBorderWidth, isGroup(block) ? LookAndFeel::instance().flowgraph.subgraphBorderWidth : ax::NodeEditor::GetStyle().NodeBorderWidth);
    const auto             borderColorVar = imw::node_editor::StyleColor(ax::NodeEditor::StyleColor_NodeBorder, isShaped ? ImVec4{} : borderColor);
    const auto             backgroundVar  = imw::node_editor::StyleColor(ax::NodeEditor::StyleColor_NodeBg, isShaped ? ImVec4{} : ax::NodeEditor::GetStyle().Colors[ax::NodeEditor::StyleColor_NodeBg]);
    const bool             glyphOnly      = isGlyphOnly(block);
    const float            maxGlyphOnlyH  = smallestRectangleHeight(ax::NodeEditor::GetStyle().NodePadding);
    const ImVec4           pillEnds       = block.iconShape == gr::BlockShape::pill ? ImVec4{ImGui::GetFontSize(), 0.f, ImGui::GetFontSize(), 0.f} : ImVec4{}; // keeps the title inside the round ends
    const auto             paddingVar     = imw::node_editor::StyleVec4Var(ax::NodeEditor::StyleVar_NodePadding, glyphOnly ? ImVec4{} : ax::NodeEditor::GetStyle().NodePadding + pillEnds);
    imw::node_editor::Node node(blockId);
    if (deviceColour) {
        _deviceColours.insert_or_assign(std::addressof(block), *deviceColour);
    }

    this->drawComputeDomainTag(block, computeDomain);

    if (glyphOnly) {
        return drawGlyphOnlyNode(block, inputPorts, outputPorts, maxGlyphOnlyH);
    }

    const auto   minimumBlockSize    = LookAndFeel::instance().flowgraph.minimumBlockSize;
    const auto   blockScreenPosition = ImGui::GetCursorScreenPos();
    const float  nodeTopScreenY      = blockScreenPosition.y - ax::NodeEditor::GetStyle().NodePadding.y;
    const float  glyphSide           = LookAndFeel::instance().flowgraph.glyphSideEms * ImGui::GetFontSize();
    const ImRect glyph{blockScreenPosition, blockScreenPosition + ImVec2{glyphSide, glyphSide}};

    {
        ImGui::Dummy(glyph.GetSize());
        drawBlockGlyph(*ImGui::GetWindowDrawList(), block.iconGlyphSvg, glyph, ImGui::GetColorU32(ImGuiCol_Text));
        ImGui::SameLine();
        ImGui::SetCursorScreenPos(ImVec2{ImGui::GetCursorScreenPos().x, glyph.Min.y + (glyphSide - ImGui::GetFontSize()) / 2.f});
        if (_rename && _rename->portName.empty() && _rename->blockUniqueName == block.blockUniqueName) {
            if (std::exchange(_rename->focusPending, false)) {
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(std::max(ImGui::CalcTextSize(_rename->newName.c_str()).x + ImGui::GetFontSize(), LookAndFeel::instance().flowgraph.minimumBlockSize.x));
            if (ImGui::InputText("##rename", &_rename->newName, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) {
                if (!_rename->newName.empty() && _rename->newName != block.blockName) {
                    block.setSetting("name", gr::pmt::Value(_rename->newName));
                }
                _rename.reset();
            } else if (ImGui::IsItemDeactivated()) {
                _rename.reset();
            }
        } else {
            const std::string title        = withoutNamespaceQualifiers(block.blockName);
            const ImVec2      titleTopLeft = ImGui::GetCursorScreenPos();
            drawNodeTitle(title);
            const bool labelHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) && ImGui::IsMouseHoveringRect(titleTopLeft, titleTopLeft + ImGui::CalcTextSize(title.c_str()));
            if (labelHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ax::NodeEditor::IsNodeSelected(blockId) && !_multiSelection) {
                _labelClick = LabelClick{.blockUniqueName = block.blockUniqueName};
            } else if (labelHovered && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left) && _labelClick && _labelClick->blockUniqueName == block.blockUniqueName) {
                _labelClick->releasedAtSeconds = ImGui::GetTime();
            }
        }
    }
    auto blockSize = ax::NodeEditor::GetNodeSize(blockId);

    const auto&  nodeEditorStyle = ax::NodeEditor::GetStyle();
    const ImVec2 nodeTopLeft     = blockScreenPosition - ImVec2{nodeEditorStyle.NodePadding.x, nodeEditorStyle.NodePadding.y};

    if (drawNodeMenuButton(std::format("{}.menuButton", block.blockName).c_str(), ImRect{nodeTopLeft, nodeTopLeft + blockSize}).clicked) {
        // defer opening the popup so that we always open it from the same context in the ID stack (same as when doing right click)
        _blockContextMenuRequest = std::addressof(block);
    }

    if (showsSettings(block.iconShape, ownOutlineOf(block) != nullptr)) {
        imw::Font font(LookAndFeel::instance().fontSmall());
        ImGui::PushStyleColor(ImGuiCol_Text, withScaledAlpha(ImGui::GetStyleColorVec4(ImGuiCol_Text), _settingsTextAlpha));
        gr::on_scope_exit popTextColour = [] { ImGui::PopStyleColor(); };
        for (const auto& [propertyKey, propertyValue] : block.blockSettings) {
            if (propertyKey == "description" || propertyKey.contains("::")) {
                continue;
            }
            if (controlledProperties.contains(propertyKey)) {
                continue; // drawn below the space used by the ports
            }

            const auto& currentPropertyMetaInformation = block.blockSettingsMetaInformation[std::string(propertyKey)];
            if (!currentPropertyMetaInformation.isVisible) {
                continue;
            }
            std::string value = valueToString(propertyValue);
            ImGui::Text("%s: %s", currentPropertyMetaInformation.description.c_str(), value.c_str());
        }
    }

    // pins are spaced evenly from the node top down to the bottom of the content so far plus the bottom padding
    const auto pinAreaBottomScreenY = [] { return ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y + ax::NodeEditor::GetStyle().NodePadding.w; };
    if (const float missingPinSpace = minimumPinAreaHeight(std::max(inputPorts.size(), outputPorts.size())) - (pinAreaBottomScreenY() - nodeTopScreenY); missingPinSpace > 0.f) {
        ImGui::Dummy(ImVec2{0.f, std::max(0.f, missingPinSpace - ImGui::GetStyle().ItemSpacing.y)});
    }
    const float pinAreaHeight = pinAreaBottomScreenY() - nodeTopScreenY;

    const auto                                           notchColor = LookAndFeel::getColorU32ImGui(LookAndFeel::instance().palette().flowgraph.uiControlConnectionIndicator);
    std::vector<components::PropertyConnectionIndicator> connectionIndicators;
    for (const auto& [property, controls] : controlledProperties) {
        for (const UiGraphBlock* control : controls) {
            connectionIndicators.push_back({.propertyName = property, .blockName = control->blockName, .blockUniqueName = control->blockUniqueName, .color = notchColor});
        }
    }
    if (connectionPreview) {
        connectionIndicators.push_back(std::move(*connectionPreview));
    }

    std::optional<std::string>  propertyToUnlink; // defer unlinking until drawing is done, since drawing observes block settings
    const std::optional<ImRect> incomingConnectionIndicatorsRect = drawIncomingPropertyConnectionIndicators(
        block, blockScreenPosition, connectionIndicators,                                                                           //
        [this](const components::PropertyConnectionIndicator& indicator) { this->requestFocusOnBlock(indicator.blockUniqueName); }, //
        [&propertyToUnlink](const components::PropertyConnectionIndicator& indicator) { propertyToUnlink = indicator.propertyName; });

    if (propertyToUnlink) {
        _modifyUiConnectionsPopup = components::unlinkUiControlledProperty(block, *propertyToUnlink);
    }

    if (block.isUiControl()) {
        if (drawUiControlWidget) {
            drawUiControlWidget(block, blockSize.x);
        }
        if (const auto heldHandleCenter = components::drawUiControlTargetList(*_graphModel, block, ImRect{nodeTopLeft, nodeTopLeft + blockSize}); heldHandleCenter && !_blockDragConnect) {
            _blockDragConnect.emplace(block.blockUniqueName, *heldHandleCenter);
        }
    }

    if (const float missingHeight = blockScreenPosition.y + minimumBlockSize.y - ImGui::GetCursorScreenPos().y; missingHeight > 0.f) {
        ImGui::Dummy(ImVec2{0.f, missingHeight});
    }

    // without this dummy, anything over the node's edge (the filter button, the ports) would count into its bounding box, as ImGui adds the last item when closing a group, and the node would grow every frame
    ImGui::SetCursorScreenPos(blockScreenPosition);
    imw::StyleVar noSpacing(ImGuiStyleVar_ItemSpacing, ImVec2{});
    ImGui::Dummy(ImVec2{});

    const ImVec2   nodeTopLeftScreen{blockScreenPosition.x - nodeEditorStyle.NodePadding.x, nodeTopScreenY};
    NodeDrawResult result{
        .topLeft                          = ImVec2{nodeTopLeftScreen.x, blockScreenPosition.y},
        .pinAreaHeight                    = pinAreaHeight,
        .inputPortRects                   = {},
        .outputPortRects                  = {},
        .incomingConnectionIndicatorsRect = incomingConnectionIndicatorsRect,
        .nodeTopLeft                      = nodeTopLeftScreen,
        .portAnchors                      = portAnchorsOfBlock(block, blockSize, inputPorts.size(), outputPorts.size(), orientationOf(block)),
        .orientation                      = orientationOf(block),
        .glyph                            = glyph,
    };
    registerPins(inputPorts, outputPorts, blockSize, result);
    return result;
}

void FlowgraphEditor::drawDescriptionTooltip(const UiGraphBlock& block, const ImRect& glyph) {
    if (!ImGui::IsMouseHoveringRect(glyph.Min, glyph.Max) || _linkDrag || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) { // a menu or dialog in front hides it
        return;
    }
    // node editor tooltips need a suspended canvas, see imgui-node-editor/examples/widgets-example
    ax::NodeEditor::Suspend();
    components::blockDescriptionTooltip(block, _editPaneContext.descriptionTooltip);
    ax::NodeEditor::Resume();
}

FlowgraphEditor::NodeDrawResult FlowgraphEditor::drawGlyphOnlyNode(UiGraphBlock& block, std::span<const UiGraphPort* const> inputPorts, std::span<const UiGraphPort* const> outputPorts, float maxHeight) {
    const ImVec2                        nodeTopLeft  = ImGui::GetCursorScreenPos();
    const flowgraph_layout::Orientation orientation  = orientationOf(block);
    const ImVec2                        declaredSize = glyphOnlyNodeSize(block, inputPorts.size(), outputPorts.size(), maxHeight);
    const ImVec2                        size         = turnedNodeSize(block, declaredSize, orientation);
    const float                         glyphSide    = LookAndFeel::instance().flowgraph.glyphSideEms * ImGui::GetFontSize();
    ImRect                              glyph;
    ImGui::Dummy(size);
    if (!block.iconGlyphSvg.empty()) {
        const OwnOutline* own         = ownOutlineOf(block);
        const ImRect      declaredBox = own ? glyphBoxOfOutline(*own, declaredSize, glyphSide) : glyphBoxOfOutline(block.iconShape, declaredSize, glyphSide);
        const auto        turnedAt    = [&](ImVec2 point) {
            const auto turned = flowgraph_layout::turnedPort({{point.x, point.y}, {}}, {declaredSize.x, declaredSize.y}, {size.x, size.y}, orientation).at;
            return ImVec2{turned.x, turned.y};
        };
        const ImRect glyphBox = flowgraph_layout::isTurned(orientation) ? ImRect{ImMin(turnedAt(declaredBox.Min), turnedAt(declaredBox.Max)), ImMax(turnedAt(declaredBox.Min), turnedAt(declaredBox.Max))} : (orientation == flowgraph_layout::Orientation::rightToLeft ? mirroredBox(declaredBox, size.x) : declaredBox);
        glyph                 = ImRect{nodeTopLeft + glyphBox.Min, nodeTopLeft + glyphBox.Max};
        drawBlockGlyph(*ImGui::GetWindowDrawList(), block.iconGlyphSvg, glyph, ImGui::GetColorU32(ImGuiCol_Text));
    }
    if (components::drawMenuButton(std::format("{}.menuButton", block.blockName).c_str(), components::nodeMenuButtonRect(ImVec2{nodeTopLeft.x + size.x, nodeTopLeft.y})).clicked) {
        _blockContextMenuRequest = std::addressof(block);
    }

    ImGui::SetCursorScreenPos(nodeTopLeft);
    imw::StyleVar noSpacing(ImGuiStyleVar_ItemSpacing, ImVec2{});
    ImGui::Dummy(ImVec2{});

    NodeDrawResult result{
        .topLeft                          = nodeTopLeft,
        .pinAreaHeight                    = size.y,
        .inputPortRects                   = {},
        .outputPortRects                  = {},
        .incomingConnectionIndicatorsRect = std::nullopt,
        .nodeTopLeft                      = nodeTopLeft,
        .portAnchors                      = portAnchorsOfBlock(block, size, inputPorts.size(), outputPorts.size(), orientation),
        .orientation                      = orientation,
        .glyph                            = glyph,
    };
    registerPins(inputPorts, outputPorts, size, result);
    return result;
}

void FlowgraphEditor::registerPins(std::span<const UiGraphPort* const> inputPorts, std::span<const UiGraphPort* const> outputPorts, ImVec2 nodeSize, NodeDrawResult& result) {
    const UiGraphPort* held         = _linkDrag ? findPort(_linkDrag->held, _linkDrag->heldIsInput) : nullptr;
    const auto         registerSide = [&](std::span<const UiGraphPort* const> ports, bool isInput) {
        const auto*         anchors = result.portAnchors ? std::addressof(isInput ? result.portAnchors->inputs : result.portAnchors->outputs) : nullptr;
        const float         edgeX   = result.nodeTopLeft.x + (isInput != result.mirrored() ? 0.f : nodeSize.x);
        std::vector<ImRect> pinRects;
        pinRects.reserve(ports.size());
        for (std::size_t i = 0; i < ports.size(); ++i) {
            const std::optional<PortAnchor> anchor = anchors ? std::optional{PortAnchor{result.nodeTopLeft + (*anchors)[i].position, (*anchors)[i].direction}} : std::nullopt;
            const PinDrawInfo               info   = calculatePinDrawInfo(i, ports.size(), edgeX, result.nodeTopLeft.y, result.pinAreaHeight, isInput, anchor, result.mirrored());
            const bool                      lit    = held != nullptr && held != ports[i] && isLinkable(*held, *ports[i]);
            {
                const auto& flowgraph = LookAndFeel::instance().flowgraph;
                if (lit) { // under the pin, inside the node being built
                    const bool isSnapped = _linkDrag->snapped && _linkDrag->snapped->block == ports[i]->ownerBlock->blockUniqueName && _linkDrag->snapped->port == ports[i]->portName;
                    drawPinHalo(ImGui::GetWindowDrawList(), *ports[i], ImRect(info.topLeft, info.topLeft + info.size), LookAndFeel::getColorU32ImGui(LookAndFeel::instance().palette().flowgraph.linkHighlighted), (isSnapped ? 2.f : 1.f) * flowgraph.highlightThickness);
                }
                imw::StyleFloatVar faded(ImGuiStyleVar_Alpha, held != nullptr && held != ports[i] && !lit ? ImGui::GetStyle().Alpha * flowgraph.filteredOutBlockAlpha : ImGui::GetStyle().Alpha);
                addPin(ax::NodeEditor::PinId(ports[i]), isInput ? ax::NodeEditor::PinKind::Input : ax::NodeEditor::PinKind::Output, info, &styleForDataType(ports[i]->portType));
            }
            _pinPivots[ports[i]]     = info.pivot;
            _pinDirections[ports[i]] = info.direction.value_or(ImVec2{isInput ? -1.f : 1.f, 0.f});
            pinRects.emplace_back(info.topLeft, info.topLeft + info.size);
        }
        return pinRects;
    };
    result.inputPortRects  = registerSide(inputPorts, true);
    result.outputPortRects = registerSide(outputPorts, false);
}

std::optional<components::BlockDragConnectOverlay> FlowgraphEditor::updateUiControlDragConnect(std::span<UiGraphBlock* const> drawnBlocks) {
    if (!_blockDragConnect) {
        return std::nullopt;
    }
    auto overlay = _blockDragConnect->createOverlayDescription();
    if (!_blockDragConnect->update(drawnBlocks)) {
        return overlay;
    }
    if (!_blockDragConnect->cancelled()) {
        if (_blockDragConnect->releasedOnUniqueName().empty()) {
            _uiControlMultiSelectPopup.emplace(std::string(_blockDragConnect->sourceUniqueName()), *_graphModel);
        } else {
            _uiControlPropertyLinkPopup.emplace(std::move(*_blockDragConnect), *_graphModel);
        }
    }
    _blockDragConnect.reset();
    return overlay;
}

void FlowgraphEditor::drawUiControlPopups() {
    if (_uiControlPropertyLinkPopup && _uiControlPropertyLinkPopup->draw(*_graphModel) != components::SelectionPopupState::InProgress) {
        _uiControlPropertyLinkPopup.reset();
    }
    if (_uiControlMultiSelectPopup && _uiControlMultiSelectPopup->draw(*_graphModel) != components::SelectionPopupState::InProgress) {
        _uiControlMultiSelectPopup.reset();
    }
    if (_modifyUiConnectionsPopup && !_modifyUiConnectionsPopup->draw(_graphModel)) {
        _modifyUiConnectionsPopup.reset();
    }
}

void FlowgraphEditor::selectBlock(UiGraphBlock& block) {
    if (!block.parentBlock) {
        return;
    }
    block.errorText.clear();
    for (const auto& child : block.childBlocks) {
        if (block.isScheduler() && child->isGraph()) {
            child->errorText.clear();
        }
    }
    _editPaneContext.setSelectedBlock(std::addressof(block), _graphModel);
    _editPaneContext.closeTime = std::chrono::system_clock::now() + LookAndFeel::instance().editPaneCloseDelay;
    if (hasGraphPreviews()) {
        graphPreviews->select(*_graphModel, block.blockUniqueName, std::chrono::steady_clock::now());
    }
}

ImRect FlowgraphEditor::nodeRectInCanvas(const UiGraphBlock& block) {
    makeCurrent();
    return canvasRectOfNode(ax::NodeEditor::NodeId(std::addressof(block)));
}

bool FlowgraphEditor::isBlockHoveredOrSelected(std::string_view blockUniqueName) {
    const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(blockUniqueName).block;
    if (!block) {
        return false;
    }
    makeCurrent();
    const auto nodeId = ax::NodeEditor::NodeId(block);
    return _editPaneContext.selectedBlock() == block || ax::NodeEditor::GetHoveredNode() == nodeId || ax::NodeEditor::IsNodeSelected(nodeId);
}

FlowgraphEditor::GraphPreviewDockResult FlowgraphEditor::drawGraphPreviewDock(ImVec2 screenTopLeft, ImVec2 size) {
    GraphPreviewDockResult result;
    ImGui::SetCursorScreenPos(screenTopLeft);
    imw::Child dock(kGraphPreviewDockWindowId, size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (!dock) {
        return result;
    }

    const ImVec2      padding   = gAppState.compact ? ImVec2{0.f, ImGui::GetStyle().ItemSpacing.y / 2.f} : ImGui::GetStyle().WindowPadding;
    const float       spacing   = ImGui::GetStyle().ItemSpacing.x;
    const ImVec2      available = ImGui::GetWindowSize() - padding * 2.f;
    const std::size_t slotCount = effectiveGraphPreviewMaxCount();
    const auto        slots     = static_cast<float>(slotCount);
    const ImVec2      previewSize{std::max(0.f, (available.x - spacing * (slots - 1.f)) / slots), std::max(0.f, available.y)};
    const ImVec2      origin = ImGui::GetWindowPos() + padding;

    std::vector<std::chrono::steady_clock::time_point> selectionTimes = graphPreviews->previewsView() | std::views::transform(&GraphPreview::lastSelectedTime) | std::ranges::to<std::vector>();
    std::ranges::sort(selectionTimes, std::ranges::greater{});
    const auto oldestShownSelection = selectionTimes.size() > slotCount ? selectionTimes[slotCount - 1UZ] : std::chrono::steady_clock::time_point::min();
    const auto isShown              = [oldestShownSelection](const GraphPreview& preview) { return preview.lastSelectedTime >= oldestShownSelection; };

    float offsetX = 0.f;
    for (const GraphPreview& preview : graphPreviews->previewsView() | std::views::filter(isShown)) {
        const ImVec2 slotTopLeft = origin + ImVec2{offsetX, 0.f};
        offsetX += previewSize.x + spacing;
        const auto interaction = drawDockedGraphPreview(*_graphModel, preview, ImRect{slotTopLeft, slotTopLeft + previewSize}, isBlockHoveredOrSelected(preview.targetBlockUniqueName));
        if (interaction.hovered) {
            result.hoveredTargetBlockUniqueName = preview.targetBlockUniqueName;
        }
        if (interaction.requestsAction()) {
            result.drawResult = GraphPreviewDrawResult{.previewId = preview.id, .interaction = interaction};
        }
    }
    return result;
}

void FlowgraphEditor::drawGraphPreviewTargetHighlight(const UiGraphBlock& block) { outlineNode(block, LookAndFeel::instance().palette().flowgraph.graphPreviewTarget, LookAndFeel::instance().flowgraph.highlightThickness); }

void FlowgraphEditor::drawGraphPreviewPortHighlight(const UiGraphBlock& block) {
    auto*       editorContext        = imw::node_editor::toEditorContextInternal(ax::NodeEditor::GetCurrentEditor());
    const auto& flowgraphLookAndFeel = LookAndFeel::instance().flowgraph;
    const ImU32 highlightColor       = LookAndFeel::getColorU32ImGui(LookAndFeel::instance().palette().flowgraph.graphPreviewTarget);
    for (const UiGraphPort* port : findPortsForGraphPreview(block)) {
        if (const auto* pin = editorContext->FindPin(ax::NodeEditor::PinId(port))) {
            drawPinHalo(ax::NodeEditor::GetNodeBackgroundDrawList(ax::NodeEditor::NodeId(std::addressof(block))), *port, pin->m_Bounds, highlightColor, flowgraphLookAndFeel.highlightThickness);
        }
    }
}

void FlowgraphEditor::applyGraphPreviewInteraction(const GraphPreviewDrawResult& drawResult) {
    using enum GraphPreviewInteraction::Action;
    switch (drawResult.interaction.action) {
    case CloseClicked: graphPreviews->close(drawResult.previewId); break;
    case ChartKindRequested: graphPreviews->setChartKind(*_graphModel, drawResult.previewId, drawResult.interaction.requestedChartKind); break;
    case ContextMenuRequested:
        _graphPreviewContextMenuId = drawResult.previewId;
        ImGui::OpenPopup(kGraphPreviewContextMenuId);
        break;
    case DoubleClicked:
    case None: break;
    }
}

void FlowgraphEditor::drawGraphPreviewContextMenu() {
    auto menu = gr::od::ChoiceMenu(kGraphPreviewContextMenuId, ChoiceMenuFlags::None);
    if (!menu) {
        return;
    }
    const GraphPreview* preview = hasGraphPreviews() ? graphPreviews->findPreviewWithId(_graphPreviewContextMenuId) : nullptr;
    if (!preview) {
        closeCurrentPopup(); // the preview was removed while its menu was open
        return;
    }
    if (drawGraphPreviewChoiceMenuItems(*preview)) {
        graphPreviews->close(preview->id);
    }
}

void FlowgraphEditor::sendPinsConnectedGraphMessage(ax::NodeEditor::PinId startPinId, ax::NodeEditor::PinId endPinId) {
    const auto* startPort = startPinId.AsPointer<UiGraphPort>();
    const auto* endPort   = endPinId.AsPointer<UiGraphPort>();
    const auto  refuse    = [](const std::string& reason) {
        ax::NodeEditor::RejectNewItem(LookAndFeel::instance().palette().status.error, LookAndFeel::instance().flowgraph.newLinkThickness);
        setTooltip("%s", reason.c_str());
    };
    if (startPort == endPort) {
        ax::NodeEditor::RejectNewItem();
        return;
    }
    if (startPort->portDirection == endPort->portDirection) {
        const auto moved = movedLinksOf(*startPort, *endPort, _linkDrag && _linkDrag->movesAll);
        if (!moved) {
            refuse(moved.error());
        } else if (ax::NodeEditor::AcceptNewItem()) {
            editLinks("Undo move link", *moved);
        }
        return;
    }
    const auto* outputPort = startPort->portDirection == gr::PortDirection::OUTPUT ? startPort : endPort;
    const auto* inputPort  = startPort->portDirection == gr::PortDirection::INPUT ? startPort : endPort;
    const auto  converters = linkCheckOf(*outputPort, *inputPort);
    if (!converters) {
        refuse(converters.error());
        return;
    }
    if (!converters->empty()) {
        setTooltip("through %s", converters->size() == 1UZ ? converters->front().c_str() : "a converter chosen at the drop");
    }
    if (ax::NodeEditor::AcceptNewItem()) {
        linkPorts(*outputPort, *inputPort);
    }
}

void FlowgraphEditor::linkPorts(const UiGraphPort& first, const UiGraphPort& second) {
    const UiGraphPort& outputPort = first.portDirection == gr::PortDirection::OUTPUT ? first : second;
    const UiGraphPort& inputPort  = first.portDirection == gr::PortDirection::OUTPUT ? second : first;
    const auto         converters = linkCheckOf(outputPort, inputPort);
    if (!converters) {
        components::Notification::warning(converters.error());
        return;
    }
    if (isFedByMergedBus(inputPort)) {
        components::Notification::warning(std::string(kExpandBusFirst));
        return;
    }
    const LinkEnd source = linkEndOf(outputPort);
    const LinkEnd sink   = linkEndOf(inputPort);
    if (!converters->empty()) {
        const auto pivotOf = [this](const UiGraphPort& port) {
            const auto pivot = _pinPivots.find(&port);
            return pivot == _pinPivots.end() ? ImVec2{} : pivot->second;
        };
        const ImVec2 at = (pivotOf(outputPort) + pivotOf(inputPort)) * .5f;
        if (converters->size() == 1UZ) {
            linkThroughConverter(source, sink, converters->front(), at);
        } else {
            _converterChoice = ConverterChoice{.source = source, .sink = sink, .converters = *converters, .at = at};
        }
        return;
    }
    if (isRegionMember(*outputPort.ownerBlock) || isRegionMember(*inputPort.ownerBlock)) {
        const bool         isCrossing = isRegionMember(*outputPort.ownerBlock) != isRegionMember(*inputPort.ownerBlock);
        const UiGraphPort& memberPort = isRegionMember(*outputPort.ownerBlock) ? outputPort : inputPort;
        const UiGraphPort& otherPort  = portSeenFromOutside(&memberPort == &outputPort ? inputPort : outputPort, *rootBlock());
        const auto         exported   = memberPort.getExportedName(memberPort.ownerBlock->parentBlock);
        if (isCrossing && exported) { // a port the region already has: linked by message, nothing restarts
            const LinkEnd regionEnd{.block = memberPort.ownerBlock->parentBlock->blockUniqueName, .port = *exported};
            const LinkEnd otherEnd = linkEndOf(otherPort);
            editLinks("Undo link", &memberPort == &outputPort ? LinkEdit{.unlinkedSinks = {otherEnd}, .links = {{regionEnd, otherEnd}}} : LinkEdit{.unlinkedSinks = {regionEnd}, .links = {{otherEnd, regionEnd}}});
        } else {
            editRegion("Undo link", &memberPort == &outputPort ? regionLinkOf(memberPort, otherPort) : regionLinkOf(otherPort, memberPort));
        }
        return;
    }
    LinkEdit edit{.links = {{source, sink}}};
    if (isFedOnCanvas(inputPort)) {
        edit.unlinkedSinks.push_back(sink);
    }
    editLinks("Undo link", std::move(edit));
}

const UiGraphPort* FlowgraphEditor::findPort(const LinkEnd& end, bool isInput) const {
    UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(end.block).block;
    if (block == nullptr) {
        return nullptr;
    }
    const auto& ports = isInput ? block->inputPorts() : block->outputPorts();
    const auto  found = std::ranges::find(ports, end.port, &UiGraphPort::portName);
    return found == ports.end() ? nullptr : std::addressof(*found);
}

std::vector<const UiGraphEdge*> FlowgraphEditor::linksHit(const UiGraphEdge& edge) const {
    const auto bus = _busPortsOfLink.find(&edge);
    if (bus == _busPortsOfLink.end()) {
        return {&edge};
    }
    const auto isOfBus = [&](const auto& entry) { return entry.first->edgeSourcePort->ownerBlock == edge.edgeSourcePort->ownerBlock && entry.second == bus->second; };
    return _busPortsOfLink | std::views::filter(isOfBus) | std::views::keys | std::ranges::to<std::vector>();
}

bool FlowgraphEditor::isFedOnCanvas(const UiGraphPort& input) const {
    return std::ranges::any_of(canvasLinks(*rootBlock()), [&input](const CanvasLink& link) { return link.sink == &input; });
}

bool FlowgraphEditor::isFedByMergedBus(const UiGraphPort& input) const {
    return std::ranges::any_of(_busPortsOfLink | std::views::keys, [&input](const UiGraphEdge* edge) { return edge->edgeDestinationPort == &input; });
}

bool FlowgraphEditor::isLinkable(const UiGraphPort& held, const UiGraphPort& other) {
    if (held.portDirection == other.portDirection) {
        return false;
    }
    return held.portDirection == gr::PortDirection::OUTPUT ? linkCheckOf(held, other).has_value() : linkCheckOf(other, held).has_value();
}

std::expected<FlowgraphEditor::LinkEdit, std::string> FlowgraphEditor::movedLinksOf(const UiGraphPort& from, const UiGraphPort& to, bool movesAll) {
    const bool isInput = from.portDirection == gr::PortDirection::INPUT;
    const auto links   = canvasLinks(*rootBlock()) | std::views::filter([&](const CanvasLink& link) { return (isInput ? link.sink : link.source) == &from; }) | std::ranges::to<std::vector>();
    if (links.empty()) {
        return std::unexpected(std::format("'{}' {} has no link to move.", from.ownerBlock->blockName, from.portName));
    }
    if (std::ranges::any_of(links, [this](const CanvasLink& link) { return linksHit(*link.edge).size() > 1UZ; }) || (isInput && isFedByMergedBus(to))) {
        return std::unexpected("The link runs in a bus: expand the bus first (click its mark).");
    }
    if (links.size() > 1UZ && !movesAll) {
        return std::unexpected(std::format("'{}' {} has {} links: Ctrl+drag moves them all.", from.ownerBlock->blockName, from.portName, links.size()));
    }
    LinkEdit edit;
    for (const CanvasLink& link : links) {
        const UiGraphPort& source = isInput ? *link.source : to;
        const UiGraphPort& sink   = isInput ? to : *link.sink;
        const auto         check  = linkCheckOf(source, sink);
        if (!check || !check->empty()) {
            return std::unexpected(check ? std::format("'{}' {} takes {}: link it anew through a converter.", sink.ownerBlock->blockName, sink.portName, sink.portType) : check.error());
        }
        edit.links.emplace_back(linkEndOf(source), linkEndOf(sink));
        edit.unlinkedSinks.push_back(linkEndOf(*link.sink));
    }
    if (isInput && isFedOnCanvas(to)) {
        edit.unlinkedSinks.push_back(linkEndOf(to));
    }
    return edit;
}

FlowgraphEditor::TypeProbes& FlowgraphEditor::currentTypeProbes() {
    if (_typeProbes.forKnownBlockTypesUpdate != _graphModel->knownBlockTypesUpdateCount) {
        _typeProbes = {.forKnownBlockTypesUpdate = _graphModel->knownBlockTypesUpdateCount, .converters = {}, .blockTypes = {}};
    }
    return _typeProbes;
}

std::map<std::string, std::set<std::string>> FlowgraphEditor::blockTypesWith(std::string_view inputType, std::string_view outputType) {
    auto& probed = currentTypeProbes().blockTypes;
    if (const auto found = probed.find(std::pair{std::string(inputType), std::string(outputType)}); found != probed.end()) {
        return found->second;
    }
    const auto&                                  registry = Dashboard::globalBlockRegistryWithPlugins();
    const auto                                   hasPort  = [](const std::vector<DeclaredPort>& ports, std::string_view type) { return type.empty() || std::ranges::contains(ports, type, &DeclaredPort::type); };
    std::map<std::string, std::set<std::string>> offered;
    for (const auto& [baseType, parametrizations] : _graphModel->knownBlockTypes) {
        for (const std::string& parametrization : parametrizations) {
            if (isPlotSinkTypeName(baseType)) { // registering itself as it is made, a plot sink is matched by its name: ImPlotSink<T> takes T
                if (outputType.empty() && parametrization == std::format("<{}>", inputType)) {
                    offered[baseType].insert(parametrization);
                }
                continue;
            }
            if (isChartTypeName(baseType)) {
                continue;
            }
            if (const auto ports = portsOf(registry, baseType + parametrization); ports && hasPort(ports->inputs, inputType) && hasPort(ports->outputs, outputType)) {
                offered[baseType].insert(parametrization);
            }
        }
    }
    return probed[std::pair{std::string(inputType), std::string(outputType)}] = std::move(offered);
}

void FlowgraphEditor::chooseBlockForDrop(const LinkDrag& drag, ImVec2 at) {
    const UiGraphPort* held = findPort(drag.held, drag.heldIsInput);
    if (held == nullptr || !chooseBlockType) {
        return;
    }
    if (drag.heldIsInput && isFedByMergedBus(*held)) {
        components::Notification::warning(std::string(kExpandBusFirst));
        return;
    }
    auto offered = drag.heldIsInput ? blockTypesWith({}, held->portType) : blockTypesWith(held->portType, {});
    if (offered.empty()) {
        components::Notification::warning(std::format("No registered block {} {}.", drag.heldIsInput ? "gives" : "takes", held->portType));
        return;
    }
    const bool heldIsLinked = drag.heldIsInput && isFedOnCanvas(*held);
    chooseBlockType(std::move(offered), [this, drag, at, heldType = held->portType, heldIsLinked](std::string type) {
        const auto ports = portsOf(Dashboard::globalBlockRegistryWithPlugins(), type);
        const auto named = [&heldType](const std::vector<DeclaredPort>& candidates) { return std::ranges::find(candidates, heldType, &DeclaredPort::type); };
        if (!ports || (drag.heldIsInput ? named(ports->outputs) == ports->outputs.end() : named(ports->inputs) == ports->inputs.end())) {
            const bool isPlotSink = isPlotSinkTypeName(withoutTemplateArguments(type));
            if (!isPlotSink) {
                components::Notification::warning(std::format("{} has no port for {}.", type, heldType));
                return;
            }
        }
        const std::string name     = _graphModel->nameRegistry.ensureNameIsUnique(type);
        const std::string portName = !ports ? std::string("in") : drag.heldIsInput ? named(ports->outputs)->name : named(ports->inputs)->name;
        const LinkEnd     added{.block = name, .port = portName};
        LinkEdit          edit{.added = LinkEdit::AddedBlock{.type = type, .name = name, .at = at}, .links = {drag.heldIsInput ? std::pair{added, drag.held} : std::pair{drag.held, added}}};
        if (heldIsLinked) {
            edit.unlinkedSinks.push_back(drag.held);
        }
        editLinks("Undo new block", std::move(edit));
    });
}

void FlowgraphEditor::updatePinTaps() {
    if (!isTouch()) {
        if (_linkDrag && _linkDrag->isTap) {
            _linkDrag.reset();
        }
        return;
    }
    if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left) || ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left)) {
        return;
    }
    const auto* tapped = ax::NodeEditor::GetHoveredPin().AsPointer<UiGraphPort>();
    if (tapped == nullptr) {
        if (_linkDrag && _linkDrag->isTap) {
            _linkDrag.reset();
        }
        return;
    }
    if (_linkDrag && _linkDrag->isTap) {
        const UiGraphPort* held = findPort(_linkDrag->held, _linkDrag->heldIsInput);
        if (held != nullptr && held->portDirection != tapped->portDirection) {
            _linkDrag.reset();
            linkPorts(*held, *tapped);
            return;
        }
    }
    _linkDrag = LinkDrag{.held = linkEndOf(*tapped), .heldIsInput = tapped->portDirection == gr::PortDirection::INPUT, .isTap = true};
}

FlowgraphEditor::Peek FlowgraphEditor::linkPeekOf(const UiGraphEdge& link, ImVec2 at, bool pinned) const {
    const auto bus = _busPortsOfLink.find(&link);
    return Peek{.blockUniqueName = link.edgeSourcePort->ownerBlock->blockUniqueName, .portNames = bus == _busPortsOfLink.end() ? std::vector{link.edgeSourcePort->portName} : bus->second, .at = at, .pinned = pinned};
}

void FlowgraphEditor::updateLinkHover() {
    const UiGraphEdge* hovered = ax::NodeEditor::GetHoveredLink().AsPointer<const UiGraphEdge>();
    if (hovered == nullptr || hovered->edgeSourcePort == nullptr || _linkDrag || _cutStroke || !_linkPaths.contains(hovered)) {
        return;
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { // a long press on touch arrives as one
        _peek = linkPeekOf(*hovered, ax::NodeEditor::ScreenToCanvas(ImGui::GetMousePos()), true);
    }
    const char* peekHint = isTouch() ? "long-press to peek" : "hold Space to peek, right-click to keep it";
    setTooltip("%s", _perPassLinks.contains(hovered) ? std::format("one sample per pass: the loop takes a new value from outside each time it runs its body\n{}", peekHint).c_str() : peekHint);
}

const UiGraphBlock* FlowgraphEditor::hoveredBlock() const {
    const auto*         lastFrame = ax::NodeEditor::GetHoveredNode().AsPointer<UiGraphBlock>();
    const UiGraphBlock* existing  = nullptr;
    _graphModel->recursiveForEachBlock([&](const UiGraphModel::FindBlockResult& element) {
        if (element.block != lastFrame) {
            return UiGraphModel::VisitorResult::Recurse;
        }
        existing = element.block;
        return UiGraphModel::VisitorResult::Break;
    });
    return existing;
}

void FlowgraphEditor::updateCutStroke() {
    const ImVec2 mouse = ImGui::GetMousePos();
    if (!_cutStroke) {
        const auto* hovered       = hoveredBlock();
        const bool  onCanvas      = imw::node_editor::toEditorContextInternal(_editorPtr)->GetRect().Contains(ax::NodeEditor::CanvasToScreen(mouse)) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        const bool  onEmptyCanvas = onCanvas && (hovered == nullptr || isFrameOn(*rootBlock(), *hovered)) && ax::NodeEditor::GetHoveredPin().Get() == 0;
        if (!isTouch() && ImGui::GetIO().KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && onEmptyCanvas) {
            _cutStroke = std::vector{mouse};
        }
        return;
    }
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (ImLengthSqr(mouse - _cutStroke->back()) > 1.f) {
            _cutStroke->push_back(mouse);
        }
        const auto onScreen = *_cutStroke | std::views::transform([](ImVec2 point) { return ax::NodeEditor::CanvasToScreen(point); }) | std::ranges::to<std::vector>();
        ImGui::GetForegroundDrawList()->AddPolyline(onScreen.data(), static_cast<int>(onScreen.size()), ImGui::GetColorU32(LookAndFeel::instance().palette().status.error), ImDrawFlags_None, 2.f);
        return;
    }
    const auto                   toPoints = [](const std::vector<ImVec2>& points) { return points | std::views::transform([](ImVec2 point) { return link_routing::Point{point.x, point.y}; }) | std::ranges::to<std::vector>(); };
    const auto                   stroke   = toPoints(*std::exchange(_cutStroke, std::nullopt));
    const auto                   isCut    = [&](const auto& drawnLink) { return link_routing::isCrossedBy(toPoints(drawnLink.second), stroke); };
    std::set<const UiGraphEdge*> cut;
    for (const UiGraphEdge* edge : _linkPaths | std::views::filter(isCut) | std::views::keys) {
        cut.insert_range(linksHit(*edge));
    }
    LinkEdit edit;
    for (const UiGraphEdge* edge : cut) {
        edit.unlinkedSinks.push_back(linkEndOf(*edge->edgeDestinationPort));
    }
    ax::NodeEditor::ClearSelection(); // the node editor's own Alt+drag selected links meanwhile
    if (!edit.unlinkedSinks.empty()) {
        editLinks("Undo cut", std::move(edit));
    }
}

std::expected<std::vector<std::string>, std::string> FlowgraphEditor::linkCheckOf(const UiGraphPort& source, const UiGraphPort& sink) {
    if (const auto ends = linkEndsOf(std::array{&source, &sink}, *rootBlock()); !ends) {
        return std::unexpected(ends.error());
    }
    const bool inOneGraph = source.ownerBlock->parentBlock == sink.ownerBlock->parentBlock;
    const auto linkedPort = [this, inOneGraph](const UiGraphPort& port) -> const UiGraphPort& { return inOneGraph ? port : portSeenFromOutside(port, *rootBlock()); };
    return linkCheck(linkedPort(source), linkedPort(sink), [this](std::string_view from, std::string_view to) {
        auto&      probed = currentTypeProbes().converters;
        const auto types  = std::pair{std::string(from), std::string(to)};
        if (const auto found = probed.find(types); found != probed.end()) {
            return found->second;
        }
        return probed[types] = convertersOf(Dashboard::globalBlockRegistryWithPlugins(), _graphModel->knownBlockTypes, from, to);
    });
}

void FlowgraphEditor::linkThroughConverter(const LinkEnd& source, const LinkEnd& sink, const std::string& converter, ImVec2 at) {
    const auto ports = portsOf(Dashboard::globalBlockRegistryWithPlugins(), converter);
    if (!ports || ports->inputs.empty() || ports->outputs.empty()) {
        components::Notification::warning(std::format("{} cannot be made here.", converter));
        return;
    }
    const std::string name = _graphModel->nameRegistry.ensureNameIsUnique(converter);
    LinkEdit          edit{.added = LinkEdit::AddedBlock{.type = converter, .name = name, .at = at}, .links = {{source, {.block = name, .port = ports->inputs.front().name}}, {{.block = name, .port = ports->outputs.front().name}, sink}}};
    const auto        isSink = [&sink](const CanvasLink& link) { return link.sink->ownerBlock->blockUniqueName == sink.block && link.sink->portName == sink.port; };
    if (std::ranges::any_of(canvasLinks(*rootBlock()), isSink)) {
        edit.unlinkedSinks.push_back(sink);
    }
    editLinks("Undo link", std::move(edit));
}

void FlowgraphEditor::drawConverterChoiceMenu() {
    constexpr const char* kPopupId = "converter_choice_menu";
    if (_converterChoice && !std::exchange(_converterChoice->menuOpened, true)) {
        ImGui::OpenPopup(kPopupId);
    }
    auto menu = ChoiceMenu(kPopupId, ChoiceMenuFlags::WantsExclusiveFocus);
    if (!menu) {
        if (_converterChoice && _converterChoice->menuOpened) {
            _converterChoice.reset();
        }
        return;
    }
    if (!_converterChoice) {
        closeCurrentPopup();
        return;
    }
    for (const std::string& converter : _converterChoice->converters) {
        if (choiceMenuAction(withoutNamespaceQualifiers(converter).c_str())) {
            linkThroughConverter(_converterChoice->source, _converterChoice->sink, converter, _converterChoice->at);
            _converterChoice.reset();
            return;
        }
    }
}

std::expected<FlowgraphEditor::LinkEdit, std::string> FlowgraphEditor::linksPerGraph(LinkEdit edit) const {
    const UiGraphBlock&     root  = *rootBlock();
    const std::string       gone  = "A block of the link is gone: nothing changed.";
    std::vector<CanvasLink> links = canvasLinks(root);
    for (LinkEnd& sink : edit.unlinkedSinks) {
        const UiGraphPort* port = findPort(sink, true);
        if (port == nullptr) {
            return std::unexpected(gone);
        }
        const auto drawn = std::ranges::find_if(links, [port](const CanvasLink& link) { return link.sink == port; });
        if (drawn != links.end() && !isRegionMember(*port->ownerBlock)) {
            port = drawn->edge->edgeDestinationPort;
            sink = linkEndOf(*port);
        }
        if (const auto refusal = structureRefusalOf(*port->ownerBlock, root)) {
            return std::unexpected(*refusal);
        }
    }
    std::vector<std::vector<LinkEnd*>>           ends(edit.added ? 1UZ : edit.links.size()); // an added block joins the graph of all its neighbours
    std::vector<std::vector<const UiGraphPort*>> ports(ends.size());
    for (const auto& [index, link] : std::views::zip(std::views::iota(0UZ), edit.links)) {
        for (const auto& [end, isInput] : {std::pair{&link.first, false}, std::pair{&link.second, true}}) {
            if (!edit.added || end->block != edit.added->name) {
                ends[edit.added ? 0UZ : index].push_back(end);
                ports[edit.added ? 0UZ : index].push_back(findPort(*end, isInput));
            }
        }
    }
    for (const auto& [linkedEnds, linkedPorts] : std::views::zip(ends, ports)) {
        if (std::ranges::contains(linkedPorts, nullptr)) {
            return std::unexpected(gone);
        }
        const auto inOneGraph = linkEndsOf(linkedPorts, root);
        if (!inOneGraph) {
            return std::unexpected(inOneGraph.error());
        }
        std::ranges::for_each(std::views::zip(linkedEnds, *inOneGraph), [](const auto& pair) { *std::get<0>(pair) = std::get<1>(pair); });
    }
    return edit;
}

void FlowgraphEditor::editLinks(std::string undoLabel, LinkEdit edit) {
    if (const auto inOneGraph = linksPerGraph(edit); inOneGraph) {
        edit = *inOneGraph;
    } else {
        components::Notification::warning(inOneGraph.error());
        return;
    }
    const auto                                                 portOf  = [this](const LinkEnd& end, bool isInput) { return findPort(end, isInput); };
    const auto                                                 isAdded = [&edit](const LinkEnd& end) { return edit.added && end.block == edit.added->name; };
    std::vector<std::pair<const LinkEnd*, const UiGraphPort*>> existing;
    for (const auto& [source, sink] : edit.links) {
        existing.emplace_back(&source, isAdded(source) ? nullptr : portOf(source, false));
        existing.emplace_back(&sink, isAdded(sink) ? nullptr : portOf(sink, true));
    }
    for (const LinkEnd& sink : edit.unlinkedSinks) {
        existing.emplace_back(&sink, portOf(sink, true));
    }
    const auto member    = std::ranges::find_if(existing, [](const auto& end) { return end.second != nullptr && isRegionMember(*end.second->ownerBlock); });
    const auto elsewhere = std::ranges::find_if(existing, [&member](const auto& end) { return end.second != nullptr && isRegionMember(*end.second->ownerBlock) && end.second->ownerBlock->parentBlock != member->second->ownerBlock->parentBlock; });
    if (member != existing.end() && elsewhere != existing.end()) {
        components::Notification::warning("The links reach into two regions: change them one region at a time.");
        return;
    }
    if (member == existing.end()) {
        std::vector<UnexportPortRequest> unexports; // an exported input takes no link inside the group
        const auto                       isExisting = [&isAdded](const LinkEnd& end) { return !isAdded(end) && end.exportedMember.empty(); };
        for (const LinkEnd& sink : edit.links | std::views::values | std::views::filter(isExisting)) {
            if (const auto exportedName = portOf(sink, true)->getExportedName(exportPortTargetBlock())) {
                unexports.push_back({.message = {.uniqueBlockName = sink.block, .portDirection = "input", .portName = sink.port, .exportedName = "", .exportFlag = false}, .exportedName = *exportedName});
            }
        }
        const auto isLinkedOutside = [this](const UnexportPortRequest& unexport) { return hasExternalEdgesForExportedPort(unexport.exportedName); };
        if (std::ranges::count_if(unexports, isLinkedOutside) > 1) {
            components::Notification::warning("Several of the inputs are ports of the group linked outside it: unexport them first.");
            return;
        }
        const auto                         linkedOutside = std::ranges::find_if(unexports, isLinkedOutside);
        std::optional<UnexportPortRequest> confirmed;
        if (linkedOutside != unexports.end()) {
            confirmed = std::move(*linkedOutside);
            unexports.erase(linkedOutside);
        }
        auto unexportThenLink = [this, unexports = std::move(unexports), undoLabel = std::move(undoLabel), edit = std::move(edit)]() mutable {
            for (const UnexportPortRequest& unexport : unexports) {
                requestExportPort(unexport.message);
            }
            editRunningGraph(std::move(undoLabel), [this, edit = std::move(edit)] {
                if (!edit.added) {
                    return sendLinkSteps(edit, {});
                }
                const auto& [source, sink] = edit.links.front();
                const auto owner           = ownersOf(source.block == edit.added->name ? sink.block : source.block);
                if (!owner) {
                    return false;
                }
                const gr::property_map constraints{{"x", edit.added->at.x}, {"y", edit.added->at.y}};
                _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kEmplaceBlock, {{gr::message::key::kType, edit.added->type}, {gr::message::key::kProperties, gr::property_map{{"name", edit.added->name}, {"ui_constraints", constraints}, {"disconnect_on_done", false}}}})); // without a reader until its links arrive, it would stop itself first
                _linksOnArrival = LinksOnArrival{.edit = edit, .requested = std::chrono::steady_clock::now()};
                return true;
            });
        };
        if (!confirmed) {
            unexportThenLink();
            return;
        }
        _popupEdgeConflict  = EdgeConflict::UnexportingPortHasExternalConnection; // its links outside go with the export, once confirmed
        unexportPortRequest = UnexportPortRequest{.message = std::move(confirmed->message), .exportedName = std::move(confirmed->exportedName), .thenLink = std::move(unexportThenLink)};
        return;
    }
    const UiGraphBlock* region    = member->second->ownerBlock->parentBlock;
    const auto          regionEnd = [&](const LinkEnd& end, bool isInput) -> RegionEnd {
        if (isAdded(end)) {
            return {.block = end.block, .port = end.port, .inside = true};
        }
        const UiGraphPort* port = portOf(end, isInput);
        return {.block = port->ownerBlock->blockName, .port = port->portName, .topLevel = port->topLevel, .subIndex = port->subIndex, .inside = port->ownerBlock->parentBlock == region};
    };
    RegionEdit regionEdit{.regionUniqueName = region->blockUniqueName};
    if (edit.added) {
        const gr::property_map constraints{{"x", edit.added->at.x}, {"y", edit.added->at.y}};
        regionEdit.addedMembers.push_back(gr::pmt::Value(gr::property_map{{"id", edit.added->type}, {"parameters", gr::property_map{{"name", edit.added->name}, {"ui_constraints", constraints}}}}));
    }
    for (const LinkEnd& sink : edit.unlinkedSinks) {
        regionEdit.unlinkedSinks.push_back(regionEnd(sink, true));
    }
    for (const auto& [source, sink] : edit.links) {
        regionEdit.links.emplace_back(regionEnd(source, false), regionEnd(sink, true));
    }
    editRegion(std::move(undoLabel), regionEdit);
}

bool FlowgraphEditor::sendLinkSteps(const LinkEdit& edit, const std::string& addedUniqueName) {
    using Step              = UiGraphModel::RequestSequence::Step;
    const auto uniqueNameOf = [&](const LinkEnd& end) { return edit.added && end.block == edit.added->name ? addedUniqueName : end.block; };
    const auto isGone       = [&](const LinkEnd& sink) { return !ownersOf(uniqueNameOf(sink)); };
    if (std::ranges::any_of(edit.unlinkedSinks, isGone) || std::ranges::any_of(edit.links | std::views::values, isGone)) {
        return false;
    }
    const auto edgeInto = [this](const std::string& block, const std::string& port) {
        const std::vector<UiGraphEdge>& edges = _graphModel->recursiveFindBlockByUniqueName(block).block->parentBlock->childEdges;
        const auto                      found = std::ranges::find_if(edges, [&](const UiGraphEdge& edge) { return edge.edgeDestinationPort != nullptr && edge.edgeDestinationPort->ownerBlock->blockUniqueName == block && edge.edgeDestinationPort->portName == port; });
        return found == edges.end() ? nullptr : std::addressof(*found);
    };
    const auto removalAt = [this](const std::string& block, const std::string& port) { return toScheduler(*ownersOf(block), gr::scheduler::property::kRemoveEdge, {{gr::message::key::kDestinationBlock, block}, {gr::message::key::kDestinationPort, port}}); };
    const auto linkStep  = [&](const std::pair<LinkEnd, LinkEnd>& link) {
        const std::string sink = uniqueNameOf(link.second);
        return Step{.request = toScheduler(*ownersOf(sink), gr::scheduler::property::kEmplaceEdge, emplaceEdgeData(uniqueNameOf(link.first), link.first.port, sink, link.second.port)), .inverse = removalAt(sink, link.second.port)};
    };
    const auto unlinkStep = [&](const UiGraphEdge& edge) {
        gr::property_map restored = emplaceEdgeData(edge.edgeSourcePort->ownerBlock->blockUniqueName, edge.edgeSourcePort->portName, edge.edgeDestinationPort->ownerBlock->blockUniqueName, edge.edgeDestinationPort->portName);
        restored.insert_or_assign(std::string_view(gr::message::key::kMinBufferSize), edge.edgeMinBufferSize);
        restored.insert_or_assign(std::string_view(gr::message::key::kWeight), edge.edgeWeight);
        restored.insert_or_assign(std::string_view(gr::message::key::kEdgeName), edge.edgeName);
        return Step{.request = removalAt(edge.edgeDestinationPort->ownerBlock->blockUniqueName, edge.edgeDestinationPort->portName), .inverse = toScheduler(*ownersOf(edge.edgeDestinationPort->ownerBlock->blockUniqueName), gr::scheduler::property::kEmplaceEdge, std::move(restored))};
    };

    std::vector<Step>     steps;
    std::set<std::string> unlinkedSources;
    for (const LinkEnd& sink : edit.unlinkedSinks) {
        if (const UiGraphEdge* edge = edgeInto(uniqueNameOf(sink), sink.port)) {
            steps.push_back(unlinkStep(*edge));
            unlinkedSources.insert(_graphModel->producingBlockOf(edge->edgeSourcePort->ownerBlock, edge->edgeSourcePort->portName));
        }
    }
    std::set<std::pair<std::string, std::string>> exported; // by the group and the name of its new port
    for (const auto& link : edit.links) {
        for (const auto& [end, direction] : {std::pair{&link.first, gr::PortDirection::OUTPUT}, std::pair{&link.second, gr::PortDirection::INPUT}}) {
            if (!end->exportedMember.empty() && exported.emplace(end->block, end->port).second) {
                const auto exportAs = [end, direction](const std::string& name) { return gr::od::exportPortMessage(end->block, end->exportedMember, direction, end->exportedPort, name); };
                steps.push_back({.request = exportAs(end->port), .inverse = exportAs("")});
            }
        }
        steps.push_back(linkStep(link));
    }
    if (steps.empty()) {
        return false;
    }
    if (edit.added) { // it arrived with disconnect_on_done false, so it did not stop before its links
        const auto disconnectOnDone = [&addedUniqueName](bool value) { return makeMessage(gr::message::Command::Set, addedUniqueName, gr::block::property::kStagedSetting, {{"disconnect_on_done", value}}); };
        steps.push_back({.request = disconnectOnDone(true), .inverse = disconnectOnDone(false)});
    }
    const std::string markedOnRefusal = edit.links.empty() ? edit.unlinkedSinks.front().block : uniqueNameOf(edit.links.front().second);
    return _graphModel->sendRequestSequence(markedOnRefusal, _graphModel->keepingUpstreamRunning(unlinkedSources, std::move(steps)));
}

void FlowgraphEditor::updatePinDrag(BoundingBox boundingBox, ImVec4 linkColor) {
    if (auto creation = imw::node_editor::Creation(linkColor, LookAndFeel::instance().flowgraph.newLinkThickness)) {
        // allow the user to drag outside the bounds of a subgraph to export a port
        if (_editorLevel > 0) {
            this->drawBoundingBoxExterior(boundingBox);
        }
        this->_timeSpentHoldingPin += ImGui::GetIO().DeltaTime;

        const ImVec2 mouse = ImGui::GetMousePos(); // in canvas space until a query suspends the editor
        // the pins come in drag order (start, end) whatever their direction; the end pin is valid only once the link is over another pin
        ax::NodeEditor::PinId startPinId, endPinId, heldPinId;
        const bool            isOverPin        = ax::NodeEditor::QueryNewLink(&startPinId, &endPinId) && startPinId;
        const bool            isOverBackground = !isOverPin && ax::NodeEditor::QueryNewNode(&heldPinId) && heldPinId;
        const auto*           draggedPin       = imw::node_editor::toEditorContextInternal(_editorPtr)->GetItemCreator().m_DraggedPin; // also over a block or a link, where neither query answers
        const UiGraphPort*    heldPort         = draggedPin != nullptr ? draggedPin->m_ID.AsPointer<UiGraphPort>() : nullptr;
        if (heldPort != nullptr && (!_linkDrag || (_linkDrag->isTap && ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left)))) {
            _linkDrag = LinkDrag{.held = linkEndOf(*heldPort), .heldIsInput = heldPort->portDirection == gr::PortDirection::INPUT, .movesAll = ImGui::GetIO().KeyCtrl && !isTouch()};
        }
        if (_linkDrag && !_linkDrag->isTap) {
            const UiGraphPort* held = findPort(_linkDrag->held, _linkDrag->heldIsInput);
            _linkDrag->overPin      = isOverPin && endPinId && endPinId != startPinId;
            _linkDrag->snapped.reset();
            const float zoom       = ax::NodeEditor::CanvasToScreen(ImVec2{1.f, 0.f}).x - ax::NodeEditor::CanvasToScreen(ImVec2{}).x;
            const float reach      = (isTouch() ? 2.f : 1.f) * ImGui::GetFrameHeight() / zoom;
            float       nearestSqr = reach * reach;
            for (const auto& [port, pivot] : _pinPivots) {
                if (held == nullptr || _linkDrag->overPin || ImLengthSqr(pivot - mouse) >= nearestSqr || port == held || !isLinkable(*held, *port)) {
                    continue;
                }
                nearestSqr         = ImLengthSqr(pivot - mouse);
                _linkDrag->snapped = linkEndOf(*port);
            }
            const UiGraphPort* snapped = _linkDrag->snapped ? findPort(*_linkDrag->snapped, !_linkDrag->heldIsInput) : nullptr;
            if (const auto pivot = _pinPivots.find(snapped); pivot != _pinPivots.end()) {
                ImGui::GetForegroundDrawList()->AddLine(ImGui::GetIO().MousePos, ax::NodeEditor::CanvasToScreen(pivot->second), LookAndFeel::getColorU32ImGui(LookAndFeel::instance().palette().flowgraph.linkHighlighted), LookAndFeel::instance().flowgraph.newLinkThickness);
            }
        }
        if (isOverPin && endPinId) {
            this->sendPinsConnectedGraphMessage(startPinId, endPinId);
        }

        if (_editorLevel > 0 && isOverBackground) {
            auto* port = heldPinId.AsPointer<UiGraphPort>();
            assert(port);

            if (port->ownerBlock->parentBlock == rootBlock() && !port->isExportedTo(exportPortTargetBlock())) {
                _draggingPinExportRequest = ExportPortMessageData{
                    .uniqueBlockName = port->ownerBlock->blockUniqueName,
                    .portDirection   = port->portDirection == gr::PortDirection::INPUT ? "input"s : "output"s,
                    .portName        = port->portName,
                    .exportedName    = getDefaultExportedName(port),
                    .exportFlag      = true,
                };
            }
        }
    } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (_linkDrag && !_linkDrag->isTap) { // released: a drop the node editor did not resolve on a pin
            const LinkDrag drag    = *std::exchange(_linkDrag, std::nullopt);
            const auto*    hovered = hoveredBlock();
            const bool     dragged = ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left);
            const auto*    held    = findPort(drag.held, drag.heldIsInput);
            const auto*    snapped = drag.snapped ? findPort(*drag.snapped, !drag.heldIsInput) : nullptr;
            if (!dragged || drag.overPin || held == nullptr) {
                if (!dragged && isTouch() && held != nullptr) {
                    _linkDrag = LinkDrag{.held = drag.held, .heldIsInput = drag.heldIsInput, .isTap = true};
                }
            } else if (snapped != nullptr) {
                _draggingPinExportRequest.reset();
                linkPorts(*held, *snapped);
            } else if ((_editorLevel == 0 || boundingBox.contains(ImGui::GetMousePos())) && (hovered == nullptr || isFrameOn(*rootBlock(), *hovered))) {
                _draggingPinExportRequest.reset();
                chooseBlockForDrop(drag, ImGui::GetMousePos());
            }
        }
        if (_draggingPinExportRequest && !boundingBox.contains(ImGui::GetMousePos())) {
            if (internalEdgeForInputPort(*_draggingPinExportRequest)) {
                // defer to a confirmation popup, an exported input port cannot also have an internal edge
                _popupEdgeConflict    = EdgeConflict::InputHasInternalConnection;
                exportConflictRequest = *_draggingPinExportRequest;
            } else {
                requestExportPort(*_draggingPinExportRequest);
            }
        }
        _draggingPinExportRequest  = {};
        this->_timeSpentHoldingPin = 0.f;
    }
}

namespace {
void addRectangleToBoundingBox(std::optional<FlowgraphEditor::BoundingBox>& boundingBox, ImVec2 rectPosition, ImVec2 rectSize) {
    if (boundingBox.has_value()) {
        boundingBox->addRectangle(rectPosition, rectSize);
    } else {
        boundingBox = FlowgraphEditor::BoundingBox{
            .minX = rectPosition.x,
            .minY = rectPosition.y,
            .maxX = rectPosition.x + rectSize.x,
            .maxY = rectPosition.y + rectSize.y,
        };
    }
}

void addBlockToBoundingBox(std::optional<FlowgraphEditor::BoundingBox>& boundingBox, const UiGraphBlock& block, ImVec2 blockPosition, float connectionLabelsWidth) {
    // the UI connection labels need to be added to the bounding box of the block so that auto-layout takes them into account
    const ImVec2 labelsSize{connectionLabelsWidth, 0.F};
    addRectangleToBoundingBox(boundingBox, blockPosition - labelsSize, ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(&block)) + labelsSize);
}

// beside a placed neighbour: right of its source or left of its target, moved down past overlapped blocks; below the graph otherwise
void placeBlocksWithoutStoredPosition(std::span<UiGraphBlock* const> graphBlocks, std::span<const CanvasLink> links, std::span<const UiGraphModel::ParsedUiControlTargetMap> parsedUiControlTargetMaps, std::optional<FlowgraphEditor::BoundingBox>& boundingBox) {
    const float gap        = LookAndFeel::instance().flowgraph.unplacedBlockGap;
    const auto  nodeRectOf = [](const UiGraphBlock* block) {
        const auto id = ax::NodeEditor::NodeId(block);
        return ImRect(ax::NodeEditor::GetNodePosition(id), ax::NodeEditor::GetNodePosition(id) + ax::NodeEditor::GetNodeSize(id));
    };
    auto       unplaced        = graphBlocks | std::views::filter([](const UiGraphBlock* block) { return !block->storedXY.has_value(); }) | std::ranges::to<std::vector>();
    const auto isPlaced        = [&unplaced](const UiGraphBlock* block) { return !std::ranges::contains(unplaced, block); };
    const auto besideNeighbour = [&](const UiGraphBlock* block) -> std::optional<ImVec2> {
        const ImVec2 size = ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(block));
        for (const CanvasLink& link : links) {
            const UiGraphBlock* source = link.source->ownerBlock;
            const UiGraphBlock* target = link.sink->ownerBlock;
            if (target == block && source != block && isPlaced(source)) {
                const ImRect neighbour = nodeRectOf(source);
                return ImVec2{neighbour.Max.x + gap, neighbour.Min.y};
            }
            if (source == block && target != block && isPlaced(target)) {
                const ImRect neighbour = nodeRectOf(target);
                return ImVec2{neighbour.Min.x - gap - size.x, neighbour.Min.y};
            }
        }
        return std::nullopt;
    };
    while (!unplaced.empty()) {
        const auto    beside                = std::ranges::find_if(unplaced, [&besideNeighbour](const UiGraphBlock* candidate) { return besideNeighbour(candidate).has_value(); }); // so a chain grows from its placed block, whatever the blocks' order
        UiGraphBlock* block                 = beside == unplaced.end() ? unplaced.front() : *beside;
        const auto    bounds                = boundingBox.value_or(FlowgraphEditor::kDefaultBoundingBox);
        const float   connectionLabelsWidth = components::uiControlConnectionLabelsWidth(UiGraphModel::uiControlledProperties(*block, parsedUiControlTargetMaps));
        ImVec2        position              = besideNeighbour(block).value_or(ImVec2{bounds.minX + connectionLabelsWidth, bounds.maxY + gap});
        const ImVec2  size                  = ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(block));
        for (bool moved = true; moved;) {
            moved = false;
            for (const UiGraphBlock* other : graphBlocks) {
                if (!isPlaced(other)) {
                    continue;
                }
                if (const ImRect occupied = nodeRectOf(other); occupied.Overlaps(ImRect(position - ImVec2{gap, gap}, position + size + ImVec2{gap, gap}))) {
                    position.y = occupied.Max.y + gap;
                    moved      = true;
                }
            }
        }
        ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(block), position);
        addBlockToBoundingBox(boundingBox, *block, position, connectionLabelsWidth);
        std::erase(unplaced, block);
    }
}

void drawPortTooltips(std::span<const UiGraphPort* const> ports, const FlowgraphEditor::NodeDrawResult& blockDrawResult, float anchorX, bool isInput) {
    const auto* anchors = blockDrawResult.portAnchors ? std::addressof(isInput ? blockDrawResult.portAnchors->inputs : blockDrawResult.portAnchors->outputs) : nullptr;
    for (std::size_t i = 0; i < ports.size(); ++i) {
        const std::optional<PortAnchor> anchor = anchors ? std::optional{PortAnchor{blockDrawResult.nodeTopLeft + (*anchors)[i].position, (*anchors)[i].direction}} : std::nullopt;
        const PinDrawInfo               info   = calculatePinDrawInfo(i, ports.size(), anchorX, blockDrawResult.nodeTopLeft.y, blockDrawResult.pinAreaHeight, isInput, anchor, blockDrawResult.mirrored());
        if (ImGui::IsMouseHoveringRect(info.topLeft, info.topLeft + info.size)) {
            setTooltipOnCanvas(std::format("{} ({})", ports[i]->portName, ports[i]->portType));
        }
    }
}

void drawUiControlConnectionTargetOutline(const UiGraphBlock& block, bool isDropTarget) {
    const auto& flowgraph = LookAndFeel::instance().flowgraph;
    outlineNode(block, LookAndFeel::instance().palette().flowgraph.uiControlPendingConnection, isDropTarget ? flowgraph.dropTargetOutlineThickness : flowgraph.highlightThickness);
}

[[nodiscard]] FlowgraphEditor::BoundingBox graphAndUiControlRegionBoundingBoxWithMargin(const std::optional<FlowgraphEditor::BoundingBox>& graphBoundingBox, const std::optional<ImRect>& uiControlRegionBounds) {
    constexpr static std::size_t kMarginPixels = 10;
    auto                         out           = graphBoundingBox.value_or(FlowgraphEditor::kDefaultBoundingBox);
    if (uiControlRegionBounds) {
        out.addRectangle(uiControlRegionBounds->Min, uiControlRegionBounds->GetSize());
    }
    out.minX -= kMarginPixels;
    out.minY -= kMarginPixels;
    out.maxX += kMarginPixels;
    out.maxY += kMarginPixels;
    return out;
}
} // namespace

bool FlowgraphEditor::GraphDrawContext::isPendingMultiSelectTarget(const UiGraphBlock& block) const { //
    return hoveredMultiSelectProperty && isPendingMultiSelectConnection(hoveredMultiSelectProperty->control, hoveredMultiSelectProperty->property, block);
}

bool FlowgraphEditor::GraphDrawContext::isCompatibleWithDragSource(const UiGraphBlock& candidate) const { //
    return uiControlDrag && UiGraphModel::doesBlockHaveACompatibleProperty(uiControlDrag->sourceControl, uiControlDrag->propertiesControlledBySource, candidate);
}

std::optional<components::PropertyConnectionIndicator> FlowgraphEditor::GraphDrawContext::pendingMultiSelectConnectionIndicator(const UiGraphBlock& block) const {
    if (!isPendingMultiSelectTarget(block)) {
        return std::nullopt;
    }
    return components::PropertyConnectionIndicator{
        .propertyName    = std::string(hoveredMultiSelectProperty->property),
        .blockName       = hoveredMultiSelectProperty->control.blockName,
        .blockUniqueName = hoveredMultiSelectProperty->control.blockUniqueName,
        .color           = LookAndFeel::getColorU32ImGui(LookAndFeel::instance().palette().flowgraph.uiControlPendingConnection),
        .isInteractive   = false,
    };
}

FlowgraphEditor::GraphDrawContext FlowgraphEditor::makeGraphDrawContext(std::span<UiGraphBlock* const> drawnBlocks, std::string_view graphPreviewHoveredTarget) {
    const auto hoveredMultiSelectProperty = [this]() -> std::optional<GraphDrawContext::HoveredMultiSelectProperty> {
        const std::optional<std::string_view> property = _uiControlMultiSelectPopup ? _uiControlMultiSelectPopup->hoveredProperty() : std::nullopt;
        const UiGraphBlock*                   control  = property ? _graphModel->recursiveFindBlockByUniqueName(_uiControlMultiSelectPopup->controlUniqueName()).block : nullptr;
        if (control == nullptr) {
            return std::nullopt;
        }
        return GraphDrawContext::HoveredMultiSelectProperty{.property = *property, .control = *control};
    };
    const auto uiControlDrag = [this, drawnBlocks]() -> std::optional<GraphDrawContext::UiControlDrag> {
        const UiGraphBlock* sourceControl = _blockDragConnect ? _graphModel->recursiveFindBlockByUniqueName(_blockDragConnect->sourceUniqueName()).block : nullptr;
        if (sourceControl == nullptr) {
            return std::nullopt;
        }
        auto controlled = _graphModel->resolveControlledProperties(*sourceControl);
        if (!controlled) {
            return std::nullopt;
        }
        return GraphDrawContext::UiControlDrag{
            .sourceControl                = *sourceControl,
            .propertiesControlledBySource = std::move(*controlled),
            .dropTarget                   = components::BlockDragConnectInteraction::blockUnderMouse(drawnBlocks), // canvas space mouse
        };
    };
    const auto signalPath = [this, drawnBlocks]() -> std::optional<std::set<const UiGraphBlock*>> {
        const bool          mayHover         = ImGui::GetIO().MouseSource != ImGuiMouseSource_TouchScreen && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        const UiGraphBlock* hoveredLastFrame = mayHover ? ax::NodeEditor::GetHoveredNode().AsPointer<UiGraphBlock>() : nullptr;
        const UiGraphBlock* hovered          = std::ranges::contains(drawnBlocks, hoveredLastFrame) ? hoveredLastFrame : nullptr;
        if (hovered != _hoveredBlock) {
            _hoveredBlock        = hovered;
            _hoveredSinceSeconds = ImGui::GetTime();
        }
        const bool hoveredLongEnough = hovered != nullptr && ImGui::GetTime() - _hoveredSinceSeconds >= static_cast<double>(ImGui::GetStyle().HoverDelayNormal);
        if (hovered != nullptr && !hoveredLongEnough) {
            globalFramePacer().requestFrame();
        }
        const auto links = canvasLinks(*rootBlock()) | std::views::transform([](const CanvasLink& link) { return std::pair<const UiGraphBlock*, const UiGraphBlock*>{link.source->ownerBlock, link.sink->ownerBlock}; }) | std::ranges::to<std::vector>();
        if (_filterBlock != nullptr) {
            return signalPathOf(*_filterBlock, links);
        }
        const UiGraphBlock* draggedGroup = _blockDrag && ImGui::IsMouseDragging(ImGuiMouseButton_Left) ? canvasNodeOf(_blockDrag->block, *rootBlock()) : nullptr;
        if (draggedGroup != nullptr && draggedGroup != _blockDrag->block && !isRegion(*draggedGroup)) {
            return graphOf(*draggedGroup).childBlocks | std::views::transform([](const auto& member) { return member.get(); }) | std::ranges::to<std::set<const UiGraphBlock*>>();
        }
        if (!hoveredLongEnough) {
            return std::nullopt;
        }
        auto hoveredPath = signalPathOf(*hovered, links);
        return hoveredPath.size() > 1UZ ? std::optional(std::move(hoveredPath)) : std::nullopt;
    };
    return GraphDrawContext{
        .graphPreviewHoveredTarget  = graphPreviewHoveredTarget,
        .hoveredMultiSelectProperty = hoveredMultiSelectProperty(),
        .uiControlDrag              = uiControlDrag(),
        .signalPath                 = signalPath(),
    };
}

void FlowgraphEditor::restoreStoredNodePositions(std::span<UiGraphBlock* const> graphBlocks) {
    float slideRemaining = 0.f;
    if (_slide) {
        slideRemaining = 1.f - static_cast<float>(ImGui::GetTime() - _slide->startedAtSeconds) / LookAndFeel::instance().flowgraph.makeRoomSeconds;
        if (slideRemaining <= 0.f) {
            _slide.reset();
        }
        globalFramePacer().requestFrame();
    }
    for (const auto& block : graphBlocks) {
        if (block->storedXY) {
            const ImVec2 offset = _slide ? _slide->offsets[canvasNodeOf(block, *rootBlock())->blockUniqueName] * slideRemaining * slideRemaining : ImVec2{}; // slowing down
            ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(block), ImVec2{block->storedXY->x, block->storedXY->y} + offset);
        }
    }
    if (_firstDraw && !graphBlocks.empty() && _relayout == Relayout::Idle) {
        _relayout = std::ranges::any_of(graphBlocks, [](const UiGraphBlock* block) { return block->storedXY.has_value(); }) ? Relayout::CheckingStored : Relayout::Measuring;
    }
    if (!graphBlocks.empty()) {
        _firstDraw = false;
    }
}

void FlowgraphEditor::drawGraphBlock(UiGraphBlock& block, const UiGraphModel::ControlledPropertyMap& controlledProperties, const GraphDrawContext& context) {
    const auto blockId     = ax::NodeEditor::NodeId(&block);
    const auto inputPorts  = orderedInputPorts(block);
    const auto outputPorts = displayedPorts(block, block.outputPorts(), *rootBlock());

    const float       originalAlpha = std::exchange(ImGui::GetStyle().Alpha, context.isFilteredOut(block) ? LookAndFeel::instance().flowgraph.filteredOutBlockAlpha : ImGui::GetStyle().Alpha);
    gr::on_scope_exit restoreStyle  = [&] { ImGui::GetStyle().Alpha = originalAlpha; };

    const auto blockDrawResult = this->drawNode(block, controlledProperties, inputPorts, outputPorts, context.pendingMultiSelectConnectionIndicator(block));
    drawDescriptionTooltip(block, blockDrawResult.glyph);
    const ImRect nodeRect  = canvasRectOfNode(blockId); // of this frame, the node has ended
    const ImVec2 blockSize = nodeRect.GetSize();
    _measuredNodeSizes.insert_or_assign(block.blockUniqueName, blockSize);

    const UiGraphBlock* failed      = blockOrDescendantWithError(block);
    const ImVec4&       errorColour = LookAndFeel::instance().palette().notification.error;
    if (failed) {
        drawAlarmRings(nodeRect, LookAndFeel::instance().flowgraph.nodeRounding, failed->errorSinceSeconds);
    }
    if (hasShapedOutline(block)) {
        const Palette& palette     = LookAndFeel::instance().palette();
        const ImVec4   resting     = runningDeviceColour(block, blockComputeDomain(block)).value_or(ax::NodeEditor::GetStyle().Colors[ax::NodeEditor::StyleColor_NodeBorder]);
        const ImVec4   interactive = ax::NodeEditor::IsNodeSelected(blockId) ? palette.flowgraph.nodeBorderSelected : (ax::NodeEditor::GetHoveredNode() == blockId ? palette.flowgraph.nodeBorderHovered : resting);
        const ImVec4   border      = failed ? errorColour : interactive;
        const float    borderWidth = failed ? LookAndFeel::instance().flowgraph.highlightThickness : highlightedBorderWidth(blockId, ax::NodeEditor::GetStyle().NodeBorderWidth);
        if (ownOutlineOf(block) != nullptr) {
            drawOwnBlockOutline(*ax::NodeEditor::GetNodeBackgroundDrawList(blockId), block.iconOutlineSvg, nodeRect, ImGui::ColorConvertFloat4ToU32(border), blockDrawResult.orientation);
        } else {
            drawBlockShape(*ax::NodeEditor::GetNodeBackgroundDrawList(blockId), nodeRect, block.iconShape, ImGui::GetColorU32(palette.flowgraph.nodeBackground), ImGui::ColorConvertFloat4ToU32(border), borderWidth, LookAndFeel::instance().flowgraph.nodeRounding, blockDrawResult.orientation);
        }
    } else {
        drawNodeOutline(blockId, NodeOutline{
                                     .deviceColor                      = runningDeviceColour(block, blockComputeDomain(block)),
                                     .isGroup                          = isGroup(block),
                                     .inputPortRects                   = blockDrawResult.orientation == flowgraph_layout::Orientation::leftToRight ? blockDrawResult.inputPortRects : std::span<const ImRect>{},
                                     .outputPortRects                  = blockDrawResult.orientation == flowgraph_layout::Orientation::leftToRight ? blockDrawResult.outputPortRects : std::span<const ImRect>{},
                                     .incomingConnectionIndicatorsRect = blockDrawResult.incomingConnectionIndicatorsRect,
                                 });
        drawNodeHighlightFrame(blockId, nodeRect);
        if (failed) {
            outlineNode(block, errorColour, LookAndFeel::instance().flowgraph.highlightThickness);
        }
    }
    if (isGlyphOnly(block) && ax::NodeEditor::GetHoveredNode() == blockId) {
        setTooltipOnCanvas(withoutNamespaceQualifiers(block.blockName));
    }
    if (failed && ax::NodeEditor::GetHoveredNode() == blockId) {
        setTooltipOnCanvas(failed->errorText);
    }

    const bool graphPreviewHovered = !context.graphPreviewHoveredTarget.empty() && block.blockUniqueName == context.graphPreviewHoveredTarget;
    if (graphPreviewHovered) {
        drawGraphPreviewPortHighlight(block); // before the ports, so that it shows behind them
    }

    // pins drawn after the node ends: drawn inside, they would grow the node, which places the output pins, so it would grow every frame
    ImGui::SetCursorScreenPos(blockDrawResult.topLeft);
    const float leftX  = blockDrawResult.topLeft.x;
    const float rightX = blockDrawResult.topLeft.x + blockSize.x;
    drawPortTooltips(inputPorts, blockDrawResult, blockDrawResult.mirrored() ? rightX : leftX, true);
    drawPortTooltips(outputPorts, blockDrawResult, blockDrawResult.mirrored() ? leftX : rightX, false);

    if (context.isPendingMultiSelectTarget(block) || context.isCompatibleWithDragSource(block)) {
        drawUiControlConnectionTargetOutline(block, context.isUiControlDropTarget(block));
    }

    if (graphPreviewHovered) {
        drawGraphPreviewTargetHighlight(block);
    }
}

bool FlowgraphEditor::applyRequestedNodeLayout(UiGraphBlock& rootBlock, flowgraph_layout::Flow flow) {
    const ImVec2 canvasSize    = ax::NodeEditor::GetScreenSize();
    const bool   canvasResized = canvasSize.x != _lastCanvasSize.x || canvasSize.y != _lastCanvasSize.y;
    _lastCanvasSize            = canvasSize;

    using enum Relayout;
    if (_ownsLayout && (_relayout == Idle || _relayout == Fitted) && flow != _laidOutFlow) {
        _relayout        = Measuring;
        _keepLayoutOrder = false;
    }
    switch (_relayout) {
    case Idle: break;
    case Measuring:
    case CheckingStored:
        if (!isEveryNodeMeasured(rootBlock, true) && _measuringFrames++ < kMaximumMeasuringFrames) {
            globalFramePacer().requestFrame();
            break;
        }
        _measuringFrames = 0UZ;
        if (_relayout == CheckingStored && !anyNodesOverlap(nodeBlocks(rootBlock, showUiControlBlocks))) {
            _relayout = _editorLevel > 0 ? Fitting : Idle; // entered, the group's frame and port labels come into view
            break;
        }
        sortNodes(&rootBlock, flow);
        _relayout = Fitting;
        break;
    case Fitting:
        if (_slide) {
            break;
        }
        fitIntoView(rootBlock);
        _keepViewIfShown = false;
        _relayout        = Fitted;
        break;
    case Fitted: _relayout = canvasResized ? Fitting : Idle; break;
    }
    return canvasResized;
}

void FlowgraphEditor::applyFocusBlockRequest(bool canvasResized) {
    const bool viewCanStillMove = canvasResized || _firstDraw || _relayout != Relayout::Idle;
    if (!_focusBlockRequest || viewCanStillMove) {
        return;
    }
    if (auto* focusBlock = _graphModel->recursiveFindBlockByUniqueName(*_focusBlockRequest).block) {
        const auto focusNodeSize = ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(focusBlock));
        if (focusNodeSize.x > 0.f && focusNodeSize.y > 0.f) {
            if (!_focusedNodeSize || _focusedNodeSize->x != focusNodeSize.x || _focusedNodeSize->y != focusNodeSize.y) {
                focusOnBlockWithDefaultZoomLevel(*focusBlock);
                _focusedNodeSize = focusNodeSize;
                return;
            }
            if (std::abs(imw::node_editor::toEditorContextInternal(_editorPtr)->GetViewRect().GetWidth() - ax::NodeEditor::GetScreenSize().x) > 1.f) {
                return;
            }
        } else {
            assert(focusNodeSize.x <= 0.f && focusNodeSize.y <= 0.f && "expected UI control blocks to be drawn in every editor or subgraph, so Jump to Control action can always work");
        }
    }
    _focusBlockRequest.reset();
    _focusedNodeSize.reset();
}

const FlowgraphEditor::RoutedLinks& FlowgraphEditor::routeLinks(std::span<const CanvasLink> canvasLinks, std::span<UiGraphBlock* const> drawnBlocks) {
    const LookAndFeel::Flowgraph& flowgraph = LookAndFeel::instance().flowgraph;
    if (flowgraph.linkStyle == LinkStyle::Curved) {
        _routedLinks = RoutedLinks{.routes = std::vector<link_routing::Route>(canvasLinks.size())};
        return *_routedLinks;
    }
    const auto endOf = [this](const UiGraphPort* port) {
        const auto pivot     = _pinPivots.find(port);
        const auto direction = _pinDirections.find(port);
        return pivot == _pinPivots.end() || direction == _pinDirections.end() ? std::nullopt : std::optional(link_routing::End{.at = {pivot->second.x, pivot->second.y}, .direction = {direction->second.x, direction->second.y}});
    };
    std::unordered_map<const UiGraphPort*, std::size_t>  groups;
    const auto                                           links           = canvasLinks | std::views::transform([&](const CanvasLink& link) {
        const auto source = endOf(link.source);
        const auto target = endOf(link.sink);
        return link_routing::Link{.source = source.value_or(link_routing::End{}), .target = target.value_or(link_routing::End{}), .group = groups.try_emplace(link.source, groups.size()).first->second, .curved = !source || !target || isEventDataType(link.source->portType)};
    }) | std::ranges::to<std::vector>();
    const auto                                           isDragged       = [this](const UiGraphBlock* block) { return _blockDrag && _blockDrag->block == block; }; // a link runs under it, to take the block on a drop
    const auto                                           blocks          = drawnBlocks | std::views::filter(std::not_fn(isDragged)) | std::views::transform([this](const UiGraphBlock* block) {
        const ImRect rect = nodeRectInCanvas(*block);
        return link_routing::Box{.min = {rect.Min.x, rect.Min.y}, .max = {rect.Max.x, rect.Max.y}};
    }) | std::ranges::to<std::vector>();
    const auto                                           style           = flowgraph.linkStyle == LinkStyle::Angled ? link_routing::Style::angled : link_routing::Style::automatic;
    const auto                                           options         = link_routing::Options{.stub = flowgraph.angledLinkStub, .separation = 2.f * flowgraph.linkThickness, .hopRadius = flowgraph.angledLinkHopRadius};
    const auto                                           isLinksExpanded = [](const UiGraphBlock& block) { return gr::getProperty<bool>(block.blockSettings, "ui_constraints", kLinksExpandedUiConstraintsKey).value_or(false); };
    const auto                                           signalCountOf   = [&](std::span<const std::size_t> indices) { return (indices | std::views::transform([&](std::size_t index) { return canvasLinks[index].source; }) | std::ranges::to<std::set>()).size(); };
    std::unordered_map<const UiGraphBlock*, std::size_t> blockIds;
    const auto                                           idOf     = [&blockIds](const UiGraphBlock* block) { return blockIds.try_emplace(block, blockIds.size()).first->second; };
    const auto                                           busLinks = std::views::zip(canvasLinks, links) | std::views::transform([&](const auto& canvasAndRouted) {
        const auto& [link, routed] = canvasAndRouted;
        const bool isBranchOfHead  = isBranchPort(*link.source) && link.source->ownerBlock->parentBlock != nullptr && regionHead(*link.source->ownerBlock->parentBlock) == link.source->ownerBlock;
        return link_routing::BusLink{.signal = routed.group, .sourceBlock = idOf(link.source->ownerBlock), .targetBlock = idOf(link.sink->ownerBlock), .direction = routed.source.direction, .valueType = link.source->portType, .portName = link.source->portName, .isMergeable = !routed.curved && !isBranchOfHead};
    }) | std::ranges::to<std::vector>();
    std::vector<std::vector<std::size_t>>                candidates;
    std::vector<std::vector<std::size_t>>                expanded;
    for (auto& indices : link_routing::busCandidates(busLinks)) {
        (isLinksExpanded(*canvasLinks[indices.front()].source->ownerBlock) ? expanded : candidates).push_back(std::move(indices));
    }
    if (_routedLinks && std::tie(_routedLinks->links, _routedLinks->blocks, _routedLinks->style, _routedLinks->options, _routedLinks->busCandidates) == std::tie(links, blocks, style, options, candidates)) {
        return *_routedLinks;
    }
    const auto jointOf = [&](std::span<const std::size_t> indices) { // one stub off the ports' middle, in their direction
        const link_routing::End& first  = links[indices.front()].source;
        const auto               middle = std::ranges::fold_left(indices, link_routing::Point{}, [&](link_routing::Point sum, std::size_t index) { return link_routing::Point{sum.x + links[index].source.at.x, sum.y + links[index].source.at.y}; });
        const float              count  = static_cast<float>(indices.size());
        const bool               isSide = first.direction.x != 0.f;
        return link_routing::Point{isSide ? first.at.x + options.stub * first.direction.x : middle.x / count, isSide ? middle.y / count : first.at.y + options.stub * first.direction.y};
    };
    const auto routedAsBuses = [&](std::span<const std::vector<std::size_t>> buses) {
        auto merged = links;
        for (const auto& [bus, indices] : std::views::zip(std::views::iota(0UZ), buses)) {
            for (std::size_t index : indices) {
                merged[index].source.at = jointOf(indices);
                merged[index].group     = links.size() + bus;
            }
        }
        return link_routing::route(merged, blocks, style, options);
    };
    const auto           trial    = routedAsBuses(candidates);
    const auto           kept     = link_routing::busesRunningTogether(candidates, busLinks, trial, options);
    auto                 routes   = kept == candidates ? trial : routedAsBuses(kept);
    const auto           toCanvas = [](link_routing::Point point) { return ImVec2{point.x, point.y}; };
    std::vector<LinkBus> buses;
    for (const auto& indices : kept) {
        const auto paths      = indices | std::views::transform([&](std::size_t index) { return routes[index].corners; }) | std::ranges::to<std::vector>();
        const auto trunk      = link_routing::sharedPrefix(paths) | std::views::transform(toCanvas) | std::ranges::to<std::vector>();
        const bool isSideways = links[indices.front()].source.direction.x != 0.f;
        buses.push_back({.links = indices, .trunk = trunk, .mark = trunk.size() >= 2UZ ? midwayAlongLongestRun(trunk, isSideways) : toCanvas(jointOf(indices)), .signalCount = signalCountOf(indices)});
    }
    for (const auto& indices : expanded) {
        buses.push_back({.links = indices, .mark = toCanvas(jointOf(indices)), .signalCount = signalCountOf(indices), .isExpanded = true});
    }
    _routedLinks = RoutedLinks{.links = links, .blocks = blocks, .style = style, .options = options, .busCandidates = std::move(candidates), .routes = std::move(routes), .buses = std::move(buses)};
    return *_routedLinks;
}

void FlowgraphEditor::drawEdges(std::span<const CanvasLink> links, std::span<UiGraphBlock* const> drawnBlocks, const GraphDrawContext& context) {
    _linkPaths.clear();
    _busPortsOfLink.clear();
    _perPassLinks.clear();
    const auto deviceColourOf = [this](const UiGraphPort* port) -> std::optional<ImVec4> {
        const auto found = _deviceColours.find(port->ownerBlock);
        return found == _deviceColours.end() ? std::nullopt : std::optional(found->second);
    };
    const auto laneColourOf = [](const CanvasLink& link) -> std::optional<ImVec4> { // a lane's result leaves in its lane's colour, also when drawn from the shown lane
        const UiGraphPort*  exported = link.edge->edgeSourcePort;
        const UiGraphBlock* head     = exported == nullptr || !isOpenRegion(*exported->ownerBlock) ? nullptr : regionHead(*exported->ownerBlock);
        const UiGraphPort*  member   = head == nullptr || regionKindOf(*head) != RegionKind::PerContext ? nullptr : memberPortOf(*exported);
        if (member == nullptr) {
            return std::nullopt;
        }
        const auto branches = branchesOf(*exported->ownerBlock);
        const auto lane     = std::ranges::find_if(branches, [member](const auto& branch) { return std::ranges::contains(branch, member->ownerBlock); });
        return lane == branches.end() ? std::nullopt : std::optional(laneHueOf(static_cast<std::size_t>(lane - branches.begin())));
    };
    const auto         isShown     = [](const CanvasLink& link) { return !link.source->ownerBlock->isHidden() && !link.sink->ownerBlock->isHidden(); };
    const auto         shown       = links | std::views::filter(isShown) | std::ranges::to<std::vector>();
    const RoutedLinks& routed      = routeLinks(shown, drawnBlocks);
    const auto         inMergedBus = [&routed](std::size_t index) { return std::ranges::any_of(routed.buses, [index](const LinkBus& bus) { return !bus.isExpanded && std::ranges::contains(bus.links, index); }); };
    const auto         drawBusMark = [](ImVec2 at, std::size_t count, const ImVec4& color) { // as in a circuit diagram: a stroke across, the count beside
        ImFont*     font  = LookAndFeel::instance().fontSmall();
        const float reach = .35f * font->LegacySize;
        ImGui::GetWindowDrawList()->AddLine(at + ImVec2{-reach, reach}, at + ImVec2{reach, -reach}, ImGui::GetColorU32(color), 1.5f * LookAndFeel::instance().flowgraph.linkThickness);
        ImGui::GetWindowDrawList()->AddText(font, font->LegacySize, at + ImVec2{.5f * reach, -reach - font->LegacySize}, ImGui::GetColorU32(color), std::to_string(count).c_str());
    };
    std::vector<ImVec4> linkColours(shown.size());
    for (const auto& [index, link, route] : std::views::zip(std::views::iota(0UZ), shown, routed.routes)) {
        const bool   isEventLink    = isEventDataType(link.source->portType);
        const bool   isFilteredOut  = context.isFilteredOut(*link.source->ownerBlock) || context.isFilteredOut(*link.sink->ownerBlock);
        const ImVec4 ownColor       = laneColourOf(link).or_else([&] { return deviceColourOf(link.source); }).or_else([&] { return deviceColourOf(link.sink); }).value_or(LookAndFeel::instance().palette().flowgraph.hostLink);
        const ImVec4 color          = isFilteredOut ? ImVec4{ownColor.x, ownColor.y, ownColor.z, ownColor.w * LookAndFeel::instance().flowgraph.filteredOutBlockAlpha} : ownColor;
        linkColours[index]          = color;
        const UiGraphPort& headSide = isReturnIntoRegionHead(*link.sink) ? *link.sink : *link.source;
        const std::size_t  nStacked = showsBranchesInRows(headSide.ownerBlock->parentBlock) ? 1UZ : stackedBranchCount(headSide);
        ax::NodeEditor::Link(ax::NodeEditor::LinkId(link.edge), ax::NodeEditor::PinId(link.source), ax::NodeEditor::PinId(link.sink), isEventLink ? ImVec4{} : color, LookAndFeel::instance().flowgraph.linkThickness * (nStacked > 1UZ ? 2.5f : 1.f));
        const auto start = _pinPivots.find(link.source);
        const auto end   = _pinPivots.find(link.sink);
        if (isReturnIntoRegionHead(*link.sink) && start != _pinPivots.end() && end != _pinPivots.end()) { // right of every branch, below them, left of the head: free by the region's layout
            const UiGraphBlock* head     = link.sink->ownerBlock;
            const float         headLeft = nodeRectInCanvas(*head).Min.x;
            const auto          drawn    = _groupContents.find(head->parentBlock->blockUniqueName);
            ImRect              content  = drawn == _groupContents.end() ? nodeRectInCanvas(*head) : drawn->second;
            if (drawn == _groupContents.end()) { // an entered region draws no frame
                for (const auto& member : head->parentBlock->childBlocks | std::views::filter([](const auto& member) { return !member->isHidden(); })) {
                    content.Add(nodeRectInCanvas(*member));
                }
            }
            const auto&       flowgraph = LookAndFeel::instance().flowgraph;
            const auto        rows      = branchRowsOf(*head->parentBlock);
            const auto        row       = std::ranges::find_if(rows, [&](const auto& candidate) { return std::ranges::contains(candidate, link.sink->subIndex.value_or(0UZ)); });
            const std::size_t slot      = drawn == _groupContents.end() || row == rows.end() ? link.sink->subIndex.value_or(0UZ) : static_cast<std::size_t>(row - rows.begin()); // the drawn row's
            const float       offset    = flowgraph.angledLinkStub + 3.f * flowgraph.linkThickness * static_cast<float>(slot);
            const ImVec2      from      = start->second;
            const ImVec2      to        = end->second;
            const std::array  points{from, ImVec2{content.Max.x + offset, from.y}, ImVec2{content.Max.x + offset, content.Max.y + offset}, ImVec2{headLeft - offset, content.Max.y + offset}, ImVec2{headLeft - offset, to.y}, to};
            ax::NodeEditor::LinkPath(ax::NodeEditor::LinkId(link.edge), points.data(), static_cast<int>(points.size()));
            _linkPaths[link.edge] = std::vector(points.begin(), points.end());
        } else if (!route.drawn.empty()) {
            auto points = route.drawn | std::views::transform([](link_routing::Point point) { return ImVec2{point.x, point.y}; }) | std::ranges::to<std::vector>();
            if (inMergedBus(index) && start != _pinPivots.end()) { // from its port into the joint
                points.insert(points.begin(), start->second);
            }
            ax::NodeEditor::LinkPath(ax::NodeEditor::LinkId(link.edge), points.data(), static_cast<int>(points.size()));
            _linkPaths[link.edge] = std::move(points);
        } else if (start != _pinPivots.end() && end != _pinPivots.end()) {
            const auto* drawnLink = imw::node_editor::toEditorContextInternal(_editorPtr)->FindLink(ax::NodeEditor::LinkId(link.edge));
            if (drawnLink == nullptr || ImLengthSqr(drawnLink->GetCurve().P0 - start->second) > 1.f) { // its curve follows a frame late
                _linkPaths[link.edge] = {start->second, end->second};
            } else {
                constexpr int kCurveSamples = 16;
                const auto    curve         = drawnLink->GetCurve();
                _linkPaths[link.edge]       = std::views::iota(0, kCurveSamples + 1) | std::views::transform([&curve](int i) { return ImCubicBezierSample(curve, static_cast<float>(i) / kCurveSamples); }) | std::ranges::to<std::vector>();
            }
        }
        if (const auto path = _linkPaths.find(link.edge); nStacked > 1UZ && path != _linkPaths.end() && path->second.size() >= 2UZ) {
            drawBusMark(midwayAlongLongestRun(path->second, true), nStacked, color);
        }
        if (isEventLink && start != _pinPivots.end() && end != _pinPivots.end()) {
            drawDashedLink(ImGui::GetWindowDrawList(), start->second, end->second, ImGui::GetColorU32(color));
        }
        const UiGraphBlock* sinkRegion = link.sink->ownerBlock->parentBlock;
        const bool          intoBody   = isRegionMember(*link.sink->ownerBlock) && link.source->ownerBlock->parentBlock != sinkRegion && regionHead(*sinkRegion) != link.sink->ownerBlock;
        const bool          perPass    = intoBody && regionKindOf(*regionHead(*sinkRegion)) == RegionKind::Loop;
        if (perPass) {
            _perPassLinks.insert(link.edge);
        }
    }
    for (const LinkBus& bus : routed.buses) {
        UiGraphBlock* source = shown[bus.links.front()].source->ownerBlock;
        if (!bus.isExpanded) {
            const auto ports = bus.links | std::views::transform([&](std::size_t index) { return shown[index].source->portName; }) | std::ranges::to<std::set>() | std::ranges::to<std::vector>();
            for (std::size_t index : bus.links) {
                _busPortsOfLink.insert_or_assign(shown[index].edge, ports);
            }
        }
        const bool   hasTrunk = !bus.isExpanded && bus.trunk.size() >= 2UZ;
        const ImVec2 at       = bus.mark;
        const ImVec4 colour   = linkColours[bus.links.front()];
        if (hasTrunk) {
            ImGui::GetWindowDrawList()->AddPolyline(bus.trunk.data(), static_cast<int>(bus.trunk.size()), ImGui::GetColorU32(colour), ImDrawFlags_None, 2.5f * LookAndFeel::instance().flowgraph.linkThickness);
        }
        drawBusMark(at, bus.signalCount, bus.isExpanded ? ImVec4{colour.x, colour.y, colour.z, .5f * colour.w} : colour);
        const float reach     = LookAndFeel::instance().fontSmall()->LegacySize;
        const bool  isHovered = ImLengthSqr(ImGui::GetMousePos() - at) < reach * reach && ax::NodeEditor::GetHoveredPin().Get() == 0 && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem); // the canvas holds the active item while pressed
        if (isHovered) {
            setTooltip("%s", bus.isExpanded ? std::format("click to draw these {} signals as one bus", bus.signalCount).c_str() : std::format("{} signals as one bus: click to draw them apart", bus.signalCount).c_str());
        }
        if (isHovered && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left)) {
            source->setUiConstraint(kLinksExpandedUiConstraintsKey, gr::pmt::Value(!bus.isExpanded));
        }
        const auto linkIdOf = [&](std::size_t index) { return ax::NodeEditor::LinkId(shown[index].edge); };
        if (!bus.isExpanded && std::ranges::any_of(bus.links, [&](std::size_t index) { return ax::NodeEditor::IsLinkSelected(linkIdOf(index)); })) { // a bus is selected, and so deleted, as one
            for (std::size_t index : bus.links) {
                ax::NodeEditor::SelectLink(linkIdOf(index), true);
            }
        }
    }
}

void FlowgraphEditor::updateBoundingBoxExteriorHoverTime() {
    if (this->_wasHoveringBoundingBoxExteriorThisFrame) {
        if (this->_timeSpentHoveringBoundingBoxExterior < LookAndFeel::instance().flowgraph.exportAreaHoverFadeSeconds) {
            this->_timeSpentHoveringBoundingBoxExterior += ImGui::GetIO().DeltaTime;
        }
    } else if (this->_timeSpentHoveringBoundingBoxExterior > 0) {
        this->_timeSpentHoveringBoundingBoxExterior -= ImGui::GetIO().DeltaTime;
    }
}

[[nodiscard]] UiGraphPort* shownInStack(UiGraphPort* port) { // a port of a block of a hidden tab is drawn on the same block of the shown tab
    UiGraphBlock* region = port == nullptr ? nullptr : port->ownerBlock->parentBlock;
    if (region == nullptr || !stackedAwayMembers(*region).contains(port->ownerBlock)) {
        return port;
    }
    const auto branches = branchesOf(*region);
    for (const auto& stack : branchStacksOf(*region)) {
        for (const std::size_t branch : stack) {
            const auto place = std::ranges::find(branches[branch], port->ownerBlock);
            if (place == branches[branch].end()) {
                continue;
            }
            UiGraphBlock* shown = region->findBlockByUniqueName(branches[shownBranchOf(*region, stack)][static_cast<std::size_t>(place - branches[branch].begin())]->blockUniqueName);
            auto&         ports = port->portDirection == gr::PortDirection::INPUT ? shown->_inputPorts : shown->_outputPorts;
            const auto    same  = std::ranges::find(ports, port->portName, &UiGraphPort::portName);
            return same == ports.end() ? port : std::addressof(*same);
        }
    }
    return port;
}

std::vector<CanvasLink> canvasLinks(const UiGraphBlock& root) {
    const auto              canvasPortOf = [](UiGraphPort* port) { return isOpenGroup(*port->ownerBlock) ? shownInStack(memberPortOf(*port)) : port; };
    std::vector<CanvasLink> links;
    for (const UiGraphEdge& edge : root.childEdges) {
        UiGraphPort* const source = edge.edgeSourcePort == nullptr ? nullptr : canvasPortOf(edge.edgeSourcePort);
        UiGraphPort* const sink   = edge.edgeDestinationPort == nullptr ? nullptr : canvasPortOf(edge.edgeDestinationPort);
        if (source != nullptr && sink != nullptr) {
            links.push_back({.edge = &edge, .source = source, .sink = sink});
        }
    }
    for (const auto& group : root.childBlocks | std::views::filter([](const auto& child) { return isOpenGroup(*child); })) {
        const auto away = stackedAwayMembers(*group);
        for (const UiGraphEdge& edge : graphOf(*group).childEdges) {
            if (edge.edgeSourcePort != nullptr && edge.edgeDestinationPort != nullptr && !away.contains(edge.edgeSourcePort->ownerBlock) && !away.contains(edge.edgeDestinationPort->ownerBlock)) {
                links.push_back({.edge = &edge, .source = edge.edgeSourcePort, .sink = edge.edgeDestinationPort});
            }
        }
    }
    return links;
}

void FlowgraphEditor::advancePendingEdits() {
    constexpr auto kFlowgraphFileTimeout = std::chrono::seconds(5);
    using enum PendingFlowgraphEdit::State;
    if (_pendingFlowgraphEdit && _pendingFlowgraphEdit->state == AwaitingFile && _graphModel->localFlowgraphGrc.empty() && std::chrono::steady_clock::now() - _pendingFlowgraphEdit->requested > kFlowgraphFileTimeout) {
        if (const std::optional<std::string> snapshot = std::exchange(_pendingFlowgraphEdit, std::nullopt)->fileIfUnanswered) {
            undo->reset();
            requestApplyGraph(*snapshot);
        } else {
            components::Notification::warning("The running graph's file did not arrive: the edit is dropped.");
        }
    }
    if (_linksOnArrival) {
        if (const UiGraphBlock* added = _graphModel->recursiveFindBlockByName(_linksOnArrival->edit.added->name).block) {
            sendLinkSteps(std::exchange(_linksOnArrival, std::nullopt)->edit, added->blockUniqueName);
        } else if (std::chrono::steady_clock::now() - _linksOnArrival->requested > kFlowgraphFileTimeout) {
            components::Notification::warning(std::format("'{}' did not appear: it stays unlinked.", _linksOnArrival->edit.added->name));
            _linksOnArrival.reset();
        }
    }
    if (_pendingFlowgraphEdit && _pendingFlowgraphEdit->state == AwaitingFile && !_graphModel->localFlowgraphGrc.empty()) {
        auto flowGraph = gr::pmt::yaml::deserialize(_graphModel->localFlowgraphGrc);
        if (!flowGraph) {
            components::Notification::warning(flowGraph.error().message);
            _pendingFlowgraphEdit.reset();
        } else {
            _pendingFlowgraphEdit->blocksWithContexts   = blocksWithStoredContexts(*flowGraph);
            _pendingFlowgraphEdit->file                 = std::move(*flowGraph);
            _pendingFlowgraphEdit->state                = AwaitingDefaults;
            _pendingFlowgraphEdit->defaultsAskedSeconds = ImGui::GetTime();
            for (const std::string& uniqueName : _pendingFlowgraphEdit->blocksWithContexts) {
                if (UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block) {
                    block->storedSettings.erase("");
                    block->getStoredSettings("");
                    block->getActiveContext();
                }
            }
        }
    }
    if (_pendingFlowgraphEdit && _pendingFlowgraphEdit->state == AwaitingDefaults) {
        constexpr double kDefaultsTimeoutSeconds = 5.;
        const double     asked                   = _pendingFlowgraphEdit->defaultsAskedSeconds;
        const auto       answered                = [&](const std::string& uniqueName) {
            const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block;
            if (block == nullptr) {
                return true;
            }
            const auto defaults = block->storedSettings.find("");
            return block->activeContextReadSeconds >= asked && defaults != block->storedSettings.end() && defaults->second.settings.has_value();
        };
        const bool allAnswered = std::ranges::all_of(_pendingFlowgraphEdit->blocksWithContexts, answered);
        if (allAnswered || ImGui::GetTime() - asked > kDefaultsTimeoutSeconds) {
            PendingFlowgraphEdit                                 pending   = *std::exchange(_pendingFlowgraphEdit, std::nullopt);
            gr::property_map&                                    flowGraph = pending.file;
            std::map<std::string, gr::property_map, std::less<>> defaultsByUniqueName;
            std::map<BlockPath, std::string>                     applyingContexts;
            for (const std::string& uniqueName : pending.blocksWithContexts) {
                const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block;
                if (block == nullptr || block->activeContext.context.empty() || !answered(uniqueName)) {
                    continue;
                }
                defaultsByUniqueName.emplace(uniqueName, *block->storedSettings.at("").settings);
                applyingContexts.emplace(blockPathOf(*block), block->activeContext.context);
            }
            if (!allAnswered) {
                components::Notification::warning("Some blocks did not send their default context's values in time: they restart with the values of the context that applied.");
            }
            withDefaultContextValues(flowGraph, defaultsByUniqueName);
            const std::string before = [&] { // a dragged block's undo puts it where its drag started
                UiGraphBlock* moved = pending.undonePosition ? _graphModel->recursiveFindBlockByUniqueName(pending.undonePosition->first).block : nullptr;
                if (moved == nullptr) {
                    return gr::pmt::yaml::serialize(flowGraph);
                }
                gr::property_map undone  = flowGraph;
                const auto       dropped = std::exchange(moved->storedXY, pending.undonePosition->second);
                _graphModel->saveUiConstraints(undone);
                moved->storedXY = dropped;
                return gr::pmt::yaml::serialize(undone);
            }();
            const std::expected<FlowgraphChange, std::string> change = pending.edit(flowGraph);
            if (!change) {
                components::Notification::warning(change.error());
            } else if (*change != FlowgraphChange::None) {
                *undo = FlowgraphUndo{.label = pending.undoLabel, .flowGraph = before};
                if (*change == FlowgraphChange::ApplyFile) {
                    *contextsToActivate          = std::move(applyingContexts);
                    const auto forgetUnconfirmed = [](this const auto& self, UiGraphBlock& block) -> void { // the applied file holds the editor's intent
                        block.unconfirmedUiConstraints.reset();
                        std::ranges::for_each(block.childBlocks, [&self](const auto& child) { self(*child); });
                    };
                    forgetUnconfirmed(_graphModel->rootBlock);
                    requestApplyGraph(gr::pmt::yaml::serialize(flowGraph));
                }
            }
        }
    }
    if (_paste == PasteState::Wanted && !_pendingFlowgraphEdit) {
        clipboard::requestPaste();
        _paste = PasteState::Reading;
    }
    if (_paste == PasteState::Reading) {
        if (const std::optional<std::string> pasted = clipboard::takePasted()) {
            _paste            = PasteState::Idle;
            const auto copied = gr::pmt::yaml::deserialize(*pasted);
            const auto place  = pastePlace();
            if (pasted->empty()) {
                components::Notification::warning("The clipboard is empty, or the browser refused to read it.");
            } else if (!copied) {
                components::Notification::warning("The clipboard holds no copied blocks.");
            } else if (!place) {
                components::Notification::warning(place.error());
            } else {
                editFlowgraph("Undo paste", [this, copied = *copied, place = *place](gr::property_map& flowGraph) { return withPasted(flowGraph, place, copied, _graphModel->knownBlockTypes).transform(asFileToApply); });
            }
        }
    }
}

FlowgraphEditor::DrawGraphResult FlowgraphEditor::drawGraph(const ImVec2& size, std::string_view graphPreviewHoveredTarget) {
    auto* rootBlock = this->rootBlock();
    if (!rootBlock) {
        return {};
    }

    advancePendingEdits();

    _deviceColours.clear();

    const bool                       isMeasuring   = _relayout == Relayout::Measuring || _relayout == Relayout::CheckingStored || _openingGroup;
    const std::vector<UiGraphBlock*> graphBlocks   = nodeBlocks(*rootBlock, showUiControlBlocks, isMeasuring); // a hidden tab's blocks too, to keep room for the largest
    const std::vector<UiGraphBlock*> controlBlocks = showUiControlBlocks ? uiControlBlocks(*_graphModel) : std::vector<UiGraphBlock*>{};
    const auto                       structure     = layoutStructureOf(graphBlocks, *rootBlock);
    if (_ownsLayout && _relayout == Relayout::Idle && structure != _layoutStructure) {
        _relayout        = Relayout::Measuring;
        _keepLayoutOrder = true;
    }
    const auto parsedUiControlTargetMaps = _graphModel->parseAllUiControlTargetMaps();

    makeCurrent();
    if (_relayout == Relayout::Idle && structure != _orientationStructure && isEveryNodeMeasured(*rootBlock)) {
        const auto drawn = graphBlocks | std::views::transform([](const UiGraphBlock* block) { return storedPositionOf(*block); }) | std::ranges::to<std::vector>();
        rememberOrientations(graphBlocks, *rootBlock, layOut(graphBlocks, *rootBlock, std::nullopt, {}, drawn).second); // placed by hand or stored, turned as the placement runs
    }
    dropReferencesToDeletedBlocks();
    _pinPivots.clear();
    _pinDirections.clear();
    _laneButtons.clear();
    _laneFrames.clear();
    _groupContents.clear();

    std::vector<UiGraphBlock*> drawnBlocks = graphBlocks;
    drawnBlocks.insert(drawnBlocks.end(), controlBlocks.cbegin(), controlBlocks.cend());

    restoreStoredNodePositions(graphBlocks);

    // NodeEditor applies dragging when its Editor scope ends.
    gr::on_scope_exit capturePositions = [&] {
        if (_slide) {
            return;
        }
        for (const auto& block : graphBlocks) {
            const auto position = ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(block));
            if (_relayout == Relayout::Idle && block->storedXY && (block->storedXY->x != position.x || block->storedXY->y != position.y)) {
                _ownsLayout = false;
                _placesWithGroupsClosed.erase(block->blockUniqueName);
            }
            block->storedXY = UiGraphBlock::StoredXY{position.x, position.y};
        }
        for (const auto& group : rootBlock->childBlocks | std::views::filter([](const auto& child) { return isOpenGroup(*child); })) {
            const ImVec2 frameAt = ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(group.get()));
            if (_relayout == Relayout::Idle && !_openingGroup && (!group->storedXY || group->storedXY->x != frameAt.x || group->storedXY->y != frameAt.y)) {
                _placesWithGroupsClosed.erase(group->blockUniqueName);
                group->storedXY = UiGraphBlock::StoredXY{frameAt.x, frameAt.y};
            }
            const auto away = stackedAwayMembers(*group); // a hidden tab's blocks stand where the shown tab's do
            for (const auto& member : graphOf(*group).childBlocks | std::views::filter([&away](const auto& candidate) { return candidate->storedXY && !away.contains(candidate.get()); })) {
                for (UiGraphBlock* twin : stackTwinsOf(*member)) {
                    twin->storedXY = member->storedXY;
                }
            }
        }
    };
    const int                              nHiddenBorderColours = LookAndFeel::instance().flowgraph.canvasBorder ? 0 : 2;
    gr::on_scope_exit                      showBorderAgain      = [nHiddenBorderColours] { ImGui::PopStyleColor(nHiddenBorderColours); };
    std::optional<std::pair<float, float>> editorFrameWidths; // hovered, selected: zero while the editor's scope ends, which would frame every node as a rectangle
    gr::on_scope_exit                      restoreFrameWidths = [&editorFrameWidths] {
        if (editorFrameWidths) {
            ax::NodeEditor::GetStyle().HoveredNodeBorderWidth  = editorFrameWidths->first;
            ax::NodeEditor::GetStyle().SelectedNodeBorderWidth = editorFrameWidths->second;
        }
    };
    imw::node_editor::Editor nodeEditor(_editorName.c_str(), size);
    editorFrameWidths.emplace(std::exchange(ax::NodeEditor::GetStyle().HoveredNodeBorderWidth, 0.f), std::exchange(ax::NodeEditor::GetStyle().SelectedNodeBorderWidth, 0.f));
    applyPinchZoom();
    applyOneFingerPan();
    {
        const auto& flowgraph   = LookAndFeel::instance().flowgraph;
        const float screenScale = ax::NodeEditor::CanvasToScreen(ImVec2{1.f, 0.f}).x - ax::NodeEditor::CanvasToScreen(ImVec2{}).x;
        _settingsTextAlpha      = legibleTextAlpha(LookAndFeel::instance().fontSmall()->LegacySize * screenScale, flowgraph.legibleFontPixels, flowgraph.legibleFadePixels);
    }
    gr::on_scope_exit hideBorder = [nHiddenBorderColours] {
        for (const ImGuiCol colour : {ImGuiCol_Border, ImGuiCol_BorderShadow}) {
            if (nHiddenBorderColours > 0) {
                ImGui::PushStyleColor(colour, ImVec4{});
            }
        }
    };

    const GraphDrawContext blockDrawContext = makeGraphDrawContext(drawnBlocks, graphPreviewHoveredTarget);

    std::optional<BoundingBox> boundingBox;

    // we need to draw the regular blocks first because the layout of the ui control blocks is dependent on the size of the rest of the graph
    for (UiGraphBlock* block : graphBlocks) {
        const auto controlledProperties = UiGraphModel::uiControlledProperties(*block, parsedUiControlTargetMaps);
        drawGraphBlock(*block, controlledProperties, blockDrawContext);
        if (block->storedXY) {
            addBlockToBoundingBox(boundingBox, *block, ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(block)), components::uiControlConnectionLabelsWidth(controlledProperties));
        }
    }
    placeBlocksWithoutStoredPosition(graphBlocks, canvasLinks(*rootBlock), parsedUiControlTargetMaps, boundingBox);
    for (auto& group : rootBlock->childBlocks | std::views::filter([](const auto& child) { return isOpenGroup(*child); })) {
        drawOpenGroupFrame(*group, boundingBox);
    }
    if (_openingGroup && _relayout == Relayout::Idle) {
        finishOpening(*rootBlock);
    }
    updateBlockDrag(*rootBlock);

    const auto graphBounds           = boundingBox.value_or(kDefaultBoundingBox);
    const auto uiControlRegionBounds = components::calculateAndArrangeUiControlBlocksDesignatedRegion(parsedUiControlTargetMaps, controlBlocks, ImRect(ImVec2{graphBounds.minX, graphBounds.minY}, ImVec2{graphBounds.maxX, graphBounds.maxY}));
    if (uiControlRegionBounds) {
        components::drawUiControlRegionBackgroundRect(*uiControlRegionBounds);
    }
    for (UiGraphBlock* control : controlBlocks) {
        drawGraphBlock(*control, UiGraphModel::uiControlledProperties(*control, parsedUiControlTargetMaps), blockDrawContext);
    }

    const auto contentFlow   = size.y > size.x ? flowgraph_layout::Flow::topToBottom : flowgraph_layout::Flow::leftToRight; // a phone held upright
    const bool canvasResized = applyRequestedNodeLayout(*rootBlock, contentFlow);
    applyFocusBlockRequest(canvasResized);
    drawEdges(canvasLinks(*rootBlock), drawnBlocks, blockDrawContext);

    auto dragConnectOverlay = this->updateUiControlDragConnect(drawnBlocks);

    // fade out the bounding box effect. though updatePinDrag() may call drawBoundingBoxExterior() and stop this from happening
    this->_wasHoveringBoundingBoxExteriorThisFrame = false;
    const BoundingBox exportBoundary               = graphAndUiControlRegionBoundingBoxWithMargin(boundingBox, uiControlRegionBounds);
    if (_editorLevel > 0) {
        drawGroupFrame(exportBoundary);
    }
    this->updatePinDrag(exportBoundary, ImGui::GetStyle().Colors[ImGuiCol_Text]);
    updatePinTaps();
    updateLinkHover();
    updateCutStroke();
    updateBoundingBoxExteriorHoverTime();

    DrawGraphResult result{.dragConnectOverlay = dragConnectOverlay, .inlineGraphPreviewDrawResult = std::nullopt, .inlinePreviews = {}};
    if (hasGraphPreviews() && effectiveGraphPreviewStyle() == GraphPreviewStyle::Inline) {
        for (const UiGraphBlock* block : drawnBlocks) {
            if (const GraphPreview* preview = graphPreviews->findPreviewOfBlock(block->blockUniqueName)) {
                const ImRect node = nodeRectInCanvas(*block);
                result.inlinePreviews.push_back({.previewId = preview->id, .targetBlockUniqueName = block->blockUniqueName, .blockOnScreen = ImRect(ax::NodeEditor::CanvasToScreen(node.Min), ax::NodeEditor::CanvasToScreen(node.Max))});
            }
        }
    }
    return result;
}

UiGraphBlock* FlowgraphEditor::rootBlockOrAdoptExchangedGraph() {
    if (auto* existingRootBlock = rootBlock()) {
        return existingRootBlock;
    }
    // the graph may not exist yet after a graph exchange, with a stale root block name of the old graph
    auto* exportTarget = exportPortTargetBlock();
    if (const auto* schedulerInfo = exportTarget ? std::get_if<UiGraphBlock::SchedulerBlockInfo>(&exportTarget->blockCategoryInfo) : nullptr; !schedulerInfo || !schedulerInfo->childrenLoaded || exportTarget->childBlocks.empty()) {
        return nullptr;
    }
    _rootBlockUniqueName = exportTarget->childBlocks.front()->blockUniqueName;
    _firstDraw           = true;
    return exportTarget->childBlocks.front().get();
}

FlowgraphEditor::Buttons FlowgraphEditor::availableButtons() const {
    return {
        .openNewBlockDialog       = showEditorControls && chooseBlockType,
        .openNewSubGraphDialog    = showEditorControls && openNewSubGraphSelectorCallback,
        .openRemoteSignalSelector = showEditorControls && openAddRemoteSignalCallback,
        .rearrangeBlocks          = showEditorControls,
        .exportAllUnusedPorts     = showEditorControls && _editorLevel > 0,
    };
}

void FlowgraphEditor::applyClickedButtons(const Buttons& clicked) {
    if (clicked.rearrangeBlocks) {
        _relayout        = Relayout::Measuring;
        _keepLayoutOrder = false;
    }

    if (clicked.exportAllUnusedPorts) {
        exportAllUnusedPorts();
    }

    if (chooseBlockType && clicked.openNewBlockDialog) {
        chooseBlockType(_graphModel->knownBlockTypes, [this](std::string type) {
            if (const auto owner = ownersForRoot()) {
                sendEmplaceBlockMessage(*_graphModel, *owner, std::move(type));
                undo->reset();
            }
        });
    }

    if (openNewSubGraphSelectorCallback && clicked.openNewSubGraphDialog) {
        openNewSubGraphSelectorCallback(_graphModel);
    }

    if (openAddRemoteSignalCallback && clicked.openRemoteSignalSelector) {
        openAddRemoteSignalCallback(_graphModel);
    }
}

void FlowgraphEditor::drawExportPortNamePopup() {
    if (!exportPortRequest) {
        return;
    }
    ImGui::OpenPopup("Exported port name");
    if (auto popup = Popup("Exported port name", PopupOptions{.flags = PopupFlags::WantsExclusiveFocus | PopupFlags::Modal, .desktopWindowFlags = ImGuiWindowFlags_AlwaysAutoResize})) {
        ImGui::Text("Enter the name the port will be visible as:");
        ImGui::InputText("##Input", &exportPortTextField);

        {
            imw::Disabled _(exportPortTextField.empty());
            if (textButton("OK")) {
                exportPortRequest->exportedName = exportPortTextField;
                requestExportPort(*exportPortRequest);

                exportPortRequest.reset();
                exportPortTextField.clear();
            }
        }
        ImGui::SameLine();
        if (textButton("Cancel")) {
            exportPortRequest.reset();
            exportPortTextField.clear();
        }
    }
}

namespace {
components::YesNoPopupOptions edgeConflictPopupOptions(FlowgraphEditor::EdgeConflict edgeConflict) {
    switch (edgeConflict) {
    case FlowgraphEditor::EdgeConflict::InputHasInternalConnection:
        return components::YesNoPopupOptions{
            .yesText   = "Disconnect internal edge before exporting",
            .noText    = "Cancel exporting",
            .titleText = "An input port can only have one connection",
        };
    case FlowgraphEditor::EdgeConflict::UnexportingPortHasExternalConnection:
        return components::YesNoPopupOptions{
            .yesText   = "Yes, unexport and disconnect all",
            .noText    = "Cancel and keep external connections",
            .titleText = "Unexporting port will disconnect external edges. Are you sure?",
        };
    }
    std::unreachable();
}
} // namespace

void FlowgraphEditor::applyEdgeConflictResolution() {
    const auto removeAtOnce = [this](const UiGraphEdge& edge) { // sent before the export it makes room for, so outside the undo, which it clears
        const UiGraphBlock* destinationBlock = edge.getBlock(UiGraphPort::Role::Destination);
        if (const auto owner = destinationBlock == nullptr ? std::nullopt : ownersFor(*destinationBlock)) {
            undo->reset();
            _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kRemoveEdge, {{gr::message::key::kDestinationBlock, destinationBlock->blockUniqueName}, {gr::message::key::kDestinationPort, edge.edgeDestinationPort->portName}}));
        }
    };
    if (unexportPortRequest) {
        for (const UiGraphEdge* externalEdge : externalEdgesForExportedPort(unexportPortRequest->exportedName)) {
            removeAtOnce(*externalEdge);
        }
        requestExportPort(unexportPortRequest->message);
        if (unexportPortRequest->thenLink) {
            unexportPortRequest->thenLink();
        }
    }
    if (exportConflictRequest) {
        if (const UiGraphEdge* internalEdge = internalEdgeForInputPort(*exportConflictRequest)) {
            removeAtOnce(*internalEdge);
        }
        if (exportConflictRequest->exportedName.empty()) {
            exportPortRequest = std::move(*exportConflictRequest); // ask for the exported name next
        } else {
            requestExportPort(*exportConflictRequest);
        }
    }
}

void FlowgraphEditor::drawEdgeConflictPopup() {
    if (!unexportPortRequest && !exportConflictRequest) {
        return;
    }
    constexpr static const char* kEdgeConflictPopupId = "##Edge conflict";
    ImGui::OpenPopup(kEdgeConflictPopupId);

    using namespace components;
    const auto popupResult = beginYesNoPopup(kEdgeConflictPopupId, edgeConflictPopupOptions(_popupEdgeConflict), ImGuiWindowFlags_AlwaysAutoResize);
    if (isPopupConfirmed(popupResult)) {
        applyEdgeConflictResolution();
    }
    if (isPopupOpen(popupResult)) {
        endPopup();
    }

    if (!ImGui::IsPopupOpen(kEdgeConflictPopupId)) {
        // popup closed, so the user's request is either cancelled or applied
        unexportPortRequest.reset();
        exportConflictRequest.reset();
    }
}

// clamped to the canvas left of the block panel and above the button bar
std::optional<FlowgraphEditor::GraphPreviewDrawResult> FlowgraphEditor::drawInlineGraphPreviews(std::span<const InlinePreviewAnchor> anchors, ImRect canvas) {
    _inlinePreviewHoveredTarget.clear();
    canvas.Max.y -= reservedBottomPixels();
    const ImVec2                          inlineSize = LookAndFeel::instance().flowgraph.graphPreviewInlineSize;
    const float                           gap        = ImGui::GetStyle().ItemSpacing.y;
    std::optional<GraphPreviewDrawResult> result;
    for (const InlinePreviewAnchor& anchor : anchors) {
        const GraphPreview* preview = graphPreviews->findPreviewWithId(anchor.previewId);
        const ImVec2        size{std::max(inlineSize.x, anchor.blockOnScreen.GetWidth()), inlineSize.y};
        if (preview == nullptr || !canvas.Overlaps(anchor.blockOnScreen) || size.x > canvas.GetWidth() || size.y > canvas.GetHeight()) {
            continue;
        }
        // below the block, above it if there is no room, always inside the canvas
        const bool fitsBelow = anchor.blockOnScreen.Max.y + gap + size.y <= canvas.Max.y;
        ImVec2     topLeft{anchor.blockOnScreen.Min.x, fitsBelow ? anchor.blockOnScreen.Max.y + gap : anchor.blockOnScreen.Min.y - gap - size.y};
        topLeft = ImClamp(topLeft, canvas.Min, canvas.Max - size);

        const imw::PushCursorPosition keepCursor;
        ImGuiWindow*                  host          = ImGui::GetCurrentWindow();
        const ImVec2                  hostCursorMax = host->DC.CursorMaxPos;
        ImGui::SetCursorScreenPos(topLeft);
        if (ImGui::BeginChild(std::format("##inline graph preview {}", anchor.previewId).c_str(), size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground)) {
            const GraphPreviewInteraction interaction = preview->draw(*_graphModel, size, GraphPreviewStyle::Inline);
            if (interaction.hovered) {
                _inlinePreviewHoveredTarget = anchor.targetBlockUniqueName;
            }
            if (interaction.requestsAction()) {
                result = GraphPreviewDrawResult{.previewId = anchor.previewId, .interaction = interaction};
            }
        }
        ImGui::EndChild();
        host->DC.CursorMaxPos = hostCursorMax;
    }
    return result;
}

void FlowgraphEditor::selectOrOpenMenuOnCanvasClick(const std::optional<GraphPreviewDrawResult>& graphPreviewDrawResult) {
    using enum GraphPreviewInteraction::Action;
    const GraphPreviewInteraction::Action graphPreviewAction        = graphPreviewDrawResult ? graphPreviewDrawResult->interaction.action : None;
    const bool                            blockMenuButtonPressed    = _blockContextMenuRequest != nullptr;
    const bool                            groupFoldButtonPressed    = _groupFoldRequest != nullptr;
    const bool                            regionButtonPressed       = std::exchange(_regionButtonPressed, false);
    const bool                            graphPreviewButtonPressed = graphPreviewDrawResult && graphPreviewDrawResult->interaction.pressedButton();

    const auto mouseDrag         = ImLengthSqr(ImGui::GetMouseDragDelta(ImGuiMouseButton_Right));
    const auto backgroundClicked = ax::NodeEditor::GetBackgroundClickButtonIndex();

    if (!blockMenuButtonPressed && !groupFoldButtonPressed && !regionButtonPressed && !graphPreviewButtonPressed && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && mouseDrag < 200 && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
        auto hoveredNode = ax::NodeEditor::GetHoveredNode();
        auto block       = hoveredNode.AsPointer<UiGraphBlock>();

        if (!block) {
            _editPaneContext.setSelectedBlock(nullptr, nullptr);
        } else if (!_multiSelection) {
            selectBlock(*block);
        }
    }
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        _rename.reset();
        _labelClick.reset();
        auto doubleClickedNode = ax::NodeEditor::GetDoubleClickedNode();
        auto block             = doubleClickedNode.AsPointer<UiGraphBlock>();
        if (block && isGroup(*block) && graphPreviewAction != DoubleClicked) {
            requestGraphEdit(block);
        }
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && graphPreviewAction != ContextMenuRequested) {
        auto hoveredNode = ax::NodeEditor::GetHoveredNode();
        auto block       = hoveredNode.AsPointer<UiGraphBlock>();
        if (block) {
            ImGui::OpenPopup("block_ctx_menu");
            _selectedBlockUniqueName = block->blockUniqueName;
        }
    }
    if (groupFoldButtonPressed) {
        setGroupFolded(*std::exchange(_groupFoldRequest, nullptr), true);
    }
    if (blockMenuButtonPressed) {
        ImGui::OpenPopup("block_ctx_menu");
        _selectedBlockUniqueName = std::exchange(_blockContextMenuRequest, nullptr)->blockUniqueName;
    }

    if (backgroundClicked == ImGuiMouseButton_Right && mouseDrag < 200) {
        ImGui::OpenPopup("ctx_menu");
        _contextMenuPosition = ax::NodeEditor::ScreenToCanvas(ImGui::GetMousePos());
    }
}

void FlowgraphEditor::drawBackgroundContextMenu() {
    if (auto backgroundMenu = ChoiceMenu("ctx_menu", ChoiceMenuFlags::WantsExclusiveFocus | ChoiceMenuFlags::SupportsRadialMenu)) {
        if (choiceMenuAction("Refresh graph", {.icon = "\u{f021}"})) { // arrows-rotate
            _graphModel->requestFullUpdate();
            _graphModel->requestAvailableBlocksTypesUpdate();
        }
        if (_filterBlock != nullptr && choiceMenuAction("Remove filter", {.icon = kRemoveFilterIcon})) {
            _filterBlock = nullptr;
        }
        if (choiceMenuAction("Paste (Ctrl+V)", {.icon = "\u{f0ea}"})) {
            _paste = PasteState::Wanted;
        }
        {
            imw::Disabled nothingToUndo(!undo->has_value());
            if (choiceMenuAction(std::format("{} (Ctrl+Z)", undo->has_value() ? (*undo)->label : std::string("Undo")).c_str(), {.icon = "\u{f0e2}"})) {
                undoLastEdit();
            }
        }
        if (auto regionMenu = ChoiceSubmenu("Add region", ChoiceMenuItemLook{.icon = "\u{f0e8}"}, ChoiceMenuFlags::SupportsRadialMenu)) {
            for (const RegionChoice& choice : kRegionChoices) {
                if (choiceMenuAction(choice.label, {.icon = choice.icon})) {
                    editFlowgraph(std::format("Undo new {}", regionNounOf(choice.kind)), [this, kind = choice.kind, at = _contextMenuPosition](gr::property_map& flowGraph) {
                        const auto added = pastePlace().and_then([&](const PastePlace& place) { return withNewRegion(flowGraph, kind, place.memberUniqueName, at.x, at.y, _graphModel->knownBlockTypes); });
                        return added.transform(asFileToApply);
                    });
                }
            }
        }
        drawGroupingChoices(selectedBlockUniqueNames());
    }
}

void FlowgraphEditor::requestBlockControlsPanelInSplitPane(ImVec2 contentScreenTopLeft, ImVec2 contentSize, bool horizontalSplit, float splitRatio) {
    if (!requestBlockControlsPanel) {
        return;
    }
    const float halfSplitterWidth = LookAndFeel::instance().widget.splitterWidth / 2.f;
    if (horizontalSplit) {
        const float panelWidth = contentSize.x * splitRatio;
        requestBlockControlsPanel(_editPaneContext, {contentScreenTopLeft.x + contentSize.x - panelWidth + halfSplitterWidth, contentScreenTopLeft.y}, {panelWidth - halfSplitterWidth, contentSize.y});
    } else {
        const float panelHeight = contentSize.y * splitRatio;
        requestBlockControlsPanel(_editPaneContext, {contentScreenTopLeft.x, contentScreenTopLeft.y + contentSize.y - panelHeight + halfSplitterWidth}, {contentSize.x, panelHeight - halfSplitterWidth});
    }
}

void FlowgraphEditor::draw(const ImVec2& contentTopLeft, const ImVec2& contentSize, const GraphPreviewDockResult& graphPreviewDock) {
    if (!rootBlockOrAdoptExchangedGraph()) {
        return;
    }
    makeCurrent();
    const bool popupOpenBeforeDrawing = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId); // a popup closing on Esc in this frame keeps the press
    ax::NodeEditor::EnableShortcuts(!ImGui::GetIO().WantTextInput);
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        _labelClick.reset();
    } else if (_labelClick && _labelClick->releasedAtSeconds >= 0.) {
        if (ImGui::GetTime() - _labelClick->releasedAtSeconds < static_cast<double>(ImGui::GetIO().MouseDoubleClickTime)) {
            globalFramePacer().requestFrame();
        } else if (const UiGraphBlock* clicked = _graphModel->recursiveFindBlockByUniqueName(std::exchange(_labelClick, std::nullopt)->blockUniqueName).block) {
            _rename = Rename{.blockUniqueName = clicked->blockUniqueName, .newName = clicked->blockName};
        }
    }

    imw::PushCursorPosition origCursorPos;

    ImGui::SetCursorPos(contentTopLeft);
    const ImVec2 contentScreenTopLeft = ImGui::GetCursorScreenPos(); // SetNextWindowPos takes screen coordinates

    const bool  horizontalSplit = contentSize.x > contentSize.y;
    const float panelRatio      = components::blockControlsPanelRatio(_editPaneContext, contentSize, horizontalSplit);
    const float ratio           = components::splitter(_splitter, contentSize, horizontalSplit, LookAndFeel::instance().widget.splitterWidth, gAppState.compact ? std::max(panelRatio, LookAndFeel::instance().flowgraph.compactBlockPanelMinShare) : panelRatio, !_editPaneContext.selectedBlock());

    const ImVec2 canvasSize = horizontalSplit ? ImVec2{contentSize.x * (1.f - ratio), contentSize.y} : ImVec2{contentSize.x, contentSize.y * (1.f - ratio)};
    const auto   clicked    = drawButtons(contentScreenTopLeft, canvasSize, availableButtons());
    applyClickedButtons(clicked);
    if (_replacedBlockUniqueName && chooseBlockType) {
        chooseBlockType(_graphModel->knownBlockTypes, [this, uniqueName = *std::exchange(_replacedBlockUniqueName, std::nullopt)](std::string type) {
            if (const UiGraphBlock* replaced = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block) {
                replaceBlock(*replaced, std::move(type));
            }
        });
    }
    const TouchActions touched = drawTouchActionBar(contentScreenTopLeft, canvasSize);

    drawExportPortNamePopup();
    drawEdgeConflictPopup();
    drawOneOfStackedEditPopup();
    drawLaneRenamePopup();

    // before the graph: hovering its options may request highlighting blocks
    drawUiControlPopups();

    auto graphDrawResult = drawGraph(contentSize, graphPreviewDock.hoveredTargetBlockUniqueName.empty() ? _inlinePreviewHoveredTarget : graphPreviewDock.hoveredTargetBlockUniqueName);
    if (graphDrawResult.dragConnectOverlay) {
        graphDrawResult.dragConnectOverlay->draw();
    }
    graphDrawResult.inlineGraphPreviewDrawResult = drawInlineGraphPreviews(graphDrawResult.inlinePreviews, ImRect(contentScreenTopLeft, contentScreenTopLeft + canvasSize));

    const std::optional<GraphPreviewDrawResult> graphPreviewDrawResult = graphPreviewDock.drawResult ? graphPreviewDock.drawResult : graphDrawResult.inlineGraphPreviewDrawResult;
    if (graphPreviewDrawResult && hasGraphPreviews()) {
        applyGraphPreviewInteraction(*graphPreviewDrawResult);
    }

    selectOrOpenMenuOnCanvasClick(graphPreviewDrawResult);
    if (ImGui::GetTime() - _selectionContextsAskedSeconds > .5) { // the contexts the selection sees live, which lanes grouped from it take
        for (const std::string& uniqueName : selectedBlockUniqueNames()) {
            if (UiGraphBlock* selected = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block) {
                selected->getActiveContext();
            }
        }
        _selectionContextsAskedSeconds = ImGui::GetTime();
    }
    if (_multiSelection) {
        std::erase_if(*_multiSelection, [this](const std::string& uniqueName) { return _graphModel->recursiveFindBlockByUniqueName(uniqueName).block == nullptr; });
        const std::vector<std::string> selectedNow = selectedBlockUniqueNames();
        if (selectedNow.size() == 1UZ && *_multiSelection != selectedNow) {
            if (const auto tapped = std::ranges::find(*_multiSelection, selectedNow.front()); tapped != _multiSelection->end()) {
                _multiSelection->erase(tapped);
            } else {
                _multiSelection->push_back(selectedNow.front());
            }
        } else if (selectedNow.size() > 1UZ) {
            *_multiSelection = selectedNow;
        }
        if (*_multiSelection != selectedNow) {
            ax::NodeEditor::ClearSelection();
            for (const std::string& uniqueName : *_multiSelection) {
                if (UiGraphBlock* member = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block) {
                    ax::NodeEditor::SelectNode(ax::NodeEditor::NodeId(member), true);
                }
            }
        }
    }
    if (!ImGui::GetIO().WantTextInput && !popupOpenBeforeDrawing) {
        const auto selected = selectedBlockUniqueNames();
        if (ImGui::Shortcut(ImGuiKey_Tab)) {
            UiGraphBlock* selectedGroup = selected.size() == 1UZ ? _graphModel->recursiveFindBlockByUniqueName(selected.front()).block : nullptr;
            if (selectedGroup != nullptr && isGroup(*selectedGroup)) {
                requestGraphEdit(selectedGroup);
            } else if (selected.empty() && requestLeave) {
                requestLeave();
            }
        }
        if ((ImGui::Shortcut(ImGuiKey_F2) || touched.rename) && selected.size() == 1UZ) {
            if (const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(selected.front()).block; block != nullptr && !isGlyphOnly(*block)) {
                _rename = Rename{.blockUniqueName = block->blockUniqueName, .newName = block->blockName};
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
            const UiGraphBlock* hovered     = ax::NodeEditor::GetHoveredNode().AsPointer<UiGraphBlock>();
            const UiGraphEdge*  hoveredLink = ax::NodeEditor::GetHoveredLink().AsPointer<UiGraphEdge>();
            if (hovered != nullptr && (isPeekable(*rootBlock(), *hovered) || findFirstValidPortForGraphPreview(*hovered) != nullptr)) {
                _peek = Peek{.blockUniqueName = hovered->blockUniqueName, .pinned = ImGui::GetIO().KeyShift};
            } else if (hoveredLink != nullptr && hoveredLink->edgeSourcePort != nullptr) {
                _peek = linkPeekOf(*hoveredLink, ax::NodeEditor::ScreenToCanvas(ImGui::GetMousePos()), ImGui::GetIO().KeyShift);
            } else if (_peek && ImGui::GetIO().KeyShift) {
                _peek->pinned = true;
            }
        }
        if (imw::node_editor::toEditorContextInternal(_editorPtr)->IsHoveredWithoutOverlapp()) { // not over a loupe, panel or window in front
            std::ignore = zoomThroughGroups(ImGui::GetIO().MouseWheel, ImGui::GetMousePos());
        }
        if (ImGui::Shortcut(ImGuiKey_Escape)) {
            if (_peek) {
                _peek.reset();
            } else if (requestLeave) {
                requestLeave();
            }
        }
        for (const auto& [key, action] : {std::pair{ImGuiKey_C, ClipboardAction::Copy}, std::pair{ImGuiKey_X, ClipboardAction::Cut}, std::pair{ImGuiKey_D, ClipboardAction::Duplicate}}) {
            if (ImGui::Shortcut(ImGuiMod_Ctrl | key) && !selected.empty()) {
                copyBlocks(action, selected);
            }
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V)) {
            _paste = PasteState::Wanted;
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_G) || touched.group) {
            editRunningGraph("Undo group", [this, uniqueNames = selectedBlockUniqueNames()] { return requestBlocksGrouping("gr::Graph", uniqueNames); });
            _multiSelection.reset();
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_G) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Alt | ImGuiKey_G) || touched.ungroup) {
            editRunningGraph("Undo ungroup", [this, uniqueNames = selectedBlockUniqueNames()] {
                const auto ungroupsGroup = [this](const std::string& uniqueName) {
                    const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block;
                    return block != nullptr && isGroup(*block) && requestBlocksUngrouping(uniqueName);
                };
                return std::ranges::count_if(uniqueNames, ungroupsGroup) > 0; // each selected group is asked, whatever the others answer
            });
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z)) {
            undoLastEdit();
        }
    }

    if (_peek && !_peek->pinned && !ImGui::IsKeyDown(ImGuiKey_Space)) { // ImGui releases every key when the app loses focus
        _peek.reset();
    }
    drawPeekLoupe();
    drawBackgroundContextMenu();
    drawBlockContextMenu();
    drawConverterChoiceMenu();
    drawGraphPreviewContextMenu();

    requestBlockControlsPanelInSplitPane(contentScreenTopLeft, contentSize, horizontalSplit, ratio);
}

FlowgraphEditor::TouchActions FlowgraphEditor::drawTouchActionBar(ImVec2 canvasScreenTopLeft, ImVec2 canvasSize) {
    const std::vector<std::string> selected = selectedBlockUniqueNames();
    if (!_multiSelection && (ImGui::GetIO().MouseSource != ImGuiMouseSource_TouchScreen || selected.empty())) {
        return {};
    }
    const auto isGroupNamed = [this](const std::string& uniqueName) {
        const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block;
        return block != nullptr && isGroup(*block);
    };
    const UiGraphBlock* single     = selected.size() == 1UZ ? _graphModel->recursiveFindBlockByUniqueName(selected.front()).block : nullptr;
    const float         buttonSide = 2.f * ImGui::GetFrameHeight(); // a finger's width
    const float         padding    = LookAndFeel::instance().flowgraph.controlsBarPadding;
    const float         height     = buttonSide + 2.f * ImGui::GetStyle().WindowPadding.y;

    imw::PushCursorPosition _;
    ImGui::SetNextWindowPos({canvasScreenTopLeft.x + .5f * canvasSize.x, canvasScreenTopLeft.y + canvasSize.y - calculateControlsBarHeight() - padding - height}, ImGuiCond_Always, {.5f, 0.f});
    imw::Window                bar("Touch Actions", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing);
    const CanvasOverlayColours overlayColours;
    TouchActions               result;
    const bool                 iconsOnly    = canvasSize.x < kNarrowCanvasWidth;
    const auto                 actionButton = [buttonSide, iconsOnly](const char* icon, const char* name, bool enabled) {
        imw::Disabled     disabled(!enabled);
        const std::string label   = iconsOnly ? std::format("{}###{}", icon, name) : std::format("{} {}###{}", icon, name, name);
        const bool        pressed = ImGui::Button(label.c_str(), {iconsOnly ? buttonSide : 0.f, buttonSide});
        ImGui::SameLine();
        return pressed;
    };
    {
        const std::optional<imw::StyleColor> activeLook = _multiSelection ? std::optional<imw::StyleColor>(std::in_place, ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive)) : std::nullopt;
        if (actionButton("\u{f14a}", "Select", true)) {
            _multiSelection = _multiSelection ? std::nullopt : std::optional(selected);
        }
    }
    result.group                 = actionButton("\u{f247}", "Group", !groupableBlocks(selected).empty());
    result.ungroup               = actionButton("\u{f248}", "Ungroup", std::ranges::any_of(selected, isGroupNamed));
    result.rename                = actionButton("\u{f304}", "Rename", single != nullptr && !isGlyphOnly(*single));
    const std::string clearLabel = iconsOnly ? std::format("{} \u{f00d}###clearSelection", selected.size()) : std::format("{} selected \u{f00d}###clearSelection", selected.size());
    if (_multiSelection && ImGui::Button(clearLabel.c_str(), {0.f, buttonSide})) {
        _multiSelection.reset();
        makeCurrent();
        ax::NodeEditor::ClearSelection();
    }
    return result;
}

void FlowgraphEditor::drawPortExportToggleSubmenu(const char* submenuLabel, const char* submenuIcon, const std::vector<UiGraphPort>& ports, const char* portDirection) {
    const UiGraphBlock* exportTarget = exportPortTargetBlock();
    if (exportTarget == nullptr || ports.empty()) {
        return; // nowhere to export to, e.g. in the root graph
    }
    if (auto submenu = ChoiceSubmenu(submenuLabel, ChoiceMenuItemLook{.icon = submenuIcon}, ChoiceMenuFlags::SupportsRadialMenu)) {
        for (const UiGraphPort& port : ports) {
            bool isExported = port.isExportedTo(exportTarget);
            if (!beginChoiceMenuToggle(port.portName.c_str(), &isExported, {.color = dataTypeColor(port.portType)})) {
                continue;
            }
            drawDataTypeChoiceMenuIcon(port.portType);
            if (endChoiceMenuToggle()) {
                requestPortExportChange(port, portDirection, isExported);
            }
        }
    }
}

void FlowgraphEditor::requestPortExportChange(const UiGraphPort& port, const char* portDirection, bool exported) {
    if (exported) {
        ExportPortMessageData exportMessage{
            .uniqueBlockName = _selectedBlockUniqueName,
            .portDirection   = portDirection,
            .portName        = port.portName,
            .exportedName    = "", // -Wmissing-designated-field-initializers
            .exportFlag      = true,
        };
        exportPortTextField = getDefaultExportedName(&port);

        if (internalEdgeForInputPort(exportMessage)) {
            // defer to a confirmation popup, an exported input port cannot also have an internal edge
            _popupEdgeConflict    = EdgeConflict::InputHasInternalConnection;
            exportConflictRequest = std::move(exportMessage);
        } else {
            exportPortRequest = std::move(exportMessage);
        }
        return;
    }

    ExportPortMessageData unexportMessage{
        .uniqueBlockName = _selectedBlockUniqueName,
        .portDirection   = portDirection,
        .portName        = port.portName,
        .exportedName    = "", // -Wmissing-designated-field-initializers
        .exportFlag      = false,
    };

    if (const auto exportedName = port.getExportedName(exportPortTargetBlock()); exportedName && hasExternalEdgesForExportedPort(*exportedName)) {
        // defer to a confirmation popup, external edges would be disconnected
        _popupEdgeConflict  = EdgeConflict::UnexportingPortHasExternalConnection;
        unexportPortRequest = UnexportPortRequest{.message = std::move(unexportMessage), .exportedName = *exportedName};
    } else {
        requestExportPort(unexportMessage);
    }
}

UiGraphBlock* FlowgraphEditor::findSelectedBlock() { return _graphModel->recursiveFindBlockByUniqueName(_selectedBlockUniqueName).block; }

void FlowgraphEditor::drawChangeBlockTypeSubmenu(const UiGraphBlock& block) {
    if (isRegionMember(block)) {
        return;
    }
    const auto typeParams = _graphModel->availableParametrizationsFor(block.blockTypeName);
    if (!typeParams.availableParametrizations || typeParams.availableParametrizations->size() <= 1) {
        return;
    }
    const auto            choiceCount  = static_cast<std::size_t>(std::ranges::count_if(*typeParams.availableParametrizations, [&typeParams](const auto& parametrization) { return parametrization != typeParams.parametrization; }));
    const ChoiceMenuFlags submenuFlags = choiceCount > LookAndFeel::instance().radialSubmenuMaxChoiceCount ? ChoiceMenuFlags::WantsExclusiveFocus : ChoiceMenuFlags::SupportsRadialMenu;
    auto                  typeMenu     = ChoiceSubmenu("Change type to...", ChoiceMenuItemLook{.icon = "\u{f0ec}"}, submenuFlags);
    if (!typeMenu) {
        return;
    }
    for (const auto& availableParametrization : *typeParams.availableParametrizations) {
        if (availableParametrization != typeParams.parametrization && drawParametrizationChoice(availableParametrization)) {
            replaceBlock(block, typeParams.baseType + availableParametrization);
        }
    }
}

void FlowgraphEditor::drawBlockContextMenu() {
    constexpr const char* kPopupId      = "block_ctx_menu";
    UiGraphBlock* const   selectedBlock = findSelectedBlock();
    if (selectedBlock == nullptr && ImGui::IsPopupOpen(kPopupId)) {
        closePopup(kPopupId); // the block was deleted while the menu was open
    }
    auto blockMenu = ChoiceMenu(kPopupId, ChoiceMenuFlags::WantsExclusiveFocus | ChoiceMenuFlags::SupportsRadialMenu);
    if (!blockMenu || selectedBlock == nullptr) {
        return;
    }

    const auto selected      = selectedBlockUniqueNames();
    const bool isInSelection = std::ranges::contains(selected, selectedBlock->blockUniqueName);
    auto       groupNames    = selected;
    if (!isInSelection) {
        groupNames.push_back(selectedBlock->blockUniqueName);
    }
    drawGroupingChoices(groupNames);
    if (!isGlyphOnly(*selectedBlock) && choiceMenuAction("Rename (F2)", {.icon = "\u{f304}"})) {
        _rename = Rename{.blockUniqueName = selectedBlock->blockUniqueName, .newName = selectedBlock->blockName};
    }

    if (isGroup(*selectedBlock)) {
        if (choiceMenuAction("Ungroup (Ctrl+Shift+G)", {.icon = "\u{f248}"})) {
            editRunningGraph("Undo ungroup", [this, uniqueName = selectedBlock->blockUniqueName] { return requestBlocksUngrouping(uniqueName); });
        }
        if (const std::optional<std::string> runner = chooseRunner("Runs...", "\u{f2f1}", runnerTypeOf(*selectedBlock))) {
            editRunningGraph("Undo runner change", [this, uniqueName = selectedBlock->blockUniqueName, runner = *runner] {
                const UiGraphBlock* group = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block;
                return group != nullptr && !refusesStructureEdit(*group) && _graphModel->changeRunner(*group, runner);
            });
        }
    }

    const bool isFilter = _filterBlock == selectedBlock;
    if (choiceMenuAction(isFilter ? "Remove filter" : "Filter", {.icon = isFilter ? kRemoveFilterIcon : kFilterIcon})) {
        _filterBlock = isFilter ? nullptr : selectedBlock;
    }

    if (isGroup(*selectedBlock) && !graphOf(*selectedBlock).childBlocks.empty() && selectedBlock->parentBlock == rootBlock()) {
        const bool isOpen = isOpenGroup(*selectedBlock);
        if (choiceMenuAction(isOpen ? "Fold" : "Open inline", {.icon = isOpen ? "\u{f066}" : "\u{f065}"})) {
            setGroupFolded(*selectedBlock, isOpen);
        }
    }
    if (isRegion(*selectedBlock) && selectedBlock->parentBlock == rootBlock()) {
        const RegionKind kind    = regionKindOf(*regionHead(*selectedBlock));
        auto             removal = regionRemovalOf(*selectedBlock);
        if (choiceMenuActionUnlessRefused(std::format("Remove {}, keep blocks", regionNounOf(kind)).c_str(), {.icon = "\u{f248}"}, removal)) {
            editFlowgraph(std::format("Undo {} removal", regionNounOf(kind)), [removal = std::move(*removal)](gr::property_map& flowGraph) { return withoutRegion(flowGraph, removal).transform(asFileToApply); });
        }
        switch (kind) {
        case RegionKind::Loop: break;
        case RegionKind::Case: {
            const ImRect frame = nodeRectInCanvas(*selectedBlock);
            const auto   added = branchAddedOf(*selectedBlock, _graphModel->knownBlockTypes, frame.Min.x + groupFrameInsets().side, frame.Max.y);
            if (choiceMenuActionUnlessRefused("Add a branch", {.icon = "\u{f067}"}, added)) {
                editRegion("Undo branch", added);
            }
        } break;
        case RegionKind::PerContext:
            if (auto added = laneAddedOf(*selectedBlock, shownFirstRowBranchOf(*selectedBlock).value_or(0UZ)); choiceMenuActionUnlessRefused("Add a lane", {.icon = "\u{f067}"}, added)) {
                addLane(std::move(*added));
            }
            for (const auto [lane, context] : std::views::zip(std::views::iota(0UZ), laneContextsOf(*regionHead(*selectedBlock)))) {
                if (choiceMenuAction(std::format("Rename lane {}...", context).c_str(), {.icon = "\u{f044}"})) {
                    _renamedLane = LaneRename{.regionUniqueName = selectedBlock->blockUniqueName, .lane = lane, .members = {}, .context = context};
                }
            }
            break;
        }
        for (const std::size_t branch : std::views::iota(0UZ, kind == RegionKind::Loop ? 0UZ : branchesOf(*selectedBlock).size())) {
            const auto removed = branchRemovalOf(*selectedBlock, branch);
            if (choiceMenuActionUnlessRefused(std::format("Remove {} and its blocks", branchTitleOf(*selectedBlock, branch)).c_str(), {.icon = "\u{f068}"}, removed)) {
                editRegion("Undo branch removal", removed);
            }
        }
    }

    if ((isPeekable(*rootBlock(), *selectedBlock) || findFirstValidPortForGraphPreview(*selectedBlock) != nullptr) && choiceMenuAction(ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen ? "Peek" : "Peek (hold Space)", {.icon = "\u{f002}"})) {
        _peek = Peek{.blockUniqueName = selectedBlock->blockUniqueName, .pinned = true};
    }
    if (isGroup(*selectedBlock) && choiceMenuAction("Edit block graph...", {.icon = "\u{f044}"})) {
        requestGraphEdit(selectedBlock);
    }

    drawChangeBlockTypeSubmenu(*selectedBlock);
    const bool isReplaceable = !selectedBlock->isGraph() && !selectedBlock->isScheduler() && !selectedBlock->isUiControl() && !isChartTypeName(selectedBlock->blockTypeName) && !isPlotSinkTypeName(selectedBlock->blockTypeName) && !isRegion(*selectedBlock) && !(isRegionMember(*selectedBlock) && regionHead(*selectedBlock->parentBlock) == selectedBlock);
    if (isReplaceable && choiceMenuAction("Replace with...", {.icon = "\u{f362}"})) {
        _replacedBlockUniqueName = selectedBlock->blockUniqueName;
    }
    if (selected.size() == 2UZ) {
        const UiGraphBlock* first      = _graphModel->recursiveFindBlockByUniqueName(selected[0]).block;
        const UiGraphBlock* second     = _graphModel->recursiveFindBlockByUniqueName(selected[1]).block;
        const auto          connection = first == nullptr || second == nullptr ? std::unexpected(std::string("A selected block is gone.")) : connectionOf(*first, *second);
        if (choiceMenuActionUnlessRefused("Connect the two blocks", {.icon = "\u{f0c1}"}, connection)) {
            editLinks("Undo connect", *connection);
        }
    }

    if (_editorLevel > 0 && selectedBlock->parentBlock == rootBlock()) {
        drawPortExportToggleSubmenu("Exported input ports...", "\u{f2f6}", selectedBlock->_inputPorts, "input");
        drawPortExportToggleSubmenu("Exported output ports...", "\u{f2f5}", selectedBlock->_outputPorts, "output");
    }

    const auto copied = isInSelection ? selected : std::vector{selectedBlock->blockUniqueName};
    for (const auto& [action, label, icon] : {std::tuple{ClipboardAction::Copy, "Copy (Ctrl+C)", "\u{f0c5}"}, std::tuple{ClipboardAction::Cut, "Cut (Ctrl+X)", "\u{f0c4}"}, std::tuple{ClipboardAction::Duplicate, "Duplicate (Ctrl+D)", "\u{f24d}"}}) {
        if (choiceMenuAction(label, {.icon = icon})) {
            copyBlocks(action, copied);
        }
    }

    if (isRegionMember(*selectedBlock)) {
        const ImRect frame   = nodeRectInCanvas(*selectedBlock->parentBlock);
        const ImRect block   = nodeRectInCanvas(*selectedBlock);
        const auto   moveOut = regionMoveOutOf(*selectedBlock, frame.Max.x + block.GetWidth(), block.Min.y);
        if (choiceMenuActionUnlessRefused("Move out of the region", {.icon = "\u{f2f5}"}, moveOut)) {
            editRegion("Undo move out", moveOut);
        }
    }
    for (const auto& region : selectedBlock->parentBlock == nullptr ? std::span<const std::unique_ptr<UiGraphBlock>>{} : std::span(selectedBlock->parentBlock->childBlocks)) {
        const UiGraphBlock* head      = isOpenRegion(*region) ? regionHead(*region) : nullptr;
        const bool          isLanes   = head != nullptr && regionKindOf(*head) == RegionKind::PerContext;
        const auto          shownLane = isLanes ? shownFirstRowBranchOf(*region).transform([](std::size_t lane) { return std::format("out#{}", lane); }).value_or("") : std::string{};
        const auto          isSpliced = [head, isLanes, &shownLane](const UiGraphEdge& edge) { // a loop's return into its head, or the link starting the shown lane
            if (edge.edgeSourcePort == nullptr || edge.edgeDestinationPort == nullptr) {
                return false;
            }
            return isLanes ? edge.edgeSourcePort->ownerBlock == head && edge.edgeSourcePort->portName == shownLane : edge.edgeDestinationPort->ownerBlock == head && edge.edgeDestinationPort->portName.starts_with("next");
        };
        const auto splicedLink = head == nullptr ? region->childEdges.end() : std::ranges::find_if(region->childEdges, isSpliced);
        if (splicedLink == region->childEdges.end() || region.get() == selectedBlock) {
            continue;
        }
        const ImVec2 at     = isLanes ? nodeRectInCanvas(*splicedLink->edgeDestinationPort->ownerBlock).GetTL() : nodeRectInCanvas(*splicedLink->edgeSourcePort->ownerBlock).GetTR();
        const auto   moveIn = regionMoveInOf(*selectedBlock, *splicedLink->edgeSourcePort, *splicedLink->edgeDestinationPort, at.x, at.y);
        if (choiceMenuActionUnlessRefused(std::format("Move into {}", region->blockName).c_str(), {.icon = "\u{f2f6}"}, moveIn)) {
            editRegion("Undo move in", moveIn);
        }
    }

    if (choiceMenuAction("Delete this block", {.icon = "\u{f1f8}", .color = LookAndFeel::instance().palette().status.error})) {
        deleteBlock(*selectedBlock);
    }
}

std::vector<const UiGraphPort*> FlowgraphEditor::orderedInputPorts(UiGraphBlock& block) const {
    auto ports = displayedPorts(block, block.inputPorts(), *rootBlock());
    if (const auto order = _inputOrders.find(block.blockUniqueName); order != _inputOrders.end() && order->second.size() == ports.size()) {
        return order->second | std::views::transform([&ports](std::size_t input) { return ports[input]; }) | std::ranges::to<std::vector>();
    }
    return ports;
}

void FlowgraphEditor::sortNodes(UiGraphBlock* rootBlock, flowgraph_layout::Flow flow) {
    const std::vector<UiGraphBlock*>        blocks = nodeBlocks(*rootBlock, showUiControlBlocks);
    std::vector<flowgraph_layout::Position> previous;
    if (_keepLayoutOrder && flow == _laidOutFlow) { // turned, the order lies along the other axis
        previous = blocks | std::views::transform([this](const UiGraphBlock* block) { return _laidOutBlocks.contains(block->blockUniqueName) ? storedPositionOf(*block) : kUnplaced; }) | std::ranges::to<std::vector>();
    }
    const auto [positions, orientations] = layOut(blocks, *rootBlock, flow, previous);
    for (const auto& [block, position] : std::views::zip(blocks, positions)) {
        placeBlock(*block, ImVec2{position.x + components::uiControlConnectionLabelsWidth(*_graphModel, *block), position.y});
    }
    _openingGroup.reset();
    _openedGroups.clear();
    _placesWithGroupsClosed.clear();
    rememberOrientations(blocks, *rootBlock, orientations);
    _ownsLayout      = true;
    _keepViewIfShown = _keepLayoutOrder;
    _keepLayoutOrder = false;
    _layoutStructure = layoutStructureOf(blocks, *rootBlock);
    _laidOutBlocks   = blocks | std::views::transform([](const UiGraphBlock* block) { return block->blockUniqueName; }) | std::ranges::to<std::unordered_set>();
    _laidOutFlow     = flow;
}

void FlowgraphEditor::rememberOrientations(std::span<UiGraphBlock* const> blocks, const UiGraphBlock& rootBlock, const std::vector<flowgraph_layout::Orientation>& orientations) {
    _orientedBlocks.clear();
    for (std::size_t i = 0UZ; i < blocks.size() && i < orientations.size(); ++i) {
        if (orientations[i] != flowgraph_layout::Orientation::leftToRight) {
            _orientedBlocks.emplace(blocks[i]->blockUniqueName, orientations[i]);
        }
    }
    _orientationStructure = layoutStructureOf(blocks, rootBlock);
}

flowgraph_layout::Orientation FlowgraphEditor::orientationOf(const UiGraphBlock& block) const {
    const auto found = _orientedBlocks.find(block.blockUniqueName);
    return found == _orientedBlocks.end() ? flowgraph_layout::Orientation::leftToRight : found->second;
}

std::pair<std::vector<flowgraph_layout::Position>, std::vector<flowgraph_layout::Orientation>> FlowgraphEditor::layOut(std::span<UiGraphBlock* const> blocks, const UiGraphBlock& rootBlock, std::optional<flowgraph_layout::Flow> flow, std::span<const flowgraph_layout::Position> previous, std::span<const flowgraph_layout::Position> drawn) {
    const ImVec2              viewSize = ax::NodeEditor::GetScreenSize();
    flowgraph_layout::Options options{
        .flow                  = flow.value_or(flowgraph_layout::Flow::leftToRight),
        .verticalPortClearance = LookAndFeel::instance().flowgraph.linkStrength,
        .packedWidthPerHeight  = viewSize.x / std::max(1.f, viewSize.y - reservedTopPixels() - reservedBottomPixels()),
    };

    const auto acrossOf = [&options](std::span<const flowgraph_layout::Position> positions) { return positions | std::views::transform([&options](const flowgraph_layout::Position& at) { return options.flow == flowgraph_layout::Flow::topToBottom ? at.x : at.y; }) | std::ranges::to<std::vector>(); };
    struct PortLocation {
        std::size_t nodeIndex;
        float       y;
        float       directionY;
        bool        isDiagonal; // as on a circle: the automatic style draws its links curved
    };
    std::vector<flowgraph_layout::Size>                  nodeSizes;
    std::vector<flowgraph_layout::Frame>                 frames;
    std::unordered_map<const UiGraphPort*, PortLocation> portLocations;
    flowgraph_layout::Layout                             layout;
    // a group is laid out alone, then placed as one node: a loop as its links run, a case with one row per branch right of its head
    const auto layOutWithGroups = [&](const std::vector<flowgraph_layout::Edge>& edges) -> flowgraph_layout::Layout {
        std::vector<const UiGraphBlock*>        groups;
        std::vector<std::optional<std::size_t>> groupIndexOf(blocks.size());
        for (std::size_t i = 0UZ; i < blocks.size(); ++i) {
            if (const UiGraphBlock* group = canvasNodeOf(blocks[i], rootBlock); group != blocks[i]) {
                const auto known = std::ranges::find(groups, group);
                groupIndexOf[i]  = static_cast<std::size_t>(known - groups.begin());
                if (known == groups.end()) {
                    groups.push_back(group);
                }
            }
        }
        if (groups.empty()) {
            return flowgraph_layout::compute(nodeSizes, edges, options, acrossOf(previous), frames);
        }
        const auto                insets      = groupFrameInsets();
        const float               fontSize    = LookAndFeel::instance().fontSmall()->LegacySize;
        flowgraph_layout::Options partOptions = options;
        partOptions.packedWidthPerHeight      = 0.f;
        partOptions.flow                      = flowgraph_layout::Flow::leftToRight; // as its frame, tabs and return paths are drawn
        std::vector<flowgraph_layout::Position>    offsetInGroup(blocks.size());
        std::vector<flowgraph_layout::Orientation> orientations(blocks.size(), flowgraph_layout::Orientation::leftToRight);
        const auto                                 layOutPart = [&](std::span<const std::size_t> part, flowgraph_layout::Position at) -> flowgraph_layout::Size {
            std::vector<flowgraph_layout::Size>  sizes;
            std::vector<flowgraph_layout::Frame> partFrames;
            std::vector<float>                   partPreviousY;
            for (const std::size_t i : part) {
                sizes.push_back(nodeSizes[i]);
                partFrames.push_back(frames[i]);
                if (!previous.empty()) {
                    partPreviousY.push_back(previous[i].y);
                }
            }
            const auto                          localIndex = [&part](std::size_t i) { return static_cast<std::size_t>(std::ranges::find(part, i) - part.begin()); };
            std::vector<flowgraph_layout::Edge> partEdges;
            for (const flowgraph_layout::Edge& edge : edges) {
                if (std::ranges::contains(part, edge.source) && std::ranges::contains(part, edge.target)) {
                    flowgraph_layout::Edge local = edge;
                    local.source                 = localIndex(edge.source);
                    local.target                 = localIndex(edge.target);
                    partEdges.push_back(local);
                }
            }
            const auto partLayout = flowgraph_layout::compute(sizes, partEdges, partOptions, partPreviousY, partFrames);
            float      minX       = std::numeric_limits<float>::max();
            float      minY       = std::numeric_limits<float>::max();
            for (const auto& position : partLayout.positions) {
                minX = std::min(minX, position.x);
                minY = std::min(minY, position.y);
            }
            flowgraph_layout::Size extent;
            for (const auto& [local, i] : std::views::zip(std::views::iota(0UZ), part)) {
                const auto& position = partLayout.positions[local];
                offsetInGroup[i]     = {at.x + position.x - minX, at.y + position.y - minY};
                orientations[i]      = partLayout.orientations[local];
                extent.width         = std::max(extent.width, position.x - minX + nodeSizes[i].width);
                extent.height        = std::max(extent.height, position.y - minY + nodeSizes[i].height);
            }
            return extent;
        };
        std::vector<flowgraph_layout::Size> groupSizes;
        for (const auto& [groupIndex, group] : std::views::zip(std::views::iota(0UZ), groups)) {
            const auto members           = std::views::iota(0UZ, blocks.size()) | std::views::filter([&](std::size_t i) { return groupIndexOf[i] == groupIndex; }) | std::ranges::to<std::vector>();
            const auto branches          = branchesOf(*group);
            const auto head              = std::ranges::find(members, regionHead(*group), [&](std::size_t i) { return static_cast<const UiGraphBlock*>(blocks[i]); });
            const auto withReturnChannel = [&](flowgraph_layout::Size extent, float lanesBeyondExtent) { // as drawOpenGroupFrame widens its frame
                const float growth = head == members.end() ? 0.f : std::max(0.f, lanesBeyondExtent + returnChannelWidth(*group) - insets.side);
                return flowgraph_layout::Size{.width = extent.width + growth, .height = extent.height + growth};
            };
            if (branches.empty() || head == members.end()) {
                const auto  extent     = layOutPart(members, {});
                const float leftGrowth = head == members.end() ? 0.f : std::max(0.f, returnChannelWidth(*group) - insets.side - offsetInGroup[*head].x); // as drawOpenGroupFrame widens its frame left of the head
                for (const std::size_t i : members) {
                    offsetInGroup[i].x += leftGrowth;
                }
                groupSizes.push_back(withReturnChannel({.width = extent.width + leftGrowth, .height = extent.height}, 0.f));
                continue;
            }
            std::vector<std::vector<std::size_t>> rows;
            std::vector<std::size_t>              inRow{*head};
            for (const auto& branch : branches) {
                auto& row = rows.emplace_back();
                for (const std::size_t i : members) {
                    if (std::ranges::contains(branch, blocks[i]) && !std::ranges::contains(inRow, i)) {
                        row.push_back(i);
                        inRow.push_back(i);
                    }
                }
            }
            const auto feedsHead = [&](std::size_t i) { return std::ranges::any_of(edges, [&](const flowgraph_layout::Edge& edge) { return edge.source == i && edge.target == *head; }); };
            const auto unreached = members | std::views::filter([&](std::size_t i) { return !std::ranges::contains(inRow, i); }) | std::ranges::to<std::vector>();
            const auto feeders   = unreached | std::views::filter(feedsHead) | std::ranges::to<std::vector>();
            rows.push_back(unreached | std::views::filter(std::not_fn(feedsHead)) | std::ranges::to<std::vector>());
            const float linkClearance = LookAndFeel::instance().flowgraph.angledLinkStub;
            const auto  isInGroup     = [&](std::size_t i) { return std::ranges::contains(members, i); };
            const auto  portYsOf      = [&](auto keep, auto portY) { return edges | std::views::filter(keep) | std::views::transform(portY) | std::ranges::to<std::vector>(); };
            const auto  entryYs       = portYsOf([&](const flowgraph_layout::Edge& edge) { return edge.target == *head && !isInGroup(edge.source); }, &flowgraph_layout::Edge::targetPortY);
            auto        exitYs        = portYsOf([&](const flowgraph_layout::Edge& edge) { return edge.source == *head && !isInGroup(edge.target); }, &flowgraph_layout::Edge::sourcePortY);
            std::ranges::sort(exitYs);
            const float                  belowEntry  = entryYs.empty() ? 0.f : std::ranges::max(entryYs) + linkClearance; // the head's input link passes above the feeders
            const float                  feedersY    = feeders.empty() ? 0.f : [&] {
                const auto link = std::ranges::min(edges | std::views::filter([&](const flowgraph_layout::Edge& edge) { return edge.target == *head && std::ranges::contains(feeders, edge.source); }), {}, &flowgraph_layout::Edge::targetPortY);
                return std::max(belowEntry, link.targetPortY - link.sourcePortY); // a straight link into the head where it can
            }();
            const flowgraph_layout::Size feedersSize = feeders.empty() ? flowgraph_layout::Size{} : layOutPart(feeders, {0.f, feedersY});
            const float                  headX       = feeders.empty() ? std::max(0.f, returnChannelWidth(*group) - insets.side) : feedersSize.width + options.horizontalNodeSpacing + returnChannelWidth(*group); // the return links rise left of the head
            offsetInGroup[*head]                     = {headX, 0.f};
            const float            rowsX             = headX + nodeSizes[*head].width + options.horizontalNodeSpacing;
            const float            tabHeight         = kTabHeightInFontSizes * fontSize;
            const float            rowGap            = insets.margin + tabHeight; // a lane reaches half a margin around its row, its tabs above
            float                  rowY              = .5f * insets.margin + tabHeight;
            flowgraph_layout::Size extent{.width = headX + nodeSizes[*head].width, .height = std::max(nodeSizes[*head].height, feedersY + feedersSize.height)};
            const auto             drawnRows = branchRowsOf(*group);
            for (const auto& [branch, row] : std::views::zip(std::views::iota(0UZ), rows) | std::views::filter([](const auto& candidate) { return !std::get<1>(candidate).empty(); })) {
                const float above   = .5f * insets.margin + tabHeight + linkClearance;
                const auto  rowSize = layOutPart(row, {rowsX, 0.f});
                float       rowTop  = rowY;
                for (const float exitY : exitYs | std::views::filter([&](float y) { return y > rowTop - above && y < rowTop + rowSize.height + .5f * insets.margin + linkClearance; })) { // the head's link out of the group passes above the row
                    rowTop = exitY + above;
                }
                std::ranges::for_each(row, [&](std::size_t i) { offsetInGroup[i].y += rowTop; });
                const auto  drawnRow   = std::ranges::find_if(drawnRows, [&](const std::vector<std::size_t>& candidate) { return shownBranchOf(*group, candidate) == branch; });
                const float stripWidth = drawnRow == drawnRows.end() ? 0.f : tabStripWidthOf(*group, *drawnRow, insets.margin);
                extent.width           = std::max({extent.width, rowsX + rowSize.width, rowsX + stripWidth - .5f * insets.margin}); // a lane reaches half a margin left of its row
                extent.height          = std::max(extent.height, rowTop + rowSize.height);
                rowY                   = rowTop + rowSize.height + rowGap;
            }
            groupSizes.push_back(withReturnChannel(extent, .5f * insets.margin));
        }

        std::vector<std::size_t>             nodeOf(blocks.size());
        std::vector<flowgraph_layout::Size>  outerSizes;
        std::vector<flowgraph_layout::Frame> outerFrames;
        std::vector<float>                   outerPreviousY;
        const std::vector<float>             previousAcross = acrossOf(previous);
        for (std::size_t i = 0UZ; i < blocks.size(); ++i) {
            if (!groupIndexOf[i]) {
                nodeOf[i] = outerSizes.size();
                outerSizes.push_back(nodeSizes[i]);
                outerFrames.push_back(frames[i]);
                if (!previous.empty()) {
                    outerPreviousY.push_back(previousAcross[i]);
                }
            }
        }
        std::vector<std::size_t> groupNode;
        for (const auto& [groupIndex, extent] : std::views::zip(std::views::iota(0UZ), groupSizes)) {
            groupNode.push_back(outerSizes.size());
            const auto  drawnTitle = _groupTitleWidths.find(groups[groupIndex]->blockUniqueName);
            const float titleWidth = drawnTitle == _groupTitleWidths.end() ? 0.f : drawnTitle->second;
            outerSizes.push_back({.width = std::max(extent.width + 2.f * insets.side, titleWidth), .height = extent.height + insets.top + insets.side});
            outerFrames.push_back(flowgraph_layout::Frame::fixed);
            if (!previous.empty()) {
                const auto membersPreviousY = std::views::iota(0UZ, blocks.size()) | std::views::filter([&](std::size_t i) { return groupIndexOf[i] == groupIndex && std::isfinite(previousAcross[i]); }) | std::views::transform([&](std::size_t i) { return previousAcross[i]; }) | std::ranges::to<std::vector>();
                outerPreviousY.push_back(std::ranges::empty(membersPreviousY) ? std::numeric_limits<float>::quiet_NaN() : std::ranges::min(membersPreviousY) - (options.flow == flowgraph_layout::Flow::topToBottom ? insets.side : insets.top));
            }
        }
        for (std::size_t i = 0UZ; i < blocks.size(); ++i) {
            if (groupIndexOf[i]) {
                nodeOf[i] = groupNode[*groupIndexOf[i]];
            }
        }
        std::vector<flowgraph_layout::Edge> outerEdges;
        for (const flowgraph_layout::Edge& edge : edges) {
            if (groupIndexOf[edge.source] && groupIndexOf[edge.source] == groupIndexOf[edge.target]) {
                continue;
            }
            const auto portYInNode = [&](std::size_t i, float portY) { return groupIndexOf[i] ? insets.top + offsetInGroup[i].y + portY : portY; };
            outerEdges.push_back({.source = nodeOf[edge.source], .target = nodeOf[edge.target], .sourcePortY = portYInNode(edge.source, edge.sourcePortY), .targetPortY = portYInNode(edge.target, edge.targetPortY), .sourceDirectionY = groupIndexOf[edge.source] ? 0.f : edge.sourceDirectionY, .targetDirectionY = groupIndexOf[edge.target] ? 0.f : edge.targetDirectionY});
        }
        const auto               outer = flowgraph_layout::compute(outerSizes, outerEdges, options, outerPreviousY, outerFrames);
        flowgraph_layout::Layout composed{.positions = std::vector<flowgraph_layout::Position>(blocks.size()), .orientations = std::move(orientations), .links = {}};
        for (std::size_t i = 0UZ; i < blocks.size(); ++i) {
            const auto& at = outer.positions[nodeOf[i]];
            if (groupIndexOf[i]) {
                composed.positions[i] = {at.x + insets.side + offsetInGroup[i].x, at.y + insets.top + offsetInGroup[i].y};
            } else {
                composed.positions[i]    = at;
                composed.orientations[i] = outer.orientations[nodeOf[i]];
            }
        }
        return composed;
    };
    // a second pass when interchangeable inputs moved to the ports nearest their sources, a third if that moved them again
    for (std::size_t pass = 0UZ; pass < 3UZ; ++pass) {
        nodeSizes.clear();
        frames.clear();
        portLocations.clear();
        for (std::size_t i = 0UZ; i < blocks.size(); ++i) {
            auto&      block     = *blocks[i];
            const auto blockSize = turnedNodeSize(block, measuredNodeSize(block), orientationOf(block)); // as drawn left to right
            const auto reserved  = turnedNodeSize(block, reservedNodeSize(block), orientationOf(block));
            nodeSizes.push_back({.width = components::uiControlConnectionLabelsWidth(*_graphModel, block) + reserved.x, .height = reserved.y});
            frames.push_back(frameOfBlock(block));
            const auto addPortLocations = [&](std::span<const UiGraphPort* const> orderedPorts, bool isInput) {
                const auto anchors = portAnchorsOfBlock(block, blockSize, isInput ? orderedPorts.size() : 0UZ, isInput ? 0UZ : orderedPorts.size());
                for (std::size_t port = 0UZ; port < orderedPorts.size(); ++port) {
                    const auto  anchor     = anchors ? std::optional((isInput ? anchors->inputs : anchors->outputs)[port]) : std::nullopt;
                    const float pivotY     = anchor ? anchor->position.y + anchor->direction.y * LookAndFeel::instance().flowgraph.pinWidth / 2.f : pinLocalPositionY(port, orderedPorts.size(), blockSize.y, 0.f); // where the link starts, see calculatePinDrawInfo()
                    const float directionY = anchor && std::abs(anchor->direction.y) > 1e-3f ? anchor->direction.y : 0.f;                                                                                           // a side port's, from an angle of 180°, is not exactly 0
                    const bool  isDiagonal = anchor && std::min(std::abs(anchor->direction.x), std::abs(anchor->direction.y)) >= link_routing::Options{}.alignedTolerance;
                    portLocations.emplace(orderedPorts[port], PortLocation{i, pivotY, directionY, isDiagonal});
                }
            };
            addPortLocations(orderedInputPorts(block), true);
            addPortLocations(displayedPorts(block, block.outputPorts(), rootBlock), false);
        }

        std::vector<flowgraph_layout::Edge> layoutEdges;
        const std::vector<CanvasLink>       links = canvasLinks(rootBlock);
        layoutEdges.reserve(links.size());
        for (const CanvasLink& link : links) {
            const auto source = portLocations.find(link.source);
            const auto target = portLocations.find(link.sink);
            if (source != portLocations.end() && target != portLocations.end() && !isReturnIntoRegionHead(*link.sink)) { // a return would turn the body to face its head
                const LinkStyle style    = LookAndFeel::instance().flowgraph.linkStyle;
                const bool      isCurved = style == LinkStyle::Curved || isEventDataType(link.source->portType) || (style == LinkStyle::Auto && (source->second.isDiagonal || target->second.isDiagonal));
                layoutEdges.push_back({.source = source->second.nodeIndex, .target = target->second.nodeIndex, .sourcePortY = source->second.y, .targetPortY = target->second.y, .sourceDirectionY = source->second.directionY, .targetDirectionY = target->second.directionY, .curved = isCurved});
            }
        }
        if (!flow) {
            const auto isInsideOneGroup = [&](const flowgraph_layout::Edge& edge) { return blocks[edge.source]->parentBlock != &rootBlock && blocks[edge.source]->parentBlock == blocks[edge.target]->parentBlock; }; // an open group's blocks run left to right
            const auto drawnSizes       = blocks | std::views::transform([this](const UiGraphBlock* block) { return flowgraph_layout::Size{measuredNodeSize(*block).x, measuredNodeSize(*block).y}; }) | std::ranges::to<std::vector>();
            const auto betweenNodes     = layoutEdges | std::views::filter(std::not_fn(isInsideOneGroup)) | std::ranges::to<std::vector>();
            flow                        = flowgraph_layout::placedFlow(drawn, drawnSizes, betweenNodes);
            options.flow                = *flow;
        }
        layout                = layOutWithGroups(layoutEdges);
        const auto& positions = layout.positions;
        if (pass == 2UZ) {
            break;
        }

        bool reordered = false;
        for (std::size_t i = 0UZ; i < blocks.size(); ++i) {
            UiGraphBlock& block = *blocks[i];
            if (!hasInterchangeableInputs(block)) {
                continue;
            }
            const auto                        inputs          = displayedPorts(block, block.inputPorts(), rootBlock);
            const auto                        blockSize       = turnedNodeSize(block, turnedNodeSize(block, measuredNodeSize(block), orientationOf(block)), layout.orientations[i]);
            const auto                        anchors         = portAnchorsOfBlock(block, blockSize, inputs.size(), 0UZ, layout.orientations[i]);
            const auto                        anchorAt        = [&](std::size_t port) { return anchors ? flowgraph_layout::Position{anchors->inputs[port].position.x, anchors->inputs[port].position.y} : flowgraph_layout::Position{0.f, pinLocalPositionY(port, inputs.size(), blockSize.y, 0.f)}; };
            const auto                        alongFlow       = [&options](flowgraph_layout::Position at) { return options.flow == flowgraph_layout::Flow::topToBottom ? flowgraph_layout::Position{at.y, at.x} : at; };
            const auto                        anchorPositions = std::views::iota(0UZ, inputs.size()) | std::views::transform(anchorAt) | std::views::transform(alongFlow) | std::ranges::to<std::vector>();
            std::vector<std::optional<float>> sourceY(inputs.size());
            for (const CanvasLink& link : links) {
                const auto input  = std::ranges::find(inputs, link.sink);
                const auto source = portLocations.find(link.source);
                if (input != inputs.end() && source != portLocations.end()) {
                    const std::size_t                 node                    = source->second.nodeIndex;
                    const flowgraph_layout::Position& at                      = node < drawn.size() && std::isfinite(drawn[node].x) ? drawn[node] : positions[node];
                    const float                       turnedPortX             = source->second.y / std::max(1.f, nodeSizes[node].height) * flowgraph_layout::turnedSize(nodeSizes[node], frames[node]).width;
                    sourceY[static_cast<std::size_t>(input - inputs.begin())] = options.flow == flowgraph_layout::Flow::topToBottom ? at.x + turnedPortX : at.y + source->second.y; // the leftmost source feeds the leftmost anchor
                }
            }
            auto order = flowgraph_layout::interchangeableInputOrder(anchorPositions, sourceY);
            if (auto& stored = _inputOrders[block.blockUniqueName]; stored != order) {
                stored    = std::move(order);
                reordered = true;
            }
        }
        if (!reordered) {
            break;
        }
    }
    return {std::move(layout.positions), std::move(layout.orientations)};
}

bool FlowgraphEditor::isEveryNodeMeasured(const UiGraphBlock& rootBlock, bool withHiddenTabs) const {
    return std::ranges::all_of(nodeBlocks(rootBlock, showUiControlBlocks, withHiddenTabs), [this](const UiGraphBlock* block) { return _measuredNodeSizes.contains(block->blockUniqueName); });
}

bool FlowgraphEditor::anyNodesOverlap(std::span<UiGraphBlock* const> blocks) const {
    const auto rects         = blocks | std::views::transform([](const UiGraphBlock* block) {
        const auto   id       = ax::NodeEditor::NodeId(block);
        const ImVec2 position = ax::NodeEditor::GetNodePosition(id);
        return ImRect(position + ImVec2{1.f, 1.f}, position + ax::NodeEditor::GetNodeSize(id) - ImVec2{1.f, 1.f}); // touching is no overlap
    }) | std::ranges::to<std::vector>();
    const auto overlapAny    = [](std::span<const ImRect> each) { return std::ranges::any_of(std::views::iota(0UZ, each.size()), [each](std::size_t i) { return std::ranges::any_of(each.subspan(i + 1UZ), [&](const ImRect& other) { return each[i].Overlaps(other); }); }); };
    const bool anyPlacedFree = std::ranges::any_of(blocks, [](const UiGraphBlock* block) { return !block->storedXY.has_value(); });
    return overlapAny(rects) || (anyPlacedFree && overlapAny(_laneFrames)); // a lane added beside the others is placed free, its frame may cover a neighbour's; a saved layout keeps its frames
}

float FlowgraphEditor::reservedBottomPixels() const { return showEditorControls ? calculateControlsBarHeight() + LookAndFeel::instance().flowgraph.controlsBarPadding : 0.f; }

float FlowgraphEditor::reservedTopPixels() const { return _editorLevel > 0UZ ? calculateControlsBarHeight() + LookAndFeel::instance().flowgraph.controlsBarPadding : 0.f; }

void FlowgraphEditor::applyPinchZoom() {
    using Touch          = TouchHandler<>;
    auto*        context = imw::node_editor::toEditorContextInternal(_editorPtr);
    const ImRect canvas  = context->GetRect();
    if (!Touch::isTwoFingerGesture(std::chrono::system_clock::now()) || !canvas.Contains(Touch::gestureCentre)) {
        _pinch.reset();
        _pinchDistanceAtZoomLimit.reset();
        return;
    }
    constexpr float kPinchSpreadPastZoomLimit = 1.25f; // finger distance ratio past the closest or farthest view that changes the level
    const Pinch     pinch                     = Touch::currentPinch();
    const auto      previous                  = std::exchange(_pinch, pinch);
    const auto&     flowgraph                 = LookAndFeel::instance().flowgraph;
    const float     scale                     = context->GetView().Scale;
    if (scale < .99f * flowgraph.maximumZoom && scale > 1.01f * flowgraph.minimumZoom) {
        _pinchDistanceAtZoomLimit.reset();
    } else if (!_pinchDistanceAtZoomLimit) {
        _pinchDistanceAtZoomLimit = pinch.distance;
    } else if (const float spread = pinch.distance / *_pinchDistanceAtZoomLimit; spread > kPinchSpreadPastZoomLimit || spread * kPinchSpreadPastZoomLimit < 1.f) {
        if (zoomThroughGroups(spread - 1.f, Touch::gestureCentre)) {
            _pinch.reset();
            _pinchDistanceAtZoomLimit.reset();
            return;
        }
    }
    if (!previous) {
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    } else if (previous->distance > 0.f && pinch.distance > 0.f) {
        const ImRect view = pinchedView(context->GetViewRect(), canvas, *previous, pinch, LookAndFeel::instance().flowgraph.minimumZoom, LookAndFeel::instance().flowgraph.maximumZoom);
        navigateWithoutMargin(view, view.GetSize(), 0.f);
    }
}

bool FlowgraphEditor::zoomThroughGroups(float zoomSteps, ImVec2 screenPosition) {
    constexpr double kGroupZoomPauseSeconds = .4; // one level per gesture
    const double     now                    = ImGui::GetTime();
    const auto*      context                = imw::node_editor::toEditorContextInternal(_editorPtr);
    if (!gAppState.zoomIntoGroups || zoomSteps == 0.f || !context->GetRect().Contains(screenPosition) || rootBlock() == nullptr) {
        return false;
    }
    if (now < _groupZoomPausedUntilSeconds) {
        _groupZoomPausedUntilSeconds = now + kGroupZoomPauseSeconds;
        return false;
    }
    const auto&  flowgraph = LookAndFeel::instance().flowgraph;
    const float  scale     = context->GetView().Scale;
    const ImVec2 inCanvas  = ax::NodeEditor::ScreenToCanvas(screenPosition);
    if (zoomSteps > 0.f && scale >= .99f * flowgraph.maximumZoom) {
        const std::vector<UiGraphBlock*> nodes = nodeBlocks(*rootBlock(), showUiControlBlocks);
        if (const auto group = std::ranges::find_if(nodes, [&](const UiGraphBlock* block) { return isPeekable(*rootBlock(), *block) && nodeRectInCanvas(*block).Contains(inCanvas); }); group != nodes.end()) {
            _groupZoomPausedUntilSeconds = now + kGroupZoomPauseSeconds;
            requestGraphEdit(*group);
            return true;
        }
    } else if (zoomSteps < 0.f && scale <= 1.01f * flowgraph.minimumZoom && _editorLevel > 0UZ && requestLeave) {
        _groupZoomPausedUntilSeconds = now + kGroupZoomPauseSeconds;
        requestLeave();
        return true;
    }
    return false;
}

void FlowgraphEditor::applyOneFingerPan() {
    using Touch        = TouchHandler<>;
    const auto pressed = std::ranges::find(Touch::fingerPressed, true);
    if (Touch::nFingers != 1UZ || pressed == Touch::fingerPressed.end()) {
        _oneFingerPan.reset();
        return;
    }
    auto*        context = imw::node_editor::toEditorContextInternal(_editorPtr);
    const ImRect canvas  = context->GetRect();
    const ImVec2 finger  = Touch::fingerPos[static_cast<std::size_t>(std::distance(Touch::fingerPressed.begin(), pressed))];
    if (!_oneFingerPan) {
        const bool pressedOnEmptyCanvas = canvas.Contains(finger) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ax::NodeEditor::GetHoveredNode().Get() == 0 && ax::NodeEditor::GetHoveredPin().Get() == 0 && ax::NodeEditor::GetHoveredLink().Get() == 0;
        _oneFingerPan                   = OneFingerPan{.canvasPointUnderFinger = ax::NodeEditor::ScreenToCanvas(finger), .pressedAt = finger, .pressedOnEmptyCanvas = pressedOnEmptyCanvas};
        return;
    }
    if (!_oneFingerPan->pressedOnEmptyCanvas) {
        return;
    }
    if (!_oneFingerPan->dragging) {
        const ImVec2 moved = finger - _oneFingerPan->pressedAt;
        if (std::hypot(moved.x, moved.y) <= ImGui::GetIO().MouseDragThreshold) {
            return;
        }
        _oneFingerPan->dragging  = true;
        Touch::gestureDragActive = true;
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    }
    const ImVec2 viewSize = context->GetViewRect().GetSize();
    const ImVec2 position = _oneFingerPan->canvasPointUnderFinger - (finger - canvas.Min) * (viewSize.x / canvas.GetWidth());
    navigateWithoutMargin(ImRect(position, position + viewSize), viewSize, 0.f);
}

ImVec2 FlowgraphEditor::measuredNodeSize(const UiGraphBlock& block) const {
    const auto measured = _measuredNodeSizes.find(block.blockUniqueName);
    return measured != _measuredNodeSizes.end() ? measured->second : ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(std::addressof(block)));
}

ImVec2 FlowgraphEditor::reservedNodeSize(const UiGraphBlock& block) const {
    ImVec2 reserved = measuredNodeSize(block);
    if (!showsBranchesInRows(block.parentBlock)) {
        for (const UiGraphBlock* twin : stackTwinsOf(block)) {
            reserved = ImMax(reserved, measuredNodeSize(*twin));
        }
    }
    return reserved;
}

void FlowgraphEditor::fitIntoView(const UiGraphBlock& rootBlock) const {
    const std::vector<UiGraphBlock*> blocks        = nodeBlocks(rootBlock, showUiControlBlocks);
    const std::vector<UiGraphBlock*> controlBlocks = showUiControlBlocks ? uiControlBlocks(*_graphModel) : std::vector<UiGraphBlock*>{};
    if (blocks.empty() && controlBlocks.empty()) {
        return;
    }
    ImRect     bounds(ImVec2(std::numeric_limits<float>::max(), std::numeric_limits<float>::max()), ImVec2(std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()));
    const auto addNode = [this, &bounds](const UiGraphBlock* block, float margin) {
        const auto blockId  = ax::NodeEditor::NodeId(block);
        const auto position = ax::NodeEditor::GetNodePosition(blockId);
        bounds.Add(ImRect(position - ImVec2{margin + components::uiControlConnectionLabelsWidth(*_graphModel, *block), margin}, position + measuredNodeSize(*block) + ImVec2{margin, margin + components::uiControlTargetListHeight(*block)}));
    };
    std::ranges::for_each(blocks, [&addNode](const UiGraphBlock* block) { addNode(block, 0.f); });
    std::ranges::for_each(controlBlocks, [&addNode](const UiGraphBlock* block) { addNode(block, LookAndFeel::instance().flowgraph.uiControlRegionGap); });
    if (_editorLevel > 0) {
        ImFont*     font        = LookAndFeel::instance().fontSmall();
        const auto  labelWidth  = [font](const PortOnFrame& onFrame) { return font->CalcTextSizeA(font->LegacySize, FLT_MAX, 0.f, onFrame.label.c_str()).x; };
        const float widestLabel = std::ranges::fold_left(portsOnFrame() | std::views::transform(labelWidth), 0.f, [](float a, float b) { return std::max(a, b); });
        bounds.Expand(ImVec2(widestLabel + 2.f * LookAndFeel::instance().flowgraph.pinWidth, 0.f));
    }

    if (_keepViewIfShown) {
        const auto* context             = imw::node_editor::toEditorContextInternal(_editorPtr);
        ImRect      shown               = context->GetViewRect();
        const float canvasUnitsPerPixel = shown.GetHeight() / std::max(1.f, context->GetRect().GetHeight());
        shown.Min.y += reservedTopPixels() * canvasUnitsPerPixel;
        shown.Max.y -= reservedBottomPixels() * canvasUnitsPerPixel;
        if (shown.Contains(bounds)) {
            return;
        }
    }
    const ImVec2 viewSize      = ax::NodeEditor::GetScreenSize();
    const float  usableHeight  = std::max(1.f, viewSize.y - reservedTopPixels() - reservedBottomPixels());
    const float  contentMargin = std::max(bounds.GetWidth(), bounds.GetHeight()) * kNavigationZoomMargin * 0.5f;
    const float  zoom          = std::min({1.f, viewSize.x / (bounds.GetWidth() + 2.f * contentMargin), usableHeight / (bounds.GetHeight() + 2.f * contentMargin)});

    const ImVec2 visibleSize = viewSize / zoom;
    const float  visibleTop  = bounds.GetCenter().y - (0.5f * usableHeight + reservedTopPixels()) / zoom;
    const ImRect visible(ImVec2(bounds.GetCenter().x - 0.5f * visibleSize.x, visibleTop), ImVec2(bounds.GetCenter().x + 0.5f * visibleSize.x, visibleTop + visibleSize.y));
    navigateWithoutMargin(visible, visibleSize);
}

void FlowgraphEditor::focusOnBlockWithDefaultZoomLevel(const UiGraphBlock& block) const {
    const auto   blockId  = ax::NodeEditor::NodeId(std::addressof(block));
    const ImVec2 position = ax::NodeEditor::GetNodePosition(blockId);
    const ImVec2 size     = measuredNodeSize(block);

    const ImVec2 viewSize = ax::NodeEditor::GetScreenSize();
    const ImVec2 centre   = position + size * 0.5f;
    navigateWithoutMargin(ImRect(centre - viewSize * 0.5f, centre + viewSize * 0.5f), viewSize);
}

void FlowgraphEditor::updateBlockDrag(const UiGraphBlock& root) {
    const auto openRegions = root.childBlocks | std::views::filter([](const auto& child) { return isOpenRegion(*child); }) | std::views::transform([](const auto& child) { return child.get(); }) | std::ranges::to<std::vector<const UiGraphBlock*>>();
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        _blockDrag.reset();
        const auto* hovered = hoveredBlock();
        if (hovered != nullptr && (hovered->parentBlock == &root || canvasNodeOf(hovered, root) != hovered) && !isRegion(*hovered)) {
            _blockDrag = BlockDrag{.block = hovered, .framesAtStart = openRegions | std::views::transform([this](const UiGraphBlock* region) { return std::pair{region, nodeRectInCanvas(*region)}; }) | std::ranges::to<std::vector>(), .startedAt = hovered->storedXY};
        }
        return;
    }
    if (!_blockDrag) {
        return;
    }
    if (ImGui::IsMouseDragging(ImGuiMouseButton_Left) && ax::NodeEditor::GetSelectedObjectCount() <= 1) {
        _blockDrag->dropped = dropLinksOf(*_blockDrag->block);
        return;
    }
    if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        return;
    }
    const BlockDrag drag = *std::exchange(_blockDrag, std::nullopt);
    if (!ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left) || ax::NodeEditor::GetSelectedObjectCount() > 1) {
        return;
    }
    const ImRect node = nodeRectInCanvas(*drag.block);
    if (isRegionMember(*drag.block)) {
        const auto start = std::ranges::find(drag.framesAtStart, drag.block->parentBlock, &std::pair<const UiGraphBlock*, ImRect>::first);
        if (start != drag.framesAtStart.end() && !start->second.Overlaps(node)) {
            editRegion("Undo move out", regionMoveOutOf(*drag.block, node.Min.x, node.Min.y));
        }
        return;
    }
    if (drag.block->parentBlock != &root) { // it stays in its group
        return;
    }
    for (const auto& [region, frame] : drag.framesAtStart) {
        if (!frame.Contains(node.GetCenter())) {
            continue;
        }
        if (const auto link = nearestRegionLink(*region, node.GetCenter())) {
            editRegion("Undo move in", regionMoveInOf(*drag.block, *link->first, *link->second, node.Min.x, node.Min.y));
        }
        return;
    }
    const bool pullsOut = ImGui::GetIO().KeyAlt && ImGui::GetIO().MouseSource == ImGuiMouseSource_Mouse;
    if (pullsOut) {
        const auto joins = neighbourJoinsOf(*drag.block);
        if (joins.empty()) {
            components::Notification::info(std::format("'{}' only moved: a block leaves a chain with one linked input and one linked output of the same type.", drag.block->blockName));
            return;
        }
        LinkEdit   edit;
        const auto touchesBlock = [&drag](const UiGraphEdge& edge) { return edge.edgeSourcePort != nullptr && edge.edgeDestinationPort != nullptr && (edge.edgeSourcePort->ownerBlock == drag.block || edge.edgeDestinationPort->ownerBlock == drag.block); };
        for (const UiGraphEdge& edge : root.childEdges | std::views::filter(touchesBlock)) {
            edit.unlinkedSinks.push_back(linkEndOf(*edge.edgeDestinationPort));
        }
        for (const auto& [source, sink] : joins) {
            edit.links.emplace_back(linkEndOf(*source), linkEndOf(*sink));
        }
        const bool wasIdle = !_pendingFlowgraphEdit;
        editLinks("Undo pull out", std::move(edit));
        if (wasIdle && _pendingFlowgraphEdit && drag.startedAt) {
            _pendingFlowgraphEdit->undonePosition = std::pair{drag.block->blockUniqueName, *drag.startedAt};
        }
        return;
    }
    if (drag.dropped) {
        editLinks("Undo link", *drag.dropped);
    }
}

std::optional<FlowgraphEditor::LinkEdit> FlowgraphEditor::dropLinksOf(const UiGraphBlock& block) {
    const UiGraphBlock* root         = rootBlock();
    const auto          isLinkTo     = [&block](const UiGraphEdge& edge) { return (edge.edgeSourcePort != nullptr && edge.edgeSourcePort->ownerBlock == &block) || (edge.edgeDestinationPort != nullptr && edge.edgeDestinationPort->ownerBlock == &block); };
    const bool          isInsertable = block.parentBlock == root && !block.isUiControl() && !std::ranges::any_of(root->childEdges, isLinkTo);
    if (!isInsertable) {
        return std::nullopt;
    }
    const auto  fits     = [this](const UiGraphPort& source, const UiGraphPort& sink) { return source.portType == sink.portType && linkCheckOf(source, sink).has_value(); }; // equal types: no converter is probed
    const auto& palette  = LookAndFeel::instance().palette().flowgraph;
    const float strength = LookAndFeel::instance().flowgraph.highlightThickness;
    auto*       drawList = ImGui::GetWindowDrawList();
    const auto  centre   = nodeRectInCanvas(block).GetCenter();
    const auto  isUnder  = [&](const std::vector<ImVec2>& path) { return std::ranges::any_of(std::views::zip(path, path | std::views::drop(1)), [&](const auto& run) { return nodeRectInCanvas(block).Contains(ImLineClosestPoint(std::get<0>(run), std::get<1>(run), centre)); }); };
    for (const UiGraphEdge& edge : root->childEdges) {
        const auto path = _linkPaths.find(&edge);
        if (edge.edgeSourcePort == nullptr || edge.edgeDestinationPort == nullptr || path == _linkPaths.end() || !isUnder(path->second)) {
            continue;
        }
        const auto input  = std::ranges::find_if(block._inputPorts, [&](const UiGraphPort& port) { return fits(*edge.edgeSourcePort, port); });
        const auto output = std::ranges::find_if(block._outputPorts, [&](const UiGraphPort& port) { return fits(port, *edge.edgeDestinationPort); });
        if (input == block._inputPorts.end() || output == block._outputPorts.end()) {
            continue;
        }
        drawList->AddPolyline(path->second.data(), static_cast<int>(path->second.size()), ImGui::ColorConvertFloat4ToU32(palette.linkHighlighted), ImDrawFlags_None, 3.f * strength);
        return LinkEdit{.unlinkedSinks = {linkEndOf(*edge.edgeDestinationPort)}, .links = {{linkEndOf(*edge.edgeSourcePort), linkEndOf(*input)}, {linkEndOf(*output), linkEndOf(*edge.edgeDestinationPort)}}};
    }
    const auto                                                       isLinked = [root](const UiGraphPort& port) { return std::ranges::any_of(root->childEdges, [&port](const UiGraphEdge& edge) { return edge.edgeSourcePort == &port; }); };
    const float                                                      reach    = kSuggestedLinkReachInFontSizes * ImGui::GetFontSize();
    float                                                            nearest  = reach;
    std::optional<std::pair<const UiGraphPort*, const UiGraphPort*>> suggested;
    for (const UiGraphPort& input : block._inputPorts) {
        const auto inputAt = _pinPivots.find(&input);
        for (const auto& other : root->childBlocks | std::views::filter([&block](const auto& candidate) { return candidate.get() != &block && !candidate->isHidden(); })) {
            for (const UiGraphPort& output : other->_outputPorts) {
                const auto outputAt = _pinPivots.find(&output);
                if (inputAt == _pinPivots.end() || outputAt == _pinPivots.end() || isLinked(output) || !fits(output, input)) {
                    continue;
                }
                if (const float distance = std::sqrt(ImLengthSqr(inputAt->second - outputAt->second)); distance < nearest) {
                    nearest   = distance;
                    suggested = std::pair{&output, &input};
                }
            }
        }
    }
    if (!suggested) {
        return std::nullopt;
    }
    const ImVec4 faint{palette.linkHighlighted.x, palette.linkHighlighted.y, palette.linkHighlighted.z, palette.linkHighlighted.w * .5f};
    drawList->AddLine(_pinPivots.at(suggested->first), _pinPivots.at(suggested->second), ImGui::ColorConvertFloat4ToU32(faint), strength);
    return LinkEdit{.links = {{linkEndOf(*suggested->first), linkEndOf(*suggested->second)}}};
}

std::expected<FlowgraphEditor::LinkEdit, std::string> FlowgraphEditor::connectionOf(const UiGraphBlock& first, const UiGraphBlock& second) {
    const auto isLinked = [links = canvasLinks(*rootBlock())](const UiGraphPort& port) { return std::ranges::any_of(links, [&port](const CanvasLink& link) { return link.source == &port || link.sink == &port; }); }; // a region's member port fed through the region's port included
    const auto freeOf   = [&isLinked](const std::vector<UiGraphPort>& ports) { return ports | std::views::filter([&isLinked](const UiGraphPort& port) { return !isEventDataType(port.portType) && !isLinked(port); }) | std::views::transform([](const UiGraphPort& port) { return &port; }) | std::ranges::to<std::vector>(); };
    const auto pairsOf  = [&](const UiGraphBlock& from, const UiGraphBlock& to) {
        LinkEdit edit;
        auto     inputs = freeOf(to._inputPorts);
        for (const UiGraphPort* output : freeOf(from._outputPorts)) {
            const auto input = std::ranges::find_if(inputs, [&](const UiGraphPort* candidate) { return output->portType == candidate->portType && linkCheckOf(*output, *candidate).has_value(); });
            if (input != inputs.end()) {
                edit.links.emplace_back(linkEndOf(*output), linkEndOf(**input));
                inputs.erase(input);
            }
        }
        return edit;
    };
    const auto alongFlow  = [this](const UiGraphBlock& block) { return flowgraph_layout::isTurned(orientationOf(block)) ? nodeRectInCanvas(block).Min.y : nodeRectInCanvas(block).Min.x; };
    const bool firstLeads = alongFlow(first) <= alongFlow(second);
    LinkEdit   forward    = firstLeads ? pairsOf(first, second) : pairsOf(second, first);
    if (!forward.links.empty()) {
        return forward;
    }
    LinkEdit backward = firstLeads ? pairsOf(second, first) : pairsOf(first, second);
    if (!backward.links.empty()) {
        return backward;
    }
    return std::unexpected(std::format("'{}' and '{}' have no free ports of one type to link.", first.blockName, second.blockName));
}

std::optional<std::pair<const UiGraphPort*, const UiGraphPort*>> FlowgraphEditor::nearestRegionLink(const UiGraphBlock& region, ImVec2 point) const {
    std::optional<std::pair<const UiGraphPort*, const UiGraphPort*>> nearest;
    float                                                            nearestDistance = std::numeric_limits<float>::max();
    for (const UiGraphEdge& edge : region.childEdges) {
        const auto path = _linkPaths.find(&edge);
        if (path == _linkPaths.end()) {
            continue;
        }
        for (const auto& [from, to] : std::views::zip(path->second, path->second | std::views::drop(1))) {
            if (const float distance = ImLengthSqr(point - ImLineClosestPoint(from, to, point)); distance < nearestDistance) {
                nearestDistance = distance;
                nearest         = std::pair{edge.edgeSourcePort, edge.edgeDestinationPort};
            }
        }
    }
    return nearest;
}

bool FlowgraphEditor::refusesStructureEdit(const UiGraphBlock& block) const {
    const auto refusal = structureRefusalOf(block, *rootBlock());
    if (refusal) {
        components::Notification::warning(*refusal);
    }
    return refusal.has_value();
}

void FlowgraphEditor::deleteBlock(const UiGraphBlock& block) {
    if (refusesStructureEdit(block)) {
        return;
    }
    if (isRegionMember(block)) {
        editRegion("Undo delete", regionMemberRemovalOf(block));
        return;
    }
    LinkEdit joins;
    for (const auto& [source, sink] : neighbourJoinsOf(block)) {
        joins.links.emplace_back(linkEndOf(*source), linkEndOf(*sink));
    }
    editRunningGraph("Undo delete", [this, uniqueName = block.blockUniqueName, joins = std::move(joins)] {
        if (!joins.links.empty() && !sendLinkSteps(joins, {})) { // onto the block's sinks: GR4 supersedes its links there, so its source never lacks a reader
            return false;
        }
        return requestBlockDeletion(uniqueName); // queued behind the first join; the other joins reach inputs the removal freed
    });
}

void FlowgraphEditor::replaceBlock(const UiGraphBlock& block, std::string type) {
    if (refusesStructureEdit(block)) {
        return;
    }
    const auto kept = settingsKeptOf(Dashboard::globalBlockRegistryWithPlugins(), block, type);
    if (!kept) {
        components::Notification::warning(std::format("{} cannot be made here.", type));
        return;
    }
    if (isRegionMember(block)) {
        const auto ports = portsOf(Dashboard::globalBlockRegistryWithPlugins(), type);
        editRegion("Undo replace", regionMemberReplacementOf(block, type, *kept, ports.value_or(DeclaredPorts{})));
        return;
    }
    editRunningGraph("Undo replace", [this, uniqueName = block.blockUniqueName, type = std::move(type), kept = *kept] {
        const UiGraphBlock* replaced = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block;
        const auto          owner    = replaced == nullptr ? std::nullopt : ownersFor(*replaced);
        if (owner) {
            _graphModel->sendMessage(replaceBlockMessage(*owner, *replaced, type, kept));
        }
        return owner.has_value();
    });
}

void FlowgraphEditor::addLane(LaneCopy copy) {
    editFlowgraph("Undo new lane", [copy = std::move(copy)](gr::property_map& flowGraph) { return withLaneAdded(flowGraph, copy).transform(asFileToApply); });
}

void FlowgraphEditor::editRegion(std::string undoLabel, const std::expected<RegionEdit, std::string>& edit) {
    if (!edit) {
        components::Notification::warning(edit.error());
        return;
    }
    if (!std::exchange(_regionEditRestartShown, true)) {
        components::Notification::info("A region's body changes by reloading the flow graph: the whole stream restarts, and Ctrl+Z undoes it.");
    }
    const UiGraphBlock* region     = _graphModel->recursiveFindBlockByUniqueName(edit->regionUniqueName).block;
    const bool          drawsStack = region != nullptr && !showsBranchesInRows(region);
    const RegionEdit    regionEdit = drawsStack ? mirroredInStack(*region, *edit) : *edit;
    const auto          isStacked  = [&](const std::string& name) { // a block of a row standing for more than one branch
        const auto member = std::ranges::find(region->childBlocks, name, [](const auto& candidate) { return candidate->blockName; });
        return member != region->childBlocks.end() && !stackTwinsOf(**member).empty();
    };
    const bool reachesEachOfStack = regionEdit.removedMembers.size() != edit->removedMembers.size() || regionEdit.links.size() != edit->links.size();
    const bool renumbersBranches  = !edit->settings.empty(); // a branch's removal or addition: no change of one stacked branch
    const bool touchesStackedRow  = std::ranges::any_of(edit->moved, [&](const RegionEdit::Move& move) { return isStacked(move.block); }) || std::ranges::any_of(edit->links, [&](const auto& link) { return (link.first.inside && isStacked(link.first.block)) || (link.second.inside && isStacked(link.second.block)); });
    const bool changesOneOfStack  = drawsStack && !reachesEachOfStack && !renumbersBranches && touchesStackedRow;
    if (changesOneOfStack && gAppState.oneOfStackedEdit == OneOfStackedEdit::Refuse) {
        components::Notification::warning("This changes one of several tabbed branches: show them side by side to change one alone.");
        return;
    }
    if (changesOneOfStack && gAppState.oneOfStackedEdit == OneOfStackedEdit::Ask) {
        _askedOneOfStackedEdit.emplace(std::move(undoLabel), regionEdit);
        return;
    }
    applyRegionEdit(std::move(undoLabel), regionEdit);
}

void FlowgraphEditor::applyRegionEdit(std::string undoLabel, const RegionEdit& edit) {
    editFlowgraph(std::move(undoLabel), [edit](gr::property_map& flowGraph) { return withRegionEdited(flowGraph, edit).transform(asFileToApply); });
}

void FlowgraphEditor::drawLaneRenamePopup() {
    if (!_renamedLane) {
        return;
    }
    ImGui::OpenPopup("Lane context");
    if (auto popup = Popup("Lane context", PopupOptions{.flags = PopupFlags::WantsExclusiveFocus | PopupFlags::Modal, .desktopWindowFlags = ImGuiWindowFlags_AlwaysAutoResize})) {
        ImGui::Text("Enter the context the lane runs:");
        ImGui::InputText("##Input", &_renamedLane->context);

        {
            imw::Disabled _(_renamedLane->context.empty());
            if (textButton("OK")) {
                const UiGraphBlock* region  = _graphModel->recursiveFindBlockByUniqueName(_renamedLane->regionUniqueName).block;
                auto                renamed = region == nullptr ? std::unexpected(std::string("The lanes are gone.")) : laneRenamedOf(*region, _renamedLane->lane, _renamedLane->context);
                if (renamed) {
                    editFlowgraph("Undo lane rename", [rename = std::move(*renamed)](gr::property_map& flowGraph) { return withLaneRenamed(flowGraph, rename).transform(asFileToApply); });
                } else {
                    components::Notification::warning(renamed.error());
                }
                _renamedLane.reset();
            }
        }
        ImGui::SameLine();
        if (textButton("Cancel")) {
            _renamedLane.reset();
        }
    }
}

void FlowgraphEditor::drawOneOfStackedEditPopup() {
    if (!_askedOneOfStackedEdit) {
        return;
    }
    constexpr static const char* kPopupId = "##One of stacked branches";
    ImGui::OpenPopup(kPopupId);
    const auto popupResult = components::beginYesNoPopup(kPopupId, {.yesText = "Change this branch", .noText = "Cancel", .titleText = "This changes only the shown tab's branch, which then leaves its tabs."}, ImGuiWindowFlags_AlwaysAutoResize);
    if (components::isPopupConfirmed(popupResult)) {
        applyRegionEdit(_askedOneOfStackedEdit->first, _askedOneOfStackedEdit->second);
    }
    if (components::isPopupOpen(popupResult)) {
        endPopup();
    }
    if (!ImGui::IsPopupOpen(kPopupId)) {
        _askedOneOfStackedEdit.reset();
    }
}

bool FlowgraphEditor::requestBlockDeletion(const std::string& blockName) {
    const auto owner = ownersOf(blockName);
    if (owner) {
        _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kRemoveBlock, {{gr::message::key::kUniqueName, blockName}}, blockName));
    }
    return owner.has_value();
}

std::vector<const UiGraphBlock*> FlowgraphEditor::groupableBlocks(const std::vector<std::string>& uniqueNames) const {
    // ui control blocks are special and can only exist in the root graph
    const auto blockNamed  = [this](const std::string& uniqueName) -> const UiGraphBlock* { return _graphModel->recursiveFindBlockByUniqueName(uniqueName).block; };
    const auto isGroupable = [](const UiGraphBlock* block) { return block != nullptr && !block->isUiControl(); };
    const auto isInGroup   = [root = rootBlock()](const UiGraphBlock* block) { return block->parentBlock != root && !isRegionMember(*block); }; // open in place: grouped once it is entered
    const auto blocks      = uniqueNames | std::views::transform(blockNamed) | std::views::filter(isGroupable) | std::ranges::to<std::vector>();
    return std::ranges::any_of(blocks, isInGroup) ? std::vector<const UiGraphBlock*>{} : blocks;
}

bool FlowgraphEditor::requestBlocksGrouping(std::string graphType, const std::vector<std::string>& uniqueNames) {
    auto       members = groupableBlocks(uniqueNames);
    const auto owner   = ownersForRoot();
    if (members.empty() || !owner) {
        return false;
    }
    if (std::ranges::any_of(members, [](const UiGraphBlock* member) { return isRegionMember(*member); })) {
        components::Notification::warning(std::string(kRegionBodyIsReadOnly));
        return false;
    }
    makeCurrent();
    const auto positionOf = [](const UiGraphBlock* block) { return ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(block)); };
    const auto isDrawn    = [&positionOf](const UiGraphBlock* block) { return positionOf(block).x != FLT_MAX; }; // the node editor's answer for a node not drawn yet
    std::ranges::sort(members, {}, [&positionOf](const UiGraphBlock* block) { return positionOf(block).x; });
    const ImVec2 topLeft = std::ranges::fold_left(members | std::views::filter(isDrawn) | std::views::transform(positionOf), positionOf(members.front()), [](ImVec2 corner, ImVec2 position) { return ImMin(corner, position); });

    const std::string firstName = withoutNamespaceQualifiers(members.front()->blockName);
    const std::string lastName  = withoutNamespaceQualifiers(members.back()->blockName);
    std::string       groupName = firstName;
    if (members.size() == 2UZ) {
        groupName = std::format("{} → {}", firstName, lastName);
    } else if (members.size() > 2UZ) {
        groupName = std::format("{} → … ({} blocks)", firstName, members.size());
    }
    gr::Tensor<gr::pmt::Value> names(gr::extents_from, {members.size()});
    for (std::size_t i = 0; i < members.size(); ++i) {
        names[i] = members[i]->blockUniqueName;
        if (!isDrawn(members[i])) {
            continue;
        }
        auto constraints = gr::getProperty<gr::property_map>(members[i]->blockSettings, "ui_constraints").value_or(gr::property_map{});
        constraints["x"] = positionOf(members[i]).x;
        constraints["y"] = positionOf(members[i]).y;
        _graphModel->recursiveFindBlockByUniqueName(members[i]->blockUniqueName).block->setUiConstraints(std::move(constraints));
    }
    gr::property_map groupProperties{{"name", _graphModel->nameRegistry.ensureNameIsUnique(sanitizeUserInputtedName(groupName))}};
    if (std::ranges::any_of(members, isDrawn)) {
        groupProperties["ui_constraints"] = gr::property_map{{"x", topLeft.x}, {"y", topLeft.y}};
    }
    _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kGroupBlocks, {{gr::message::key::kType, std::move(graphType)}, {gr::message::key::kUniqueNames, std::move(names)}, {gr::message::key::kProperties, groupProperties}}));
    return true;
}

bool FlowgraphEditor::requestBlocksUngrouping(const std::string& uniqueName) {
    const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(uniqueName).block;
    const auto          owner = block == nullptr || refusesStructureEdit(*block) ? std::nullopt : ownersFor(*block);
    if (owner) {
        _graphModel->sendMessage(toScheduler(*owner, gr::scheduler::property::kUngroupBlocks, {{gr::message::key::kUniqueName, uniqueName}}, uniqueName));
    }
    return owner.has_value();
}

void FlowgraphEditor::dropReferencesToDeletedBlocks() {
    if (_seenBlockDestructionCount == _graphModel->blockDestructionCount) {
        return;
    }
    _seenBlockDestructionCount = _graphModel->blockDestructionCount;

    // any destroyed block clears the selection: a NodeId cannot tell whether its block was freed
    makeCurrent();
    ax::NodeEditor::ClearSelection();

    const auto isLiveChild = [this](const UiGraphBlock* block) { //
        if (auto* rootBlock = this->rootBlock()) {
            return std::ranges::contains(rootBlock->childBlocks, block, [](const auto& child) { return child.get(); });
        }
        return false;
    };
    if (_filterBlock != nullptr && !isLiveChild(_filterBlock)) {
        _filterBlock = nullptr;
    }
    _blockDrag.reset();
}

std::vector<std::string> FlowgraphEditor::selectedBlockUniqueNames() {
    makeCurrent();
    dropReferencesToDeletedBlocks();
    std::vector<ax::NodeEditor::NodeId> selectedNodes(static_cast<std::size_t>(ax::NodeEditor::GetSelectedObjectCount()));
    const auto                          nodeCount = ax::NodeEditor::GetSelectedNodes(selectedNodes.data(), static_cast<int>(selectedNodes.size()));

    std::vector<std::string> result;
    result.reserve(static_cast<std::size_t>(nodeCount));
    for (const auto& nodeId : selectedNodes | std::views::take(nodeCount)) {
        if (const auto* block = nodeId.AsPointer<UiGraphBlock>()) {
            result.push_back(block->blockUniqueName);
        }
    }
    return result;
}

void FlowgraphEditor::drawGroupingChoices(const std::vector<std::string>& uniqueNames) {
    imw::Disabled nothingGroupable(groupableBlocks(uniqueNames).empty());
    if (choiceMenuAction("Group (Ctrl+G)", {.icon = "\u{f247}"})) {
        editRunningGraph("Undo group", [this, uniqueNames] { return requestBlocksGrouping("gr::Graph", uniqueNames); });
    }
    if (const std::optional<std::string> runner = chooseRunner("Group as...", "\u{f5fd}", "gr::Graph")) {
        editRunningGraph("Undo group", [this, uniqueNames, runner = *runner] { return requestBlocksGrouping(runner, uniqueNames); });
    }
    for (const RegionChoice& choice : kRegionChoices) {
        auto plan = regionPlanOf(groupableBlocks(uniqueNames), choice.kind, _graphModel->knownBlockTypes);
        if (choiceMenuActionUnlessRefused(choice.groupLabel, {.icon = choice.icon}, plan)) {
            plan->regionName = _graphModel->nameRegistry.ensureNameIsUnique("region");
            editFlowgraph(std::format("Undo {}", choice.groupLabel), [plan = std::move(*plan)](gr::property_map& flowGraph) { return withRegion(flowGraph, plan).transform(asFileToApply); });
        }
    }
}

void FlowgraphEditor::copyBlocks(ClipboardAction action, std::vector<std::string> uniqueNames) {
    const auto blockOf        = [this](const std::string& uniqueName) { return _graphModel->recursiveFindBlockByUniqueName(uniqueName).block; };
    const auto isInsideChosen = [&](const std::string& uniqueName) {
        const UiGraphBlock* block = blockOf(uniqueName);
        for (const UiGraphBlock* outer = block != nullptr ? block->parentBlock : nullptr; outer != nullptr; outer = outer->parentBlock) {
            if (std::ranges::contains(uniqueNames, outer->blockUniqueName)) {
                return true;
            }
        }
        return false;
    };
    const auto outermost = uniqueNames | std::views::filter([&](const std::string& uniqueName) { return !isInsideChosen(uniqueName); }) | std::ranges::to<std::vector>();
    const auto isLocked  = [&](const std::string& uniqueName) { return blockOf(uniqueName) != nullptr && refusesStructureEdit(*blockOf(uniqueName)); };
    if (action == ClipboardAction::Cut && std::ranges::any_of(outermost, isLocked)) {
        return;
    }
    const auto                                            isMember      = [](const UiGraphBlock* block) { return block != nullptr && isRegionMember(*block); };
    const auto                                            regionMembers = outermost | std::views::transform(blockOf) | std::views::filter(isMember) | std::ranges::to<std::vector>();
    std::optional<std::expected<RegionEdit, std::string>> regionRemoval;
    if (action == ClipboardAction::Cut && !regionMembers.empty()) {
        const UiGraphBlock* region = regionMembers.front()->parentBlock;
        regionRemoval              = regionMembers.size() == 1UZ && outermost.size() == 1UZ ? regionMemberRemovalOf(*regionMembers.front()).transform([&](RegionEdit removal) { return region == rootBlock() ? removal : mirroredInStack(*region, std::move(removal)); }) : std::unexpected(std::string("A region's blocks are cut one at a time."));
        if (!*regionRemoval) {
            components::Notification::warning(regionRemoval->error());
            return;
        }
    }
    const std::string undoLabel = action == ClipboardAction::Cut ? "Undo cut" : "Undo duplicate";
    editFlowgraph(undoLabel, [this, action, uniqueNames = outermost, regionRemoval](gr::property_map& flowGraph) -> std::expected<FlowgraphChange, std::string> {
        const auto copied = copyOf(flowGraph, uniqueNames);
        if (!copied) {
            return std::unexpected(copied.error());
        }
        if (action == ClipboardAction::Duplicate) {
            return pastePlace().and_then([&](const PastePlace& place) { return withPasted(flowGraph, place, *copied, _graphModel->knownBlockTypes); }).transform(asFileToApply);
        }
        ImGui::SetClipboardText(gr::pmt::yaml::serialize(*copied).c_str());
        if (action == ClipboardAction::Copy) {
            return FlowgraphChange::None;
        }
        if (regionRemoval) {
            return withRegionEdited(flowGraph, **regionRemoval).transform(asFileToApply);
        }
        std::ranges::for_each(uniqueNames, [this](const std::string& uniqueName) { requestBlockDeletion(uniqueName); });
        return FlowgraphChange::ByMessages;
    });
}

std::expected<PastePlace, std::string> FlowgraphEditor::pastePlace() {
    const UiGraphBlock* graph = rootBlock();
    if (graph == nullptr || (_editorLevel > 0UZ && graph->childBlocks.empty())) {
        return std::unexpected("A paste needs a block in this group to find it in the flow graph: add one first.");
    }
    float      bottom       = -std::numeric_limits<float>::infinity();
    const auto extendBottom = [&bottom, this](const UiGraphBlock& shown) {
        if (const ImRect rect = nodeRectInCanvas(shown); rect.Min.y < std::numeric_limits<float>::max()) {
            bottom = std::max(bottom, rect.Max.y);
        }
    };
    for (const auto& child : graph->childBlocks) {
        extendBottom(*child);
        std::ranges::for_each(graphOf(*child).childBlocks, [&](const auto& member) { extendBottom(*member); }); // an open group's blocks are shown in this canvas
    }
    return PastePlace{.memberUniqueName = _editorLevel == 0UZ ? std::string{} : graph->childBlocks.front()->blockUniqueName, .top = std::isfinite(bottom) ? bottom + ImGui::GetFontSize() + groupFrameInsets().top : 0.f}; // room for a pasted open region's title
}

void FlowgraphEditor::editFlowgraph(std::string undoLabel, FlowgraphEdit edit) {
    if (_pendingFlowgraphEdit) {
        components::Notification::warning(std::string(kEditStillApplied));
        return;
    }
    _pendingFlowgraphEdit = PendingFlowgraphEdit{.undoLabel = std::move(undoLabel), .edit = std::move(edit), .requested = std::chrono::steady_clock::now()};
    _graphModel->localFlowgraphGrc.clear();
    requestFlowgraphFile();
}

void FlowgraphEditor::editRunningGraph(std::string undoLabel, std::function<bool()> sendChange) {
    editFlowgraph(std::move(undoLabel), [sendChange = std::move(sendChange)](gr::property_map&) { return sendChange() ? FlowgraphChange::ByMessages : FlowgraphChange::None; });
}

void FlowgraphEditor::undoLastEdit() {
    if (!undo->has_value()) {
        return;
    }
    const bool          wasIdle   = !_pendingFlowgraphEdit;
    const FlowgraphUndo last      = **undo;
    const std::string   redoLabel = (last.label.starts_with("Undo") ? "Redo" : "Undo") + last.label.substr(4UZ);
    editFlowgraph(redoLabel, [restored = last.flowGraph](gr::property_map& flowGraph) -> std::expected<FlowgraphChange, std::string> {
        auto previous = gr::pmt::yaml::deserialize(restored);
        if (!previous) {
            return std::unexpected(std::format("The flow graph before the edit cannot be read back: {}", previous.error().message));
        }
        flowGraph = std::move(*previous);
        return FlowgraphChange::ApplyFile;
    });
    if (wasIdle && _pendingFlowgraphEdit) {
        _pendingFlowgraphEdit->fileIfUnanswered = last.flowGraph;
    }
}

std::optional<std::string> FlowgraphEditor::chooseRunner(const char* label, const char* icon, std::string_view excludedType) {
    const auto                                       withoutEmptyArguments = [](std::string_view type) { return std::string(type.ends_with("<>") ? type.substr(0UZ, type.size() - 2UZ) : type); }; // "gr::Graph<>" is how GR4 lists the plain graph
    std::vector<std::pair<std::string, std::string>> offered;
    for (const auto& [baseType, parametrizations] : _graphModel->knownSchedulerTypes) {
        for (const std::string& parametrization : parametrizations) {
            if (withoutEmptyArguments(baseType + parametrization) != withoutEmptyArguments(excludedType)) {
                offered.emplace_back(baseType, parametrization);
            }
        }
    }
    const auto submenuFlags = offered.size() > LookAndFeel::instance().radialSubmenuMaxChoiceCount ? ChoiceMenuFlags::WantsExclusiveFocus : ChoiceMenuFlags::SupportsRadialMenu;
    auto       submenu      = ChoiceSubmenu(label, ChoiceMenuItemLook{.icon = icon}, submenuFlags);
    if (!submenu) {
        return std::nullopt;
    }
    for (const auto& [baseType, parametrization] : offered) {
        const std::string type        = withoutEmptyArguments(baseType + parametrization);
        const std::string runnerLabel = parametrization.empty() || parametrization == "<>" ? runnerName(type) : std::format("{} ({})", runnerName(type), withoutNamespaceQualifiers(baseType));
        const bool        chosen      = choiceMenuAction(runnerLabel.c_str());
        setItemTooltip("%s", type.c_str());
        if (chosen) {
            return type;
        }
    }
    return std::nullopt;
}

gr::Message FlowgraphEditor::exportPortMessage(const ExportPortMessageData& request) const {
    const auto direction = request.portDirection == "input" ? gr::PortDirection::INPUT : gr::PortDirection::OUTPUT;
    return gr::od::exportPortMessage(_exportPortTargetBlockUniqueName, request.uniqueBlockName, direction, request.portName, request.exportFlag ? request.exportedName : std::string{});
}

void FlowgraphEditor::requestExportPort(const ExportPortMessageData& request) {
    undo->reset();
    graphModel()->sendMessage(exportPortMessage(request));
}

std::vector<FlowgraphEditor::PortOnFrame> FlowgraphEditor::portsOnFrame() const {
    const UiGraphBlock* group = exportPortTargetBlock();
    const UiGraphBlock* root  = rootBlock();
    if (group == nullptr || root == nullptr) {
        return {};
    }
    std::vector<PortOnFrame> result;
    for (const auto& child : root->childBlocks) {
        for (const auto* ports : {&child->_inputPorts, &child->_outputPorts}) {
            for (const UiGraphPort& port : *ports) {
                const std::optional<std::string> exportedName = port.getExportedName(group);
                if (!exportedName) {
                    continue;
                }
                const auto        outsidePort = [&port](const UiGraphEdge* edge) { return port.portDirection == gr::PortDirection::INPUT ? edge->edgeSourcePort : edge->edgeDestinationPort; };
                const auto        isShown     = [](const UiGraphPort* outside) { return outside == nullptr || !outside->ownerBlock->isHidden(); }; // not a preview's sink
                const auto        nameOf      = [](const UiGraphPort* outside) { return outside == nullptr ? std::string("?") : outside->ownerBlock->blockName; };
                const auto        partners    = externalEdgesForExportedPort(*exportedName) | std::views::transform(outsidePort) | std::views::filter(isShown) | std::views::transform(nameOf) | std::ranges::to<std::vector>();
                const std::string shownName   = *exportedName == getDefaultExportedName(&port) ? port.portName : *exportedName;
                result.push_back({.port = &port, .name = shownName, .label = exportedPortLabel(shownName, port.portDirection, partners)});
            }
        }
    }
    return result;
}

void FlowgraphEditor::drawPeekLoupe() {
    UiGraphBlock* const peeked   = _peek ? _graphModel->recursiveFindBlockByUniqueName(_peek->blockUniqueName).block : nullptr;
    const bool          isShown  = peeked != nullptr && rootBlock() != nullptr && std::ranges::contains(nodeBlocks(*rootBlock(), showUiControlBlocks), peeked);
    const bool          isSignal = isShown && !isPeekable(*rootBlock(), *peeked);
    if (graphPreviews != nullptr && !isSignal) {
        graphPreviews->peeks.clear();
    }
    if (!isShown) {
        _peek.reset();
        return;
    }
    if (isSignal && graphPreviews != nullptr) {
        graphPreviews->peekAt(*_graphModel, peeked->blockUniqueName, _peek->portNames, std::chrono::steady_clock::now());
    }
    makeCurrent();
    const auto&  lookAndFeel = LookAndFeel::instance();
    const auto&  palette     = lookAndFeel.palette();
    const float  fontSize    = ImGui::GetFontSize();
    const ImRect canvas      = imw::node_editor::toEditorContextInternal(_editorPtr)->GetRect();
    const ImRect inCanvas    = _peek->at ? ImRect{*_peek->at, *_peek->at} : nodeRectInCanvas(*peeked);
    const ImRect onScreen{ax::NodeEditor::CanvasToScreen(inCanvas.Min), ax::NodeEditor::CanvasToScreen(inCanvas.Max)};
    const ImVec2 padding   = ImGui::GetStyle().WindowPadding;
    const float  chrome    = 4.f * ImGui::GetFrameHeightWithSpacing() + 2.f * padding.y; // title, state and hint lines around the interior
    const float  roomAbove = onScreen.Min.y - 2.f * fontSize - canvas.Min.y;
    const float  roomBelow = canvas.Max.y - onScreen.Max.y - 2.f * fontSize;
    const bool   isAbove   = roomAbove >= roomBelow;
    const float  maxHeight = _peek->portNames.size() > 1UZ ? std::max(roomAbove, roomBelow) - chrome : 11.f * fontSize; // a bus's plots share the room there is
    const ImVec2 areaSize{std::min(20.f * fontSize, canvas.GetWidth() - 4.f * fontSize), std::clamp(std::max(roomAbove, roomBelow) - chrome, 4.f * fontSize, std::max(4.f * fontSize, maxHeight))};
    const float  halfWidth = .5f * areaSize.x + padding.x;
    const float  centreX   = std::clamp(onScreen.GetCenter().x, canvas.Min.x + halfWidth, std::max(canvas.Min.x + halfWidth, canvas.Max.x - halfWidth));
    ImDrawList*  overlay   = ImGui::GetForegroundDrawList();
    const ImU32  ink       = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32  faint     = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    ImGui::SetNextWindowPos(isAbove ? ImVec2{centreX, onScreen.Min.y - 2.f * fontSize} : ImVec2{centreX, onScreen.Max.y + 2.f * fontSize}, ImGuiCond_Always, ImVec2{.5f, isAbove ? 1.f : 0.f});
    ImGui::SetNextWindowSizeConstraints(ImVec2{areaSize.x + 2.f * padding.x, 0.f}, ImVec2{areaSize.x + 2.f * padding.x, FLT_MAX});
    imw::Window loupe("##peek loupe", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);

    {
        ImGui::PushFont(lookAndFeel.fontIconsSolid, fontSize);
        ImGui::TextUnformatted("\u{f002}");
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::TextUnformatted(_peek->portNames.empty() ? peeked->blockName.c_str() : std::format("{} · {}", peeked->blockName, _peek->portNames.size() == 1UZ ? _peek->portNames.front() : std::format("{} signals", _peek->portNames.size())).c_str());
        ImGui::SameLine(areaSize.x + padding.x - 2.f * ImGui::GetFrameHeightWithSpacing());
        ImGui::PushFont(lookAndFeel.fontIconsSolid, fontSize);
        ImGui::PushStyleColor(ImGuiCol_Text, _peek->pinned ? palette.flowgraph.nodeBorderSelected : ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        if (ImGui::SmallButton("\u{f08d}###peek pin")) {
            _peek->pinned = !_peek->pinned;
        }
        ImGui::PopStyleColor();
        ImGui::SameLine();
        const bool closed = ImGui::SmallButton("\u{f00d}###peek close");
        ImGui::PopFont();
        if (closed) {
            _peek.reset();
            return;
        }
    }

    bool opened = false;
    if (isSignal) {
        const std::vector<const GraphPreview*> previews = graphPreviews != nullptr ? graphPreviews->peeked(peeked->blockUniqueName, _peek->portNames) : std::vector<const GraphPreview*>{};
        if (previews.empty()) {
            ImGui::TextDisabled("%s", "no signal to show");
        }
        const auto   nPlots = static_cast<float>(std::max(previews.size(), 1UZ)); // a bus's signals each in a plot of its own
        const float  gaps   = ImGui::GetStyle().ItemSpacing.y * (nPlots - 1.f);
        const ImVec2 plotSize{areaSize.x, std::max(2.f * fontSize, (areaSize.y - gaps) / nPlots)};
        for (const GraphPreview* preview : previews) {
            const ImVec2 chartAt     = ImGui::GetCursorScreenPos();
            const auto   interaction = preview->draw(*_graphModel, plotSize, GraphPreviewStyle::Inline);
            if (previews.size() > 1UZ && preview->portNames.size() == 1UZ) {
                ImGui::GetWindowDrawList()->AddText(chartAt + ImVec2{ImGui::GetFrameHeightWithSpacing(), 0.f}, ink, preview->portNames.front().c_str());
            }
            const auto sinks     = findGraphPreviewBlocks(gatherAllGraphPreviewBlocks(*_graphModel), preview->id, GraphPreviewBlockRole::Sink);
            const auto samplesOf = [](const UiGraphBlock* sink) {
                const auto signal = charts::SinkRegistry::instance().findSink([sink](const SignalSink& registered) { return registered.uniqueName() == sink->blockUniqueName; });
                return signal == nullptr ? 0UZ : signal->totalSampleCount();
            };
            if (preview->chart == nullptr || std::ranges::none_of(sinks, samplesOf)) {
                ImGui::GetWindowDrawList()->AddText(chartAt + ImVec2{fontSize, 2.f * fontSize}, faint, preview->chart == nullptr ? "waiting for its sink" : "no samples yet: a block whose output feeds nothing may have finished");
            }
            if (interaction.action == GraphPreviewInteraction::Action::CloseClicked) {
                _peek.reset();
                return;
            }
            if (interaction.action == GraphPreviewInteraction::Action::ChartKindRequested) {
                graphPreviews->setChartKind(*_graphModel, preview->id, interaction.requestedChartKind);
            }
            opened = opened || (interaction.hovered && !interaction.pressedButton() && ImGui::IsMouseClicked(ImGuiMouseButton_Left));
        }
        imw::StyleColor faintText(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + areaSize.x);
        ImGui::TextWrapped("%s", isTouch() ? "tap for its settings · tap outside closes" : "click for its settings · Shift-Space or the pin keeps it");
        ImGui::PopTextWrapPos();
    } else {
        if (const UiGraphBlock* head = regionHead(*peeked)) {
            const auto [passes, litBranch, isLive] = regionLiveStateOf(*peeked);
            const auto  unmatched                  = gr::getProperty<gr::Size_t>(head->blockSettings, "n_unmatched").value_or(0U);
            std::string state;
            switch (regionKindOf(*head)) {
            case RegionKind::Loop: state = passes ? passCountText(*passes) : std::string("not run yet"); break;
            case RegionKind::Case: state = litBranch ? std::format("runs {}", branchTitleOf(*peeked, *litBranch)) : std::string("not run yet"); break;
            case RegionKind::PerContext: state = std::format("{}{}", litBranch ? std::format("{} lit", branchTitleOf(*peeked, *litBranch)) : std::string("no context yet"), unmatched > 0U ? std::format(" · {} unmatched", unmatched) : std::string()); break;
            }
            imw::StyleFloatVar staleLooksDim(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (isLive ? 1.f : .5f));
            ImGui::TextDisabled("%s", state.c_str());
        }

        const ImVec2                     areaMin        = ImGui::GetCursorScreenPos();
        ImDrawList*                      drawList       = ImGui::GetWindowDrawList();
        float                            interiorHeight = areaSize.y; // shrinks to the fitted members
        const UiGraphBlock&              inner          = graphOf(*peeked);
        const std::vector<UiGraphBlock*> members        = nodeBlocks(inner, false);
        if (members.empty()) {
            const std::string waiting = std::format("{}: its blocks are not known yet", peeked->blockName);
            drawList->AddText(areaMin + .5f * (areaSize - ImGui::CalcTextSize(waiting.c_str())), faint, waiting.c_str());
        } else {
            namespace layout                          = flowgraph_layout;
            const float                   glyph       = lookAndFeel.flowgraph.glyphSideEms * fontSize;
            const float                   inset       = ax::NodeEditor::GetStyle().NodePadding.x;
            const auto                    sizes       = members | std::views::transform([&](UiGraphBlock* member) { // a closed peeked's members are never drawn, so never measured
                const float rows = static_cast<float>(std::max(member->inputPorts().size(), member->outputPorts().size()) + 1UZ);
                return layout::Size{.width = glyph + 2.f * inset + fontSize + ImGui::CalcTextSize(member->blockName.c_str()).x, .height = std::max(glyph + 2.f * inset, rows * .9f * fontSize)};
            }) | std::ranges::to<std::vector>();
            const auto                    indexOf     = [&members](const UiGraphBlock* block) { return static_cast<std::size_t>(std::ranges::find(members, block) - members.begin()); };
            const auto                    portYOf     = [](std::size_t port, std::size_t nPorts, float height) { return height * static_cast<float>(port + 1UZ) / static_cast<float>(nPorts + 1UZ); };
            const auto                    portIndexOf = [](const std::vector<UiGraphPort>& ports, const UiGraphPort* port) { return static_cast<std::size_t>(std::ranges::find_if(ports, [port](const UiGraphPort& candidate) { return &candidate == port; }) - ports.begin()); };
            const auto                    links       = canvasLinks(inner) | std::views::filter([&](const CanvasLink& link) { return indexOf(link.source->ownerBlock) < members.size() && indexOf(link.sink->ownerBlock) < members.size(); }) | std::ranges::to<std::vector>();
            std::vector<layout::Position> places;
            if (std::ranges::all_of(members, [](const UiGraphBlock* member) { return member->storedXY.has_value(); })) {
                places = members | std::views::transform([](const UiGraphBlock* member) { return layout::Position{.x = member->storedXY->x, .y = member->storedXY->y}; }) | std::ranges::to<std::vector>();
            } else {
                const auto edges = links | std::views::transform([&](const CanvasLink& link) {
                    const std::size_t source = indexOf(link.source->ownerBlock);
                    const std::size_t target = indexOf(link.sink->ownerBlock);
                    return layout::Edge{.source = source, .target = target, .sourcePortY = portYOf(portIndexOf(members[source]->outputPorts(), link.source), members[source]->outputPorts().size(), sizes[source].height), .targetPortY = portYOf(portIndexOf(members[target]->inputPorts(), link.sink), members[target]->inputPorts().size(), sizes[target].height)};
                }) | std::ranges::to<std::vector>();
                places           = layout::compute(sizes, edges).positions;
            }
            ImRect bounds{ImVec2{places.front().x, places.front().y}, ImVec2{places.front().x, places.front().y}};
            for (const auto& [place, size] : std::views::zip(places, sizes)) {
                bounds.Add(ImRect{ImVec2{place.x, place.y}, ImVec2{place.x + size.width, place.y + size.height}});
            }
            struct BorderPort {
                const UiGraphPort* groupPort;
                const UiGraphPort* member;
                std::string        label; // the peer outside: "from source", "to fft"
            };
            std::vector<BorderPort> borderPorts;
            for (const std::vector<UiGraphPort>* ports : {&peeked->inputPorts(), &peeked->outputPorts()}) {
                for (const UiGraphPort& groupPort : *ports) {
                    const UiGraphPort* member = memberPortOf(groupPort);
                    if (member == nullptr || indexOf(member->ownerBlock) >= members.size() || peeked->parentBlock == nullptr) {
                        continue;
                    }
                    const bool         isInput = groupPort.portDirection == gr::PortDirection::INPUT;
                    const auto&        edges   = peeked->parentBlock->childEdges;
                    const auto         peer    = std::ranges::find_if(edges, [&](const UiGraphEdge& edge) { return (isInput ? edge.edgeDestinationPort : edge.edgeSourcePort) == &groupPort; });
                    const UiGraphPort* outside = peer == edges.end() ? nullptr : (isInput ? peer->edgeSourcePort : peer->edgeDestinationPort);
                    const bool         isNamed = outside != nullptr && outside->ownerBlock != nullptr;
                    borderPorts.push_back({.groupPort = &groupPort, .member = member, .label = isNamed ? std::format("{} {}", isInput ? "from" : "to", outside->ownerBlock->blockName) : groupPort.portName});
                }
            }
            ImFont*    small      = lookAndFeel.fontSmall();
            const auto labelWidth = [small](const std::string& label) { return small->CalcTextSizeA(small->LegacySize, FLT_MAX, 0.f, label.c_str()).x; };
            const auto roomBeside = [&](gr::PortDirection direction) { // for the widest label on that side, at most a third of the width
                auto widths = borderPorts | std::views::filter([direction](const BorderPort& port) { return port.groupPort->portDirection == direction; }) | std::views::transform([&](const BorderPort& port) { return labelWidth(port.label) + fontSize; });
                return std::min(std::ranges::fold_left(widths, 0.f, [](float widest, float width) { return std::max(widest, width); }), areaSize.x / 3.f);
            };
            const float roomLeft       = roomBeside(gr::PortDirection::INPUT);
            const float roomRight      = roomBeside(gr::PortDirection::OUTPUT);
            const float margin         = std::min(1.5f * fontSize, .2f * areaSize.y); // for the labels above the topmost border port
            const auto  fitHeight      = [&](float height) { return layout::fitInto({.x = bounds.Min.x, .y = bounds.Min.y}, {.width = bounds.GetWidth(), .height = bounds.GetHeight()}, {.width = areaSize.x - roomLeft - roomRight, .height = height}, margin); };
            interiorHeight             = std::min(areaSize.y, fitHeight(areaSize.y).scale * bounds.GetHeight() + 2.f * margin);
            const layout::Fit fit      = fitHeight(interiorHeight);
            const auto        toScreen = [&](float x, float y) { return areaMin + ImVec2{roomLeft + fit.offset.x + fit.scale * x, fit.offset.y + fit.scale * y}; };
            const auto        rectOf   = [&](std::size_t member) { return ImRect{toScreen(places[member].x, places[member].y), toScreen(places[member].x + sizes[member].width, places[member].y + sizes[member].height)}; };
            const auto        pinOf    = [&](const UiGraphPort* port) {
                const std::size_t member  = indexOf(port->ownerBlock);
                const ImRect      rect    = rectOf(member);
                const bool        isInput = port->portDirection == gr::PortDirection::INPUT;
                const auto&       ports   = isInput ? members[member]->inputPorts() : members[member]->outputPorts();
                return ImVec2{isInput ? rect.Min.x : rect.Max.x, rect.Min.y + portYOf(portIndexOf(ports, port), ports.size(), rect.GetHeight())};
            };
            const float bend = 3.f * fontSize * fit.scale;
            for (const CanvasLink& link : links) {
                const ImVec2 from = pinOf(link.source);
                const ImVec2 to   = pinOf(link.sink);
                drawList->AddBezierCubic(from, from + ImVec2{bend, 0.f}, to - ImVec2{bend, 0.f}, to, ink, lookAndFeel.flowgraph.previewLinkThickness);
            }
            const auto drawPinAt = [&](ImVec2 centre, const std::string& type) { // drawPin also moves the window's layout cursor
                const DataTypeStyle& style = styleForDataType(type);
                style.drawShape(drawList, centre, std::min(lookAndFeel.flowgraph.previewPortSize.x, lookAndFeel.flowgraph.previewPortSize.y), withStyleAlpha(style.color(), ImGui::GetStyle().Alpha));
            };
            for (const auto& [groupPort, member, label] : borderPorts) {
                const bool   isInput = groupPort->portDirection == gr::PortDirection::INPUT;
                const ImVec2 pin     = pinOf(member);
                const ImVec2 edge    = ImVec2{isInput ? areaMin.x + .5f * fontSize : areaMin.x + areaSize.x - .5f * fontSize, pin.y};
                drawList->AddLine(isInput ? edge : pin, isInput ? pin : edge, faint, lookAndFeel.flowgraph.previewLinkThickness);
                drawPinAt(edge, groupPort->portType);
                drawList->AddText(small, small->LegacySize, ImVec2{isInput ? edge.x : edge.x - labelWidth(label), pin.y - small->LegacySize - .1f * fontSize}, faint, label.c_str());
            }
            const bool isReadable = fit.scale * fontSize >= .6f * fontSize;
            for (const auto [member, block] : std::views::zip(std::views::iota(0UZ), members)) {
                const ImRect rect = rectOf(member);
                drawBlockShape(*drawList, rect, block->iconShape, ImGui::ColorConvertFloat4ToU32(palette.flowgraph.nodeBackground), ImGui::ColorConvertFloat4ToU32(palette.flowgraph.nodeBorder), lookAndFeel.flowgraph.previewBorderThickness, lookAndFeel.flowgraph.nodeRounding * fit.scale);
                const float  glyphSide = std::min(glyph * fit.scale, rect.GetHeight() - 2.f);
                const ImVec2 glyphAt   = isReadable ? ImVec2{rect.Min.x + inset * fit.scale, rect.GetCenter().y - .5f * glyphSide} : rect.GetCenter() - ImVec2{.5f, .5f} * glyphSide;
                drawBlockGlyph(*drawList, block->iconGlyphSvg, ImRect{glyphAt, glyphAt + ImVec2{glyphSide, glyphSide}}, ink);
                if (isReadable) {
                    ImFont* font = ImGui::GetFont();
                    drawList->AddText(font, fontSize * fit.scale, ImVec2{glyphAt.x + glyphSide + .5f * fontSize * fit.scale, rect.GetCenter().y - .5f * fontSize * fit.scale}, ink, block->blockName.c_str());
                }
                const auto drawPinOf = [&](const UiGraphPort& port) { drawPinAt(pinOf(&port), port.portType); };
                std::ranges::for_each(block->inputPorts(), drawPinOf);
                std::ranges::for_each(block->outputPorts(), drawPinOf);
            }
        }
        opened = ImGui::InvisibleButton("##peek interior", ImVec2{areaSize.x, interiorHeight});
        drawList->AddRect(areaMin, areaMin + ImVec2{areaSize.x, interiorHeight}, ImGui::GetColorU32(ImGuiCol_Border), lookAndFeel.flowgraph.nodeRounding);
        {
            imw::StyleColor faintText(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + areaSize.x);
            ImGui::TextWrapped("%s", isTouch() ? "tap to open · tap outside closes" : "click to open · Shift-Space or the pin keeps it");
            ImGui::PopTextWrapPos();
        }
    }
    const ImRect loupeRect{ImGui::GetWindowPos(), ImGui::GetWindowPos() + ImGui::GetWindowSize()};
    const bool   isHovered = loupeRect.Contains(ImGui::GetMousePos()); // IsWindowHovered is false while the canvas holds an active item

    const ImVec2 leaderFrom{onScreen.GetCenter().x, isAbove ? loupeRect.Max.y : loupeRect.Min.y};
    const ImVec2 leaderTo{onScreen.GetCenter().x, isAbove ? onScreen.Min.y : onScreen.Max.y};
    const float  dash = .3f * fontSize;
    for (float y = std::min(leaderFrom.y, leaderTo.y); y < std::max(leaderFrom.y, leaderTo.y); y += 2.f * dash) {
        overlay->AddLine(ImVec2{leaderFrom.x, y}, ImVec2{leaderFrom.x, std::min(y + dash, std::max(leaderFrom.y, leaderTo.y))}, faint);
    }
    if (!_peek->pinned) {
        const char*  chip = "Space held";
        const ImVec2 at   = canvas.Min + ImVec2{fontSize, fontSize};
        const ImVec2 size = ImGui::CalcTextSize(chip) + ImVec2{2.f * fontSize, .5f * fontSize};
        overlay->AddRectFilled(at, at + size, ImGui::GetColorU32(ImGuiCol_FrameBg), .5f * size.y);
        overlay->AddText(at + ImVec2{1.5f * fontSize, .25f * fontSize}, ink, chip);
        overlay->AddText(lookAndFeel.fontIconsSolid, .8f * fontSize, at + ImVec2{.4f * fontSize, .35f * fontSize}, ink, "\u{f002}");
    }
    if (opened) {
        _peek.reset();
        if (isSignal) {
            selectBlock(*peeked);
        } else {
            requestGraphEdit(peeked);
        }
    } else if (_peek->pinned && !isHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        _peek.reset();
    }
}

FlowgraphEditor::RegionLiveState FlowgraphEditor::regionLiveStateOf(const UiGraphBlock& region) {
    const UiGraphBlock* head     = regionHead(region);
    const RegionKind    kind     = regionKindOf(*head);
    const auto          branches = branchesOf(region);
    double&             lastPoll = _livePollSeconds[region.blockUniqueName];
    const bool          answered = head->settingsSinceSeconds >= lastPoll;
    if (ImGui::GetTime() - lastPoll >= (answered ? kLiveStatePollSeconds : kLiveStateStaleSeconds)) { // head-written settings reach no subscriber: asked for, for this shown region only, one request at a time
        lastPoll = ImGui::GetTime();
        _graphModel->send(gr::message::Command::Get, head->blockUniqueName, gr::block::property::kSetting, {});
        if (kind == RegionKind::PerContext) {
            _graphModel->send(gr::message::Command::Get, head->blockUniqueName, gr::block::property::kActiveContext, {}, "active");
        }
    }
    const bool isLive    = ImGui::GetTime() - head->settingsSinceSeconds < kLiveStateStaleSeconds;
    const auto passes    = gr::getProperty<gr::Size_t>(head->blockSettings, "n_passes");
    const auto litBranch = [&] -> std::optional<std::size_t> {
        switch (kind) {
        case RegionKind::Loop: return std::nullopt;
        case RegionKind::Case: {
            const auto running = gr::getProperty<gr::Size_t>(head->blockSettings, "active_branch"); // the number of branches before a run and after a change of it
            return isLive && running && *running < branches.size() ? std::optional<std::size_t>(*running) : constantBranchOf(region);
        }
        case RegionKind::PerContext: {
            const auto contexts = laneContextsOf(*head);
            const auto claiming = gr::context_selector::bestMatch(contexts, head->liveContext.context); // the lane the Demux sends the latest context to
            return isLive && claiming != contexts.end() ? std::optional<std::size_t>(static_cast<std::size_t>(claiming - contexts.begin())) : std::nullopt;
        }
        }
        std::unreachable();
    }();
    return {.passes = passes ? std::optional(*passes) : std::nullopt, .litBranch = litBranch, .isLive = isLive};
}

void FlowgraphEditor::setGroupFolded(UiGraphBlock& group, bool folded) {
    makeCurrent();
    if (folded) { // the folded block takes the open frame's place
        _openingGroup.reset();
        makeRoomForOpenedGroups(&group);
    } else if (group.storedXY) { // the open frame starts where the folded block is
        const auto insets = groupFrameInsets();
        ImVec2     topLeft{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        for (const auto& member : graphOf(group).childBlocks | std::views::filter([](const auto& candidate) { return candidate->storedXY.has_value(); })) {
            topLeft = ImMin(topLeft, ImVec2{member->storedXY->x, member->storedXY->y});
        }
        moveMembers(group, ImVec2{group.storedXY->x + insets.side, group.storedXY->y + insets.top} - topLeft);
        _openingGroup.emplace(group.blockUniqueName, std::ranges::all_of(graphOf(group).childBlocks, [](const auto& member) { return member->storedXY.has_value(); }));
        _openedGroups.push_back({group.blockUniqueName, ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(&group))});
    }
    auto constraints = gr::getProperty<gr::property_map>(group.blockSettings, "ui_constraints").value_or(gr::property_map{});
    constraints.insert_or_assign(std::pmr::string(kFoldedUiConstraintsKey), folded);
    if (group.storedXY) {
        constraints.insert_or_assign(std::pmr::string("x"), group.storedXY->x);
        constraints.insert_or_assign(std::pmr::string("y"), group.storedXY->y);
    }
    group.setUiConstraints(std::move(constraints));
}

void FlowgraphEditor::placeBlock(UiGraphBlock& block, ImVec2 position) {
    const auto id = ax::NodeEditor::NodeId(&block);
    ax::NodeEditor::SetNodePosition(id, position); // to whole pixels
    const ImVec2 placed = ax::NodeEditor::GetNodePosition(id);
    block.storedXY      = UiGraphBlock::StoredXY{placed.x, placed.y}; // a block not drawn this frame, as one just shown side by side, is placed when it is
}

void FlowgraphEditor::moveMembers(UiGraphBlock& group, ImVec2 by) {
    for (const auto& member : graphOf(group).childBlocks | std::views::filter([](const auto& candidate) { return candidate->storedXY.has_value(); })) {
        placeBlock(*member, ImVec2{member->storedXY->x, member->storedXY->y} + by);
    }
}

void FlowgraphEditor::finishOpening(const UiGraphBlock& rootBlock) {
    const auto found = std::ranges::find(rootBlock.childBlocks, _openingGroup->blockUniqueName, [](const auto& child) { return child->blockUniqueName; });
    if (found == rootBlock.childBlocks.end() || !isOpenGroup(**found)) {
        _openingGroup.reset();
        return;
    }
    UiGraphBlock& group = **found;
    globalFramePacer().requestFrame();
    if (!_openingGroup->areMembersTurned) {
        if (!isEveryNodeMeasured(rootBlock, true) && _measuringFrames++ < kMaximumMeasuringFrames) {
            return;
        }
        _measuringFrames                     = 0UZ;
        const auto blocks                    = nodeBlocks(rootBlock, showUiControlBlocks);
        const auto isMember                  = [&](UiGraphBlock* block) { return canvasNodeOf(block, rootBlock) == &group; };
        _openingGroup->areMembersPlaced      = _openingGroup->areMembersPlaced && !anyNodesOverlap(blocks | std::views::filter(isMember) | std::ranges::to<std::vector>());
        const auto drawn                     = blocks | std::views::transform([&isMember](UiGraphBlock* block) { return isMember(block) ? kUnplaced : storedPositionOf(*block); }) | std::ranges::to<std::vector>();
        const auto [positions, orientations] = layOut(blocks, rootBlock, _laidOutFlow, {}, drawn); // with the blocks outside: a link from there takes room between the members
        for (const auto& [member, position, orientation] : std::views::zip(blocks, positions, orientations)) {
            if (!isMember(member)) {
                continue;
            }
            if (!_openingGroup->areMembersPlaced) {
                placeBlock(*member, ImVec2{position.x + components::uiControlConnectionLabelsWidth(*_graphModel, *member), position.y});
            }
            if (orientation != flowgraph_layout::Orientation::leftToRight) {
                _orientedBlocks.insert_or_assign(member->blockUniqueName, orientation);
            }
        }
        _openingGroup->areMembersTurned = true; // the frame around them is drawn next
        return;
    }
    const bool wasLaidOut = !std::exchange(_openingGroup, std::nullopt)->areMembersPlaced;
    moveMembers(group, ImVec2{group.storedXY->x, group.storedXY->y} - nodeRectInCanvas(group).Min);
    makeRoomForOpenedGroups();
    if (_ownsLayout || wasLaidOut) {
        _relayout        = Relayout::Fitting;
        _keepViewIfShown = true;
    }
}

void FlowgraphEditor::makeRoomForOpenedGroups(const UiGraphBlock* closing) {
    const UiGraphBlock& root   = *rootBlock();
    const auto          isGone = [&root](const OpenedGroup& opened) { return std::ranges::none_of(root.childBlocks, [&opened](const auto& child) { return child->blockUniqueName == opened.blockUniqueName && isOpenGroup(*child); }); };
    if (std::erase_if(_openedGroups, isGone) > 0UZ) { // ungrouped, deleted or replaced: its neighbours keep the places they have now
        _placesWithGroupsClosed.clear();
    }
    std::vector<UiGraphBlock*> nodes;
    for (UiGraphBlock* block : nodeBlocks(root, showUiControlBlocks)) {
        if (UiGraphBlock* node = canvasNodeOf(block, root); node->storedXY && !std::ranges::contains(nodes, node)) {
            nodes.push_back(node);
        }
    }
    const auto boxAt = [](flowgraph_layout::Position at, ImVec2 size) { return flowgraph_layout::Box{.min = at, .max = {at.x + size.x, at.y + size.y}}; };
    auto       boxes = nodes | std::views::transform([&](const UiGraphBlock* node) {
        const auto                   place = _placesWithGroupsClosed.find(node->blockUniqueName);
        const UiGraphBlock::StoredXY at    = place == _placesWithGroupsClosed.end() ? *node->storedXY : place->second;
        return boxAt({at.x, at.y}, ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(node)));
    }) | std::ranges::to<std::vector>();

    std::vector<flowgraph_layout::Opening> openings;
    for (const auto& [name, closedSize] : _openedGroups) {
        const auto node = std::ranges::find(nodes, name, &UiGraphBlock::blockUniqueName);
        if (node == nodes.end()) {
            continue;
        }
        const auto   index = static_cast<std::size_t>(node - nodes.begin());
        const ImVec2 size  = ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(*node));
        boxes[index]       = boxAt(boxes[index].min, closedSize);
        if (*node != closing) {
            openings.push_back({.box = index, .growth = {.width = size.x - closedSize.x, .height = size.y - closedSize.y}});
        }
    }
    if (closing != nullptr) {
        std::erase_if(_openedGroups, [closing](const OpenedGroup& group) { return group.blockUniqueName == closing->blockUniqueName; });
    }

    std::vector<std::pair<std::size_t, std::size_t>> links;
    for (const CanvasLink& link : canvasLinks(root)) {
        const auto source = std::ranges::find(nodes, canvasNodeOf(link.source->ownerBlock, root));
        const auto sink   = std::ranges::find(nodes, canvasNodeOf(link.sink->ownerBlock, root));
        if (source != nodes.end() && sink != nodes.end() && source != sink) {
            links.emplace_back(source - nodes.begin(), sink - nodes.begin());
        }
    }
    const float gap = LookAndFeel::instance().flowgraph.unplacedBlockGap;
    Slide       slide{.startedAtSeconds = ImGui::GetTime(), .offsets = {}};
    for (const auto& [node, closed, open] : std::views::zip(nodes, boxes, withRoomFor(boxes, openings, links, {gap, gap}))) {
        if (closed.min == open.min) {
            _placesWithGroupsClosed.erase(node->blockUniqueName);
        } else {
            _placesWithGroupsClosed.insert_or_assign(node->blockUniqueName, UiGraphBlock::StoredXY{closed.min.x, closed.min.y});
        }
        const ImVec2 from{node->storedXY->x, node->storedXY->y};
        placeBlock(*node, ImVec2{open.min.x, open.min.y});
        const ImVec2 by = ImVec2{node->storedXY->x, node->storedXY->y} - from;
        if (isOpenGroup(*node)) {
            moveMembers(*node, by);
        }
        slide.offsets.emplace(node->blockUniqueName, ImVec2{} - by);
    }
    if (LookAndFeel::instance().flowgraph.makeRoomSeconds > 0.f) {
        _slide = std::move(slide);
    }
}

void FlowgraphEditor::drawOpenGroupFrame(UiGraphBlock& group, std::optional<BoundingBox>& graphBounds) {
    const auto& fg      = LookAndFeel::instance().flowgraph;
    const auto  away    = stackedAwayMembers(group);
    const auto  members = graphOf(group).childBlocks | std::views::filter([&away](const auto& member) { return !member->isHidden() && !away.contains(member.get()); }) | std::views::transform([](const auto& member) { return member.get(); }) | std::ranges::to<std::vector>();
    if (members.empty()) {
        return;
    }
    ImFont*     font      = LookAndFeel::instance().fontSmall();
    const auto  insets    = groupFrameInsets();
    const float margin    = insets.margin;
    const auto  branches  = branchesOf(group);
    const auto  stacks    = branchStacksOf(group);
    const bool  unstacked = isUnstacked(group);
    const auto  rows      = branchRowsOf(group);
    const auto  laneOf    = [&](const std::vector<std::size_t>& row) { // the shown tab's blocks, as large as the largest of each place, its tabs and cross above them
        const auto& shown  = branches[shownBranchOf(group, row)];
        const auto  rectOf = [this](const UiGraphBlock* member) {
            const ImRect node = nodeRectInCanvas(*member);
            return ImRect(node.Min, node.Min + reservedNodeSize(*member));
        };
        ImRect blocks = rectOf(shown.front());
        for (const UiGraphBlock* member : shown) {
            blocks.Add(rectOf(member));
        }
        blocks.Expand(.5f * margin);
        return ImRect(blocks.Min - ImVec2{0.f, kTabHeightInFontSizes * font->LegacySize}, ImVec2{std::max(blocks.Max.x, blocks.Min.x + tabStripWidthOf(group, row, margin)), blocks.Max.y});
    };
    ImRect aroundMembers = nodeRectInCanvas(*members.front());
    for (const UiGraphBlock* member : members) {
        aroundMembers.Add(nodeRectInCanvas(*member));
    }
    ImRect lanesAndMembers = aroundMembers;
    for (const auto& row : rows | std::views::filter([&branches](const auto& candidate) { return !branches[candidate.front()].empty(); })) {
        lanesAndMembers.Add(laneOf(row));
    }
    _groupContents.insert_or_assign(group.blockUniqueName, lanesAndMembers);
    const UiGraphBlock*             head  = regionHead(group);
    const std::optional<RegionKind> kind  = head == nullptr ? std::nullopt : std::optional(regionKindOf(*head)); // none: an ordinary group
    std::string                     title = group.blockName;
    if (head != nullptr) {
        aroundMembers.Max   = ImMax(aroundMembers.Max, lanesAndMembers.Max + ImVec2{1.f, 1.f} * (returnChannelWidth(group) - insets.side));
        aroundMembers.Min.x = std::min(aroundMembers.Min.x, nodeRectInCanvas(*head).Min.x + insets.side - returnChannelWidth(group));
        title += std::format(" · {}", regionNounOf(*kind));
    }
    const bool isLoop                      = kind == RegionKind::Loop;
    const auto [passes, litBranch, isLive] = head == nullptr ? RegionLiveState{} : regionLiveStateOf(group);
    const ImVec2 groupSize                 = aroundMembers.GetSize() + ImVec2{2.f * margin, 2.f * margin};
    const auto   id                        = ax::NodeEditor::NodeId(&group);
    const bool   isHeld                    = ImGui::IsMouseDown(ImGuiMouseButton_Left) && (ax::NodeEditor::IsNodeSelected(id) || ax::NodeEditor::GetHoveredNode() == id); // the editor moves the members with it
    if (!isHeld) {
        ax::NodeEditor::SetNodePosition(id, aroundMembers.Min - ImVec2{insets.side, insets.top});
        ax::NodeEditor::SetGroupSize(id, groupSize);
    }
    const Palette& palette = LookAndFeel::instance().palette();
    const bool     failed  = !group.errorText.empty();
    const ImVec4   border  = failed ? palette.notification.error : (head == nullptr ? palette.flowgraph.nodeBorder : (isLoop ? palette.flowgraph.loopRegion : palette.flowgraph.caseRegion));
    ax::NodeEditor::PushStyleColor(ax::NodeEditor::StyleColor_NodeBg, ImVec4{border.x, border.y, border.z, .10f});
    ax::NodeEditor::PushStyleColor(ax::NodeEditor::StyleColor_NodeBorder, failed ? border : ImVec4{}); // a tint, as Blender's zones; outlined only while hovered or selected
    ax::NodeEditor::PushStyleColor(ax::NodeEditor::StyleColor_GroupBg, ImVec4{});
    ax::NodeEditor::PushStyleColor(ax::NodeEditor::StyleColor_GroupBorder, ImVec4{});
    ax::NodeEditor::BeginNode(id);
    ImGui::PushFont(LookAndFeel::instance().fontIconsSolid, font->LegacySize);
    const bool foldClicked = ImGui::SmallButton(std::format("{}###fold {}", "\u{f066}", group.blockUniqueName).c_str());
    bool       bellHovered = false;
    if (failed) {
        ImGui::SameLine();
        imw::StyleColor ringing(ImGuiCol_Text, palette.notification.error);
        if (ImGui::SmallButton(std::format("{}###alarm {}", "\u{f0f3}", group.blockUniqueName).c_str())) {
            _regionButtonPressed = true;
            components::Notification::error(group.errorText);
        }
        bellHovered = ImGui::IsItemHovered();
    }
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::PushFont(font, font->LegacySize);
    ImGui::TextUnformatted(title.c_str());
    if (isLoop) {
        const gr::Size_t repeatCount = gr::getProperty<gr::Size_t>(head->blockSettings, "max_iterations").value_or(0U);
        const bool       unbounded   = repeatCount == std::numeric_limits<gr::Size_t>::max();
        const bool       tested      = std::ranges::any_of(group.childEdges, [head](const UiGraphEdge& edge) { return edge.edgeDestinationPort != nullptr && edge.edgeDestinationPort->ownerBlock == head && edge.edgeDestinationPort->portName == "more"; });
        const auto       setHead     = [this, head](std::string_view key, gr::pmt::Value value) {
            undo->reset();
            _graphModel->send(gr::message::Command::Set, head->blockUniqueName, gr::block::property::kSetting, {{std::pmr::string(key), std::move(value)}});
        };
        ImGui::SameLine();
        {
            imw::Disabled noFewer(repeatCount == 0U || unbounded);
            if (ImGui::SmallButton(std::format("-###fewer passes {}", group.blockUniqueName).c_str())) {
                _regionButtonPressed = true;
                setHead("max_iterations", gr::Size_t{repeatCount - 1U});
            }
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(unbounded ? "no limit" : std::format("{}{}", tested ? "at most " : "\u00d7", repeatCount).c_str());
        ImGui::SameLine();
        {
            imw::Disabled noMore(unbounded);
            if (ImGui::SmallButton(std::format("+###more passes {}", group.blockUniqueName).c_str())) {
                _regionButtonPressed = true;
                setHead("max_iterations", gr::Size_t{repeatCount + 1U});
            }
        }
        if (tested) {
            const bool testFirst = gr::getProperty<bool>(head->blockSettings, "test_first").value_or(true);
            ImGui::SameLine();
            if (ImGui::SmallButton(std::format("{}###test first {}", testFirst ? "while" : "do-while", group.blockUniqueName).c_str())) {
                _regionButtonPressed = true;
                setHead("test_first", !testFirst);
            }
        }
        if (passes) {
            ImGui::SameLine();
            imw::StyleFloatVar staleLooksDim(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (isLive ? 1.f : .5f));
            ImGui::TextUnformatted(passCountText(*passes).c_str());
        }
    }
    if (!branches.empty()) {
        ImGui::SameLine();
        if (ImGui::SmallButton(std::format("+ {}###add branch {}", kind == RegionKind::PerContext ? "lane" : "branch", group.blockUniqueName).c_str())) {
            _regionButtonPressed = true;
            if (kind == RegionKind::PerContext) {
                auto added = laneAddedOf(group, shownFirstRowBranchOf(group).value_or(0UZ));
                if (added) {
                    addLane(std::move(*added));
                } else {
                    components::Notification::warning(added.error());
                }
            } else {
                const float laneLeft = branches.back().empty() ? aroundMembers.Min.x : nodeRectInCanvas(*branches.back().front()).Min.x;
                editRegion("Undo branch", branchAddedOf(group, _graphModel->knownBlockTypes, laneLeft, aroundMembers.Max.y + 2.f * margin));
            }
        }
    }
    if (stacks.size() < branches.size()) {
        ImGui::SameLine();
        if (ImGui::SmallButton(std::format("{}###stack {}", unstacked ? "as tabs" : "side by side", group.blockUniqueName).c_str())) {
            _regionButtonPressed = true;
            group.setUiConstraint(kUnstackedUiConstraintsKey, gr::pmt::Value(!unstacked));
            if (_relayout == Relayout::Idle) { // rows appear or go: as when a group opens
                _relayout        = Relayout::Measuring;
                _keepLayoutOrder = true;
            }
        }
        if (ImGui::IsItemHovered()) {
            setTooltip("%s", unstacked ? "Show branches with the same blocks as tabs of one row" : "Show each branch in a row of its own");
        }
    }
    if (kind == RegionKind::PerContext) {
        const auto                                                     countOf = [head](const char* key) { return gr::getProperty<gr::Size_t>(head->blockSettings, key).value_or(0U); };
        constexpr std::array<std::pair<const char*, const char*>, 4UZ> kWarnedRuns{{{"n_unknown_context_runs", "unknown context"}, {"n_invalid_selector_runs", "invalid selector"}, {"n_no_active_context_runs", "empty context"}, {"n_no_free_output_runs", "no spare lane"}}}; // the runs before the first context are a normal start
        const auto&                                                    leading = *std::ranges::max_element(kWarnedRuns, {}, [&countOf](const auto& reason) { return countOf(reason.first); });
        const bool                                                     warns   = countOf(leading.first) > 0U;
        ImGui::SameLine();
        {
            imw::StyleColor    warned(ImGuiCol_Text, warns ? palette.status.warning : ImGui::GetStyleColorVec4(ImGuiCol_Text));
            imw::StyleFloatVar staleLooksDim(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (isLive ? 1.f : .5f));
            ImGui::TextUnformatted(warns ? std::format("{} unmatched: {}", countOf("n_unmatched"), leading.second).c_str() : std::format("{} unmatched", countOf("n_unmatched")).c_str());
        }
        if (ImGui::IsItemHovered()) {
            setTooltip("%s", std::format("samples no lane takes, in runs: {} before the first context, {} of a context no lane names, {} of a context that is no valid selector, {} after an empty context, {} with every spare lane taken", countOf("n_before_first_context_runs"), countOf("n_unknown_context_runs"), countOf("n_invalid_selector_runs"), countOf("n_no_active_context_runs"), countOf("n_no_free_output_runs")).c_str());
        }
    }
    ImGui::PopFont();
    _groupTitleWidths.insert_or_assign(group.blockUniqueName, ImGui::GetItemRectMax().x + ax::NodeEditor::GetStyle().NodePadding.z - ax::NodeEditor::GetNodePosition(id).x);
    ax::NodeEditor::Group(groupSize);
    ax::NodeEditor::EndNode();
    ax::NodeEditor::PopStyleColor(4);
    addBlockToBoundingBox(graphBounds, group, ax::NodeEditor::GetNodePosition(id), 0.f);
    const bool isHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && canvasRectOfNode(id).Contains(ImGui::GetMousePos()); // the editor reports no hover over a group's inside, nor knows of a panel above it
    if (!failed && (isHovered || ax::NodeEditor::IsNodeSelected(id))) {
        outlineNode(group, border, ax::NodeEditor::GetStyle().NodeBorderWidth);
    }
    if (failed) {
        drawAlarmRings(canvasRectOfNode(id), fg.nodeRounding, group.errorSinceSeconds);
        if (bellHovered) {
            setTooltipOnCanvas(group.errorText);
        }
    }
    if (foldClicked) {
        _groupFoldRequest = &group;
    }

    auto*      drawList    = ImGui::GetWindowDrawList();
    const auto isClickedIn = [](const ImRect& rect) { return ImGui::IsMouseReleased(ImGuiMouseButton_Left) && rect.Contains(ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left]) && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left); };
    const auto showTab     = [&](std::span<const std::size_t> row, std::size_t shown, std::size_t chosen) { // only a view: the selector keeps its branch
        const auto selected = std::ranges::find(branches[shown], _editPaneContext.selectedBlock());
        if (selected != branches[shown].end()) {
            _editPaneContext.setSelectedBlock(group.findBlockByUniqueName(branches[chosen][static_cast<std::size_t>(selected - branches[shown].begin())]->blockUniqueName), _graphModel);
        }
        for (const std::size_t branch : row) {
            UiGraphBlock* first = group.findBlockByUniqueName(branches[branch].front()->blockUniqueName);
            if (gr::getProperty<bool>(first->blockSettings, "ui_constraints", kShownTabUiConstraintsKey).value_or(false) != (branch == chosen)) {
                first->setUiConstraint(kShownTabUiConstraintsKey, gr::pmt::Value(branch == chosen));
            }
        }
    };
    for (const std::vector<std::size_t>& row : rows) {
        if (branches[row.front()].empty()) {
            continue;
        }
        const std::size_t shown    = shownBranchOf(group, row);
        const auto        tabs     = laneTabsOf(group, row);
        const auto        shownTab = std::ranges::find(tabs, shown, &LaneTab::branch);
        const ImRect      lane     = laneOf(row);
        _laneFrames.emplace_back(lane.Min + ImVec2{1.f, 1.f}, lane.Max - ImVec2{1.f, 1.f});                                                                               // touching is no overlap
        const auto   hueOf              = [isLanes = kind == RegionKind::PerContext](const LaneTab& tab) { return laneHueOf(isLanes ? tab.branch : tab.settingsGroup); }; // a lane's by its context, a case's branch by its settings
        const bool   isActive           = litBranch.has_value() && std::ranges::contains(row, *litBranch);
        const bool   isIdle             = litBranch.has_value() && !isActive;
        const auto   colourOf           = [isIdle](const ImVec4& hue, float alpha) { return ImGui::GetColorU32(ImVec4{hue.x, hue.y, hue.z, hue.w * alpha * (isIdle ? .5f : 1.f)}); };
        const ImVec4 laneHue            = shownTab == tabs.end() ? laneHueOf(row.front()) : hueOf(*shownTab);
        const auto   laneColour         = [&](float alpha) { return colourOf(laneHue, alpha); };
        const auto   restoreDrawChannel = drawOnEdgeChannel(drawList);
        const float  tabHeight          = kTabHeightInFontSizes * font->LegacySize;
        const float  bodyTop            = lane.Min.y + tabHeight;
        const float  tabRadius          = std::min(fg.nodeRounding, .4f * tabHeight);
        const float  textOffset         = .5f * (tabHeight - font->LegacySize);
        const ImRect body(ImVec2{lane.Min.x, bodyTop}, lane.Max);
        drawList->AddRectFilled(body.Min, body.Max, laneColour(.06f), fg.nodeRounding, ImDrawFlags_RoundCornersBottom | ImDrawFlags_RoundCornersTopRight);
        ImVec2 tabAt{lane.Min.x, lane.Min.y};
        ImRect shownTabRect(tabAt, tabAt);
        for (const LaneTab& tab : tabs) {
            const bool   isShown = tab.branch == shown;
            const bool   isLit   = litBranch == tab.branch;
            const ImVec4 hue     = hueOf(tab);
            const ImRect tabRect(ImVec2{tabAt.x, isShown ? lane.Min.y : lane.Min.y + .15f * tabHeight}, ImVec2{tabAt.x + tabWidthOf(tab, font, margin), bodyTop});
            _laneButtons.insert_or_assign(std::format("{} tab {}", group.blockUniqueName, tab.branch), tabRect);
            drawList->AddRectFilled(tabRect.Min, tabRect.Max, isShown ? laneColour(.06f) : colourOf(hue, .15f), tabRadius, ImDrawFlags_RoundCornersTop);
            if (isShown) {
                shownTabRect = tabRect;
            }
            if (isLit) {
                drawList->AddLine(tabRect.Min + ImVec2{tabRadius, 0.f}, ImVec2{tabRect.Max.x - tabRadius, tabRect.Min.y}, colourOf(hue, .9f), 3.f * fg.nodeBorderWidth);
            }
            drawList->AddText(font, font->LegacySize, ImVec2{tabRect.Min.x + .25f * margin, bodyTop - textOffset - font->LegacySize}, colourOf(hue, isShown ? _settingsTextAlpha : .7f * _settingsTextAlpha), tab.label.c_str());
            if (tab.hasOwnSettings) {
                drawList->AddCircleFilled(ImVec2{tabRect.Max.x - .25f * margin - .25f * font->LegacySize, bodyTop - textOffset - .5f * font->LegacySize}, .15f * font->LegacySize, colourOf(hue, _settingsTextAlpha));
            }
            if (ImGui::IsMouseHoveringRect(tabRect.Min, tabRect.Max)) {
                setTooltip("%s", std::format("{}{}{}{}", branchTitleOf(group, tab.branch), isShown ? ", shown" : ": click to show it", isLit ? ", the one running" : "", tab.hasOwnSettings ? std::format(", with settings other than {}'s", branchTitleOf(group, row.front())) : "").c_str());
                if (isClickedIn(tabRect) && !isShown) {
                    _regionButtonPressed = true;
                    showTab(row, shown, tab.branch);
                }
            }
            tabAt.x = tabRect.Max.x + .15f * margin;
        }
        drawList->PathLineTo(body.Min); // the shown tab and the body as one outline, open towards each other
        drawList->PathLineTo(ImVec2{shownTabRect.Min.x, bodyTop});
        drawList->PathArcToFast(shownTabRect.Min + ImVec2{tabRadius, tabRadius}, tabRadius, 6, 9);
        drawList->PathArcToFast(ImVec2{shownTabRect.Max.x - tabRadius, shownTabRect.Min.y + tabRadius}, tabRadius, 9, 12);
        drawList->PathLineTo(ImVec2{shownTabRect.Max.x, bodyTop});
        drawList->PathArcToFast(ImVec2{body.Max.x - fg.nodeRounding, bodyTop + fg.nodeRounding}, fg.nodeRounding, 9, 12);
        drawList->PathArcToFast(body.Max - ImVec2{fg.nodeRounding, fg.nodeRounding}, fg.nodeRounding, 0, 3);
        drawList->PathArcToFast(ImVec2{body.Min.x + fg.nodeRounding, body.Max.y - fg.nodeRounding}, fg.nodeRounding, 3, 6);
        drawList->PathStroke(laneColour(.6f), ImDrawFlags_Closed, (litBranch == shown ? 2.f : 1.f) * fg.nodeBorderWidth);
        tabAt.y = bodyTop - textOffset - font->LegacySize;
        const ImRect removeRect(tabAt, tabAt + ImVec2{font->LegacySize, font->LegacySize});
        _laneButtons.insert_or_assign(std::format("{} remove {}", group.blockUniqueName, shown), removeRect);
        const bool removeHovered = ImGui::IsMouseHoveringRect(removeRect.Min, removeRect.Max);
        drawList->AddText(font, font->LegacySize, tabAt, removeHovered ? ImGui::GetColorU32(LookAndFeel::instance().palette().status.error) : laneColour(_settingsTextAlpha), "\u00d7");
        if (removeHovered) {
            setTooltip("%s", std::format("Remove {} and its blocks", branchTitleOf(group, shown)).c_str());
            if (isClickedIn(removeRect)) {
                _regionButtonPressed = true;
                editRegion("Undo branch removal", branchRemovalOf(group, shown));
            }
        }
    }
}

void FlowgraphEditor::drawGroupFrame(const BoundingBox& frame) {
    const auto&                    fg         = LookAndFeel::instance().flowgraph;
    auto*                          drawList   = ImGui::GetWindowDrawList();
    ImFont*                        font       = LookAndFeel::instance().fontSmall();
    const float                    fontSize   = font->LegacySize;
    const ImU32                    textColour = ImGui::GetColorU32(ImGuiCol_Text, _settingsTextAlpha);
    const float                    labelGap   = fg.pinWidth;
    const std::vector<PortOnFrame> onFrame    = portsOnFrame();
    const auto                     outwardOf  = [this](const UiGraphPort& port) {
        const auto drawn = _pinDirections.find(&port);
        return drawn != _pinDirections.end() ? drawn->second : ImVec2{port.portDirection == gr::PortDirection::INPUT ? -1.f : 1.f, 0.f};
    };
    const auto edgePointOf = [&frame, &outwardOf](const UiGraphPort& port, ImVec2 pivot) {
        const ImVec2                     outward = outwardOf(port);
        const flowgraph_layout::Position onSide  = flowgraph_layout::frameSidePointOf({frame.minX, frame.minY}, {frame.maxX, frame.maxY}, {pivot.x, pivot.y}, {outward.x, outward.y});
        return ImVec2{onSide.x, onSide.y};
    };
    std::vector<ImRect> placedLabels;
    {
        const auto restoreDrawChannel = drawOnEdgeChannel(drawList);
        drawList->AddRect({frame.minX, frame.minY}, {frame.maxX, frame.maxY}, ImGui::ColorConvertFloat4ToU32(LookAndFeel::instance().palette().flowgraph.nodeBorder), fg.nodeRounding, ImDrawFlags_None, fg.nodeBorderWidth);
        for (const PortOnFrame& port : onFrame) {
            if (const auto pivot = _pinPivots.find(port.port); pivot != _pinPivots.end()) {
                const ImU32 portColour = styleForDataType(port.port->portType).color();
                drawList->AddLine(edgePointOf(*port.port, pivot->second), pivot->second, portColour, fg.linkThickness);
                drawList->AddCircleFilled(edgePointOf(*port.port, pivot->second), .5f * fg.pinHeight, portColour);
            }
        }
    }
    for (const PortOnFrame& port : onFrame) {
        const auto pivot = _pinPivots.find(port.port);
        if (pivot == _pinPivots.end() || port.port->ownerBlock == nullptr) {
            continue;
        }
        const ImVec2 outward       = outwardOf(*port.port);
        const bool   onTopOrBottom = outward.y * outward.y > outward.x * outward.x;
        const ImVec2 onEdge        = edgePointOf(*port.port, pivot->second);
        const ImVec2 labelSize     = font->CalcTextSizeA(fontSize, FLT_MAX, 0.f, port.label.c_str());
        const ImVec2 besideEdge    = {outward.x < 0.f ? onEdge.x - labelGap - labelSize.x : onEdge.x + labelGap, onEdge.y - .5f * labelSize.y};
        ImVec2       acrossEdge    = {onEdge.x - .5f * labelSize.x, outward.y < 0.f ? onEdge.y - labelGap - labelSize.y : onEdge.y + labelGap};
        while (onTopOrBottom && std::ranges::any_of(placedLabels, [&](const ImRect& placed) { return placed.Overlaps({acrossEdge, acrossEdge + labelSize}); })) {
            acrossEdge.y += outward.y < 0.f ? -labelSize.y : labelSize.y; // neighbouring ports' labels stack away from the edge
        }
        const ImVec2 labelStart = onTopOrBottom ? acrossEdge : besideEdge;
        placedLabels.emplace_back(labelStart, labelStart + labelSize);
        const std::string& ownerName = port.port->ownerBlock->blockUniqueName;
        if (!_rename || _rename->portName != port.port->portName || _rename->blockUniqueName != ownerName) {
            drawList->AddText(font, fontSize, labelStart, textColour, port.label.c_str());
            ImGui::SetCursorScreenPos(labelStart);
            if (ImGui::InvisibleButton(std::format("frameLabel {}.{}", ownerName, port.port->portName).c_str(), labelSize)) {
                _rename = Rename{.blockUniqueName = ownerName, .newName = port.name, .portName = port.port->portName};
            }
            continue;
        }
        ImGui::SetCursorScreenPos(labelStart);
        if (std::exchange(_rename->focusPending, false)) {
            ImGui::SetKeyboardFocusHere();
        }
        const UiGraphBlock* group           = exportPortTargetBlock();
        const auto          isNamed         = [this](const UiGraphPort& other) { return other.portName == _rename->newName; };
        const bool          nameIsTaken     = _rename->newName != port.name && (std::ranges::any_of(group->_inputPorts, isNamed) || std::ranges::any_of(group->_outputPorts, isNamed));
        const bool          exportedFurther = isExportedFurther(*group, port.name);
        const auto          refusedLook     = nameIsTaken || exportedFurther ? std::optional<imw::StyleColor>(std::in_place, ImGuiCol_Text, LookAndFeel::instance().palette().status.error) : std::nullopt;
        ImGui::SetNextItemWidth(std::max(labelSize.x, LookAndFeel::instance().flowgraph.minimumBlockSize.x));
        const bool entered = ImGui::InputText("##renamePort", &_rename->newName, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        if (nameIsTaken) {
            setItemTooltip("another port of this group has this name");
        } else if (exportedFurther) {
            setItemTooltip("the enclosing group exports this port too: rename it there first");
        }
        if (entered && (nameIsTaken || exportedFurther)) {
            ImGui::SetKeyboardFocusHere(-1);
        } else if (entered) {
            if (!_rename->newName.empty() && _rename->newName != port.name && _graphModel->renameExportedPort(*group, *port.port, port.name, _rename->newName)) {
                undo->reset();
            }
            _rename.reset();
        } else if (ImGui::IsItemDeactivated()) {
            _rename.reset();
        }
    }
}

std::vector<const UiGraphEdge*> FlowgraphEditor::externalEdgesForExportedPort(const std::string& exportedName) const {
    const auto* exportTarget = exportPortTargetBlock();
    const auto* parentGraph  = exportTarget ? exportTarget->parentBlock : nullptr;
    if (!parentGraph) {
        return {};
    }

    const auto isExternalEdge = [exportTarget, &exportedName](const UiGraphEdge& edge) {
        const auto matches = [&](const UiGraphPort* port) { return port && port->ownerBlock == exportTarget && port->portName == exportedName; };
        return matches(edge.edgeSourcePort) || matches(edge.edgeDestinationPort);
    };
    return parentGraph->childEdges | std::views::filter(isExternalEdge) | std::views::transform([](const UiGraphEdge& edge) { return &edge; }) | std::ranges::to<std::vector>();
}

const UiGraphEdge* FlowgraphEditor::internalEdgeForInputPort(const ExportPortMessageData& request) const {
    if (request.portDirection != "input") {
        return nullptr;
    }
    const auto* root = rootBlock();
    if (!root) {
        return nullptr;
    }

    const auto it = std::ranges::find_if(root->childEdges, [&request](const UiGraphEdge& edge) {
        return edge.edgeDestinationPort && edge.edgeDestinationPort->ownerBlock &&                 //
               edge.edgeDestinationPort->ownerBlock->blockUniqueName == request.uniqueBlockName && //
               edge.edgeDestinationPort->portName == request.portName;
    });
    return it != root->childEdges.end() ? std::addressof(*it) : nullptr;
}

void FlowgraphEditor::exportAllUnusedPorts() {
    if (_editorLevel == 0) {
        return;
    }
    auto* rootBlock = this->rootBlock();
    if (!rootBlock) {
        return;
    }

    const auto& edges        = rootBlock->childEdges;
    const auto* exportTarget = exportPortTargetBlock();

    for (const auto& block : rootBlock->childBlocks) {
        if (block->isHidden()) {
            continue;
        }
        auto exportUnconnected = [this, exportTarget, &block, &edges](const std::vector<UiGraphPort>& ports, const std::string& direction) {
            for (const auto& port : ports) {
                if (isPortConnected(port, edges)) {
                    continue;
                }
                if (port.isExportedTo(exportTarget)) {
                    continue;
                }
                requestExportPort(ExportPortMessageData{
                    .uniqueBlockName = block->blockUniqueName,
                    .portDirection   = direction,
                    .portName        = port.portName,
                    .exportedName    = getDefaultExportedName(&port),
                    .exportFlag      = true,
                });
            }
        };

        exportUnconnected(block->_inputPorts, "input");
        exportUnconnected(block->_outputPorts, "output");
    }
}

FlowgraphPage::~FlowgraphPage() = default;

void FlowgraphPage::reset() {
    _newBlockSelector._onTypeSelected = {}; // it acts through an editor
    _editors.clear();
    _graphPreviews.closeAll();
}

void FlowgraphPage::updateGraphPreviews(std::chrono::steady_clock::time_point now) {
    if (_graphModel == nullptr || _dashboard == nullptr) {
        return;
    }
    if (now - _graphPreviewsLastShown > std::chrono::duration<float>(LookAndFeel::instance().flowgraph.graphPreviewRemovalDelaySeconds)) {
        _graphPreviews.closeAll();
    } else if (!areGraphPreviewsEnabled()) {
        std::ranges::fill(_graphPreviews.previewPool, std::nullopt); // a peek is asked for, so it shows anyway
    }
    _graphPreviews.update(*_graphModel, _dashboard->blockRegistry);
}

void FlowgraphPage::pushEditor(std::string name, UiGraphModel& graphModel, UiGraphBlock* rootBlock) {
    assert(rootBlock && "An editor needs to have a root block defined");
    assert(!rootBlock->blockUniqueName.empty() && isGroup(*rootBlock) && "An editor needs to have a root block defined and initialized");

    auto& editor = _editors.emplace_back(name, graphModel, rootBlock, _editors.size());

    editor.updateStyle();
    editor.requestBlockControlsPanel = requestBlockControlsPanel;
    editor.showEditorControls        = showEditorControls;
    editor.showUiControlBlocks       = showUiControlBlocks;

    editor.requestGraphEdit = [&](UiGraphBlock* block) {
        if (currentEditor().isEditPending()) {
            components::Notification::warning(std::string(kEditStillApplied));
            return;
        }
        pushEditor(block->blockUniqueName, graphModel, block);
    };
    editor.requestFlowgraphFile = [this] { requestFlowgraphFile(); };
    editor.requestApplyGraph    = [this](std::string graphYaml) { applyGraph(std::move(graphYaml)); };
    editor.undo                 = std::addressof(undo);
    editor.contextsToActivate   = std::addressof(contextsToActivate);

    editor.drawUiControlWidget = [this](const UiGraphBlock& control, float maxWidth) { drawUiControlWidget(control, maxWidth); };

    editor.graphPreviews = std::addressof(_graphPreviews);

    editor.chooseBlockType = [this](std::map<std::string, std::set<std::string>> types, std::function<void(std::string)> onChosen) {
        _newBlockSelector.data = std::move(types);
        _newBlockSelector.open(std::move(onChosen));
    };

    // owned by the editor: the reference stays valid
    editor.openNewSubGraphSelectorCallback = [this, &editor](UiGraphModel* /*_graphModel*/) {
        if (auto owner = editor.ownersForRoot()) {
            _newBlockSelector.data = editor.graphModel()->knownSchedulerTypes;
            _newBlockSelector.open([this, graphModel = editor.graphModel(), owner = std::move(*owner)](std::string type) {
                sendEmplaceBlockMessage(*graphModel, owner, std::move(type));
                undo.reset();
            });
        }
    };

    // remote signals only in the root graph
    if (_dashboard && _editors.size() == 1) {
        editor.openAddRemoteSignalCallback = [this](UiGraphModel* editorGraphModel) {
            if (!editorGraphModel) {
                return;
            }
            try {
                if (!_remoteSignalSelector) {
                    _remoteSignalSelector = std::make_unique<SignalSelector>(*editorGraphModel);
                }
                _remoteSignalSelector->open();
            } catch (const std::exception& error) {
                components::Notification::error(std::format("Failed to open signal selector: {}", error.what()));
            }
        };
    }

    if (const std::size_t level = _editors.size() - 1UZ; level > 0UZ) {
        editor.requestLeave = [this, level] { _leaveToEditorLevel = level - 1UZ; };
    }
}

void FlowgraphPage::popEditor() {
    _newBlockSelector._onTypeSelected = {}; // it acts through an editor
    if (_editors.back()._paste == FlowgraphEditor::PasteState::Reading) {
        components::Notification::warning("The paste the browser has yet to read from the clipboard is dropped with the group left.");
    }
    _editors.pop_back();
    if (_editors.size() > 0) {
        currentEditor().graphModel()->requestFullUpdate();
    }
}

void FlowgraphPage::updateStyle() {
    for (auto& editor : _editors) {
        editor.updateStyle();
    }
}

void FlowgraphPage::drawLocalNodeEditor(ImVec2 size) {
    if (!_editors.empty()) {
        drawNodeEditorTab(size);
    } else if (_graphModel && !_graphModel->rootBlock.blockUniqueName.empty()) {
        pushEditor("rootBlock node editor", *_graphModel, std::addressof(_graphModel->rootBlock));
    }
}

void FlowgraphPage::drawUiControlWidget(const UiGraphBlock& control, float maxWidth) {
    if (!_dashboard) {
        return;
    }
    if (const auto block = findDrawableBlock(_dashboard->session, gr::UICategory::Toolbar, control.blockUniqueName)) {
        imw::Group widget; // sandboxes whatever the block does, e.g. a different behaviour when it ends with SameLine()
        auto       fullConfig = DrawableBlockConfig{.maxWidth = maxWidth, .drawingContext = DrawableBlockConfig::DrawingContext::FlowgraphView};
        if (control.ownerGraph) {
            control.ownerGraph->aggregateAndApplyControlledProperties(fullConfig, control);
        }
        std::ignore = block->draw(fullConfig.toMap().value_or(gr::property_map{}));
    }
}

void FlowgraphPage::drawNodeEditorTab(ImVec2 contentSize) {
    auto         contentTopLeft       = ImGui::GetCursorPos();
    const ImVec2 contentScreenTopLeft = ImGui::GetCursorScreenPos();

    FlowgraphEditor::GraphPreviewDockResult graphPreviewDock; // drawn first: hovering a docked preview highlights its block
    if (currentEditor().showsGraphPreviewDock()) {
        const auto& flowgraph              = LookAndFeel::instance().flowgraph;
        const float landscapeGrowth        = gAppState.compact && contentSize.x > contentSize.y ? flowgraph.compactLandscapeDockGrowth : 1.f;
        const float maxDockHeight          = gAppState.compact ? contentSize.y * flowgraph.compactDockMaxHeightFraction * landscapeGrowth : contentSize.y;
        const float graphPreviewDockHeight = std::min(flowgraph.graphPreviewDockHeight * landscapeGrowth, maxDockHeight);
        contentSize.y -= graphPreviewDockHeight;
        imw::PushCursorPosition cursorAboveDock; // the dock would leave the cursor below itself, past the end of the page
        graphPreviewDock = currentEditor().drawGraphPreviewDock(contentScreenTopLeft + ImVec2{0.f, contentSize.y}, ImVec2{contentSize.x, graphPreviewDockHeight});
    }

    std::size_t level               = 0UZ;
    ImVec2      editorScreenTopLeft = contentScreenTopLeft;
    for (auto& editor : _editors) {
        if (level != 0) {
            const float levelPadding = LookAndFeel::instance().flowgraph.nestedEditorInset;
            contentTopLeft += ImVec2(levelPadding, levelPadding);
            editorScreenTopLeft += ImVec2(levelPadding, levelPadding);
            contentSize -= ImVec2(2 * levelPadding, 2 * levelPadding);
        }

        if (&editor == &_editors.back()) {
            editor.draw(contentTopLeft, contentSize, graphPreviewDock);

            if (_remoteSignalSelector) {
                for (const auto& selectedRemoteSignal : _remoteSignalSelector->drawAndReturnSelected()) {
                    _dashboard->addRemoteSignal(selectedRemoteSignal);
                }
            }

            _newBlockSelector.draw();
        }
        level++;
    }

    if (_editors.size() > 1UZ) {
        const auto crumbName = [this](std::size_t editorLevel) -> std::string {
            const UiGraphBlock* group = _editors[editorLevel].exportPortTargetBlock();
            return editorLevel == 0UZ || group == nullptr ? std::string("Local") : group->blockName;
        };
        const float                padding = LookAndFeel::instance().flowgraph.controlsBarPadding;
        const CanvasOverlayColours overlayColours;
        imw::PushCursorPosition    cursorBeforeBreadcrumb;
        ImGui::SetCursorScreenPos(editorScreenTopLeft + ImVec2{padding, padding});
        imw::Child        breadcrumb("Breadcrumb", ImVec2{}, ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
        const std::size_t parentLevel = _editors.size() - 2UZ;
        if (controlsButton(kBackIcon, "Back (Esc)")) {
            _leaveToEditorLevel = parentLevel;
        }
        for (std::size_t crumb = contentSize.x < kNarrowCanvasWidth ? parentLevel : 0UZ; crumb <= parentLevel; ++crumb) {
            imw::ChangeId crumbId(static_cast<int>(crumb));
            ImGui::SameLine();
            if (ImGui::Button(crumbName(crumb).c_str())) {
                _leaveToEditorLevel = crumb;
            }
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(kCrumbSeparator);
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(crumbName(_editors.size() - 1UZ).c_str());
    }

    if (const auto leaveTo = currentEditor().isEditPending() ? std::nullopt : std::exchange(_leaveToEditorLevel, std::nullopt); leaveTo && *leaveTo + 1UZ < _editors.size()) {
        UiGraphBlock* leftGroup = nullptr;
        while (_editors.size() > *leaveTo + 1UZ) {
            leftGroup = _editors.back().exportPortTargetBlock();
            popEditor();
        }
        if (leftGroup != nullptr) {
            FlowgraphEditor& parent = currentEditor();
            parent.makeCurrent();
            ax::NodeEditor::ClearSelection();
            ax::NodeEditor::SelectNode(ax::NodeEditor::NodeId(leftGroup));
            const ImVec2 groupTopLeft = ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(leftGroup));
            const ImRect groupRect(groupTopLeft, groupTopLeft + ax::NodeEditor::GetNodeSize(ax::NodeEditor::NodeId(leftGroup)));
            if (!imw::node_editor::toEditorContextInternal(parent._editorPtr)->GetViewRect().Contains(groupRect)) {
                parent.requestFocusOnBlock(leftGroup->blockUniqueName);
            }
        }
    }

    if (graphPreviewDock.drawResult && graphPreviewDock.drawResult->interaction.action == GraphPreviewInteraction::Action::DoubleClicked) {
        if (const GraphPreview* preview = _graphPreviews.findPreviewWithId(graphPreviewDock.drawResult->previewId)) {
            jumpViewToBlock(preview->targetBlockUniqueName);
        }
    }
}

void FlowgraphPage::jumpViewToBlock(std::string_view blockUniqueName) {
    const UiGraphBlock* block = _graphModel->recursiveFindBlockByUniqueName(blockUniqueName).block;
    if (block == nullptr || block->parentBlock == nullptr) {
        return;
    }
    if (currentEditor().isEditPending()) {
        components::Notification::warning(std::string(kEditStillApplied));
        return;
    }

    std::vector<UiGraphBlock*> enclosingGraphsInnermostFirst;
    for (UiGraphBlock* graph = block->parentBlock; graph != nullptr; graph = graph->parentBlock) {
        enclosingGraphsInnermostFirst.push_back(graph);
    }
    while (_editors.size() > 1UZ && !std::ranges::contains(enclosingGraphsInnermostFirst, currentEditor().rootBlock())) {
        popEditor();
    }
    const auto currentRoot = std::ranges::find(enclosingGraphsInnermostFirst, currentEditor().rootBlock());
    if (currentRoot == enclosingGraphsInnermostFirst.end()) {
        return;
    }
    for (UiGraphBlock* subgraph : std::ranges::subrange(enclosingGraphsInnermostFirst.begin(), currentRoot) | std::views::reverse) {
        // an editor of a scheduler block has the graph of the scheduler as its root
        if (currentEditor().rootBlock() != subgraph) {
            pushEditor(subgraph->blockUniqueName, *_graphModel, subgraph);
        }
    }
    currentEditor().requestFocusOnBlock(std::string(blockUniqueName));
}

void FlowgraphPage::requestFlowgraphFile() {
    if (!_editors.empty()) {
        if (auto owner = _editors.front().ownersForRoot()) {
            _graphModel->send(gr::message::Command::Get, owner->scheduler, gr::scheduler::property::kGraphGRC);
        }
    }
}

void FlowgraphPage::requestLocalYamlRefresh() {
    _graphModel->localFlowgraphGrc.clear();
    _localYamlAwaitsFile = true;
    requestFlowgraphFile();
}

void FlowgraphPage::applyGraph(std::string graphYaml) {
    if (requestApplyGraph) {
        requestApplyGraph(std::move(graphYaml));
    } else if (auto owner = _editors.front().ownersForRoot()) {
        contextsToActivate.clear(); // the graph model stays: its blocks would be found before the exchange
        _graphModel->send(gr::message::Command::Set, owner->scheduler, gr::scheduler::property::kGraphGRC, {{gr::message::key::kYaml, std::move(graphYaml)}});
    }
}

void FlowgraphPage::drawLocalYamlTab(const ImRect& rect) {
    if (textButton("Reset")) {
        requestLocalYamlRefresh();
    }
    if (_localYamlAwaitsFile && !_graphModel->localFlowgraphGrc.empty()) {
        _localYaml           = _graphModel->localFlowgraphGrc;
        _localYamlAwaitsFile = false;
    }

    ImGui::SameLine();
    if (textButton("Apply")) {
        undo.reset();
        applyGraph(_localYaml);
    }

    ImGui::SameLine();
    if (textButton("Copy")) {
        ImGui::SetClipboardText(_localYaml.c_str());
    }
    ImGui::SameLine();
    if (textButton("Paste")) {
        clipboard::requestPaste();
    }
    if (std::optional<std::string> pasted = clipboard::takePasted(); pasted && !pasted->empty()) {
        _localYaml           = std::move(*pasted);
        _localYamlAwaitsFile = false;
    }

    if (ImGui::InputTextMultiline("##grc", &_localYaml, rect.Max - ImGui::GetCursorScreenPos())) {
        _localYamlAwaitsFile = false; // the typed text stays
    }
}

namespace {

constexpr const char* kLocalTabLabel     = "Local";
constexpr const char* kLocalYamlTabLabel = "Local - YAML";

} // namespace

void FlowgraphPage::drawWidgetOfPageLayout(std::string_view widget, const ImRect& rect) {
    using enum Tab;
    ImGui::SetCursorScreenPos(rect.Min);
    if (widget == "flowgraphLocalTab" && tabButton(kLocalTabLabel, _selectedTab == LocalGraph, rect.GetSize())) {
        _selectedTab = LocalGraph;
    } else if (widget == "flowgraphYamlTab" && tabButton(kLocalYamlTabLabel, _selectedTab == LocalYaml, rect.GetSize())) {
        if (_selectedTab != LocalYaml) {
            requestLocalYamlRefresh();
        }
        _selectedTab = LocalYaml;
    } else if (widget == "flowgraphTabContents") {
        switch (_selectedTab) {
        case LocalGraph: drawLocalNodeEditor(rect.GetSize()); break;
        case LocalYaml: drawLocalYamlTab(rect); break;
        }
    }
}

void FlowgraphPage::draw() noexcept {
    if (_graphModel == nullptr) {
        return;
    }
    _graphPreviewsLastShown = std::chrono::steady_clock::now();
    updateGraphPreviews(_graphPreviewsLastShown);
    if (std::exchange(_seenSettingsEditCount, _graphModel->settingsEditCount) != _graphModel->settingsEditCount) {
        undo.reset();
    }
    if (!_contextsDue.empty() && _graphModel->rootSchedulerRunning && !_graphModel->rootBlock.childBlocks.empty()) {
        for (const auto& [path, context] : std::exchange(_contextsDue, {})) {
            if (UiGraphBlock* block = _graphModel->findBlockByPath(path).block) {
                block->setActiveContext({.context = context, .time = 0}); // 0: its latest version
            }
        }
    }

    if (!showEditorControls) {
        drawLocalNodeEditor(ImGui::GetContentRegionAvail());
        return;
    }

    const ImRect                 root(ImGui::GetCursorScreenPos(), ImGui::GetCursorScreenPos() + ImGui::GetContentRegionAvail());
    const layout::PreferredSizes preferredSizes{
        {"flowgraphLocalTab", {.size = calculateTabButtonPreferredSize(kLocalTabLabel), .widthPerHeight = 0.f}},
        {"flowgraphYamlTab", {.size = calculateTabButtonPreferredSize(kLocalYamlTabLabel), .widthPerHeight = 0.f}},
    };
    components::LayoutOfTheme&           layouts    = components::themeLayouts().flowgraphPage;
    const components::LayoutAndPlacement pageLayout = layouts.place(layouts.layout(), {}, root, preferredSizes);
    components::drawPlacedLayout(pageLayout.svgLayout, pageLayout.placed, [this, &pageLayout](std::size_t node, const ImRect& rect) { drawWidgetOfPageLayout(pageLayout.svgLayout.nodes[node].widget, rect); });
}

} // namespace gr::od
