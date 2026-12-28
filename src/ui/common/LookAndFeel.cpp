#include "LookAndFeel.hpp"
#include "ProcessorGlyphs.hpp"

#include "../components/SignalColours.hpp"

#include "Imw.hpp"
#include "TouchHandler.hpp"

#include <cmrc/cmrc.hpp>
#include <gnuradio-4.0/Compression.hpp>
#include <implot_internal.h>
#include <magic_enum.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <format>
#include <memory>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

CMRC_DECLARE(fonts);
CMRC_DECLARE(ui_assets);
CMRC_DECLARE(ui_themes);

enum FontSizeIndex { FontSizeTiny = 0, FontSizeSmall, FontSizeNormal, FontSizeBig, FontSizeBigger, FontSizeLarge, FontSizeCount };

constexpr std::array<float, FontSizeCount> kFontSizes{12, 17, 20, 24, 28, 46};

namespace gr::od {

LookAndFeel& LookAndFeel::mutableInstance() {
    static LookAndFeel lookAndFeel;
    return lookAndFeel;
}

const LookAndFeel& LookAndFeel::instance() { return mutableInstance(); }

namespace {

ImVec4 toImVec4(theme::Rgba colour) { return ImGui::ColorConvertU32ToFloat4(rgbToImGuiABGR(theme::packedRgb(colour), colour.a)); }

[[nodiscard]] std::optional<ImVec4> valueColour(const theme::ResolvedTheme& resolved, std::string_view path) {
    const auto colour = resolved.colour(path);
    return colour && colour->kind == theme::ResolvedColour::Kind::value ? std::optional(toImVec4(colour->rgba)) : std::nullopt;
}

constexpr std::string_view kThemeDirectory   = "assets/themes";
constexpr std::string_view kDefaultThemeName = "Default";

const std::vector<theme::ParsedTheme>& bundledThemes() {
    static const std::vector<theme::ParsedTheme> themes = [] {
        std::vector<theme::ParsedTheme> result;
        const auto                      filesystem = cmrc::ui_themes::get_filesystem();
        for (const auto& entry : filesystem.iterate_directory(std::string(kThemeDirectory))) {
            if (!entry.is_file()) {
                continue;
            }
            const auto file   = filesystem.open(std::string(kThemeDirectory) + "/" + entry.filename());
            auto       parsed = theme::parseTheme(std::string_view(file.begin(), file.size()), LookAndFeel::themeSchema());
            if (parsed) {
                result.push_back(std::move(*parsed));
            } else {
                std::println(stderr, "bundled theme {} is invalid: {}", entry.filename(), parsed.error().message);
            }
        }
        return result;
    }();
    return themes;
}

namespace refl = gr::refl;

template<typename T>
constexpr bool kIsArray = false;
template<typename T, std::size_t N>
constexpr bool kIsArray<std::array<T, N>> = true;

template<typename T>
constexpr bool kIsOptional = false;
template<typename T>
constexpr bool kIsOptional<std::optional<T>> = true;

std::string joined(std::string_view prefix, std::string_view name) { return prefix.empty() ? std::string(name) : std::format("{}.{}", prefix, name); }

std::string lowerFirst(std::string_view name) {
    std::string result(name);
    result[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(result[0])));
    return result;
}

// gray50: ramps.gray.50, as colour references name it
std::string rampPath(std::string_view member) {
    const std::size_t step = member.find_first_of("0123456789");
    return std::format("ramps.{}.{}", member.substr(0UZ, step), member.substr(step));
}

// a reflected member is a key, a reflected struct a group of keys, an array the keys path.0, path.1, ...
template<typename T>
void forEachThemedType(std::string_view prefix, auto&& visit) {
    refl::for_each_data_member_index<T>([&](auto index) {
        using Member           = refl::data_member_type<T, decltype(index)::value>;
        const std::string path = joined(prefix, refl::data_member_name<T, decltype(index)::value>.view());
        if constexpr (refl::reflectable<Member>) {
            forEachThemedType<Member>(path, visit);
        } else if constexpr (kIsArray<Member>) {
            for (std::size_t i = 0UZ; i < std::tuple_size_v<Member>; ++i) {
                visit(std::type_identity<typename Member::value_type>{}, std::format("{}.{}", path, i));
            }
        } else {
            visit(std::type_identity<Member>{}, path);
        }
    });
}

// the colour at a dotted path below `object` ("window.clear", "highlights.0"), unset colours following the text
template<typename T>
std::optional<ImVec4> colourAt(const T& object, std::string_view path) {
    const std::size_t      dot  = path.find('.');
    const std::string_view head = path.substr(0UZ, dot);
    const std::string_view rest = dot == std::string_view::npos ? std::string_view{} : path.substr(dot + 1UZ);
    std::optional<ImVec4>  found;
    refl::for_each_data_member_index<T>([&](auto index) {
        if (refl::data_member_name<T, decltype(index)::value>.view() != head) {
            return;
        }
        const auto& member = refl::data_member<decltype(index)::value>(object);
        using Member       = std::remove_cvref_t<decltype(member)>;
        if constexpr (refl::reflectable<Member>) {
            found = colourAt(member, rest);
        } else if constexpr (kIsArray<Member> || std::same_as<Member, std::vector<ImVec4>>) {
            std::size_t i           = 0UZ;
            const char* last        = rest.data() + rest.size();
            const auto [end, error] = std::from_chars(rest.data(), last, i);
            if (error == std::errc{} && end == last && i < member.size()) {
                found = member[i];
            }
        } else if constexpr (std::same_as<Member, ImVec4>) {
            found = rest.empty() ? std::optional(member) : std::nullopt;
        } else if constexpr (std::same_as<Member, std::optional<ImVec4>>) {
            found = rest.empty() ? std::optional(member.value_or(ImGui::GetStyleColorVec4(ImGuiCol_Text))) : std::nullopt;
        }
    });
    return found;
}

template<typename T>
void forEachThemedMember(T& object, std::string_view prefix, auto&& visit) {
    refl::for_each_data_member_index<T>([&](auto index) {
        auto& member           = refl::data_member<decltype(index)::value>(object);
        using Member           = std::remove_cvref_t<decltype(member)>;
        const std::string path = joined(prefix, refl::data_member_name<T, decltype(index)::value>.view());
        if constexpr (refl::reflectable<Member>) {
            forEachThemedMember(member, path, visit);
        } else if constexpr (kIsArray<Member>) {
            for (std::size_t i = 0UZ; i < member.size(); ++i) {
                visit(std::format("{}.{}", path, i), member[i]);
            }
        } else {
            visit(path, member);
        }
    });
}

void forEachRamp(SpectrumSchemeKeywordColors& ramps, auto&& visit) {
    refl::for_each_data_member_index<SpectrumSchemeKeywordColors>([&](auto index) { visit(rampPath(refl::data_member_name<SpectrumSchemeKeywordColors, decltype(index)::value>.view()), refl::data_member<decltype(index)::value>(ramps)); });
}

using namespace std::string_view_literals;

// style.imgui.<field with a lower-case first letter>
const auto kImGuiStyleFields = std::make_tuple(std::pair{"WindowRounding"sv, &ImGuiStyle::WindowRounding}, std::pair{"ChildRounding"sv, &ImGuiStyle::ChildRounding}, std::pair{"PopupRounding"sv, &ImGuiStyle::PopupRounding}, std::pair{"FrameRounding"sv, &ImGuiStyle::FrameRounding}, std::pair{"FrameBorderSize"sv, &ImGuiStyle::FrameBorderSize}, std::pair{"ScrollbarSize"sv, &ImGuiStyle::ScrollbarSize}, std::pair{"ScrollbarRounding"sv, &ImGuiStyle::ScrollbarRounding}, std::pair{"ScrollbarPadding"sv, &ImGuiStyle::ScrollbarPadding}, std::pair{"GrabRounding"sv, &ImGuiStyle::GrabRounding}, std::pair{"ImageRounding"sv, &ImGuiStyle::ImageRounding}, std::pair{"TabRounding"sv, &ImGuiStyle::TabRounding}, std::pair{"TabBarOverlineSize"sv, &ImGuiStyle::TabBarOverlineSize}, std::pair{"TreeLinesRounding"sv, &ImGuiStyle::TreeLinesRounding}, std::pair{"DragDropTargetRounding"sv, &ImGuiStyle::DragDropTargetRounding}, std::pair{"SeparatorTextBorderSize"sv, &ImGuiStyle::SeparatorTextBorderSize}, std::pair{"DisabledAlpha"sv, &ImGuiStyle::DisabledAlpha}, std::pair{"WindowPadding"sv, &ImGuiStyle::WindowPadding}, std::pair{"FramePadding"sv, &ImGuiStyle::FramePadding}, std::pair{"ItemSpacing"sv, &ImGuiStyle::ItemSpacing}, std::pair{"ItemInnerSpacing"sv, &ImGuiStyle::ItemInnerSpacing}, std::pair{"CellPadding"sv, &ImGuiStyle::CellPadding});

void forEachImGuiStyleField(auto&& visit) {
    std::apply([&](const auto&... field) { (visit(std::format("style.imgui.{}", lowerFirst(field.first)), field.second), ...); }, kImGuiStyleFields);
}

template<typename T>
theme::KeyInfo keyOf(std::string path) {
    using enum theme::ValueKind;
    const auto ranged = [&path](theme::ValueKind kind) {
        const auto range = std::ranges::find(kThemeKeyRanges, std::string_view(path), &theme::KeyRange::path);
        return range == kThemeKeyRanges.end() ? theme::KeyInfo{.path = std::move(path), .kind = kind} : theme::KeyInfo{.path = std::move(path), .kind = kind, .min = range->min, .max = range->max};
    };
    if constexpr (std::same_as<T, ImVec4>) {
        return {std::move(path), colour};
    } else if constexpr (std::same_as<T, std::optional<ImVec4>>) {
        const auto kind = path.starts_with("palette.") ? colourOrText : colour; // the palette's follow ImGuiCol_Text when unset
        return {std::move(path), kind};
    } else if constexpr (std::same_as<T, std::vector<ImVec4>>) {
        return {std::move(path), colourList};
    } else if constexpr (std::same_as<T, ImVec2>) {
        return ranged(size2);
    } else if constexpr (std::same_as<T, bool>) {
        return {std::move(path), boolean};
    } else if constexpr (std::same_as<T, std::string>) {
        const auto kind = path == "layouts.file" ? file : text;
        return {std::move(path), kind};
    } else if constexpr (std::is_enum_v<T>) {
        return {std::move(path), choice, magic_enum::enum_names<T>() | std::views::transform(lowerFirst) | std::views::join_with('|') | std::ranges::to<std::string>()};
    } else {
        static_assert(std::is_arithmetic_v<T> || std::same_as<T, std::optional<float>>);
        return ranged(number);
    }
}

// an unset optional keeps the host's value; one the previous theme set is unset again when this one leaves it out
template<typename T>
void applyThemed(const theme::ResolvedTheme& resolved, const std::string& path, T& member, std::set<std::string, std::less<>>& themeOwned) {
    if constexpr (std::same_as<T, ImVec4>) {
        if (const auto colour = valueColour(resolved, path)) {
            member = *colour;
        }
    } else if constexpr (kIsOptional<T>) {
        std::optional<typename T::value_type> value;
        bool                                  isSet = false;
        if constexpr (std::same_as<T, std::optional<ImVec4>>) {
            isSet = resolved.colour(path).has_value();
            value = valueColour(resolved, path);
        } else {
            value = resolved.number(path);
            isSet = value.has_value();
        }
        if (isSet || themeOwned.contains(path)) {
            member = value;
        }
        if (isSet) {
            themeOwned.insert(path);
        } else {
            themeOwned.erase(path);
        }
    } else if constexpr (std::same_as<T, std::vector<ImVec4>>) {
        member = resolved.colourList(path) | std::views::transform(toImVec4) | std::ranges::to<std::vector>();
    } else if constexpr (std::same_as<T, ImVec2>) {
        if (const auto pair = resolved.vector(path)) {
            member = ImVec2{(*pair)[0], (*pair)[1]};
        }
    } else if constexpr (std::same_as<T, bool>) {
        if (const auto flag = resolved.boolean(path)) {
            member = *flag;
        }
    } else if constexpr (std::same_as<T, std::string>) {
        if (const auto text = resolved.text(path)) {
            member = *text;
        }
    } else if constexpr (std::is_enum_v<T>) {
        if (const auto text = resolved.text(path)) {
            member = magic_enum::enum_cast<T>(*text, magic_enum::case_insensitive).value_or(member);
        }
    } else if constexpr (std::is_integral_v<T>) {
        if (const auto number = resolved.number(path)) {
            member = static_cast<T>(std::max(0L, std::lround(*number)));
        }
    } else {
        if (const auto number = resolved.number(path)) {
            member = static_cast<T>(*number);
        }
    }
}

} // namespace

