#include "GraphModel.hpp"

#include "components/DataTypeStyle.hpp"
#include "components/ImGuiNotify.hpp"

#include <gnuradio-4.0/meta/utils.hpp>

#include <gnuradio-4.0/ContextSelector.hpp>
#include <gnuradio-4.0/Logger.hpp>
#include <gnuradio-4.0/PmtTypeHelpers.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/YamlPmt.hpp>
#include <gnuradio-4.0/formatter/ValueFormatter.hpp>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <random>
#include <ranges>
#include <set>
#include <span>
#include <utility>

#include "MapUtils.hpp"
#include "charts/BlockTypes.hpp"

#include "blocks/TargetMap.hpp"

using namespace gr::od;

using namespace std::string_literals;

bool gr::od::isChartTypeName(std::string_view typeName) { return charts::chartTypes().contains(registeredId(typeName)); }

bool gr::od::isPlotSinkTypeName(std::string_view typeName) { return plotSinkTypes().contains(registeredId(typeName)); }

bool gr::od::isDataSetPlotSinkTypeName(std::string_view typeName) {
    const auto type = plotSinkTypes().find(registeredId(typeName));
    return type != plotSinkTypes().end() && type->second;
}

namespace {
[[nodiscard]] double uiSeconds() { return ImGui::GetCurrentContext() != nullptr ? ImGui::GetTime() : 0.; } // a model without a UI, as in its tests, has no frame clock

constexpr std::size_t                       kMaxPortCollectionSize = 1024UZ;
constexpr std::string_view                  kStoredSettingsRequest = "stored:"; // then the context's name, so that a late reply cannot fill another context
constexpr std::string_view                  kStoredSettingEdit     = "store:";
constexpr std::array<std::string_view, 3UZ> kSettingsOutsideContexts{"name", "unique_name", "ui_constraints"}; // a block's identity, links and place

constexpr std::string_view kLoopType            = "gr::basic::Loop"; // a region's head, without its template arguments
constexpr std::string_view kCaseType            = "gr::basic::Case";
constexpr std::string_view kPassThroughType     = "gr::testing::Copy";                  // a new body's or branch's one block, without its template arguments
constexpr std::string_view kSelectorType        = "gr::basic::SignalGenerator<uint32>"; // of the constant selector a new case gets
constexpr std::string_view kDeviceGroupType     = "gr::DeviceGroup";
constexpr std::string_view kBlockTypesNotLoaded = "The block types are not loaded yet: refresh the graph from the canvas menu.";

[[nodiscard]] const gr::module::InstanceEntry* registeredType(const gr::BlockRegistry::Snapshot& registered, std::string_view typeName) {
    const gr::module::InstanceEntry* block = registered.entry(typeName, gr::BlockRegistry::EntryKind::block);
    return block != nullptr ? block : registered.entry(typeName, gr::BlockRegistry::EntryKind::scheduler);
}

[[nodiscard]] bool isStoredPerContext(const gr::od::UiGraphBlock& block, std::string_view key) {
    const bool hasLinkedInput = block.parentBlock != nullptr && std::ranges::any_of(block.parentBlock->childEdges, [&block](const gr::od::UiGraphEdge& edge) { return edge.edgeDestinationPort->ownerBlock == &block; });
    const bool followsTags    = hasLinkedInput && std::ranges::contains(gr::tag::kDefaultTags, key); // a stored value would stop it following its tag
    return !followsTags && !std::ranges::contains(kSettingsOutsideContexts, key);
}

[[nodiscard]] bool isHiddenByIssuedGraphPreview(const gr::property_map& parameters, const std::set<std::uint64_t>& issuedGraphPreviewIds) {
    const auto previewId = gr::getProperty<std::uint64_t>(parameters, "ui_constraints", kGraphPreviewIdUiConstraintsKey);
    return previewId && issuedGraphPreviewIds.contains(*previewId) && gr::getProperty<bool>(parameters, "ui_constraints", kHiddenBlockUiConstraintsKey).value_or(false);
}

[[nodiscard]] const gr::od::UiGraphBlock* exportsHolderOf(const gr::od::UiGraphBlock& block) { // the group, or its scheduler, whose exports name the ports of `block`
    const gr::od::UiGraphBlock* graph = block.parentBlock;
    if (graph == nullptr) {
        return nullptr;
    }
    return graph->parentBlock != nullptr && graph->parentBlock->isScheduler() ? graph->parentBlock : graph;
}

[[nodiscard]] bool isSavedLink(const gr::od::UiGraphEdge& edge) { // a preview's hidden blocks and their links are left out of the file a structural edit rewrites
    return edge.edgeSourcePort != nullptr && edge.edgeDestinationPort != nullptr && !edge.edgeSourcePort->ownerBlock->isHidden() && !edge.edgeDestinationPort->ownerBlock->isHidden();
}
} // namespace

std::uint64_t gr::od::randomGraphPreviewIdStart() { return std::random_device{}(); }

std::uint64_t UiGraphModel::issueGraphPreviewId() {
    issuedGraphPreviewIds.insert(++_lastGraphPreviewId);
    return _lastGraphPreviewId;
}

bool UiGraphBlock::isHidden() const { return ownerGraph != nullptr && isHiddenByIssuedGraphPreview(blockSettings, ownerGraph->issuedGraphPreviewIds); }

UiGraphBlock::~UiGraphBlock() {
    if (ownerGraph) {
        ownerGraph->blockDestructionCount++;
        if (ownerGraph->selectedBlock == this) {
            ownerGraph->selectedBlock = nullptr;
        }
    }
}

auto UiGraphBlock::findBlockIteratorBy(std::initializer_list<SearchProperty> searchProperties, std::string_view value) {
    assert(std::get_if<GraphBlockInfo>(&blockCategoryInfo) && "This makes sense only for graphs");
    auto it = std::ranges::find_if(childBlocks, [&](const auto& block) {
        for (auto searchProperty : searchProperties) {
            if (searchProperty == SearchProperty::UniqueName) {
                if (block->blockUniqueName == value) {
                    return true;
                }
            } else if (searchProperty == SearchProperty::Name) {
                if (block->blockName == value) {
                    return true;
                }
            }
        }
        return false;
    });
    return std::make_pair(it, it != childBlocks.end());
}

std::optional<std::string> UiGraphPort::getExportedName(const UiGraphBlock* exportedTo) const {
    assert(!exportedTo || exportedTo->isGraph() || exportedTo->isScheduler());
    const auto& exportedPorts = [this, exportedTo]() -> std::set<UiGraphBlock::PortNameMapper> {
        if (!ownerBlock || !exportedTo) {
            return {};
        }
        const auto& map      = (portDirection == gr::PortDirection::INPUT) ? exportedTo->exportedInputPorts : exportedTo->exportedOutputPorts;
        auto        iterator = map.find(ownerBlock->blockUniqueName);
        if (iterator != std::end(map)) {
            return iterator->second;
        }
        return {};
    }();

    auto iterator = std::ranges::find_if(exportedPorts, [this](const auto& portmapper) { return portmapper.internalName == portName; });
    if (iterator != std::end(exportedPorts)) {
        return iterator->exportedName;
    }
    return {};
}

UiGraphBlock* UiGraphBlock::findBlockByUniqueName(const std::string& uniqueName) {
    auto [it, found] = findBlockIteratorBy({SearchProperty::UniqueName}, uniqueName);
    if (found) {
        return it->get();
    } else {
        return nullptr;
    }
}

auto UiGraphBlock::findPortIteratorByName(auto& ports, const std::string& portName) {
    auto it = std::ranges::find_if(ports, [&](const auto& port) { return port.portName == portName; });
    return std::make_pair(it, it != ports.end());
}

void UiGraphBlock::emplaceChild(const gr::property_map& blockData) {
    // only graphs have children emplaced; a scheduler's one child, the graph, is there from the start
    auto* thisGraphInfo = std::get_if<GraphBlockInfo>(&blockCategoryInfo);
    assert(thisGraphInfo);

    const auto newBlockUniqueName = gr::getProperty<std::string>(blockData, gr::serialization_fields::kBlockUniqueName).value_or(std::string{});
    const auto [it, found]        = findBlockIteratorBy({SearchProperty::UniqueName}, newBlockUniqueName);
    if (found) {
        UiGraphBlock& block = *it->get();
        block.setBlockData(blockData);
    } else {
        const auto [newBlockOwnerSchedulerUniqueName, newBlockOwnerGraphUniqueName] = [&] -> std::pair<std::string, std::string> {
            // a child of this graph: our owner scheduler, and this graph as its owner
            return {thisGraphInfo->ownerSchedulerUniqueName, blockUniqueName};
        }();

        childBlocks.push_back(ownerGraph->makeGraphBlock(this, blockData, newBlockOwnerSchedulerUniqueName, newBlockOwnerGraphUniqueName));
    }
}

bool UiGraphBlock::removeChild(const std::string& uniqueName) {
    auto [blockIt, found] = findBlockIteratorBy({SearchProperty::UniqueName}, uniqueName);
    if (!found) {
        gr::log::debug("requestFullUpdate reason: requested an unknown block to be removed {}", uniqueName);
        ownerGraph->requestFullUpdate();
        return false;
    }

    removeEdgesForBlock(*blockIt->get());

    childBlocks.erase(blockIt);

    return true;
}

void UiGraphBlock::emplaceEdge(const gr::property_map& data) {
    auto edge = parseEdgeData(data);
    if (edge) {
        childEdges.emplace_back(std::move(*edge));
    } else {
        gr::log::debug("requestFullUpdate reason: failed to read edge data {}", data);
        ownerGraph->requestFullUpdate();
    }
}

void UiGraphBlock::setSchedulerGraph(const gr::property_map& data) {
    assert(isScheduler());
    const auto& children = gr::getProperty<gr::property_map>(data, "children"s).value_or(gr::property_map{});
    assert(children.size() == 1 && "Schedulers contain only a single child -- the graph");

    for (const auto& [graphUniqueName, graphValue] : children) {
        const bool found     = !childBlocks.empty() && childBlocks[0]->blockUniqueName == std::string_view(graphUniqueName);
        const auto graphData = graphValue.get_if<gr::property_map>();
        if (!graphData) {
            continue;
        }
        if (found) {
            childBlocks[0]->setBlockData(*graphData);
        } else {
            childBlocks.clear();
            childBlocks.push_back(ownerGraph->makeGraphBlock(this, *graphData, blockUniqueName, {}));
        }
    }
}

void UiGraphBlock::setGraphChildren(const gr::property_map& data) {
    std::set<std::string> childrenUniqueNames;

    if (data.contains("children"s)) {
        const auto& children = gr::getProperty<gr::property_map>(data, "children"s).value_or(gr::property_map{});
        for (const auto& [childUniqueName, blockValue] : children) {
            childrenUniqueNames.insert(std::string(childUniqueName));
            const auto [blockIt, found] = findBlockIteratorBy({SearchProperty::UniqueName}, childUniqueName);
            const auto blockData        = blockValue.get_if<gr::property_map>();
            if (!blockData) {
                continue;
            }
            if (found) {
                (*blockIt)->setBlockData(*blockData);
            } else {
                emplaceChild(*blockData);
            }
        }
    } else {
        const auto& children = gr::getProperty<gr::Tensor<gr::pmt::Value>>(data, "graph"s, "blocks"s).value_or(gr::Tensor<gr::pmt::Value>{});
        for (const auto& blockData : children) {
            const auto mapOpt = blockData.get_if<gr::property_map>();
            if (!mapOpt) {
                continue;
            }
            const auto& map        = *mapOpt;
            const auto& uniqueName = gr::getProperty<std::string>(map, "unique_name"s).value_or(std::string{});
            childrenUniqueNames.insert(uniqueName);
            const auto [blockIt, found] = findBlockIteratorBy({SearchProperty::UniqueName}, uniqueName);
            if (found) {
                (*blockIt)->setBlockData(map);
            } else {
                emplaceChild(map);
            }
        }
    }

    // like erase-remove, but the removed blocks are disconnected first
    const auto toRemove = std::partition(childBlocks.begin(), childBlocks.end(), [&childrenUniqueNames](const auto& child) { //
        return childrenUniqueNames.contains(child->blockUniqueName);
    });
    for (auto it = toRemove; it != childBlocks.end(); ++it) {
        removeEdgesForBlock(**it);
    }

    childBlocks.erase(toRemove, childBlocks.end());

    childEdges.clear();
    if (data.contains("edges"s)) {
        const auto& edges = gr::getProperty<gr::property_map>(data, "edges"s).value_or(gr::property_map{});
        for (const auto& [index, edgeValue] : edges) {
            const auto edgeData = edgeValue.get_if<gr::property_map>();
            if (!edgeData) {
                continue;
            }

            auto edge = parseEdgeData(*edgeData);
            if (edge) {
                childEdges.emplace_back(std::move(*edge));
            } else {
                components::Notification::error("Invalid edge ignored");
            }
        }
    } else {
        const auto& edges = gr::getProperty<gr::Tensor<gr::pmt::Value>>(data, "graph"s, "connections"s).value_or(gr::Tensor<gr::pmt::Value>{});
        for (const auto& edgeData : edges) {
            const auto edgeProperties = edgeData.value_or(gr::Tensor<gr::pmt::Value>{});
            if (edgeProperties.size() < 4) {
                components::Notification::error("Invalid connection ignored");
                continue;
            }

            // edge format: [sourceBlockName, sourcePort, destinationBlockName, destinationPort, ?minBufferSize]
            gr::property_map map{
                {std::pmr::string(gr::serialization_fields::kEdgeSourceBlock), edgeProperties[0]},      //
                {std::pmr::string(gr::serialization_fields::kEdgeSourcePort), edgeProperties[1]},       //
                {std::pmr::string(gr::serialization_fields::kEdgeDestinationBlock), edgeProperties[2]}, //
                {std::pmr::string(gr::serialization_fields::kEdgeDestinationPort), edgeProperties[3]}   //
            };
            if (edgeProperties.size() > 4) {
                map[std::pmr::string(gr::serialization_fields::kEdgeMinBufferSize)] = edgeProperties[4];
            }

            auto edge = parseEdgeData(map);
            if (edge) {
                childEdges.emplace_back(std::move(*edge));
            } else {
                components::Notification::error("Invalid edge ignored");
            }
        }
    }
}

void UiGraphBlock::setSetting(std::string_view keyToUpdate, gr::pmt::Value&& updatedValue) {
    if (!ownerGraph) {
        return;
    }
    ++ownerGraph->settingsEditCount;

    if (keyToUpdate == "name" && updatedValue.is_string() && updatedValue.value_or(std::string_view{}) != blockName) {
        const std::string validName = sanitizeUserInputtedName(updatedValue.value_or(std::string_view{}));
        updatedValue                = ownerGraph->nameRegistry.ensureNameIsUnique(validName);
    }

    if (isStoredPerContext(*this, keyToUpdate)) { // GR4 only stages a live edit: the context would restore its stored value when it applies anew
        setStoredSetting(activeContext.context, keyToUpdate, gr::pmt::Value(updatedValue));
    }
    ownerGraph->send(gr::message::Command::Set, blockUniqueName, gr::block::property::kSetting, {{std::pmr::string(keyToUpdate), std::move(updatedValue)}});
}

void UiGraphBlock::setUiConstraints(gr::property_map constraints) {
    blockSettings.insert_or_assign(std::pmr::string("ui_constraints"), constraints);
    unconfirmedUiConstraints = constraints;
    ownerGraph->send(gr::message::Command::Set, blockUniqueName, gr::block::property::kSetting, {{"ui_constraints", std::move(constraints)}});
}

void UiGraphBlock::setUiConstraint(std::string_view key, gr::pmt::Value value) {
    auto unconfirmed = unconfirmedUiConstraints.value_or(gr::property_map{});
    unconfirmed.insert_or_assign(key, value);
    auto constraints = gr::getProperty<gr::property_map>(blockSettings, "ui_constraints").value_or(gr::property_map{});
    constraints.insert_or_assign(key, std::move(value));
    setUiConstraints(std::move(constraints));
    unconfirmedUiConstraints = std::move(unconfirmed); // only the key set here: the block's other entries follow its replies
}

void UiGraphBlock::resetDefaults() {
    ownerGraph->send(gr::message::Command::Set, blockUniqueName, gr::block::property::kResetDefaults);
    setSetting("name", gr::pmt::Value(blockName)); // the defaults are the values at load, the name and the place among them
    setUiConstraints(gr::getProperty<gr::property_map>(blockSettings, "ui_constraints").value_or(gr::property_map{}));
    ownerGraph->send(gr::message::Command::Get, blockUniqueName, gr::block::property::kSetting); // GR4 sends no reply to a reset
}

void UiGraphBlock::keepUnconfirmedUiConstraints() {
    if (!unconfirmedUiConstraints) {
        return;
    }
    auto       reported   = gr::getProperty<gr::property_map>(blockSettings, "ui_constraints").value_or(gr::property_map{});
    const auto isReported = [&reported](const auto& entry) {
        const auto found = reported.find(entry.first);
        return found != reported.end() && (*found).second == entry.second;
    };
    if (std::ranges::all_of(*unconfirmedUiConstraints, isReported)) {
        unconfirmedUiConstraints.reset();
        return;
    }
    for (const auto& [key, value] : *unconfirmedUiConstraints) {
        reported.insert_or_assign(key, value);
    }
    blockSettings.insert_or_assign(std::pmr::string("ui_constraints"), std::move(reported));
}

void UiGraphBlock::setBlockData(const gr::property_map& data) {
    newGraphDataBeingSet = true;
    gr::on_scope_exit _  = [&] { newGraphDataBeingSet = false; };

    setBasicBlockData(data);

    if (isGraph()) {
        setGraphChildren(data);
    } else if (isScheduler()) {
        // new scheduler data: only the basic data, then the inspection message asks the scheduler for the rest
        ownerGraph->send(gr::message::Command::Get, blockUniqueName, gr::scheduler::property::kSchedulerInspect);
    }

    // graphs and schedulers derive their ports from their children: only once the children are known
    if (updatePorts(data) && parentBlock && !parentBlock->newGraphDataBeingSet) {
        // an update not through the parent: its edges may point into the port collections just rebuilt
        parentBlock->graphResolveEdgePortPointersAndRemoveIfInvalid();
    }
}

void UiGraphBlock::setBlockName(std::string newBlockName) {
    blockName = std::move(newBlockName);
    if (ownerGraph) {
        ownerGraph->nameRegistry.markBlockNameUsed(blockName);
    }
}

void UiGraphBlock::setBasicBlockData(const gr::property_map& blockData) {
    if (blockUniqueName.empty()) {
        updateFieldFrom(blockUniqueName, blockData, blockUniqueName, gr::serialization_fields::kBlockUniqueName);
    }

    std::string newBlockName;
    updateFieldFrom(newBlockName, blockData, blockName, "name"s);
    if (newBlockName.empty()) {
        updateFieldFrom(newBlockName, blockData, {}, "parameters"s, "name"s);
    }
    setBlockName(std::move(newBlockName));

    std::optional<gr::property_map> parameters;
    const auto                      tryGetParameters = [&parameters](const gr::property_map& map) {
        auto parametersIterator = map.find(gr::serialization_fields::kBlockParameters);
        if (parametersIterator != std::end(map)) {
            parameters = parametersIterator->second.get_if<gr::property_map>();
        }
    };

    // parameters may sit under the "scheduler" key instead of the block description root
    const auto scheduler = gr::getProperty<gr::property_map>(blockData, "scheduler");
    if (scheduler) {
        tryGetParameters(*scheduler);
    }
    if (!parameters) {
        tryGetParameters(blockData);
    }
    if (parameters) {
        blockSettings = *parameters;
        keepUnconfirmedUiConstraints();
    }

    updateFieldFrom(blockTypeName, blockData, blockTypeName, "type_name"s);
    if (blockTypeName.empty() && scheduler) {
        updateFieldFrom(blockTypeName, *scheduler, {}, gr::serialization_fields::kBlockId);
    }
    if (blockTypeName.empty()) {
        updateFieldFrom(blockTypeName, blockData, {}, gr::serialization_fields::kBlockId);
    }

    const auto readExportedPorts = [&blockData](auto& destination, std::string_view key) {
        const auto exported = gr::getProperty<gr::property_map>(blockData, key);
        if (!exported) {
            return;
        }
        destination.clear();
        for (const auto& [subBlockName, portMappingsValue] : *exported) {
            const auto portMappings = portMappingsValue.template get_if<gr::property_map>();
            if (!portMappings) {
                continue;
            }
            for (const auto& [portName, portMappingValue] : *portMappings) {
                const auto portMapping = portMappingValue.template get_if<gr::property_map>();
                if (!portMapping) {
                    continue;
                }
                if (auto portIt = portMapping->find("exportedName"); portIt != portMapping->end()) {
                    destination[std::string(subBlockName)].insert(PortNameMapper{std::string(portName), portIt->second.value_or(std::string())});
                }
            }
        }
    };
    readExportedPorts(exportedInputPorts, "exportedInputPorts");
    readExportedPorts(exportedOutputPorts, "exportedOutputPorts");

    blockSettings.erase(std::pmr::string(gr::serialization_fields::kBlockUniqueName));
    updateBlockSettingsMetaInformation();

    const gr::BlockRegistry::Snapshot registered = gr::globalBlockRegistry().snapshot();
    if (const gr::module::InstanceEntry* type = registeredType(registered, blockTypeName)) {
        const auto inertSvgOf = [this](std::string_view svg) {
            if (!gr::isInertSvg(svg)) {
                gr::log::warning("an icon of block type {} is not an inert SVG of at most {} bytes: not shown", blockTypeName, gr::kMaxIconSvgBytes);
                return std::string{};
            }
            return std::string(svg);
        };
        typeDescription  = std::string(type->facts->description);
        drawableCategory = type->facts->drawableCategory;
        iconGlyphSvg     = inertSvgOf(type->glyph);
        iconOutlineSvg   = inertSvgOf(type->outline);
        iconShape        = type->shape;
    }

    if (!storedXY) {
        const auto x = gr::getProperty<float>(blockSettings, "ui_constraints", "x");
        const auto y = gr::getProperty<float>(blockSettings, "ui_constraints", "y");
        if (x && y && std::isfinite(*x) && std::isfinite(*y)) {
            storedXY = StoredXY{*x, *y};
        }
    }
}

bool UiGraphBlock::updatePorts(const gr::property_map& blockData) {
    auto readPorts = [&blockData, this](auto& portsCollection, std::string_view portsField, gr::PortDirection direction) {
        portsCollection.clear();

        const auto appendDeclaredPorts = [&] {
            const auto  declaredPorts = gr::getProperty<gr::property_map>(blockData, portsField).value_or(gr::property_map{});
            std::size_t topLevel      = 0UZ;
            for (const auto& [portName, portValue] : declaredPorts) {
                const auto portData = portValue.get_if<gr::property_map>();
                if (!portData) {
                    continue;
                }
                const auto append = [&](std::string name, std::optional<std::size_t> subIndex) {
                    auto& port         = portsCollection.emplace_back(/*owner*/ this);
                    port.portName      = std::move(name);
                    port.portType      = gr::getProperty<std::string>(*portData, "type"s).value_or(std::string{});
                    port.portDirection = direction;
                    port.topLevel      = topLevel;
                    port.subIndex      = subIndex;
                };
                if (const auto collectionSize = gr::getProperty<gr::Size_t>(*portData, "size"s)) {
                    if (*collectionSize > kMaxPortCollectionSize) {
                        gr::log::warning("port collection {} of block {} has {} members: only the first {} are shown", std::string_view(portName), blockUniqueName, *collectionSize, kMaxPortCollectionSize);
                    }
                    for (std::size_t member = 0UZ; member < std::min<std::size_t>(*collectionSize, kMaxPortCollectionSize); ++member) {
                        append(std::format("{}#{}", std::string_view(portName), member), member);
                    }
                } else {
                    append(std::string(portName), std::nullopt);
                }
                ++topLevel;
            }
        };

        const auto appendExportedPorts = [&](UiGraphBlock& graphBlock) {
            auto& exportedPorts = direction == gr::PortDirection::INPUT ? exportedInputPorts : exportedOutputPorts;
            for (const auto& [childBlockName, portDefinitions] : exportedPorts) {
                auto* child = graphBlock.findBlockByUniqueName(childBlockName);
                if (child == nullptr) {
                    continue;
                }
                for (const auto& portDefinition : portDefinitions) {
                    auto portFound = child->findPortIteratorByName(direction == gr::PortDirection::INPUT ? child->inputPorts() : child->outputPorts(), portDefinition.internalName);
                    if (!portFound.second) {
                        continue;
                    }

                    auto& port         = portsCollection.emplace_back(/*owner*/ this);
                    port.portName      = portDefinition.exportedName;
                    port.portType      = portFound.first->portType;
                    port.portDirection = direction;
                    port.topLevel      = portsCollection.size() - 1UZ;
                }
            }
        };

        // a scheduler inspection does not report the scheduler's own exported ports:
        // the child blocks' descriptions arrive later, and the exported ports follow from them
        const bool hasPorts = blockData.contains(portsField);

        if (hasPorts || !(isGraph() || isScheduler())) {
            appendDeclaredPorts();
        } else if (isScheduler()) {
            assert(childBlocks.size() <= 1);
            if (!childBlocks.empty()) {
                appendExportedPorts(*childBlocks.front());
            }
        } else {
            appendExportedPorts(*this);
        }
    };

    readPorts(_inputPorts, gr::serialization_fields::kBlockInputPorts, gr::PortDirection::INPUT);
    readPorts(_outputPorts, gr::serialization_fields::kBlockOutputPorts, gr::PortDirection::OUTPUT);

    return isGraph() || isScheduler();
}

