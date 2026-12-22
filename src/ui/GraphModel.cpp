#include "GraphModel.hpp"

#include "components/ImGuiNotify.hpp"

#include <gnuradio-4.0/meta/utils.hpp>

#include <gnuradio-4.0/Logger.hpp>
#include <gnuradio-4.0/PmtTypeHelpers.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/YamlPmt.hpp>
#include <gnuradio-4.0/formatter/ValueFormatter.hpp>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <random>
#include <ranges>
#include <set>
#include <span>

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
constexpr std::size_t kMaxPortCollectionSize = 1024UZ;

[[nodiscard]] bool isHiddenByIssuedGraphPreview(const gr::property_map& parameters, const std::set<std::uint64_t>& issuedGraphPreviewIds) {
    const auto previewId = gr::getProperty<std::uint64_t>(parameters, "ui_constraints", kGraphPreviewIdUiConstraintsKey);
    return previewId && issuedGraphPreviewIds.contains(*previewId) && gr::getProperty<bool>(parameters, "ui_constraints", kHiddenBlockUiConstraintsKey).value_or(false);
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
    assert(blockCategory == "ScheduledBlockGroup");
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
    if (blockCategory == "NormalBlock") {
        return;
    }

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

    if (keyToUpdate == "name" && updatedValue.is_string() && updatedValue.value_or(std::string_view{}) != blockName) {
        const std::string validName = sanitizeUserInputtedName(updatedValue.value_or(std::string_view{}));
        updatedValue                = ownerGraph->nameRegistry.ensureNameIsUnique(validName);
    }

    ownerGraph->send(gr::message::Command::Set, blockUniqueName, gr::block::property::kSetting, {{std::pmr::string(keyToUpdate), std::move(updatedValue)}});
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
    }

    updateFieldFrom(blockTypeName, blockData, blockTypeName, "type_name"s);
    if (blockTypeName.empty() && scheduler) {
        updateFieldFrom(blockTypeName, *scheduler, {}, gr::serialization_fields::kBlockId);
    }
    if (blockTypeName.empty()) {
        updateFieldFrom(blockTypeName, blockData, {}, gr::serialization_fields::kBlockId);
    }

    // the meta information holds the exported ports
    if (auto metaInformation = gr::getProperty<gr::property_map>(blockData, gr::serialization_fields::kBlockMetaInformation); metaInformation.has_value()) {

        blockMetaInformation   = *metaInformation;
        auto readExportedPorts = [this](auto& destination, const std::string& key) {
            auto it = blockMetaInformation.find(key);
            if (it == blockMetaInformation.end()) {
                return;
            }

            destination.clear();
            auto map = it->second.get_if<gr::property_map>();
            if (!map) {
                return;
            }

            for (const auto& [subBlockName, portMappingsValue] : *map) {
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

        readExportedPorts(exportedInputPorts, "exportedInputPorts"s);
        readExportedPorts(exportedOutputPorts, "exportedOutputPorts"s);
    }

    blockSettings.erase(std::pmr::string(gr::serialization_fields::kBlockUniqueName));
    updateBlockSettingsMetaInformation();

    updateFieldFrom(blockCategory, blockData, blockCategory, "block_category"s);

    if (const auto icon = gr::getProperty<gr::property_map>(blockData, "icon"s)) {
        const auto inertSvgOf = [this, &icon](const std::string& key) {
            std::string svg = gr::getProperty<std::string>(*icon, key).value_or(std::string{});
            if (!gr::isInertSvg(svg)) {
                gr::log::warning("the icon {} of block {} is not an inert SVG of at most {} bytes: not shown", key, blockUniqueName, gr::kMaxIconSvgBytes);
                return std::string{};
            }
            return svg;
        };
        iconGlyphSvg   = inertSvgOf("glyph"s);
        iconOutlineSvg = inertSvgOf("outline"s);
        iconShape      = gr::meta::parseEnum<gr::BlockShape>(gr::getProperty<std::string>(*icon, "shape"s).value_or(std::string{})).value_or(gr::BlockShape::rectangle);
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

void UiGraphBlock::addContext(const ContextTime& contextTime) { ownerGraph->send(gr::message::Command::Set, blockUniqueName, gr::block::property::kSettingsCtx, {{"gr:context", contextTime.context}, {"gr:ctx_time", contextTime.time}}, "add"); }

void UiGraphBlock::removeContext(const ContextTime& contextTime) { ownerGraph->send(gr::message::Command::Disconnect, blockUniqueName, gr::block::property::kSettingsCtx, {{"gr:context", contextTime.context}, {"gr:ctx_time", contextTime.time}}, "rm"); }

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
    const auto findMeta = [this](std::string_view key, std::string_view attr) -> std::optional<gr::pmt::Value> {
        const auto it = blockMetaInformation.find(std::format("{}::{}", key, attr));
        if (it == blockMetaInformation.end()) {
            return std::nullopt;
        }
        return gr::pmt::Value(it->second);
    };

    blockSettingsMetaInformation.clear();

    for (const auto& [settingKey, _] : blockSettings) {
        std::string description{settingKey};
        std::string unit;
        bool        isVisible = false;

        if (const auto v = findMeta(settingKey, "description"); v && v->is_string()) {
            description = v->value_or(std::string{});
        }
        if (const auto v = findMeta(settingKey, "unit"); v && v->is_string()) {
            unit = v->value_or(std::string{});
        }
        if (const auto v = findMeta(settingKey, "visible")) {
            if (const auto* b = v->get_if<bool>()) {
                isVisible = *b;
            }
        }

        const auto extractDouble = [&](std::string_view attr) -> std::optional<double> {
            std::optional<double> result;
            if (const auto v = findMeta(settingKey, attr)) {
                gr::pmt::ValueVisitor([&result]<typename T>(const T& number) {
                    if constexpr (std::is_arithmetic_v<T> && !std::same_as<T, bool>) {
                        result = static_cast<double>(number);
                    }
                }).visit(*v);
            }
            return result;
        };
        std::optional<double> minVal = extractDouble("min");
        std::optional<double> maxVal = extractDouble("max");

        std::vector<std::string> enumValues;
        if (const auto v = findMeta(settingKey, "enum_values")) {
            if (const auto tensor = v->get_if<gr::TensorView<gr::pmt::Value>>()) {
                for (const auto& elem : *tensor) {
                    if (auto sv = elem.value_or(std::string_view{}); sv.data() != nullptr) {
                        enumValues.emplace_back(sv);
                    }
                }
            }
        }

        blockSettingsMetaInformation.insert_or_assign(std::string(settingKey), SettingsMetaInformation{.unit = std::move(unit), .description = std::move(description), .isVisible = isVisible, .minValue = minVal, .maxValue = maxVal, .enumValues = std::move(enumValues)});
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

void UiGraphModel::saveBlockPositions(gr::property_map& graphData) {
    const auto blocksView = graphData.get_if<gr::TensorView<gr::pmt::Value>>("blocks");
    if (!blocksView) {
        return;
    }
    auto blocks = blocksView->owned();
    for (auto& blockValue : blocks) {
        if (!blockValue.is_map()) {
            continue;
        }
        auto       block    = blockValue.value_or(gr::property_map{});
        const auto found    = recursiveFindBlockByUniqueName(block.value_or<std::string>("unique_name", {}));
        const auto position = found ? found.block->storedXY : std::nullopt;
        if (position && std::isfinite(position->x) && std::isfinite(position->y)) {
            const auto scheduler         = block.get_if<gr::ValueMapView>("scheduler");
            auto       settings          = scheduler ? scheduler->owned() : block;
            auto       parameters        = settings.value_or<gr::property_map>("parameters", {});
            auto       constraints       = parameters.value_or<gr::property_map>("ui_constraints", {});
            constraints["x"]             = position->x;
            constraints["y"]             = position->y;
            parameters["ui_constraints"] = std::move(constraints);
            settings["parameters"]       = std::move(parameters);
            if (scheduler) {
                block["scheduler"] = std::move(settings);
            } else {
                block = std::move(settings);
            }
        }
        if (const auto nestedGraphView = block.get_if<gr::ValueMapView>("graph")) {
            auto nestedGraph = nestedGraphView->owned();
            saveBlockPositions(nestedGraph);
            block["graph"] = std::move(nestedGraph);
        }
        blockValue = std::move(block);
    }
    graphData["blocks"] = std::move(blocks);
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

bool UiGraphBlock::isUiControl() const {
    using namespace std::string_view_literals;
    const auto drawable = blockMetaInformation.get_if<gr::property_map_view>("Drawable"sv);
    if (!drawable) {
        return false;
    }
    const auto category = drawable->get_if<std::string_view>("Category"sv);
    return category && *category == "Toolbar"sv;
}

bool UiGraphBlock::isViewOnlyUiControl() const { return blockMetaInformation.find_value(std::string("viewonly_ui_control"), std::pmr::get_default_resource()).value_or(gr::pmt::Value{}).value_or(false); }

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

    const auto payload = gr::message::data(message);
    if (!payload) {
        const auto& text = payload.error().message;
        if (gr::message::cmd(message) == gr::message::Command::Notify && isRepeatedError(message, text, std::chrono::steady_clock::now())) {
            gr::log::error("Received an error: {}", text);
        } else {
            components::Notification::error(std::format("Received an error: {}\n", text));
        }
        return false;
    }
    const gr::property_map data(*payload);
    const std::string_view endpoint = gr::message::endpoint(message);
    const std::string      serviceName(gr::message::serviceName(message));
    const std::string_view clientRequestID = gr::message::clientRequestID(message);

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

    // no message processing before the initial graph contents
    if (rootBlock.blockUniqueName.empty()) {
        if (endpoint == scheduler::kSchedulerInspected) {
            assert(gr::getProperty<std::string>(data, "block_category").value_or(std::string{}) == "ScheduledBlockGroup");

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
        if (targetBlock.block->updatePorts(data) && targetBlock.parentGraph) {
            // the scheduler's ports were just rebuilt: the parent's edges may point into the replaced port collections
            targetBlock.parentGraph->graphResolveEdgePortPointersAndRemoveIfInvalid();
        }
        targetBlock.block->blockCategoryInfo = UiGraphBlock::SchedulerBlockInfo{.childrenLoaded = true};
        requestedFullUpdate                  = false;

    } else if (endpoint == graph::kGraphInspected) {
        targetBlock.block->setBlockData(data);

    } else if (endpoint == graph::kRegistryBlockTypes) {
        updateKnownTypeMap(knownBlockTypes, data);

    } else if (endpoint == graph::kRegistrySchedulerTypes) {
        updateKnownTypeMap(knownSchedulerTypes, data);
        knownSchedulerTypes["gr::Graph"] = {"<>"};

    } else if (endpoint == "LifecycleState") {
        auto valueIt = data.find(std::string_view(gr::message::key::kState));
        if (valueIt != data.end() && valueIt->second.value_or(std::string()) == "RUNNING") {
            gr::log::debug("lifecycle state changed to RUNNING, requesting an update");
            requestFullUpdate();
            requestAvailableBlocksTypesUpdate();
        }

    } else if (endpoint == block::kActiveContext) {
        withBlock(serviceName, "requested an unknown block's context change", [&data](UiGraphBlock& block) {
            block.activeContext = UiGraphBlock::ContextTime{
                .context = data.find_value("gr:context").value_or(gr::pmt::Value{}).value_or(std::string()),
                .time    = data.find_value("gr:ctx_time").value_or(gr::pmt::Value{}).value_or(std::uint64_t{0}),
            };
        });

    } else if (endpoint == block::kSettingsContexts) {
        if (clientRequestID == "all") {
            withBlock(serviceName, "requested an unknown block's known contexts change", [&data](UiGraphBlock& block) {
                const gr::pmt::Value contextsPmt = data.find_value(gr::message::key::kContexts).value_or(gr::pmt::Value{});
                const gr::pmt::Value timesPmt    = data.find_value(gr::message::key::kTimes).value_or(gr::pmt::Value{});
                const auto           contexts    = contextsPmt.value_or(gr::Tensor<gr::pmt::Value>{});
                const auto           times       = timesPmt.value_or(gr::Tensor<gr::pmt::Value>{});
                block.contexts.clear();
                for (std::size_t i = 0UZ; i < std::min(contexts.size(), times.size()); ++i) {
                    block.contexts.push_back({.context = contexts[i].value_or(std::string()), .time = times[i].value_or(std::uint64_t{0})});
                }
            });
        }
    } else if (endpoint == block::kSettingsCtx) {
        if (clientRequestID == "add" || clientRequestID == "rm") {
            withBlock(serviceName, "requested an unknown block's add/remove context", [](UiGraphBlock& block) {
                block.getAllContexts();
                block.getActiveContext();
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
            saveBlockPositions(*graphData);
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

void UiGraphModel::onTopologyChanged() {
    ++topologyGeneration;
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
    if (const auto name = data.find("name"); name != data.end() && name->second.is_string()) {
        setBlockName(name->second.value_or(std::string()));
    }
    if (keysChanged) {
        updateBlockSettingsMetaInformation();
    }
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

std::unique_ptr<UiGraphBlock> UiGraphModel::makeGraphBlock(UiGraphBlock* parent, const gr::property_map& blockData, const std::string& ownerSchedulerUniqueName, const std::string& ownerGraphUniqueName) {
    auto newBlock = std::make_unique<UiGraphBlock>(/*owner*/ this, /*parentBlock*/ parent);
    updateFieldFrom(newBlock->blockUniqueName, blockData, {}, gr::serialization_fields::kBlockUniqueName);
    updateFieldFrom(newBlock->blockCategory, blockData, {}, gr::serialization_fields::kBlockCategory);

    if (newBlock->blockCategory == "TransparentBlockGroup") {
        newBlock->blockCategoryInfo = UiGraphBlock::GraphBlockInfo{//
            .ownerSchedulerUniqueName = ownerSchedulerUniqueName};

    } else if (newBlock->blockCategory == "ScheduledBlockGroup") {
        newBlock->blockCategoryInfo = UiGraphBlock::SchedulerBlockInfo{};

    } else {
        newBlock->blockCategoryInfo = UiGraphBlock::NormalBlockInfo{//
            .ownerGraphUniqueName     = ownerGraphUniqueName,       //
            .ownerSchedulerUniqueName = ownerSchedulerUniqueName};
    }

    newBlock->setBlockData(blockData);

    return newBlock;
}

bool UiGraphModel::blockInTree(const UiGraphBlock& block, const UiGraphBlock& tree) const { return blockInTree(block, tree, UiGraphPort::Role::Source) || blockInTree(block, tree, UiGraphPort::Role::Destination); }

bool UiGraphModel::blockInTree(const UiGraphBlock& block, const UiGraphBlock& tree, UiGraphPort::Role direction) const {
    if (!block.parentBlock) {
        return false;
    }

    if (&block == &tree) {
        return true;
    }

    const UiGraphPort::Role role1 = direction == UiGraphPort::Role::Source ? UiGraphPort::Role::Destination : UiGraphPort::Role::Source;
    const UiGraphPort::Role role2 = direction;

    auto edges = block.parentBlock->childEdges | std::views::filter([&](const auto& edge) { return edge.getBlock(role1) == &tree; });
    for (auto edge : edges) {
        auto neighbourBlock = edge.getBlock(role2);
        if (neighbourBlock && blockInTree(block, *neighbourBlock, direction)) {
            return true;
        }
    }

    return false;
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