LookAndFeel::LookAndFeel() {
    const theme::ParsedTheme* defaultTheme = findBundledTheme(kDefaultThemeName, themeMode);
    const theme::ParsedTheme* selected     = findBundledTheme(themeName, themeMode);
    if (defaultTheme != nullptr && selected != nullptr) {
        applyThemeData(theme::resolveTheme(*selected, defaultTheme));
    }
}

const theme::ParsedTheme* LookAndFeel::findBundledTheme(std::string_view name, theme::Mode mode) {
    const std::string wanted = theme::themeKey(name);
    const auto&       themes = bundledThemes();
    const auto        it     = std::ranges::find_if(themes, [&](const theme::ParsedTheme& candidate) { return candidate.mode == mode && theme::themeKey(candidate.name) == wanted; });
    return it == themes.end() ? nullptr : std::to_address(it);
}

std::vector<theme::ThemeEntry> LookAndFeel::bundledThemeEntries() {
    constexpr std::array<std::string_view, 6UZ> kListOrder{"Default", "Aurora", "Graphite", "Benchtop", "Neon Dusk", "LCARS"}; // any other after these
    std::vector<theme::ThemeEntry>              entries;
    for (const theme::ParsedTheme& bundled : bundledThemes()) {
        auto it = std::ranges::find(entries, bundled.name, &theme::ThemeEntry::name);
        if (it == entries.end()) {
            entries.push_back(theme::ThemeEntry{.name = bundled.name});
            it = std::prev(entries.end());
        }
        (bundled.mode == theme::Mode::Dark ? it->dark : it->light) = &bundled;
    }
    std::ranges::stable_sort(entries, {}, [&kListOrder](const theme::ThemeEntry& entry) { return std::ranges::find(kListOrder, entry.name) - kListOrder.begin(); });
    return entries;
}