std::optional<UiGraphEdge> UiGraphBlock::parseEdgeData(const gr::property_map& edgeData) {
    UiGraphEdge edge;
    // this may be unique name (edge message, gr::serializeEdge) or regular name (from saveGraphToMap)
    updateFieldFrom(edge.edgeSourceBlockUniqueName, edgeData, {}, gr::serialization_fields::kEdgeSourceBlock);
    updateFieldFrom(edge.edgeDestinationBlockUniqueName, edgeData, {}, gr::serialization_fields::kEdgeDestinationBlock);

    auto portDefinitionFor = [&edgeData](std::string key) -> gr::PortDefinition {
        const auto portField = edgeData.find_value(key).value_or(gr::pmt::Value{});

        if (portField.is_string()) {
            return gr::PortDefinition(portField.value_or(std::string()));
        }
        if (const auto indices = portField.value_or(gr::Tensor<gr::pmt::Value>{}); indices.size() == 2) {
            // a collection [topLevel, subIndex], as saveGraphToMap serialises it
            return gr::PortDefinition(static_cast<std::size_t>(indices[0].value_or(std::int64_t{})), static_cast<std::size_t>(indices[1].value_or(std::int64_t{})));
        }
        if (const auto index = portField.get_if<std::int64_t>()) {
            return gr::PortDefinition(static_cast<std::size_t>(*index));
        }

        // gr::serializeEdge writes port collections in this format
        return gr::PortDefinition(gr::getProperty<gr::Size_t>(edgeData, key + ".top_level").value_or(0U), gr::getProperty<gr::Size_t>(edgeData, key + ".sub_index").value_or(0U));
    };

    edge.edgeSourcePortDefinition      = portDefinitionFor(std::string(gr::serialization_fields::kEdgeSourcePort));
    edge.edgeDestinationPortDefinition = portDefinitionFor(std::string(gr::serialization_fields::kEdgeDestinationPort));

    edge.edgeSourcePort      = resolveChildPort(edge.edgeSourceBlockUniqueName, gr::PortDirection::OUTPUT, edge.edgeSourcePortDefinition);
    edge.edgeDestinationPort = resolveChildPort(edge.edgeDestinationBlockUniqueName, gr::PortDirection::INPUT, edge.edgeDestinationPortDefinition);

    if (!edge.edgeSourcePort || !edge.edgeDestinationPort) {
        gr::log::warning("edge definition invalid: source {} ({} {}) destination {} ({} {})",     //
            !!edge.edgeSourcePort, edge.edgeSourceBlockUniqueName, edge.edgeSourcePortDefinition, //
            !!edge.edgeDestinationPort, edge.edgeDestinationBlockUniqueName, edge.edgeDestinationPortDefinition);
        return {};
    }

    // a graph saved with saveGraphToMap uses regular names (it persists the graph), a runtime edge message unique names:
    // the UI always uses unique names, not what the message holds
    edge.edgeSourceBlockUniqueName      = edge.edgeSourcePort->ownerBlock->blockUniqueName;
    edge.edgeDestinationBlockUniqueName = edge.edgeDestinationPort->ownerBlock->blockUniqueName;

    updateFieldFrom(edge.edgeWeight, edgeData, {}, gr::serialization_fields::kEdgeWeight);
    updateFieldFrom(edge.edgeName, edgeData, {}, gr::serialization_fields::kEdgeName);
    updateFieldFrom(edge.edgeType, edgeData, {}, "type"s);
    updateFieldFrom(edge.edgeMinBufferSize, edgeData, {}, gr::serialization_fields::kEdgeMinBufferSize);
    updateFieldFrom(edge.edgeBufferSize, edgeData, {}, "buffer_size"s);
    updateFieldFrom(edge.edgeState, edgeData, {}, "edge_state"s);
    updateFieldFrom(edge.edgeNReaders, edgeData, {}, "n_readers"s);
    updateFieldFrom(edge.edgeNWriters, edgeData, {}, "n_writers"s);
    return edge;
}

UiGraphPort* UiGraphBlock::resolveChildPort(const std::string& childNameOrUniqueName, gr::PortDirection direction, const gr::PortDefinition& portDefinition) {
    auto [it, found] = findBlockIteratorBy({SearchProperty::UniqueName, SearchProperty::Name}, childNameOrUniqueName);
    if (!found) {
        return nullptr;
    }

    auto& ports = direction == gr::PortDirection::INPUT ? (*it)->_inputPorts : (*it)->_outputPorts;

    return std::visit(gr::meta::overloaded{//
                          [&ports](const gr::PortDefinition::IndexBased& indexBasedDefinition) -> UiGraphPort* {
                              auto portIt = std::ranges::find_if(ports, [&](const UiGraphPort& port) { //
                                  return port.topLevel == indexBasedDefinition.topLevel && (!port.subIndex || port.subIndex == indexBasedDefinition.subIndex);
                              });
                              return portIt == ports.end() ? nullptr : std::addressof(*portIt);
                          },
                          [&ports](const gr::PortDefinition::StringBased& stringBasedDefinition) -> UiGraphPort* { //
                              auto portIt = std::ranges::find_if(ports, [&](const auto& port) {                    //
                                  return port.portName == stringBasedDefinition.name;
                              });
                              if (portIt == ports.end()) {
                                  return nullptr;
                              }
                              return std::addressof(*portIt);
                          }},
        portDefinition.definition);
}

void UiGraphBlock::graphResolveEdgePortPointersAndRemoveIfInvalid() {
    std::erase_if(childEdges, [this](UiGraphEdge& edge) {
        edge.edgeSourcePort      = resolveChildPort(edge.edgeSourceBlockUniqueName, gr::PortDirection::OUTPUT, edge.edgeSourcePortDefinition);
        edge.edgeDestinationPort = resolveChildPort(edge.edgeDestinationBlockUniqueName, gr::PortDirection::INPUT, edge.edgeDestinationPortDefinition);
        return edge.edgeSourcePort == nullptr || edge.edgeDestinationPort == nullptr;
    });
}

void UiGraphBlock::removeEdgesForBlock(UiGraphBlock& block) {
    std::erase_if(childEdges, [blockPtr = std::addressof(block)](const auto& edge) {
        return edge.edgeSourcePort->ownerBlock == blockPtr || //
               edge.edgeDestinationPort->ownerBlock == blockPtr;
    });

    UiGraphBlock* exportOwner      = (parentBlock && parentBlock->isScheduler()) ? parentBlock : this;
    const bool    hadInputExports  = exportOwner->exportedInputPorts.erase(block.blockUniqueName) > 0;
    const bool    hadOutputExports = exportOwner->exportedOutputPorts.erase(block.blockUniqueName) > 0;
    if (hadInputExports || hadOutputExports) {
        exportOwner->requestBlockUpdate();
    }
}

void UiGraphBlock::getAllContexts() { ownerGraph->send(gr::message::Command::Get, blockUniqueName, gr::block::property::kSettingsContexts, {}, "all"); }

void UiGraphBlock::setActiveContext(const ContextTime& contextTime) { ownerGraph->send(gr::message::Command::Set, blockUniqueName, gr::block::property::kActiveContext, {{"gr:context", contextTime.context}, {"gr:ctx_time", contextTime.time}}, "activate"); }

void UiGraphBlock::getActiveContext() { ownerGraph->send(gr::message::Command::Get, blockUniqueName, gr::block::property::kActiveContext, {}, "active"); }

void UiGraphBlock::refreshContexts() {
    storedSettings.clear();
    getAllContexts();
    getActiveContext();
}

void UiGraphBlock::addContext(const std::string& context) {
    ++ownerGraph->settingsEditCount;
    ownerGraph->send(gr::message::Command::Set, blockUniqueName, gr::block::property::kSettingsCtx, {{"gr:context", context}}, "add");
    getStoredSettings(context);
}

void UiGraphBlock::removeContext(const ContextTime& contextTime) {
    ++ownerGraph->settingsEditCount;
    storedSettings.erase(contextTime.context);
    ownerGraph->send(gr::message::Command::Disconnect, blockUniqueName, gr::block::property::kSettingsCtx, {{"gr:context", contextTime.context}, {"gr:ctx_time", contextTime.time}}, "rm");
}

void UiGraphBlock::getStoredSettings(const std::string& context) {
    storedSettings[context].askedSinceSeconds = uiSeconds();
    ownerGraph->send(gr::message::Command::Get, blockUniqueName, gr::block::property::kSettingsCtx, {{"gr:context", context}}, std::format("{}{}", kStoredSettingsRequest, context));
}

void UiGraphBlock::setStoredSetting(const std::string& context, std::string_view key, gr::pmt::Value&& value) {
    ++ownerGraph->settingsEditCount;
    const auto storesNot = [this, key](const std::string& name) {
        const auto stored = storedSettings.find(name);
        return stored != storedSettings.end() && stored->second.settings && !stored->second.settings->contains(key);
    };
    const auto defaults        = storedSettings.find("");
    const bool defaultsLackKey = defaults == storedSettings.end() || !defaults->second.settings || !defaults->second.settings->contains(key);
    const bool liveIsDefault   = activeContext.context.empty() || (activeContext.context == context && storesNot(context) && storesNot(""));
    const auto liveValue       = blockSettings.find(key);
    if (!context.empty() && liveIsDefault && defaultsLackKey && liveValue != blockSettings.end() && isStoredPerContext(*this, key)) { // GR4 keeps another context's value on returning to a default that never stored it
        ownerGraph->send(gr::message::Command::Set, blockUniqueName, gr::block::property::kSettingsCtx, {{"gr:context", ""}, {gr::message::key::kParameters, gr::property_map{{std::pmr::string(key), liveValue->second}}}}, std::string(kStoredSettingEdit));
        if (defaults != storedSettings.end() && defaults->second.settings) {
            defaults->second.settings->insert_or_assign(std::pmr::string(key), liveValue->second); // a slider's next step finds it stored
        }
    }
    ownerGraph->send(gr::message::Command::Set, blockUniqueName, gr::block::property::kSettingsCtx, {{"gr:context", context}, {gr::message::key::kParameters, gr::property_map{{std::pmr::string(key), std::move(value)}}}}, std::format("{}{}", kStoredSettingEdit, context));
}

void UiGraphBlock::requestBlockUpdate() {
    const auto& targetGraph = ownerSchedulerUniqueName();

    // a nested scheduler's update sends the introspection message to its parent
    if (blockUniqueName == ownerSchedulerUniqueName()) {
        if (parentBlock) { // a nested scheduler is a scheduler *and* a block
            ownerGraph->send(gr::message::Command::Get, parentBlock->blockUniqueName, gr::scheduler::property::kSchedulerInspect);
            ownerGraph->send(gr::message::Command::Get, parentBlock->blockUniqueName, gr::graph::property::kInspectBlock, {{gr::message::key::kUniqueName, blockUniqueName}});
        }
    } else {
        ownerGraph->send(gr::message::Command::Get, targetGraph, gr::graph::property::kInspectBlock, {{gr::message::key::kUniqueName, blockUniqueName}});
    }
}

namespace settings_probe { // not anonymous: Clang flags the unused reflection data of a type with internal linkage
struct BlockBaseSettingsProbe : gr::Block<BlockBaseSettingsProbe> {
    gr::PortIn<float> in;
    GR_MAKE_REFLECTABLE(BlockBaseSettingsProbe, in);
};
} // namespace settings_probe

namespace {
using settings_probe::BlockBaseSettingsProbe;

constexpr auto kBlockBaseSettingNames = []<std::size_t... I>(std::index_sequence<I...>) { //
    return std::array<std::string_view, sizeof...(I)>{std::string_view{gr::refl::data_member_name<gr::Block<BlockBaseSettingsProbe>, I>}...};
}(std::make_index_sequence<gr::refl::data_member_count<gr::Block<BlockBaseSettingsProbe>>>{});
} // namespace

bool UiGraphBlock::hasOwnSettings() const {
    return std::ranges::any_of(blockSettings, [](const auto& setting) { return !std::ranges::contains(kBlockBaseSettingNames, std::string_view{setting.first}); });
}

void UiGraphBlock::updateBlockSettingsMetaInformation() {
    using gr::settings::SettingFacts;
    const gr::BlockRegistry::Snapshot   registered = gr::globalBlockRegistry().snapshot();
    const gr::module::InstanceEntry*    type       = registeredType(registered, blockTypeName);
    const std::span<const SettingFacts> own        = type != nullptr ? type->facts->settings : std::span<const SettingFacts>{};
    const auto                          factsOf    = [own](std::string_view key) -> const SettingFacts* {
        for (const std::span<const SettingFacts> settings : {own, gr::module::inheritedSettingFacts()}) {
            if (const auto found = std::ranges::find(settings, key, &SettingFacts::name); found != settings.end()) {
                return std::to_address(found);
            }
        }
        return nullptr;
    };
    const auto asDouble = [](const SettingFacts::Limit& limit) { return std::visit(gr::meta::overloaded{[](std::monostate) { return std::optional<double>{}; }, [](auto bound) { return std::optional<double>(static_cast<double>(bound)); }}, limit); };

    blockSettingsMetaInformation.clear();
    for (const auto& [settingKey, _] : blockSettings) {
        const std::string        key(settingKey);
        SettingsMetaInformation& meta  = blockSettingsMetaInformation[key];
        const SettingFacts*      facts = factsOf(key);
        meta.description               = facts == nullptr || facts->description.empty() ? key : std::string(facts->description);
        if (facts == nullptr) {
            continue; // the size of a port list, or a type not registered here
        }
        meta.unit      = std::string(facts->unit);
        meta.isVisible = facts->visible;
        meta.minValue  = asDouble(facts->min);
        meta.maxValue  = asDouble(facts->max);
        meta.enumValues.assign(facts->enumValues.begin(), facts->enumValues.end());
    }
}

UiGraphModel::FindBlockResult UiGraphModel::recursiveFindBlockByUniqueName(std::string_view uniqueName) {
    FindBlockResult out{};
    recursiveForEachBlock([&out, uniqueName](const FindBlockResult& element) {
        assert(element.block);
        if (element.block->blockUniqueName == uniqueName) {
            out = element;
            return VisitorResult::Break;
        }
        return VisitorResult::Recurse;
    });
    return out;
}

UiGraphModel::FindBlockResult UiGraphModel::recursiveFindBlockByName(std::string_view name) {
    FindBlockResult out{};
    recursiveForEachBlock([&out, name](const FindBlockResult& element) {
        assert(element.block);
        if (element.block->blockName == name) {
            out = element;
            return VisitorResult::Break;
        }
        return VisitorResult::Recurse;
    });
    return out;
}

UiGraphModel::FindBlockResult UiGraphModel::findBlockByPath(const BlockPath& path) {
    FindBlockResult out{};
    recursiveForEachBlock([&out, &path](const FindBlockResult& element) {
        if (blockPathOf(*element.block) == path) {
            out = element;
            return VisitorResult::Break;
        }
        return VisitorResult::Recurse;
    });
    return out;
}

gr::od::BlockPath gr::od::blockPathOf(const UiGraphBlock& block) {
    BlockPath path;
    for (const UiGraphBlock* at = &block; at->parentBlock != nullptr; at = at->parentBlock) {
        if (!at->parentBlock->isScheduler()) { // a scheduler's own graph has no name in the file
            path.push_back(at->blockName);
        }
    }
    std::ranges::reverse(path);
    return path;
}

UiGraphBlock* UiGraphModel::rootGraphBlock() {
    UiGraphBlock* root = &rootBlock;
    if (root->isScheduler() && !root->childBlocks.empty()) {
        root = root->childBlocks.front().get();
    }
    return root;
}

std::vector<UiGraphModel::ParsedUiControlTargetMap> UiGraphModel::parseAllUiControlTargetMaps() {
    std::vector<ParsedUiControlTargetMap> result;
    for (const auto& uiControlBlock : rootGraphBlock()->childBlocks) {
        if (!uiControlBlock->isUiControl()) {
            continue;
        }
        auto targets = uiControlBlock->uiControlTargetMap();
        if (!targets) {
            continue;
        }
        result.push_back({.control = uiControlBlock.get(), .targets = std::move(*targets)});
    }
    return result;
}

UiGraphModel::ControlledPropertyMap UiGraphModel::uiControlledProperties(const UiGraphBlock& targetBlock, std::span<const ParsedUiControlTargetMap> parsedUiControlTargetMaps) {
    ControlledPropertyMap result;
    for (const auto& [control, targets] : parsedUiControlTargetMaps) {
        // iterate the settings so as to retain ordering of properties
        for (const auto& [propertyKey, _] : targetBlock.blockSettings) {
            if (targets.relationshipToTarget(targetBlock.blockName, propertyKey) != TargetRelationship::NotTargeting) {
                result[std::string(propertyKey)].push_back(control);
            }
        }
    }
    return result;
}

static BlockPropertyHints aggregatePropertyHints(std::span<const UiGraphModel::BlockPointerPropertyNamePair> controlled) {
    if (controlled.empty()) {
        return {};
    }
    const BlockPropertyHints          firstHints = controlled.front().block->propertyHints(controlled.front().property);
    std::optional<BlockPropertyHints> aggregate  = firstHints;
    for (const auto& [block, property] : controlled | std::views::drop(1)) {
        aggregate = aggregate->intersection(block->propertyHints(property));
        if (!aggregate) {
            return {.choices = firstHints.choices};
        }
    }
    return *aggregate;
}

std::vector<std::string> UiGraphModel::globConnectableProperties(const UiGraphBlock& control) {
    const std::string                  compatibleTypeMap = control.uiControlCompatibleTypeMap();
    std::set<std::string, std::less<>> properties;
    recursiveForEachBlock([&](const FindBlockResult& element) {
        if (element.block == &rootBlock || element.block == &control) {
            return;
        }
        for (auto&& property : element.block->connectableProperties(compatibleTypeMap)) {
            properties.insert(std::move(property));
        }
    });
    return properties | std::ranges::to<std::vector>();
}

std::vector<UiGraphModel::BlockPointerPropertyNamePair> UiGraphModel::resolveControlledProperties(const UiGraphBlock& control, const TargetMap& targetMap) {
    std::vector<BlockPointerPropertyNamePair> result;
    for (const TargetEntry& entry : targetMap.entries()) {
        recursiveForEachBlock([&control, &entry, &result](const FindBlockResult& element) {
            const bool identified = element.block != &control && !element.block->isHidden() && entry.relationshipToTarget(element.block->blockName, entry.propertyName) != TargetRelationship::NotTargeting && !element.block->propertyTypeName(entry.propertyName).empty();
            if (identified) {
                result.push_back({.block = element.block, .property = entry.propertyName});
            }
            return VisitorResult::Recurse;
        });
    }
    return result;
}

void UiGraphModel::aggregateAndApplyControlledProperties(DrawableBlockConfig& config, const UiGraphBlock& control) {
    const auto controlled          = resolveControlledProperties(control).value_or(std::vector<BlockPointerPropertyNamePair>{});
    config.firstControlledProperty = firstControlledPropertyConfig(controlled);
    const gr::pmt::Value keys      = control.blockSettings.find_value(std::string_view("target_settings_keys")).value_or(gr::pmt::Value{});
    const auto           keyList   = keys.get_if<gr::TensorView<gr::pmt::Value>>();
    if (keyList && !controlled.empty()) {
        for (const gr::pmt::Value& key : *keyList) {
            const std::string name = key.value_or(std::string{});
            if (const auto value = controlled.front().block->blockSettings.find_value(std::string_view(name)); value.has_value()) {
                config.firstControlledProperty.targetSettings.insert_or_assign(name, *value);
            }
        }
    }
    config.aggregateControlledPropertyHints = aggregatePropertyHints(controlled);
}

DrawableBlockConfig::ControlledProperty UiGraphModel::firstControlledPropertyConfig(std::span<const BlockPointerPropertyNamePair> controlled) {
    if (controlled.empty()) {
        return {};
    }
    const auto& [target, property] = controlled.front();
    return {
        .value              = target->blockSettings.find_value(std::string_view(property)).value_or(gr::pmt::Value{}),
        .hints              = target->propertyHints(property),
        .targetBlockName    = target->blockName,
        .targetPropertyName = property,
    };
}

bool UiGraphModel::isCompatibleWithControlledProperties(const UiGraphBlock& control, std::span<const BlockPointerPropertyNamePair> controlled, const BlockPointerPropertyNamePair& property) {
    assert(property.block);
    if (!property.block || property.block == &control || !property.block->isConnectableProperty(property.property, control.uiControlCompatibleTypeMap())) {
        return false;
    }
    if (controlled.empty()) {
        return true;
    }
    const auto& [firstBlock, firstProperty] = controlled.front();
    return property.block->propertyTypeName(property.property) == firstBlock->propertyTypeName(firstProperty) && aggregatePropertyHints(controlled).intersection(property.block->propertyHints(property.property)).has_value();
}

bool UiGraphModel::doesBlockHaveACompatibleProperty(const UiGraphBlock& control, std::span<const BlockPointerPropertyNamePair> controlled, const UiGraphBlock& candidate) {
    return std::ranges::any_of(candidate.connectableProperties(control.uiControlCompatibleTypeMap()), [&](const std::string& property) { return isCompatibleWithControlledProperties(control, controlled, {&candidate, property}); });
}

void UiGraphModel::removeUiControlConnection(const std::string& controlUniqueName, std::string_view blockSelector, const std::string& property) {
    UiGraphBlock* control = this->recursiveFindBlockByUniqueName(controlUniqueName).block;
    if (!control) {
        return;
    }
    auto targets = control->uiControlTargetMap();
    if (!targets) {
        return;
    }
    targets->removeTarget(TargetEntry{.blockTarget = std::string(blockSelector), .propertyName = property});
    control->setSetting("target_map", targets->toString());
}

std::vector<UiGraphBlock*> UiGraphModel::recursiveGatherPlotSinks() {
    std::vector<UiGraphBlock*> output;
    recursiveForEachBlock([&output](const FindBlockResult& element) {
        if (element.block->isPlotSink() && !element.block->isHidden()) {
            output.push_back(element.block);
        }
        return VisitorResult::Recurse;
    });
    return output;
}

namespace {
void updateKnownTypeMap(auto& map, const auto& data) {
    map.clear();
    const auto& knownList = gr::getProperty<gr::Tensor<gr::pmt::Value>>(data, std::string(std::string_view(gr::message::key::kTypes))).value_or(gr::Tensor<gr::pmt::Value>{});
    for (const auto& typeValue : knownList) {
        if (!typeValue.is_string()) {
            continue;
        }
        const auto type = typeValue.value_or(std::string());
        if (registeredId(type) != type) {
            continue; // listed under its registered id
        }
        auto splitterPosition = std::ranges::find(type, '<');

        if (splitterPosition != type.cend()) {
            map[std::string(type.cbegin(), splitterPosition)].emplace(splitterPosition, type.cend());

        } else {
            map[std::string(type)].emplace();
        }
    }
}
} // namespace

UiGraphModel::AvailableParametrizationsResult UiGraphModel::availableParametrizationsFor(const std::string& fullBlockType) const {

    auto blockTypeSplitter = std::ranges::find(fullBlockType, '<');

    if (blockTypeSplitter != fullBlockType.cend()) {
        const auto currentBlockBaseType            = std::string(fullBlockType.cbegin(), blockTypeSplitter);
        const auto currentBlockParametrizationType = std::string(blockTypeSplitter, fullBlockType.cend());

        if (auto typeIt = knownBlockTypes.find(currentBlockBaseType); typeIt != knownBlockTypes.cend()) {
            return UiGraphModel::AvailableParametrizationsResult{currentBlockBaseType, currentBlockParametrizationType, std::addressof(typeIt->second)};
        }
    }

    return UiGraphModel::AvailableParametrizationsResult{std::string(), std::string(), nullptr};
}

void gr::od::removeHiddenBlocksAndConnections(gr::property_map& serializedGraph, const std::set<std::uint64_t>& issuedGraphPreviewIds) {
    const auto blocksView = serializedGraph.get_if<gr::TensorView<gr::pmt::Value>>("blocks");
    if (!blocksView) {
        return;
    }
    std::set<std::string, std::less<>> hiddenBlockNames;
    gr::Tensor<gr::pmt::Value>         visibleBlocks;
    for (const gr::pmt::Value& blockValue : blocksView->owned()) {
        auto block = blockValue.value_or(gr::property_map{});
        if (isHiddenByIssuedGraphPreview(gr::getProperty<gr::property_map>(block, gr::serialization_fields::kBlockParameters).value_or(gr::property_map{}), issuedGraphPreviewIds)) {
            hiddenBlockNames.emplace(block.value_or<std::string>(gr::serialization_fields::kBlockName, {}));
            continue;
        }
        if (const auto nestedGraphView = block.get_if<gr::ValueMapView>("graph")) {
            auto nestedGraph = nestedGraphView->owned();
            removeHiddenBlocksAndConnections(nestedGraph, issuedGraphPreviewIds);
            block["graph"] = std::move(nestedGraph);
        }
        visibleBlocks.emplace_back(std::move(block));
    }
    serializedGraph["blocks"] = std::move(visibleBlocks);

    const auto connectionsView = serializedGraph.get_if<gr::TensorView<gr::pmt::Value>>("connections");
    if (!connectionsView) {
        return;
    }
    const auto connectsHiddenBlock = [&hiddenBlockNames](const gr::pmt::Value& connection) {
        // the format for connections is [sourceBlockName, sourcePort, destinationBlockName, destinationPort, (minBufferSize)]
        const auto endpoints = connection.get_if<gr::TensorView<gr::pmt::Value>>();
        if (!endpoints || endpoints->size() < 4UZ) {
            return false;
        }
        return hiddenBlockNames.contains((*endpoints)[0UZ].value_or(std::string_view{})) || hiddenBlockNames.contains((*endpoints)[2UZ].value_or(std::string_view{}));
    };
    gr::Tensor<gr::pmt::Value> visibleConnections;
    for (const gr::pmt::Value& connection : connectionsView->owned()) {
        if (!connectsHiddenBlock(connection)) {
            visibleConnections.emplace_back(connection);
        }
    }
    serializedGraph["connections"] = std::move(visibleConnections);
}

std::string UiGraphBlock::uiControlCompatibleTypeMap() const { return blockSettings.value_or<std::string>("compatible_type_map", std::string{}); }

