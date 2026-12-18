#include "AppHeader.hpp"
#include "OverlayButton.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <print>
#include <string>
#include <utility>
#include <vector>

#include <cmrc/cmrc.hpp>

#include <gnuradio-4.0/meta/reflection.hpp>
#include <magic_enum.hpp>
#include <magic_enum_utility.hpp>
#include <stb_image.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include "../common/Imw.hpp"
#include "../common/TouchHandler.hpp"
#include "PopupMenu.hpp"

CMRC_DECLARE(ui_assets);

namespace gr::od::components {

namespace {

constexpr const char* kEnterFullscreenIcon  = "\u{f065}";
constexpr const char* kLeaveFullscreenIcon  = "\u{f066}";
constexpr const char* kOpenThemesIcon       = "\u{f1fc}";
constexpr const char* kPrototypeModeOnIcon  = "\u{f14a}";
constexpr const char* kPrototypeModeOffIcon = "\u{f044}";
constexpr const char* kMinimizeWindowIcon   = "\u{f2d1}";
constexpr const char* kMaximizeWindowIcon   = "\u{f2d0}";
constexpr const char* kRestoreWindowIcon    = "\u{f2d2}";
constexpr const char* kTouchDiagnosticsIcon = "\u{f256}";
constexpr const char* kQuitApplicationIcon  = "\u{f057}";

bool headerIconButton(const char* label, ImVec4 iconColor, ImVec2 size) {
    const auto&        palette = LookAndFeel::instance().palette();
    imw::StyleColor    buttonStyle(ImGuiCol_Button, palette.mainWindowButtonBgInactive);
    imw::StyleColor    textStyle(ImGuiCol_Text, iconColor);
    imw::StyleColor    buttonActiveStyle(ImGuiCol_ButtonActive, palette.mainWindowButtonBgActive);
    imw::StyleColor    buttonHoveredStyle(ImGuiCol_ButtonHovered, palette.mainWindowButtonBgHovered);
    imw::StyleFloatVar rounding(ImGuiStyleVar_FrameRounding, LookAndFeel::instance().popupMenuButtonRounding);
    imw::Font          font(LookAndFeel::instance().fontIconsSolidLarge);
    return ImGui::Button(label, size);
}

bool loadTextureFromFile(const char* filename, shader::Texture2D& outTexture, ImVec2& textureSize) {
    int imageWidth  = 0;
    int imageHeight = 0;

    auto fs   = cmrc::ui_assets::get_filesystem();
    auto file = fs.open(filename);

    unsigned char* imageData = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(file.begin()), static_cast<int>(file.size()), &imageWidth, &imageHeight, nullptr, 4);
    if (imageData == nullptr) {
        return false;
    }
    const bool uploaded = outTexture.upload(static_cast<std::size_t>(imageWidth), static_cast<std::size_t>(imageHeight), imageData);
    stbi_image_free(imageData);

    textureSize.x = static_cast<float>(imageWidth);
    textureSize.y = static_cast<float>(imageHeight);
    return uploaded;
}

struct ClockTexts {
    std::string local;
    std::string utc;
};

[[nodiscard]] ClockTexts currentClockTexts() {
    const auto    now     = std::chrono::round<std::chrono::seconds>(std::chrono::system_clock::now());
    const auto    timeT   = std::chrono::system_clock::to_time_t(now);
    const std::tm localTm = *std::localtime(&timeT);
    const std::tm utcTm   = *std::gmtime(&timeT);
    return ClockTexts{
        .local = std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02} (LOC)", localTm.tm_year + 1900, localTm.tm_mon + 1, localTm.tm_mday, localTm.tm_hour, localTm.tm_min, localTm.tm_sec),
        .utc   = std::format("{:02}:{:02}:{:02} (UTC)", utcTm.tm_hour, utcTm.tm_min, utcTm.tm_sec),
    };
}