std::vector<std::string> LookAndFeel::bundledThemeNames() { return bundledThemeEntries() | std::views::transform(&theme::ThemeEntry::name) | std::ranges::to<std::vector>(); }

std::span<const theme::KeyInfo> LookAndFeel::themeSchema() {
    static const std::vector<theme::KeyInfo> schema = [] {
        std::vector<theme::KeyInfo> keys;
        const auto                  add = [&keys]<typename T>(std::type_identity<T>, std::string path) { keys.push_back(keyOf<T>(std::move(path))); };
        forEachThemedType<LookAndFeel>("", add);
        forEachThemedType<Palette>("palette", add);
        forEachThemedType<SpectrumSchemeKeywordColors>("", [&keys](auto, std::string_view member) { keys.push_back({rampPath(member), theme::ValueKind::rampColour}); });
        forEachImGuiStyleField([&keys]<typename T>(std::string path, T ImGuiStyle::*) { keys.push_back(keyOf<T>(std::move(path))); });
        for (int i = 0; i < ImGuiCol_COUNT; ++i) {
            keys.push_back({std::format("colors.imgui.{}", ImGui::GetStyleColorName(i)), theme::ValueKind::colour});
        }
        for (int i = 0; i < ImPlotCol_COUNT; ++i) {
            keys.push_back({std::format("colors.implot.{}", ImPlot::GetStyleColorName(i)), theme::ValueKind::colourOrAuto});
        }
        std::ranges::sort(keys, {}, &theme::KeyInfo::path);
        return keys;
    }();
    return schema;
}