std::string UiGraphBlock::propertyTypeName(std::string_view property) const {
    const gr::pmt::Value value = blockSettings.find_value(property, std::pmr::get_default_resource()).value_or(gr::pmt::Value{});
    if (!value.has_value() || value.is_tensor() || value.is_map()) {
        return {};
    }
    const auto meta = blockSettingsMetaInformation.find(std::string(property));
    if (meta != blockSettingsMetaInformation.end() && !meta->second.enumValues.empty()) {
        return "enum";
    }
    return gr::pmt::detail::type_name(value);
}

bool UiGraphBlock::isConnectableProperty(std::string_view property, std::string_view compatibleTypeMap) const {
    if (isChart() || isHidden() || property == "description" || property.contains("::")) {
        return false;
    }
    const std::string typeName = propertyTypeName(property);
    const auto        meta     = blockSettingsMetaInformation.find(std::string(property));
    const std::string unit     = meta != blockSettingsMetaInformation.end() ? meta->second.unit : std::string{};
    return !typeName.empty() && isCompatibleType(compatibleTypeMap, typeName, unit);
}

std::vector<std::string> UiGraphBlock::connectableProperties(std::string_view compatibleTypeMap) const {
    std::vector<std::string> properties;
    for (const auto& [propertyKey, _] : blockSettings) {
        if (isConnectableProperty(propertyKey, compatibleTypeMap)) {
            properties.emplace_back(propertyKey);
        }
    }
    return properties;
}

BlockPropertyHints UiGraphBlock::propertyHints(std::string_view property) const {
    const auto meta = blockSettingsMetaInformation.find(std::string(property));
    if (meta == blockSettingsMetaInformation.end()) {
        return {};
    }
    return {.min = meta->second.minValue, .max = meta->second.maxValue, .choices = meta->second.enumValues};
}

bool UiGraphBlock::isUiControl() const { return drawableCategory == gr::UICategory::Toolbar; }

bool UiGraphBlock::isViewOnlyUiControl() const { return blockTypeName.ends_with("::ImPropertyReadout"); }

namespace {
gr::property_map edgeDataFromEmplaceReply(const gr::property_map& reply) {
    using namespace gr::message;
    gr::property_map edge;
    const auto       copy = [&reply, &edge](std::string_view from, std::string_view to) {
        if (const auto it = reply.find(from); it != reply.end()) {
            edge.insert_or_assign(to, it->second);
        }
    };
    copy(key::kSourceBlock, gr::serialization_fields::kEdgeSourceBlock);
    copy(key::kSourcePort, gr::serialization_fields::kEdgeSourcePort);
    copy(key::kDestinationBlock, gr::serialization_fields::kEdgeDestinationBlock);
    copy(key::kDestinationPort, gr::serialization_fields::kEdgeDestinationPort);
    copy(key::kMinBufferSize, gr::serialization_fields::kEdgeMinBufferSize);
    copy(key::kWeight, gr::serialization_fields::kEdgeWeight);
    copy(key::kEdgeName, gr::serialization_fields::kEdgeName);
    return edge;
}
} // namespace

bool UiGraphModel::isRepeatedError(const gr::Message& message, std::string_view text, std::chrono::steady_clock::time_point now) {
    const auto window = LookAndFeel::instance().notificationRepeatWindow;
    std::erase_if(_lastErrorTimes, [&](const auto& entry) { return now - entry.second > window; });
    return !_lastErrorTimes.insert_or_assign(std::format("{}:{}:{}", gr::message::serviceName(message), gr::message::endpoint(message), text), now).second;
}

bool UiGraphModel::apply(const gr::Message& message) {
    namespace graph     = gr::graph::property;
    namespace scheduler = gr::scheduler::property;
    namespace block     = gr::block::property;

    for (const auto& [_, subscription] : _testResponseSubscriptions) {
        subscription(message);
    }

    const std::string      serviceName(gr::message::serviceName(message));
    const std::string_view clientRequestID = gr::message::clientRequestID(message);
    const auto             payload         = gr::message::data(message);
    const auto             confirmStep     = [this] {
        RequestSequence::Step step = std::move(requestSequence->steps.front());
        requestSequence->steps.pop_front();
        if (requestSequence->phase != RequestSequence::Phase::rollingBack) {
            requestSequence->phase = RequestSequence::Phase::awaitingReply;
            requestSequence->confirmedInverses.push_back(std::move(step.inverse));
        }
        sendNextRequestOfSequence();
    };
    if (requestSequence && requestSequence->phase == RequestSequence::Phase::awaitingApplied && payload && gr::message::endpoint(message) == block::kSetting && serviceName == gr::message::serviceName(requestSequence->steps.front().request)) {
        const gr::property_map requested(gr::message::data(requestSequence->steps.front().request).value_or(gr::ValueMapView{}));
        const gr::property_map applied(*payload);
        if (std::ranges::all_of(requested, [&applied](const auto& entry) {
                const auto found = applied.find(entry.first);
                return found != applied.end() && found->second == entry.second;
            })) {
            confirmStep();
        }
    }
    if (exportsToRestore && payload) {
        const std::string_view replied   = gr::message::endpoint(message);
        const std::string      groupName = gr::property_map(*payload).value_or<std::string>(std::string_view(gr::message::key::kUniqueName), {});
        if (replied == scheduler::kBlocksGrouped && requestSequence && clientRequestID == requestSequence->awaitedRequestID) {
            exportsToRestore->groupUniqueName = groupName;
        } else if ((replied == scheduler::kBlocksUngrouped || replied == scheduler::kBlockRemoved) && groupName == exportsToRestore->groupUniqueName) {
            exportsToRestore->groupUniqueName.clear();
        }
    }
    if (requestSequence && !clientRequestID.empty() && clientRequestID == requestSequence->awaitedRequestID) {
        const bool rollingBack = requestSequence->phase == RequestSequence::Phase::rollingBack;
        if (payload && requestSequence->steps.front().confirmedWhenApplied && rootSchedulerRunning && !rollingBack) {
            requestSequence->phase               = RequestSequence::Phase::awaitingApplied;
            requestSequence->awaitedSinceSeconds = std::nullopt;
        } else if (payload) {
            confirmStep();
        } else if (!rollingBack) {
            rollBackRequestSequence(payload.error().message);
            return false;
        } else {
            components::Notification::error(std::format("Could not undo a refused change: {}\n", payload.error().message));
            requestSequence.reset();
            requestFullUpdate();
            return false;
        }
    }
    if (!payload) {
        const auto&           text           = payload.error().message;
        const auto            findNamed      = [this](std::string_view uniqueName) { return uniqueName.empty() ? FindBlockResult{} : recursiveFindBlockByUniqueName(uniqueName); };
        const FindBlockResult namedByRequest = findNamed(clientRequestID);
        if (const FindBlockResult concerned = namedByRequest ? namedByRequest : findNamed(serviceName)) {
            concerned.block->errorText         = text;
            concerned.block->errorSinceSeconds = uiSeconds();
        }
        if (gr::message::cmd(message) == gr::message::Command::Notify && isRepeatedError(message, text, std::chrono::steady_clock::now())) {
            gr::log::error("Received an error: {}", text);
        } else {
            components::Notification::error(std::format("Received an error: {}\n", text));
        }
        return false;
    }
    const gr::property_map data(*payload);
    const std::string_view endpoint = gr::message::endpoint(message);

    {
        static const auto debugReceivedMessages = [] -> std::optional<std::set<std::string, std::less<>>> {
            const char* env = ::getenv("OPENDIGITIZER_DEBUG_RECEIVED_MESSAGES");
            if (!env) {
                return std::nullopt;
            }

            std::set<std::string, std::less<>> endpoints;
            for (auto&& part : std::string_view{env} | std::views::split(',')) {
                std::string token(part.begin(), part.end());
                std::erase_if(token, [](char ch) { return ch == ' ' || ch == '\t'; });
                if (!token.empty()) {
                    endpoints.emplace(std::move(token));
                }
            }

            return endpoints;
        }();
        if (debugReceivedMessages && (debugReceivedMessages->empty() || debugReceivedMessages->contains(endpoint))) {
            std::println("UiGraphModel::apply called with message = {} {}", serviceName, endpoint);
            printMap(data, -1UZ, 1);
        }
    }

    auto uniqueName = [&data](const std::string_view& key = gr::serialization_fields::kBlockUniqueName) {
        auto it = data.find(key);
        if (it == data.end()) {
            return std::string();
        }

        return it->second.value_or(std::string());
    };

    if (endpoint == "LifecycleState") { // may come before the initial graph contents
        const auto state     = data.find(std::string_view(gr::message::key::kState));
        rootSchedulerRunning = state != data.end() && state->second.value_or(std::string()) == "RUNNING";
    }
    if (endpoint == "start()") {
        if (std::string warning = data.value_or<std::string>(std::string_view(gr::message::key::kWarning), ""); warning.contains("input port")) { // an unconnected output holds nothing up
            _unconnectedInputs.push_back(std::move(warning));
            markUnconnectedInputs();
        }
        return true;
    }

    // no message processing before the initial graph contents
    if (rootBlock.blockUniqueName.empty()) {
        if (endpoint == scheduler::kSchedulerInspected) {
            // SchedulerInspected is special: knowing nothing of the flowgraph yet, its root scheduler is the top-level one
            rootBlock.blockCategoryInfo = UiGraphBlock::SchedulerBlockInfo{};
            rootBlock.blockUniqueName   = serviceName;
            const auto& children        = gr::getProperty<gr::property_map>(data, "children").value_or(gr::property_map{});
            assert(children.size() == 1);

        } else {
            requestFullUpdate();
            return false;
        }
    }

    auto targetGraphIt         = data.find(std::string_view(gr::message::key::kTargetGraph));
    auto targetBlockUniqueName = targetGraphIt == data.end() ? serviceName : targetGraphIt->second.value_or(std::string());

    if (endpoint == graph::kRegistryBlockTypes) { // the registry's, whichever graph answers
        updateKnownTypeMap(knownBlockTypes, data);
        ++knownBlockTypesUpdateCount;
        return true;
    }
    if (endpoint == graph::kRegistrySchedulerTypes) {
        updateKnownTypeMap(knownSchedulerTypes, data);
        knownSchedulerTypes["gr::Graph"] = {"<>"};
        return true;
    }

    auto targetBlock = recursiveFindBlockByUniqueName(targetBlockUniqueName);

    if (!targetBlock) {
        components::Notification::error(std::format("Got a message for an unknown block {} {}", serviceName, endpoint));
        gr::log::debug("requestFullUpdate reason: Got a message for an unknown block {} {}", serviceName, endpoint);
        requestFullUpdate();
        return false;
    }

    const auto withBlock = [this](const std::string& blockUniqueName, std::string_view unknownReason, auto&& update) {
        if (auto found = recursiveFindBlockByUniqueName(blockUniqueName)) {
            update(*found.block);
            return;
        }
        gr::log::debug("requestFullUpdate reason: {} {}", unknownReason, blockUniqueName);
        requestFullUpdate();
    };

    if (endpoint == scheduler::kBlockEmplaced) {
        targetBlock.block->emplaceChild(data);

    } else if (endpoint == scheduler::kBlockRemoved) {
        targetBlock.block->removeChild(uniqueName(gr::message::key::kUniqueName));

    } else if (endpoint == scheduler::kBlockReplaced) {
        const auto  replacedName  = uniqueName(gr::message::key::kReplacedBlockUniqueName);
        const auto* replacedBlock = targetBlock.block->findBlockByUniqueName(replacedName);
        const auto  position      = replacedBlock ? replacedBlock->storedXY : std::nullopt;
        targetBlock.block->removeChild(replacedName);
        targetBlock.block->emplaceChild(data);
        if (position) {
            if (auto* replacement = targetBlock.block->findBlockByUniqueName(uniqueName())) {
                replacement->storedXY = position;
            }
        }
        requestFullUpdate(); // the reply lists none of the links GR4 carries over to the replacement

    } else if (endpoint == graph::kBlockInspected) {
        withBlock(uniqueName(), "requested an unknown block to be updated", [&data](UiGraphBlock& block) { block.setBlockData(data); });

    } else if (endpoint == block::kSetting || endpoint == block::kStagedSetting) {
        withBlock(serviceName, "requested an unknown block to be changed settings", [&data](UiGraphBlock& block) { block.applySettings(data); });

    } else if (endpoint == block::kComputeDomainFallback) { // once per run, at start or at a refused kernel
        withBlock(serviceName, "reported a compute-domain fallback of an unknown block", [&data](UiGraphBlock& block) { block.computeDomainFallbackReason = data.value_or<std::string>(std::string_view(gr::message::key::kWarning), std::string("ran on the host")); });

    } else if (endpoint == scheduler::kEdgeEmplaced) {
        targetBlock.block->emplaceEdge(edgeDataFromEmplaceReply(data));

    } else if (endpoint == scheduler::kEdgeRemoved) {
        requestFullUpdate();

    } else if (endpoint == scheduler::kSchedulerInspected) {
        // setBlockData, but force setting children data
        targetBlock.block->setBasicBlockData(data);
        targetBlock.block->setSchedulerGraph(data);
        if (knownBlockTypes.empty() && targetBlock.block == &rootBlock) {
            requestAvailableBlocksTypesUpdate(); // the RUNNING notice that asks for them may have come before the graph and been dropped
        }
        if (targetBlock.block->updatePorts(data) && targetBlock.parentGraph) {
            // the scheduler's ports were just rebuilt: the parent's edges may point into the replaced port collections
            targetBlock.parentGraph->graphResolveEdgePortPointersAndRemoveIfInvalid();
        }
        targetBlock.block->blockCategoryInfo = UiGraphBlock::SchedulerBlockInfo{.childrenLoaded = true};
        requestedFullUpdate                  = false;

    } else if (endpoint == graph::kGraphInspected) {
        targetBlock.block->setBlockData(data);

    } else if (endpoint == "LifecycleState") {
        if (rootSchedulerRunning) {
            gr::log::debug("lifecycle state changed to RUNNING, requesting an update");
            requestFullUpdate();
            requestAvailableBlocksTypesUpdate();
        }

    } else if (endpoint == block::kActiveContext) {
        withBlock(serviceName, "requested an unknown block's context change", [&data](UiGraphBlock& block) {
            const std::string previous     = block.activeContext.context;
            block.activeContextReadSeconds = uiSeconds();
            block.activeContext            = UiGraphBlock::ContextTime{
                           .context = data.find_value("gr:context").value_or(gr::pmt::Value{}).value_or(std::string()),
                           .time    = data.find_value("gr:ctx_time").value_or(gr::pmt::Value{}).value_or(std::uint64_t{0}),
            };
            block.liveContext = UiGraphBlock::ContextTime{
                .context = data.find_value("live_context").value_or(gr::pmt::Value{}).value_or(std::string()),
                .time    = data.find_value("live_ctx_time").value_or(gr::pmt::Value{}).value_or(std::uint64_t{0}),
            };
            if (!block.liveContext.context.empty() && !std::ranges::contains(block.liveContextsSeen, block.liveContext.context)) {
                block.liveContextsSeen.push_back(block.liveContext.context);
            }
            if (block.activeContext.context != previous) {
                block.ownerGraph->send(gr::message::Command::Get, block.blockUniqueName, gr::block::property::kSetting, {});
            }
        });

    } else if (endpoint == block::kSettingsContexts) {
        if (clientRequestID == "all") {
            withBlock(serviceName, "requested an unknown block's known contexts change", [&data](UiGraphBlock& block) {
                const gr::pmt::Value contextsPmt = data.find_value(gr::message::key::kContexts).value_or(gr::pmt::Value{});
                const gr::pmt::Value timesPmt    = data.find_value(gr::message::key::kTimes).value_or(gr::pmt::Value{});
                const auto           contexts    = contextsPmt.value_or(gr::Tensor<gr::pmt::Value>{});
                const auto           times       = timesPmt.value_or(gr::Tensor<std::uint64_t>{});
                block.contexts.clear();
                for (std::size_t i = 0UZ; i < std::min(contexts.size(), times.size()); ++i) {
                    block.contexts.push_back({.context = contexts[i].value_or(std::string()), .time = times[i]});
                }
            });
        }
    } else if (endpoint == block::kSettingsCtx) {
        if (clientRequestID == "add" || clientRequestID == "rm") {
            withBlock(serviceName, "requested an unknown block's add/remove context", [](UiGraphBlock& block) {
                block.getAllContexts();
                block.getActiveContext();
            });
        } else if (clientRequestID.starts_with(kStoredSettingsRequest)) {
            withBlock(serviceName, "sent the stored settings of an unknown block", [&data, context = clientRequestID.substr(kStoredSettingsRequest.size())](UiGraphBlock& block) {
                if (context.empty() || block.storedSettings.contains(context)) { // not of a context removed since
                    block.storedSettings[std::string(context)].settings = data.find_value(gr::message::key::kParameters).value_or(gr::pmt::Value{}).value_or(gr::property_map{});
                }
            });
        } else if (clientRequestID.starts_with(kStoredSettingEdit)) {
            withBlock(serviceName, "stored a setting of an unknown block", [&data, context = std::string(clientRequestID.substr(kStoredSettingEdit.size()))](UiGraphBlock& block) {
                block.storedSettings[context].refused = data.find_value(gr::message::key::kFailedToSet).value_or(gr::pmt::Value{}).value_or(gr::property_map{});
                block.getStoredSettings(context);
                block.getAllContexts();
            });
        }

    } else if (endpoint == scheduler::kGraphGRC) {
        if (auto valueIt = data.find(std::string_view(gr::message::key::kYaml)); valueIt != data.end()) {
            gr::log::debug("retrieved the graph .grc");
            auto graphData = gr::pmt::yaml::deserialize(valueIt->second.value_or(std::string{}));
            if (!graphData) {
                components::Notification::error(std::format("Could not parse flowgraph YAML: {}", graphData.error().message));
                return false;
            }
            saveUiConstraints(*graphData);
            removeHiddenBlocksAndConnections(*graphData, issuedGraphPreviewIds);
            localFlowgraphGrc = gr::pmt::yaml::serialize(*graphData);
        } else {
            assert(false);
        }
    } else if (endpoint == graph::kSubgraphExportedPort) {
        // exported ports read from the meta information, the source of truth, rather than tracked from these export events
        targetBlock.block->requestBlockUpdate();

    } else if (endpoint == scheduler::kBlocksGrouped || endpoint == scheduler::kBlocksUngrouped) {
        requestFullUpdate();

    } else {
        return false;
    }

    if (std::ranges::contains(std::array<std::string_view, 5UZ>{scheduler::kBlockEmplaced, scheduler::kBlockRemoved, scheduler::kBlockReplaced, scheduler::kSchedulerInspected, graph::kGraphInspected}, endpoint)) {
        onTopologyChanged();
    }
    if (std::ranges::contains(std::array<std::string_view, 3UZ>{scheduler::kBlockRemoved, scheduler::kBlockReplaced, scheduler::kSchedulerInspected}, endpoint)) {
        rebuildNameRegistry();
    }
    return true;
}

std::size_t UiGraphModel::subscribeToResponses(std::function<void(const gr::Message& incoming)> listener) {
    auto [iterator, wasEmplaced] = _testResponseSubscriptions.try_emplace(++_lastResponseSubscriptionId, std::move(listener));
    assert(wasEmplaced);
    return iterator->first;
}

void UiGraphModel::rebuildNameRegistry() {
    nameRegistry.usedNames.clear();
    recursiveForEachBlock([this](const FindBlockResult& element) { nameRegistry.markBlockNameUsed(element.block->blockName); });
}

void UiGraphModel::markUnconnectedInputs() {
    recursiveForEachBlock([this](const FindBlockResult& element) {
        UiGraphBlock& block = *element.block;
        std::erase_if(_unconnectedInputs, [&block, quotedName = std::format("'{}'", block.blockUniqueName)](const std::string& warning) {
            const bool namesBlock = warning.contains(quotedName);
            if (namesBlock && block.errorText.empty()) {
                block.errorText         = warning;
                block.errorSinceSeconds = uiSeconds();
                components::Notification::warning(std::format("'{}' has an input without a connection: the flow stops there.", block.blockName));
            } else if (namesBlock && !block.errorText.contains(warning)) {
                block.errorText += std::format("\n{}", warning);
            }
            return namesBlock;
        });
    });
}

void UiGraphModel::onTopologyChanged() {
    ++topologyGeneration;
    markUnconnectedInputs();
    sendMessage(subscriptionMessageForAllBlocksSettings());
}

void UiGraphModel::requestFullUpdate(std::source_location location) {
    if (rootBlock.newGraphDataBeingSet || requestedFullUpdate) {
        return;
    }

    gr::log::debug("requestFullUpdate: sending message, invoked by {}:{}", location.file_name(), location.line());

    requestedFullUpdate = true;
    send(gr::message::Command::Get, "", gr::scheduler::property::kSchedulerInspect);
}

void UiGraphModel::requestAvailableBlocksTypesUpdate() {
    send(gr::message::Command::Get, "", gr::graph::property::kRegistryBlockTypes);
    send(gr::message::Command::Get, "", gr::graph::property::kRegistrySchedulerTypes);
}

void UiGraphBlock::applySettings(const gr::property_map& data) {
    settingsSinceSeconds = uiSeconds();
    if (data.contains("compute_domain")) {
        computeDomainFallbackReason.clear(); // the next run reports again
    }
    bool keysChanged = false;
    for (const auto& [key, value] : data) {
        if (std::string_view(key) != gr::serialization_fields::kBlockUniqueName) {
            keysChanged = keysChanged || !blockSettings.contains(key);
            blockSettings.insert_or_assign(key, value);
        }
    }
    keepUnconfirmedUiConstraints();
    if (const auto name = data.find("name"); name != data.end() && name->second.is_string()) {
        setBlockName(name->second.value_or(std::string()));
    }
    if (keysChanged) {
        updateBlockSettingsMetaInformation();
    }
}

bool UiGraphModel::sendRequestSequence(std::string markedOnRefusal, std::vector<RequestSequence::Step> steps) {
    if (requestSequence) {
        components::Notification::warning("The previous change is still being applied, try again.");
        return false;
    }
    requestSequence.emplace(RequestSequence{.markedOnRefusal = std::move(markedOnRefusal), .steps = std::move(steps) | std::views::as_rvalue | std::ranges::to<std::deque>()});
    sendNextRequestOfSequence();
    return true;
}

std::vector<UiGraphModel::RequestSequence::Step> UiGraphModel::turningOffDisconnectOnDone(const std::set<std::string>& upstreamUniqueNames) {
    const auto setDisconnectOnDone       = [](const std::string& uniqueName, bool value) { return makeMessage(gr::message::Command::Set, uniqueName, gr::block::property::kStagedSetting, {{"disconnect_on_done", value}}); };
    const auto finishesWithoutDownstream = [this](const std::string& uniqueName) {
        const FindBlockResult found = recursiveFindBlockByUniqueName(uniqueName);
        return found ? gr::getProperty<bool>(found.block->blockSettings, "disconnect_on_done").value_or(true) : true;
    };
    std::vector<RequestSequence::Step> turnedOff;
    for (const std::string& uniqueName : upstreamUniqueNames | std::views::filter(finishesWithoutDownstream)) {
        turnedOff.push_back({.request = setDisconnectOnDone(uniqueName, false), .inverse = setDisconnectOnDone(uniqueName, true), .confirmedWhenApplied = true});
    }
    return turnedOff;
}

std::vector<UiGraphModel::RequestSequence::Step> UiGraphModel::keepingUpstreamRunning(const std::set<std::string>& upstreamUniqueNames, std::vector<RequestSequence::Step> steps) {
    std::vector<RequestSequence::Step> kept         = turningOffDisconnectOnDone(upstreamUniqueNames);
    const std::size_t                  nKeptRunning = kept.size();
    kept.append_range(std::move(steps) | std::views::as_rvalue);
    for (std::size_t i = 0UZ; i < nKeptRunning; ++i) {
        kept.push_back({.request = kept[i].inverse, .inverse = kept[i].request});
    }
    return kept;
}

gr::Message gr::od::exportPortMessage(const std::string& groupUniqueName, const std::string& innerBlock, gr::PortDirection direction, const std::string& portName, const std::string& exportedName) {
    const std::string directionName = direction == gr::PortDirection::INPUT ? "input" : "output";
    return makeMessage(gr::message::Command::Set, groupUniqueName, gr::graph::property::kSubgraphExportPort, {{gr::message::key::kUniqueName, innerBlock}, {gr::message::key::kPortDirection, directionName}, {gr::message::key::kPortName, portName}, {gr::message::key::kExportedName, exportedName}, {gr::message::key::kExportFlag, !exportedName.empty()}}, innerBlock);
}

namespace {
// the request makes `link` anew on `group`'s port `groupPortName`, the inverse removes it
UiGraphModel::RequestSequence::Step relinkStep(const UiGraphBlock& group, const UiGraphEdge& link, const std::string& groupPortName) {
    const SchedulerGraphPair owner      = ownersFor(group).value();
    const auto               portNameOf = [&](const UiGraphPort& end) { return end.ownerBlock == &group ? groupPortName : end.portName; };
    const std::string&       source     = link.edgeSourcePort->ownerBlock->blockUniqueName;
    const std::string&       sink       = link.edgeDestinationPort->ownerBlock->blockUniqueName;
    gr::property_map         emplaced   = emplaceEdgeData(source, portNameOf(*link.edgeSourcePort), sink, portNameOf(*link.edgeDestinationPort));
    emplaced.insert_or_assign(std::string_view(gr::message::key::kMinBufferSize), link.edgeMinBufferSize);
    emplaced.insert_or_assign(std::string_view(gr::message::key::kWeight), link.edgeWeight);
    emplaced.insert_or_assign(std::string_view(gr::message::key::kEdgeName), link.edgeName);
    return {.request = toScheduler(owner, gr::scheduler::property::kEmplaceEdge, std::move(emplaced)), //
        .inverse     = toScheduler(owner, gr::scheduler::property::kRemoveEdge, {{gr::message::key::kDestinationBlock, sink}, {gr::message::key::kDestinationPort, portNameOf(*link.edgeDestinationPort)}})};
}
} // namespace