enum class DeveloperMenuButton { Fullscreen, ThemeMode, Themes, PrototypeMode, MinimizeWindow, MaximizeWindow, TouchDiagnostics, QuitApplication };

[[nodiscard]] const char* themeModeSwitchIcon(theme::Mode currentMode) { return currentMode == theme::Mode::Light ? AppHeader::kSwitchToDarkStyleButtonLabel : AppHeader::kSwitchToLightStyleButtonLabel; }
[[nodiscard]] const char* themeModeSwitchToolTip(theme::Mode currentMode) { return currentMode == theme::Mode::Dark ? "switch to light mode" : "switch to dark mode"; }

[[nodiscard]] const char* prototypeModeSwitchIcon(bool prototypeMode) { return prototypeMode ? kPrototypeModeOnIcon : kPrototypeModeOffIcon; }

[[nodiscard]] ImFont*     touchDiagnosticsSwitchFont(bool diagnostics) { return diagnostics ? LookAndFeel::instance().fontIconsBig : LookAndFeel::instance().fontIconsSolidBig; }
[[nodiscard]] const char* touchDiagnosticsSwitchToolTip(bool diagnostics) { return diagnostics ? "disable extra touch diagnostics" : "enable extra touch diagnostics"; }

/// what clicking `button` asks the application to switch to from its current state
[[nodiscard]] DeveloperMenuResult resultOfDeveloperMenuButton(DeveloperMenuButton button) {
    using enum WindowMode;
    using enum DeveloperMenuButton;
    using enum theme::Mode;
    switch (button) {
    case Fullscreen: return DeveloperMenuResult{.windowMode = gAppState.windowMode == FULLSCREEN ? RESTORED : FULLSCREEN};
    case ThemeMode: return DeveloperMenuResult{.themeMode = LookAndFeel::instance().themeMode == Dark ? Light : Dark};
    case Themes: return DeveloperMenuResult{.openThemes = true};
    case PrototypeMode: return DeveloperMenuResult{.prototypeMode = !gAppState.prototypeMode};
    case MinimizeWindow: return DeveloperMenuResult{.windowMode = MINIMISED};
    case MaximizeWindow: return DeveloperMenuResult{.windowMode = gAppState.windowMode == MAXIMISED ? RESTORED : MAXIMISED};
    case TouchDiagnostics: return DeveloperMenuResult{.touchDiagnostics = !TouchHandler<>::diagnostics};
    case QuitApplication: return DeveloperMenuResult{.stop = true};
    }
    std::unreachable();
}

