#include "App.hpp"
#include "ImGuiTestApp.hpp"
#include "StandaloneUiControl.hpp"
#include "TestDashboardRunner.hpp"
#include "TestPropertySetterButton.hpp"
#include "UiControlCompatibilityTarget.hpp"

#include <boost/ut.hpp>

#include <gnuradio-4.0/BlockRegistry.hpp>

#include <Dashboard.hpp>
#include <ToolbarView.hpp>
#include <blocks/ImControlChoice.hpp>
#include <blocks/ImControlColor.hpp>
#include <blocks/ImControlText.hpp>
#include <blocks/ImControlToggle.hpp>
#include <blocks/ImControlTrigger.hpp>
#include <blocks/ImPropertyReadout.hpp>
#include <blocks/PianoControl.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

using namespace gr::od;

CMRC_DECLARE(ui_test_assets);

using namespace boost;
using namespace boost::ut;
using namespace test;

namespace {
constexpr ImVec2 kDashboardWindowPos{40.f, 80.f};
constexpr ImVec2 kUiControlWindowPos{40.f, 240.f};
constexpr ImVec2 kWindowSize{900.f, 120.f};
constexpr ImVec2 kPianoWindowPos{40.f, 400.f};
constexpr ImVec2 kPianoWindowSize{900.f, 240.f};

struct TestState : TestDashboardRunner {
    ToolbarView                                           view;
    std::unique_ptr<StandaloneControl<ImControlToggle>>   toggle;
    std::unique_ptr<StandaloneControl<ImControlToggle>>   gainToggle;
    std::unique_ptr<StandaloneControl<ImControlTrigger>>  trigger;
    std::unique_ptr<StandaloneControl<ImControlText>>     text;
    std::unique_ptr<StandaloneControl<ImControlChoice>>   choice;
    std::unique_ptr<StandaloneControl<ImPropertyReadout>> readout;
    std::unique_ptr<StandaloneControl<PianoControl>>      piano;
    std::unique_ptr<StandaloneControl<PianoControl>>      pianoWithoutGenerator;
    bool                                                  showLabels                        = true;
    bool                                                  includeControlledPropertyInConfig = true;
};

TestState* gState = nullptr;

template<typename T>
std::size_t countMatchingSettingsMessages(const std::vector<gr::Message>& messages, std::string_view target, const std::string& key, const T& expected) {
    return static_cast<std::size_t>(std::ranges::count_if(messages, [&](const gr::Message& message) {
        const auto data = gr::message::data(message);
        if (gr::message::cmd(message) != gr::message::Command::Set || gr::message::serviceName(message) != target || gr::message::endpoint(message) != gr::block::property::kSetting || !data) {
            return false;
        }
        const gr::pmt::Value value = data->find_value(key).value_or(gr::pmt::Value{});
        if constexpr (std::is_same_v<T, std::string>) {
            return value.value_or(std::string{}) == expected;
        } else {
            const T* typed = value.get_if<T>();
            return typed != nullptr && *typed == expected;
        }
    }));
}

template<typename T>
bool containsMatchingMessage(const std::vector<gr::Message>& messages, std::string_view target, const std::string& key, const T& expected) {
    return countMatchingSettingsMessages<T>(messages, target, key, expected) > 0UZ;
}

DrawableBlockConfig controlledParsedConfig(gr::pmt::Value value, std::vector<std::string> choices = {}) { return DrawableBlockConfig{.firstControlledProperty = {.value = value, .hints = {.choices = choices}}, .aggregateControlledPropertyHints = {.choices = choices}}; }
gr::property_map    controlledConfig(gr::pmt::Value value, std::vector<std::string> choices = {}) { return controlledParsedConfig(std::move(value), std::move(choices)).toMap().value_or(gr::property_map{}); }

/// the InvisibleButton covering the whole keyboard of `piano`, drawn in the "pianoPanel" window
ImGuiTestItemInfo pianoKeyboardInfo(ImGuiTestContext* ctx, const PianoControl& piano) {
    const ImGuiWindow* window = ctx->WindowInfo("//pianoPanel").Window;
    expect(window != nullptr) << fatal;
    const std::string_view uniqueName = piano.unique_name.value();
    return ctx->ItemInfo(ImHashStr("##piano", 0UZ, ImHashStr(uniqueName.data(), uniqueName.size(), window->ID)));
}

std::size_t countMessagesSettingKey(const std::vector<gr::Message>& messages, std::string_view key) {
    return static_cast<std::size_t>(std::ranges::count_if(messages, [key](const gr::Message& message) {
        const auto data = gr::message::data(message);
        return data && data->contains(key);
    }));
}

void sendSetTargetMapMessage(const std::string& control, const std::string& targetMap) { gState->sendSetting(control, {{"target_map", targetMap}}); }
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    static DrawableBlockConfig::ControlledProperty getFirstControlledProperty(std::string_view controlName) {
        auto&               model   = gState->dashboard->session.graphModel;
        const UiGraphBlock* control = model.recursiveFindBlockByName(controlName).block;
        expect(control != nullptr) << fatal << controlName;
        return UiGraphModel::firstControlledPropertyConfig(model.resolveControlledProperties(*control).value_or(std::vector<UiGraphModel::BlockPointerPropertyNamePair>{}));
    }

