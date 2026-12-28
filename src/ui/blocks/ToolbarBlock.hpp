#ifndef OPENDIGITIZER_TOOLBAR_BLOCK_H
#define OPENDIGITIZER_TOOLBAR_BLOCK_H

#include <expected>

#include <format>
#include <optional>

#include <gnuradio-4.0/Block.hpp>

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "../components/StyledWidgets.hpp"
#include "TargetMap.hpp"

namespace gr::od {
namespace toolbar {
[[nodiscard]] inline bool drawItem(const std::string& uniqueName, const std::string& label, const std::string& icon, const std::string& tooltip, auto widget) {
    imw::ChangeStrId id(uniqueName.c_str());
    bool             changed = false;
    if (icon.empty()) {
        changed = widget(label.c_str());
    } else {
        imw::Font font(LookAndFeel::instance().fontIconsSolid);
        changed = widget(icon.c_str());
    }

    (void)tooltip;
    return changed;
}

struct ItemWidths {
    float natural = 0.f;
    float minimum = 0.f;
    float label   = 0.f;
};

inline void publishWidths(const std::string& uniqueName, const ItemWidths& widths) {
    ImGuiStorage* storage = ImGui::GetStateStorage();
    storage->SetFloat(ImGui::GetID((uniqueName + "##toolbarNatural").c_str()), widths.natural);
    storage->SetFloat(ImGui::GetID((uniqueName + "##toolbarMinimum").c_str()), widths.minimum);
    storage->SetFloat(ImGui::GetID((uniqueName + "##toolbarLabel").c_str()), widths.label);
}

[[nodiscard]] inline std::optional<ItemWidths> publishedWidths(const std::string& uniqueName) {
    const ImGuiStorage* storage = ImGui::GetStateStorage();
    const float         natural = storage->GetFloat(ImGui::GetID((uniqueName + "##toolbarNatural").c_str()), -1.f);
    if (natural < 0.f) {
        return std::nullopt;
    }
    return ItemWidths{.natural = natural, .minimum = storage->GetFloat(ImGui::GetID((uniqueName + "##toolbarMinimum").c_str())), .label = storage->GetFloat(ImGui::GetID((uniqueName + "##toolbarLabel").c_str()))};
}

/// an empty `settingsContext` sets the values in use now, whichever context runs
inline void sendSettings(gr::MsgPortOutBuiltin& port, const std::string& targetBlock, gr::property_map settings, std::string_view settingsContext = {}) {
    if (targetBlock.empty()) { // an empty service name would address every block
        return;
    }
    if (settingsContext.empty()) {
        gr::emit<gr::message::Command::Set>(port, std::move(settings), {.endpoint = gr::block::property::kSetting, .serviceName = targetBlock});
        return;
    }
    gr::property_map inContext{{std::pmr::string(gr::tag::kContext.key()), std::string(settingsContext)}, {std::pmr::string(gr::message::key::kParameters), std::move(settings)}};
    gr::emit<gr::message::Command::Set>(port, std::move(inContext), {.endpoint = gr::block::property::kSettingsCtx, .serviceName = targetBlock});
}

/// sets `payload` on every "BlockA,BlockB:setting" entry of `targetMap`; an ill-formed map sends nothing
inline void sendToTargets(gr::MsgPortOutBuiltin& port, std::string_view targetMap, const auto& payload, std::string_view settingsContext = {}) {
    const auto targets = TargetMap::fromString(targetMap);
    if (!targets) {
        return;
    }
    for (const TargetEntry& target : targets->entries()) {
        if (target.isGlob()) {
            continue;
        }
        sendSettings(port, target.blockTarget, gr::property_map{{std::pmr::string(target.propertyName), payload}}, settingsContext);
    }
}
} // namespace toolbar
} // namespace gr::od

#endif