bool UiGraphModel::renameExportedPort(const UiGraphBlock& group, const UiGraphPort& innerPort, const std::string& oldName, const std::string& newName) {
    const std::optional<SchedulerGraphPair> owner = ownersFor(group);
    if (!owner || innerPort.ownerBlock == nullptr) {
        return false;
    }
    const std::string&                 innerBlock    = innerPort.ownerBlock->blockUniqueName;
    const auto                         exportMessage = [&](const std::string& exportedName) { return exportPortMessage(group.blockUniqueName, innerBlock, innerPort.portDirection, innerPort.portName, exportedName); };
    const auto                         isGroupPort   = [&group, &oldName](const UiGraphPort* port) { return port->ownerBlock == &group && port->portName == oldName; };
    const auto                         links         = group.parentBlock->childEdges | std::views::filter([&](const UiGraphEdge& edge) { return isGroupPort(edge.edgeSourcePort) || isGroupPort(edge.edgeDestinationPort); }) | std::views::transform([](const UiGraphEdge& edge) { return &edge; }) | std::ranges::to<std::vector>();
    std::vector<RequestSequence::Step> steps;
    std::set<std::string>              upstream;
    for (const UiGraphEdge* link : links) {
        RequestSequence::Step unlink = relinkStep(group, *link, oldName);
        steps.push_back({.request = std::move(unlink.inverse), .inverse = std::move(unlink.request)});
        upstream.insert(producingBlockOf(link->edgeSourcePort->ownerBlock, link->edgeSourcePort->portName));
    }
    if (!oldName.empty()) {
        steps.push_back({.request = exportMessage(""), .inverse = exportMessage(oldName)});
    }
    steps.push_back({.request = exportMessage(newName), .inverse = exportMessage("")});
    for (const UiGraphEdge* link : links) {
        steps.push_back(relinkStep(group, *link, newName));
    }
    return sendRequestSequence(innerBlock, keepingUpstreamRunning(upstream, std::move(steps)));
}

std::string UiGraphModel::producingBlockOf(const UiGraphBlock* block, std::string outputPortName) {
    while (block != nullptr && (block->isGraph() || block->isScheduler())) {
        const auto inner = std::ranges::find_if(block->exportedOutputPorts, [&outputPortName](const auto& entry) { return std::ranges::contains(entry.second, outputPortName, &UiGraphBlock::PortNameMapper::exportedName); });
        if (inner == block->exportedOutputPorts.end()) {
            break;
        }
        outputPortName = std::ranges::find(inner->second, outputPortName, &UiGraphBlock::PortNameMapper::exportedName)->internalName;
        block          = recursiveFindBlockByUniqueName(inner->first).block;
    }
    return block == nullptr ? std::string{} : block->blockUniqueName;
}

bool UiGraphModel::changeRunner(const UiGraphBlock& group, std::string runnerType) {
    const std::optional<SchedulerGraphPair> owner = ownersFor(group);
    if (!owner) {
        components::Notification::warning(std::format("{} is in no scheduler's graph: its runner stays.", group.blockName));
        return false;
    }
    if (requestSequence || exportsToRestore) {
        components::Notification::warning("The previous change is still being applied, try again.");
        return false;
    }
    const UiGraphBlock* const                  holder = exportsHolderOf(group);
    std::vector<ExportsToRestore::OuterExport> outerExports;
    if (holder != nullptr) {
        for (const auto& [direction, exports] : {std::pair{gr::PortDirection::INPUT, &holder->exportedInputPorts}, std::pair{gr::PortDirection::OUTPUT, &holder->exportedOutputPorts}}) {
            const auto ofGroup = exports->find(group.blockUniqueName);
            if (ofGroup == exports->end()) {
                continue;
            }
            for (const UiGraphBlock::PortNameMapper& names : ofGroup->second) {
                outerExports.push_back({.holderUniqueName = holder->blockUniqueName, .direction = direction, .names = names, .relinks = {}});
            }
        }
    }
    if (std::ranges::any_of(outerExports, [holder](const auto& outer) { return isExportedFurther(*holder, outer.names.exportedName); })) {
        components::Notification::warning(std::format("A port of {} is exported two groups further, which a new runner cannot keep.", group.blockName));
        return false;
    }
    const UiGraphBlock& memberGraph = graphOf(group);
    if (memberGraph.childBlocks.empty()) {
        components::Notification::warning(std::format("{} holds no blocks to group anew.", group.blockName));
        return false;
    }
    gr::Tensor<gr::pmt::Value> members(gr::extents_from, {memberGraph.childBlocks.size()});
    std::ranges::transform(memberGraph.childBlocks, members.begin(), [](const auto& member) { return gr::pmt::Value(member->blockUniqueName); });
    const auto placeOf = [](const UiGraphBlock& block) { // `storedXY` follows the editor, `ui_constraints` only the last save
        auto constraints = gr::getProperty<gr::property_map>(block.blockSettings, "ui_constraints").value_or(gr::property_map{});
        if (block.storedXY) {
            constraints["x"] = block.storedXY->x;
            constraints["y"] = block.storedXY->y;
        }
        return constraints;
    };
    for (const auto& member : memberGraph.childBlocks) {
        if (member->storedXY) {
            member->setUiConstraints(placeOf(*member));
        }
    }
    const auto groupMessage = [&](std::string type) {
        gr::property_map properties;
        if (group.isScheduler() && type != "gr::Graph" && type != kDeviceGroupType) { // schedulers share their settings, a graph and a device group have none of them
            for (const auto& [key, value] : group.blockSettings) {
                if (key != "unique_name" && !key.starts_with('_')) {
                    properties.insert_or_assign(key, value);
                }
            }
        }
        properties.insert_or_assign("name", group.blockName);
        properties.insert_or_assign("ui_constraints", placeOf(group));
        if (const auto computeDomain = group.blockSettings.find("compute_domain"); computeDomain != group.blockSettings.end()) {
            properties.insert_or_assign("compute_domain", computeDomain->second);
        }
        return toScheduler(*owner, gr::scheduler::property::kGroupBlocks, {{gr::message::key::kType, std::move(type)}, {gr::message::key::kUniqueNames, members}, {gr::message::key::kProperties, std::move(properties)}});
    };

    std::vector<RequestSequence::Step> steps;
    std::set<std::string>              upstream;
    for (ExportsToRestore::OuterExport& outer : outerExports) {
        const auto isOuterPort = [&](const UiGraphPort* port) { return port->ownerBlock == holder && port->portName == outer.names.exportedName; };
        if (holder->parentBlock != nullptr) {
            for (const UiGraphEdge& link : holder->parentBlock->childEdges | std::views::filter([&](const UiGraphEdge& edge) { return isOuterPort(edge.edgeSourcePort) || isOuterPort(edge.edgeDestinationPort); })) {
                RequestSequence::Step relink = relinkStep(*holder, link, outer.names.exportedName);
                steps.push_back({.request = std::move(relink.inverse), .inverse = {}}); // undone by `restoreExportsAfterRegroup`, which knows the group's name by then
                outer.relinks.push_back(std::move(relink));
                upstream.insert(producingBlockOf(link.edgeSourcePort->ownerBlock, link.edgeSourcePort->portName));
            }
        }
        steps.push_back({.request = exportPortMessage(holder->blockUniqueName, group.blockUniqueName, outer.direction, outer.names.internalName, ""), .inverse = {}});
    }
    const std::string currentType = runnerTypeOf(group);
    steps.push_back({.request = toScheduler(*owner, gr::scheduler::property::kUngroupBlocks, {{gr::message::key::kUniqueName, group.blockUniqueName}}), .inverse = groupMessage(currentType)});
    steps.push_back({.request = groupMessage(std::move(runnerType)), .inverse = {}});

    exportsToRestore                             = ExportsToRestore{.groupUniqueName = group.blockUniqueName, .groupPlace = group.storedXY, .exports = {}, .outerExports = std::move(outerExports), .resumeDisconnectOnDone = {}};
    std::vector<RequestSequence::Step> turnedOff = turningOffDisconnectOnDone(upstream);
    for (RequestSequence::Step& turnOff : turnedOff) { // an outer link is missing until the restore: it turns them on again
        exportsToRestore->resumeDisconnectOnDone.push_back(std::exchange(turnOff.inverse, {}));
    }
    steps.insert(steps.begin(), std::make_move_iterator(turnedOff.begin()), std::make_move_iterator(turnedOff.end()));
    for (const auto& [direction, exports] : {std::pair{gr::PortDirection::INPUT, &group.exportedInputPorts}, std::pair{gr::PortDirection::OUTPUT, &group.exportedOutputPorts}}) {
        for (const auto& [blockUniqueName, names] : *exports) {
            for (const UiGraphBlock::PortNameMapper& name : names) {
                exportsToRestore->exports.push_back({.blockUniqueName = blockUniqueName, .direction = direction, .names = name});
            }
        }
    }
    return sendRequestSequence(group.blockUniqueName, std::move(steps));
}

void UiGraphModel::restoreExportsAfterRegroup() {
    if (!exportsToRestore || requestSequence || requestedFullUpdate) {
        return;
    }
    UiGraphBlock* const group  = recursiveFindBlockByUniqueName(exportsToRestore->groupUniqueName).block;
    const auto          finish = [this] {
        std::ranges::for_each(exportsToRestore->resumeDisconnectOnDone, [this](gr::Message& turnOn) { sendMessage(std::move(turnOn)); });
        exportsToRestore.reset();
    };
    if (exportsToRestore->groupUniqueName.empty()) {
        finish();
        return;
    }
    if (group == nullptr) { // a nested scheduler shows its new group only with its own inspection
        return;
    }
    if (!group->storedXY) {
        group->storedXY = exportsToRestore->groupPlace;
    }
    if (group->isScheduler() && group->childBlocks.empty()) {
        return;
    }
    if (!exportsToRestore->exports.empty()) {
        const ExportsToRestore::Export saved = exportsToRestore->exports.back();
        exportsToRestore->exports.pop_back();
        const UiGraphBlock* member      = graphOf(*group).findBlockByUniqueName(saved.blockUniqueName);
        const auto          currentName = [&] {
            const auto& exports  = saved.direction == gr::PortDirection::INPUT ? group->exportedInputPorts : group->exportedOutputPorts;
            const auto  ofMember = exports.find(saved.blockUniqueName);
            if (ofMember == exports.end()) {
                return std::string{};
            }
            const auto found = std::ranges::find(ofMember->second, saved.names.internalName, &UiGraphBlock::PortNameMapper::internalName);
            return found == ofMember->second.end() ? std::string{} : found->exportedName;
        }();
        if (member == nullptr) {
            return;
        }
        const auto& ports = saved.direction == gr::PortDirection::INPUT ? member->_inputPorts : member->_outputPorts;
        const auto  port  = std::ranges::find(ports, saved.names.internalName, &UiGraphPort::portName);
        if (port != ports.end() && currentName != saved.names.exportedName) {
            renameExportedPort(*group, *port, currentName, saved.names.exportedName);
        }
        return;
    }
    if (exportsToRestore->outerExports.empty()) {
        finish();
        return;
    }
    ExportsToRestore::OuterExport& outer  = exportsToRestore->outerExports.back();
    UiGraphBlock* const            holder = recursiveFindBlockByUniqueName(outer.holderUniqueName).block;
    const auto&                    ports  = outer.direction == gr::PortDirection::INPUT ? group->_inputPorts : group->_outputPorts;
    const auto                     port   = std::ranges::find(ports, outer.names.internalName, &UiGraphPort::portName);
    if (holder != nullptr && port != ports.end() && !outer.exportSent) {
        outer.exportSent = true;
        if (!isExportedFurther(*group, outer.names.internalName)) {
            renameExportedPort(*holder, *port, "", outer.names.exportedName);
            return;
        }
    }
    std::vector<RequestSequence::Step> relinks = std::move(outer.relinks);
    exportsToRestore->outerExports.pop_back();
    if (holder != nullptr && !relinks.empty()) {
        sendRequestSequence(holder->blockUniqueName, std::move(relinks));
    }
}

void UiGraphModel::rollBackRequestSequence(std::string_view reason) {
    if (const FindBlockResult marked = recursiveFindBlockByUniqueName(requestSequence->markedOnRefusal)) {
        marked.block->errorText         = std::string(reason);
        marked.block->errorSinceSeconds = uiSeconds();
    }
    components::Notification::error(std::format("Received an error: {}\n", reason));
    requestSequence->phase = RequestSequence::Phase::rollingBack;
    const auto hasInverse  = [](const gr::Message& inverse) { return !gr::message::endpoint(inverse).empty(); };
    requestSequence->steps = requestSequence->confirmedInverses | std::views::reverse | std::views::filter(hasInverse) | std::views::transform([](const gr::Message& inverse) { return RequestSequence::Step{.request = inverse, .inverse = {}}; }) | std::ranges::to<std::deque>();
    sendNextRequestOfSequence();
}

void UiGraphModel::expireAwaitedRequest(double nowSeconds) {
    constexpr double kAppliedSettingTimeoutSeconds = 2.;
    constexpr double kReplyTimeoutSeconds          = 5.;
    if (!requestSequence) {
        return;
    }
    const double sinceSeconds            = requestSequence->awaitedSinceSeconds.value_or(nowSeconds);
    requestSequence->awaitedSinceSeconds = sinceSeconds;
    const bool awaitsApplied             = requestSequence->phase == RequestSequence::Phase::awaitingApplied;
    if (nowSeconds - sinceSeconds < (awaitsApplied ? kAppliedSettingTimeoutSeconds : kReplyTimeoutSeconds)) {
        return;
    }
    const std::string blockName(gr::message::serviceName(requestSequence->steps.front().request));
    if (requestSequence->phase == RequestSequence::Phase::rollingBack) {
        components::Notification::error(std::format("Could not undo a refused change: {} did not answer\n", blockName));
        requestSequence.reset();
        requestFullUpdate();
        return;
    }
    if (!awaitsApplied) { // perhaps never applied: its inverse could be refused, which would end the roll-back
        rollBackRequestSequence(std::format("{} did not answer in time; the change is undone", blockName));
        return;
    }
    requestSequence->confirmedInverses.push_back(std::move(requestSequence->steps.front().inverse)); // staged already: undone with the rest
    rollBackRequestSequence(std::format("{} is idle and did not apply its setting; nothing was changed", blockName));
}

void UiGraphModel::sendNextRequestOfSequence() {
    if (requestSequence->steps.empty()) {
        requestSequence.reset();
        return;
    }
    requestSequence->awaitedRequestID    = std::format("sequence {}", ++_lastRequestSequenceId);
    requestSequence->awaitedSinceSeconds = std::nullopt;
    gr::Message& request                 = requestSequence->steps.front().request;
    request.insert_or_assign(std::string_view(gr::message::key::kClientRequestID), requestSequence->awaitedRequestID);
    sendMessage(request);
}

bool gr::od::isExportedFurther(const UiGraphBlock& group, std::string_view portName) {
    const UiGraphBlock* holder = exportsHolderOf(group);
    if (holder == nullptr) {
        return false;
    }
    const UiGraphBlock& exportsHolder = *holder;
    const auto          exportsPort   = [&](const std::map<std::string, std::set<UiGraphBlock::PortNameMapper>>& exports) {
        const auto found = exports.find(group.blockUniqueName);
        return found != exports.end() && std::ranges::contains(found->second, portName, &UiGraphBlock::PortNameMapper::internalName);
    };
    return exportsPort(exportsHolder.exportedInputPorts) || exportsPort(exportsHolder.exportedOutputPorts);
}

gr::property_map gr::od::emplaceEdgeData(std::string sourceBlock, std::string sourcePort, std::string destinationBlock, std::string destinationPort) {
    using namespace gr::message;
    return gr::property_map{
        {key::kSourceBlock, std::move(sourceBlock)},
        {key::kSourcePort, std::move(sourcePort)},
        {key::kDestinationBlock, std::move(destinationBlock)},
        {key::kDestinationPort, std::move(destinationPort)},
        {key::kMinBufferSize, gr::Size_t(4096)},
        {key::kWeight, std::int32_t{1}},
        {key::kEdgeName, "edge"},
    };
}

std::optional<gr::od::DeclaredPorts> gr::od::portsOf(const gr::BlockRegistry& registry, std::string_view type) {
    const auto made = registry.create(type, {});
    if (!made || *made == nullptr) {
        return std::nullopt;
    }
    const auto declaredOf = [](gr::BlockModel::DynamicPorts& ports) {
        std::vector<DeclaredPort> declared;
        for (const auto& portOrCollection : ports) {
            if (const auto* port = std::get_if<gr::DynamicPort>(&portOrCollection)) {
                declared.push_back({.name = std::string(port->metaInfo.name), .type = port->typeName()});
                continue;
            }
            const auto& collection = std::get<gr::BlockModel::NamedPortCollection>(portOrCollection);
            for (const auto& [member, port] : std::views::zip(std::views::iota(0UZ), collection.ports)) {
                declared.push_back({.name = std::format("{}#{}", collection.name, member), .type = port.typeName()});
            }
        }
        return declared;
    };
    return DeclaredPorts{.inputs = declaredOf((*made)->dynamicInputPorts()), .outputs = declaredOf((*made)->dynamicOutputPorts())};
}

std::vector<std::string> gr::od::convertersOf(const gr::BlockRegistry& registry, const std::map<std::string, std::set<std::string>>& knownBlockTypes, std::string_view from, std::string_view to) {
    constexpr std::string_view kConverterNamespace = "gr::blocks::type::converter::";
    std::vector<std::string>   converters;
    for (const auto& [baseType, parametrizations] : knownBlockTypes) {
        if (!baseType.starts_with(kConverterNamespace)) {
            continue;
        }
        for (const std::string& parametrization : parametrizations) {
            const std::string type  = baseType + parametrization;
            const auto        ports = portsOf(registry, type);
            if (ports && ports->inputs.size() == 1UZ && ports->outputs.size() == 1UZ && ports->inputs.front().type == from && ports->outputs.front().type == to) {
                converters.push_back(type);
            }
        }
    }
    const auto isPlainCast = [kConverterNamespace](const std::string& type) { return withoutTemplateArguments(type) == std::format("{}Convert", kConverterNamespace); };
    std::ranges::sort(converters, {}, [&isPlainCast](const std::string& type) { return std::pair{!isPlainCast(type), type}; });
    return converters;
}

bool gr::od::isOwnSetting(const UiGraphBlock& block, std::string_view key) { return block.blockSettingsMetaInformation.contains(std::string(key)) && !std::ranges::contains(kSettingsOutsideContexts, key); }

std::optional<gr::property_map> gr::od::settingsKeptOf(const gr::BlockRegistry& registry, const UiGraphBlock& block, std::string_view type) {
    const auto made = registry.create(type, {});
    if (!made || *made == nullptr) {
        return std::nullopt;
    }
    std::ignore                      = (*made)->settings().init(); // a block outside a graph stores its defaults only here
    const gr::property_map& defaults = (*made)->settings().defaultParameters();
    gr::property_map        kept;
    for (const auto& [key, value] : block.blockSettings) {
        if (const auto byDefault = defaults.find(key); isOwnSetting(block, key) && byDefault != defaults.end() && (*byDefault).second != value) {
            kept.insert_or_assign(key, value);
        }
    }
    return kept;
}

std::expected<std::vector<std::string>, std::string> gr::od::linkCheck(const UiGraphPort& source, const UiGraphPort& sink, const std::function<std::vector<std::string>(std::string_view from, std::string_view to)>& convertersBetween) {
    if (source.portDirection != gr::PortDirection::OUTPUT || sink.portDirection != gr::PortDirection::INPUT) {
        return std::unexpected("A link runs from an output to an input.");
    }
    if (auto refusal = regionLinkRefusal(source, sink)) {
        return std::unexpected(std::move(*refusal));
    }
    if (source.portType.empty() || sink.portType.empty() || source.portType == sink.portType) {
        return std::vector<std::string>{};
    }
    auto converters = convertersBetween(source.portType, sink.portType);
    if (converters.empty()) {
        return std::unexpected(std::format("'{}' {} gives {} where '{}' {} takes {}, and no registered converter turns one into the other.", source.ownerBlock->blockName, source.portName, source.portType, sink.ownerBlock->blockName, sink.portName, sink.portType));
    }
    return converters;
}

std::unique_ptr<UiGraphBlock> UiGraphModel::makeGraphBlock(UiGraphBlock* parent, const gr::property_map& blockData, const std::string& ownerSchedulerUniqueName, const std::string& ownerGraphUniqueName) {
    auto newBlock = std::make_unique<UiGraphBlock>(/*owner*/ this, /*parentBlock*/ parent);
    updateFieldFrom(newBlock->blockUniqueName, blockData, {}, gr::serialization_fields::kBlockUniqueName);

    const auto runner = gr::getProperty<std::string>(blockData, "scheduler", "id");
    if (runner && *runner != kDeviceGroupType) { // a device group has no scheduler endpoints: its members are reached like a graph's
        newBlock->blockCategoryInfo = UiGraphBlock::SchedulerBlockInfo{};

    } else if (runner || blockData.contains("graph"s) || blockData.contains("children"s)) {
        newBlock->blockCategoryInfo = UiGraphBlock::GraphBlockInfo{//
            .ownerSchedulerUniqueName = ownerSchedulerUniqueName};

    } else {
        newBlock->blockCategoryInfo = UiGraphBlock::NormalBlockInfo{//
            .ownerGraphUniqueName     = ownerGraphUniqueName,       //
            .ownerSchedulerUniqueName = ownerSchedulerUniqueName};
    }

    newBlock->setBlockData(blockData);

    return newBlock;
}

gr::Message gr::od::replaceBlockMessage(const SchedulerGraphPair& owner, const UiGraphBlock& block, std::string type, gr::property_map settings) {
    settings.insert_or_assign(std::string_view("name"), block.blockName);
    gr::property_map replacement{{gr::message::key::kUniqueName, block.blockUniqueName}, {gr::message::key::kType, std::move(type)}, {gr::message::key::kProperties, std::move(settings)}};
    return toScheduler(owner, gr::scheduler::property::kReplaceBlock, std::move(replacement), block.blockUniqueName);
}

std::string gr::od::runnerTypeOf(const UiGraphBlock& group) { return group.isGraph() && group.blockTypeName != kDeviceGroupType ? "gr::Graph" : group.blockTypeName; }

std::string gr::od::runnerName(std::string_view groupType) {
    const auto afterLastColon = [](std::string_view name) {
        const std::size_t colon = name.rfind(':');
        return colon == std::string_view::npos ? name : name.substr(colon + 1UZ);
    };
    const std::string_view baseType   = groupType.substr(0UZ, groupType.find('<'));
    const std::string_view arguments  = groupType.substr(baseType.size());
    const std::string_view policyName = afterLastColon(arguments.substr(0UZ, arguments.find('>')));
    if (baseType == "gr::Graph") {
        return "with parent";
    }
    if (baseType == kDeviceGroupType) {
        return "on its compute domain";
    }
    if (const auto policy = gr::meta::parseEnum<gr::scheduler::ExecutionPolicy>(policyName)) {
        using enum gr::scheduler::ExecutionPolicy;
        switch (*policy) {
        case singleThreaded: return "own thread";
        case singleThreadedBlocking: return "own thread, idle while waiting";
        case multiThreaded: return "thread pool";
        case multiThreadedBlocking: return "thread pool, idle while waiting";
        case externalStep: return "stepped by the application";
        }
    }
    return std::string(afterLastColon(baseType));
}

std::string gr::od::exportedPortLabel(std::string_view exportedName, gr::PortDirection direction, std::span<const std::string> partnerNames) {
    const std::string_view preposition = direction == gr::PortDirection::INPUT ? "from" : "to";
    switch (partnerNames.size()) {
    case 0UZ: return std::format("{} · unconnected", exportedName);
    case 1UZ: return std::format("{} · {} {}", exportedName, preposition, partnerNames.front());
    default: return std::format("{} · {} {} and {} more", exportedName, preposition, partnerNames.front(), partnerNames.size() - 1UZ);
    }
}

std::set<const UiGraphBlock*> gr::od::signalPathOf(const UiGraphBlock& block, std::span<const std::pair<const UiGraphBlock*, const UiGraphBlock*>> links) {
    std::set<const UiGraphBlock*> onPath;
    const auto                    walk = [&links, &onPath, &block](bool downstream) {
        std::set<const UiGraphBlock*>   reached{&block};
        std::deque<const UiGraphBlock*> pending{&block};
        while (!pending.empty()) {
            const UiGraphBlock* current = pending.front();
            pending.pop_front();
            for (const auto& [source, sink] : links) {
                const UiGraphBlock* from = downstream ? source : sink;
                const UiGraphBlock* next = downstream ? sink : source;
                if (from == current && next != nullptr && reached.insert(next).second) {
                    pending.push_back(next);
                }
            }
        }
        onPath.insert(reached.begin(), reached.end());
    };
    walk(true);
    walk(false);
    return onPath;
}

template<typename T>
static bool fitsImGuiSlider(double minValue, double maxValue) {
    if constexpr (std::floating_point<T>) {
        constexpr double kLimit = kImGuiSliderDoubleLimit;
        return minValue >= -kLimit && maxValue <= kLimit;
    } else {
        // ImGui integer slider limit is 2^62 - 1: `<` below instead of subtracting, beyond double precision
        constexpr double kLimit = static_cast<double>(std::int64_t{1} << 62);
        return minValue >= -kLimit && maxValue < kLimit;
    }
}

