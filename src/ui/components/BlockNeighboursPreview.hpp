#ifndef OPENDIGITIZER_UI_COMPONENTS_BLOCK_NEIGHBORS_PREVIEW_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_BLOCK_NEIGHBORS_PREVIEW_HPP_

#include <imgui.h>

#include <gnuradio-4.0/Port.hpp>

#include <set>

namespace gr::od {
struct UiGraphModel;
struct UiGraphBlock;
} // namespace gr::od

namespace gr::od::components {

struct BlockControlsPanelContext;

/// @param direction: based on this parameter, the result will be filtered to only contain blocks connected to input ports or blocks connected to output ports
/// @returns the blocks directly connected to a given block (excluding hidden blocks)
[[nodiscard]] std::set<UiGraphBlock*> neighbourBlocks(const UiGraphModel& model, const UiGraphBlock& block, gr::PortDirection direction);

[[nodiscard]] ImVec2 calculateBlockNeighboursPreviewPreferredSize(const BlockControlsPanelContext& context);
void                 blockNeighboursPreview(BlockControlsPanelContext&, ImVec2 availableSize);

} // namespace gr::od::components

#endif