void addDeveloperMenuButton(RadialCircularMenu<2>& menu, DeveloperMenuButton button) {
    const LookAndFeel& lookAndFeel = LookAndFeel::instance();
    const auto&        palette     = lookAndFeel.palette();
    using enum WindowMode;
    using enum DeveloperMenuButton;
    // the menu keeps the buttons it opened with until it closes: a button which leaves it open relabels itself on a click
    // for the state the click switches to, which is applied only after the frame
    switch (button) {
    case Fullscreen: menu.addButton(gAppState.windowMode == FULLSCREEN ? kLeaveFullscreenIcon : kEnterFullscreenIcon, [&menu] { menu.forceClose(); }, lookAndFeel.fontIconsSolidLarge, "toggle between fullscreen and windowed mode", palette.devMenuButton, palette.popupMenuButtonIcon); return;
    case ThemeMode:
        menu.addButton(
            themeModeSwitchIcon(lookAndFeel.themeMode),
            [](MenuButton& clicked) {
                const theme::Mode switchedTo = *resultOfDeveloperMenuButton(ThemeMode).themeMode;
                clicked.label                = themeModeSwitchIcon(switchedTo);
                clicked.toolTip              = themeModeSwitchToolTip(switchedTo);
            },
            lookAndFeel.fontIconsSolidBig, themeModeSwitchToolTip(lookAndFeel.themeMode), palette.devMenuButton, palette.popupMenuButtonIcon);
        return;
    case Themes: menu.addButton(kOpenThemesIcon, [] {}, lookAndFeel.fontIconsSolidBig, "themes", palette.devMenuButton, palette.popupMenuButtonIcon); return;
    case PrototypeMode: menu.addButton(prototypeModeSwitchIcon(gAppState.prototypeMode), [](MenuButton& clicked) { clicked.label = prototypeModeSwitchIcon(*resultOfDeveloperMenuButton(PrototypeMode).prototypeMode); }, lookAndFeel.fontIconsSolidBig, "switch between prototype and production mode", palette.devMenuButton, palette.popupMenuButtonIcon); return;

    case MinimizeWindow: menu.addButton(kMinimizeWindowIcon, [] {}, lookAndFeel.fontIconsSolidBig, "minimise window", palette.devMenuButton, palette.popupMenuButtonIcon); return;
    case MaximizeWindow: menu.addButton(gAppState.windowMode == RESTORED ? kMaximizeWindowIcon : kRestoreWindowIcon, [&menu] { menu.forceClose(); }, lookAndFeel.fontIconsSolidBig, gAppState.windowMode == MAXIMISED ? "restore window" : "maximise window", palette.devMenuButton, palette.popupMenuButtonIcon); return;
    case TouchDiagnostics: {
#ifdef __EMSCRIPTEN__
        constexpr bool kNewLine = false;
#else
        constexpr bool kNewLine = true;
#endif
        menu.addButton<false, kNewLine>(
            kTouchDiagnosticsIcon,
            [](MenuButton& clicked) {
                const bool switchedTo = *resultOfDeveloperMenuButton(TouchDiagnostics).touchDiagnostics;
                clicked.font          = touchDiagnosticsSwitchFont(switchedTo);
                clicked.toolTip       = touchDiagnosticsSwitchToolTip(switchedTo);
            },
            touchDiagnosticsSwitchFont(TouchHandler<>::diagnostics), touchDiagnosticsSwitchToolTip(TouchHandler<>::diagnostics), palette.devMenuButton, palette.popupMenuButtonIcon);
        return;
    }
    case QuitApplication: menu.addButton(kQuitApplicationIcon, [&menu] { menu.forceClose(); }, lookAndFeel.fontIconsBig, "close app", palette.devMenuQuitButton, palette.popupMenuButtonIcon); return;
    }
}

} // namespace

void AppHeader::applyAutoHideOfResult(const AppHeaderResult& result) {
    menuAutoHide          = result.menuAutoHide;
    developerMenuAutoHide = result.developerMenuAutoHide;
}

void AppHeader::loadAssets() {
    [[maybe_unused]] bool ret = loadTextureFromFile("assets/fair-logo/FAIR_Logo_rgb_72dpi.png", imgFairLogo, logoSize);
    IM_ASSERT(ret);

    ret = loadTextureFromFile("assets/fair-logo/FAIR_Logo_rgb_72dpi_dark.png", imgFairLogoDark, logoSize);
    IM_ASSERT(ret);
    requestMenuLogos();
}

#ifdef __EMSCRIPTEN__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdollar-in-identifier-extension"
// clang-format off
void AppHeader::requestMenuLogos() {
    _menuLogosPending = true;
    EM_ASM({ (() => {
        const logos = globalThis.odMenuLogos = { found: null };
        const height = $0;
        const rasterise = (name) => fetch(new URL(name, document.baseURI))
            .then((response) => (response.ok ? response.text() : Promise.reject(new Error(response.statusText))))
            .then((text) => new Promise((resolve, reject) => {
                const box = new DOMParser().parseFromString(text, "image/svg+xml").documentElement.viewBox?.baseVal;
                const image = new Image();
                image.onload = () => resolve({ image, aspect: box?.height > 0 ? box.width / box.height : image.naturalWidth / image.naturalHeight || 1 });
                image.onerror = reject;
                image.src = URL.createObjectURL(new Blob([text], { type: "image/svg+xml" }));
            }))
            .then(({ image, aspect }) => {
                const canvas = document.createElement("canvas");
                canvas.width = Math.max(1, Math.round(height * aspect));
                canvas.height = height;
                const context = canvas.getContext("2d");
                context.drawImage(image, 0, 0, canvas.width, canvas.height);
                return { width: canvas.width, height, pixels: context.getImageData(0, 0, canvas.width, height).data };
            })
            .catch(() => null);
        Promise.all([rasterise("menu_logo.svg"), rasterise("menu_logo_dark.svg")]).then((found) => { logos.found = found; });
    })(); }, LookAndFeel::instance().appHeaderLogoRasterHeight);
}