UiGraphBlock::SettingsControlType UiGraphBlock::SettingsMetaInformation::controlType(const gr::pmt::Value& value) const {
    SettingsControlType out{};
    gr::pmt::ValueVisitor([&](auto& currentValue) {
        using T = std::remove_cvref_t<decltype(currentValue)>;
        if constexpr (std::is_same_v<T, bool>) {
            out = SettingsControlType::Checkbox;
        } else if constexpr (std::integral<T>) {
            if constexpr (std::same_as<T, std::uint32_t>) {
                if (isColorUnit(unit)) {
                    out = SettingsControlType::Color;
                    return;
                }
            }
            out = (minValue && maxValue && fitsImGuiSlider<T>(*minValue, *maxValue)) ? SettingsControlType::Slider : SettingsControlType::Keypad;
        } else if constexpr (std::floating_point<T>) {
            out = (minValue && maxValue && fitsImGuiSlider<T>(*minValue, *maxValue)) ? SettingsControlType::Slider : SettingsControlType::Keypad;
        } else if constexpr (std::same_as<T, std::string> || std::same_as<T, std::string_view> || std::same_as<T, std::pmr::string>) {
            out = !enumValues.empty() ? SettingsControlType::Combo : SettingsControlType::TextInput;
        }
    }).visit(value);
    return out;
}

namespace {
std::string blockNameOf(const gr::pmt::Value& blockValue) {
    const auto block = blockValue.value_or(gr::property_map{});
    if (auto name = block.value_or<gr::property_map>("parameters", {}).value_or<std::string>("name", {}); !name.empty()) {
        return name;
    }
    return block.value_or<gr::property_map>("scheduler", {}).value_or<gr::property_map>("parameters", {}).value_or<std::string>("name", {});
}

std::string uniqueNameOf(const gr::pmt::Value& blockValue) { return blockValue.value_or(gr::property_map{}).value_or<std::string>("unique_name", {}); }

gr::Tensor<gr::pmt::Value> listOf(const gr::property_map& graph, std::string_view key) {
    const auto view = graph.get_if<gr::TensorView<gr::pmt::Value>>(key);
    return view ? view->owned() : gr::Tensor<gr::pmt::Value>{};
}

gr::Tensor<gr::pmt::Value> fieldsOf(const gr::pmt::Value& row) {
    const auto view = row.get_if<gr::TensorView<gr::pmt::Value>>();
    return view ? view->owned() : gr::Tensor<gr::pmt::Value>{};
}

std::string textOf(const gr::Tensor<gr::pmt::Value>& fields, std::size_t index) { return index < fields.size() ? fields.data()[index].value_or(std::string{}) : std::string{}; }

gr::pmt::Value rowOf(std::initializer_list<std::string> fields) {
    gr::Tensor<gr::pmt::Value> row;
    for (const std::string& field : fields) {
        row.push_back(gr::pmt::Value(field));
    }
    return gr::pmt::Value(std::move(row));
}

gr::pmt::Value linkValue(const gr::od::BlockPort& from, const gr::od::BlockPort& to) { return rowOf({from.block, from.port, to.block, to.port}); }

gr::od::BlockPort blockPortOf(const gr::od::UiGraphPort& port) { return {port.ownerBlock->blockName, port.portName}; }

std::size_t branchIndexOf(const gr::od::UiGraphPort& headPort) { return headPort.subIndex.value_or(0UZ); }

bool isKnownType(const std::map<std::string, std::set<std::string>>& knownBlockTypes, std::string_view type) {
    const std::size_t split = type.find('<');
    const auto        known = knownBlockTypes.find(std::string(type.substr(0UZ, split)));
    return known != knownBlockTypes.end() && known->second.contains(split == std::string_view::npos ? std::string{} : std::string(type.substr(split)));
}

bool isConstantSelector(const gr::od::UiGraphBlock& block) { return block.blockTypeName == kSelectorType && gr::getProperty<std::string>(block.blockSettings, "signal_type").value_or("") == "Const"; }

std::string unusedName(const std::set<std::string>& taken, const std::string& wanted) {
    std::string name = wanted;
    for (std::size_t n = 2UZ; taken.contains(name); ++n) {
        name = std::format("{} {}", wanted, n);
    }
    return name;
}

bool isContextDemux(std::string_view type) { return type.starts_with("gr::basic::Demux<") && type.ends_with("gr::basic::Routing::context>"); }

std::pair<std::string, std::string> headTypeOf(gr::od::RegionKind kind, std::string_view sampleType) { // base type and parametrization, as knownBlockTypes holds them
    switch (kind) {
    case gr::od::RegionKind::Loop: return {std::string(kLoopType), std::format("<{}>", sampleType)};
    case gr::od::RegionKind::Case: return {std::string(kCaseType), std::format("<{}>", sampleType)};
    case gr::od::RegionKind::PerContext: return {"gr::basic::Demux", std::format("<{}, 0, gr::basic::Routing::context>", sampleType)};
    }
    std::unreachable();
}

std::string laneNameOf(const std::string& name, std::string_view fromContext, std::string_view context) { // `name·context`, in place of `·fromContext`
    const std::string fromSuffix = std::format("\u00b7{}", fromContext);
    const bool        suffixed   = !fromContext.empty() && name.ends_with(fromSuffix);
    return std::format("{}\u00b7{}", suffixed ? name.substr(0UZ, name.size() - fromSuffix.size()) : name, context);
}

gr::pmt::Value laneBlockOf(const gr::pmt::Value& member, const std::string& name, bool isCopy) { // a copy is named afresh by GR4, and placed and shown by the editor
    auto block         = member.value_or(gr::property_map{});
    auto parameters    = block.value_or<gr::property_map>("parameters", {});
    parameters["name"] = name;
    if (isCopy) {
        parameters.erase("unique_name");
        parameters.erase("ui_constraints");
        block.erase("unique_name");
    }
    block["parameters"] = std::move(parameters);
    return gr::pmt::Value(std::move(block));
}

std::expected<void, std::string> editLaneContexts(gr::Tensor<gr::pmt::Value>& members, const std::string& regionName, const std::function<std::expected<void, std::string>(gr::Tensor<gr::pmt::Value>&)>& editContexts) {
    const auto head = std::ranges::find_if(members, [](const gr::pmt::Value& member) { return isContextDemux(member.value_or(gr::property_map{}).value_or<std::string>("id", {})); });
    if (head == members.end()) {
        return std::unexpected(std::format("'{}' has no context Demux.", regionName));
    }
    auto headBlock      = head->value_or(gr::property_map{});
    auto headParameters = headBlock.value_or<gr::property_map>("parameters", {});
    auto contexts       = listOf(headParameters, "contexts");
    if (auto edited = editContexts(contexts); !edited) {
        return edited;
    }
    headParameters["contexts"] = std::move(contexts);
    headParameters.erase("out"); // follows from the contexts
    headBlock["parameters"] = std::move(headParameters);
    *head                   = gr::pmt::Value(std::move(headBlock));
    return {};
}

void renameStoredContext(gr::property_map& block, const std::string& from, const std::string& to) {
    const std::string          contextKey{std::string_view{gr::tag::kContext}};
    gr::Tensor<gr::pmt::Value> renamed;
    for (const gr::pmt::Value& version : listOf(block, "ctx_parameters")) {
        auto              entry   = version.value_or(gr::property_map{});
        const std::string context = entry.value_or<std::string>(contextKey, {});
        if (context == to) { // a copy grouped as lanes stores every lane's context
            continue;
        }
        if (context == from) {
            entry[contextKey] = to;
        }
        renamed.push_back(gr::pmt::Value(std::move(entry)));
    }
    if (block.contains("ctx_parameters")) {
        block["ctx_parameters"] = std::move(renamed);
    }
}

constexpr float kSelectorSampleRate = 1e9f; // a free-running generator keeps wall-clock pace: far above any signal's, so the selector never throttles its case

using GraphEdit = std::function<std::expected<void, std::string>(gr::property_map&)>;

// nullopt: no graph map at or below `graph` holds that block
std::optional<std::expected<void, std::string>> editGraphHolding(gr::property_map& graph, const std::string& blockUniqueName, const GraphEdit& edit) {
    auto blocks = listOf(graph, "blocks");
    if (std::ranges::contains(blocks, blockUniqueName, uniqueNameOf)) {
        return edit(graph);
    }
    for (auto& blockValue : blocks) {
        auto       block      = blockValue.value_or(gr::property_map{});
        const auto nestedView = block.get_if<gr::ValueMapView>("graph");
        if (!nestedView) {
            continue;
        }
        auto nested = nestedView->owned();
        if (auto result = editGraphHolding(nested, blockUniqueName, edit)) {
            block["graph"]  = std::move(nested);
            blockValue      = gr::pmt::Value(std::move(block));
            graph["blocks"] = std::move(blocks);
            return result;
        }
    }
    return std::nullopt;
}

// in the graph map holding that block, the top graph for an empty name
std::expected<void, std::string> editGraphOf(gr::property_map& flowGraph, const std::string& blockUniqueName, const GraphEdit& edit) {
    if (blockUniqueName.empty()) {
        return edit(flowGraph);
    }
    return editGraphHolding(flowGraph, blockUniqueName, edit).value_or(std::unexpected(std::format("The flow graph does not hold '{}'.", blockUniqueName)));
}

void editParametersOf(gr::property_map& block, const auto& edit) { // a group run by a scheduler keeps them under `scheduler`, which GR4 reads last
    const bool inScheduler = block.contains("scheduler");
    auto       holder      = inScheduler ? block.value_or<gr::property_map>("scheduler", {}) : gr::property_map{};
    auto&      owner       = inScheduler ? holder : block;
    auto       parameters  = owner.value_or<gr::property_map>("parameters", {});
    edit(parameters);
    owner["parameters"] = std::move(parameters);
    if (inScheduler) {
        block["scheduler"] = std::move(holder);
    }
}

void editUiConstraintsOf(gr::property_map& block, const auto& edit) {
    editParametersOf(block, [&edit](gr::property_map& parameters) {
        auto constraints = parameters.value_or<gr::property_map>("ui_constraints", {});
        edit(constraints);
        parameters["ui_constraints"] = std::move(constraints);
    });
}

void visitBlocksOf(gr::property_map& graph, const std::function<void(gr::property_map&)>& visit) {
    auto blocks = listOf(graph, "blocks");
    for (auto& blockValue : blocks) {
        auto block = blockValue.value_or(gr::property_map{});
        visit(block);
        if (const auto nestedView = block.get_if<gr::ValueMapView>("graph")) {
            auto nested = nestedView->owned();
            visitBlocksOf(nested, visit);
            block["graph"] = std::move(nested);
        }
        blockValue = gr::pmt::Value(std::move(block));
    }
    graph["blocks"] = std::move(blocks);
}
} // namespace

void UiGraphModel::saveUiConstraints(gr::property_map& graphData) {
    visitBlocksOf(graphData, [this](gr::property_map& block) {
        const auto found    = recursiveFindBlockByUniqueName(block.value_or<std::string>("unique_name", {}));
        const auto position = found ? found.block->storedXY : std::nullopt;
        const bool isPlaced = position && std::isfinite(position->x) && std::isfinite(position->y);
        if (!isPlaced && !(found && found.block->unconfirmedUiConstraints)) {
            return;
        }
        editUiConstraintsOf(block, [&](gr::property_map& constraints) {
            for (const auto& [key, value] : found.block->unconfirmedUiConstraints.value_or(gr::property_map{})) {
                constraints.insert_or_assign(key, value); // GR4 may save before it applies the Set
            }
            if (isPlaced) {
                constraints["x"] = position->x;
                constraints["y"] = position->y;
            }
        });
    });
}

std::vector<std::string> gr::od::blocksWithStoredContexts(gr::property_map flowGraph) {
    std::vector<std::string> names;
    visitBlocksOf(flowGraph, [&names](gr::property_map& block) {
        if (!listOf(block, "ctx_parameters").empty()) {
            names.push_back(block.value_or<std::string>("unique_name", {}));
        }
    });
    return names;
}

void gr::od::withDefaultContextValues(gr::property_map& flowGraph, const std::map<std::string, gr::property_map, std::less<>>& valuesByUniqueName) {
    const auto isOutsideContexts = [](const auto& entry) { return std::ranges::contains(kSettingsOutsideContexts, std::string_view(entry.first)); };
    visitBlocksOf(flowGraph, [&](gr::property_map& block) {
        auto contexts = listOf(block, "ctx_parameters");
        for (gr::pmt::Value& contextValue : contexts) {
            auto context          = contextValue.value_or(gr::property_map{});
            auto parameters       = context.value_or<gr::property_map>("parameters", {});
            std::ignore           = gr::pmt::erase_if(parameters, isOutsideContexts);
            context["parameters"] = std::move(parameters);
            contextValue          = gr::pmt::Value(std::move(context));
        }
        if (!contexts.empty()) {
            block["ctx_parameters"] = std::move(contexts);
        }

        auto       parameters = block.value_or<gr::property_map>("parameters", {});
        const auto values     = valuesByUniqueName.find(block.value_or<std::string>("unique_name", {}));
        if (values == valuesByUniqueName.end()) {
            return;
        }
        for (const auto& entry : values->second | std::views::filter(std::not_fn(isOutsideContexts))) {
            parameters.insert_or_assign(entry.first, entry.second);
        }
        block["parameters"] = std::move(parameters);
    });
}

const gr::od::UiGraphBlock* gr::od::regionHead(const UiGraphBlock& group) {
    if (!group.isGraph()) {
        return nullptr;
    }
    const bool isDeviceGroup = group.blockTypeName == kDeviceGroupType;
    const auto isHead        = [&](const auto& member) {
        if (isDeviceGroup) {
            return withoutTemplateArguments(member->blockTypeName) == kLoopType || withoutTemplateArguments(member->blockTypeName) == kCaseType;
        }
        const auto exported = group.exportedInputPorts.find(member->blockUniqueName);
        return isContextDemux(member->blockTypeName) && exported != group.exportedInputPorts.end() && std::ranges::contains(exported->second, "in", &UiGraphBlock::PortNameMapper::internalName);
    };
    const auto head = std::ranges::find_if(group.childBlocks, isHead);
    return head == group.childBlocks.end() ? nullptr : head->get();
}

std::string_view gr::od::regionNounOf(RegionKind kind) {
    switch (kind) {
    case RegionKind::Loop: return "loop";
    case RegionKind::Case: return "case";
    case RegionKind::PerContext: return "lanes";
    }
    std::unreachable();
}

gr::od::RegionKind gr::od::regionKindOf(const UiGraphBlock& head) {
    if (withoutTemplateArguments(head.blockTypeName) == kLoopType) {
        return RegionKind::Loop;
    }
    return withoutTemplateArguments(head.blockTypeName) == kCaseType ? RegionKind::Case : RegionKind::PerContext;
}

std::vector<std::string> gr::od::laneContextsOf(const UiGraphBlock& head) {
    if (!isContextDemux(head.blockTypeName)) {
        return {};
    }
    return listOf(head.blockSettings, "contexts") | std::views::transform([](const gr::pmt::Value& context) { return context.value_or(std::string{}); }) | std::ranges::to<std::vector>();
}

std::expected<gr::od::RegionPlan, std::string> gr::od::regionPlanOf(std::span<const UiGraphBlock* const> members, RegionKind kind, const std::map<std::string, std::set<std::string>>& knownBlockTypes) {
    if (members.empty() || members.front()->parentBlock == nullptr) {
        return std::unexpected("Select the blocks the region runs.");
    }
    if (std::ranges::any_of(members, [](const UiGraphBlock* block) { return isChartTypeName(block->blockTypeName) || isPlotSinkTypeName(block->blockTypeName); })) {
        return std::unexpected("A plot, or a block a plot reads, cannot go into a region.");
    }
    const UiGraphBlock& parent = *members.front()->parentBlock;
    if (regionHead(parent) != nullptr) {
        return std::unexpected("A region's blocks are not regrouped yet.");
    }
    for (const UiGraphBlock* member : members) {
        const UiGraphBlock* holder = exportsHolderOf(*member);
        if (holder != nullptr && (holder->exportedInputPorts.contains(member->blockUniqueName) || holder->exportedOutputPorts.contains(member->blockUniqueName))) {
            return std::unexpected(std::format("The enclosing group exports a port of '{}': unexport it first.", member->blockName));
        }
    }
    for (const auto& child : parent.childBlocks) {
        if (std::ranges::count(parent.childBlocks, child->blockName, &UiGraphBlock::blockName) > 1) {
            return std::unexpected(std::format("Two blocks here are named '{}': rename one first.", child->blockName));
        }
    }
    const auto indexOf  = [members](const UiGraphBlock* block) { return static_cast<std::size_t>(std::ranges::distance(members.begin(), std::ranges::find(members, block))); };
    const auto isMember = [&](const UiGraphBlock* block) { return indexOf(block) < members.size(); };

    std::vector<const UiGraphEdge*> incoming;
    std::vector<const UiGraphEdge*> outgoing;
    std::vector<std::size_t>        chainOf(members.size());
    std::ranges::iota(chainOf, 0UZ);
    for (const UiGraphEdge& edge : parent.childEdges | std::views::filter(isSavedLink)) {
        const bool fromMember = isMember(edge.edgeSourcePort->ownerBlock);
        const bool toMember   = isMember(edge.edgeDestinationPort->ownerBlock);
        if (fromMember && toMember) {
            const std::size_t merged   = chainOf[indexOf(edge.edgeDestinationPort->ownerBlock)];
            const std::size_t mergedTo = chainOf[indexOf(edge.edgeSourcePort->ownerBlock)];
            std::ranges::replace(chainOf, merged, mergedTo);
        } else if (toMember) {
            incoming.push_back(&edge);
        } else if (fromMember) {
            outgoing.push_back(&edge);
        }
    }
    if (incoming.empty()) {
        return std::unexpected("Nothing outside the blocks feeds them: a region takes its values from one outside port.");
    }
    const UiGraphPort& source = *incoming.front()->edgeSourcePort;
    if (!std::ranges::all_of(incoming, [&source](const UiGraphEdge* edge) { return edge->edgeSourcePort == &source; })) {
        return std::unexpected("The blocks take values from more than one outside port: a region has one input.");
    }

    RegionPlan plan{.kind = kind, .memberUniqueName = members.front()->blockUniqueName, .regionName = "region", .source = blockPortOf(source)};
    for (const std::size_t chain : std::set(chainOf.begin(), chainOf.end())) {
        const auto         inChain      = [&](const UiGraphBlock* block) { return isMember(block) && chainOf[indexOf(block)] == chain; };
        auto               chainMembers = members | std::views::filter(inChain);
        const std::string  firstName    = (*chainMembers.begin())->blockName;
        RegionPlan::Branch branch{.members = chainMembers | std::views::transform(&UiGraphBlock::blockName) | std::ranges::to<std::vector>()};
        for (const UiGraphEdge* edge : incoming | std::views::filter([&](const UiGraphEdge* e) { return inChain(e->edgeDestinationPort->ownerBlock); })) {
            branch.entries.push_back(blockPortOf(*edge->edgeDestinationPort));
        }
        if (branch.entries.empty()) {
            return std::unexpected(std::format("'{}' takes no value from outside: each chain starts at the region's input.", firstName));
        }
        const auto         leaving = outgoing | std::views::filter([&](const UiGraphEdge* e) { return inChain(e->edgeSourcePort->ownerBlock); }) | std::ranges::to<std::vector>();
        const UiGraphPort* exit    = nullptr;
        if (!leaving.empty()) {
            exit = leaving.front()->edgeSourcePort;
            if (!std::ranges::all_of(leaving, [exit](const UiGraphEdge* e) { return e->edgeSourcePort == exit; })) {
                return std::unexpected(std::format("'{}' links outside from more than one port: a region hands back one value.", firstName));
            }
        } else {
            const auto                      isLinked = [&parent](const UiGraphPort& port) { return std::ranges::any_of(parent.childEdges | std::views::filter(isSavedLink), [&port](const UiGraphEdge& e) { return e.edgeSourcePort == &port; }); };
            std::vector<const UiGraphPort*> unlinked;
            for (const UiGraphBlock* member : chainMembers) {
                for (const UiGraphPort& port : member->_outputPorts | std::views::filter(std::not_fn(isLinked))) {
                    unlinked.push_back(&port);
                }
            }
            if (unlinked.size() != 1UZ) {
                return std::unexpected(std::format("'{}' has {} unlinked outputs: a branch hands back its value on exactly one.", firstName, unlinked.size()));
            }
            exit = unlinked.front();
        }
        branch.exit = blockPortOf(*exit);
        if (kind != RegionKind::PerContext && exit->portType != source.portType) { // a lane's result leaves the region, a loop's or branch's returns into its head
            return std::unexpected(std::format("'{}' hands back {} where the region takes {}.", exit->ownerBlock->blockName, exit->portType, source.portType));
        }
        for (const UiGraphEdge* edge : leaving) {
            plan.sinks.push_back(blockPortOf(*edge->edgeDestinationPort));
        }
        plan.branches.insert(leaving.empty() ? plan.branches.end() : plan.branches.begin(), std::move(branch));
    }
    if (kind != RegionKind::Case && plan.branches.size() != 1UZ) {
        return std::unexpected(std::format("The blocks form {} separate chains: {} one.", plan.branches.size(), kind == RegionKind::Loop ? "a loop runs" : "each lane runs a copy of"));
    }
    const auto portsLinkedOutside = outgoing | std::views::transform([](const UiGraphEdge* edge) { return edge->edgeSourcePort; }) | std::ranges::to<std::set>();
    if (portsLinkedOutside.size() != 1UZ) {
        return std::unexpected("Exactly one chain links outside: its links move to the region's result.");
    }
    const auto [baseType, parametrization] = headTypeOf(kind, source.portType);
    const auto known                       = knownBlockTypes.find(baseType);
    if (knownBlockTypes.empty()) {
        return std::unexpected(std::string(kBlockTypesNotLoaded));
    }
    if (known == knownBlockTypes.end() || !known->second.contains(parametrization)) {
        return std::unexpected(std::format("{} has no {} version.", baseType, parametrization));
    }
    if (kind == RegionKind::Case && !isKnownType(knownBlockTypes, kSelectorType)) {
        return std::unexpected(std::format("A case needs {} to select its branch.", kSelectorType));
    }
    plan.headType = baseType + parametrization;
    for (const std::string& live : members | std::views::transform(&UiGraphBlock::liveContextsSeen) | std::views::join) {
        if (!std::ranges::contains(plan.liveContexts, live)) {
            plan.liveContexts.push_back(live);
        }
    }
    std::ranges::sort(plan.liveContexts); // as seen, an alternating beam's order depends on when it was asked
    return plan;
}

std::expected<void, std::string> gr::od::withRegion(gr::property_map& flowGraph, const RegionPlan& plan) {
    const auto memberNames = plan.branches | std::views::transform(&RegionPlan::Branch::members) | std::views::join | std::ranges::to<std::set<std::string>>();
    const auto edit        = [&](gr::property_map& graph) -> std::expected<void, std::string> {
        const bool                 isCase = plan.kind == RegionKind::Case;
        gr::Tensor<gr::pmt::Value> outerBlocks;
        gr::Tensor<gr::pmt::Value> innerBlocks;
        gr::Tensor<gr::pmt::Value> outerLinks;
        gr::Tensor<gr::pmt::Value> innerLinks;
        for (const gr::pmt::Value& block : listOf(graph, "blocks")) {
            (memberNames.contains(blockNameOf(block)) ? innerBlocks : outerBlocks).push_back(block);
        }
        for (const gr::pmt::Value& link : listOf(graph, "connections")) {
            const auto fields     = fieldsOf(link);
            const bool fromMember = memberNames.contains(textOf(fields, 0UZ));
            const bool toMember   = memberNames.contains(textOf(fields, 2UZ));
            if (fromMember == toMember) {
                (fromMember ? innerLinks : outerLinks).push_back(link);
            }
        }

        const bool                 isLanes  = plan.kind == RegionKind::PerContext;
        const std::string          headName = unusedName(memberNames, std::string(regionNounOf(plan.kind)));
        gr::Tensor<gr::pmt::Value> exportedPorts;
        exportedPorts.push_back(rowOf({headName, "INPUT", "in", "in"}));
        std::string resultName = "result";
        if (isLanes) { // the chain once per context, each copy named for its context; the stored contexts of its blocks come along
            const RegionPlan::Branch& chain = plan.branches.front();
            std::vector<std::string>  contexts;
            for (const gr::pmt::Value& block : innerBlocks) {
                for (const gr::pmt::Value& stored : listOf(block.value_or(gr::property_map{}), "ctx_parameters")) {
                    const std::string context = stored.value_or(gr::property_map{}).value_or<std::string>(std::string(std::string_view{gr::tag::kContext}), {});
                    if (!context.empty() && !std::ranges::contains(contexts, context)) {
                        contexts.push_back(context);
                    }
                }
            }
            if (contexts.empty()) {
                contexts = plan.liveContexts.empty() ? std::vector<std::string>{"A", "B"} : plan.liveContexts;
            }
            gr::Tensor<gr::pmt::Value> contextList;
            gr::Tensor<gr::pmt::Value> laneBlocks;
            gr::Tensor<gr::pmt::Value> laneLinks;
            for (const auto& [k, context] : std::views::zip(std::views::iota(0UZ), contexts)) {
                contextList.push_back(gr::pmt::Value(context));
                const auto renamed = [&context](const BlockPort& end) { return BlockPort{laneNameOf(end.block, {}, context), end.port}; };
                for (const gr::pmt::Value& member : innerBlocks) {
                    laneBlocks.push_back(laneBlockOf(member, laneNameOf(blockNameOf(member), {}, context), k > 0UZ));
                }
                for (const gr::pmt::Value& link : innerLinks) { // ports by name or index, and any buffer size, kept
                    auto fields      = fieldsOf(link);
                    fields.data()[0] = gr::pmt::Value(laneNameOf(textOf(fields, 0UZ), {}, context));
                    fields.data()[2] = gr::pmt::Value(laneNameOf(textOf(fields, 2UZ), {}, context));
                    laneLinks.push_back(gr::pmt::Value(std::move(fields)));
                }
                for (const BlockPort& entry : chain.entries) {
                    laneLinks.push_back(linkValue({headName, std::format("out#{}", k)}, renamed(entry)));
                }
                exportedPorts.push_back(rowOf({renamed(chain.exit).block, "OUTPUT", chain.exit.port, laneNameOf(chain.exit.port, {}, context)}));
            }
            resultName  = laneNameOf(chain.exit.port, {}, contexts.front());
            innerBlocks = std::move(laneBlocks);
            innerLinks  = std::move(laneLinks);
            innerBlocks.push_back(gr::pmt::Value(gr::property_map{{"id", plan.headType}, {"parameters", gr::property_map{{"name", headName}, {"contexts", std::move(contextList)}}}}));
        } else {
            gr::property_map headParameters{{"name", headName}};
            headParameters[isCase ? "out" : "max_iterations"] = isCase ? static_cast<gr::Size_t>(plan.branches.size()) : gr::Size_t{1U};
            innerBlocks.push_back(gr::pmt::Value(gr::property_map{{"id", plan.headType}, {"parameters", std::move(headParameters)}}));
            for (const auto& [k, branch] : std::views::zip(std::views::iota(0UZ), plan.branches)) {
                const std::string collectionIndex = isCase ? std::format("#{}", k) : std::string{};
                for (const BlockPort& entry : branch.entries) {
                    innerLinks.push_back(linkValue({headName, "out" + collectionIndex}, entry));
                }
                innerLinks.push_back(linkValue(branch.exit, {headName, "next" + collectionIndex}));
            }
            if (isCase) {
                auto taken = memberNames;
                taken.insert(headName);
                const std::string selectorName = unusedName(taken, "selector");
                innerBlocks.push_back(gr::pmt::Value(gr::property_map{{"id", std::string(kSelectorType)}, {"parameters", gr::property_map{{"name", selectorName}, {"signal_type", std::string("Const")}, {"amplitude", 0.f}, {"sample_rate", kSelectorSampleRate}}}}));
                gr::Tensor<gr::pmt::Value> selectLink = linkValue({selectorName, "out"}, {headName, "select"}).value_or(gr::Tensor<gr::pmt::Value>{});
                selectLink.push_back(gr::pmt::Value(gr::Size_t{1U})); // GR4 rounds it up to one page, 1024 values: a changed selector reaches the case after those, not after 65536
                innerLinks.push_back(gr::pmt::Value(std::move(selectLink)));
            }
            exportedPorts.push_back(rowOf({headName, "OUTPUT", "result", "result"}));
        }
        gr::property_map placement{{"folded", plan.folded}}; // in place of its blocks, as a group is: opened inline, its frame makes room
        for (const char* axis : {"x", "y"}) {
            const auto positions = innerBlocks | std::views::transform([axis](const gr::pmt::Value& block) { return gr::getProperty<float>(block.value_or(gr::property_map{}), "parameters", "ui_constraints", axis); }) | std::views::filter([](const auto& position) { return position.has_value(); }) | std::views::transform([](const auto& position) { return *position; }) | std::ranges::to<std::vector>();
            if (!positions.empty()) {
                placement[axis] = std::ranges::min(positions);
            }
        }
        gr::property_map region{
                   {"id", std::string("SUBGRAPH")},
                   {"parameters", gr::property_map{{"name", plan.regionName}, {"ui_constraints", std::move(placement)}}},
                   {"graph", gr::property_map{{"blocks", std::move(innerBlocks)}, {"connections", std::move(innerLinks)}, {"exported_ports", std::move(exportedPorts)}}},
        };
        if (!isLanes) { // lanes run with their parent graph, a loop or case on a device group of its own
            auto parameters              = region.value_or<gr::property_map>("parameters", {});
            parameters["compute_domain"] = std::string("host");
            region["parameters"]         = std::move(parameters);
            region["scheduler"]          = gr::property_map{{"id", std::string(kDeviceGroupType)}};
        }
        outerBlocks.push_back(gr::pmt::Value(std::move(region)));
        if (!plan.source.block.empty()) {
            outerLinks.push_back(linkValue(plan.source, {plan.regionName, "in"}));
        }
        for (const BlockPort& sink : plan.sinks) {
            outerLinks.push_back(linkValue({plan.regionName, resultName}, sink));
        }
        graph["blocks"]      = std::move(outerBlocks);
        graph["connections"] = std::move(outerLinks);
        return {};
    };
    return editGraphOf(flowGraph, plan.memberUniqueName, edit);
}

