#include "ImGuiTestApp.hpp"

#include "ThemeTestSupport.hpp"

#include "common/LookAndFeel.hpp"
#include "common/ThemeStore.hpp"
#include "components/ThemesDialog.hpp"

#include <boost/ut.hpp>

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace boost;
using namespace gr::od;
using gr::od::test::MemoryThemeBackend;

namespace {
constexpr const char* kPopup          = "Themes##themesDialog";
constexpr const char* kDeletePopup    = "Delete theme##themesDelete";
constexpr const char* kOverwritePopup = "Replace theme##themesOverwrite";

constexpr const char* kMineLight = "schema: 1\nname: Mine\nmode: light\ncolors:\n  window:\n    clear: \"#102030\"\n";
constexpr const char* kMineDark  = "schema: 1\nname: Mine\nmode: dark\ncolors:\n  window:\n    clear: \"#203040\"\n";
constexpr const char* kOtherDark = "schema: 1\nname: Other\nmode: dark\n";

struct DialogVars {
    MemoryThemeBackend*                backend = nullptr;
    std::unique_ptr<theme::ThemeStore> store;
    components::ThemesDialog           dialog;
    struct AppliedTheme {
        std::string name;
        theme::Mode mode;
    };
    std::vector<AppliedTheme> applied;

    DialogVars() {
        auto memory = std::make_unique<MemoryThemeBackend>();
        backend     = memory.get();
        memory->put("mine.light.yaml", kMineLight);
        memory->put("mine.dark.yaml", kMineDark);
        memory->put("other.dark.yaml", kOtherDark);
        store                    = std::make_unique<theme::ThemeStore>(std::move(memory), LookAndFeel::bundledThemeNames());
        dialog.requestApplyTheme = [this](const std::string& name, theme::Mode mode) { applied.push_back({name, mode}); };
    }
};

[[nodiscard]] ImGuiWindow* findPopupWindow(std::string_view name) {
    for (const ImGuiPopupData& popup : ImGui::GetCurrentContext()->OpenPopupStack) {
        if (popup.Window != nullptr && std::string_view(popup.Window->Name) == name) {
            return popup.Window;
        }
    }
    return nullptr;
}

[[nodiscard]] bool isOpen(const char* popup) { return findPopupWindow(popup) != nullptr; }

[[nodiscard]] ImGuiWindow* topPopupWindow() {
    auto& stack = ImGui::GetCurrentContext()->OpenPopupStack;
    return stack.empty() ? nullptr : stack.back().Window;
}

/// opens the dialogue and waits until it lists the themes
ImGuiWindow* openDialog(ImGuiTestContext* ctx, std::string_view themeName = "Classic", LookAndFeel::Style style = LookAndFeel::Style::Light) {
    auto& vars     = ctx->GetVars<DialogVars>();
    auto& look     = LookAndFeel::mutableInstance();
    look.themeName = std::string(themeName);
    look.style     = style;
    look.applyTheme();
    vars.applied.clear();
    vars.dialog.open();
    ImGuiWindow* window = nullptr;
    gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [&window] {
        window = findPopupWindow(kPopup);
        return window != nullptr;
    });
    ctx->SetRef(window);
    gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [&] { return vars.store->isReady() && ctx->ItemExists("**/###themeclassic"); });
    return window;
}

void closeDialog(ImGuiTestContext* ctx) {
    if (isOpen(kPopup)) {
        ctx->KeyPress(ImGuiKey_Escape);
        gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kPopup); });
    }
}

void select(ImGuiTestContext* ctx, const char* key) { ctx->ItemClick(std::format("**/###theme{}", key).c_str()); }

void paste(ImGuiTestContext* ctx, const char* text) {
    ctx->ItemClick("**/Create theme");
    gr::od::test::waitUntil(ctx, "the paste tab is visible", [&] { return ctx->ItemExists("**/##themePaste"); });
    ctx->ItemClick("**/##themePaste");
    ctx->KeyCharsReplace(text);
}

