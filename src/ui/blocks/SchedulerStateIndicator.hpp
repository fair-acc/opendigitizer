#ifndef OPENDIGITIZER_UI_BLOCKS_SCHEDULERSTATEINDICATOR_HPP
#define OPENDIGITIZER_UI_BLOCKS_SCHEDULERSTATEINDICATOR_HPP

#include <format>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <string>

#include <gnuradio-4.0/Block.hpp>

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "../components/StyledWidgets.hpp"

namespace gr::od {

struct SchedulerStateIndicator : gr::Block<SchedulerStateIndicator, gr::Drawable<gr::UICategory::StatusBar, "ImGui">> {
    using Description = gr::Doc<"status-bar label with the lifecycle state of its scheduler (a block's state follows its scheduler's)">;
    using Icon        = gr::BlockIcon<gr::glyph::kVariable>;

    GR_MAKE_REFLECTABLE(SchedulerStateIndicator);

    gr::work::Result work(std::size_t = std::numeric_limits<std::size_t>::max(), gr::device::DeviceContext& = gr::device::hostBackend()) noexcept { return {0UZ, 0UZ, gr::work::Status::OK}; }

    gr::work::Status draw(const gr::property_map& = {}) noexcept {
        using enum gr::lifecycle::State;
        const gr::lifecycle::State state  = this->state();
        const ImVec4               colour = [state] {
            switch (state) {
            case RUNNING: return LookAndFeel::instance().palette().status.success;
            case REQUESTED_PAUSE:
            case PAUSED: return LookAndFeel::instance().palette().status.warning;
            case ERROR: return LookAndFeel::instance().palette().status.error;
            case IDLE:
            case INITIALISED:
            case REQUESTED_STOP:
            case STOPPED: return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
            }
            return ImGui::GetStyleColorVec4(ImGuiCol_Text);
        }();
        // a selectable, not text: hosts and tests can find the shown state
        const std::string label = std::format("{}###schedulerState", gr::meta::enumName(state).value_or("?"));
        imw::StyleColor   textColour(ImGuiCol_Text, colour);
        std::ignore = selectable(label.c_str(), false, ImGuiSelectableFlags_None, ImVec2(ImGui::CalcTextSize(label.c_str(), nullptr, true).x, 0.f));
        return gr::work::Status::OK;
    }
};

} // namespace gr::od

#endif