    void registerTests() override {
        static constexpr auto commonGuiFunc = [](ImGuiTestContext*) { // NOSONAR test lambda length
            ImGui::SetNextWindowPos(kDashboardWindowPos);
            ImGui::SetNextWindowSize(kWindowSize);
            {
                imw::Window window("Host", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
                if (gState->dashboard) {
                    gState->dashboard->session.receiveMessages();
                    if (gState->dashboard->isInitialised) {
                        test::drawToolbarAtCursor(gState->view, gState->dashboard->session, false);
                    }
                }

                // drawn in every test, so that one gui function serves all
                ImGui::SetNextWindowPos(kUiControlWindowPos);
                ImGui::SetNextWindowSize(kWindowSize);
                {
                    imw::Window uiControlPanel("uiControlPanel", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
                    // the targetValue only marks the control as connected: a control without one draws disabled
                    const auto makeConfig = [](gr::pmt::Value targetValue) { return DrawableBlockConfig{.firstControlledProperty = {.value = std::move(targetValue)}, .showLabel = gState->showLabels}.toMap().value_or(gr::property_map{}); };
                    std::ignore           = gState->toggle->block.draw(makeConfig(false));
                    ImGui::SameLine();
                    std::ignore = gState->gainToggle->block.draw(makeConfig(0.f));
                    ImGui::SameLine();
                    std::ignore = gState->trigger->block.draw(makeConfig(false));
                    ImGui::SameLine();
                    std::ignore = gState->text->block.draw(makeConfig(std::string("start")));
                    ImGui::SameLine();
                    std::ignore = gState->choice->block.draw(gState->includeControlledPropertyInConfig ? controlledConfig("Sin", {"Sin", "Cos", "Square"}) : gr::property_map{});
                    ImGui::SameLine();
                    std::ignore = gState->readout->block.draw(controlledConfig(std::int32_t{42}));
                }

                ImGui::SetNextWindowPos(kPianoWindowPos);
                ImGui::SetNextWindowSize(kPianoWindowSize);
                {
                    imw::Window pianoPanel("pianoPanel", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
                    const auto  connectedConfig = DrawableBlockConfig{.firstControlledProperty = {.value = false}}.toMap().value_or(gr::property_map{});
                    std::ignore                 = gState->piano->block.draw(connectedConfig);
                    std::ignore                 = gState->pianoWithoutGenerator->block.draw(connectedConfig);
                }
            }
        };

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "imcontrol_conflicting_init_values", "controls whose init values disagree with their targets adopt the target's value instead of overwriting it");

            t->GuiFunc = commonGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_imcontrol_conflicting_init_values.grc", "conflicting_init_values");
                gState->waitForScheduler(ctx);

                "the control blocks get their init values from blocks and do not modify the blocks"_test = [&] {
                    const auto controlsTookTheirTargetsValues = [] {
                        return gState->blockHasBasicTypeKeyValuePair<bool>("testCase1ToggleTrueToTrue", "value", true) && gState->blockHasBasicTypeKeyValuePair<bool>("testCase1ToggleFalseToFalse", "value", false) && //
                               gState->blockHasBasicTypeKeyValuePair<bool>("testCase3ToggleTrueToFalse", "value", true) && gState->blockHasBasicTypeKeyValuePair<bool>("testCase3ToggleFalseToTrue", "value", false);
                    };
                    gState->waitUntil(ctx, "the controls took their targets' values", controlsTookTheirTargetsValues);
                    for (const std::string_view target : {"testCase1DefaultTrueBlock", "testCase1DefaultFalseBlock", "testCase2DefaultTrueBlock", "testCase2DefaultFalseBlock", "testCase3DefaultTrueBlock", "testCase3DefaultFalseBlock"}) {
                        gState->waitUntilApplied(ctx, target);
                    }
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("testCase1DefaultTrueBlock", "visible", true)) << "block keeps its default despite state of control";
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("testCase1DefaultFalseBlock", "visible", false)) << "block keeps its default despite state of control";
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("testCase2DefaultTrueBlock", "visible", true)) << "block keeps its default despite state of control";
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("testCase2DefaultFalseBlock", "visible", false)) << "block keeps its default despite state of control";
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("testCase3DefaultTrueBlock", "visible", true)) << "block keeps its default despite state of control";
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("testCase3DefaultFalseBlock", "visible", false)) << "block keeps its default despite state of control";

                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("testCase1ToggleTrueToTrue", "value", true)) << "control value matches attached block's value";
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("testCase1ToggleFalseToFalse", "value", false)) << "control value matches attached block's value";
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("testCase3ToggleTrueToFalse", "value", true)) << "control value matches attached block's value";
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("testCase3ToggleFalseToTrue", "value", false)) << "control value matches attached block's value";
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "imcontrol", "regression test for loading initial value of controls");

            t->GuiFunc = commonGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_imcontrol_initial_value.grc", "initial_value");
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "graph loads as expected", [] { return gState->blockHasStringKeyValuePair("sineSink1", "signal_name", "sine 1"); });
                expect(gState->blockHasStringKeyValuePair("controlText", "value", "")) << fatal << "the text control starts out empty";

                sendSetTargetMapMessage("controlText", "sineSink1:signal_name");
                gState->waitUntil(ctx, "the UI returns the correct target for the controlText block", [] { return getFirstControlledProperty("controlText").has_value(); });
                gState->waitUntil(ctx, "the text control takes the value of its target", [] { return gState->blockHasStringKeyValuePair("controlText", "value", "sine 1"); });
                expect(gState->blockHasStringKeyValuePair("sineSink1", "signal_name", "sine 1")) << "connecting does not modify the target";

                "changing a connection from one property to another with identical hints still causes the control block to reload the value"_test = [&] {
                    sendSetTargetMapMessage("controlText", "sineSink2:signal_name"); // same property and target block type, but a different block instance
                    gState->waitUntil(ctx, "UI received update to controlText target_map", [] { return getFirstControlledProperty("controlText").value.value_or(std::string{}) == "sine 2"; });
                    gState->waitUntil(ctx, "the value has been loaded upon connection", [] { return gState->blockHasStringKeyValuePair("controlText", "value", "sine 2"); });
                    expect(gState->blockHasStringKeyValuePair("sineSink1", "signal_name", "sine 1")) << "moving the connection does not modify the old target";
                    expect(gState->blockHasStringKeyValuePair("sineSink2", "signal_name", "sine 2")) << "moving the connection does not modify the new target";
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "imcontrol", "test ImControl* widgets which should affect the state of blocks in the flowgraph");

            t->GuiFunc = commonGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_imcontrol.grc", "controls");
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "flowgraph appears to be initialized and running", [] { return gState->blockHasStringKeyValuePair("plotSink1", "signal_name", "first"); });

                "some controls are drawn, at least"_test = [&] {
                    for (const char* item : {"**/##Visible", "**/Show", "**/##Name", "**/##Live"}) {
                        expect(ctx->ItemExists(item)) << item;
                    }
                    captureScreenshot(*ctx, ImRect(kDashboardWindowPos, kDashboardWindowPos + kWindowSize));
                };

                "checkbox loads as checked, based on the state of the block. then test basic functionality"_test = [&] {
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("plotSink1", "visible", true)) << fatal << "the target starts true";
                    gState->waitUntil(ctx, "checkbox is checked, informed by target block", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("controlToggle", "value", true); });
                    ctx->ItemClick("**/##Visible");
                    gState->waitUntil(ctx, "checkbox is unchecked", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("plotSink1", "visible", false) && gState->blockHasBasicTypeKeyValuePair<bool>("controlToggle", "value", false); });
                    ctx->ItemClick("**/##Visible");
                    gState->waitUntil(ctx, "checkbox is re-checked", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("plotSink1", "visible", true) && gState->blockHasBasicTypeKeyValuePair<bool>("controlToggle", "value", true); });
                };

                "trigger basic functionality"_test = [&] {
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("plotSink2", "visible", false)) << fatal << "the target starts false";
                    ctx->ItemClick("**/Show");
                    gState->waitUntil(ctx, "the click sends a set:true message", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("plotSink2", "visible", true); });
                };

                "the text input sets the string on each named block"_test = [&] {
                    expect(gState->blockHasStringKeyValuePair("plotSink1", "signal_name", "first")) << fatal << "signal name starts at \"first\", as is written in the .grc";
                    expect(gState->blockHasStringKeyValuePair("plotSink2", "signal_name", "second")) << fatal << "signal name starts at \"second\", as is written in the .grc";
                    // the first target_map block supplying the default value is the current behaviour, not necessarily a contract
                    gState->waitUntil(ctx, "text input should inherit the initial value from its first target", [] { return gState->blockHasStringKeyValuePair("controlText", "value", "first"); });
                    ctx->ItemInputValue("**/##Name", "foo bar"); // ui control block with name "controlText" has label "Name"
                    gState->waitUntil(ctx, "text input got propagated to all target blocks", [] { return gState->blockHasStringKeyValuePair("plotSink1", "signal_name", "foo bar") && gState->blockHasStringKeyValuePair("plotSink2", "signal_name", "foo bar"); });
                };

                "controls in the toolbar receive the current value and enum choices of the first targeted property"_test = [&] {
                    DrawableBlockConfig::ControlledProperty controlled;
                    expect(gState->waitUntil(ctx, "the UI knows and sends the choice values for signal_type", [&] {
                        controlled = getFirstControlledProperty("controlChoice");
                        return controlled.has_value();
                    })) << fatal;
                    expect(controlled.value == "Sin");
                    const auto& choices = controlled.hints.choices;
                    expect(std::ranges::contains(choices, std::string("Sin")) && std::ranges::contains(choices, std::string("Cos")) && std::ranges::contains(choices, std::string("Square"))) << std::format("{} choices", choices.size());
                    expect(!controlled.hints.min && !controlled.hints.max) << "shouldnt specify min and max for enum";
                };

                "picking a choice sets the enum on the target and stores it in the control block"_test = [&] {
                    expect(gState->blockHasStringKeyValuePair("signalGenerator1", "signal_type", "Sin")) << fatal;
                    const UiGraphBlock* control = gState->dashboard->session.graphModel.recursiveFindBlockByName("controlChoice").block;
                    expect(control != nullptr) << fatal;
                    ctx->ItemClick(controlItemId(ctx, "//Host/##Toolbar", control->blockUniqueName, "##Shape"));
                    ctx->ItemClick("//$FOCUSED/Cos");
                    expect(gState->waitUntil(ctx, "both the target and the control block contain the newly set value", [] { return gState->blockHasStringKeyValuePair("signalGenerator1", "signal_type", "Cos") && gState->blockHasStringKeyValuePair("controlChoice", "value", "Cos"); }));
                };

                "an ImControlChoice with explicit choices sends the chosen value: a Selector rerouted"_test = [&] {
                    const auto routedFrom = [](gr::Size_t input) {
                        const gr::pmt::Value mapIn = gState->setting("selector", "map_in");
                        const auto           typed = mapIn.get_if<gr::TensorView<gr::Size_t>>();
                        return typed.has_value() && typed->size() == 1UZ && *typed->begin() == input;
                    };
                    expect(gState->waitUntil(ctx, "the selector routes input 0 as the .grc says", [&] { return routedFrom(0U); })) << fatal;
                    const UiGraphBlock* control = gState->dashboard->session.graphModel.recursiveFindBlockByName("controlRoute").block;
                    expect(control != nullptr) << fatal;
                    ctx->ItemClick(controlItemId(ctx, "//Host/##Toolbar", control->blockUniqueName, "##Route"));
                    for (const char* offered : {"first", "second"}) {
                        expect(ctx->ItemExists(std::format("//$FOCUSED/{}", offered).c_str())) << offered;
                    }
                    ctx->ItemClick("//$FOCUSED/second");
                    expect(gState->waitUntil(ctx, "the selector routes input 1 and the control holds the label", [&] { return routedFrom(1U) && gState->blockHasStringKeyValuePair("controlRoute", "value", "second"); }));
                };

                "an ImControlChoice without target_map sends each key's value to its blocks, the selected one at start"_test = [&] {
                    const auto preset = [](float amplitude, std::string_view name) { return gState->blockHasBasicTypeKeyValuePair<float>("signalGenerator1", "amplitude", amplitude) && gState->blockHasBasicTypeKeyValuePair<float>("signalGenerator2", "amplitude", amplitude) && gState->blockHasStringKeyValuePair("plotSink3", "signal_name", name); };
                    expect(gState->waitUntil(ctx, "'quiet' applied at start, overriding the .grc amplitudes", [&] { return preset(0.5f, "routed quietly"); })) << fatal;
                    const UiGraphBlock* control = gState->dashboard->session.graphModel.recursiveFindBlockByName("controlPreset").block;
                    expect(control != nullptr) << fatal;
                    ctx->ItemClick(controlItemId(ctx, "//Host/##Toolbar", control->blockUniqueName, "##Preset"));
                    ctx->ItemClick("//$FOCUSED/loud");
                    expect(gState->waitUntil(ctx, "'loud' sets both generators and the sink", [&] { return preset(8.f, "routed loudly") && gState->blockHasStringKeyValuePair("controlPreset", "value", "loud"); }));
                };

                "an ImControlDevice lists its entries above the target's available_devices; a device sends its id selector and device_values"_test = [&] {
                    expect(gState->waitUntil(ctx, "the entry 'off' applied at start", [] { return gState->blockHasStringKeyValuePair("deviceTarget", "route", "off"); })) << fatal;
                    const UiGraphBlock* control = gState->dashboard->session.graphModel.recursiveFindBlockByName("controlDevice").block;
                    expect(control != nullptr) << fatal;
                    const auto pick = [&](const char* item) {
                        ctx->ItemClick(controlItemId(ctx, "//Host/##Toolbar", control->blockUniqueName, "##device"));
                        ctx->ItemClick(std::format("//$FOCUSED/{}", item).c_str());
                    };
                    pick("Second microphone [b], 16 channels");
                    expect(gState->waitUntil(ctx, "the device's id selector and the device_values", [] { return gState->blockHasStringKeyValuePair("deviceTarget", "device", "@id:b") && gState->blockHasStringKeyValuePair("deviceTarget", "route", "device") && gState->blockHasStringKeyValuePair("controlDevice", "value", "@id:b"); }));
                    pick("off");
                    expect(gState->waitUntil(ctx, "the entry's values; the device stays", [] { return gState->blockHasStringKeyValuePair("deviceTarget", "route", "off") && gState->blockHasStringKeyValuePair("deviceTarget", "device", "@id:b"); }));
                };

                "an ImControlDevice falls back to its fallback entry while the target's device is not open, and returns to the device"_test = [&] {
                    const UiGraphBlock* control = gState->dashboard->session.graphModel.recursiveFindBlockByName("controlDevice").block;
                    expect(control != nullptr) << fatal;
                    const ImGuiID comboId = controlItemId(ctx, "//Host/##Toolbar", control->blockUniqueName, "##device");
                    gState->sendSetting("deviceTarget", {{"device_state", std::string("open")}});
                    ctx->ItemClick(comboId);
                    ctx->ItemClick("//$FOCUSED/Second microphone [b], 16 channels");
                    expect(gState->waitUntil(ctx, "the device picked", [] { return gState->blockHasStringKeyValuePair("deviceTarget", "route", "device") && gState->blockHasStringKeyValuePair("controlDevice", "value", "@id:b"); })) << fatal;
                    gState->sendSetting("deviceTarget", {{"device_state", std::string("waiting")}});
                    expect(gState->waitUntil(ctx, "the fallback's values while the device is missing; the pick is kept", [] { return gState->blockHasStringKeyValuePair("deviceTarget", "route", "off") && gState->blockHasStringKeyValuePair("controlDevice", "value", "@id:b"); }));
                    gState->sendSetting("deviceTarget", {{"device_state", std::string("open")}});
                    expect(gState->waitUntil(ctx, "the device's values once it is open again", [] { return gState->blockHasStringKeyValuePair("deviceTarget", "route", "device") && gState->blockHasStringKeyValuePair("deviceTarget", "device", "@id:b"); }));
                    ctx->ItemClick(comboId);
                    ctx->ItemClick("//$FOCUSED/off");
                    expect(gState->waitUntil(ctx, "back on the entry", [] { return gState->blockHasStringKeyValuePair("deviceTarget", "route", "off"); }));
                };

                "the graph model should ignore invalid selectors when parsing target_map"_test = [&] {
                    expect(gState->waitUntil(ctx, "initially controlChoice has a target", [] { return getFirstControlledProperty("controlChoice").has_value(); }));
                    sendSetTargetMapMessage("controlChoice", "noSuchBlock:signal_type");
                    expect(gState->waitUntil(ctx, "after getting an invalid target_map, the control no longer has target + metadata, at least according to the UI side", [] { return !getFirstControlledProperty("controlChoice").has_value(); }));
                    sendSetTargetMapMessage("controlChoice", "noSuchBlock:signal_type;signalGenerator2:frequency");
                    DrawableBlockConfig::ControlledProperty secondTargetControlledProperty;
                    expect(gState->waitUntil(ctx, "we should recognize the second item but not the first", [&secondTargetControlledProperty] {
                        secondTargetControlledProperty = getFirstControlledProperty("controlChoice");
                        return secondTargetControlledProperty.has_value();
                    })) << fatal;
                    const auto frequency = secondTargetControlledProperty.value;
                    expect(frequency.get_if<double>() != nullptr && *frequency.get_if<double>() == 2.0) << "signalGenerator2 expects to have a frequency of, according to .grc";
                };

                "changing the target of a control"_test = [&] {
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("plotSink1", "visible", true)) << fatal << "visible targets of toggle start out visible";
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("plotSink2", "visible", true)) << fatal << "visible targets of toggle start out visible";
                    sendSetTargetMapMessage("controlToggle", "plotSink2:visible");
                    gState->waitUntil(ctx, "the new target_map appears in the block settings", [] { return gState->setting("controlToggle", "target_map").value_or(std::string{}) == "plotSink2:visible"; });
                    ctx->ItemClick("**/##Visible");
                    gState->waitUntil(ctx, "the new target is set", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("plotSink2", "visible", false); });

                    gState->waitUntilApplied(ctx, "plotSink1");
                    expect(gState->blockHasBasicTypeKeyValuePair<bool>("plotSink1", "visible", true)) << "no longer targeted block is not affected by control";
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "imcontrol_color", "ImControlColor can only connect to uint32 properties which have a color unit");

            t->GuiFunc = commonGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_imcontrol_color.grc", "color");
                gState->waitForScheduler(ctx);

                auto&               model   = gState->dashboard->session.graphModel;
                const UiGraphBlock* control = model.recursiveFindBlockByName("controlColor").block;
                const UiGraphBlock* target  = model.recursiveFindBlockByName("target").block;
                const UiGraphBlock* sink    = model.recursiveFindBlockByName("sink1").block;
                expect(control != nullptr && target != nullptr && sink != nullptr) << fatal;
                gState->waitUntil(ctx, "model has the correct units", [control, target, sink] { return !control->uiControlCompatibleTypeMap().empty() && target->blockSettingsMetaInformation.contains("no_unit_number") && sink->blockSettingsMetaInformation.contains("color"); });

                "colors are uint32_t with either Color or RGB units"_test = [&] {
                    std::vector<std::string> connectable = target->connectableProperties(control->uiControlCompatibleTypeMap());
                    std::ranges::sort(connectable);
                    const std::vector<std::string> expected{"color_unit_number", "rgb_unit_number"};
                    expect(connectable == expected) << std::format("connectable properties: {}", connectable | std::views::join_with(std::string_view(", ")) | std::ranges::to<std::string>());
                };

                "properties which don't qualify as colors are not available as connection options"_test = [&] {
                    const std::string compatibleTypeMap = control->uiControlCompatibleTypeMap();
                    expect(!target->isConnectableProperty("no_unit_number", compatibleTypeMap)) << "uint32 without a unit";
                    expect(!target->isConnectableProperty("hz_unit_number", compatibleTypeMap)) << "uint32 with a unit which is not a color unit";
                    expect(!target->isConnectableProperty("color_unit_float", compatibleTypeMap)) << "color unit on a float32";
                    expect(!target->isConnectableProperty("color", compatibleTypeMap)) << "enum named color";
                };

                "connect to color property of ImPlotSink"_test = [&] { expect(sink->isConnectableProperty("color", control->uiControlCompatibleTypeMap())); };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "imcontrol_standalone", "test ImControl blocks which are outside of a flowgraph, verify that the messages they send look sane");

            t->GuiFunc = commonGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                "a toggle sends a bool to each named block, checked and unchecked"_test = [&] {
                    std::ignore = gState->toggle->takeSent();
                    ctx->ItemClick("**/##Enabled");
                    const auto messagesAfterCheck = gState->toggle->takeSent();
                    expect(containsMatchingMessage(messagesAfterCheck, "TargetA", "enabled", true) && containsMatchingMessage(messagesAfterCheck, "TargetB", "enabled", true)) << "sends true to TargetA and TargetB";
                    ctx->ItemClick("**/##Enabled");
                    const auto messagesAfterUncheck = gState->toggle->takeSent();
                    expect(containsMatchingMessage(messagesAfterUncheck, "TargetA", "enabled", false) && containsMatchingMessage(messagesAfterUncheck, "TargetB", "enabled", false)) << "sends false to TargetA and TargetB";
                };

                "a toggle on a float target sends 1 when checked and 0 when unchecked, as a float"_test = [&] {
                    std::ignore = gState->gainToggle->takeSent();
                    ctx->ItemClick("**/##Sound");
                    expect(containsMatchingMessage(gState->gainToggle->takeSent(), "Speaker", "gain", 1.f)) << "sends 1.f";
                    ctx->ItemClick("**/##Sound");
                    expect(containsMatchingMessage(gState->gainToggle->takeSent(), "Speaker", "gain", 0.f)) << "sends 0.f";
                };

                "trigger sending a message per click"_test = [&] {
                    std::ignore = gState->trigger->takeSent();
                    for (int click = 0; click < 3; ++click) {
                        ctx->ItemClick("**/Fire");
                    }
                    const auto sent = gState->trigger->takeSent();
                    expect(eq(countMatchingSettingsMessages(sent, "TargetA", "fire", true), 3UZ)) << std::format("three clicks, {} messages", sent.size());
                    expect(sent.size() == 3UZ) << "Excess messages sent by ui control, its only job is to send set messages";
                };

                "text input control only sends a message when the user presses enter or the control is unfocused"_test = [&] {
                    std::ignore = gState->text->takeSent();
                    expect(gState->text->block.value != std::string("ramp")) << fatal << "test's input string must be different than initial string";
                    ctx->ItemInput("**/##Title");
                    ctx->KeyCharsReplace("ramp");
                    gState->waitUntil(ctx, "text input stores the edited value", [] { return gState->text->block.value == std::string("ramp"); });
                    expect(gState->text->takeSent().empty()) << "nothing sent because text is still focused";
                    ctx->KeyPress(ImGuiKey_Enter);
                    // synchronous: no yield or wait
                    expect(containsMatchingMessage<std::string>(gState->text->takeSent(), "TargetA", "caption", std::string("ramp"))) << "Enter sends the text";
                };

                "ImControlChoice has all its options and sends the expected settings message"_test = [&] {
                    std::ignore = gState->choice->takeSent();
                    expect(gState->choice->block.value == "Sin") << fatal << "choice is initialized with the value of the target (this is passed to controlledConfig())";
                    ctx->ItemClick(controlItemId(ctx, "//uiControlPanel", gState->choice->block.unique_name, "##Waveform"));
                    for (const char* expectedComboEntry : {"Sin", "Cos", "Square"}) {
                        expect(ctx->ItemExists(std::format("//$FOCUSED/{}", expectedComboEntry).c_str())) << expectedComboEntry;
                    }
                    ctx->ItemClick("//$FOCUSED/Square");
                    const auto sent = gState->choice->takeSent();
                    expect(eq(countMatchingSettingsMessages<std::string>(sent, "TargetA", "shape", std::string("Square")), 1UZ)) << std::format("{} messages", sent.size());
                    expect(gState->choice->block.value == std::string("Square"));
                };

                "if an ImControlChoice does not have options then it is just disabled"_test = [&] {
                    const auto        disabled  = [&] { return (ctx->ItemInfo(controlItemId(ctx, "//uiControlPanel", gState->choice->block.unique_name, "##Waveform")).ItemFlags & ImGuiItemFlags_Disabled) != 0; };
                    gr::on_scope_exit tellAgain = [] { gState->includeControlledPropertyInConfig = true; };
                    expect(!disabled()) << fatal << "enabled while draw() is told the choices";
                    gState->includeControlledPropertyInConfig = false; // pretend it is not connected to anything
                    expect(gState->waitUntil(ctx, "the dropdown is disabled when disconnected from any target property", disabled));
                };

                "ImControlReadout shows expected text"_test = [&] {
                    expect(ctx->ItemExists("**/##Reading"));
                    using namespace std::string_literals;
                    expect(eq(ImPropertyReadout::readoutText(controlledParsedConfig(std::int32_t{42})), "42"s));
                    expect(eq(ImPropertyReadout::readoutText(controlledParsedConfig(std::string("Sin"))), "Sin"s)) << "strings and enums without quotes";
                    expect(eq(ImPropertyReadout::readoutText(controlledParsedConfig(true)), "true"s));
                    expect(eq(ImPropertyReadout::readoutText(controlledParsedConfig({})), std::string{})) << "readout should be empty when there is no value connected";
                    expect(eq(ImPropertyReadout::readoutText(DrawableBlockConfig{.showLabel = true}), std::string{})) << "showLabel controls the label, not the value";
                };

                "ImControl derivative widgets responsively render with or without labels depending on available space"_test = [&] {
                    const float       labelWidth      = ImGui::CalcTextSize("Enabled").x + ImGui::GetStyle().ItemInnerSpacing.x;
                    const float       labelledWidth   = ctx->ItemInfo("**/##Enabled").RectFull.Min.x;
                    gr::on_scope_exit resetShowLabels = [old = gState->showLabels] { gState->showLabels = old; };
                    gState->showLabels                = false;
                    ctx->Yield(); // redraw with new config that looks at showLabels
                    const float unlabelledWidth = ctx->ItemInfo("**/##Enabled").RectFull.Min.x;
                    expect(std::abs(labelledWidth - unlabelledWidth - labelWidth) < 0.5f) << std::format("the checkbox moved left by the label's {} px: {} -> {}", labelWidth, labelledWidth, unlabelledWidth);
                    captureScreenshot(*ctx, ImRect(kUiControlWindowPos, kUiControlWindowPos + kWindowSize));
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "imcontrol_piano", "PianoControl lays out one key per semitone and plays the key under the mouse");

            t->GuiFunc = commonGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                using Key                         = PianoControl::Key;
                static constexpr float kEpsilon   = 1e-3f;
                const auto             isNearlyEq = [](float a, float b) { return std::abs(a - b) < kEpsilon; };

                "test PianoControl::noteFrequency() calculation"_test = [] {
                    expect(approx(PianoControl::noteFrequency(69), 440.f, kEpsilon)) << "MIDI note 69 is A4";
                    const auto hasExpectedPerceptualFrequencyRatio = [](int note) { return std::abs(PianoControl::noteFrequency(note + 1) / PianoControl::noteFrequency(note) - std::exp2(1.f / 12.f)) < kEpsilon; };
                    expect(std::ranges::all_of(std::views::iota(0, 127), hasExpectedPerceptualFrequencyRatio));
                    PianoControl piano;
                    piano.octave = 4U;
                    expect(eq(piano.firstNote(), 60)) << "MIDI note 60 is middle C";
                };

                "piano key layout from PianoControl::calculateKeyLocations()"_test = [&] {
                    constexpr ImVec2 origin{13.f, 7.f};
                    constexpr float  kWhiteKeyWidth = 20.f;
                    constexpr float  kPianoHeight   = 50.f;
                    for (const gr::Size_t octaveCount : {1U, 2U, 5U}) {
                        PianoControl piano;
                        piano.octave_count   = octaveCount;
                        const auto keys      = piano.calculateKeyLocations(origin, kWhiteKeyWidth, kPianoHeight);
                        const auto whiteKeys = keys | std::views::filter([](const Key& key) { return !key.isBlackKey; }) | std::ranges::to<std::vector>();
                        const auto blackKeys = keys | std::views::filter(&Key::isBlackKey) | std::ranges::to<std::vector>();
                        const auto context   = std::format("{} octaves", octaveCount);

                        expect(eq(keys.size(), 12UZ * octaveCount)) << fatal << context;
                        expect(eq(whiteKeys.size(), 7UZ * octaveCount)) << context;
                        expect(eq(blackKeys.size(), 5UZ * octaveCount)) << context;

                        const auto expectedKeyboardWidth = kWhiteKeyWidth * static_cast<float>(whiteKeys.size());
                        expect(isNearlyEq(whiteKeys.front().min.x, origin.x)) << context << ": white keys start at x=0";
                        expect(isNearlyEq(whiteKeys.back().max.x, origin.x + expectedKeyboardWidth)) << context << ": white keys occupy entire widget horizontally";

                        for (const Key& blackKey : blackKeys) {
                            expect(isNearlyEq(blackKey.min.y, origin.y) && blackKey.max.y < origin.y + kPianoHeight) << context << "black keys start at the top and are not as tall as the entire piano widget";
                            expect(blackKey.max.x - blackKey.min.x < kWhiteKeyWidth) << context << "black keys are narrower than white keys";
                        }
                    }
                };

                const auto calculateExpectedKeyLocationsFromActualDrawnItemSize = [ctx](const PianoControl& piano) {
                    const ImRect rect = pianoKeyboardInfo(ctx, piano).RectFull;
                    expect(rect.GetWidth() > 0.f && rect.GetHeight() > 0.f) << fatal << "piano is drawn";
                    return piano.calculateKeyLocations(rect.Min, rect.GetWidth() / static_cast<float>(piano.whiteKeyCount()), rect.GetHeight());
                };
                const auto findKeyWithNote = [](const std::vector<Key>& keys, int note) -> const Key& {
                    const auto it = std::ranges::find(keys, note, &Key::midiNote);
                    expect(it != keys.end()) << fatal << std::format("note {} is on the keyboard", note);
                    return *it;
                };
                const auto centerOfKey = [](const Key& key) { return ImVec2{.5f * (key.min.x + key.max.x), .5f * (key.min.y + key.max.y)}; };

                "pressing, sliding across, and releasing the keys"_test = [&] {
                    auto&      piano       = *gState->piano;
                    const auto keys        = calculateExpectedKeyLocationsFromActualDrawnItemSize(piano.block);
                    const int  firstNote   = piano.block.firstNote(); // C key
                    const int  secondNote  = firstNote + 4;           // E key
                    const auto pitchOfNote = [](int note) { return PianoControl::noteFrequency(note); };

                    ctx->MouseTeleportToPos(centerOfKey(findKeyWithNote(keys, firstNote)));
                    expect(piano.takeSent().empty()) << "hovering does not play";

                    ctx->MouseDown();
                    auto sent = piano.takeSent();
                    expect(eq(countMatchingSettingsMessages(sent, "Oscillator", "frequency", pitchOfNote(firstNote)), 1UZ)) << "pressing a key sets the generator to its pitch";
                    expect(eq(countMatchingSettingsMessages(sent, "Envelope", "pressed", true), 1UZ)) << "and opens the envelope";

                    ctx->MouseTeleportToPos(centerOfKey(findKeyWithNote(keys, secondNote)));
                    sent = piano.takeSent();
                    expect(containsMatchingMessage(sent, "Oscillator", "frequency", pitchOfNote(secondNote))) << "dragging without releasing causes frequency to slide to new target frequency";
                    expect(eq(countMatchingSettingsMessages(sent, "Envelope", "pressed", false), 0UZ)) << "envelope does not change (ie. notes do not retrigger) while dragging";

                    ctx->MouseUp();
                    sent = piano.takeSent();
                    expect(containsMatchingMessage(sent, "Envelope", "pressed", false)) << "releasing closes the envelope";
                    expect(eq(countMessagesSettingKey(sent, "frequency"), countMatchingSettingsMessages(sent, "Oscillator", "frequency", pitchOfNote(secondNote)))) << "the pitch fades out on the released key";
                };

                "dragging off the keyboard closes the envelope"_test = [&] {
                    auto&        piano = *gState->piano;
                    const auto   keys  = calculateExpectedKeyLocationsFromActualDrawnItemSize(piano.block);
                    const ImRect rect  = pianoKeyboardInfo(ctx, piano.block).RectFull;
                    ctx->MouseTeleportToPos(centerOfKey(keys.front()));
                    ctx->MouseDown();
                    expect(containsMatchingMessage(piano.takeSent(), "Envelope", "pressed", true)) << fatal;
                    ctx->MouseTeleportToPos(ImVec2{rect.GetCenter().x, rect.Max.y + .5f * rect.GetHeight()});
                    expect(containsMatchingMessage(piano.takeSent(), "Envelope", "pressed", false));
                    ctx->MouseUp();
                    expect(piano.takeSent().empty()) << "releasing while not hovering the keyboard does nothing since the button already released due to the mouse dragging away";
                };

                "white keys are clipped by black keys"_test = [&] {
                    auto&       piano                     = *gState->piano;
                    const auto  keys                      = calculateExpectedKeyLocationsFromActualDrawnItemSize(piano.block);
                    const int   whiteNote                 = piano.block.firstNote();
                    const int   blackNote                 = whiteNote + 1; // C#
                    const Key&  blackKey                  = findKeyWithNote(keys, blackNote);
                    const Key&  whiteKey                  = findKeyWithNote(keys, whiteNote);
                    const float verticalCenterOfBlackKeys = .5f * (blackKey.min.y + blackKey.max.y);
                    const float overlappingX              = .5f * (blackKey.min.x + whiteKey.max.x);
                    const float aboveWhiteKeysYPos        = .5f * (blackKey.max.y + whiteKey.max.y);
                    expect(blackKey.contains(ImVec2{overlappingX, verticalCenterOfBlackKeys}));
                    expect(overlappingX > whiteKey.min.x && overlappingX < whiteKey.max.x && overlappingX > blackKey.min.x) << fatal << "x is where the keys overlap";

                    const auto playAtPositionAndReturnMessages = [&](ImVec2 pos) {
                        ctx->MouseTeleportToPos(pos);
                        std::ignore = piano.takeSent();
                        ctx->MouseDown();
                        ctx->MouseUp();
                        return piano.takeSent();
                    };
                    const auto upper = playAtPositionAndReturnMessages(ImVec2{overlappingX, verticalCenterOfBlackKeys});
                    expect(containsMatchingMessage(upper, "Oscillator", "frequency", PianoControl::noteFrequency(blackNote))) << "the black key plays where it covers the white key";
                    expect(!containsMatchingMessage(upper, "Oscillator", "frequency", PianoControl::noteFrequency(whiteNote))) << "the white key underneath does not play";
                    const auto lower = playAtPositionAndReturnMessages(ImVec2{overlappingX, aboveWhiteKeysYPos});
                    expect(containsMatchingMessage(lower, "Oscillator", "frequency", PianoControl::noteFrequency(whiteNote))) << "the white key plays below the black key";
                };

                "piano only sends frequency messages if there is a target signal generator"_test = [&] {
                    auto&      gate = *gState->pianoWithoutGenerator;
                    const auto keys = calculateExpectedKeyLocationsFromActualDrawnItemSize(gate.block);
                    ctx->MouseTeleportToPos(centerOfKey(keys.front()));
                    std::ignore = gate.takeSent();
                    ctx->MouseDown();
                    ctx->MouseUp();
                    const auto sent = gate.takeSent();
                    expect(eq(countMessagesSettingKey(sent, "frequency"), 0UZ));
                    expect(containsMatchingMessage(sent, "Envelope", "pressed", true) && containsMatchingMessage(sent, "Envelope", "pressed", false));
                };
            };
        }
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "imcontrol";
    TestApp app(options);

    app.initImGui();
    TestState state;
    gState = std::addressof(state);

    auto& registry = gr::globalBlockRegistry();
    registerAppBlocks(registry);
    registerWithIdPrefix<test::UiControlCompatibilityTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::UiControlDeviceTarget>(registry, kOpendigitizerIdPrefix);
    state.toggle     = std::make_unique<StandaloneControl<ImControlToggle>>(gr::property_map{{"name", "standalone_toggle"}, {"label", "Enabled"}, {"value", false}, {"target_map", "TargetA,TargetB:enabled"}});
    state.gainToggle = std::make_unique<StandaloneControl<ImControlToggle>>(gr::property_map{{"name", "standalone_gain_toggle"}, {"label", "Sound"}, {"value", false}, {"target_map", "Speaker:gain"}});
    state.trigger    = std::make_unique<StandaloneControl<ImControlTrigger>>(gr::property_map{{"name", "standalone_trigger"}, {"label", "Fire"}, {"target_map", "TargetA:fire"}});
    state.text       = std::make_unique<StandaloneControl<ImControlText>>(gr::property_map{{"name", "standalone_text"}, {"label", "Title"}, {"value", "start"}, {"target_map", "TargetA:caption"}});

    state.choice  = std::make_unique<StandaloneControl<ImControlChoice>>(gr::property_map{{"name", "standalone_choice"}, {"label", "Waveform"}, {"target_map", "TargetA:shape"}});
    state.readout = std::make_unique<StandaloneControl<ImPropertyReadout>>(gr::property_map{{"name", "standalone_readout"}, {"label", "Reading"}, {"target_map", "TargetA:shape"}});

    state.piano                 = std::make_unique<StandaloneControl<PianoControl>>(gr::property_map{{"name", "standalone_piano"}, {"label", "Keys"}, {"target_map", "Envelope:pressed"}, {"signal_generator_name", "Oscillator"}});
    state.pianoWithoutGenerator = std::make_unique<StandaloneControl<PianoControl>>(gr::property_map{{"name", "standalone_piano_without_generator"}, {"label", "Gate"}, {"target_map", "Envelope:pressed"}});

    const bool result = app.runTests();
    return result ? 0 : 1;
}
