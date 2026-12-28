#ifndef OPENDIGITIZER_UI_BLOCKS_IMCONTROLTOGGLE_HPP
#define OPENDIGITIZER_UI_BLOCKS_IMCONTROLTOGGLE_HPP

#include "ImControl.hpp"
#include <gnuradio-4.0/BlockGlyphs.hpp>

#include "../components/StyledWidgets.hpp"

#include <gnuradio-4.0/Block.hpp>

#include <string>
#include <type_traits>
#include <utility>

namespace gr::od {

struct ImControlToggle : ImControl<ImControlToggle> {
    using Description = gr::Doc<"UI control that edits a boolean and sets it on the block and property determined by target_map, as 1 or 0 on a number">;
    using Icon        = gr::BlockIcon<gr::glyph::kSwitch, gr::BlockShape::source>;

    bool              value               = false;
    const std::string compatible_type_map = "bool";

    GR_MAKE_REFLECTABLE(ImControlToggle, value, compatible_type_map);

    explicit ImControlToggle(gr::property_map initParameters = {}) : ImControl<ImControlToggle>(std::move(initParameters)) {}

    gr::work::Status draw(const gr::property_map& config = {}) noexcept {
        const auto          parsedConfig = DrawableBlockConfig::fromMap(config);
        const float         toggleWidth  = toggleSwitchWidth();
        const SizeAndLayout layout       = prepareDraw(parsedConfig, toggleWidth, toggleWidth, labelWidth());
        loadValueIfConnectionChanged(value, parsedConfig);
        drawWithLabel(layout, [this, &parsedConfig](float) {
            const std::string id = widgetId();
            if (checkbox(id.c_str(), &value)) {
                stageValue(value);
                sendInTypeOf(parsedConfig.firstControlledProperty.value);
            }
        });
        return gr::work::Status::OK;
    }

    /// a number target, such as a gain, gets 1 or 0 in its own type
    void sendInTypeOf(const gr::pmt::Value& target) {
        bool sentAsNumber = false;
        gr::pmt::ValueVisitor([&]<typename T>(const T&) {
            if constexpr (std::is_arithmetic_v<T> && !std::same_as<T, bool>) {
                sendToTargets(static_cast<T>(value));
                sentAsNumber = true;
            }
        }).visit(target);
        if (!sentAsNumber) {
            sendToTargets(value);
        }
    }
};

} // namespace gr::od

#endif
