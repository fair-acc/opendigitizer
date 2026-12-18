#include "ImGuiTestApp.hpp"

#include "ThemeTestSupport.hpp"

#include "common/LookAndFeel.hpp"
#include "common/ThemeStore.hpp"
#include "components/ThemesDialog.hpp"

#include <boost/ut.hpp>

#include <gnuradio-4.0/meta/utils.hpp>

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace boost;
using namespace gr::od;
using gr::od::test::MemoryThemeBackend;
using gr::od::test::TemporaryDirectory;

namespace {
constexpr const char* kPopup          = "Themes##themesDialog";
constexpr const char* kDeletePopup    = "Delete theme##themesDelete";
constexpr const char* kOverwritePopup = "Replace theme##themesOverwrite";
constexpr const char* kExportPopup    = "Save theme to file##themeExport";
constexpr const char* kClose          = "**/\u2716";

constexpr const char* kMineLight = "schema: 1\nname: Mine\nmode: light\npalette:\n  window:\n    clear: \"#102030\"\n";
constexpr const char* kMineDark  = "schema: 1\nname: Mine\nmode: dark\npalette:\n  window:\n    clear: \"#203040\"\n";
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
        store                    = std::make_unique<theme::ThemeStore>(std::move(memory), LookAndFeel::bundledThemeNames(), LookAndFeel::themeSchema());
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
ImGuiWindow* openDialog(ImGuiTestContext* ctx, std::string_view themeName = "Default", theme::Mode themeMode = theme::Mode::Light) {
    auto& vars     = ctx->GetVars<DialogVars>();
    auto& look     = LookAndFeel::mutableInstance();
    look.themeName = std::string(themeName);
    look.themeMode = themeMode;
    look.applyTheme();
    vars.applied.clear();
    vars.dialog.open();
    ImGuiWindow* window = nullptr;
    gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [&window] {
        window = findPopupWindow(kPopup);
        return window != nullptr;
    });
    ctx->SetRef(window);
    gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [&] { return vars.store->isReady() && ctx->ItemExists("**/###themedefault"); });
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
    ctx->ItemClick("**/Edit theme");
    ctx->ItemClick("**/YAML");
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
            for (const char* key : {"default", "mine", "other"}) {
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
            for (const auto themeMode : {theme::Mode::Light, theme::Mode::Dark}) {
                openDialog(ctx, "Default", themeMode);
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

        addTest("a bundled theme cannot be deleted", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            select(ctx, "default");
            ctx->ItemClick("**/###themeDelete"); // disabled: nothing happens
            ut::expect(!isOpen(kDeletePopup));
            ut::expect(ctx->GetVars<DialogVars>().store->list().size() == 2UZ);
            closeDialog(ctx);
        });

        addTest("selecting a theme applies it at once, in the selected mode", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            openDialog(ctx);
            select(ctx, "default");
            ut::expect(vars.applied.empty()) << "it is the active theme already";
            select(ctx, "mine");
            ut::expect(vars.applied.size() == 1UZ && vars.applied.back().name == "Mine" && vars.applied.back().mode == theme::Mode::Light);
            ut::expect(vars.dialog.selectedTheme() == "Mine");
            select(ctx, "default");
            ut::expect(vars.applied.size() == 2UZ && vars.applied.back().name == "Default" && vars.applied.back().mode == theme::Mode::Light);
            select(ctx, "default");
            ut::expect(vars.applied.size() == 2UZ) << "selecting the selected theme again changes nothing";
            closeDialog(ctx);
        });

        addTest("a mode button applies the mode at once and moves the checkmark", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            ut::expect(LookAndFeel::instance().fontNormal()->IsGlyphInFont(0x2713));
            for (const auto themeMode : {theme::Mode::Light, theme::Mode::Dark}) {
                const auto  other         = themeMode == theme::Mode::Light ? theme::Mode::Dark : theme::Mode::Light;
                const char* initialButton = themeMode == theme::Mode::Light ? "**/###themeModeLight" : "**/###themeModeDark";
                const char* otherButton   = themeMode == theme::Mode::Light ? "**/###themeModeDark" : "**/###themeModeLight";
                openDialog(ctx, "Default", themeMode);
                ut::expect(vars.dialog.selectedMode() == themeMode);
                ut::expect(std::string_view(ctx->ItemInfo(initialButton).DebugLabel).starts_with("\u2713 "));
                ut::expect(!std::string_view(ctx->ItemInfo(otherButton).DebugLabel).starts_with("\u2713 "));

                ctx->ItemClick(otherButton);
                ut::expect(vars.dialog.selectedMode() == other);
                ut::expect(vars.applied.size() == 1UZ && vars.applied.back().name == "Default" && vars.applied.back().mode == other);
                gr::od::test::waitUntil(ctx, "the checkmark follows the selected mode", [&] { return std::string_view(ctx->ItemInfo(otherButton).DebugLabel).starts_with("\u2713 "); });
                ut::expect(!std::string_view(ctx->ItemInfo(initialButton).DebugLabel).starts_with("\u2713 "));

                select(ctx, "mine");
                ut::expect(vars.dialog.selectedMode() == other) << "the mode is kept when another theme is selected";
                ut::expect(vars.applied.size() == 2UZ && vars.applied.back().name == "Mine" && vars.applied.back().mode == other);

                closeDialog(ctx);
                openDialog(ctx, "Default", themeMode);
                ut::expect(vars.dialog.selectedMode() == themeMode) << "reopening starts from the applied mode";
                closeDialog(ctx);
            }
        });

        addTest("single-mode themes show only their available mode button", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            vars.backend->put("lightonly.light.yaml", "schema: 1\nname: Light Only\nmode: light\n");
            openDialog(ctx, "Other", theme::Mode::Light);
            ut::expect(!ctx->ItemExists("**/###themeModeLight"));
            ut::expect(ctx->ItemExists("**/###themeModeDark"));
            ut::expect(vars.dialog.selectedMode() == theme::Mode::Dark);
            ut::expect(LookAndFeel::instance().themeMode == theme::Mode::Light);

            select(ctx, "lightonly");
            ut::expect(ctx->ItemExists("**/###themeModeLight"));
            ut::expect(!ctx->ItemExists("**/###themeModeDark"));
            ut::expect(vars.dialog.selectedMode() == theme::Mode::Light);
            ut::expect(vars.applied.size() == 1UZ && vars.applied.back().name == "Light Only" && vars.applied.back().mode == theme::Mode::Light) << "a theme without the selected mode is applied in the one it has";
            closeDialog(ctx);
        });

        addTest("the two tabs share the header row with the close button", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            const auto& available = ctx->ItemInfo("**/Available themes");
            const auto& create    = ctx->ItemInfo("**/Edit theme");
            const auto& close     = ctx->ItemInfo(kClose);
            ut::expect(std::abs(available.RectFull.Min.y - close.RectFull.Min.y) < 1.f);
            ut::expect(std::abs(create.RectFull.Min.y - close.RectFull.Min.y) < 1.f);
            ut::expect(available.RectFull.Max.x <= create.RectFull.Min.x);
            ut::expect(create.RectFull.Max.x < close.RectFull.Min.x);
            closeDialog(ctx);
        });

        addTest("the mode buttons, export and delete share a row, with export and delete at the right end", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            const auto& mode         = ctx->ItemInfo("**/###themeModeLight");
            const auto& exportButton = ctx->ItemInfo("**/###themeExport");
            const auto& deleteButton = ctx->ItemInfo("**/###themeDelete");
            ut::expect(std::abs(mode.RectFull.Min.y - exportButton.RectFull.Min.y) < 1.f);
            ut::expect(std::abs(mode.RectFull.Min.y - deleteButton.RectFull.Min.y) < 1.f);
            ut::expect(mode.RectFull.Max.x < exportButton.RectFull.Min.x);
            ut::expect(exportButton.RectFull.Max.x < deleteButton.RectFull.Min.x);
            ut::expect(std::abs(deleteButton.RectFull.Max.x - deleteButton.Window->WorkRect.Max.x) < 1.f);
            closeDialog(ctx);
        });

        addTest("export saves the source of the selected theme and mode to the chosen file", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            select(ctx, "mine");
            ctx->ItemClick("**/###themeModeDark");
            const TemporaryDirectory directory;
            const auto               path = directory.path / "theme.yaml";

            ctx->ItemClick("**/###themeExport");
            gr::od::test::waitUntil(ctx, "the export popup is open", [] { return isOpen(kExportPopup); });
            ctx->SetRef(topPopupWindow());
            ctx->ItemInputValue("##themeExportPath", path.string().c_str());
            gr::od::test::waitUntil(ctx, "the file is written", [&path] {
                std::ifstream     stream(path);
                std::stringstream contents;
                contents << stream.rdbuf();
                return contents.str() == kMineDark;
            });
            gr::od::test::waitUntil(ctx, "the export popup is closed", [] { return !isOpen(kExportPopup); });
            closeDialog(ctx);
        });

        addTest("cancelling the export keeps the dialogue open and writes nothing", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            select(ctx, "mine");
            ctx->ItemClick("**/###themeExport");
            gr::od::test::waitUntil(ctx, "the export popup is open", [] { return isOpen(kExportPopup); });
            ctx->KeyPress(ImGuiKey_Escape);
            gr::od::test::waitUntil(ctx, "the export popup is closed", [] { return !isOpen(kExportPopup); });
            ut::expect(isOpen(kPopup)) << "the Escape that cancels the export does not also close the dialogue";
            closeDialog(ctx);
        });

        addTest("Edit theme replaces the list and preserves text across tab switches", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            openDialog(ctx);
            ut::expect(ctx->ItemExists("**/Available themes"));
            ut::expect(ctx->ItemExists("**/Edit theme"));
            ut::expect(!ctx->ItemExists("**/##themePaste"));
            paste(ctx, "schema: 1\nname: Tabbed\nmode: light\n");
            ut::expect(!ctx->ItemExists("**/###themedefault"));
            ut::expect(!ctx->ItemExists("**/###themeDelete"));
            ctx->ItemClick("**/Available themes");
            gr::od::test::waitUntil(ctx, "the available themes tab is visible", [&] { return ctx->ItemExists("**/###themeDelete"); });
            ut::expect(ctx->ItemExists("**/###themedefault"));
            ut::expect(!ctx->ItemExists("**/##themePaste"));
            ctx->ItemClick("**/Edit theme");
            ctx->ItemClick("**/YAML");
            gr::od::test::waitUntil(ctx, "the paste tab is visible", [&] { return ctx->ItemExists("**/##themePaste"); });
            ctx->ItemClick("**/Save as a new theme");
            gr::od::test::waitUntil(ctx, "the pasted theme has been saved", [&] { return vars.store->find("Tabbed", theme::Mode::Light) != nullptr; });
            ut::expect(vars.dialog.selectedTheme() == "Tabbed");
            closeDialog(ctx);
            openDialog(ctx);
            ut::expect(ctx->ItemExists("**/###themeDelete"));
            ut::expect(!ctx->ItemExists("**/##themePaste"));
            closeDialog(ctx);
        });

        addTest("the form edits the theme's YAML key by key, and a key it gives goes back to Default's", [](ImGuiTestContext* ctx) {
            auto& vars  = ctx->GetVars<DialogVars>();
            std::ignore = openDialog(ctx);
            paste(ctx, "schema: 1\nname: Formed\nmode: light\n");
            ctx->ItemClick("**/Form");
            gr::od::test::waitUntil(ctx, "the form is visible", [&] { return ctx->ItemExists("**/##themeFormFilter"); });
            ctx->ItemInputValue("**/##themeFormFilter", "widget.pillShapedFrames");
            gr::od::test::waitUntil(ctx, "the filtered key is shown", [&] { return ctx->ItemExists("**/##boolean"); });
            ctx->ItemClick("**/##boolean");
            gr::od::test::waitUntil(ctx, "the YAML has the key", [&] { return vars.dialog.pasteText().contains("pillShapedFrames: true"); });
            ut::expect(vars.dialog.pasteText().contains("name: \"Formed\""));
            ctx->ItemClick("**/\u{2716}##themeKeyReset");
            gr::od::test::waitUntil(ctx, "the YAML no longer has the key", [&] { return !vars.dialog.pasteText().contains("pillShapedFrames"); });
            closeDialog(ctx);
        });

        addTest("a form edit keeps a !! in the theme's name and the form stays", [](ImGuiTestContext* ctx) {
            auto& vars  = ctx->GetVars<DialogVars>();
            std::ignore = openDialog(ctx);
            paste(ctx, "schema: 1\nname: \"Bang!!\"\nmode: light\n");
            ctx->ItemClick("**/Form");
            gr::od::test::waitUntil(ctx, "the form is visible", [&] { return ctx->ItemExists("**/##themeFormFilter"); });
            ctx->ItemInputValue("**/##themeFormFilter", "widget.pillShapedFrames");
            gr::od::test::waitUntil(ctx, "the filtered key is shown", [&] { return ctx->ItemExists("**/##boolean"); });
            ctx->ItemClick("**/##boolean");
            gr::od::test::waitUntil(ctx, "the YAML has the key", [&] { return vars.dialog.pasteText().contains("pillShapedFrames: true"); });
            ut::expect(vars.dialog.pasteText().contains("name: \"Bang!!\"")) << vars.dialog.pasteText();
            ut::expect(ctx->ItemExists("**/##boolean"));
            closeDialog(ctx);
        });

        addTest("the graph preview choices are the session's: a theme apply keeps them, the maximum stays within its bounds", [](ImGuiTestContext* ctx) {
            gr::on_scope_exit resetSessionChoices = [] {
                gAppState.graphPreviewStyle.reset();
                gAppState.graphPreviewMaxCount.reset();
            };
            openDialog(ctx);
            ctx->ItemClick("**/###graphPreviewStyleDisabled");
            ut::expect(gAppState.graphPreviewStyle == GraphPreviewStyle::Disabled);
            LookAndFeel::mutableInstance().applyTheme();
            ut::expect(LookAndFeel::instance().flowgraph.graphPreviewStyle != GraphPreviewStyle::Disabled) << "Default's own style";
            gr::od::test::waitUntil(ctx, "the checkmark stays on the session's choice", [&] { return std::string_view(ctx->ItemInfo("**/###graphPreviewStyleDisabled").DebugLabel).starts_with("\u2713 "); });
            ut::expect(gAppState.graphPreviewStyle == GraphPreviewStyle::Disabled);

            ctx->ItemInputValue("**/##graphPreviewMaxCount", 999999);
            ut::expect(gAppState.graphPreviewMaxCount == kMaxGraphPreviewCount);
            ctx->ItemInputValue("**/##graphPreviewMaxCount", 0);
            ut::expect(gAppState.graphPreviewMaxCount == 1UZ);
            LookAndFeel::mutableInstance().applyTheme();
            ut::expect(gAppState.graphPreviewMaxCount == 1UZ);
            closeDialog(ctx);
        });

        addTest("activating a theme puts its source into the Edit theme tab", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            openDialog(ctx);
            ut::expect(vars.dialog.pasteText().contains("name: Default") && vars.dialog.pasteText().contains("mode: light")) << "the Edit theme tab starts from the active theme";

            select(ctx, "mine");
            ut::expect(vars.dialog.pasteText() == kMineLight);
            ctx->ItemClick("**/###themeModeDark");
            ut::expect(vars.dialog.pasteText() == kMineDark) << "the source of the activated mode";
            select(ctx, "default");
            ut::expect(vars.dialog.pasteText().contains("name: Default") && vars.dialog.pasteText().contains("mode: dark")) << "a bundled theme's source";

            ctx->ItemClick("**/Edit theme");
            ctx->ItemClick("**/YAML");
            gr::od::test::waitUntil(ctx, "the paste tab shows the source", [&] { return ctx->ItemExists("**/##themePaste"); });
            paste(ctx, "schema: 1\nname: Typed\nmode: light\n");
            ut::expect(vars.dialog.pasteText().contains("name: Typed"));
            ctx->ItemClick("**/Available themes");
            gr::od::test::waitUntil(ctx, "the available themes tab is visible", [&] { return ctx->ItemExists("**/###themeDelete"); });
            select(ctx, "mine");
            ut::expect(vars.dialog.pasteText() == kMineDark) << "activating a theme replaces what was typed";
            closeDialog(ctx);
        });

        addTest("a valid pasted theme can be saved and is then listed and selected", [](ImGuiTestContext* ctx) {
            auto& vars = ctx->GetVars<DialogVars>();
            openDialog(ctx);
            paste(ctx, "schema: 1\nname: Pasted\nmode: dark\npalette:\n  window:\n    clear: \"#ABCDEF\"\n");
            ctx->ItemClick("**/Save as a new theme");
            gr::od::test::waitUntil(ctx, "the pasted theme has been saved", [&] { return vars.store->find("Pasted", theme::Mode::Dark) != nullptr; });
            ctx->ItemClick("**/Available themes");
            gr::od::test::waitUntil(ctx, "the saved theme is listed", [&] { return ctx->ItemExists("**/###themepasted"); });
            ut::expect(vars.dialog.selectedTheme() == "Pasted");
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
            ut::expect(vars.store->find("Broken", theme::Mode::Dark) == nullptr);
            paste(ctx, "schema: 1\nmode: dark\n"); // valid, but nameless
            ctx->ItemClick("**/Save as a new theme");
            ut::expect(vars.store->list().size() == before);
            closeDialog(ctx);
        });

        addTest("saving over an existing theme asks first", [](ImGuiTestContext* ctx) {
            auto&             vars        = ctx->GetVars<DialogVars>();
            ImGuiWindow*      dialog      = openDialog(ctx);
            const std::string replacement = "schema: 1\nname: Mine\nmode: light\npalette:\n  window:\n    clear: \"#FFFFFF\"\n";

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
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [&] { return vars.backend->files["mine.light.yaml"].contains("clear: \"#FFFFFF\""); }); // written with what differs from Default only
            closeDialog(ctx);
        });

        addTest("deleting a user theme asks first, then applies Default", [](ImGuiTestContext* ctx) {
            auto&        vars   = ctx->GetVars<DialogVars>();
            ImGuiWindow* dialog = openDialog(ctx);

            select(ctx, "other");
            vars.applied.clear();
            ctx->ItemClick("**/###themeDelete");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return isOpen(kDeletePopup); });
            ctx->SetRef(topPopupWindow());
            ctx->ItemClick("Cancel");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kDeletePopup); });
            ctx->SetRef(dialog);
            ut::expect(vars.store->find("Other", theme::Mode::Dark) != nullptr);
            ut::expect(vars.applied.empty()) << "cancelled";

            ctx->ItemClick("**/###themeDelete");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return isOpen(kDeletePopup); });
            ctx->SetRef(topPopupWindow());
            ctx->ItemClick("Delete");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kDeletePopup); });
            ctx->SetRef(dialog);
            ut::expect(vars.store->find("Other", theme::Mode::Dark) == nullptr);
            ut::expect(!vars.backend->files.contains("other.dark.yaml"));
            ut::expect(!vars.applied.empty() && vars.applied.back().name == "Default");
            ut::expect(vars.dialog.selectedTheme() == "Default");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [&] { return !ctx->ItemExists("**/###themeother"); });
            closeDialog(ctx);
        });

        addTest("deleting the active theme keeps the selected mode", [](ImGuiTestContext* ctx) {
            auto&        vars   = ctx->GetVars<DialogVars>();
            ImGuiWindow* dialog = openDialog(ctx, "Mine");
            ut::expect(vars.dialog.selectedTheme() == "Mine");
            ctx->ItemClick("**/###themeModeDark");
            ut::expect(vars.dialog.selectedMode() == theme::Mode::Dark);
            vars.applied.clear();
            ctx->ItemClick("**/###themeDelete");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return isOpen(kDeletePopup); });
            ctx->SetRef(topPopupWindow());
            ctx->ItemClick("Delete");
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kDeletePopup); });
            ctx->SetRef(dialog);
            ut::expect(vars.applied.size() == 1UZ && vars.applied.back().name == "Default" && vars.applied.back().mode == theme::Mode::Dark);
            ut::expect(vars.dialog.selectedMode() == theme::Mode::Dark);
            closeDialog(ctx);
        });

        addTest("the close button and Escape both close the dialogue", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            ctx->ItemClick(kClose);
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kPopup); });
            openDialog(ctx);
            ctx->KeyPress(ImGuiKey_Escape);
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !isOpen(kPopup); });
        });

        addTest("Escape closes only the confirmation while one is open", [](ImGuiTestContext* ctx) {
            openDialog(ctx);
            select(ctx, "other");
            ctx->ItemClick("**/###themeDelete");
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
            const auto& listItem = ctx->ItemInfo("**/###themedefault");
            const auto& details  = ctx->ItemInfo("**/###themeDelete");
            ut::expect(details.Window->Pos.y >= listItem.Window->Pos.y + listItem.Window->Size.y);
            ut::expect(!ctx->ItemExists("**/##themePaste"));
            ctx->ItemClick("**/Edit theme");
            ctx->ItemClick("**/YAML");
            gr::od::test::waitUntil(ctx, "the create theme tab is visible", [&] { return ctx->ItemExists("**/##themePaste"); });
            ut::expect(!ctx->ItemExists("**/###themedefault"));
            closeDialog(ctx);
            look.compactEnterShortSide = enter;
            look.compactLeaveShortSide = leave;
            gr::od::test::waitUntil(ctx, "the theme dialogue reaches its expected state", [] { return !gAppState.compact; });
            openDialog(ctx);
            const auto& wideListItem = ctx->ItemInfo("**/###themedefault");
            const auto& wideDetails  = ctx->ItemInfo("**/###themeDelete");
            ut::expect(wideDetails.Window->Pos.x >= wideListItem.Window->Pos.x + wideListItem.Window->Size.x);
            ut::expect(!ctx->ItemExists("**/##themePaste"));
            closeDialog(ctx);
        });

        addTest("the dialogue is drawn in the active theme mode", [](ImGuiTestContext* ctx) {
            std::vector<std::vector<unsigned int>> shots;
            for (const auto themeMode : {theme::Mode::Dark, theme::Mode::Light}) {
                ImGuiWindow* window = openDialog(ctx, "Default", themeMode);
                captureScreenshot(*ctx, rectOf(window));
                const auto pixels = capturePixels(*ctx, rectOf(window));
                ut::expect(pixels.width > 0 && pixels.height > 0);
                shots.push_back(pixels.rgba);
                closeDialog(ctx);
            }
            ut::expect(shots[0] != shots[1]);
            LookAndFeel::mutableInstance().themeName = "Default";
            LookAndFeel::mutableInstance().themeMode = theme::Mode::Light;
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
