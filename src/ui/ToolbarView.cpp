#include "ToolbarView.hpp"

#include <algorithm>
#include <ranges>
#include <string_view>

#include "common/Imw.hpp"
#include "common/LookAndFeel.hpp"
#include "components/StyledWidgets.hpp"

namespace gr::od {

bool anyConditionHolds(UiGraphModel& graphModel, std::string_view conditions) {
    return std::ranges::any_of(conditions | std::views::split(';'), [&graphModel](auto&& part) {
        std::string_view condition(part.begin(), part.end());
        const bool       negated = condition.starts_with('!');
        condition.remove_prefix(negated ? 1UZ : 0UZ);
        const std::size_t colon = condition.find(':');
        if (colon == std::string_view::npos) {
            return false;
        }
        const UiGraphBlock* block = graphModel.recursiveFindBlockByName(condition.substr(0UZ, colon)).block;
        const bool          value = block != nullptr && block->blockSettings.value_or<bool>(std::string(condition.substr(colon + 1UZ)), false);
        return value != negated;
    });
}

namespace {

void drawSchedulerControls(GraphSession& session) {
    using enum gr::lifecycle::State;
    if (!session) {
        return;
    }
    const gr::lifecycle::State state  = session.state();
    const auto                 button = [](const char* label, const char* tooltip, bool enabled) {
        imw::Disabled disabled(!enabled);
        bool          pressed    = false;
        const float   buttonSide = ImGui::GetFrameHeight(); // of the text font, like the other toolbar buttons
        {
            imw::Font font(LookAndFeel::instance().fontIconsSolid);
            pressed = gr::od::button(label, ImVec2{buttonSide, buttonSide});
        }
        setItemTooltip("%s", tooltip);
        ImGui::SameLine();
        return pressed;
    };
    if (button("\uf04b###schedulerPlay", "start or resume the flowgraph", state == STOPPED || state == IDLE || state == PAUSED)) {
        session.start();
    }
    if (button("\uf04c###schedulerPause", "pause the flowgraph", state == RUNNING)) {
        session.pause();
    }
    if (button("\uf04d###schedulerStop", "stop the flowgraph", state == RUNNING || state == PAUSED)) {
        session.stop();
    }
}
constexpr inline std::string_view kSchedulerControlsKey = "##schedulerControls";
} // namespace

std::vector<ToolbarSlot> planToolbar(std::span<const toolbar::ItemWidths> items, float rowWidth, float spacing, std::size_t maxRows) {
    const auto minimumOf = [](const toolbar::ItemWidths& item, bool withLabel) { return withLabel ? item.minimum : item.minimum - item.label; };
    const auto naturalOf = [](const toolbar::ItemWidths& item, bool withLabel) { return withLabel ? item.natural : item.natural - item.label; };
    const auto fillRows  = [&](bool withLabel) {
        std::vector<std::size_t> rowOf(items.size());
        std::size_t              row  = 0UZ;
        float                    used = 0.f;
        for (std::size_t i = 0UZ; i < items.size(); ++i) {
            const float width = minimumOf(items[i], withLabel);
            if (i > 0UZ && used + spacing + width > rowWidth) {
                ++row;
                used = width;
            } else {
                used = i == 0UZ ? width : used + spacing + width;
            }
            rowOf[i] = row;
        }
        return rowOf;
    };
    const auto assign = [&](const std::vector<std::size_t>& rowOf, bool withLabel) {
        std::vector<ToolbarSlot> slots(items.size());
        for (std::size_t first = 0UZ; first < items.size();) {
            std::size_t last       = first;
            float       sumMinimum = 0.f;
            float       sumNatural = 0.f;
            for (; last < items.size() && rowOf[last] == rowOf[first]; ++last) {
                sumMinimum += minimumOf(items[last], withLabel);
                sumNatural += naturalOf(items[last], withLabel);
            }
            const float free   = rowWidth - spacing * static_cast<float>(last - first - 1UZ) - sumMinimum;
            const float growth = sumNatural > sumMinimum ? std::clamp(free / (sumNatural - sumMinimum), 0.f, 1.f) : 1.f;
            for (std::size_t i = first; i < last; ++i) {
                const float minimum = minimumOf(items[i], withLabel);
                slots[i]            = {.row = rowOf[i], .width = minimum + growth * (naturalOf(items[i], withLabel) - minimum), .showLabel = withLabel};
            }
            first = last;
        }
        return slots;
    };

    if (items.empty()) {
        return {};
    }
    for (const bool withLabel : {true, false}) {
        if (const auto rowOf = fillRows(withLabel); !rowOf.empty() && rowOf.back() < maxRows) {
            return assign(rowOf, withLabel);
        }
    }
    auto rowOf = fillRows(false);
    std::ranges::for_each(rowOf, [maxRows](std::size_t& row) { row = std::min(row, maxRows - 1UZ); });
    return assign(rowOf, false);
}

std::vector<std::string> ToolbarView::itemKeys(GraphSession& session, bool schedulerControls) {
    std::vector<std::string> keys;
    if (schedulerControls) {
        keys.emplace_back(kSchedulerControlsKey);
    }
    std::ranges::transform(_blocks.of(session), std::back_inserter(keys), [](const auto& block) { return std::string(block->uniqueName()); });
    return keys;
}

toolbar::ItemWidths ToolbarView::itemWidths(const std::string& key) const {
    const float fixed = _fixedWidths.contains(key) ? _fixedWidths.at(key) : 0.f;
    return toolbar::publishedWidths(key).value_or(toolbar::ItemWidths{.natural = fixed, .minimum = fixed, .label = 0.f});
}

float ToolbarView::calculatePreferredHeight(GraphSession& session, bool schedulerControls) { return itemKeys(session, schedulerControls).empty() ? 0.f : LookAndFeel::instance().dashboardStyle.toolbarRowHeight * static_cast<float>(_rows); }

void ToolbarView::draw(GraphSession& session, bool schedulerControls, const ImRect& region) {
    const std::vector<std::string> keys = itemKeys(session, schedulerControls);
    if (keys.empty()) {
        return;
    }
    const auto& blocks = _blocks.of(session);

    ImGui::SetCursorScreenPos(region.Min);
    imw::Child                       toolbar("##Toolbar", region.GetSize(), false, ImGuiWindowFlags_NoScrollbar);
    std::vector<toolbar::ItemWidths> widths;
    std::ranges::transform(keys, std::back_inserter(widths), [this](const std::string& key) { return itemWidths(key); });
    const std::vector<ToolbarSlot> slots = planToolbar(widths, ImGui::GetContentRegionAvail().x - LookAndFeel::instance().dashboardStyle.toolbarLeftPadding, LookAndFeel::instance().dashboardStyle.toolbarItemSpacing);
    _rows                                = slots.empty() ? 1UZ : slots.back().row + 1UZ;

    const ImVec2 origin = ImGui::GetCursorPos();
    for (std::size_t i = 0UZ; i < keys.size(); ++i) {
        if (i == 0UZ || slots[i].row != slots[i - 1UZ].row) {
            ImGui::SetCursorPos(ImVec2(origin.x + LookAndFeel::instance().dashboardStyle.toolbarLeftPadding, origin.y + LookAndFeel::instance().dashboardStyle.toolbarRowHeight * static_cast<float>(slots[i].row)));
        } else {
            ImGui::SameLine(0.f, LookAndFeel::instance().dashboardStyle.toolbarItemSpacing);
        }
        ImGui::BeginGroup();
        if (keys[i] == kSchedulerControlsKey) {
            drawSchedulerControls(session);
        } else {
            DrawableBlockConfig config{.maxWidth = slots[i].width, .showLabel = slots[i].showLabel};
            const UiGraphBlock* uiBlock = session.graphModel.recursiveFindBlockByUniqueName(keys[i]).block;
            if (uiBlock != nullptr) {
                session.graphModel.aggregateAndApplyControlledProperties(config, *uiBlock);
            }
            const bool disabled = uiBlock != nullptr && anyConditionHolds(session.graphModel, uiBlock->blockSettings.value_or<std::string>("disabled_while", std::string{}));
            ImGui::BeginDisabled(disabled);
            std::ignore = blocks[i - (schedulerControls ? 1UZ : 0UZ)]->draw(config.toMap().value_or(gr::property_map{}));
            ImGui::EndDisabled();
        }
        ImGui::EndGroup();
        if (!toolbar::publishedWidths(keys[i])) {
            _fixedWidths[keys[i]] = ImGui::GetItemRectSize().x;
        }
    }

    if (!LookAndFeel::instance().dashboardStyle.background) {
        return; // the page behind it shows through, so it draws no edge of its own
    }
    const ImVec2   pos       = ImGui::GetWindowPos();
    const ImVec2   size      = ImGui::GetWindowSize();
    const uint32_t lineColor = ImGui::ColorConvertFloat4ToU32(LookAndFeel::instance().palette().window.toolbarLine);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x, pos.y + size.y - 1.f), ImVec2(pos.x + size.x, pos.y + size.y - 1.f), lineColor);
}

} // namespace gr::od
