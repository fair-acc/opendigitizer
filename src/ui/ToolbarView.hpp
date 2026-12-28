#ifndef OPENDIGITIZER_UI_TOOLBARVIEW_HPP
#define OPENDIGITIZER_UI_TOOLBARVIEW_HPP

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <gnuradio-4.0/BlockModel.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include "GraphSession.hpp"
#include "PaneBlocks.hpp"
#include "blocks/ToolbarBlock.hpp"

namespace gr::od {

struct ToolbarSlot {
    std::size_t row       = 0UZ;
    float       width     = 0.f;
    bool        showLabel = true;
};

[[nodiscard]] std::vector<ToolbarSlot> planToolbar(std::span<const toolbar::ItemWidths> items, float rowWidth, float spacing, std::size_t maxRows = 2UZ);

/// `conditions` as a control's `disabled_while` holds them, "Block:flag;!Block:other": whether any of these boolean settings holds, a `!` negating one
[[nodiscard]] bool anyConditionHolds(UiGraphModel& graphModel, std::string_view conditions);

struct ToolbarView {
    PaneBlocks                             _blocks{gr::UICategory::Toolbar};
    std::unordered_map<std::string, float> _fixedWidths;
    std::size_t                            _rows = 1UZ;

    [[nodiscard]] float calculatePreferredHeight(GraphSession& session, bool schedulerControls);
    void                draw(GraphSession& session, bool schedulerControls, const ImRect& region);

    [[nodiscard]] std::vector<std::string> itemKeys(GraphSession& session, bool schedulerControls);
    [[nodiscard]] toolbar::ItemWidths      itemWidths(const std::string& key) const;
};

} // namespace gr::od

#endif
