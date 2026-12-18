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
#include "ThemeLayout.hpp"

#include <stdex/tolower.hpp>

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
    imw::StyleColor    buttonStyle(ImGuiCol_Button, palette.headerIconButtonBg);
    imw::StyleColor    textStyle(ImGuiCol_Text, iconColor);
    imw::StyleColor    buttonActiveStyle(ImGuiCol_ButtonActive, palette.headerIconButtonBgActive);
    imw::StyleColor    buttonHoveredStyle(ImGuiCol_ButtonHovered, palette.headerIconButtonBgHovered);
    imw::StyleColor    borderStyle(ImGuiCol_Border, palette.headerIconButtonBorder);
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
    const bool menuButtonPushed = headerIconButton(gAppState.prototypeMode ? kPrototypeMenuButtonLabel : kMenuButtonLabel, palette.headerIconButtonIcon.value_or(ImGui::GetStyleColorVec4(ImGuiCol_Text)), region.GetSize());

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

    ImVec4 iconColor = LookAndFeel::instance().palette().headerIconButtonIcon.value_or(ImGui::GetStyleColorVec4(ImGuiCol_Text));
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

} // namespace gr::od::components

namespace gr::od {

namespace {

using components::AppHeader;
using components::AppHeaderResult;

constexpr std::string_view kDefaultAppLayoutPath = "assets/layouts/App.svg";

[[nodiscard]] components::LayoutOfUri& appLayoutLoader() {
    static components::LayoutOfUri loader(kDefaultAppLayoutPath, "page");
    return loader;
}

enum class SlideDirection { Left, Right, Down };

[[nodiscard]] bool isPageShownInMode(const components::ApplicationPageButton& page, ViewMode shownMode) {
    // the layout mode is the dashboard's page too
    return page.mode == shownMode || (page.mode == ViewMode::INTERACTION && shownMode == ViewMode::LAYOUT);
}

[[nodiscard]] AppHeader::ClockLines clockLinesOfFormFactor() { return gAppState.compact ? AppHeader::ClockLines::UtcOnly : AppHeader::ClockLines::LocalAndUtc; }

[[nodiscard]] ImFont* titleFontOfTheme() {
    const LookAndFeel& lookAndFeel = LookAndFeel::instance();
    return lookAndFeel.fontOfTypeface(lookAndFeel.titleStyle.typeface, lookAndFeel.fontLarge());
}

[[nodiscard]] std::string textInHeaderCase(std::string_view text) { return LookAndFeel::instance().titleStyle.uppercase ? digitizer::utils::to_upper_copy(text) : std::string(text); }

/// where the ink of the title's letters lies in a line of the current font
struct TitleInk {
    float capitalTop; // below the top of the line
    float capitalHeight;
    float leftBearing; // the space left of the ink of the first letter
    float rightBearing;
};

[[nodiscard]] TitleInk measureTitleInkInCurrentFont(std::string_view titleText) {
    ImFontBaked*       baked   = ImGui::GetFontBaked();
    const ImFontGlyph* capital = baked->FindGlyph('H');
    TitleInk           ink{.capitalTop = capital->Y0, .capitalHeight = capital->Y1 - capital->Y0, .leftBearing = 0.f, .rightBearing = 0.f};
    if (titleText.empty()) {
        return ink;
    }
    const char* const end   = titleText.data() + titleText.size();
    unsigned int      first = 0U;
    ImTextCharFromUtf8(&first, titleText.data(), end);
    unsigned int last = first;
    for (const char* character = titleText.data(); character < end;) {
        character += ImTextCharFromUtf8(&last, character, end);
    }
    const ImFontGlyph* lastGlyph = baked->FindGlyph(static_cast<ImWchar>(last));
    ink.leftBearing              = baked->FindGlyph(static_cast<ImWchar>(first))->X0;
    ink.rightBearing             = lastGlyph->AdvanceX - lastGlyph->X1;
    return ink;
}

/// the size of the title's font, unscaled as ImGui::PushFont() takes it, at which its capital letters are `height` tall
[[nodiscard]] float titleFontSizeFittingCapitalsToHeight(float height) {
    const auto sizeFittingCapitals = [height](float measuredSize) {
        imw::FontWithSize font(titleFontOfTheme(), measuredSize);
        return measuredSize * height / std::max(measureTitleInkInCurrentFont({}).capitalHeight, 1.f);
    };
    // a glyph's box is rounded to whole pixels at the size it is rasterized at, which would grow with the scale from the
    // measured size: the glyph is measured again at the estimated size
    return sizeFittingCapitals(sizeFittingCapitals(LookAndFeel::instance().fontLarge()->LegacySize));
}

[[nodiscard]] layout::PreferredSize titlePreferredSize(std::string_view title) {
    const std::string titleText = textInHeaderCase(title);
    const float       fontSize  = LookAndFeel::instance().fontLarge()->LegacySize;
    if (!LookAndFeel::instance().titleStyle.capitalsFillHeight) {
        const imw::FontWithSize titleFont(titleFontOfTheme(), fontSize);
        return {.size = AppHeader::calculateTitlePreferredSize(titleText), .widthPerHeight = 0.f};
    }
    // measured large: the boxes of the glyphs are rounded to whole pixels, which matters less for larger glyphs
    constexpr float         kMeasuredFontSizeScale = 8.f;
    const imw::FontWithSize titleFont(titleFontOfTheme(), kMeasuredFontSizeScale * fontSize);
    const TitleInk          ink = measureTitleInkInCurrentFont(titleText);
    return {.size = ImVec2{}, .widthPerHeight = (AppHeader::calculateTitlePreferredSize(titleText).x - ink.leftBearing - ink.rightBearing) / std::max(ink.capitalHeight, 1.f)};
}

void drawTitleOfTheme(std::string_view title, const ImRect& rect) {
    const LookAndFeel& lookAndFeel = LookAndFeel::instance();
    const std::string  titleText   = textInHeaderCase(title);
    if (!lookAndFeel.titleStyle.capitalsFillHeight) {
        imw::FontWithSize titleFont(titleFontOfTheme(), lookAndFeel.fontLarge()->LegacySize);
        AppHeader::drawTitle(titleText, (gAppState.compact ? lookAndFeel.fontNormal() : lookAndFeel.fontLarge())->LegacySize, rect);
        return;
    }
    const float       fittingSize = titleFontSizeFittingCapitalsToHeight(rect.GetHeight());
    imw::FontWithSize titleFont(titleFontOfTheme(), fittingSize);
    const TitleInk    ink     = measureTitleInkInCurrentFont(titleText);
    const float       lineTop = rect.Min.y - ink.capitalTop;
    // the text reaches past the ink by the bearings; a title wider than the rect, also by the rounding of the rect's edges to
    // whole pixels, shrinks
    const ImRect line{rect.Min.x - ink.leftBearing, lineTop, rect.Max.x + ink.rightBearing, lineTop + ImGui::GetFontSize()};
    AppHeader::drawTitle(titleText, lookAndFeel.fontNormal()->LegacySize, line);
}

[[nodiscard]] float toolbarPreferredHeight(const AppLayoutContents& contents) { return contents.session != nullptr ? contents.toolbar.calculatePreferredHeight(*contents.session, contents.schedulerControls) : 0.f; }

[[nodiscard]] std::vector<components::LayoutCondition> appLayoutConditionsThatHold(const AppLayoutContents& contents, const ImRect& root) {
    using enum components::LayoutCondition;
    std::vector<components::LayoutCondition> conditions;
    if (contents.editable) {
        conditions.push_back(Editable);
    }
    if (contents.session != nullptr) {
        conditions.push_back(HasSession);
    }
    if (contents.session != nullptr && contents.statusBar.hasBlocksForSession(*contents.session)) {
        conditions.push_back(HasStatusBarBlocks);
    }
    if (contents.showToolbar && toolbarPreferredHeight(contents) > 0.f) {
        conditions.push_back(ShowToolbar);
    }
    if (gAppState.compact) {
        conditions.push_back(Compact);
    }
    if (root.GetWidth() > root.GetHeight()) {
        conditions.push_back(IsLandscape);
    }
    return conditions;
}

/// the menu button and the gap before the logo
[[nodiscard]] ImVec2 menuButtonPreferredSizeWithGap() { return AppHeader::calculateMenuButtonPreferredSize() + ImVec2{LookAndFeel::instance().appHeaderMenuToLogoGap, 0.f}; }

/// the developer menu button and the item spacing after the clock
[[nodiscard]] ImVec2 developerMenuButtonPreferredSizeWithGap() { return AppHeader::calculateDeveloperMenuButtonPreferredSize() + ImVec2{ImGui::GetStyle().ItemSpacing.x, 0.f}; }

/// the width of a menu button and its gap shrinks while it slides out of sight, so that its neighbors move along; its
/// height does not count for its row, as the header keeps the height of the clock
[[nodiscard]] layout::PreferredSize preferredSizeOfMenuButton(ImVec2 size, float hiddenFraction) { return {.size = ImVec2{(1.f - hiddenFraction) * size.x, 0.f}, .widthPerHeight = 0.f}; }

[[nodiscard]] layout::PreferredSizes appLayoutPreferredSizes(const AppLayoutContents& contents) {
    // in the compact layout the clock shows one line, but keeps the height of both
    const ImVec2 clockSize{AppHeader::calculateClockTextPreferredSize(clockLinesOfFormFactor()).x, AppHeader::calculateClockTextPreferredSize(AppHeader::ClockLines::LocalAndUtc).y};
    const float  statusBarShownFraction = 1.f - contents.statusBar.hiddenFraction();
    const auto   statusBarItem          = [statusBarShownFraction](ImVec2 size) { return layout::PreferredSize{.size = ImVec2{size.x, statusBarShownFraction * size.y}, .widthPerHeight = 0.f}; };

    layout::PreferredSizes sizes{
        {"menuButton", preferredSizeOfMenuButton(menuButtonPreferredSizeWithGap(), contents.header.menuAutoHide.hidden)},
        {"logo", {.size = ImVec2{}, .widthPerHeight = contents.header.calculateLogoWidthPerHeight()}},
        {"title", titlePreferredSize(contents.title)},
        {"clock", {.size = clockSize, .widthPerHeight = 0.f}},
        {"developerMenu", preferredSizeOfMenuButton(developerMenuButtonPreferredSizeWithGap(), contents.header.developerMenuAutoHide.hidden)},
        {"toolbar", {.size = ImVec2{0.f, toolbarPreferredHeight(contents)}, .widthPerHeight = 0.f}},
        {"trafficLights", statusBarItem(StatusBarView::calculateTrafficLightsPreferredSize())},
        {"logPreview", statusBarItem(StatusBarView::calculateLogPreviewPreferredSize())},
        {"statusBarBlocks", statusBarItem(contents.statusBar.calculateBlocksPreferredSize())},
        {"version", statusBarItem(contents.statusBar.calculateVersionTextPreferredSize())},
    };
    for (const components::ApplicationPageButton& page : components::kPageButtons) {
        sizes.emplace(page.tabWidget, layout::PreferredSize{.size = calculateIconTabButtonPreferredSize(page.icon, textInHeaderCase(page.label).c_str()), .widthPerHeight = 0.f});
    }
    return sizes;
}

/// whether no displayed widget or decoration other than `node` lies between `rect`, where `node` is drawn, and the edge of
/// `window` in `direction`
[[nodiscard]] bool isNothingBetweenNodeAndWindowEdge(const layout::SvgLayout& appLayout, const layout::NodeRegionRects& placed, std::size_t node, const ImRect& rect, const ImRect& window, SlideDirection direction) {
    const ImRect between = [&rect, &window, direction] {
        switch (direction) {
        case SlideDirection::Left: return ImRect(window.Min.x, rect.Min.y, rect.Min.x, rect.Max.y);
        case SlideDirection::Right: return ImRect(rect.Max.x, rect.Min.y, window.Max.x, rect.Max.y);
        case SlideDirection::Down: return ImRect(rect.Min.x, rect.Max.y, rect.Max.x, window.Max.y);
        }
        std::unreachable();
    }();
    for (std::size_t other = 0UZ; other < appLayout.nodes.size(); ++other) {
        const layout::LayoutNode& otherNode = appLayout.nodes[other];
        const bool                isVisible = !otherNode.widget.empty() || !otherNode.fillColor.empty();
        if (other != node && isVisible && placed[other] && placed[other]->Overlaps(between)) {
            return false;
        }
    }
    return true;
}

/// Where a menu button of `size` (without its gap) is drawn: at the edge of `rect` facing `direction`, as high as `rect` if
/// that is higher and centered on it vertically, moved by the fraction of `autoHide` until it is past the edge of `window`. Updates `autoHide` for the next frame: the button slides
/// out of sight only when nothing lies between it and that edge.
[[nodiscard]] ImRect drawnRectOfMenuButton(const layout::SvgLayout& appLayout, const layout::NodeRegionRects& placed, std::size_t node, ImVec2 size, components::AutoHide& autoHide, SlideDirection direction, const ImRect& window) {
    const ImRect& rect   = *placed[node];
    const float   height = std::max(rect.GetHeight(), size.y);
    const float   top    = rect.GetCenter().y - .5f * height;
    const float   left   = direction == SlideDirection::Left ? rect.Min.x : rect.Max.x - size.x;
    const ImRect  shown(left, top, left + size.x, top + height);
    ImRect        drawn = shown;
    drawn.TranslateX(direction == SlideDirection::Left ? -autoHide.hidden * (shown.Max.x - window.Min.x) : autoHide.hidden * (window.Max.x - shown.Min.x));
    std::ignore = autoHide.update(shown, !isNothingBetweenNodeAndWindowEdge(appLayout, placed, node, shown, window, direction));
    return drawn;
}

void drawAppWidgetInRect(const AppLayoutContents& contents, std::string_view widget, const ImRect& rect) {
    if (widget == "logo") {
        contents.header.drawLogo(rect);
    } else if (widget == "title") {
        // a title wider than its container is drawn smaller, into the part of its rect inside the container
        ImRect visible = rect;
        visible.ClipWithFull(ImRect(ImGui::GetWindowDrawList()->GetClipRectMin(), ImGui::GetWindowDrawList()->GetClipRectMax()));
        drawTitleOfTheme(contents.title, visible);
    } else if (widget == "clock") {
        AppHeader::drawClockText(clockLinesOfFormFactor(), rect);
    } else if (widget == "toolbar" && contents.session != nullptr) {
        contents.toolbar.draw(*contents.session, contents.schedulerControls, rect);
    } else if (widget == "trafficLights") {
        StatusBarView::drawTrafficLights(rect.Min);
    } else if (widget == "logPreview") {
        StatusBarView::drawLogPreview(rect);
    } else if (widget == "statusBarBlocks") {
        std::ignore = contents.statusBar.drawBlocks(contents.session, rect.Min);
    } else if (widget == "version") {
        contents.statusBar.drawVersionText(rect.Min);
    }
}

[[nodiscard]] std::optional<std::size_t> firstPlacedStatusBarNode(const layout::SvgLayout& appLayout, const layout::NodeRegionRects& placed) {
    for (std::size_t node = 0UZ; node < appLayout.nodes.size(); ++node) {
        if (appLayout.nodes[node].isStatusBar && placed[node]) {
            return node;
        }
    }
    return std::nullopt;
}

[[nodiscard]] bool isNodeInSubtreeOfNode(const layout::SvgLayout& appLayout, std::size_t node, std::size_t subtreeRoot) {
    for (std::optional<std::size_t> ancestor = node; ancestor; ancestor = appLayout.nodes[*ancestor].parent) {
        if (*ancestor == subtreeRoot) {
            return true;
        }
    }
    return false;
}

/// `placed` without the nodes of the status bar while it is out of sight: its preferred height shrank to nothing, but
/// pixel-sized decorations keep their size
[[nodiscard]] layout::NodeRegionRects withoutStatusBarOutOfSight(const layout::SvgLayout& appLayout, layout::NodeRegionRects placed, std::optional<std::size_t> statusBarNode, const StatusBarView& statusBar) {
    if (!statusBarNode || statusBar.hiddenFraction() < 1.f) {
        return placed;
    }
    for (std::size_t node = 0UZ; node < appLayout.nodes.size(); ++node) {
        if (isNodeInSubtreeOfNode(appLayout, node, *statusBarNode)) {
            placed[node].reset();
        }
    }
    return placed;
}

} // namespace

const layout::SvgLayout& defaultAppLayout() { return appLayoutLoader().defaultLayout(); }

const layout::SvgLayout& appLayoutOfTheme() { return appLayoutLoader().layoutOfUri(LookAndFeel::instance().appLayoutUri); }

AppLayoutResult drawAppLayout(const layout::SvgLayout& appLayout, const AppLayoutContents& contents) {
    const ImRect                         window(ImGui::GetWindowPos(), ImGui::GetWindowPos() + ImGui::GetWindowSize());
    const components::LayoutAndPlacement laidOut        = appLayoutLoader().place(appLayout, appLayoutConditionsThatHold(contents, window), window, appLayoutPreferredSizes(contents));
    const layout::SvgLayout&             svgLayout      = laidOut.svgLayout;
    const std::optional<std::size_t>     statusBarNode  = firstPlacedStatusBarNode(svgLayout, laidOut.placed);
    const layout::NodeRegionRects        drawnPlacement = withoutStatusBarOutOfSight(svgLayout, laidOut.placed, statusBarNode, contents.statusBar);
    AppHeaderResult                      header{.pickedMode = std::nullopt, .developerMenu = {}, .menuAutoHide = contents.header.menuAutoHide, .developerMenuAutoHide = contents.header.developerMenuAutoHide};
    ImRect                               pageRegion;
    components::drawPlacedLayout(svgLayout, drawnPlacement, [&svgLayout, &drawnPlacement, &contents, &window, &header, &pageRegion](std::size_t node, const ImRect& rect) {
        const std::string_view widget = svgLayout.nodes[node].widget;
        if (widget == "menuButton" || widget == "developerMenu") {
            // at least as high as wide, a menu button reaches past the row it is placed in
            ImGui::PushClipRect(window.Min, window.Max, false);
            if (widget == "menuButton") {
                header.pickedMode = AppHeader::drawMenuButtonAndMenu(drawnRectOfMenuButton(svgLayout, drawnPlacement, node, AppHeader::calculateMenuButtonPreferredSize(), header.menuAutoHide, SlideDirection::Left, window));
            } else {
                header.developerMenu = AppHeader::drawDeveloperMenuButtonAndMenu(drawnRectOfMenuButton(svgLayout, drawnPlacement, node, AppHeader::calculateDeveloperMenuButtonPreferredSize(), header.developerMenuAutoHide, SlideDirection::Right, window));
            }
            ImGui::PopClipRect();
        } else if (widget == "page") {
            pageRegion = rect;
        } else if (const auto page = std::ranges::find(components::kPageButtons, widget, &components::ApplicationPageButton::tabWidget); page != components::kPageButtons.end()) {
            ImGui::SetCursorScreenPos(rect.Min);
            if (iconTabButton(page->icon, textInHeaderCase(page->label).c_str(), isPageShownInMode(*page, contents.shownMode), rect.GetSize())) {
                header.pickedMode = page->mode;
            }
        } else {
            drawAppWidgetInRect(contents, widget, rect);
        }
    });

    // above the status bar, or above the bottom edge of the window in a layout without one
    contents.statusBar.drawLogPopup(statusBarNode ? *laidOut.placed[*statusBarNode] : ImRect(window.GetBL(), window.Max));
    contents.statusBar.updateShown(window.Max.y, statusBarNode && isNothingBetweenNodeAndWindowEdge(svgLayout, laidOut.placed, *statusBarNode, *laidOut.placed[*statusBarNode], window, SlideDirection::Down));
    return AppLayoutResult{.header = header, .pageRegion = pageRegion};
}

} // namespace gr::od