std::expected<void, std::string> gr::od::withNewRegion(gr::property_map& flowGraph, RegionKind kind, const std::string& memberUniqueName, float x, float y, const std::map<std::string, std::set<std::string>>& knownBlockTypes) {
    const bool isCase                              = kind == RegionKind::Case;
    const auto [headBaseType, headParametrization] = headTypeOf(kind, "float32");
    const std::string        headType              = headBaseType + headParametrization;
    const std::string        passThroughType       = std::format("{}<float32>", kPassThroughType);
    std::vector<std::string> needed{headType, passThroughType};
    if (isCase) {
        needed.emplace_back(kSelectorType);
    }
    for (const std::string& type : needed) {
        if (!isKnownType(knownBlockTypes, type)) {
            if (knownBlockTypes.empty()) {
                return std::unexpected(std::string(kBlockTypesNotLoaded));
            }
            return std::unexpected(std::format("A new {} needs {}, which is not known.", regionNounOf(kind), type));
        }
    }
    RegionPlan plan{.kind = kind, .memberUniqueName = memberUniqueName, .headType = headType, .regionName = {}, .source = {}, .folded = false};
    const auto addBody = [&](gr::property_map& graph) -> std::expected<void, std::string> {
        auto       blocks = listOf(graph, "blocks");
        const auto taken  = blocks | std::views::transform(blockNameOf) | std::ranges::to<std::set>();
        plan.regionName   = unusedName(taken, std::string(regionNounOf(kind)));
        for (const std::size_t branch : std::views::iota(0UZ, isCase ? 2UZ : 1UZ)) {
            const std::string      name = unusedName(taken, isCase ? std::format("branch {}", branch) : std::string("body"));
            const gr::property_map place{{"x", x}, {"y", y + 100.f * static_cast<float>(branch)}};
            blocks.push_back(gr::pmt::Value(gr::property_map{{"id", passThroughType}, {"parameters", gr::property_map{{"name", name}, {"ui_constraints", place}}}}));
            plan.branches.push_back({.members = {name}, .entries = {{name, "in"}}, .exit = {name, "out"}});
        }
        graph["blocks"] = std::move(blocks);
        return {};
    };
    return editGraphOf(flowGraph, memberUniqueName, addBody).and_then([&] { return withRegion(flowGraph, plan); });
}

std::expected<gr::od::RegionRemoval, std::string> gr::od::regionRemovalOf(const UiGraphBlock& region) {
    const UiGraphBlock* head = regionHead(region);
    if (head == nullptr || region.parentBlock == nullptr) {
        return std::unexpected(std::format("'{}' is not a region.", region.blockName));
    }
    for (const auto* ports : {&region._inputPorts, &region._outputPorts}) {
        if (const auto exported = std::ranges::find_if(*ports, [&region](const UiGraphPort& port) { return isExportedFurther(region, port.portName); }); exported != ports->end()) {
            return std::unexpected(std::format("The enclosing group exports '{}' of '{}': unexport it first.", exported->portName, region.blockName));
        }
    }
    for (const auto& member : region.childBlocks) {
        if (member.get() != head && std::ranges::contains(region.parentBlock->childBlocks, member->blockName, &UiGraphBlock::blockName)) {
            return std::unexpected(std::format("'{}' is also a name outside the region: rename one first.", member->blockName));
        }
    }
    std::map<std::size_t, std::vector<BlockPort>> entriesOf;
    std::map<std::size_t, BlockPort>              exitOf;
    std::vector<std::string>                      droppedNames{head->blockName};
    for (const UiGraphEdge& edge : region.childEdges | std::views::filter(isSavedLink)) {
        const UiGraphPort* source = edge.edgeSourcePort;
        const UiGraphPort* sink   = edge.edgeDestinationPort;
        if (source->ownerBlock == head && sink->ownerBlock == head) {
            continue;
        }
        if (sink->ownerBlock == head && sink->portName == "select") {
            const UiGraphBlock& selector     = *source->ownerBlock;
            const auto          linksOfBlock = std::ranges::count_if(region.childEdges | std::views::filter(isSavedLink), [&selector](const UiGraphEdge& other) { return other.edgeSourcePort->ownerBlock == &selector || other.edgeDestinationPort->ownerBlock == &selector; });
            if (isConstantSelector(selector) && linksOfBlock == 1) {
                droppedNames.push_back(selector.blockName);
            }
            continue;
        }
        if (source->ownerBlock == head && source->portName.starts_with("out")) {
            entriesOf[branchIndexOf(*source)].push_back(blockPortOf(*sink));
        } else if (sink->ownerBlock == head && sink->portName.starts_with("next")) {
            exitOf[branchIndexOf(*sink)] = blockPortOf(*source);
        } else if (source->ownerBlock == head || sink->ownerBlock == head) {
            return std::unexpected(std::format("The head's '{}' port is linked: unlink it first.", source->ownerBlock == head ? source->portName : sink->portName));
        }
    }

    RegionRemoval removal{.regionUniqueName = region.blockUniqueName, .droppedNames = std::move(droppedNames)};
    for (const UiGraphEdge& edge : region.parentBlock->childEdges | std::views::filter(isSavedLink)) {
        const bool fromRegion = edge.edgeSourcePort->ownerBlock == &region;
        if (!fromRegion && edge.edgeDestinationPort->ownerBlock != &region) {
            continue;
        }
        const UiGraphPort* member = memberPortOf(fromRegion ? *edge.edgeSourcePort : *edge.edgeDestinationPort);
        if (member == nullptr) {
            return std::unexpected(std::format("A link of '{}' names a port no member exports.", region.blockName));
        }
        const UiGraphBlock* memberBlock  = member->ownerBlock;
        const std::string&  internalName = member->portName;
        if (memberBlock != head) {
            const BlockPort memberPort{memberBlock->blockName, internalName};
            removal.links.emplace_back(fromRegion ? memberPort : blockPortOf(*edge.edgeSourcePort), fromRegion ? blockPortOf(*edge.edgeDestinationPort) : memberPort);
        } else if (!fromRegion && internalName == "in") {
            for (const BlockPort& entry : entriesOf | std::views::values | std::views::join) {
                removal.links.emplace_back(blockPortOf(*edge.edgeSourcePort), entry);
            }
        } else if (fromRegion && internalName == "result" && exitOf.contains(0UZ)) {
            removal.links.emplace_back(exitOf.at(0UZ), blockPortOf(*edge.edgeDestinationPort));
        } else {
            return std::unexpected(std::format("The head's '{}' port is linked outside, and no block of branch 0 can take it over.", internalName));
        }
    }
    return removal;
}

std::expected<void, std::string> gr::od::withoutRegion(gr::property_map& flowGraph, const RegionRemoval& removal) {
    const auto edit = [&removal](gr::property_map& graph) -> std::expected<void, std::string> {
        const auto        outerBlocks = listOf(graph, "blocks");
        const auto        region      = std::ranges::find(outerBlocks, removal.regionUniqueName, uniqueNameOf);
        const std::string regionName  = blockNameOf(*region);
        const auto        inner       = region->value_or(gr::property_map{}).value_or<gr::property_map>("graph", {});
        const auto        isNamed     = [](const std::vector<std::string>& names) { return [&names](const gr::pmt::Value& block) { return std::ranges::contains(names, blockNameOf(block)); }; };
        const auto        touches     = [](const std::vector<std::string>& names) {
            return [&names](const gr::pmt::Value& link) {
                const auto fields = fieldsOf(link);
                return std::ranges::contains(names, textOf(fields, 0UZ)) || std::ranges::contains(names, textOf(fields, 2UZ));
            };
        };
        const std::vector<std::string> regionNames{regionName};
        gr::Tensor<gr::pmt::Value>     blocks;
        gr::Tensor<gr::pmt::Value>     links;
        std::ranges::copy(outerBlocks | std::views::filter(std::not_fn(isNamed(regionNames))), std::back_inserter(blocks));
        std::ranges::copy(listOf(inner, "blocks") | std::views::filter(std::not_fn(isNamed(removal.droppedNames))), std::back_inserter(blocks));
        std::ranges::copy(listOf(graph, "connections") | std::views::filter(std::not_fn(touches(regionNames))), std::back_inserter(links));
        std::ranges::copy(listOf(inner, "connections") | std::views::filter(std::not_fn(touches(removal.droppedNames))), std::back_inserter(links));
        for (const auto& [from, to] : removal.links) {
            links.push_back(linkValue(from, to));
        }
        graph["blocks"]      = std::move(blocks);
        graph["connections"] = std::move(links);
        return {};
    };
    return editGraphOf(flowGraph, removal.regionUniqueName, edit);
}

std::vector<std::vector<const gr::od::UiGraphBlock*>> gr::od::branchesOf(const UiGraphBlock& region) {
    const UiGraphBlock* head = regionHead(region);
    if (head == nullptr || regionKindOf(*head) == RegionKind::Loop) {
        return {};
    }
    std::vector<std::vector<const UiGraphBlock*>> branches;
    for (const UiGraphPort& branchStart : head->_outputPorts | std::views::filter([](const UiGraphPort& port) { return port.subIndex.has_value() && port.portName.starts_with("out#"); })) {
        auto&      branch = branches.emplace_back();
        const auto reach  = [&](const UiGraphPort* from) {
            for (const UiGraphEdge& edge : region.childEdges) {
                const UiGraphBlock* next = edge.edgeDestinationPort == nullptr ? nullptr : edge.edgeDestinationPort->ownerBlock;
                if (edge.edgeSourcePort == from && next != nullptr && next != head && !std::ranges::contains(branch, next)) {
                    branch.push_back(next);
                }
            }
        };
        reach(&branchStart);
        for (std::size_t reached = 0UZ; reached < branch.size(); ++reached) { // the branch grows while it is walked
            for (const UiGraphPort& port : branch[reached]->_outputPorts) {
                reach(&port);
            }
        }
    }
    return branches;
}

std::vector<std::vector<std::size_t>> gr::od::branchStacksOf(const UiGraphBlock& region) {
    const UiGraphBlock* head     = regionHead(region);
    const auto          branches = branchesOf(region);
    const auto          shapeOf  = [&](std::span<const UiGraphBlock* const> branch) {
        const auto               placeOf  = [&](const UiGraphBlock* block) { return block == head ? std::string("head") : std::to_string(std::ranges::distance(branch.begin(), std::ranges::find(branch, block))); };
        const auto               portOf   = [head](const UiGraphPort& port) { return port.ownerBlock == head ? port.portName.substr(0UZ, port.portName.find('#')) : port.portName; }; // out#2 and next#2 lead into branch 2 as out#0 and next#0 into branch 0
        const auto               inBranch = [branch](const UiGraphBlock* block) { return std::ranges::contains(branch, block); };
        std::vector<std::string> parts    = branch | std::views::transform(&UiGraphBlock::blockTypeName) | std::ranges::to<std::vector>();
        for (const UiGraphEdge& edge : region.childEdges) {
            if (edge.edgeSourcePort != nullptr && edge.edgeDestinationPort != nullptr && (inBranch(edge.edgeSourcePort->ownerBlock) || inBranch(edge.edgeDestinationPort->ownerBlock))) {
                parts.push_back(std::format("{}.{}>{}.{}", placeOf(edge.edgeSourcePort->ownerBlock), portOf(*edge.edgeSourcePort), placeOf(edge.edgeDestinationPort->ownerBlock), portOf(*edge.edgeDestinationPort)));
            }
        }
        std::ranges::sort(parts.begin() + static_cast<std::ptrdiff_t>(branch.size()), parts.end());
        return parts;
    };
    const auto                            isPassThrough = [head](std::span<const UiGraphBlock* const> branch) { return regionKindOf(*head) == RegionKind::Case && branch.size() == 1UZ && withoutTemplateArguments(branch.front()->blockTypeName) == kPassThroughType; }; // a case's branch still to be filled: kept in view
    std::vector<std::vector<std::string>> shapes;
    std::vector<std::vector<std::size_t>> stacks;
    for (const auto& [index, branch] : std::views::zip(std::views::iota(0UZ), branches)) {
        const auto shape = shapeOf(branch);
        const auto alike = isPassThrough(branch) ? shapes.end() : std::ranges::find(shapes, shape);
        if (alike == shapes.end()) {
            shapes.push_back(shape);
            stacks.push_back({index});
        } else {
            stacks[static_cast<std::size_t>(alike - shapes.begin())].push_back(index);
        }
    }
    return stacks;
}

gr::od::RegionEdit gr::od::mirroredInStack(const UiGraphBlock& region, RegionEdit edit) {
    if (!edit.addedMembers.empty() || !edit.moved.empty() || !edit.settings.empty() || isUnstacked(region)) {
        return edit;
    }
    const UiGraphBlock*   head     = regionHead(region);
    const auto            branches = branchesOf(region);
    std::set<std::size_t> touched;
    const auto            branchOf = [&](std::string_view name) -> std::optional<std::size_t> {
        for (const auto& [index, branch] : std::views::zip(std::views::iota(0UZ), branches)) {
            if (std::ranges::contains(branch, name, &UiGraphBlock::blockName)) {
                return index;
            }
        }
        return std::nullopt;
    };
    const auto noteEnd = [&](const RegionEnd& end) {
        const bool atHead = head != nullptr && end.block == head->blockName;
        const auto branch = atHead ? end.subIndex : branchOf(end.block);
        if (!end.inside || !branch) {
            return false;
        }
        touched.insert(*branch);
        return true;
    };
    for (const std::string& removed : edit.removedMembers) {
        if (const auto branch = branchOf(removed)) {
            touched.insert(*branch);
        } else {
            return edit;
        }
    }
    for (const RegionEnd& end : edit.unlinkedSinks) {
        if (!noteEnd(end)) {
            return edit;
        }
    }
    for (const auto& [source, sink] : edit.links) {
        if (!noteEnd(source) || !noteEnd(sink)) {
            return edit;
        }
    }
    if (touched.size() != 1UZ) {
        return edit;
    }
    const std::size_t changed = *touched.begin();
    const auto        stacks  = branchStacksOf(region);
    const auto        stack   = std::ranges::find_if(stacks, [changed](const std::vector<std::size_t>& candidate) { return std::ranges::contains(candidate, changed); });
    const RegionEdit  once    = edit;
    for (const std::size_t twin : *stack | std::views::filter([changed](std::size_t other) { return other != changed; })) {
        const auto nameOn = [&](const std::string& name) {
            const auto place = std::ranges::find(branches[changed], name, &UiGraphBlock::blockName);
            return place == branches[changed].end() ? name : branches[twin][static_cast<std::size_t>(place - branches[changed].begin())]->blockName;
        };
        const auto endOn = [&](RegionEnd end) {
            if (head != nullptr && end.block == head->blockName) {
                end.port     = std::format("{}#{}", std::string_view(end.port).substr(0UZ, end.port.find('#')), twin);
                end.subIndex = twin;
            } else {
                end.block = nameOn(end.block);
            }
            return end;
        };
        edit.removedMembers.append_range(once.removedMembers | std::views::transform(nameOn));
        edit.unlinkedSinks.append_range(once.unlinkedSinks | std::views::transform(endOn));
        edit.links.append_range(once.links | std::views::transform([&endOn](const auto& link) { return std::pair{endOn(link.first), endOn(link.second)}; }));
    }
    return edit;
}

std::size_t gr::od::shownBranchOf(const UiGraphBlock& region, std::span<const std::size_t> stack) {
    const auto branches = branchesOf(region);
    const auto isChosen = [&branches](std::size_t branch) { return !branches[branch].empty() && gr::getProperty<bool>(branches[branch].front()->blockSettings, "ui_constraints", kShownTabUiConstraintsKey).value_or(false); };
    if (const auto chosen = std::ranges::find_if(stack, isChosen); chosen != stack.end()) {
        return *chosen;
    }
    const auto selected = constantBranchOf(region);
    return selected && std::ranges::contains(stack, *selected) ? *selected : stack.front();
}

std::vector<gr::od::UiGraphBlock*> gr::od::stackTwinsOf(const UiGraphBlock& member) {
    UiGraphBlock* region = member.parentBlock;
    if (region == nullptr || isUnstacked(*region)) {
        return {};
    }
    const auto branches = branchesOf(*region);
    for (const auto& stack : branchStacksOf(*region)) {
        for (const std::size_t branch : stack) {
            const auto place = std::ranges::find(branches[branch], &member);
            if (place == branches[branch].end()) {
                continue;
            }
            const auto at = static_cast<std::size_t>(place - branches[branch].begin());
            return stack | std::views::filter([branch](std::size_t other) { return other != branch; }) | std::views::transform([&](std::size_t other) { return region->findBlockByUniqueName(branches[other][at]->blockUniqueName); }) | std::ranges::to<std::vector>();
        }
    }
    return {};
}

gr::od::UiGraphPort* gr::od::memberPortOf(const UiGraphPort& regionPort) {
    UiGraphBlock* group   = regionPort.ownerBlock;
    const bool    isInput = regionPort.portDirection == gr::PortDirection::INPUT;
    for (const auto& [memberUniqueName, names] : isInput ? group->exportedInputPorts : group->exportedOutputPorts) {
        const auto    exported = std::ranges::find(names, regionPort.portName, &UiGraphBlock::PortNameMapper::exportedName);
        UiGraphBlock* member   = exported == names.end() ? nullptr : graphOf(*group).findBlockByUniqueName(memberUniqueName);
        if (member == nullptr) {
            continue;
        }
        auto&      memberPorts = isInput ? member->_inputPorts : member->_outputPorts;
        const auto found       = std::ranges::find(memberPorts, exported->internalName, &UiGraphPort::portName);
        if (found != memberPorts.end()) {
            return std::addressof(*found);
        }
    }
    return nullptr;
}

std::vector<std::pair<gr::od::UiGraphPort*, gr::od::UiGraphPort*>> gr::od::regionLinksOf(const UiGraphBlock& region) {
    std::vector<std::pair<UiGraphPort*, UiGraphPort*>> links;
    for (const UiGraphEdge& edge : region.childEdges | std::views::filter(isSavedLink)) {
        links.emplace_back(edge.edgeSourcePort, edge.edgeDestinationPort);
    }
    for (const UiGraphEdge& edge : (region.parentBlock == nullptr ? std::span<const UiGraphEdge>{} : std::span(region.parentBlock->childEdges)) | std::views::filter(isSavedLink)) {
        const auto   ownPort = [&region](UiGraphPort* port) { return port->ownerBlock == &region ? memberPortOf(*port) : port; };
        UiGraphPort* source  = ownPort(edge.edgeSourcePort);
        UiGraphPort* sink    = ownPort(edge.edgeDestinationPort);
        if (source != nullptr && sink != nullptr && (source != edge.edgeSourcePort || sink != edge.edgeDestinationPort)) {
            links.emplace_back(source, sink);
        }
    }
    return links;
}

namespace {
const gr::od::UiGraphBlock* regionOfMember(const gr::od::UiGraphBlock& block) { return block.parentBlock != nullptr && gr::od::regionHead(*block.parentBlock) != nullptr ? block.parentBlock : nullptr; }

gr::od::RegionEnd endOf(const gr::od::UiGraphPort& port, const gr::od::UiGraphBlock& region) { return {.block = port.ownerBlock->blockName, .port = port.portName, .topLevel = port.topLevel, .subIndex = port.subIndex, .inside = port.ownerBlock->parentBlock == &region}; }

struct LinksOfBlock {
    std::vector<std::pair<gr::od::UiGraphPort*, gr::od::UiGraphPort*>> incoming;
    std::vector<std::pair<gr::od::UiGraphPort*, gr::od::UiGraphPort*>> outgoing;
};
LinksOfBlock linksOfBlock(const gr::od::UiGraphBlock& block, std::span<const std::pair<gr::od::UiGraphPort*, gr::od::UiGraphPort*>> links) {
    LinksOfBlock found;
    for (const auto& link : links) {
        if (link.second->ownerBlock == &block) {
            found.incoming.push_back(link);
        } else if (link.first->ownerBlock == &block) {
            found.outgoing.push_back(link);
        }
    }
    return found;
}

// the link that rejoins what `block` linked, when it had one linked input and one linked output; nullopt when nothing is to rejoin
std::expected<std::optional<std::pair<gr::od::RegionEnd, gr::od::RegionEnd>>, std::string> rejoinedAround(const gr::od::UiGraphBlock& block, const LinksOfBlock& links, const gr::od::UiGraphBlock& region) {
    if (links.incoming.empty() || links.outgoing.empty()) {
        return std::nullopt;
    }
    if (links.incoming.size() != 1UZ || links.outgoing.size() != 1UZ) {
        return std::unexpected(std::format("'{}' has {} linked inputs and {} linked outputs: unlink all but one of each first.", block.blockName, links.incoming.size(), links.outgoing.size()));
    }
    const gr::od::UiGraphPort& from = *links.incoming.front().first;
    const gr::od::UiGraphPort& to   = *links.outgoing.front().second;
    if (from.portType != to.portType) {
        return std::unexpected(std::format("'{}' gives {} where '{}' takes {}: its neighbours cannot be joined.", from.ownerBlock->blockName, from.portType, to.ownerBlock->blockName, to.portType));
    }
    const gr::od::UiGraphBlock* head = gr::od::regionHead(region);
    if (from.ownerBlock == head && (to.ownerBlock == head || to.ownerBlock->parentBlock != &region)) { // a lane's only block links its head to outside
        switch (gr::od::regionKindOf(*head)) {
        case gr::od::RegionKind::Loop: return std::unexpected(std::format("'{}' is the loop's only block: remove the loop instead.", block.blockName));
        case gr::od::RegionKind::Case: return std::unexpected(std::format("'{}' is the only block of branch {}: remove the branch from the case's menu instead.", block.blockName, from.subIndex.value_or(0UZ)));
        case gr::od::RegionKind::PerContext: return std::unexpected(std::format("'{}' is the only block of its lane: remove the lane instead.", block.blockName));
        }
    }
    return std::pair{endOf(from, region), endOf(to, region)};
}

bool linksOnlyOutside(bool isLanesHead, std::string_view port) { return port == "in" || (!isLanesHead && port == "result"); }
bool linksOnlyInside(bool isLanesHead, std::string_view port) { return isLanesHead ? port == "out" || port.starts_with("out#") : !linksOnlyOutside(false, port); } // a Demux's `evtIn` and `unmatched` link either way

std::string onlyInsideRefusal(std::string_view block, std::string_view port) { return std::format("'{}' {} links only inside its region.", block, port); }
std::string onlyOutsideRefusal(std::string_view head, std::string_view port) { return std::format("'{}' {} links only outside its region.", head, port); }
std::string feedsItselfRefusal(std::string_view head, std::string_view from, std::string_view to) { return std::format("'{}' cannot feed itself: put a block between {} and {}.", head, from, to); }
std::string throughOutsideRefusal(std::string_view outside, std::string_view region) { return std::format("'{}' would take from '{}' and feed it again: a region cannot run through a block outside it.", outside, region); }

bool isHeadPortOnlyInside(const gr::od::UiGraphPort& port) {
    const gr::od::UiGraphBlock* region = regionOfMember(*port.ownerBlock);
    return region != nullptr && gr::od::regionHead(*region) == port.ownerBlock && linksOnlyInside(gr::od::regionKindOf(*port.ownerBlock) == gr::od::RegionKind::PerContext, port.portName);
}
} // namespace

