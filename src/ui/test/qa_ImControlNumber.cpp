#include "App.hpp"
#include "ImGuiTestApp.hpp"
#include "StandaloneUiControl.hpp"
#include "TestDashboardRunner.hpp"

#include <ClientCommon.hpp>
#include <boost/ut.hpp>

#include <gnuradio-4.0/BlockRegistry.hpp>

#include <Dashboard.hpp>
#include <ToolbarView.hpp>
#include <blocks/ImControlNumber.hpp>
#include <common/LookAndFeel.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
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
constexpr ImVec2 kHostPos{40.f, 80.f};
constexpr ImVec2 kHostSize{900.f, 120.f};
constexpr ImVec2 kStandalonePos{40.f, 240.f};

constexpr std::uint64_t kValueBeforeExceedingDoublePrecision   = 1ULL << std::numeric_limits<double>::digits;
constexpr std::uint64_t kUint64ValueThatExceedsDoublePrecision = kValueBeforeExceedingDoublePrecision + 1ULL;

struct TestState : test::TestDashboardRunner {
    ToolbarView                                         view;
    std::unique_ptr<StandaloneControl<ImControlNumber>> steps;
    std::unique_ptr<StandaloneControl<ImControlNumber>> ratio;
    std::unique_ptr<StandaloneControl<ImControlNumber>> byte;
    std::unique_ptr<StandaloneControl<ImControlNumber>> fraction;
    std::unique_ptr<StandaloneControl<ImControlNumber>> coarseControl;
    std::unique_ptr<StandaloneControl<ImControlNumber>> rateControl;
    std::unique_ptr<StandaloneControl<ImControlNumber>> toggleMinAndMaxControl;
    std::unique_ptr<StandaloneControl<ImControlNumber>> doubleConversionTestControl;
    std::unique_ptr<StandaloneControl<ImControlNumber>> beamTop;
    bool                                                isBeamTopTargetResolved               = false;
    bool                                                isMinMaxEnabledForToggleMinMaxControl = false;
    float                                               hostWidth                             = kHostSize.x;
};

TestState* gState = nullptr;

template<typename T>
gr::property_map configWithMinMaxHints(T value, std::optional<double> min = std::nullopt, std::optional<double> max = std::nullopt) {
    return DrawableBlockConfig{.firstControlledProperty = {.value = value, .hints = {.min = min, .max = max}}, .aggregateControlledPropertyHints = {.min = min, .max = max}}.toMap().value_or(gr::property_map{});
}

