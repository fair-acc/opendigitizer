#ifndef OPENDIGITIZER_UI_BLOCKS_IMCONTROLTEXT_HPP
#define OPENDIGITIZER_UI_BLOCKS_IMCONTROLTEXT_HPP

#include "ImControl.hpp"
#include <gnuradio-4.0/BlockGlyphs.hpp>

#include <gnuradio-4.0/Block.hpp>

#include <misc/cpp/imgui_stdlib.h>

#include <string>
#include <utility>

namespace gr::od {

struct ImControlText : ImControl<ImControlText> {
    using Description = gr::Doc<"UI control that edits a string and sets it on the block settings determined by target_map">;
    using Icon        = gr::BlockIcon<gr::glyph::kVariable, gr::BlockShape::source>;

    std::string       value;
    const std::string compatible_type_map = "string";

    GR_MAKE_REFLECTABLE(ImControlText, value, compatible_type_map);

    explicit ImControlText(gr::property_map initParameters = {}) : ImControl<ImControlText>(std::move(initParameters)) {}

    gr::work::Status draw(const gr::property_map& config = {}) noexcept {
        const auto          parsedConfig = DrawableBlockConfig::fromMap(config);
        const SizeAndLayout layout       = prepareDraw(parsedConfig, LookAndFeel::instance().dashboardStyle.toolbarControlInputWidth, LookAndFeel::instance().dashboardStyle.toolbarControlMinimumWidth, labelWidth());
        loadValueIfConnectionChanged(value, parsedConfig);
        drawWithLabel(layout, [this](float width) {
            const std::string id = widgetId();
            ImGui::SetNextItemWidth(width);
            const bool entered = ImGui::InputText(id.c_str(), &value, ImGuiInputTextFlags_EnterReturnsTrue);
            if (entered || ImGui::IsItemDeactivatedAfterEdit()) { // the target follows the entered text, not every keystroke
                commitValue(value);
            }
        });
        return gr::work::Status::OK;
    }
};

} // namespace gr::od

#endif