std::optional<std::string> gr::od::regionLinkRefusal(const UiGraphPort& source, const UiGraphPort& sink) {
    const UiGraphBlock* sourceRegion = regionOfMember(*source.ownerBlock);
    const UiGraphBlock* sinkRegion   = regionOfMember(*sink.ownerBlock);
    if (sourceRegion == nullptr && sinkRegion == nullptr) {
        return std::nullopt;
    }
    if (sourceRegion != nullptr && sinkRegion != nullptr && sourceRegion != sinkRegion) {
        return std::format("'{}' and '{}' are in two regions: link the regions' own ports.", source.ownerBlock->blockName, sink.ownerBlock->blockName);
    }
    const UiGraphBlock& region   = sourceRegion != nullptr ? *sourceRegion : *sinkRegion;
    const bool          crossing = sourceRegion != sinkRegion;
    const UiGraphBlock* head     = regionHead(region);
    for (const UiGraphPort* port : {&source, &sink}) {
        if (crossing && isHeadPortOnlyInside(*port)) {
            return onlyInsideRefusal(port->ownerBlock->blockName, port->portName);
        }
        if (!crossing && port->ownerBlock == head && linksOnlyOutside(regionKindOf(*head) == RegionKind::PerContext, port->portName)) {
            return onlyOutsideRefusal(head->blockName, port->portName);
        }
    }
    if (source.ownerBlock == head && sink.ownerBlock == head) {
        return feedsItselfRefusal(head->blockName, source.portName, sink.portName);
    }
    if (crossing && sinkRegion == nullptr && isExportedFurther(*sink.ownerBlock, sink.portName)) {
        return std::format("'{}' {} is a port of the group: unexport it first.", sink.ownerBlock->blockName, sink.portName);
    }
    if (const auto exported = sinkRegion == nullptr ? std::nullopt : sink.getExportedName(sinkRegion); crossing && exported && isExportedFurther(*sinkRegion, *exported)) {
        return std::format("'{}' {} is a port of the group: unexport it first.", sinkRegion->blockName, *exported);
    }
    const auto reaches = [&edges = region.parentBlock->childEdges](const UiGraphBlock* from, const UiGraphBlock* to) {
        std::vector<const UiGraphBlock*> reached{from};
        for (std::size_t next = 0UZ; next < reached.size(); ++next) {
            for (const UiGraphEdge& edge : edges) {
                const UiGraphBlock* downstream = edge.edgeDestinationPort != nullptr ? edge.edgeDestinationPort->ownerBlock : nullptr;
                if (edge.edgeSourcePort != nullptr && edge.edgeSourcePort->ownerBlock == reached[next] && downstream != nullptr && !std::ranges::contains(reached, downstream)) {
                    reached.push_back(downstream);
                }
            }
        }
        return std::ranges::contains(reached, to);
    };
    const bool          fromOutside = sourceRegion == nullptr;
    const UiGraphBlock* outside     = fromOutside ? source.ownerBlock : sink.ownerBlock;
    if (crossing && (fromOutside ? reaches(&region, outside) : reaches(outside, &region))) {
        return throughOutsideRefusal(outside->blockName, region.blockName);
    }
    return std::nullopt;
}

std::expected<gr::od::RegionEdit, std::string> gr::od::regionLinkOf(const UiGraphPort& source, const UiGraphPort& sink) {
    if (auto refusal = regionLinkRefusal(source, sink)) {
        return std::unexpected(std::move(*refusal));
    }
    const UiGraphBlock* region = regionOfMember(*source.ownerBlock) != nullptr ? regionOfMember(*source.ownerBlock) : regionOfMember(*sink.ownerBlock);
    if (region == nullptr) {
        return std::unexpected("Neither block is in a region.");
    }
    RegionEdit edit{.regionUniqueName = region->blockUniqueName, .links = {{endOf(source, *region), endOf(sink, *region)}}};
    const bool isFedInside  = std::ranges::contains(regionLinksOf(*region), &sink, [](const auto& link) { return static_cast<const UiGraphPort*>(link.second); });
    const bool isFedOutside = std::ranges::contains(region->parentBlock->childEdges, &sink, [](const UiGraphEdge& edge) { return static_cast<const UiGraphPort*>(edge.edgeDestinationPort); });
    if (isFedInside || isFedOutside) {
        edit.unlinkedSinks.push_back(endOf(sink, *region));
    }
    return edit;
}

std::expected<gr::od::RegionEdit, std::string> gr::od::regionMemberRemovalOf(const UiGraphBlock& member) {
    const UiGraphBlock* region = regionOfMember(member);
    if (region == nullptr) {
        return std::unexpected(std::format("'{}' is not in a region.", member.blockName));
    }
    if (regionHead(*region) == &member) {
        return std::unexpected(std::format("'{}' runs the region: remove the region and keep its blocks instead.", member.blockName));
    }
    const auto links       = regionLinksOf(*region);
    const auto memberLinks = linksOfBlock(member, links);
    if (std::ranges::any_of(memberLinks.outgoing, [](const auto& link) { return link.second->portName == "select" && link.second->ownerBlock == regionHead(*link.second->ownerBlock->parentBlock); })) {
        return std::unexpected(std::format("'{}' chooses the case's branch: it stays.", member.blockName));
    }
    const auto rejoined = rejoinedAround(member, memberLinks, *region);
    if (!rejoined) {
        return std::unexpected(rejoined.error());
    }
    RegionEdit edit{.regionUniqueName = region->blockUniqueName, .removedMembers = {member.blockName}};
    if (*rejoined) {
        edit.links.push_back(**rejoined);
    }
    return edit;
}

std::expected<gr::od::RegionEdit, std::string> gr::od::regionMemberReplacementOf(const UiGraphBlock& member, const std::string& type, const gr::property_map& kept, const DeclaredPorts& ports) {
    const UiGraphBlock* region = regionOfMember(member);
    if (region == nullptr) {
        return std::unexpected(std::format("'{}' is not in a region.", member.blockName));
    }
    if (regionHead(*region) == &member) {
        return std::unexpected(std::format("'{}' runs the region: it keeps its type.", member.blockName));
    }
    gr::property_map parameters = kept;
    parameters.insert_or_assign(std::string_view("name"), member.blockName);
    if (member.storedXY) {
        parameters.insert_or_assign(std::string_view("ui_constraints"), gr::property_map{{"x", member.storedXY->x}, {"y", member.storedXY->y}});
    }
    RegionEdit edit{.regionUniqueName = region->blockUniqueName, .removedMembers = {member.blockName}, .addedMembers = {gr::pmt::Value(gr::property_map{{"id", type}, {"parameters", std::move(parameters)}})}};
    const auto hasPort = [](const std::vector<DeclaredPort>& declared, const std::string& name) { return std::ranges::contains(declared, name, &DeclaredPort::name); };
    for (const auto& [source, sink] : regionLinksOf(*region)) {
        const bool fromMember = source->ownerBlock == &member;
        const bool toMember   = sink->ownerBlock == &member;
        const bool keepsPort  = (!fromMember || hasPort(ports.outputs, source->portName)) && (!toMember || hasPort(ports.inputs, sink->portName)); // a port the new type lacks loses its link
        if ((fromMember || toMember) && keepsPort) {
            edit.links.emplace_back(endOf(*source, *region), endOf(*sink, *region));
        }
    }
    return edit;
}

std::expected<gr::od::RegionEdit, std::string> gr::od::regionMoveOutOf(const UiGraphBlock& member, float x, float y) {
    auto edit = regionMemberRemovalOf(member);
    if (!edit) {
        return edit;
    }
    const UiGraphBlock& region = *member.parentBlock;
    if (std::ranges::contains(region.parentBlock->childBlocks, member.blockName, &UiGraphBlock::blockName)) {
        return std::unexpected(std::format("'{}' is also a name outside the region: rename one first.", member.blockName));
    }
    edit->removedMembers.clear();
    edit->moved.push_back({.block = member.blockName, .inside = false, .x = x, .y = y});
    return edit;
}

std::expected<gr::od::RegionEdit, std::string> gr::od::regionMoveInOf(const UiGraphBlock& block, const UiGraphPort& splicedSource, const UiGraphPort& splicedSink, float x, float y) {
    const UiGraphBlock* region = regionOfMember(*splicedSink.ownerBlock);
    if (region == nullptr || regionOfMember(*splicedSource.ownerBlock) != region || block.parentBlock != region->parentBlock) {
        return std::unexpected(std::format("'{}' goes into a link between two blocks of a region beside it.", block.blockName));
    }
    if (block.isUiControl() || isChartTypeName(block.blockTypeName) || isPlotSinkTypeName(block.blockTypeName) || block.isGraph()) {
        return std::unexpected(std::format("'{}' cannot go into a region.", block.blockName));
    }
    const auto isStream = [](const UiGraphPort& port) { return !isEventDataType(port.portType); };
    const auto inputs   = block._inputPorts | std::views::filter(isStream) | std::views::transform([](const UiGraphPort& port) { return &port; }) | std::ranges::to<std::vector>();
    const auto outputs  = block._outputPorts | std::views::filter(isStream) | std::views::transform([](const UiGraphPort& port) { return &port; }) | std::ranges::to<std::vector>();
    if (inputs.size() != 1UZ || outputs.size() != 1UZ) {
        return std::unexpected(std::format("'{}' has {} inputs and {} outputs: a block goes into a region's link with one of each.", block.blockName, inputs.size(), outputs.size()));
    }
    if (inputs.front()->portType != splicedSource.portType || outputs.front()->portType != splicedSink.portType) {
        return std::unexpected(std::format("'{}' takes {} and gives {}, the link carries {}.", block.blockName, inputs.front()->portType, outputs.front()->portType, splicedSource.portType));
    }
    if (std::ranges::contains(region->childBlocks, block.blockName, &UiGraphBlock::blockName)) {
        return std::unexpected(std::format("'{}' is also a name inside the region: rename one first.", block.blockName));
    }
    std::vector<std::pair<UiGraphPort*, UiGraphPort*>> outsideLinks;
    for (const UiGraphEdge& edge : block.parentBlock->childEdges | std::views::filter(isSavedLink)) {
        outsideLinks.emplace_back(edge.edgeSourcePort, edge.edgeDestinationPort);
    }
    const auto rejoined = rejoinedAround(block, linksOfBlock(block, outsideLinks), *region);
    if (!rejoined) {
        return std::unexpected(rejoined.error());
    }
    RegionEdit edit{.regionUniqueName = region->blockUniqueName, .moved = {{.block = block.blockName, .inside = true, .x = x, .y = y}}, .unlinkedSinks = {endOf(splicedSink, *region)}};
    if (*rejoined) {
        edit.links.push_back(**rejoined);
    }
    const RegionEnd blockIn{.block = block.blockName, .port = inputs.front()->portName, .inside = true};
    const RegionEnd blockOut{.block = block.blockName, .port = outputs.front()->portName, .inside = true};
    edit.links.emplace_back(endOf(splicedSource, *region), blockIn);
    edit.links.emplace_back(blockOut, endOf(splicedSink, *region));
    return edit;
}

std::expected<gr::od::RegionEdit, std::string> gr::od::branchAddedOf(const UiGraphBlock& region, const std::map<std::string, std::set<std::string>>& knownBlockTypes, float x, float y) {
    const UiGraphBlock* head = regionHead(region);
    if (head == nullptr || withoutTemplateArguments(head->blockTypeName) != kCaseType) {
        return std::unexpected(std::format("'{}' is not a case.", region.blockName));
    }
    const std::string passThroughType = std::format("{}{}", kPassThroughType, std::string_view(head->blockTypeName).substr(kCaseType.size()));
    if (!isKnownType(knownBlockTypes, passThroughType)) {
        return std::unexpected(std::format("A new branch passes its value on through {}, which is not known.", passThroughType));
    }
    const std::size_t branch = branchesOf(region).size();
    const std::string name   = unusedName(region.childBlocks | std::views::transform(&UiGraphBlock::blockName) | std::ranges::to<std::set>(), std::format("branch {}", branch));
    gr::property_map  constraints{{"x", x}, {"y", y}};
    RegionEdit        edit{.regionUniqueName = region.blockUniqueName};
    edit.addedMembers.push_back(gr::pmt::Value(gr::property_map{{"id", passThroughType}, {"parameters", gr::property_map{{"name", name}, {"ui_constraints", std::move(constraints)}}}}));
    edit.links.emplace_back(RegionEnd{.block = head->blockName, .port = std::format("out#{}", branch), .inside = true}, RegionEnd{.block = name, .port = "in", .inside = true});
    edit.links.emplace_back(RegionEnd{.block = name, .port = "out", .inside = true}, RegionEnd{.block = head->blockName, .port = std::format("next#{}", branch), .inside = true});
    for (const char* portList : {"out", "next"}) {
        edit.settings.push_back({.member = head->blockName, .key = portList, .value = gr::pmt::Value(static_cast<gr::Size_t>(branch + 1UZ))});
    }
    return edit;
}

std::expected<gr::od::LaneCopy, std::string> gr::od::laneAddedOf(const UiGraphBlock& region, std::size_t copiedLane) {
    const UiGraphBlock* head = regionHead(region);
    if (head == nullptr || regionKindOf(*head) != RegionKind::PerContext) {
        return std::unexpected(std::format("'{}' has no lanes per context.", region.blockName));
    }
    const auto branches = branchesOf(region);
    const auto contexts = laneContextsOf(*head);
    if (branches.size() != contexts.size()) {
        return std::unexpected(std::format("'{}' has spare outputs: a lane is added by naming its context in '{}'.", head->blockName, head->blockName));
    }
    const auto start = std::ranges::find(head->_outputPorts, std::format("out#{}", copiedLane), &UiGraphPort::portName);
    if (copiedLane >= branches.size() || branches[copiedLane].empty() || start == head->_outputPorts.end()) {
        return std::unexpected(std::format("'{}' has no lane {} to copy.", region.blockName, copiedLane));
    }
    const std::string& live      = head->liveContext.context;
    const bool         liveIsNew = !live.empty() && gr::context_selector::bestMatch(contexts, live) == contexts.end();
    std::string        context   = live;
    for (char letter = 'A'; !liveIsNew && letter <= 'Z'; ++letter) {
        if (!std::ranges::contains(contexts, std::string(1UZ, letter))) {
            context = std::string(1UZ, letter);
            break;
        }
    }
    if (std::ranges::contains(contexts, context) || context.empty()) {
        return std::unexpected(std::format("'{}' takes every letter as a context: name the next one in '{}'.", region.blockName, head->blockName));
    }
    return LaneCopy{.regionUniqueName = region.blockUniqueName, .copiedMembers = branches[copiedLane] | std::views::transform(&UiGraphBlock::blockName) | std::ranges::to<std::vector>(), .copiedStart = endOf(*start, region), .copiedContext = contexts[copiedLane], .context = std::move(context)};
}

namespace {
gr::od::UiGraphBlock* caseSelectorOf(const gr::od::UiGraphBlock& region) {
    const gr::od::UiGraphBlock* head         = gr::od::regionHead(region);
    const auto                  links        = regionLinksOf(region);
    const auto                  selectorLink = std::ranges::find_if(links, [head](const auto& link) { return link.second->ownerBlock == head && link.second->portName == "select"; });
    return selectorLink == links.end() ? nullptr : selectorLink->first->ownerBlock;
}
} // namespace

std::optional<std::size_t> gr::od::constantBranchOf(const UiGraphBlock& region) {
    const UiGraphBlock* selector   = caseSelectorOf(region);
    const bool          isInside   = selector != nullptr && selector->parentBlock == &region;
    const bool          isConstant = isInside && isConstantSelector(*selector);
    if (!isConstant) {
        return std::nullopt;
    }
    const float     amplitude           = gr::getProperty<float>(selector->blockSettings, "amplitude").value_or(0.f);
    const float     constant            = amplitude + gr::getProperty<float>(selector->blockSettings, "offset").value_or(0.f); // a constant is amplitude + offset
    constexpr float kLargestBranchIndex = 4294967040.f;                                                                        // the largest float below 2^32, which the selector's uint32 output and a 32-bit size_t hold
    return static_cast<std::size_t>(constant >= 0.f ? std::min(constant, kLargestBranchIndex) : 0.f);                          // NaN and negatives choose branch 0
}

std::expected<gr::od::RegionEdit, std::string> gr::od::branchRemovalOf(const UiGraphBlock& region, std::size_t branch) {
    const UiGraphBlock* head     = regionHead(region);
    const auto          branches = branchesOf(region);
    if (head == nullptr || branch >= branches.size()) {
        return std::unexpected(std::format("'{}' has no branch {}.", region.blockName, branch));
    }
    if (branches.size() == 1UZ) {
        return std::unexpected(std::format("'{}' keeps at least one branch: remove the {} instead.", region.blockName, regionNounOf(regionKindOf(*head))));
    }
    RegionEdit edit{.regionUniqueName = region.blockUniqueName};
    for (const UiGraphBlock* member : branches[branch]) {
        const auto inAnotherBranch = [&](const auto& other) { return &other != &branches[branch] && std::ranges::contains(other, member); };
        if (!std::ranges::any_of(branches, inAnotherBranch)) {
            edit.removedMembers.push_back(member->blockName);
        }
    }
    for (const auto& [source, sink] : regionLinksOf(region)) {
        const bool fromBranchStart = source->ownerBlock == head && source->portName.starts_with("out#");
        const bool intoBranchEnd   = sink->ownerBlock == head && sink->portName.starts_with("next#");
        if ((!fromBranchStart && !intoBranchEnd) || std::ranges::contains(edit.removedMembers, (fromBranchStart ? sink : source)->ownerBlock->blockName)) {
            continue;
        }
        const std::size_t k = branchIndexOf(fromBranchStart ? *source : *sink);
        if (k < branch) {
            continue;
        }
        edit.unlinkedSinks.push_back(endOf(*sink, region));
        if (k > branch) {
            RegionEnd renumbered = endOf(fromBranchStart ? *source : *sink, region);
            renumbered.port      = std::format("{}#{}", fromBranchStart ? "out" : "next", k - 1UZ);
            renumbered.subIndex  = k - 1UZ;
            edit.links.emplace_back(fromBranchStart ? renumbered : endOf(*source, region), fromBranchStart ? endOf(*sink, region) : renumbered);
        }
    }
    edit.settings.push_back({.member = head->blockName, .key = "out", .value = gr::pmt::Value(static_cast<gr::Size_t>(branches.size() - 1UZ))});
    if (regionKindOf(*head) == RegionKind::PerContext) {
        const auto contexts = laneContextsOf(*head);
        if (branch >= contexts.size()) {
            edit.settings.push_back({.member = head->blockName, .key = "n_spare_outputs", .value = gr::pmt::Value(static_cast<gr::Size_t>(branches.size() - 1UZ - contexts.size()))});
            return edit;
        }
        gr::Tensor<gr::pmt::Value> kept;
        for (const auto& [k, context] : std::views::zip(std::views::iota(0UZ), contexts)) {
            if (k != branch) {
                kept.push_back(gr::pmt::Value(context));
            }
        }
        edit.settings.push_back({.member = head->blockName, .key = "contexts", .value = gr::pmt::Value(std::move(kept))});
        return edit;
    }
    edit.settings.push_back({.member = head->blockName, .key = "next", .value = gr::pmt::Value(static_cast<gr::Size_t>(branches.size() - 1UZ))});
    const UiGraphBlock* selector = caseSelectorOf(region);
    if (const auto chosen = constantBranchOf(region)) {
        if (*chosen >= branch) {
            const float renumbered = *chosen == branch ? 0.f : static_cast<float>(*chosen - 1UZ);
            const float offset     = gr::getProperty<float>(selector->blockSettings, "offset").value_or(0.f);
            edit.settings.push_back({.member = selector->blockName, .key = "amplitude", .value = gr::pmt::Value(renumbered - offset)});
        }
    } else if (selector != nullptr) {
        return std::unexpected(std::format("'{}' chooses the branch while the graph runs and could choose one that is gone: remove the case, keeping its blocks, instead.", selector->blockName));
    }
    return edit;
}

namespace {
struct FlatEnd {
    std::string    block;
    gr::pmt::Value port;
    bool           inside;
};
struct FlatLink {
    FlatEnd                     from;
    FlatEnd                     to;
    std::vector<gr::pmt::Value> rest; // a link's fields after its ends, its buffer size
};
struct Export {
    std::string block;
    std::string direction; // INPUT or OUTPUT, as a flow-graph file spells it
    std::string port;
    std::string name;
};

std::string portKeyOf(const gr::pmt::Value& port) { // one spelling of a port field, a name, an index or an index pair
    if (const auto name = port.value_or(std::string{}); !name.empty()) {
        return name;
    }
    if (const auto* index = port.get_if<std::int64_t>()) {
        return std::format("#{}", *index);
    }
    const auto pair = fieldsOf(port);
    return pair.size() == 2UZ ? std::format("#{}#{}", pair.data()[0].value_or(std::int64_t{-1}), pair.data()[1].value_or(std::int64_t{-1})) : std::string{"?"};
}

bool isEnd(const FlatEnd& end, const gr::od::RegionEnd& wanted) {
    if (end.inside != wanted.inside || end.block != wanted.block) {
        return false;
    }
    const std::string key = portKeyOf(end.port);
    return key == wanted.port || key == (wanted.subIndex ? std::format("#{}#{}", wanted.topLevel, *wanted.subIndex) : std::format("#{}", wanted.topLevel));
}

FlatEnd flatEndOf(const gr::od::RegionEnd& end) { return {.block = end.block, .port = gr::pmt::Value(end.port), .inside = end.inside}; }

std::string exportedNameFor(std::span<const Export> exports, const std::string& port) {
    const std::string wanted = port.contains('#') ? port.substr(0UZ, port.find('#')) + port.substr(port.find('#') + 1UZ) : port;
    std::string       name   = wanted;
    for (std::size_t n = 2UZ; std::ranges::contains(exports, name, &Export::name); ++n) {
        name = std::format("{}{}", wanted, n);
    }
    return name;
}
} // namespace

