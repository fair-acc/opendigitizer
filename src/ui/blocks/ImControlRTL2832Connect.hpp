#ifndef OPENDIGITIZER_UI_BLOCKS_IMCONTROLRTL2832CONNECT_HPP
#define OPENDIGITIZER_UI_BLOCKS_IMCONTROLRTL2832CONNECT_HPP

#include <cstdint>
#include <format>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <string>
#include <utility>

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/sdr/RTL2832Device.hpp>

#include "../components/StyledWidgets.hpp"
#include "ImControl.hpp"

namespace gr::od {

struct ImControlRTL2832Connect : ImControl<ImControlRTL2832Connect> {
    using Description = gr::Doc<R""(@brief RTL-SDR connect button: gives the web build access to the RTL-SDR dongle.
A browser opens a USB device only after the user picks it in its USB chooser, right after a click.
Pressing the button opens the chooser; the RTL2832Source then sets up the picked dongle by itself and starts streaming.
`target_map` only shows in the flowgraph editor which source the button belongs to.
Browsers without WebUSB, cannot open the dongle; the native build opens it by itself, so in both the button stays disabled.)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kAntennaRx, gr::BlockShape::source>;

    enum class Connection : std::uint8_t { Native, NoWebUSB, Idle, Connecting, Connected };

    static constexpr const char* kWifiIcon  = "\u{f1eb}";
    static constexpr const char* kSlashIcon = "\u{f715}";

    const std::string compatible_type_map = "uint32";

    GR_MAKE_REFLECTABLE(ImControlRTL2832Connect, compatible_type_map);

    explicit ImControlRTL2832Connect(gr::property_map initParameters = {}) : ImControl<ImControlRTL2832Connect>(std::move(initParameters)) {}

    gr::work::Status draw(const gr::property_map& config = {}) noexcept {
        auto parsedConfig      = DrawableBlockConfig::fromMap(config);
        parsedConfig.showLabel = false;

#if defined(__EMSCRIPTEN__)
        auto&            usb        = *gr::blocks::common::DeviceRegistry::instance().findAs<gr::blocks::sdr::WebUSBDevice>(gr::blocks::sdr::WebUSBDevice::kId);
        const Connection connection = webConnection(usb);
#else
        const Connection connection = Connection::Native;
#endif
        const std::string   text   = buttonText(connection);
        const ImVec2        glyph  = iconSize();
        const float         button = glyph.x + 2.f * ImGui::GetStyle().FramePadding.x;
        const SizeAndLayout layout = prepareDraw(parsedConfig, button, button, 0.f);

        drawWithLabel(layout, [&](float width) {
            {
                imw::Disabled busy(connection != Connection::Idle);
                if (gr::od::button("##connect", ImVec2(width, 0.f))) {
#if defined(__EMSCRIPTEN__)
                    usb.requestPermission();
#endif
                }
            }
            drawIcon(connection, ImGui::GetItemRectMin() + (ImGui::GetItemRectSize() - glyph) * .5f);
            setItemTooltip("%s", text.c_str());
        });
        return gr::work::Status::OK;
    }

    [[nodiscard]] static ImVec2 iconSize() {
        imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
        return ImGui::CalcTextSize(kWifiIcon);
    }

    static void drawIcon(Connection connection, ImVec2 position) {
        imw::Font   iconFont(LookAndFeel::instance().fontIconsSolid);
        const ImU32 colour   = ImGui::GetColorU32(iconColour(connection));
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddText(position, colour, kWifiIcon);
        if (connection == Connection::Idle || connection == Connection::NoWebUSB) {
            drawList->AddText(position, colour, kSlashIcon);
        }
    }

    [[nodiscard]] static ImVec4 iconColour(Connection connection) {
        using enum Connection;
        const Palette& palette = LookAndFeel::instance().palette();
        switch (connection) {
        case Native:
        case NoWebUSB: return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        case Idle: return palette.status.error;
        case Connecting: return palette.status.warning;
        case Connected: return palette.status.success;
        }
        std::unreachable();
    }

#if defined(__EMSCRIPTEN__)
    [[nodiscard]] static Connection webConnection(const gr::blocks::sdr::WebUSBDevice& usb) {
        if (gr::blocks::sdr::js_rtl_check_usb_api_available() == 0) {
            return Connection::NoWebUSB;
        }
        if (usb.isGranted()) {
            return Connection::Connected;
        }
        return usb.isRequesting() ? Connection::Connecting : Connection::Idle;
    }
#endif

    [[nodiscard]] std::string buttonText(Connection connection) const {
        using enum Connection;
        switch (connection) {
        case Native: return label;
        case NoWebUSB: return std::format("{} needs WebUSB (Chrome)", label);
        case Idle: return std::format("Connect {}", label);
        case Connecting: return std::format("Connecting {}...", label);
        case Connected: return std::format("{} connected", label);
        }
        std::unreachable();
    }
};

} // namespace gr::od

#endif
