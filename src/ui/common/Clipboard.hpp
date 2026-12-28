#ifndef OPENDIGITIZER_UI_COMMON_CLIPBOARD_HPP
#define OPENDIGITIZER_UI_COMMON_CLIPBOARD_HPP

#include <cstdlib>
#include <optional>
#include <string>
#include <utility>

#include <imgui.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

/// ImGui's clipboard on the system's: natively SDL's; in a browser, whose SDL3 port keeps copied text to itself, a copy
/// also writes `navigator.clipboard` and Ctrl+V takes what the browser pastes
namespace gr::od::clipboard {

#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE inline char __em_lib_deps_od_clipboard[] __attribute__((section("em_lib_deps"), aligned(1))) = "$stringToNewUTF8,$UTF8ToString";

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdollar-in-identifier-extension"
// clang-format off
inline std::optional<std::string> takeFromBrowser(char* utf8) {
    if (utf8 == nullptr) {
        return std::nullopt;
    }
    std::string text(utf8);
    std::free(utf8);
    return text;
}

/// after ImGui_ImplSDL3_InitForOpenGL(), whose clipboard functions it replaces
inline void install() {
    MAIN_THREAD_EM_ASM({ (() => {
        globalThis.odClipboard = { text: "", pasted: null };
        document.addEventListener("paste", (event) => { globalThis.odClipboard.text = event.clipboardData?.getData("text/plain") ?? globalThis.odClipboard.text; }, true);
    })(); });
    ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) {
        MAIN_THREAD_EM_ASM({ (() => {
            globalThis.odClipboard.text = UTF8ToString($0);
            navigator.clipboard?.writeText(globalThis.odClipboard.text).catch((error) => console.warn("copy to the clipboard: " + error.message));
        })(); }, text);
    };
    ImGui::GetPlatformIO().Platform_GetClipboardTextFn = [](ImGuiContext*) {
        static std::string text;
        text = takeFromBrowser(static_cast<char*>(MAIN_THREAD_EM_ASM_PTR({ return stringToNewUTF8(globalThis.odClipboard.text); }))).value_or("");
        return text.c_str();
    };
}

/// the clipboard's text, for `takePasted()`, empty when the browser refuses it; the browser may ask the user first
inline void requestPaste() {
    MAIN_THREAD_EM_ASM({ navigator.clipboard?.readText().then((text) => { globalThis.odClipboard.text = text; globalThis.odClipboard.pasted = text; }, (error) => { console.warn("paste from the clipboard: " + error.message); globalThis.odClipboard.pasted = ""; }); });
}

[[nodiscard]] inline std::optional<std::string> takePasted() {
    return takeFromBrowser(static_cast<char*>(MAIN_THREAD_EM_ASM_PTR({ return (() => {
        const pasted = globalThis.odClipboard.pasted;
        globalThis.odClipboard.pasted = null;
        return pasted === null ? 0 : stringToNewUTF8(pasted);
    })(); })));
}
// clang-format on
#pragma clang diagnostic pop
#else
inline std::optional<std::string>& pendingPaste() {
    static std::optional<std::string> text;
    return text;
}

inline void install() {}

inline void requestPaste() {
    const char* text = ImGui::GetClipboardText();
    pendingPaste()   = text != nullptr ? text : "";
}

[[nodiscard]] inline std::optional<std::string> takePasted() { return std::exchange(pendingPaste(), std::nullopt); }
#endif

} // namespace gr::od::clipboard

#endif // OPENDIGITIZER_UI_COMMON_CLIPBOARD_HPP