const SpectrumSchemeKeywordColors& LookAndFeel::spectrumColours() const noexcept { return _ramps; }

const Palette& LookAndFeel::palette() const noexcept { return _palette; }

std::optional<ImVec4> LookAndFeel::colorOfPaletteKey(std::string_view paletteKey) const {
    if (const std::optional<ImVec4> colour = colourAt(_palette, paletteKey)) {
        return colour;
    }
    constexpr std::string_view kImGuiColorPrefix = "imgui.";
    if (!paletteKey.starts_with(kImGuiColorPrefix)) {
        return std::nullopt;
    }
    for (int color = 0; color < ImGuiCol_COUNT; ++color) {
        if (paletteKey.substr(kImGuiColorPrefix.size()) == ImGui::GetStyleColorName(color)) {
            return ImGui::GetStyleColorVec4(color);
        }
    }
    return std::nullopt;
}

void LookAndFeel::applyThemeData(const theme::ResolvedTheme& resolved) {
    const auto apply = [&](const std::string& path, auto& member) { applyThemed(resolved, path, member, _themeOwnedOptionals); };
    forEachThemedMember(*this, "", apply);
    forEachThemedMember(_palette, "palette", apply);
    forEachRamp(_ramps, [&resolved](const std::string& path, std::uint32_t& rgb) {
        if (const auto colour = resolved.colour(path)) {
            rgb = theme::packedRgb(colour->rgba);
        }
    });
    SignalColours::instance().setThemedColours(_palette.chart.signals | std::views::transform(SignalColours::rgbOf) | std::ranges::to<std::vector>());
}