void AppHeader::receiveMenuLogos() {
    if (!_menuLogosPending || EM_ASM_INT({ return globalThis.odMenuLogos.found === null; })) {
        return;
    }
    _menuLogosPending = false;
    for (int index = 0; MenuLogo& logo : menuLogos) {
        const auto width  = static_cast<std::size_t>(EM_ASM_INT({ return globalThis.odMenuLogos.found[$0]?.width ?? 0; }, index));
        const auto height = static_cast<std::size_t>(EM_ASM_INT({ return globalThis.odMenuLogos.found[$0]?.height ?? 0; }, index));
        if (width > 0UZ && height > 0UZ) {
            std::vector<std::uint8_t> rgba(width * height * 4UZ);
            EM_ASM({ new Uint8Array(wasmMemory.buffer, $1, $2).set(globalThis.odMenuLogos.found[$0].pixels); }, index, rgba.data(), static_cast<int>(rgba.size()));
            if (logo.texture.upload(width, height, rgba.data())) {
                logo.size = ImVec2{static_cast<float>(width), static_cast<float>(height)};
            }
        }
        ++index;
    }
    EM_ASM({ delete globalThis.odMenuLogos; });
}
// clang-format on
#pragma clang diagnostic pop
#else
void AppHeader::requestMenuLogos() {}
void AppHeader::receiveMenuLogos() {}
#endif

ImVec2 AppHeader::calculateMenuButtonPreferredSize() {
    const float side = VerticalPopupMenu<1>::calcAddButtonIconButtonSize(LookAndFeel::instance().fontIconsSolidLarge);
    return ImVec2{side, side};
}

std::optional<ViewMode> AppHeader::drawMenuButtonAndMenu(const ImRect& region) {
    imw::ChangeStrId idScope(kIdScope);
    const auto&      palette = LookAndFeel::instance().palette();

    VerticalPopupMenu<1>          pageMenu;
    const std::optional<ViewMode> pickedMode = pageMenu.clickedButtonIndex().transform([](std::size_t index) { return kPageButtons[index].mode; });

    ImGui::SetCursorScreenPos(region.Min);
    const bool menuButtonPushed = headerIconButton(gAppState.prototypeMode ? kPrototypeMenuButtonLabel : kMenuButtonLabel, palette.mainWindowButtonIcon.value_or(ImGui::GetStyleColorVec4(ImGuiCol_Text)), region.GetSize());

    if (menuButtonPushed || ImGui::IsItemHovered()) {
        const bool wasAlreadyOpen = pageMenu.isOpen();

        for (const ApplicationPageButton& page : kPageButtons) {
            pageMenu.addButton(page.icon, [] {}, LookAndFeel::instance().fontIconsSolidLarge, page.tooltip, palette.headerMenuButton, palette.popupMenuButtonIcon);
        }

        if (wasAlreadyOpen && !ImGui::IsItemHovered()) {
            std::print("was already open -> closing\n");
            pageMenu.forceClose();
        }
    }
    return pickedMode;
}

