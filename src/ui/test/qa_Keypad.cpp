#include "ImGuiTestApp.hpp"
#include "components/Keypad.hpp"

#include <boost/ut.hpp>

#include <array>
#include <cmath>
#include <format>
#include <string>
#include <string_view>
#include <vector>

using namespace gr::od;

using namespace boost;

namespace {
using components::InputKeypad;
using Button = InputKeypad::Button;

constexpr ImVec2 kScreenTooLowForPortraitKeypad{844.f, 390.f};

struct FloatState {
    float       value       = 0.f;
    std::size_t numAccepted = 0UZ;
};

struct ButtonSequence {
    std::vector<Button> buttons;
    float               expected;
};

std::string formatButtons(const ButtonSequence& sequence) {
    std::string joined;
    for (const Button button : sequence.buttons) {
        joined += std::format("[{}]", InputKeypad::labelForButton(button));
    }
    return joined;
}

bool isKeypadOpen() { return test::ImGuiTestApp::frontmostPopupWindow() != nullptr; }

void clickButton(ImGuiTestContext* ctx, Button button) { ctx->ItemClick(test::escapeSlashes(InputKeypad::labelForButton(button)).c_str()); }

/// the keypad's widgets are in a child window
void useKeypadAsRef(ImGuiTestContext* ctx) { ctx->SetRef(ctx->WindowInfo(std::format("//{}/{}", InputKeypad::kPopupId, InputKeypad::kContentsId).c_str()).Window->ID); }

void openEmptyKeypadAndUseAsRef(ImGuiTestContext* ctx) {
    ctx->SetRef("Test Window");
    ctx->ItemClick("value");
    test::waitUntil(ctx, "the keypad is open", &isKeypadOpen);
    useKeypadAsRef(ctx);
    ctx->KeyPress(ImGuiKey_Delete);
}

/// the first Enter replaces an expression with its result, the next one accepts it
void pressEnterUntilAccepted(ImGuiTestContext* ctx) {
    while (!ctx->IsError() && isKeypadOpen()) {
        clickButton(ctx, Button::Enter);
    }
}

void expectButtonSequencesEvaluate(ImGuiTestContext* ctx, std::string_view keypadName) {
    using enum InputKeypad::Button;
    const std::vector<ButtonSequence> sequences{
        {{Button2, Add, Button3}, 5.f},
        {{Button7, Sub, Button9}, -2.f},
        {{Button6, Mul, Button8}, 48.f},
        {{Button1, Div, Button4}, .25f},
        {{Button2, Pow, Button5}, 32.f},
        {{POpen, Button1, Add, Button2, PClose, Mul, Button3}, 9.f},
        {{Button1, Add, Button2, Mul, Button3}, 7.f},
        {{Button1, Period, Button5}, 1.5f},
        {{Button2, EScientific, Button3}, 2000.f},
        {{Button5, Sign}, -5.f},
        {{Button5, Sign, Sign}, 5.f},
        {{POpen, Button3, PClose, Sign}, -3.f},
        {{Button9, Sqrt}, 3.f},
        {{Button4, Rcp}, .25f},
        {{Sin, Button1, PClose}, std::sin(1.f)},
        {{Cos, Button1, PClose}, std::cos(1.f)},
        {{Tan, Button1, PClose}, std::tan(1.f)},
        {{Alt2nd, Sinh, Button1, PClose, Alt2nd}, std::sinh(1.f)},
        {{Alt2nd, Cosh, Button1, PClose, Alt2nd}, std::cosh(1.f)},
        {{Alt2nd, Tanh, Button1, PClose, Alt2nd}, std::tanh(1.f)},
        {{Button1, Button2, Backspace}, 1.f},
        {{Button4, Sign, Sqrt}, -4.f}, // ignored: a negative number has no real square root
        {{Button4, Sign, Sqrt, Sign, Sqrt}, 2.f},
        {{Button1, Sub, Button9, Sqrt}, -2.f}, // the minus is an operator, not the sign of 9
        {{Button3, Sqr}, 9.f},
        {{Alt2nd, Button2, Cube, Alt2nd}, 8.f},
        {{Alt2nd, Button8, CubeRoot, Alt2nd}, 2.f},
        {{Button2, Log}, std::log10(2.f)},
        {{Alt2nd, Button2, Ln, Alt2nd}, std::log(2.f)},
        {{Button2, Pow10}, 100.f},
        {{Alt2nd, Button2, PowE, Alt2nd}, std::exp(2.f)},
        {{Button3, Sign, Sqr}, 9.f},
        {{Button1, Add, Button3, Sqr}, 10.f},
        {{Button0, Log}, 0.f}, // ignored: the logarithm of 0 is not finite
        {{AltInv, ASin, Button0, Period, Button5, PClose, AltInv}, std::asin(.5f)},
        {{AltInv, ACos, Button0, Period, Button5, PClose, AltInv}, std::acos(.5f)},
        {{AltInv, ATan, Button0, Period, Button5, PClose, AltInv}, std::atan(.5f)},
        {{Alt2nd, AltInv, ASinh, Button1, PClose, AltInv, Alt2nd}, std::asinh(1.f)},
        {{Alt2nd, AltInv, ACosh, Button2, PClose, AltInv, Alt2nd}, std::acosh(2.f)},
        {{Alt2nd, AltInv, ATanh, Button0, Period, Button5, PClose, AltInv, Alt2nd}, std::atanh(.5f)},
        // buttons which make no sense after the ones before them are ignored
        {{Add, Button4}, 4.f},
        {{PClose, Button4}, 4.f},
        {{Button4, POpen}, 4.f},
        {{Button4, Sin}, 4.f},
        {{Button4, Period, Period}, 4.f},
        {{Button0, Rcp}, 0.f},
    };
    auto& vars = ctx->GetVars<FloatState>();
    for (const ButtonSequence& sequence : sequences) {
        vars = {.value = 0.f, .numAccepted = 0UZ};
        openEmptyKeypadAndUseAsRef(ctx);
        for (const Button button : sequence.buttons) {
            clickButton(ctx, button);
        }
        pressEnterUntilAccepted(ctx);
        ut::expect(ut::approx(vars.value, sequence.expected, 1e-5f)) << keypadName << formatButtons(sequence);
        ut::expect(ut::eq(vars.numAccepted, 1UZ)) << "the value is accepted once" << formatButtons(sequence);
    }
}
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        struct TestState {
            bool edited = false;
            int  value  = 0;
        };