std::expected<void, std::string> gr::od::withRegionEdited(gr::property_map& flowGraph, const RegionEdit& edit) {
    const auto rewrite = [&edit](gr::property_map& graph) -> std::expected<void, std::string> {
        auto       blocks      = listOf(graph, "blocks");
        const auto regionIt    = std::ranges::find(blocks, edit.regionUniqueName, uniqueNameOf);
        auto       regionBlock = regionIt->value_or(gr::property_map{});
        const auto regionName  = blockNameOf(*regionIt);
        const auto regionIndex = static_cast<std::size_t>(std::ranges::distance(blocks.begin(), regionIt));
        auto       body        = regionBlock.value_or<gr::property_map>("graph", {});

        std::vector<std::pair<gr::pmt::Value, bool>> flatBlocks; // a block, and whether it is inside
        for (const auto& [index, block] : std::views::zip(std::views::iota(0UZ), blocks)) {
            if (index != regionIndex) {
                flatBlocks.emplace_back(block, false);
            }
        }
        for (const gr::pmt::Value& block : listOf(body, "blocks")) {
            flatBlocks.emplace_back(block, true);
        }
        std::vector<Export> exports;
        for (const gr::pmt::Value& row : listOf(body, "exported_ports")) {
            const auto fields = fieldsOf(row);
            exports.push_back({.block = textOf(fields, 0UZ), .direction = textOf(fields, 1UZ), .port = textOf(fields, 2UZ), .name = textOf(fields, 3UZ)});
        }
        const auto exportNamed = [&exports](const std::string& direction, const std::string& name) { return std::ranges::find_if(exports, [&](const Export& e) { return e.direction == direction && e.name == name; }); };

        std::vector<FlatLink> links;
        const auto            readLinks = [&](const gr::property_map& holder, bool inside) -> std::expected<void, std::string> {
            for (const gr::pmt::Value& row : listOf(holder, "connections")) {
                const auto fields = fieldsOf(row);
                if (fields.size() < 4UZ) {
                    return std::unexpected("A link of the flow graph has fewer than four fields.");
                }
                const FlatEnd from{.block = textOf(fields, 0UZ), .port = fields.data()[1], .inside = inside};
                const FlatEnd to{.block = textOf(fields, 2UZ), .port = fields.data()[3], .inside = inside};
                FlatLink      link{.from = from, .to = to, .rest = std::vector(fields.data() + 4, fields.data() + fields.size())};
                for (auto [end, direction] : {std::pair{&link.from, "OUTPUT"}, std::pair{&link.to, "INPUT"}}) {
                    if (inside || end->block != regionName) {
                        continue;
                    }
                    const auto exported = exportNamed(direction, end->port.value_or(std::string{}));
                    if (exported == exports.end()) {
                        return std::unexpected(std::format("A link of '{}' names a port no member exports.", regionName));
                    }
                    *end = FlatEnd{.block = exported->block, .port = gr::pmt::Value(exported->port), .inside = true};
                }
                links.push_back(std::move(link));
            }
            return {};
        };
        if (auto read = readLinks(graph, false); !read) {
            return read;
        }
        if (auto read = readLinks(body, true); !read) {
            return read;
        }

        const auto touches      = [](const std::string& name, bool inside) { return [&name, inside](const FlatLink& link) { return (link.from.inside == inside && link.from.block == name) || (link.to.inside == inside && link.to.block == name); }; };
        const auto blockIndexOf = [&flatBlocks](const std::string& name, bool inside) { return std::ranges::find_if(flatBlocks, [&](const auto& block) { return block.second == inside && blockNameOf(block.first) == name; }); };
        for (const std::string& name : edit.removedMembers) {
            std::erase_if(links, touches(name, true));
            std::erase_if(flatBlocks, [&](const auto& block) { return block.second && blockNameOf(block.first) == name; });
        }
        for (const RegionEdit::Move& move : edit.moved) {
            const auto found = blockIndexOf(move.block, !move.inside);
            if (found == flatBlocks.end()) {
                return std::unexpected(std::format("'{}' is not {} the region.", move.block, move.inside ? "beside" : "in"));
            }
            if (blockIndexOf(move.block, move.inside) != flatBlocks.end()) {
                return std::unexpected(std::format("'{}' is also a name {} the region: rename one first.", move.block, move.inside ? "inside" : "outside"));
            }
            std::erase_if(links, touches(move.block, !move.inside));
            auto block = found->first.value_or(gr::property_map{});
            editUiConstraintsOf(block, [&move](gr::property_map& constraints) {
                constraints["x"] = move.x;
                constraints["y"] = move.y;
            });
            *found = {gr::pmt::Value(std::move(block)), move.inside};
        }
        for (const gr::pmt::Value& block : edit.addedMembers) {
            flatBlocks.emplace_back(block, true);
        }
        for (const RegionEnd& sink : edit.unlinkedSinks) {
            std::erase_if(links, [&sink](const FlatLink& link) { return isEnd(link.to, sink); });
        }
        for (const auto& [from, to] : edit.links) {
            links.push_back({.from = flatEndOf(from), .to = flatEndOf(to), .rest = {}});
        }
        for (const RegionEdit::Setting& setting : edit.settings) {
            const auto found = blockIndexOf(setting.member, true);
            if (found == flatBlocks.end()) {
                return std::unexpected(std::format("The region holds no '{}'.", setting.member));
            }
            auto block = found->first.value_or(gr::property_map{});
            editParametersOf(block, [&setting](gr::property_map& parameters) { parameters[setting.key] = setting.value; });
            found->first = gr::pmt::Value(std::move(block));
        }

        const auto                                    headIt      = std::ranges::find_if(flatBlocks, [](const auto& block) {
            const std::string type = block.first.value_or(gr::property_map{}).template value_or<std::string>("id", {});
            return block.second && (withoutTemplateArguments(type) == kLoopType || withoutTemplateArguments(type) == kCaseType || isContextDemux(type));
        });
        const std::string                             headName    = headIt == flatBlocks.end() ? std::string{} : blockNameOf(headIt->first);
        const bool                                    isLanesHead = headIt != flatBlocks.end() && isContextDemux(headIt->first.value_or(gr::property_map{}).value_or<std::string>("id", {}));
        std::set<std::pair<std::string, std::string>> fedSinks;
        for (const FlatLink& link : links) {
            for (const FlatEnd* end : {&link.from, &link.to}) {
                if (blockIndexOf(end->block, end->inside) == flatBlocks.end()) {
                    return std::unexpected(std::format("A link names '{}', which the region's graph does not hold.", end->block));
                }
            }
            if (!fedSinks.emplace(std::format("{}{}", link.to.inside ? "in:" : "out:", link.to.block), portKeyOf(link.to.port)).second) {
                return std::unexpected(std::format("'{}' {} would take two values.", link.to.block, portKeyOf(link.to.port)));
            }
            const FlatEnd* insideEnd = link.from.inside ? &link.from : &link.to;
            const bool     crossing  = link.from.inside != link.to.inside;
            if (crossing && insideEnd->block == headName && linksOnlyInside(isLanesHead, portKeyOf(insideEnd->port))) {
                return std::unexpected(onlyInsideRefusal(headName, portKeyOf(insideEnd->port)));
            }
            const bool inside = link.from.inside && link.to.inside;
            for (const FlatEnd* end : {&link.from, &link.to}) {
                if (inside && end->block == headName && linksOnlyOutside(isLanesHead, portKeyOf(end->port))) {
                    return std::unexpected(onlyOutsideRefusal(headName, portKeyOf(end->port)));
                }
            }
            if (inside && link.from.block == headName && link.to.block == headName) {
                return std::unexpected(feedsItselfRefusal(headName, portKeyOf(link.from.port), portKeyOf(link.to.port)));
            }
        }
        std::vector<std::string> fedFromRegion;
        for (const FlatLink& link : links) {
            if (link.from.inside && !link.to.inside && !std::ranges::contains(fedFromRegion, link.to.block)) {
                fedFromRegion.push_back(link.to.block);
            }
        }
        for (std::size_t next = 0UZ; next < fedFromRegion.size(); ++next) {
            for (const FlatLink& link : links) {
                if (!link.from.inside && link.from.block == fedFromRegion[next]) {
                    if (link.to.inside) {
                        return std::unexpected(throughOutsideRefusal(fedFromRegion[next], regionName));
                    }
                    if (!std::ranges::contains(fedFromRegion, link.to.block)) {
                        fedFromRegion.push_back(link.to.block);
                    }
                }
            }
        }

        std::erase_if(exports, [&](const Export& e) {
            const bool gone      = blockIndexOf(e.block, true) == flatBlocks.end();
            const bool fedInside = e.direction == "INPUT" && std::ranges::any_of(links, [&e](const FlatLink& link) { return link.from.inside && link.to.inside && link.to.block == e.block && portKeyOf(link.to.port) == e.port; });
            return gone || fedInside;
        });
        gr::Tensor<gr::pmt::Value> outerLinks;
        gr::Tensor<gr::pmt::Value> innerLinks;
        for (const FlatLink& link : links) {
            FlatEnd from = link.from;
            FlatEnd to   = link.to;
            if (link.from.inside != link.to.inside) {
                FlatEnd&          insideEnd = link.from.inside ? from : to;
                const std::string direction = link.from.inside ? "OUTPUT" : "INPUT";
                const std::string port      = insideEnd.port.value_or(std::string{});
                if (port.empty()) {
                    return std::unexpected(std::format("'{}' is linked across the region's border by port number: link it by name.", insideEnd.block));
                }
                auto exported = std::ranges::find_if(exports, [&](const Export& e) { return e.block == insideEnd.block && e.direction == direction && e.port == port; });
                if (exported == exports.end()) {
                    exports.push_back({.block = insideEnd.block, .direction = direction, .port = port, .name = exportedNameFor(exports, port)});
                    exported = std::prev(exports.end());
                }
                insideEnd = FlatEnd{.block = regionName, .port = gr::pmt::Value(exported->name), .inside = false};
            }
            gr::Tensor<gr::pmt::Value> fields;
            fields.push_back(gr::pmt::Value(from.block));
            fields.push_back(from.port);
            fields.push_back(gr::pmt::Value(to.block));
            fields.push_back(to.port);
            for (const gr::pmt::Value& field : link.rest) {
                fields.push_back(field);
            }
            (from.inside ? innerLinks : outerLinks).push_back(gr::pmt::Value(std::move(fields)));
        }

        for (const gr::pmt::Value& row : listOf(graph, "exported_ports")) {
            const auto fields = fieldsOf(row);
            if (textOf(fields, 0UZ) == regionName && !std::ranges::contains(exports, textOf(fields, 2UZ), &Export::name)) {
                return std::unexpected(std::format("The enclosing group exports '{}' of '{}': unexport it first.", textOf(fields, 2UZ), regionName));
            }
        }
        gr::Tensor<gr::pmt::Value> outerBlocks;
        gr::Tensor<gr::pmt::Value> innerBlocks;
        for (const auto& [block, inside] : flatBlocks) {
            (inside ? innerBlocks : outerBlocks).push_back(block);
        }
        gr::Tensor<gr::pmt::Value> exportRows;
        for (const Export& e : exports) {
            exportRows.push_back(rowOf({e.block, e.direction, e.port, e.name}));
        }
        body["blocks"]         = std::move(innerBlocks);
        body["connections"]    = std::move(innerLinks);
        body["exported_ports"] = std::move(exportRows);
        regionBlock["graph"]   = std::move(body);
        gr::Tensor<gr::pmt::Value> orderedBlocks;
        for (const auto& [index, block] : std::views::zip(std::views::iota(0UZ), outerBlocks)) {
            if (index == regionIndex) {
                orderedBlocks.push_back(gr::pmt::Value(regionBlock));
            }
            orderedBlocks.push_back(block);
        }
        if (regionIndex >= outerBlocks.size()) {
            orderedBlocks.push_back(gr::pmt::Value(std::move(regionBlock)));
        }
        graph["blocks"]      = std::move(orderedBlocks);
        graph["connections"] = std::move(outerLinks);
        return {};
    };
    return editGraphOf(flowGraph, edit.regionUniqueName, rewrite);
}

std::expected<void, std::string> gr::od::withLaneAdded(gr::property_map& flowGraph, const LaneCopy& copy) {
    const auto edit = [&copy](gr::property_map& graph) -> std::expected<void, std::string> {
        auto        blocks      = listOf(graph, "blocks");
        const auto  regionIt    = std::ranges::find(blocks, copy.regionUniqueName, uniqueNameOf);
        auto        regionBlock = regionIt->value_or(gr::property_map{});
        auto        body        = regionBlock.value_or<gr::property_map>("graph", {});
        auto        members     = listOf(body, "blocks");
        auto        links       = listOf(body, "connections");
        auto        exports     = listOf(body, "exported_ports");
        const auto  taken       = members | std::views::transform(blockNameOf) | std::ranges::to<std::set<std::string>>();
        const auto  isCopied    = [&copy](const std::string& name) { return std::ranges::contains(copy.copiedMembers, name); };
        const auto  renamed     = [&copy](const std::string& name) { return laneNameOf(name, copy.copiedContext, copy.context); };
        std::size_t lane        = 0UZ;
        const auto  added       = editLaneContexts(members, blockNameOf(*regionIt), [&](gr::Tensor<gr::pmt::Value>& contexts) -> std::expected<void, std::string> {
            lane = contexts.size();
            contexts.push_back(gr::pmt::Value(copy.context));
            return {};
        }); // before the copies join the members
        if (!added) {
            return added;
        }
        for (const gr::pmt::Value& member : listOf(body, "blocks") | std::views::filter([&](const gr::pmt::Value& value) { return isCopied(blockNameOf(value)); })) {
            if (taken.contains(renamed(blockNameOf(member)))) {
                return std::unexpected(std::format("'{}' is already a name in the region: rename it first.", renamed(blockNameOf(member))));
            }
            auto block = laneBlockOf(member, renamed(blockNameOf(member)), true).value_or(gr::property_map{});
            renameStoredContext(block, copy.copiedContext, copy.context); // the new lane starts with the copied lane's values
            members.push_back(gr::pmt::Value(std::move(block)));
        }
        for (const gr::pmt::Value& link : listOf(body, "connections")) {
            auto       fields     = fieldsOf(link);
            const auto from       = textOf(fields, 0UZ);
            const auto to         = textOf(fields, 2UZ);
            const bool startsLane = isEnd({.block = from, .port = fields.data()[1], .inside = true}, copy.copiedStart) && isCopied(to);
            if (!startsLane && !(isCopied(from) && isCopied(to))) {
                continue;
            }
            fields.data()[0] = gr::pmt::Value(startsLane ? from : renamed(from));
            fields.data()[1] = startsLane ? gr::pmt::Value(std::format("out#{}", lane)) : fields.data()[1];
            fields.data()[2] = gr::pmt::Value(renamed(to));
            links.push_back(gr::pmt::Value(std::move(fields)));
        }
        for (const gr::pmt::Value& row : listOf(body, "exported_ports")) {
            auto fields = fieldsOf(row);
            if (isCopied(textOf(fields, 0UZ)) && textOf(fields, 1UZ) == "OUTPUT") {
                fields.data()[0] = gr::pmt::Value(renamed(textOf(fields, 0UZ)));
                fields.data()[3] = gr::pmt::Value(laneNameOf(textOf(fields, 3UZ), copy.copiedContext, copy.context));
                exports.push_back(gr::pmt::Value(std::move(fields)));
            }
        }
        body["blocks"]         = std::move(members);
        body["connections"]    = std::move(links);
        body["exported_ports"] = std::move(exports);
        regionBlock["graph"]   = std::move(body);
        *regionIt              = gr::pmt::Value(std::move(regionBlock));
        graph["blocks"]        = std::move(blocks);
        return {};
    };
    return editGraphOf(flowGraph, copy.regionUniqueName, edit);
}

std::expected<gr::od::LaneRename, std::string> gr::od::laneRenamedOf(const UiGraphBlock& region, std::size_t lane, const std::string& context) {
    const UiGraphBlock* head = regionHead(region);
    if (head == nullptr || regionKindOf(*head) != RegionKind::PerContext) {
        return std::unexpected(std::format("'{}' is not lanes per context.", region.blockName));
    }
    auto       otherContexts = laneContextsOf(*head);
    const auto branches      = branchesOf(region);
    if (lane >= otherContexts.size() || lane >= branches.size()) { // a context just named in the head's settings has no port yet
        return std::unexpected(std::format("'{}' has no lane {}.", region.blockName, lane));
    }
    const std::string previous = otherContexts[lane];
    otherContexts.erase(otherContexts.begin() + static_cast<std::ptrdiff_t>(lane));
    if (context.empty() || !gr::context_selector::isValid(context)) {
        return std::unexpected(std::format("'{}' is no context name.", context));
    }
    if (std::ranges::contains(otherContexts, context) || gr::context_selector::ambiguousWith(otherContexts, context) != otherContexts.end()) {
        return std::unexpected(std::format("Another lane of '{}' runs '{}', or a context that matches it as well.", region.blockName, context));
    }
    const std::string suffix  = std::format("\u00b7{}", previous);
    const auto        members = branches[lane] | std::views::transform(&UiGraphBlock::blockName) | std::ranges::to<std::vector<std::string>>();
    for (const std::string& member : members | std::views::filter([&suffix](const std::string& name) { return name.ends_with(suffix); })) {
        if (const std::string renamed = laneNameOf(member, previous, context); std::ranges::contains(region.childBlocks, renamed, &UiGraphBlock::blockName)) {
            return std::unexpected(std::format("'{}' is already a name in the region: rename it first.", renamed));
        }
    }
    for (const UiGraphPort& result : region._outputPorts | std::views::filter([&suffix](const UiGraphPort& port) { return port.portName.ends_with(suffix); })) {
        if (isExportedFurther(region, result.portName)) {
            return std::unexpected(std::format("The enclosing group exports '{}' of '{}': unexport it first.", result.portName, region.blockName));
        }
    }
    return LaneRename{.regionUniqueName = region.blockUniqueName, .lane = lane, .members = members, .context = context};
}

std::expected<void, std::string> gr::od::withLaneRenamed(gr::property_map& flowGraph, const LaneRename& rename) {
    const auto& [regionUniqueName, lane, laneMembers, context] = rename;
    const auto edit                                            = [&](gr::property_map& graph) -> std::expected<void, std::string> {
        auto        blocks      = listOf(graph, "blocks");
        const auto  regionIt    = std::ranges::find(blocks, regionUniqueName, uniqueNameOf);
        auto        regionBlock = regionIt->value_or(gr::property_map{});
        auto        body        = regionBlock.value_or<gr::property_map>("graph", {});
        auto        members     = listOf(body, "blocks");
        std::string previous;
        const auto  retitled = editLaneContexts(members, blockNameOf(*regionIt), [&](gr::Tensor<gr::pmt::Value>& contexts) -> std::expected<void, std::string> {
            if (lane >= contexts.size()) {
                return std::unexpected(std::format("'{}' has no lane {}.", blockNameOf(*regionIt), lane));
            }
            previous              = contexts.data()[lane].value_or(std::string{});
            contexts.data()[lane] = gr::pmt::Value(context);
            return {};
        });
        if (!retitled) {
            return retitled;
        }

        const std::string suffix   = std::format("\u00b7{}", previous);
        const auto        isMember = [&laneMembers](const std::string& name) { return std::ranges::contains(laneMembers, name); };
        const auto        renamed  = [&](const std::string& name) { return isMember(name) && name.ends_with(suffix) ? laneNameOf(name, previous, context) : name; };
        for (gr::pmt::Value& member : members) {
            const std::string name = blockNameOf(member);
            if (!isMember(name)) {
                continue;
            }
            auto block = laneBlockOf(member, renamed(name), false).value_or(gr::property_map{});
            renameStoredContext(block, previous, context);
            member = gr::pmt::Value(std::move(block));
        }
        auto links = listOf(body, "connections");
        for (gr::pmt::Value& link : links) {
            auto fields      = fieldsOf(link);
            fields.data()[0] = gr::pmt::Value(renamed(textOf(fields, 0UZ)));
            fields.data()[2] = gr::pmt::Value(renamed(textOf(fields, 2UZ)));
            link             = gr::pmt::Value(std::move(fields));
        }
        const std::string                  regionName = blockNameOf(*regionIt);
        std::map<std::string, std::string> renamedExports; // by the region's port name
        auto                               exports = listOf(body, "exported_ports");
        for (gr::pmt::Value& row : exports) {
            auto              fields   = fieldsOf(row);
            const std::string exporter = textOf(fields, 0UZ);
            fields.data()[0]           = gr::pmt::Value(renamed(exporter));
            if (const std::string port = textOf(fields, 3UZ); isMember(exporter) && port.ends_with(suffix)) {
                renamedExports.emplace(port, laneNameOf(port, previous, context));
                fields.data()[3] = gr::pmt::Value(laneNameOf(port, previous, context));
            }
            row = gr::pmt::Value(std::move(fields));
        }
        body["blocks"]         = std::move(members);
        body["connections"]    = std::move(links);
        body["exported_ports"] = std::move(exports);
        regionBlock["graph"]   = std::move(body);
        *regionIt              = gr::pmt::Value(std::move(regionBlock));
        graph["blocks"]        = std::move(blocks);

        auto outsideLinks = listOf(graph, "connections");
        for (gr::pmt::Value& link : outsideLinks) {
            auto fields = fieldsOf(link);
            for (const std::size_t end : {0UZ, 2UZ}) {
                if (const auto port = renamedExports.find(textOf(fields, end + 1UZ)); textOf(fields, end) == regionName && port != renamedExports.end()) {
                    fields.data()[end + 1UZ] = gr::pmt::Value(port->second);
                }
            }
            link = gr::pmt::Value(std::move(fields));
        }
        graph["connections"] = std::move(outsideLinks);
        return {};
    };
    return editGraphOf(flowGraph, regionUniqueName, edit);
}

std::expected<gr::property_map, std::string> gr::od::copyOf(gr::property_map flowGraph, std::span<const std::string> uniqueNames) {
    if (uniqueNames.empty()) {
        return std::unexpected("Select the blocks to copy first.");
    }
    gr::property_map copied;
    const auto       copy = [&](gr::property_map& graph) -> std::expected<void, std::string> {
        gr::Tensor<gr::pmt::Value> blocks;
        std::set<std::string>      names;
        for (const gr::pmt::Value& block : listOf(graph, "blocks")) {
            if (std::ranges::contains(uniqueNames, uniqueNameOf(block))) {
                blocks.push_back(block);
                names.insert(blockNameOf(block));
            }
        }
        if (blocks.size() != uniqueNames.size()) {
            return std::unexpected("The selected blocks are not all in one graph.");
        }
        gr::Tensor<gr::pmt::Value> links;
        for (const gr::pmt::Value& link : listOf(graph, "connections")) {
            const auto fields = fieldsOf(link);
            if (names.contains(textOf(fields, 0UZ)) && names.contains(textOf(fields, 2UZ))) {
                links.push_back(link);
            }
        }
        copied = gr::property_map{{"blocks", std::move(blocks)}, {"connections", std::move(links)}};
        return {};
    };
    return editGraphOf(flowGraph, uniqueNames.front(), copy).transform([&copied] { return std::move(copied); });
}

std::expected<void, std::string> gr::od::withPasted(gr::property_map& flowGraph, const PastePlace& place, const gr::property_map& copied, const std::map<std::string, std::set<std::string>>& knownBlockTypes) {
    const auto copiedBlocks = listOf(copied, "blocks");
    const auto copiedLinks  = listOf(copied, "connections");
    const auto copiedNames  = copiedBlocks | std::views::transform(blockNameOf) | std::ranges::to<std::set<std::string>>();
    const auto isKnown      = [&knownBlockTypes](this const auto& self, const gr::pmt::Value& value) -> bool {
        const auto        block = value.value_or(gr::property_map{});
        const std::string id    = block.value_or<std::string>("id", {});
        if (id == "SUBGRAPH") {
            return std::ranges::all_of(listOf(block.value_or<gr::property_map>("graph", {}), "blocks"), self);
        }
        return isKnownType(knownBlockTypes, id);
    };
    const auto linksPastedBlocks = [&copiedNames](const gr::pmt::Value& link) {
        const auto fields = fieldsOf(link);
        return fields.size() >= 4UZ && copiedNames.contains(textOf(fields, 0UZ)) && copiedNames.contains(textOf(fields, 2UZ));
    };
    const gr::BlockRegistry::Snapshot registered  = gr::globalBlockRegistry().snapshot();
    const auto                        isUiControl = [&registered](const gr::pmt::Value& block) {
        const gr::module::InstanceEntry* type = registeredType(registered, gr::getProperty<std::string>(block.value_or(gr::property_map{}), "id").value_or(""));
        return type != nullptr && type->facts->drawableCategory == gr::UICategory::Toolbar;
    };
    if (copiedBlocks.empty() || copiedNames.size() != copiedBlocks.size() || copiedNames.contains("")) {
        return std::unexpected("The clipboard holds no blocks to paste, each with a name of its own.");
    }
    if (knownBlockTypes.empty()) {
        return std::unexpected(std::string(kBlockTypesNotLoaded));
    }
    if (!std::ranges::all_of(copiedBlocks, isKnown)) {
        return std::unexpected("The clipboard holds a block type this flow graph does not know.");
    }
    if (!std::ranges::all_of(copiedLinks, linksPastedBlocks)) {
        return std::unexpected("The clipboard links a block it does not hold.");
    }
    if (!place.memberUniqueName.empty() && std::ranges::any_of(copiedBlocks, isUiControl)) {
        return std::unexpected("UI control blocks belong to the top graph only.");
    }

    const auto topOf = [](this const auto& self, const gr::Tensor<gr::pmt::Value>& blocks) -> float {
        float top = std::numeric_limits<float>::infinity();
        for (const gr::pmt::Value& value : blocks) {
            auto block = value.value_or(gr::property_map{});
            editUiConstraintsOf(block, [&top](const gr::property_map& constraints) { top = std::min(top, gr::getProperty<float>(constraints, "y").value_or(top)); });
            top = std::min(top, self(listOf(block.value_or<gr::property_map>("graph", {}), "blocks")));
        }
        return top;
    };
    const auto shifted = [](this const auto& self, gr::property_map block, float dy) -> gr::property_map {
        editUiConstraintsOf(block, [dy](gr::property_map& constraints) {
            if (const auto y = gr::getProperty<float>(constraints, "y")) {
                constraints["y"] = *y + dy;
            }
        });
        if (const auto inner = block.get_if<gr::ValueMapView>("graph")) {
            auto                       graph = inner->owned();
            gr::Tensor<gr::pmt::Value> blocks;
            for (const gr::pmt::Value& value : listOf(graph, "blocks")) {
                blocks.push_back(gr::pmt::Value(self(value.value_or(gr::property_map{}), dy)));
            }
            graph["blocks"] = std::move(blocks);
            block["graph"]  = std::move(graph);
        }
        return block;
    };
    const float copiedTop = topOf(copiedBlocks);
    const float dy        = std::isfinite(copiedTop) ? place.top - copiedTop : 0.f;

    const auto paste = [&](gr::property_map& graph) -> std::expected<void, std::string> {
        auto                               blocks = listOf(graph, "blocks");
        auto                               links  = listOf(graph, "connections");
        auto                               taken  = blocks | std::views::transform(blockNameOf) | std::ranges::to<std::set<std::string>>();
        std::map<std::string, std::string> renamed;
        for (const gr::pmt::Value& copiedBlock : copiedBlocks) {
            auto              block      = shifted(copiedBlock.value_or(gr::property_map{}), dy);
            auto              parameters = block.value_or<gr::property_map>("parameters", {});
            const std::string name       = unusedName(taken, blockNameOf(copiedBlock));
            taken.insert(name);
            renamed[blockNameOf(copiedBlock)] = name;
            if (parameters.contains("name") || !block.contains("scheduler")) {
                parameters["name"]  = name;
                block["parameters"] = std::move(parameters);
            } else {
                auto scheduler              = block.value_or<gr::property_map>("scheduler", {});
                auto schedulerParameters    = scheduler.value_or<gr::property_map>("parameters", {});
                schedulerParameters["name"] = name;
                scheduler["parameters"]     = std::move(schedulerParameters);
                block["scheduler"]          = std::move(scheduler);
            }
            blocks.push_back(gr::pmt::Value(std::move(block)));
        }
        for (const gr::pmt::Value& copiedLink : copiedLinks) {
            auto fields = fieldsOf(copiedLink);
            for (const std::size_t end : {0UZ, 2UZ}) {
                fields.data()[end] = gr::pmt::Value(renamed[textOf(fields, end)]);
            }
            links.push_back(gr::pmt::Value(std::move(fields)));
        }
        graph["blocks"]      = std::move(blocks);
        graph["connections"] = std::move(links);
        return {};
    };
    return editGraphOf(flowGraph, place.memberUniqueName, paste);
}