float AppHeader::calculateLogoWidthPerHeight() const {
    const MenuLogo* custom      = customMenuLogo();
    const ImVec2    textureSize = custom != nullptr ? custom->size : logoSize;
    return textureSize.x / textureSize.y;
}

void AppHeader::drawLogo(const ImRect& region) const {
    imw::ChangeStrId idScope(kIdScope);
    const auto&      palette = LookAndFeel::instance().palette();
    ImGui::SetCursorScreenPos(region.Min);
    imw::StyleColor   normalStyle(ImGuiCol_Button, palette.appHeaderFAIRLogoButton);
    imw::StyleColor   hoveredStyle(ImGuiCol_ButtonHovered, palette.appHeaderFAIRLogoButtonHovered);
    imw::StyleColor   activeStyle(ImGuiCol_ButtonActive, palette.appHeaderFAIRLogoButtonActive);
    imw::StyleVar     noPadding(ImGuiStyleVar_FramePadding, ImVec2{});
    const ImTextureID texture = [this] {
        if (const MenuLogo* custom = customMenuLogo()) {
            return custom->texture.id();
        }
        return (LookAndFeel::instance().themeMode == theme::Mode::Dark ? imgFairLogoDark : imgFairLogo).id();
    }();
    ImGui::ImageButton(kLogoLabel, texture, region.GetSize());
}

ImVec2 AppHeader::calculateTitlePreferredSize(std::string_view title) { return ImGui::CalcTextSize(title.data(), title.data() + title.size()); }

void AppHeader::drawTitle(std::string_view title, float minimumFontSize, const ImRect& region) {
    imw::ChangeStrId idScope(kIdScope);
    const float      available = region.GetWidth();
    float            size      = ImGui::GetCurrentContext()->FontSizeBase; // unscaled, as ImGui::PushFont() takes it
    if (const float width = ImGui::CalcTextSize(title.data(), title.data() + title.size()).x; width > available) {
        size = std::max(minimumFontSize, size * available / width);
    }
    imw::FontWithSize     sized(nullptr, size);
    const ImVec2          textSize = ImGui::CalcTextSize(title.data(), title.data() + title.size());
    std::array<char, 5UZ> ellipsis{};
    ImTextCharToUtf8(ellipsis.data(), ImGui::GetFont()->EllipsisChar);
    if (textSize.x > available && ImGui::CalcTextSize(ellipsis.data()).x > available) {
        markItemRectForTesting(kTitleLabel, ImRect{});
        return;
    }
    const ImVec2 min{region.Min.x + std::max(0.f, 0.5f * (available - textSize.x)), region.Min.y + 0.5f * (region.GetHeight() - textSize.y)};
    const ImVec2 max{region.Max.x, min.y + textSize.y};
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), min, max, max.x, title.data(), title.data() + title.size(), &textSize);
    markItemRectForTesting(kTitleLabel, ImRect(min, ImVec2{std::min(min.x + textSize.x, max.x), max.y}));
}

ImVec2 AppHeader::calculateClockTextPreferredSize(ClockLines lines) {
    const auto [localClock, utcClock] = currentClockTexts();
    const ImVec2 utcSize              = ImGui::CalcTextSize(utcClock.c_str());
    if (lines == ClockLines::UtcOnly) {
        return utcSize;
    }
    return ImVec2{std::max(ImGui::CalcTextSize(localClock.c_str()).x, utcSize.x), 2.f * ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y};
}

void AppHeader::drawClockText(ClockLines lines, const ImRect& region) {
    imw::ChangeStrId idScope(kIdScope);
    const auto [localClock, utcClock] = currentClockTexts();
    float      lineTop                = region.Min.y + .5f * (region.GetHeight() - calculateClockTextPreferredSize(lines).y);
    const auto drawLine               = [&region, &lineTop](const std::string& text, const char* label) {
        ImGui::SetCursorScreenPos(ImVec2{region.Max.x - ImGui::CalcTextSize(text.c_str()).x, lineTop});
        ImGui::TextUnformatted(text.c_str());
        markItemRectForTesting(label, ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()));
        lineTop += ImGui::GetTextLineHeightWithSpacing();
    };
    if (lines == ClockLines::LocalAndUtc) {
        drawLine(localClock, kLocalClockLabel);
    }
    drawLine(utcClock, kUtcClockLabel);
}