        ImGuiTest* t = IM_REGISTER_TEST(engine(), "keypad", "keypad visual test");
        t->SetVarsDataType<TestState>();

        t->GuiFunc = [](ImGuiTestContext* ctx) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowSize(ImVec2(300, 300));

            auto& vars = ctx->GetVars<TestState>();
            if (InputKeypad::edit("item_source", "label", &vars.value)) {
                // do not override with false every frame
                vars.edited = true;
            }
        };

        t->TestFunc = [](ImGuiTestContext* ctx) {
            ut::test("keypad visual test") = [ctx] {
                using enum InputKeypad::Button;
                ImGuiContext& g = *GImGui;

                ut::expect(g.OpenPopupStack.empty());

                ctx->SetRef("Test Window");
                ctx->ItemClick("label");

                ut::expect(g.OpenPopupStack.size() == 1);
                auto keypadWindow = ImGui::FindWindowByID(g.OpenPopupStack[0].Window->ID);

                ctx->SleepNoSkip(0.2f, 0.02f); // the modal background fades in over 1/6 s of frame time
                captureScreenshot(*ctx, keypadWindow->ID);

                auto& vars = ctx->GetVars<TestState>();
                ut::expect(vars.value == 0);
                ut::expect(!vars.edited);

                useKeypadAsRef(ctx);

                clickButton(ctx, Button9);
                clickButton(ctx, Enter);
                ut::expect(vars.value == 9);
                ut::expect(vars.edited);

                ut::expect(g.OpenPopupStack.empty());
            };

            ut::test("operator button replaces a typed operator") = [ctx] {
                using enum InputKeypad::Button;
                ImGuiContext& g    = *GImGui;
                auto&         vars = ctx->GetVars<TestState>();

                ctx->SetRef("Test Window");
                ctx->ItemClick("label");
                ut::expect(g.OpenPopupStack.size() == 1);

                useKeypadAsRef(ctx);
                ctx->ItemInputValue(InputKeypad::kTextInputId, "5*");
                clickButton(ctx, Add);
                clickButton(ctx, Button3);
                clickButton(ctx, Enter); // evaluates
                clickButton(ctx, Enter); // accepts
                ut::expect(vars.value == 8) << vars.value;
                ut::expect(g.OpenPopupStack.empty());
            };
        };

        ImGuiTest* lastNumberTest = IM_REGISTER_TEST(engine(), "keypad", "applying a function to the last number");
        lastNumberTest->TestFunc  = [](ImGuiTestContext*) {
            using Function                = float (*)(float);
            constexpr Function kSquare    = [](float x) { return x * x; };
            constexpr Function kNegate    = [](float x) { return -x; };
            constexpr Function kInvert    = [](float x) { return 1.f / x; };
            constexpr Function kLogarithm = [](float x) { return std::log(x); };

            ut::test("only the last number and its sign are replaced") = [] {
                struct Case {
                    std::string_view text;
                    Function         function;
                    std::string_view expected;
                };
                for (const auto& [text, function, expected] : std::to_array<Case>({
                         {"3", kSquare, "9"},
                         {"1.5", kSquare, "2.25"},
                         {"-3", kSquare, "9"},
                         {"-3", kNegate, "3"},
                         {"0", kSquare, "0"},
                         {"1 + 3", kSquare, "1 + 9"},
                         {"2 * -3", kSquare, "2 * 9"},
                         {"5 - 3", kNegate, "5 - -3"}, // the minus is an operator, not the sign of 3
                         {"sin(4", kInvert, "sin(0.25"},
                         {"(-4", kInvert, "(-0.25"},
                     })) {
                    ut::expect(ut::eq(InputKeypad::applyToLastNumber(text, function).value_or("no result"), std::string(expected))) << text;
                }
            };

            ut::test("without a number at the end there is no result") = [] {
                for (const std::string_view text : {"", "-", "3 +", "3 * ", "(3)", "sin(", "abc", "."}) {
                    ut::expect(!InputKeypad::applyToLastNumber(text, kSquare).has_value()) << text;
                }
            };

            ut::test("a result which is not finite is none") = [] {
                ut::expect(!InputKeypad::applyToLastNumber("0", kInvert).has_value()) << "infinite";
                ut::expect(!InputKeypad::applyToLastNumber("0", kLogarithm).has_value()) << "negatively infinite";
                ut::expect(!InputKeypad::applyToLastNumber("-1", kLogarithm).has_value()) << "not a number";
                ut::expect(!InputKeypad::applyToLastNumber("1e30", kSquare).has_value()) << "beyond the range of a float";
            };
        };

        ImGuiTest* floatTest = IM_REGISTER_TEST(engine(), "keypad", "editing a floating point value");
        floatTest->SetVarsDataType<FloatState>();
        floatTest->GuiFunc = [](ImGuiTestContext* ctx) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowSize(ImVec2(300, 300));
            auto& vars = ctx->GetVars<FloatState>();
            if (InputKeypad::edit("edited value", "value", &vars.value)) {
                ++vars.numAccepted;
            }
        };
        floatTest->TestFunc = [](ImGuiTestContext* ctx) {
            ut::test("the buttons of the portrait keypad enter numbers and expressions") = [ctx] { expectButtonSequencesEvaluate(ctx, "portrait"); };

            ut::test("the buttons of the landscape keypad, shown on a low screen, do the same") = [ctx] {
                const ImVec2 previousSize = ImGui::GetMainViewport()->Size;
                test::resizeViewport(ctx, kScreenTooLowForPortraitKeypad);
                openEmptyKeypadAndUseAsRef(ctx);
                const ImGuiWindow* keypad     = frontmostPopupWindow();
                const ImVec2       keypadSize = keypad == nullptr ? ImVec2{} : keypad->Size;
                ut::expect(keypadSize.x > keypadSize.y) << "a landscape keypad";
                ut::expect(keypadSize.y <= kScreenTooLowForPortraitKeypad.y) << "the keypad fits the screen";
                captureScreenshot(*ctx, frontmostPopupId());
                clickButton(ctx, Button::Escape);
                expectButtonSequencesEvaluate(ctx, "landscape");
                test::resizeViewport(ctx, previousSize);
            };

            ut::test("the keyboard types into the keypad") = [ctx] {
                openEmptyKeypadAndUseAsRef(ctx);
                for (const ImGuiKey key : {ImGuiKey_4, ImGuiKey_KeypadAdd, ImGuiKey_Keypad2, ImGuiKey_KeypadDecimal, ImGuiKey_5}) {
                    ctx->KeyPress(key);
                }
                ctx->KeyPress(ImGuiKey_Enter); // evaluates
                ctx->KeyPress(ImGuiKey_Enter); // accepts
                test::waitUntil(ctx, "the keypad is closed", [] { return !isKeypadOpen(); });
                ut::expect(ut::approx(ctx->GetVars<FloatState>().value, 6.5f, 1e-5f));
            };

            ut::test("Esc keeps the value, also after an unfinished expression which Enter does not accept") = [ctx] {
                using enum InputKeypad::Button;
                constexpr float kInitialValue = 12.f;
                auto&           vars          = ctx->GetVars<FloatState>();
                vars.value                    = kInitialValue;
                openEmptyKeypadAndUseAsRef(ctx);
                for (const Button button : {Button3, Add, Enter}) {
                    clickButton(ctx, button);
                }
                ut::expect(isKeypadOpen()) << "the expression has no second operand";
                clickButton(ctx, Escape);
                test::waitUntil(ctx, "the keypad is closed", [] { return !isKeypadOpen(); });
                ut::expect(ut::eq(vars.value, kInitialValue));
            };

            ut::test("a double click on the backspace button clears the whole input") = [ctx] {
                using enum InputKeypad::Button;
                openEmptyKeypadAndUseAsRef(ctx);
                for (const Button button : {Button1, Button2, Button3, Button4}) {
                    clickButton(ctx, button);
                }
                ctx->ItemDoubleClick(InputKeypad::labelForButton(Backspace));
                clickButton(ctx, Button5);
                pressEnterUntilAccepted(ctx);
                ut::expect(ut::eq(ctx->GetVars<FloatState>().value, 5.f));
            };

            ut::test("the increment and decrement buttons step by the last digit entered") = [ctx] {
                using enum InputKeypad::Button;
                constexpr float kEnteredValue = 2.5f;
                constexpr float kLastDigit    = .1f;
                auto&           vars          = ctx->GetVars<FloatState>();
                openEmptyKeypadAndUseAsRef(ctx);
                for (const Button button : {Button2, Period, Button5}) {
                    clickButton(ctx, button);
                }
                pressEnterUntilAccepted(ctx);
                ut::expect(ut::eq(vars.value, kEnteredValue));

                ctx->SetRef("Test Window");
                ctx->ItemClick(InputKeypad::kIncrementButtonIcon);
                ut::expect(ut::approx(vars.value, kEnteredValue + kLastDigit, 1e-5f));
                for (int i = 0; i < 2; ++i) {
                    ctx->ItemClick(InputKeypad::kDecrementButtonIcon);
                }
                ut::expect(ut::approx(vars.value, kEnteredValue - kLastDigit, 1e-5f));
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "keypad";

    TestApp app(options);
    return app.runTests() ? 0 : 1;
}
