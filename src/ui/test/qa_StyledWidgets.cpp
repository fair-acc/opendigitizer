#include "ImGuiTestApp.hpp"

#include <boost/ut.hpp>

#include <common/LookAndFeel.hpp>
#include <components/SheetPopup.hpp>
#include <components/StyledWidgets.hpp>

#include <array>
#include <cmath>
#include <format>
#include <utility>

using namespace gr::od;

using namespace boost;
using namespace boost::ut;

namespace {
constexpr ImVec2 kWindowPos{100.f, 60.f};
constexpr ImVec2 kWindowSize{460.f, 160.f};
constexpr float  kSliderWidth = 400.f;
constexpr float  kSliderMin   = 0.f;
constexpr float  kSliderMax   = 10.f;

constexpr std::array<const char*, 2UZ> kComboChoices{"160 Hz", "440 Hz"};

constexpr std::array<float, 3UZ> kInitialColor{.2f, .4f, .6f};

constexpr ImVec2                       kTabsWindowSize{460.f, 240.f};
constexpr float                        kVerticalTabWidth = 120.f;
constexpr std::array<const char*, 3UZ> kTabLabels{"First", "Second", "Third"};
constexpr std::array<const char*, 3UZ> kVerticalTabLabels{"First##vertical", "Second##vertical", "Third##vertical"};
constexpr std::array<const char*, 3UZ> kTabContentLabels{"Content of First", "Content of Second", "Content of Third"};

struct TestState {
    float                sliderValue         = 1.f;
    float                sliderMax           = kSliderMax;
    std::size_t          comboChoice         = 0UZ;
    std::array<float, 3> color               = kInitialColor;
    bool                 isColorEdited       = false; // this should be reset at the beginning of any tests that make use of it
    ChoiceMenuStyle      colorEditPopupStyle = ChoiceMenuStyle::Sheet;
    std::size_t          selectedTab         = 0UZ;
    std::size_t          selectedVerticalTab = 0UZ;
};

TestState* gState = nullptr;

/// not exact: the slider has some padding
[[nodiscard]] float whereToClickToGetValue(const ImRect& sliderRegion, float value) { //
    return sliderRegion.Min.x + (sliderRegion.GetWidth() * (value - kSliderMin) / (kSliderMax - kSliderMin));
}

void captureWindow(ImGuiTestContext* ctx) { test::ImGuiTestApp::captureScreenshot(*ctx, ImRect(kWindowPos, kWindowPos + kWindowSize)); }
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "styledwidgets", "slider");

        t->GuiFunc = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(kWindowPos);
            ImGui::SetNextWindowSize(kWindowSize);
            imw::Window window("Widgets", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetNextItemWidth(kSliderWidth);
            std::ignore = sliderScalar("##slider", {.dataType = ImGuiDataType_Float, .data = &gState->sliderValue, .min = &kSliderMin, .max = &kSliderMax, .format = "%.2f"});
        };

        t->TestFunc = [](ImGuiTestContext* ctx) {
            ctx->SetRef("//Widgets");
            const ImRect sliderRegion = ctx->ItemInfo("##slider").RectFull;
            const auto   dragToX      = [&](float screenX) {
                ctx->MouseMove("##slider");
                ctx->MouseDown();
                ctx->MouseMoveToPos(ImVec2(screenX, sliderRegion.GetCenter().y));
                ctx->MouseUp();
            };

            "slider is clamped to minimum value when dragged to the left"_test = [&] {
                dragToX(sliderRegion.Min.x - sliderRegion.GetWidth());
                expect(eq(gState->sliderValue, kSliderMin));
                captureWindow(ctx);
            };

            "slider is clamped to the maximum value when dragged to the right"_test = [&] {
                dragToX(sliderRegion.Max.x + sliderRegion.GetWidth());
                expect(eq(gState->sliderValue, kSliderMax));
                captureWindow(ctx);
            };

            "click slider to instantly move to the position under cursor"_test = [&] {
                const float clickedValue = 3.f;
                ctx->MouseMoveToPos(ImVec2(whereToClickToGetValue(sliderRegion, clickedValue), sliderRegion.GetCenter().y));
                ctx->MouseClick();
                // the drag handle is about FrameHeight in size, which sets its padding and its min and max positions: the error may equal the change of moving by FrameHeight
                const float tolerance = (kSliderMax - kSliderMin) * ImGui::GetFrameHeight() / sliderRegion.GetWidth();
                expect(std::abs(gState->sliderValue - clickedValue) < tolerance) << gState->sliderValue;
                captureWindow(ctx);
            };

            "typing into the text field"_test = [&] {
                const float typedValue = 2.5f;
                ctx->ItemInputValue("##slider/##value", "2.5");
                expect(eq(gState->sliderValue, typedValue));
            };

            "typing a value into the text field that is out of range"_test = [&] {
                ctx->ItemInputValue("##slider/##value", "1000");
                expect(eq(gState->sliderValue, kSliderMax));
            };

            const auto isTextInputActive        = [&] { return ImGui::TempInputIsActive(ctx->GetID("##slider/##value")); };
            const auto waitUntilTextInputActive = [&] {
                while (!isTextInputActive()) {
                    ctx->Yield();
                }
            };

            "right-clicking the slider turns the number label into a text input"_test = [&] {
                expect(!isTextInputActive());
                ctx->ItemClick("##slider", ImGuiMouseButton_Right);
                waitUntilTextInputActive();
                ctx->KeyCharsReplaceEnter("4");
                expect(eq(gState->sliderValue, 4.f));
                expect(!isTextInputActive());
            };

            "right-clicking the number label turns it into a text input"_test = [&] {
                ctx->ItemClick("##slider/##value", ImGuiMouseButton_Right);
                waitUntilTextInputActive();
                ctx->KeyCharsReplaceEnter("6");
                expect(eq(gState->sliderValue, 6.f));
                expect(!isTextInputActive());
            };
        };

        ImGuiTest* changingBoundsTest = IM_REGISTER_TEST(engine(), "styledwidgets", "slider whose bounds change while it is dragged");

        changingBoundsTest->GuiFunc = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(kWindowPos);
            ImGui::SetNextWindowSize(kWindowSize);
            imw::Window window("Widgets", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetNextItemWidth(kSliderWidth);
            std::ignore = sliderScalar("##slider", {.dataType = ImGuiDataType_Float, .data = &gState->sliderValue, .min = &kSliderMin, .max = &gState->sliderMax, .format = "%.2f"});
        };

        changingBoundsTest->TestFunc = [](ImGuiTestContext* ctx) {
            ctx->SetRef("//Widgets");
            const ImRect sliderRegion = ctx->ItemInfo("##slider").RectFull;
            const auto   moveMouseTo  = [&](float valueWithInitialBounds) { ctx->MouseMoveToPos(ImVec2(whereToClickToGetValue(sliderRegion, valueWithInitialBounds), sliderRegion.GetCenter().y)); };
            const float  tolerance    = (kSliderMax - kSliderMin) * ImGui::GetFrameHeight() / sliderRegion.GetWidth();
            const float  decreasedMax = kSliderMax / 2.f;
            gState->sliderValue       = 1.f;
            gState->sliderMax         = kSliderMax;

            "while dragging, the slider maps the cursor with the bounds it had when pressed"_test = [&] {
                moveMouseTo(2.f);
                ctx->MouseDown();
                gState->sliderMax = decreasedMax;
                moveMouseTo(4.f);
                expect(std::abs(gState->sliderValue - 4.f) < tolerance) << gState->sliderValue;
            };

            "while dragging, the value given to the caller is clamped to the current bounds"_test = [&] {
                moveMouseTo(8.f);
                expect(eq(gState->sliderValue, decreasedMax));
                ctx->MouseUp();
            };

            "after releasing, pressing the slider maps the cursor with its current bounds"_test = [&] {
                moveMouseTo(8.f);
                ctx->MouseClick();
                expect(std::abs(gState->sliderValue - (8.f * decreasedMax / kSliderMax)) < tolerance) << gState->sliderValue;
            };

            gState->sliderMax = kSliderMax;
        };

        ImGuiTest* comboTest = IM_REGISTER_TEST(engine(), "styledwidgets", "combo");

        comboTest->GuiFunc = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(kWindowPos);
            ImGui::SetNextWindowSize(kWindowSize);
            imw::Window window("Widgets", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetNextItemWidth(comboWidthForText(ImGui::CalcTextSize(kComboChoices[1]).x));
            if (auto combo = ComboBox("##combo", kComboChoices[gState->comboChoice], 0)) {
                for (std::size_t i = 0UZ; i < kComboChoices.size(); ++i) {
                    if (selectable(kComboChoices[i], i == gState->comboChoice)) {
                        gState->comboChoice = i;
                    }
                }
            }
        };

        comboTest->TestFunc = [](ImGuiTestContext* ctx) {
            ctx->SetRef("//Widgets");

            "combo is wide enough for its value and its chevron"_test = [&] {
                const float valueWidth = ImGui::CalcTextSize(kComboChoices[1]).x;
                expect(gt(ctx->ItemInfo("##combo").RectFull.GetWidth(), valueWidth + ImGui::GetFontSize() * LookAndFeel::instance().comboChevronWidthEms));
                captureWindow(ctx);
            };

            "clicking anywhere in the combo opens its list, and picking an entry selects it"_test = [&] {
                const ImRect frame = ctx->ItemInfo("##combo").RectFull;
                ctx->MouseMoveToPos(ImVec2(frame.Min.x + ImGui::GetStyle().FramePadding.x, frame.GetCenter().y));
                ctx->MouseClick();
                captureWindow(ctx);
                ctx->ItemClick(std::format("//$FOCUSED/{}", kComboChoices[1]).c_str());
                expect(eq(gState->comboChoice, 1UZ));
                captureWindow(ctx);
            };

            "combo width stops growing at the cap, beyond which the value is drawn with an ellipsis"_test = [&] {
                const float cap = ImGui::GetFontSize() * LookAndFeel::instance().comboTextMaxWidthEms;
                expect(lt(comboWidthForText(cap / 2.f), comboWidthForText(cap)));
                expect(eq(comboWidthForText(cap), comboWidthForText(2.f * cap)));
            };
        };

        ImGuiTest* tabTest = IM_REGISTER_TEST(engine(), "styledwidgets", "tab buttons");

        tabTest->GuiFunc = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(kWindowPos);
            ImGui::SetNextWindowSize(kTabsWindowSize);
            imw::Window window("Tabs", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            for (std::size_t index = 0UZ; index < kTabLabels.size(); ++index) {
                if (index > 0UZ) {
                    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
                }
                if (tabButton(kTabLabels[index], gState->selectedTab == index)) {
                    gState->selectedTab = index;
                }
            }
            std::ignore = ImGui::Button(kTabContentLabels[gState->selectedTab]);
            for (std::size_t index = 0UZ; index < kVerticalTabLabels.size(); ++index) {
                if (tabButton(kVerticalTabLabels[index], gState->selectedVerticalTab == index, ImVec2{kVerticalTabWidth, 0.f})) {
                    gState->selectedVerticalTab = index;
                }
            }
        };

        tabTest->TestFunc = [](ImGuiTestContext* ctx) {
            ctx->SetRef("//Tabs");
            const auto isShowingContentsOf = [ctx](std::size_t index) { return ctx->ItemExists(kTabContentLabels[index]); };
            const auto tabRect             = [ctx](const char* label) { return ctx->ItemInfo(label).RectFull; };

            "clicking a tab makes the caller select it"_test = [&] {
                expect(isShowingContentsOf(0UZ));
                ctx->ItemClick(kTabLabels[1]);
                expect(eq(gState->selectedTab, 1UZ));
                expect(isShowingContentsOf(1UZ));
                expect(!isShowingContentsOf(0UZ));
            };

            "clicking the selected tab keeps it selected"_test = [&] {
                ctx->ItemClick(kTabLabels[1]);
                expect(eq(gState->selectedTab, 1UZ));
            };

            "the tabs of a row sit side by side at their preferred size"_test = [&] {
                const ImRect first     = tabRect(kTabLabels[0]);
                const ImRect second    = tabRect(kTabLabels[1]);
                const ImVec2 preferred = calculateTabButtonPreferredSize(kTabLabels[0]);
                expect(eq(first.Min.y, second.Min.y));
                expect(le(first.Max.x, second.Min.x)) << "the tabs do not overlap";
                expect(eq(first.GetWidth(), preferred.x));
                expect(eq(first.GetHeight(), preferred.y));
            };

            "vertical tabs are stacked and as wide as asked"_test = [&] {
                const ImRect first  = tabRect(kVerticalTabLabels[0]);
                const ImRect second = tabRect(kVerticalTabLabels[1]);
                expect(eq(first.Min.x, second.Min.x));
                expect(le(first.Max.y, second.Min.y)) << "the tabs do not overlap";
                expect(eq(first.GetWidth(), kVerticalTabWidth));
                expect(eq(second.GetWidth(), kVerticalTabWidth));
                ctx->ItemClick(kVerticalTabLabels[2]);
                expect(eq(gState->selectedVerticalTab, 2UZ));
            };

            "the theme sets the size of the labels"_test = [] {
                TabLabelStyle& labelStyle  = LookAndFeel::mutableInstance().tabLabelStyle;
                const float    themedScale = labelStyle.fontScale;
                const ImVec2   padding     = ImGui::GetStyle().FramePadding * 2.f;
                const ImVec2   themed      = calculateTabButtonPreferredSize(kTabLabels[0]) - padding;
                labelStyle.fontScale       = 2.f * themedScale;
                const ImVec2 scaled        = calculateTabButtonPreferredSize(kTabLabels[0]) - padding;
                labelStyle.fontScale       = themedScale;
                expect(eq(scaled.y, 2.f * themed.y)) << "the label is twice as high";
                expect(gt(scaled.x, themed.x)) << "and wider";
            };
        };

        ImGuiTest* colorTest = IM_REGISTER_TEST(engine(), "styledwidgets", "color edit with Sheet and Desktop popup styles");

        colorTest->GuiFunc = [](ImGuiTestContext*) {
            LookAndFeel::mutableInstance().choiceMenuStyle = gState->colorEditPopupStyle;
            ImGui::SetNextWindowPos(kWindowPos);
            ImGui::SetNextWindowSize(kWindowSize);
            imw::Window window("Widgets", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            gState->isColorEdited |= colorEdit3("Color", gState->color.data(), ImGuiColorEditFlags_NoInputs);
        };

        colorTest->TestFunc = [](ImGuiTestContext* ctx) {
            ctx->SetRef("//Widgets");
            for (const ChoiceMenuStyle style : {ChoiceMenuStyle::Sheet, ChoiceMenuStyle::Desktop}) {
                gState->colorEditPopupStyle = style;
                gState->color               = kInitialColor;
                const std::string testName  = std::format("opening the color picker popup in the {} style and changing the color value", style == ChoiceMenuStyle::Sheet ? "sheet" : "desktop");
                // a sheet slides in, while a desktop popup is in place at once
                const auto isColorPickerFullyOpen = [style] { return frontmostPopupWindow() != nullptr && (style == ChoiceMenuStyle::Desktop || !gr::od::detail::isAnyPopupSheetAnimating()); };
                boost::ut::test(testName)         = [ctx, &isColorPickerFullyOpen] {
                    gState->isColorEdited = false;
                    ctx->SetRef("//Widgets");
                    ctx->ItemClick("Color/##ColorButton");
                    test::waitUntil(ctx, "the picker is open and does not move", isColorPickerFullyOpen);
                    ctx->SetRef(frontmostPopupWindow());
                    const ImRect saturationValueRect = ctx->ItemInfo("**/sv").RectFull;
                    ctx->MouseMoveToPos(saturationValueRect.Min + saturationValueRect.GetSize() * ImVec2{.9f, .1f});
                    ctx->MouseClick();
                    expect(gState->isColorEdited);
                    expect(gState->color != kInitialColor);
                };
                ctx->PopupCloseAll();
            }

            gState->colorEditPopupStyle                    = ChoiceMenuStyle::Desktop;
            LookAndFeel::mutableInstance().choiceMenuStyle = ChoiceMenuStyle::Desktop;
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "styledwidgets";

    TestApp   app(options);
    TestState state;
    gState = std::addressof(state);
    return app.runTests() ? 0 : 1;
}