ImVec2 AppHeader::calculateDeveloperMenuButtonPreferredSize() {
    const float side = RadialCircularMenu<2>::calcAddButtonIconButtonSize(LookAndFeel::instance().fontIconsSolidLarge);
    return ImVec2{side, side};
}

DeveloperMenuResult AppHeader::drawDeveloperMenuButtonAndMenu(const ImRect& region) {
    imw::ChangeStrId idScope(kIdScope);

    RadialCircularMenu<2> developerMenu(region.GetSize(), LookAndFeel::instance().appHeaderRightMenuStartDegrees, LookAndFeel::instance().appHeaderRightMenuStopDegrees);
    // the window buttons only where the application has a window of its own
    const std::vector<DeveloperMenuButton> buttons = []() -> std::vector<DeveloperMenuButton> {
        using enum DeveloperMenuButton;
        if constexpr (LookAndFeel::kIsDesktop) {
            return {Fullscreen, ThemeMode, Themes, PrototypeMode, MinimizeWindow, MaximizeWindow, TouchDiagnostics, QuitApplication};
        }
        return {Fullscreen, ThemeMode, Themes, PrototypeMode, TouchDiagnostics};
    }();
    const DeveloperMenuResult result = developerMenu.clickedButtonIndex().transform([&buttons](std::size_t index) { return resultOfDeveloperMenuButton(buttons[index]); }).value_or(DeveloperMenuResult{});

    ImVec4 iconColor = LookAndFeel::instance().palette().devMenuIcon.value_or(ImGui::GetStyleColorVec4(ImGuiCol_Text));
    iconColor.w      = LookAndFeel::instance().devMenuButtonAlpha;
    ImGui::SetCursorScreenPos(region.Min);
    if (headerIconButton(kDeveloperMenuButtonLabel, iconColor, region.GetSize()) || ImGui::IsItemHovered()) {
        for (const DeveloperMenuButton button : buttons) {
            addDeveloperMenuButton(developerMenu, button);
        }
    }
    return result;
}

const AppHeader::MenuLogo* AppHeader::customMenuLogo() const {
    if (const MenuLogo& styled = menuLogos[static_cast<std::size_t>(std::to_underlying(LookAndFeel::instance().themeMode))]; styled.size.y > 0.f) {
        return &styled;
    }
    if (const MenuLogo& light = menuLogos[static_cast<std::size_t>(std::to_underlying(theme::Mode::Light))]; light.size.y > 0.f) {
        return &light;
    }
    return nullptr;
}