void LookAndFeel::applyImGuiStyle(const theme::ResolvedTheme& resolved) {
    ImGuiStyle& im = ImGui::GetStyle();
    forEachImGuiStyleField([&]<typename T>(const std::string& path, T ImGuiStyle::*field) { applyThemed(resolved, path, im.*field, _themeOwnedOptionals); });
    for (int i = 0; i < ImGuiCol_COUNT; ++i) {
        im.Colors[i] = valueColour(resolved, std::format("colors.imgui.{}", ImGui::GetStyleColorName(i))).value_or(im.Colors[i]);
    }
    if (widget.pillShapedFrames) {
        im.FrameRounding = .5f * (im.FontSizeBase + 2.f * im.FramePadding.y);
        im.GrabRounding  = im.FrameRounding;
    }
    im.Colors[ImGuiCol_WindowBg].w = 1.f;

    ImPlotStyle& plot = ImPlot::GetStyle();
    ImPlot::StyleColorsAuto(&plot); // `auto` colours follow ImGui's
    plot.PlotBorderSize = 0.f;      // the panes and the layout's drawing frame the charts
    for (int i = 0; i < ImPlotCol_COUNT; ++i) {
        plot.Colors[i] = valueColour(resolved, std::format("colors.implot.{}", ImPlot::GetStyleColorName(i))).value_or(plot.Colors[i]);
    }
    if (chartStyle.colormapFloorAlpha) {
        ImPlotColormapData& maps  = ImPlot::GetCurrentContext()->ColormapData;
        const auto          alpha = static_cast<ImU32>(std::clamp(*chartStyle.colormapFloorAlpha, 0.f, 1.f) * 255.f + .5f);
        for (ImPlotColormap map = 0; map < maps.Count; ++map) {
            if (!maps.IsQual(map)) {
                maps.Keys[maps.KeyOffsets[map]] = (maps.GetKeyColor(map, 0) & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
            }
        }
        maps.RebuildTables();
    }
}

void LookAndFeel::applyTheme(const theme::ResolvedTheme& resolved) {
    applyThemeData(resolved);
    if (ImGui::GetCurrentContext() != nullptr) {
        applyImGuiStyle(resolved);
    }
}

void LookAndFeel::applyTheme() {
    const theme::ParsedTheme* defaultTheme = findBundledTheme(kDefaultThemeName, themeMode);
    if (defaultTheme == nullptr) {
        std::println(stderr, "the bundled {} theme is missing: falling back to ImGui's own colours", kDefaultThemeName);
        if (ImGui::GetCurrentContext() != nullptr) {
            themeMode == theme::Mode::Dark ? ImGui::StyleColorsDark() : ImGui::StyleColorsLight();
        }
        return;
    }

    auto findTheme = [this](theme::Mode testThemeMode) {
        const theme::ParsedTheme* result = themeLookup ? themeLookup(themeName, testThemeMode) : nullptr;
        if (result == nullptr) {
            result = findBundledTheme(themeName, testThemeMode);
        }
        return result;
    };

    auto selected = findTheme(themeMode);
    if (selected == nullptr) {
        auto alternativeThemeMode = themeMode == theme::Mode::Dark ? theme::Mode::Light : theme::Mode::Dark;
        selected                  = findTheme(alternativeThemeMode);
        if (selected != nullptr) {
            themeMode    = alternativeThemeMode;
            defaultTheme = findBundledTheme(kDefaultThemeName, themeMode);
        }
    }

    if (selected == nullptr) {
        std::println(stderr, "theme '{}' not found for {} mode: using {}", themeName, theme::modeName(themeMode), kDefaultThemeName);
        selected = defaultTheme;
    }

    applyTheme(theme::resolveTheme(*selected, defaultTheme));
}

void LookAndFeel::readTouchscreenDevices() { //
    _isTouchscreenPrimaryPointer = isTouchscreenPrimaryPointer();
}

void LookAndFeel::updateFormFactor(ImVec2 viewportSize) {
    const float shortSide = std::min(viewportSize.x, viewportSize.y);
    if (shortSide <= 0.f) {
        return;
    }
    gAppState.compact               = shortSide < (gAppState.compact ? compactLeaveShortSide : compactEnterShortSide);
    gAppState.portrait              = viewportSize.y > viewportSize.x;
    ImGui::GetStyle().FontScaleMain = contentFontScale();
    if (ImPlot::GetCurrentContext() == nullptr) {
        return;
    }
    const PlotSpacing& spacing = gAppState.compact ? compactPlotSpacing : plotSpacing;
    ImPlotStyle&       plot    = ImPlot::GetStyle();
    plot.PlotPadding           = spacing.plotPadding;
    plot.LabelPadding          = spacing.labelPadding;
    plot.LegendPadding         = spacing.legendPadding;
    plot.LegendInnerPadding    = spacing.legendInnerPadding;
    plot.LegendSpacing         = spacing.legendSpacing;
    plot.MousePosPadding       = spacing.mousePosPadding;
    plot.MajorTickLen          = spacing.majorTickLen;
    plot.MinorTickLen          = spacing.minorTickLen;
    plot.PlotMinSize           = spacing.plotMinSize;
}

[[nodiscard]] float LookAndFeel::mainWindowIconButtonSize() const noexcept { return kFontSizes[FontSizeBig] * 1.7f; }

bool LookAndFeel::usesSheetPopups() const {
    using enum ChoiceMenuStyle;
    if (choiceMenuStyle == Automatic || choiceMenuStyle == Radial) {
        return _isTouchscreenPrimaryPointer;
    }
    return choiceMenuStyle == Sheet;
}

void LookAndFeel::loadFonts() {
    static const std::vector<ImWchar> rangeLatin             = {0x0020, 0x0080, // Basic Latin
                    0, 0};
    static const std::vector<ImWchar> rangeLatinExtended     = {0x80, 0xFFFF, 0}; // Latin-1 Supplement
    static const std::vector<ImWchar> rangeLatinPlusExtended = {0x0020, 0x00FF,   // Basic Latin + Latin-1 Supplement (standard + extended ASCII)
        0x2200, 0x22FF,                                                           // Mathematical Operators (√, ∑, ∫, ≤, ≥, ≠, ∞, etc.)
        0, 0};
    static const std::vector<ImWchar> rangeSubscripts        = {0x2080, 0x209C, 0}; // ₀…₉ ₊ ₋ ₌ ₍ ₎ ₐ…ₜ, from Roboto 2.138 (the imgui copy has none)
    static const std::vector<ImWchar> rangeLetterlike        = {0x2100, 0x214F, 0}; // ℃ ℓ Ω ℱ ℒ …, from Noto Sans (Roboto has none)
    static const std::vector<ImWchar> kCheckMarkRange        = {0x2713, 0x2713, 0}; // Font Awesome supplies ✓, which Roboto lacks
    static const ImWchar              glyphRanges[]          = {                    // pick individual glyphs and specific sub-ranges rather than full range
        0XF002, 0XF2ED,                                       // 0xf002 is "magnifying glass", 0xf005 is "", 0xf2ed is "trash can"
        0X2B, 0X2B,                                           // plus
        0xE2CA, 0xE2CA,                                       // wand-magic-sparkles
        0XF055, 0XF055,                                       // circle-plus
        0XF201, 0XF83E,                                       // fa-chart-line, fa-wave-square
        0xF58D, 0xF58D,                                       // grid layout
        0XF7A5, 0XF7A5,                                       // horizontal layout,
        0xF248, 0xF248,                                       // free layout,
        0XF7A4, 0XF7A4,                                       // vertical layout
        0XEF808D, 0XEF808D,                                   // notification ICON_FA_XMARK
        0XEF8198, 0XEF8198,                                   // notification ICON_FA_CIRCLE_CHECK
        0XEF81B1, 0XEF81B1,                                   // notification ICON_FA_TRIANGLE_EXCLAMATION
        0XEF81AA, 0XEF81AA,                                   // notification ICON_FA_CIRCLE_EXCLAMATION
        0XEF819A, 0XEF819A,                                   // notification ICON_FA_CIRCLE_INFO
        0, 0};

    static ImFontConfig config;
    // oversampling 2, not 4: 4 looks good at every zoom level, but its texture atlases are too large for mobile
    config.OversampleH          = 2;
    config.OversampleV          = 2;
    config.PixelSnapH           = true;
    config.FontDataOwnedByAtlas = false;

    auto loadDefaultFont = [](auto primaryFont, auto secondaryFont, std::size_t index, const std::vector<ImWchar>& primaryRanges = {}, const std::vector<ImWchar>& secondaryRanges = {}) {
        auto loadFont = [&primaryFont, &secondaryFont, &primaryRanges, &secondaryRanges](float loadFontSize) {
            const auto resultFont = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(primaryFont.begin()), static_cast<int>(primaryFont.size()), loadFontSize, &config, primaryRanges.empty() ? nullptr : primaryRanges.data());
            if (!secondaryRanges.empty()) {
                config.MergeMode = true;
                ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(secondaryFont.begin()), static_cast<int>(secondaryFont.size()), loadFontSize, &config, secondaryRanges.data());
                config.MergeMode = false;
            }
            config.MergeMode = true;
            for (const auto& [path, ranges] : {std::pair{"assets/roboto/Roboto-Medium-subscripts.ttf", &rangeSubscripts}, std::pair{"assets/noto/NotoSans-Medium-letterlike.ttf", &rangeLetterlike}, std::pair{"assets/fontawesome/fa-solid-900.otf", &kCheckMarkRange}}) {
                const auto supplement = cmrc::ui_assets::get_filesystem().open(path);
                ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(supplement.begin()), static_cast<int>(supplement.size()), loadFontSize, &config, ranges->data());
            }
            config.MergeMode = false;
            return resultFont;
        };

        auto& lookAndFeel              = LookAndFeel::mutableInstance();
        lookAndFeel._fontTiny[index]   = loadFont(kFontSizes[FontSizeTiny]);
        lookAndFeel._fontSmall[index]  = loadFont(kFontSizes[FontSizeSmall]);
        lookAndFeel._fontNormal[index] = loadFont(kFontSizes[FontSizeNormal]);
        lookAndFeel._fontBig[index]    = loadFont(kFontSizes[FontSizeBig]);
        lookAndFeel._fontBigger[index] = loadFont(kFontSizes[FontSizeBigger]);
        lookAndFeel._fontLarge[index]  = loadFont(kFontSizes[FontSizeLarge]);
    };

    loadDefaultFont(cmrc::fonts::get_filesystem().open("Roboto-Medium.ttf"), cmrc::fonts::get_filesystem().open("Roboto-Medium.ttf"), 0, rangeLatinPlusExtended);
    loadDefaultFont(cmrc::ui_assets::get_filesystem().open("assets/xkcd/xkcd-script.ttf"), cmrc::fonts::get_filesystem().open("Roboto-Medium.ttf"), 1, {}, rangeLatinExtended);
    ImGui::GetIO().FontDefault = LookAndFeel::instance().fontNormal();
    {
        const auto antonio                           = cmrc::ui_assets::get_filesystem().open("assets/antonio/Antonio-Bold.ttf");
        LookAndFeel::mutableInstance().fontCondensed = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(antonio.begin()), static_cast<int>(antonio.size()), kFontSizes[FontSizeNormal], &config, rangeLatinPlusExtended.data());
        const auto                    packedMono     = cmrc::ui_assets::get_filesystem().open("assets/liberation/LiberationMono-Regular.ttf.gz");
        static std::vector<std::byte> mono           = gr::compression::decompress(std::as_bytes(std::span(packedMono.begin(), packedMono.end())), gr::compression::Format::gzip).value_or(std::vector<std::byte>{}); // the atlas keeps a pointer to it
        if (!mono.empty()) {
            LookAndFeel::mutableInstance().fontMono = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(mono.data(), static_cast<int>(mono.size()), kFontSizes[FontSizeNormal], &config, nullptr);
        }
    }

    auto loadIconsFont = [](auto name, float iconFontSize) {
        auto file = cmrc::ui_assets::get_filesystem().open(name);
        return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(file.begin()), static_cast<int>(file.size()), iconFontSize, &config, glyphRanges);
    };

    auto& lookAndFeel               = LookAndFeel::mutableInstance();
    lookAndFeel.fontIcons           = loadIconsFont("assets/fontawesome/fa-regular-400.otf", kFontSizes[FontSizeTiny]);
    lookAndFeel.fontIconsBig        = loadIconsFont("assets/fontawesome/fa-regular-400.otf", kFontSizes[FontSizeSmall]);
    lookAndFeel.fontIconsSolid      = loadIconsFont("assets/fontawesome/fa-solid-900.otf", kFontSizes[FontSizeTiny]);
    lookAndFeel.fontIconsSolidBig   = loadIconsFont("assets/fontawesome/fa-solid-900.otf", kFontSizes[FontSizeSmall]);
    lookAndFeel.fontIconsSolidLarge = loadIconsFont("assets/fontawesome/fa-solid-900.otf", kFontSizes[FontSizeBig]);

    static constexpr std::array<ImWchar, 3> kGlyphRange = {static_cast<ImWchar>(glyphs::kFirstCodepoint), static_cast<ImWchar>(glyphs::kLastCodepoint), 0};
    const auto                              glyphFont   = cmrc::ui_assets::get_filesystem().open("assets/odglyphs/od-glyphs.ttf");
    lookAndFeel.fontGlyphs                              = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<char*>(glyphFont.begin()), static_cast<int>(glyphFont.size()), kFontSizes[FontSizeTiny], &config, kGlyphRange.data());
}
} // namespace gr::od
