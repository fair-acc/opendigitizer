#include "ImGuiTestApp.hpp"

#include "components/Dialog.hpp"
#include <boost/ut.hpp>

using namespace gr::od;

using namespace boost;
using namespace components;

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        struct TestState {
            bool         okEnabled = true;
            DialogButton pressedButton;
            float        windowScrollMaxY = 0.f;
        };

        ImGuiTest* t = IM_REGISTER_TEST(engine(), "dialog", "testButtonStates");
        t->SetVarsDataType<TestState>();

        t->GuiFunc = [](ImGuiTestContext* ctx) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowSize(ImVec2(300, 300));

            auto&        vars   = ctx->GetVars<TestState>();
            DialogButton button = dialogButtons(vars.okEnabled);

            if (button != DialogButton::None) {
                vars.pressedButton = button;
            }
            vars.windowScrollMaxY = ImGui::GetScrollMaxY();
        };

        t->TestFunc = [](ImGuiTestContext* ctx) {
            ut::test("test button states") = [ctx] {
                auto& vars = ctx->GetVars<TestState>();
                ctx->SetRef("Test Window");

                captureScreenshot(*ctx);

                ut::expect(vars.pressedButton == DialogButton::None);

                ctx->ItemClick("Cancel");
                ut::expect(vars.pressedButton == DialogButton::Cancel);

                ctx->ItemClick("Ok");
                ut::expect(vars.pressedButton == DialogButton::Ok);
                vars.okEnabled = false;

                captureScreenshot(*ctx);

                vars.pressedButton = DialogButton::None;
                ctx->ItemClick("Ok");
                ut::expect(vars.pressedButton == DialogButton::None);

                captureScreenshot(*ctx);

                vars.okEnabled = true;
                ctx->KeyPress(ImGuiKey_Enter);
                ut::expect(vars.pressedButton == DialogButton::Ok);
                ctx->KeyPress(ImGuiKey_Escape);
                ut::expect(vars.pressedButton == DialogButton::Cancel);
            };

            ut::test("the buttons at the bottom of the window fit inside it") = [ctx] { //
                ut::expect(ut::eq(ctx->GetVars<TestState>().windowScrollMaxY, 0.f)) << "the window has nothing to scroll to, so it shows no scrollbar";
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "dialog";

    TestApp app(options);
    return app.runTests() ? 0 : 1;
}
