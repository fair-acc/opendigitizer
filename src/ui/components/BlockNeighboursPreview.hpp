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

/// the visible blocks connected to the ports of `block` in `direction`
[[nodiscard]] std::set<UiGraphBlock*> visibleNeighbourBlocks(const UiGraphModel& model, const UiGraphBlock& block, gr::PortDirection direction);

[[nodiscard]] ImVec2 calculateBlockNeighboursPreviewPreferredSize(const BlockControlsPanelContext& context);
void                 blockNeighboursPreview(BlockControlsPanelContext&, ImVec2 availableSize);

} // namespace gr::od::components

#endif