template<typename T>
bool sentExactly(const std::vector<gr::Message>& messages, std::string_view target, const std::string& key, T expected) {
    return std::ranges::any_of(messages, [&](const gr::Message& message) {
        const auto data = gr::message::data(message);
        if (gr::message::cmd(message) != gr::message::Command::Set || gr::message::serviceName(message) != target || gr::message::endpoint(message) != gr::block::property::kSetting || !data) {
            return false;
        }
        const gr::pmt::Value value = data->find_value(key).value_or(gr::pmt::Value{});
        const T*             typed = value.get_if<T>();
        return typed != nullptr && *typed == expected;
    });
}
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "imcontrolnumber", "number controls in the toolbar");

        t->GuiFunc = [](ImGuiTestContext*) { // NOSONAR test lambda length
            ImGui::SetNextWindowPos(kHostPos);
            ImGui::SetNextWindowSize(ImVec2(gState->hostWidth, kHostSize.y));
            imw::Window window("Host", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            gState->dashboard->session.receiveMessages();
            if (gState->dashboard->isInitialised) {
                test::drawToolbarAtCursor(gState->view, gState->dashboard->session, false);
            }
            ImGui::SetNextWindowPos(kStandalonePos);
            ImGui::SetNextWindowSize(kHostSize);
            imw::Window standalone("Standalone", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            std::ignore = gState->steps->block.draw(configWithMinMaxHints<std::int16_t>(0, -10., 10.));
            ImGui::SameLine();
            std::ignore = gState->ratio->block.draw(configWithMinMaxHints<double>(0.));
            ImGui::SameLine();
            std::ignore = gState->byte->block.draw(configWithMinMaxHints<std::uint8_t>(0, -5., 1000.));
            std::ignore = gState->fraction->block.draw(configWithMinMaxHints<double>(0., 0., 1.));
            ImGui::SameLine();
            std::ignore = gState->coarseControl->block.draw(configWithMinMaxHints<float>(0.f, 0., 10.));
            ImGui::SameLine();
            std::ignore = gState->rateControl->block.draw(configWithMinMaxHints<double>(0.));
            ImGui::SameLine();
            std::ignore = gState->toggleMinAndMaxControl->block.draw(gState->isMinMaxEnabledForToggleMinMaxControl ? configWithMinMaxHints<double>(0., 0., 10.) : configWithMinMaxHints<double>(0.));
            std::ignore = gState->doubleConversionTestControl->block.draw(configWithMinMaxHints<std::uint64_t>(kUint64ValueThatExceedsDoublePrecision));
            ImGui::SameLine();
            std::ignore = gState->beamTop->block.draw(gState->isBeamTopTargetResolved ? configWithMinMaxHints<float>(30.f, 0., 40.) : gr::property_map{});
        };

        t->TestFunc = [](ImGuiTestContext* ctx) {
            expect(gState->waitUntil(ctx, "dashboard is initialized", [&] { return gState->dashboard->isInitialised && gState->dashboard->session.graphModel.topologyGeneration > 0UZ && gState->blockHasBasicTypeKeyValuePair<float>("SignalGenerator1", "amplitude", 5.f); })) << fatal << "the flowgraph runs";
            gState->waitUntil(ctx, "the toolbar controls are drawn", [ctx] { return ctx->ItemExists("**/##Amplitude") && ctx->ItemExists("**/##Level"); });
            gState->waitUntilApplied(ctx, "SignalGenerator1");
            gState->waitUntilApplied(ctx, "SignalGenerator2");

            "loading the dashboard writes nothing to the targets"_test = [&] {
                expect(gState->blockHasBasicTypeKeyValuePair<float>("SignalGenerator1", "amplitude", 5.f)) << "not the field's 1";
                expect(gState->blockHasBasicTypeKeyValuePair<float>("SignalGenerator2", "amplitude", 3.f)) << "not the field's 1";
                expect(gState->blockHasBasicTypeKeyValuePair<double>("SignalGenerator1", "frequency", 1.0)) << "not the spin box's 1";
                expect(gState->blockHasBasicTypeKeyValuePair<double>("SignalGenerator2", "frequency", 2.0)) << "not the slider's 2";
                expect(gState->steps->takeSent().empty() && gState->ratio->takeSent().empty()) << "the standalone controls sent nothing";
            };

            "each control is drawn in the toolbar"_test = [&] {
                for (const char* item : {"**/##Amplitude", "**/##Frequency", "**/##Level", "**/##Gain", "**/##Gain/+"}) {
                    expect(ctx->ItemExists(item)) << item;
                }
                captureScreenshot(*ctx, ImRect(kHostPos, kHostPos + kHostSize));
            };

            "typing into the field sets the setting of both named blocks as float32"_test = [&] {
                ctx->ItemInputValue("**/##Amplitude", 2.5f);
                expect(gState->waitUntil(ctx, "amplitude reaches inputted value", [] { return gState->blockHasBasicTypeKeyValuePair<float>("SignalGenerator1", "amplitude", 2.5f) && gState->blockHasBasicTypeKeyValuePair<float>("SignalGenerator2", "amplitude", 2.5f); }));
            };

            "the spin box's step button raises the target by the step"_test = [&] {
                ctx->ItemClick("**/##Frequency/+");
                expect(gState->waitUntil(ctx, "frequency appears to have incremented", [] { return gState->blockHasBasicTypeKeyValuePair<double>("SignalGenerator1", "frequency", 2.0); })) << "1 + step 1";
            };

            "the slider sets the frequency of its target"_test = [&] {
                ctx->ItemInputValue("**/##Level/##value", 4.f);
                expect(gState->waitUntil(ctx, "frequency reaches what was inputted by slider", [] { return gState->blockHasBasicTypeKeyValuePair<double>("SignalGenerator2", "frequency", 4.0); }));
            };

            "the slider spinner's '*' entry is not dispatched yet"_test = [&] {
                ctx->ItemInputValue("**/##Gain/##value", "80");
                gState->waitUntilApplied(ctx, "SignalGenerator1");
                gState->waitUntilApplied(ctx, "SignalGenerator2");
                expect(gState->blockHasBasicTypeKeyValuePair<float>("SignalGenerator1", "amplitude", 2.5f) && gState->blockHasBasicTypeKeyValuePair<float>("SignalGenerator2", "amplitude", 2.5f)) << "'*:amplitude' sets nothing";
            };

            "without a step the spinner steps by the last significant digit, as the editors do"_test = [&] {
                const auto rateIs = [](double expected) { return std::abs(gState->rateControl->block.value - expected) < 1e-9; };
                ctx->ItemInputValue("**/##Rate", "80");
                expect(gState->waitUntil(ctx, "the float64 spin box has the expected value", [&] { return rateIs(80.); })) << fatal;
                ctx->ItemClick("**/##Rate/+");
                expect(gState->waitUntil(ctx, "the spin box button increments the value by 1.0", [&] { return rateIs(81.); })) << "80.0000 -> step 1";
            };

            "the step amount of a spin box is equal to the last significant digit of the last typed value"_test = [&] {
                const auto rateIs = [](double expected) { return std::abs(gState->rateControl->block.value - expected) < 1e-9; };
                for (const auto& [typed, afterPlus] : std::array{std::pair{"50.1", 50.2}, std::pair{"50", 51.}, std::pair{"50.01", 50.02}}) {
                    ctx->ItemInputValue("**/##Rate", typed);
                    ctx->ItemClick("**/##Rate/+");
                    expect(gState->waitUntil(ctx, "the control's value increments to the expected value", [&, afterPlus] { return rateIs(afterPlus); })) << std::format("typed {}, then '+'", typed);
                }
                ctx->ItemClick("**/##Rate/+");
                ctx->ItemClick("**/##Rate/-");
                ctx->ItemClick("**/##Rate/-");
                expect(gState->waitUntil(ctx, "the control's value to update after pressing +/-", [&] { return rateIs(50.01); })) << "the step buttons still use 0.01";
            };

            "dragging the slider moves the value in steps of the last typed value's significant digit"_test = [&] {
                ctx->ItemInputValue("**/##Coarse/##value", "4");
                expect(gState->waitUntil(ctx, "the 0..10 float32 slider has the expected value", [] { return gState->coarseControl->block.value == 4.; })) << fatal;
                ctx->ItemDragWithDelta("**/##Coarse", ImVec2(37.f, 0.f));
                expect(gState->waitUntil(ctx, "the drag moved the value", [] { return gState->coarseControl->block.value != 4.; })) << fatal;
                const double dragged = gState->coarseControl->block.value;
                expect(eq(dragged, std::round(dragged))) << std::format("dragged to {}: whole numbers", dragged);
            };

            "typing into a float slider's text field in order to be more precise than dragging"_test = [&] {
                ctx->ItemInputValue("**/##Coarse/##value", "6.5");
                expect(gState->waitUntil(ctx, "value is updated", [] { return gState->coarseControl->block.value == 6.5; }));
            };

            "typing into a slider's text field still respects the min/max range"_test = [&] {
                const double maximum = 10.; // the max hint of coarseControl
                ctx->ItemInputValue("**/##Coarse/##value", "1000");
                expect(gState->waitUntil(ctx, "value is clamped", [maximum] { return gState->coarseControl->block.value == maximum; }));
            };

            "a control for one settings context keeps its own value and sets that context's value alone"_test = [&] {
                expect(eq(gState->beamTop->block.value, 20.)) << "not reset while its target is not resolved yet";
                gState->isBeamTopTargetResolved = true;
                ctx->Yield(2);
                expect(eq(gState->beamTop->block.value, 20.)) << "not the 30 the target runs with now, in another context";
                ctx->ItemClick("**/##Beam B top/+");
                expect(gState->waitUntil(ctx, "the step went out", [] { return gState->beamTop->block.value == 21.; })) << fatal;
                const std::vector<gr::Message> sent = gState->beamTop->takeSent();
                expect(std::ranges::any_of(sent, [](const gr::Message& message) {
                    const auto data       = gr::message::data(message);
                    const auto parameters = data ? data->get_if<gr::ValueMapView>(gr::message::key::kParameters) : std::nullopt;
                    return gr::message::endpoint(message) == gr::block::property::kSettingsCtx && data->value_or<std::string_view>(gr::tag::kContext.key(), "") == "B" && parameters && parameters->value_or<float>("final_value", 0.f) == 21.f;
                })) << "a SettingsCtx Set of final_value 21 in context B";
            };

            "the toolbar fits its host: natural row, shrunk row, two rows, then without labels"_test = [&] {
                const ImGuiStyle&                  style      = ImGui::GetStyle();
                const DashboardStyle&              toolbar    = LookAndFeel::instance().dashboardStyle;
                const auto                         labelWidth = [&](const char* label) { return ImGui::CalcTextSize(label).x + style.ItemInnerSpacing.x; };
                const std::array<const char*, 4UZ> labels{"Amplitude", "Frequency", "Level", "Gain"};
                const float                        spinner   = 2.f * (ImGui::GetFrameHeight() + style.ItemInnerSpacing.x);
                const float                        input     = toolbar.toolbarControlInputWidth;
                const float                        track     = toolbar.toolbarControlSliderTrackWidth;
                const float                        least     = toolbar.toolbarControlMinimumWidth;
                const float                        levelText = style.ItemInnerSpacing.x + ImGui::CalcTextSize("10").x;    // Level's max, in steps of 1
                const float                        gainText  = style.ItemInnerSpacing.x + ImGui::CalcTextSize("100 %").x; // Gain's max, in steps of 1
                const std::array<float, 4UZ>       naturalWidget{input, input + spinner, track + levelText, track + gainText + spinner};
                const std::array<float, 4UZ>       minimumWidget{least, least + spinner, least + levelText, least + gainText + spinner};
                std::array<float, 4UZ>             minimum{};
                float                              naturalRow = 3.f * toolbar.toolbarItemSpacing;
                float                              minimumRow = 3.f * toolbar.toolbarItemSpacing;
                for (std::size_t i = 0UZ; i < labels.size(); ++i) {
                    minimum[i] = minimumWidget[i] + labelWidth(labels[i]);
                    naturalRow += naturalWidget[i] + labelWidth(labels[i]);
                    minimumRow += minimum[i];
                }
                const float frame         = toolbar.toolbarLeftPadding + 2.f * style.WindowPadding.x;
                const auto  visibleFrames = [&] {
                    std::vector<ImRect> frames;
                    for (const char* label : labels) {
                        if (const std::string ref = std::format("**/##{}", label); ctx->ItemExists(ref.c_str())) {
                            frames.push_back(ctx->ItemInfo(ref.c_str()).RectFull);
                        }
                    }
                    return frames;
                };
                const auto layoutAt = [&](float rowWidth) {
                    gState->hostWidth        = rowWidth + frame;
                    const auto          same = [](const ImRect& a, const ImRect& b) { return a.Min == b.Min && a.Max == b.Max; };
                    std::vector<ImRect> previous;
                    for (std::size_t unchanged = 0UZ; unchanged < 3UZ;) {
                        ctx->Yield();
                        std::vector<ImRect> current = visibleFrames();
                        unchanged                   = std::ranges::equal(current, previous, same) ? unchanged + 1UZ : 0UZ;
                        previous                    = std::move(current);
                    }
                };
                const auto rowsOf = [](const std::vector<ImRect>& frames) {
                    std::vector<int> tops;
                    std::ranges::transform(frames, std::back_inserter(tops), [](const ImRect& rect) { return static_cast<int>(std::round(rect.Min.y)); });
                    std::ranges::sort(tops);
                    return static_cast<std::size_t>(std::ranges::distance(tops.begin(), std::ranges::unique(tops).begin()));
                };
                const auto insideHost = [&](const std::vector<ImRect>& frames) {
                    const ImRect host(kHostPos, kHostPos + ImVec2(gState->hostWidth, kHostSize.y));
                    return std::ranges::all_of(frames, [&](const ImRect& rect) { return host.Contains(rect); });
                };
                const auto  trackWidth     = [&] { return ctx->ItemInfo("**/##Level").RectFull.GetWidth(); };
                const float rowStart       = kHostPos.x + style.WindowPadding.x + toolbar.toolbarLeftPadding;
                const auto  firstFrameLeft = [&] { return ctx->ItemInfo("**/##Amplitude").RectFull.Min.x; };

                layoutAt(naturalRow + 40.f);
                auto frames = visibleFrames();
                expect(eq(frames.size(), 4UZ) && eq(rowsOf(frames), 1UZ) && insideHost(frames)) << "one row";
                expect(std::abs(trackWidth() - track) < 1.f) << std::format("the slider (exluding the number label) at its natural {} px: {}", track, trackWidth());
                const ImRect gainValue = ctx->ItemInfo("**/##Gain/##value").RectFull;
                expect(std::abs(gainValue.Min.x - ctx->ItemInfo("**/##Gain").RectFull.Max.x - style.ItemInnerSpacing.x) < 1.f) << "no gap between number label and slider";
                expect(std::abs(ctx->ItemInfo("**/##Gain/-").RectFull.Min.x - gainValue.Max.x - style.ItemInnerSpacing.x) < 1.f) << "no gap between number label and spinner";
                expect(std::abs(gainValue.GetWidth() - ImGui::CalcTextSize("100 %").x) < 1.f) << "the number label is as wide as the widest value in the range";
                expect(std::abs(firstFrameLeft() - rowStart - labelWidth("Amplitude")) < 1.f) << "the label comes first, then its field";

                layoutAt(0.5f * (naturalRow + minimumRow));
                frames = visibleFrames();
                expect(eq(frames.size(), 4UZ) && eq(rowsOf(frames), 1UZ) && insideHost(frames)) << "still one row";
                expect(trackWidth() > least && trackWidth() < track) << std::format("the track shrunk to {} px", trackWidth());
                captureScreenshot(*ctx, ImRect(kHostPos, kHostPos + ImVec2(gState->hostWidth, kHostSize.y)));

                layoutAt(std::max(minimum[0] + minimum[1], minimum[2] + minimum[3]) + toolbar.toolbarItemSpacing + 1.f);
                frames = visibleFrames();
                expect(eq(frames.size(), 4UZ) && eq(rowsOf(frames), 2UZ) && insideHost(frames)) << "two rows, labels kept";
                captureScreenshot(*ctx, ImRect(kHostPos, kHostPos + ImVec2(gState->hostWidth, kHostSize.y)));

                layoutAt(*std::ranges::min_element(minimum) - 1.f);
                expect(std::abs(firstFrameLeft() - rowStart) < 1.f) << "labels dropped: the first field starts the row";
                expect(le(rowsOf(visibleFrames()), 2UZ)) << "at most two rows";
                captureScreenshot(*ctx, ImRect(kHostPos, kHostPos + ImVec2(gState->hostWidth, kHostSize.y)));

                layoutAt(kHostSize.x - frame);
            };

            "a settings message changes the targets of a running control"_test = [&] {
                gState->sendSetting("control_a_field", {{"target_map", std::string("SignalGenerator2:amplitude")}});
                expect(gState->waitUntil(ctx, "control's target_map field to update according to message", [] { return gState->setting("control_a_field", "target_map").value_or(std::string{}) == "SignalGenerator2:amplitude"; })) << fatal << "the control took the new target_map";
                ctx->ItemInputValue("**/##Amplitude", 6.f);
                expect(gState->waitUntil(ctx, "signal generator's input value to update after it was just selected with a new target_map", [] { return gState->blockHasBasicTypeKeyValuePair<float>("SignalGenerator2", "amplitude", 6.f); })) << "the new target is set";
                gState->waitUntilApplied(ctx, "SignalGenerator1");
                expect(gState->blockHasBasicTypeKeyValuePair<float>("SignalGenerator1", "amplitude", 2.5f)) << "the old target is not";
            };

            "the value sent by a control has the type of its first controlled property"_test = [&] {
                ctx->ItemInputValue("**/##Steps/##value", 7);
                const auto steps = gState->steps->takeSent();
                expect(sentExactly<std::int16_t>(steps, "TargetA", "received", 7) && sentExactly<std::int16_t>(steps, "TargetB", "received", 7)) << "an int16 7 to TargetA and TargetB";
                ctx->ItemInputValue("**/##Ratio", "80.5");
                expect(sentExactly<double>(gState->ratio->takeSent(), "TargetA", "ratio", 80.5)) << "a float64 80.5";
            };

            "dragging a slider sends at most one message per frame"_test = [&] {
                std::ignore          = gState->steps->takeSent();
                const int firstFrame = ImGui::GetFrameCount();
                ctx->ItemDragWithDelta("**/##Steps", ImVec2(60.f, 0.f));
                const auto sent          = gState->steps->takeSent();
                const int  framesDragged = ImGui::GetFrameCount() - firstFrame;
                expect(!sent.empty()) << "the drag changed the value";
                expect(le(sent.size(), 2UZ * static_cast<std::size_t>(framesDragged))) << std::format("{} messages (two targets each) over {} frames", sent.size(), framesDragged);
                const auto finalValue = static_cast<std::int16_t>(gState->steps->block.value);
                expect(!sent.empty() && sentExactly<std::int16_t>(std::vector<gr::Message>(sent.end() - 1, sent.end()), "TargetB", "received", finalValue)) << std::format("the last message carries the final value {}", finalValue);
            };

            "a range beyond the number type is clamped to the type's limits"_test = [&] {
                std::ignore = gState->byte->takeSent();
                ctx->ItemDragWithDelta("**/##Byte", ImVec2(600.f, 0.f));
                const auto sent = gState->byte->takeSent();
                expect(!sent.empty() && sentExactly<std::uint8_t>(std::vector<gr::Message>(sent.end() - 1, sent.end()), "TargetA", "byte", std::numeric_limits<std::uint8_t>::max())) << "dragged to the right end: uint8's 255";
            };

            "number input is clamped to the target property's min and max"_test = [&] {
                std::ignore = gState->steps->takeSent();
                ctx->ItemInputValue("**/##Steps/##value", 500);
                const auto above = gState->steps->takeSent();
                expect(!above.empty() && sentExactly<std::int16_t>(std::vector<gr::Message>{above.back()}, "TargetB", "received", 10)) << "clamped to max";
                ctx->ItemInputValue("**/##Steps/##value", -500);
                const auto below = gState->steps->takeSent();
                expect(!below.empty() && sentExactly<std::int16_t>(std::vector<gr::Message>{below.back()}, "TargetB", "received", -10)) << "clamped to min";
            };

            "the min and max is decided as an intersection of the property's min and max, and the min and max settings of the control block"_test = [&] {
                // standalone_limited limits to [-1, 1], the target property to [0, 10]
                const auto lastSent = [&](const char* typed) {
                    std::ignore = gState->toggleMinAndMaxControl->takeSent();
                    ctx->ItemInputValue("**/##Limited", typed);
                    const auto sent = gState->toggleMinAndMaxControl->takeSent();
                    expect(!sent.empty()) << fatal << std::format("typing {} sends a value", typed);
                    return std::vector<gr::Message>(sent.end() - 1, sent.end());
                };
                expect(!gState->isMinMaxEnabledForToggleMinMaxControl) << fatal;
                expect(sentExactly<double>(lastSent("5"), "TargetA", "limited", 1.)) << "clamping seems to respect the control block's max";
                expect(sentExactly<double>(lastSent("-5"), "TargetA", "limited", -1.)) << "clamping seems to respect the control block's min";

                gState->isMinMaxEnabledForToggleMinMaxControl = true;
                expect(sentExactly<double>(lastSent("0.5"), "TargetA", "limited", 0.5));
                expect(sentExactly<double>(lastSent("50"), "TargetA", "limited", 1.)) << "when the property's min and max are sent, the block's max is still respected";
                expect(sentExactly<double>(lastSent("-5"), "TargetA", "limited", 0.)) << "when both property and block min/max settings are in use, the property's min value is respected";
                gState->isMinMaxEnabledForToggleMinMaxControl = false;
            };

            "a number control has no limits by default"_test = [&] {
                expect(eq(gState->ratio->block.min, std::numeric_limits<double>::lowest()) && eq(gState->ratio->block.max, std::numeric_limits<double>::max())) << "float64 lowest and max";
                std::ignore = gState->ratio->takeSent();
                ctx->ItemInputValue("**/##Ratio", "-1000000000");
                expect(sentExactly<double>(gState->ratio->takeSent(), "TargetA", "ratio", -1e9)) << "not clamped";
            };

            "if a number control is set to a number that exceeds double precision (the internal representation in ImControlNumber) it static casts to a double"_test = [&] {
                expect(eq(gState->doubleConversionTestControl->block.value, static_cast<double>(kValueBeforeExceedingDoublePrecision))) << "value doesn't exceed double precision at start of test";
                std::ignore = gState->doubleConversionTestControl->takeSent();
                ctx->ItemClick("**/##DoubleConversion/+");
                const auto sent = gState->doubleConversionTestControl->takeSent();
                expect(!sent.empty() && sentExactly<std::uint64_t>(std::vector<gr::Message>{sent.back()}, "TargetA", "test_property", kValueBeforeExceedingDoublePrecision)) << "control displays the value but also sends the value that is within double precision";
            };

            "a slider starting at 0 steps by a tenth of its range at most"_test = [&] {
                ctx->ItemDragWithDelta("**/##Fraction", ImVec2(ctx->ItemInfo("**/##Fraction").RectFull.GetWidth() / 4.f, 0.f));
                const double dragged = gState->fraction->block.value;
                expect(dragged > 0. && dragged < 1.) << std::format("0..1 dragged a quarter to {}, not to an end", dragged);
                expect(std::abs(dragged * 10. - std::round(dragged * 10.)) < 1e-9) << std::format("{} is on the 0.1 grid", dragged);
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "imcontrolnumber";
    TestApp app(options);

    app.initImGui();
    TestState state;
    gState = std::addressof(state);

    auto& registry = gr::globalBlockRegistry();
    registerAppBlocks(registry);
    using Standalone                  = StandaloneControl<ImControlNumber>;
    state.steps                       = std::make_unique<Standalone>(gr::property_map{{"name", "standalone_steps"}, {"label", "Steps"}, {"style", "slider"}, {"target_map", "TargetA,TargetB:received"}});
    state.ratio                       = std::make_unique<Standalone>(gr::property_map{{"name", "standalone_ratio"}, {"label", "Ratio"}, {"style", "field"}, {"target_map", "TargetA:ratio"}});
    state.fraction                    = std::make_unique<Standalone>(gr::property_map{{"name", "standalone_fraction"}, {"label", "Fraction"}, {"style", "slider"}, {"value", 0.}, {"target_map", "TargetA:fraction"}});
    state.byte                        = std::make_unique<Standalone>(gr::property_map{{"name", "standalone_byte"}, {"label", "Byte"}, {"style", "slider"}, {"value", -5.}, {"target_map", "TargetA:byte"}});
    state.coarseControl               = std::make_unique<Standalone>(gr::property_map{{"name", "standalone_coarse"}, {"label", "Coarse"}, {"style", "slider"}, {"value", 2.}, {"target_map", "TargetA:coarse"}});
    state.rateControl                 = std::make_unique<Standalone>(gr::property_map{{"name", "standalone_rate"}, {"label", "Rate"}, {"style", "spinBox"}, {"value", 50.}, {"target_map", "TargetA:rate"}});
    state.toggleMinAndMaxControl      = std::make_unique<Standalone>(gr::property_map{{"name", "standalone_limited"}, {"label", "Limited"}, {"style", "field"}, {"min", -1.}, {"max", 1.}, {"target_map", "TargetA:limited"}});
    state.doubleConversionTestControl = std::make_unique<Standalone>(gr::property_map{{"name", "standalone_double_conversion"}, {"label", "DoubleConversion"}, {"style", "spinBox"}, {"step", 1.}, {"target_map", "TargetA:test_property"}});

    state.beamTop = std::make_unique<Standalone>(gr::property_map{{"name", "standalone_beam_top"}, {"label", "Beam B top"}, {"style", "spinBox"}, {"value", 20.}, {"step", 1.}, {"target_map", "dipole:final_value"}, {"settings_context", "B"}});

    state.reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_controls.grc", "controls");
    const bool result = app.runTests();
    return result ? 0 : 1;
}