AppHeaderResult AppHeader::draw(std::string_view title, bool editable) const {
    using enum ClockLines;
    AppHeaderResult result{.pickedMode = std::nullopt, .developerMenu = {}, .menuAutoHide = menuAutoHide, .developerMenuAutoHide = developerMenuAutoHide};

    const LookAndFeel& lookAndFeel = LookAndFeel::instance();
    const ImGuiStyle&  style       = ImGui::GetStyle();
    const ImVec2       topLeft     = ImGui::GetCursorScreenPos();
    const float        windowLeft  = ImGui::GetWindowPos().x;
    const float        windowRight = windowLeft + ImGui::GetWindowSize().x;

    // in the compact layout the clock shows one line, but the header keeps the height of both
    const float headerHeight        = calculateClockTextPreferredSize(LocalAndUtc).y;
    const auto  verticallyCenteredY = [&topLeft, headerHeight](float itemHeight) { return topLeft.y + .5f * (headerHeight - itemHeight); };

    const ClockLines clockLines              = gAppState.compact ? UtcOnly : LocalAndUtc;
    const ImVec2     clockSize               = calculateClockTextPreferredSize(clockLines);
    const ImVec2     menuButtonSize          = calculateMenuButtonPreferredSize();
    const ImVec2     developerMenuButtonSize = calculateDeveloperMenuButtonPreferredSize();
    const ImVec2     drawnLogoSize           = ImVec2{calculateLogoWidthPerHeight() * headerHeight, headerHeight};

    const ImVec2 developerMenuButtonHome{windowRight - style.WindowPadding.x - developerMenuButtonSize.x, verticallyCenteredY(developerMenuButtonSize.y)};
    const float  developerMenuHidden     = editable ? result.developerMenuAutoHide.update(ImRect(developerMenuButtonHome, developerMenuButtonHome + developerMenuButtonSize)) : 1.f;
    const bool   showDeveloperMenuButton = developerMenuHidden < 1.f;

    const float clockRight = showDeveloperMenuButton ? developerMenuButtonHome.x - style.ItemSpacing.x : windowRight - style.ItemSpacing.x;
    const float titleLeft  = topLeft.x + (editable ? menuButtonSize.x + lookAndFeel.appHeaderMenuToLogoGap : 0.f) + drawnLogoSize.x + style.ItemSpacing.x;
    const float titleRight = clockRight - clockSize.x - style.ItemSpacing.x;
    {
        imw::Font titleFont(lookAndFeel.fontLarge());
        if (gAppState.compact) {
            drawTitle(title, lookAndFeel.fontNormal()->LegacySize, ImRect(titleLeft, topLeft.y, titleRight, topLeft.y + headerHeight));
        } else {
            // the title stays centered on the window, not between logo and clock
            const float windowCenter       = .5f * (windowLeft + windowRight);
            const float halfAvailableWidth = std::min(windowCenter - titleLeft, titleRight - windowCenter);
            drawTitle(title, lookAndFeel.fontLarge()->LegacySize, ImRect(windowCenter - halfAvailableWidth, topLeft.y, windowCenter + halfAvailableWidth, topLeft.y + headerHeight));
        }
    }
    drawClockText(clockLines, ImRect(clockRight - clockSize.x, topLeft.y, clockRight, topLeft.y + headerHeight));

    float menuHidden = 0.f;
    if (editable) {
        const ImVec2 menuButtonHome{topLeft.x, verticallyCenteredY(menuButtonSize.y)};
        menuHidden = result.menuAutoHide.update(ImRect(menuButtonHome, menuButtonHome + menuButtonSize));
        const ImVec2 menuButtonTopLeft{menuButtonHome.x - menuHidden * (menuButtonHome.x - windowLeft + menuButtonSize.x), menuButtonHome.y};
        result.pickedMode = drawMenuButtonAndMenu(ImRect{menuButtonTopLeft, menuButtonTopLeft + menuButtonSize});
    }

    const float  logoLeft = editable ? topLeft.x + (1.f - menuHidden) * (menuButtonSize.x + lookAndFeel.appHeaderMenuToLogoGap) : topLeft.x;
    const ImVec2 logoTopLeft{logoLeft, verticallyCenteredY(drawnLogoSize.y)};
    drawLogo(ImRect(logoTopLeft, logoTopLeft + drawnLogoSize));

    if (showDeveloperMenuButton) {
        const ImVec2 developerMenuButtonTopLeft{developerMenuButtonHome.x + developerMenuHidden * (windowRight - developerMenuButtonHome.x), developerMenuButtonHome.y};
        result.developerMenu = drawDeveloperMenuButtonAndMenu(ImRect{developerMenuButtonTopLeft, developerMenuButtonTopLeft + developerMenuButtonSize});
    }

    ImGui::SetCursorScreenPos(ImVec2{windowLeft, topLeft.y + headerHeight + style.ItemSpacing.y});
    return result;
}

} // namespace gr::od::components
