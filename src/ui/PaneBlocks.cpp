#include "PaneBlocks.hpp"

#include <algorithm>
#include <string>

#include <gnuradio-4.0/Logger.hpp>

namespace gr::od {

namespace {
constexpr inline std::string_view kToolkit = "ImGui";

/// the module of a live block stays attached, so its type's facts outlive the snapshot
const gr::module::TypeFacts* factsOf(const gr::BlockModel& block) {
    const gr::BlockRegistry::Snapshot registered = gr::globalBlockRegistry().snapshot();
    const gr::module::InstanceEntry*  type       = registered.entry(block.typeName(), gr::BlockRegistry::EntryKind::block);
    return type != nullptr ? type->facts : nullptr;
}
} // namespace

const std::vector<std::shared_ptr<gr::BlockModel>>& PaneBlocks::of(const GraphSession& session) {
    const std::uint64_t topologyGeneration = session.graphModel.topologyGeneration;
    if ((_session == std::addressof(session) && _topologyGeneration == topologyGeneration) || session.isExchangingGraph()) {
        return _blocks; // the graph may be swapped while a .grc is set
    }
    _session            = std::addressof(session);
    _topologyGeneration = topologyGeneration;
    _blocks.clear();
    if (!session) {
        return _blocks;
    }

    for (const auto& block : session.graph().blocks()) {
        const gr::module::TypeFacts* facts = factsOf(*block);
        if (facts == nullptr || facts->drawableCategory != _category) {
            continue;
        }
        if (const std::string_view toolkit = facts->drawableToolkit; toolkit != kToolkit) {
            gr::log::warning("{} block '{}' is drawn with toolkit '{}', not '{}': not shown", gr::meta::enumName(_category).value_or(""), block->uniqueName(), toolkit, kToolkit);
            continue;
        }
        _blocks.push_back(block);
    }
    return _blocks;
}

std::shared_ptr<gr::BlockModel> findDrawableBlock(const GraphSession& session, gr::UICategory category, std::string_view uniqueName) {
    if (!session || session.isExchangingGraph()) {
        return nullptr;
    }
    const auto blocks = session.graph().blocks();
    const auto found  = std::ranges::find_if(blocks, [uniqueName](const auto& block) { return block->uniqueName() == uniqueName; });
    if (found == blocks.end()) {
        return nullptr;
    }
    const gr::module::TypeFacts* facts = factsOf(**found);
    return facts != nullptr && facts->drawableCategory == category && facts->drawableToolkit == kToolkit ? *found : nullptr;
}

} // namespace gr::od