[[nodiscard]] ImRect rectOf(const ImGuiWindow* window) { return {window->Pos, window->Pos + window->Size}; }
} // namespace

class TestApp : public gr::od::test::ImGuiTestApp {
private:
    using gr::od::test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        const auto drawHost = [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            ImGui::SetNextWindowPos({0.f, 0.f});
            ImGui::SetNextWindowSize(ImGui::GetMainViewport()->WorkSize);
            imw::Window window("Host", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
            vars.dialog.draw(*vars.store);
        };

        auto addTest = [&](const char* name, auto&& body) {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "themes", name);
            t->SetVarsDataType<DialogVars>();
            t->GuiFunc  = drawHost;
            t->TestFunc = body;
        };

        addTest("lists bundled and user themes", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            for (const char* key : {"classic", "advanced", "highcontrast", "solarized", "softrounded", "eink", "mine", "other"}) {
                ut::expect(ctx->ItemExists(std::format("**/###theme{}", key).c_str())) << key;
            }
            closeDialog(ctx);
        });

        addTest("mode circles use each existing mode's window and text colours", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            vars.backend->put("mine.light.yaml", "schema: 1\nname: Mine\nmode: light\ncolors:\n  imgui:\n    WindowBg: \"#123456\"\n    Text: \"#ABCDEF\"\n");
            vars.backend->put("mine.dark.yaml", "schema: 1\nname: Mine\nmode: dark\ncolors:\n  imgui:\n    WindowBg: \"#654321\"\n    Text: \"#FEDCBA\"\n");
            vars.backend->put("other.dark.yaml", "schema: 1\nname: Other\nmode: dark\ncolors:\n  imgui:\n    WindowBg: \"#654321\"\n    Text: \"#FEDCBA\"\n");
            vars.backend->put("lightonly.light.yaml", "schema: 1\nname: Light Only\nmode: light\ncolors:\n  imgui:\n    WindowBg: \"#123456\"\n    Text: \"#ABCDEF\"\n");
            for (const auto style : {LookAndFeel::Style::Light, LookAndFeel::Style::Dark}) {
                openDialog(ctx, "Classic", style);
                for (const auto key : {"mine", "other", "lightonly"}) {
                    const auto& item            = ctx->ItemInfo(std::format("**/###theme{}", key).c_str());
                    const auto  hasSwatchColour = [&](std::uint32_t rgb) {
                        const auto& look  = LookAndFeel::instance().themesDialogStyle;
                        const float right = item.RectFull.Max.x - ImGui::GetStyle().FramePadding.x;
                        const float left  = right - 2.f * look.modeSwatchDiameter - look.modeSwatchGap;
                        for (const auto& vertex : item.Window->DrawList->VtxBuffer) {
                            if (vertex.col == rgbToImGuiABGR(rgb) && item.RectFull.Contains(vertex.pos) && vertex.pos.x >= left && vertex.pos.x <= right) {
                                return true;
                            }
                        }
                        return false;
                    };
                    const bool hasLight = std::string_view(key) != "other";
                    const bool hasDark  = std::string_view(key) != "lightonly";
                    ut::expect(hasSwatchColour(0x123456U) == hasLight) << key << " light background";
                    ut::expect(hasSwatchColour(0xABCDEFU) == hasLight) << key << " light border";
                    ut::expect(hasSwatchColour(0x654321U) == hasDark) << key << " dark background";
                    ut::expect(hasSwatchColour(0xFEDCBAU) == hasDark) << key << " dark border";
                }
                closeDialog(ctx);
            }
        });

        addTest("a bundled theme is marked and cannot be deleted", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            select(ctx, "classic");
            ctx->ItemClick("**/Delete"); // disabled: nothing happens
            ut::expect(!isOpen(kDeletePopup));
            ut::expect(ctx->GetVars<DialogVars>().store->list().size() == 2UZ);
            closeDialog(ctx);
        });

        addTest("Apply asks for the selected theme", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            openDialog(ctx);
            select(ctx, "solarized");
            ctx->ItemClick("**/Apply");
            ut::expect(vars.applied.size() == 1UZ && vars.applied.front().name == "Solarized" && vars.applied.front().mode == theme::Mode::light);
            select(ctx, "mine");
            ctx->ItemClick("**/Apply");
            ut::expect(vars.applied.size() == 2UZ && vars.applied.back().name == "Mine" && vars.applied.back().mode == theme::Mode::light);
            closeDialog(ctx);
        });

        addTest("mode buttons change only the pending mode until Apply", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            for (const auto style : {LookAndFeel::Style::Light, LookAndFeel::Style::Dark}) {
                const auto initial = style == LookAndFeel::Style::Light ? theme::Mode::light : theme::Mode::dark;
                const auto other   = initial == theme::Mode::light ? theme::Mode::dark : theme::Mode::light;
                openDialog(ctx, "Classic", style);
                ut::expect(vars.dialog.selectedMode() == initial);
                ut::expect(LookAndFeel::instance().fontNormal()->IsGlyphInFont(0x2713));
                const char* initialButton = initial == theme::Mode::light ? "**/###themeModeLight" : "**/###themeModeDark";
                const char* otherButton   = initial == theme::Mode::light ? "**/###themeModeDark" : "**/###themeModeLight";
                ut::expect(std::string_view(ctx->ItemInfo(initialButton).DebugLabel).starts_with("\u2713 "));
                ut::expect(!std::string_view(ctx->ItemInfo(otherButton).DebugLabel).starts_with("\u2713 "));
                ctx->ItemClick(otherButton);
                ut::expect(vars.dialog.selectedMode() == other);
                gr::od::test::waitUntil(ctx, "the checkmark follows the selected mode", [&] { return std::string_view(ctx->ItemInfo(otherButton).DebugLabel).starts_with("\u2713 "); });
                ut::expect(std::string_view(ctx->ItemInfo(otherButton).DebugLabel).starts_with("\u2713 "));
                ut::expect(!std::string_view(ctx->ItemInfo(initialButton).DebugLabel).starts_with("\u2713 "));
                ut::expect(LookAndFeel::instance().style == style);
                ut::expect(vars.applied.empty());
                select(ctx, "mine");
                ut::expect(vars.dialog.selectedMode() == other);
                ctx->ItemClick("**/Apply");
                ut::expect(vars.applied.size() == 1UZ && vars.applied.front().name == "Mine" && vars.applied.front().mode == other);
                ctx->ItemClick(initial == theme::Mode::light ? "**/###themeModeLight" : "**/###themeModeDark");
                ctx->ItemClick("**/Apply");
                ut::expect(vars.applied.size() == 2UZ && vars.applied.back().mode == initial);
                closeDialog(ctx);
                openDialog(ctx, "Classic", style);
                ut::expect(vars.dialog.selectedMode() == initial) << "reopening resets the pending mode";
                closeDialog(ctx);
            }
        });

        addTest("single-mode themes show only their available mode button", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            vars.backend->put("lightonly.light.yaml", "schema: 1\nname: Light Only\nmode: light\n");
            openDialog(ctx, "Other", LookAndFeel::Style::Light);
            ut::expect(!ctx->ItemExists("**/###themeModeLight"));
            ut::expect(ctx->ItemExists("**/###themeModeDark"));
            ut::expect(vars.dialog.selectedMode() == theme::Mode::dark);
            ut::expect(LookAndFeel::instance().style == LookAndFeel::Style::Light);
            ctx->ItemClick("**/###themeModeDark");
            ctx->ItemClick("**/Apply");
            ut::expect(vars.applied.size() == 1UZ && vars.applied.front().name == "Other" && vars.applied.front().mode == theme::Mode::dark);
            select(ctx, "lightonly");
            ut::expect(ctx->ItemExists("**/###themeModeLight"));
            ut::expect(!ctx->ItemExists("**/###themeModeDark"));
            ut::expect(vars.dialog.selectedMode() == theme::Mode::light);
            ctx->ItemClick("**/###themeModeLight");
            ctx->ItemClick("**/Apply");
            ut::expect(vars.applied.size() == 2UZ && vars.applied.back().name == "Light Only" && vars.applied.back().mode == theme::Mode::light);
            closeDialog(ctx);
        });

        addTest("the bundled E-Ink theme offers only its checked Light button", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            openDialog(ctx, "E-Ink", LookAndFeel::Style::Dark);
            ut::expect(ctx->ItemExists("**/###themeeink"));
            ut::expect(ctx->ItemExists("**/###themeModeLight"));
            ut::expect(!ctx->ItemExists("**/###themeModeDark"));
            ut::expect(vars.dialog.selectedMode() == theme::Mode::light);
            ut::expect(std::string_view(ctx->ItemInfo("**/###themeModeLight").DebugLabel).starts_with("\u2713 Light"));
            ctx->ItemClick("**/Apply");
            ut::expect(vars.applied.size() == 1UZ && vars.applied.front().name == "E-Ink" && vars.applied.front().mode == theme::Mode::light);
            closeDialog(ctx);
        });

        addTest("the two tabs share the header row with Close", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            const auto& available = ctx->ItemInfo("**/Available themes");
            const auto& create    = ctx->ItemInfo("**/Create theme");
            const auto& close     = ctx->ItemInfo("**/Close");
            ut::expect(std::abs(available.RectFull.Min.y - close.RectFull.Min.y) < 1.f);
            ut::expect(std::abs(create.RectFull.Min.y - close.RectFull.Min.y) < 1.f);
            ut::expect(available.RectFull.Max.x <= create.RectFull.Min.x);
            ut::expect(create.RectFull.Max.x < close.RectFull.Min.x);
            closeDialog(ctx);
        });

        addTest("Apply and Delete are right-aligned in the available themes tab", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            const auto& apply  = ctx->ItemInfo("**/Apply");
            const auto& remove = ctx->ItemInfo("**/Delete");
            ut::expect(apply.RectFull.Min.x < remove.RectFull.Min.x);
            ut::expect(std::abs(remove.RectFull.Max.x - remove.Window->WorkRect.Max.x) < 1.f);
            closeDialog(ctx);
        });

        addTest("Create theme replaces the list and preserves text across tab switches", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            openDialog(ctx);
            ut::expect(ctx->ItemExists("**/Available themes"));
            ut::expect(ctx->ItemExists("**/Create theme"));
            ut::expect(!ctx->ItemExists("**/##themePaste"));
            paste(ctx, "schema: 1\nname: Tabbed\nmode: light\n");
            ut::expect(!ctx->ItemExists("**/###themeclassic"));
            ut::expect(!ctx->ItemExists("**/Apply"));
            ctx->ItemClick("**/Available themes");
            gr::od::test::waitUntil(ctx, "the available themes tab is visible", [&] { return ctx->ItemExists("**/Apply"); });
            ut::expect(ctx->ItemExists("**/###themeclassic"));
            ut::expect(!ctx->ItemExists("**/##themePaste"));
            ctx->ItemClick("**/Create theme");
            gr::od::test::waitUntil(ctx, "the paste tab is visible", [&] { return ctx->ItemExists("**/##themePaste"); });
            ctx->ItemClick("**/Save as a new theme");
            gr::od::test::waitUntil(ctx, "the pasted theme has been saved", [&] { return vars.store->find("Tabbed", theme::Mode::light) != nullptr; });
            ut::expect(vars.dialog.selected() == "Tabbed");
            closeDialog(ctx);
            openDialog(ctx);
            ut::expect(ctx->ItemExists("**/Apply"));
            ut::expect(!ctx->ItemExists("**/##themePaste"));
            closeDialog(ctx);
        });

        addTest("a valid pasted theme can be saved and is then listed and selected", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            openDialog(ctx);
            paste(ctx, "schema: 1\nname: Pasted\nmode: dark\ncolors:\n  window:\n    clear: \"#ABCDEF\"\n");
            ctx->ItemClick("**/Save as a new theme");
            gr::od::test::waitUntil(ctx, "the pasted theme has been saved", [&] { return vars.store->find("Pasted", theme::Mode::dark) != nullptr; });
            ctx->ItemClick("**/Available themes");
            gr::od::test::waitUntil(ctx, "the saved theme is listed", [&] { return ctx->ItemExists("**/###themepasted"); });
            ut::expect(vars.dialog.selected() == "Pasted");
            ut::expect(vars.backend->files.contains("pasted.dark.yaml"));
            closeDialog(ctx);
        });

        addTest("an invalid paste cannot be saved", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            openDialog(ctx);
            const auto before = vars.store->list().size();
            paste(ctx, "schema: 3\nname: Broken\nmode: dark\n");
            ctx->ItemClick("**/Save as a new theme"); // disabled
            ut::expect(vars.store->list().size() == before);
            ut::expect(vars.store->find("Broken", theme::Mode::dark) == nullptr);
            paste(ctx, "schema: 1\nmode: dark\n"); // valid, but nameless
            ctx->ItemClick("**/Save as a new theme");
            ut::expect(vars.store->list().size() == before);
            closeDialog(ctx);
        });

        addTest("saving over an existing theme asks first", [](ImGuiTestContext* ctx) {
            auto&             vars        = ctx->GetVars<DialogVars>();
            ImGuiWindow*      dialog      = openDialog(ctx);
            const std::string replacement = "schema: 1\nname: Mine\nmode: light\ncolors:\n  window:\n    clear: \"#FFFFFF\"\n";

            paste(ctx, replacement.c_str());
            ctx->ItemClick("**/Save as a new theme");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return isOpen(kOverwritePopup); });
            ctx->SetRef(topPopupWindow());
            ctx->ItemClick("Cancel");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kOverwritePopup); });
            ctx->SetRef(dialog);
            ut::expect(vars.backend->files["mine.light.yaml"] == kMineLight) << "cancelled: untouched";

            ctx->ItemClick("**/Save as a new theme");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return isOpen(kOverwritePopup); });
            ctx->SetRef(topPopupWindow());
            ctx->ItemClick("Replace");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kOverwritePopup); });
            ctx->SetRef(dialog);
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [&] { return vars.backend->files["mine.light.yaml"] == replacement; });
            closeDialog(ctx);
        });

        addTest("deleting a user theme asks first", [](ImGuiTestContext* ctx) {
            auto&        vars   = ctx->GetVars<DialogVars>();
            ImGuiWindow* dialog = openDialog(ctx);

            select(ctx, "other");
            ctx->ItemClick("**/Delete");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return isOpen(kDeletePopup); });
            ctx->SetRef(topPopupWindow());
            ctx->ItemClick("Cancel");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kDeletePopup); });
            ctx->SetRef(dialog);
            ut::expect(vars.store->find("Other", theme::Mode::dark) != nullptr);

            ctx->ItemClick("**/Delete");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return isOpen(kDeletePopup); });
            ctx->SetRef(topPopupWindow());
            ctx->ItemClick("Delete");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kDeletePopup); });
            ctx->SetRef(dialog);
            ut::expect(vars.store->find("Other", theme::Mode::dark) == nullptr);
            ut::expect(!vars.backend->files.contains("other.dark.yaml"));
            ut::expect(vars.applied.empty()) << "it was not the active theme";
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [&] { return !ctx->ItemExists("**/###themeother"); });
            closeDialog(ctx);
        });

        addTest("deleting the active theme switches back to Advanced", [](ImGuiTestContext* ctx) {
            auto&        vars   = ctx->GetVars<DialogVars>();
            ImGuiWindow* dialog = openDialog(ctx, "Mine");
            ut::expect(vars.dialog.selected() == "Mine");
            ctx->ItemClick("**/###themeModeDark");
            ut::expect(vars.dialog.selectedMode() == theme::Mode::dark);
            ctx->ItemClick("**/Delete");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return isOpen(kDeletePopup); });
            ctx->SetRef(topPopupWindow());
            ctx->ItemClick("Delete");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kDeletePopup); });
            ctx->SetRef(dialog);
            ut::expect(vars.applied.size() == 1UZ && vars.applied.front().name == "Advanced" && vars.applied.front().mode == theme::Mode::light);
            ut::expect(vars.dialog.selectedMode() == theme::Mode::light);
            closeDialog(ctx);
        });

        addTest("Close and Escape both close the dialogue", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            ctx->ItemClick("**/Close");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kPopup); });
            openDialog(ctx);
            ctx->KeyPress(ImGuiKey_Escape);
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kPopup); });
        });

        addTest("Escape closes only the confirmation while one is open", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            select(ctx, "other");
            ctx->ItemClick("**/Delete");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return isOpen(kDeletePopup); });
            ctx->KeyPress(ImGuiKey_Escape);
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kDeletePopup); });
            ut::expect(isOpen(kPopup));
            closeDialog(ctx);
        });

        addTest("the dialogue stacks when compact", [](ImGuiTestContext* ctx) {
            auto&      look            = LookAndFeel::mutableInstance();
            const auto enter           = look.compactEnterShortSide;
            const auto leave           = look.compactLeaveShortSide;
            look.compactEnterShortSide = 4000.f; // the host updates the form factor every frame: make this window count as small
            look.compactLeaveShortSide = 4100.f;
            openDialog(ctx);
            const auto& listItem = ctx->ItemInfo("**/###themeclassic");
            const auto& details  = ctx->ItemInfo("**/Apply");
            ut::expect(details.Window->Pos.y >= listItem.Window->Pos.y + listItem.Window->Size.y);
            ut::expect(!ctx->ItemExists("**/##themePaste"));
            ctx->ItemClick("**/Create theme");
            gr::od::test::waitUntil(ctx, "the create theme tab is visible", [&] { return ctx->ItemExists("**/##themePaste"); });
            ut::expect(!ctx->ItemExists("**/###themeclassic"));
            closeDialog(ctx);
            look.compactEnterShortSide = enter;
            look.compactLeaveShortSide = leave;
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !gAppState.compact; });
            openDialog(ctx);
            const auto& wideListItem = ctx->ItemInfo("**/###themeclassic");
            const auto& wideDetails  = ctx->ItemInfo("**/Apply");
            ut::expect(wideDetails.Window->Pos.x >= wideListItem.Window->Pos.x + wideListItem.Window->Size.x);
            ut::expect(!ctx->ItemExists("**/##themePaste"));
            closeDialog(ctx);
        });

        addTest("the dialogue is drawn in the active theme", [](ImGuiTestContext* ctx) {
            std::vector<std::vector<unsigned int>> shots;
            for (const auto& [theme, style] : {std::pair{"Classic", LookAndFeel::Style::Dark}, std::pair{"Advanced", LookAndFeel::Style::Light}, std::pair{"High Contrast", LookAndFeel::Style::Dark}}) {
                ImGuiWindow* window = openDialog(ctx, theme, style);
                captureScreenshot(*ctx, rectOf(window));
                const auto pixels = capturePixels(*ctx, rectOf(window));
                ut::expect(pixels.width > 0 && pixels.height > 0);
                shots.push_back(pixels.rgba);
                closeDialog(ctx);
            }
            ut::expect(shots[0] != shots[1]);
            ut::expect(shots[1] != shots[2]);
            ut::expect(shots[0] != shots[2]);
            LookAndFeel::mutableInstance().themeName = "Classic";
            LookAndFeel::mutableInstance().style     = LookAndFeel::Style::Light;
            LookAndFeel::mutableInstance().applyTheme();
        });
    }
};

int main(int argc, char* argv[]) {
    auto options             = gr::od::test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "themes";

    TestApp app(options);
    return app.runTests() ? 0 : 1;
}
