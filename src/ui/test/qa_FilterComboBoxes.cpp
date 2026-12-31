#include "ImGuiTestApp.hpp"

#include "components/FilterComboBoxes.hpp"
#include <boost/ut.hpp>

#include <array>
#include <optional>
#include <string>
#include <utility>

using namespace gr::od;

using namespace boost;

namespace {
constexpr const char* kFirstComboId  = "##combo1";
constexpr const char* kSecondComboId = "##combo2";

struct TestState {
    std::optional<std::string> clickedInFirst;
    std::optional<std::string> clickedInSecond;
};
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* comboTest = IM_REGISTER_TEST(engine(), "filtercomboboxes", "clicking options");
        comboTest->SetVarsDataType<TestState>();

        comboTest->GuiFunc = [](ImGuiTestContext* ctx) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowSize(ImVec2(300, 350));

            const std::array<std::string, 4UZ> options{"one", "two", "three", "four"};
            const auto                         isSelected      = [](const std::string& option) { return option != "two"; };
            const auto                         isNeverSelected = [](const std::string&) { return false; };

            auto& vars = ctx->GetVars<TestState>();
            if (auto clicked = drawColorCombo(kFirstComboId, "Combo1", ImColor(255, 0, 0), options, isSelected)) {
                vars.clickedInFirst = std::move(clicked);
            }
            if (auto clicked = drawColorCombo(kSecondComboId, "Combo2", ImColor(255, 0, 255), options, isNeverSelected)) {
                vars.clickedInSecond = std::move(clicked);
            }
        };

        comboTest->TestFunc = [](ImGuiTestContext* ctx) {
            ut::test("the clicked option is returned, whether or not it is selected, and only by its own combo box") = [ctx] {
                auto& vars = ctx->GetVars<TestState>();
                ctx->SetRef("Test Window");
                captureScreenshot(*ctx);

                ctx->ItemClick(kFirstComboId);
                captureScreenshot(*ctx);
                ctx->PopupCloseAll();
                ut::expect(!vars.clickedInFirst.has_value()) << "opening a combo box chooses nothing";

                for (const char* option : {"one", "two"}) {
                    chooseComboOption(ctx, kFirstComboId, option);
                    ut::expect(ut::eq(vars.clickedInFirst.value_or(""), std::string(option)));
                }
                ut::expect(!vars.clickedInSecond.has_value());

                chooseComboOption(ctx, kSecondComboId, "three");
                ut::expect(ut::eq(vars.clickedInSecond.value_or(""), std::string("three")));
                ut::expect(ut::eq(vars.clickedInFirst.value_or(""), std::string("two")));
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "filtercomboboxes";

    TestApp app(options);
    return app.runTests() ? 0 : 1;
}
