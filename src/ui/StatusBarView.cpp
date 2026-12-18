#include "StatusBarView.hpp"
#include "LogHistory.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <ctime>
#include <format>
#include <iterator>
#include <limits>
#include <string>
#include <tuple>

#ifndef __EMSCRIPTEN__
#endif

#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>

#include "blocks/SchedulerStateIndicator.hpp"
#include "common/Imw.hpp"
#include "common/LookAndFeel.hpp"
#include "components/ImGuiNotify.hpp"
#include "components/StyledWidgets.hpp"

#include "stdex/tolower.hpp"

using namespace std::string_literals;

namespace gr::od {

namespace {
using gr::log::Level;

constexpr inline const char* kLogPopup = "##statusBarLog";

constexpr inline const char* kGlyphClear = "\u{f2ed}###clearLogs"; // trash-can
constexpr inline const char* kGlyphCopy  = "\u{f0c5}###copyLog";
#ifdef __EMSCRIPTEN__
constexpr inline const char* kGlyphSave = "\u{f019}###saveLogToFile"; // download: the browser downloads it
#else
constexpr inline const char* kGlyphSave = "\u{f0c7}###saveLogToFile"; // floppy-disk
#endif
constexpr inline const char* kGlyphClose = "\u{f00d}###closeLogPopup"; // xmark

ImVec4 colourOf(Level level) {
    switch (level) {
    case Level::fatal:
    case Level::failure:
    case Level::error: return LookAndFeel::instance().palette().errorColor;
    case Level::warning: return LookAndFeel::instance().palette().warningColor;
    case Level::info: return ImGui::GetStyleColorVec4(ImGuiCol_Text);
    case Level::debug:
    case Level::trace: return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    }
    return ImGui::GetStyleColorVec4(ImGuiCol_Text);
}

std::string_view logLevelName(Level level) { return gr::meta::enumName(level).value_or("?"); }

using Records = std::vector<gr::log::LogRecord>;

ImGuiID selectionIdOf(const gr::log::LogRecord& record) { return ImHashData(&record.timestampNanos, sizeof(record.timestampNanos)); }

ImGuiID selectionIdAt(ImGuiSelectionBasicStorage* selection, int index) { return selectionIdOf((*static_cast<const Records*>(selection->UserData))[static_cast<std::size_t>(index)]); }

std::string_view textOf(const gr::log::LogRecord& record) { return {record.text, record.textLength}; }

std::string timeOfDay(std::uint64_t timestampNanos) {
    const auto        timePoint = std::chrono::system_clock::time_point(std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::nanoseconds(timestampNanos)));
    const std::time_t seconds   = std::chrono::system_clock::to_time_t(timePoint);
    std::tm           local{};
    localtime_r(&seconds, &local);
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(timePoint.time_since_epoch()).count() % 1000;
    return std::format("{:02}:{:02}:{:02}.{:03}", local.tm_hour, local.tm_min, local.tm_sec, milliseconds);
}

std::string singleLineText(std::string_view text) {
    std::string result(text);
    std::ranges::replace_if(result, [](char ch) { return ch == '\n' || ch == '\r' || ch == '\t'; }, ' ');
    return result;
}

constexpr inline std::array kLogLevelsComboData{Level::fatal, Level::failure, Level::error, Level::warning, Level::info, Level::debug, Level::trace};

float statusDotRadius() { return ImGui::GetFontSize() * LookAndFeel::instance().dashboardStyle.statusDotRadiusEms; }

std::string_view levelFilterName(std::optional<Level> levelFilter) { return levelFilter ? logLevelName(*levelFilter) : std::string_view{"All"}; }

Records filterRecords(const Records& records, std::optional<Level> levelFilter, std::string_view messageFilter) {
    Records filtered;
    std::copy_if(records.begin(), records.end(), std::back_inserter(filtered), [&](const gr::log::LogRecord& record) {
        const bool levelMatches = !levelFilter || record.level == *levelFilter;
        return levelMatches && digitizer::utils::case_insensitive_contains(textOf(record), messageFilter);
    });
    return filtered;
}

} // namespace

float StatusBarView::height() const noexcept { return (1.f - _autoHide.hidden) * ImGui::GetFrameHeightWithSpacing(); }

void StatusBarView::updateShown(float hostBottom) {
    constexpr float kUnbounded = std::numeric_limits<float>::max();
    const ImRect    home({-kUnbounded, hostBottom - ImGui::GetFrameHeightWithSpacing()}, {kUnbounded, hostBottom});
    std::ignore = _autoHide.update(home, logHistory().latestWarningOrWorse().has_value() || _logOpen || _save.isActive());
}

void StatusBarView::draw(GraphSession* session) {
    if (_autoHide.hidden >= 1.f) {
        return;
    }
    // the bar's top part, at the bottom edge: it slides out of sight downwards
    imw::Child   bar("##StatusBar", ImVec2(ImGui::GetContentRegionAvail().x, (1.f - _autoHide.hidden) * ImGui::GetFrameHeight()), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImRect barRegion(ImGui::GetWindowPos(), ImGui::GetWindowPos() + ImGui::GetWindowSize());
    ImGui::GetWindowDrawList()->AddLine(barRegion.GetTL(), barRegion.GetTR(), ImGui::ColorConvertFloat4ToU32(LookAndFeel::instance().palette().toolbarLineColor));

    const ImGuiStyle& style    = ImGui::GetStyle();
    const ImVec2      origin   = ImGui::GetCursorScreenPos();
    const float       barRight = origin.x + ImGui::GetContentRegionAvail().x;

    drawTrafficLights(origin);

    // the log preview and the blocks take nine tenths of the bar, the version the rest
    const float logAndBlocksRight = origin.x + .9f * (barRight - origin.x);
    const float logPreviewLeft    = origin.x + calculateTrafficLightsPreferredSize().x + style.ItemInnerSpacing.x;
    const float logPreviewRight   = std::max(logPreviewLeft + 1.f, logAndBlocksRight - calculateBlocksPreferredSize().x - style.ItemSpacing.x);
    drawLogPreview(ImRect(logPreviewLeft, origin.y, logPreviewRight, origin.y + calculateLogPreviewPreferredSize().y));
    drawLogPopup(barRegion);

    const float blocksLeft  = logPreviewRight + style.ItemSpacing.x;
    const float blocksWidth = drawBlocks(session, ImVec2{blocksLeft, origin.y});
    const float itemsRight  = blocksWidth > 0.f ? blocksLeft + blocksWidth : logPreviewRight;
    drawVersionText(ImVec2{std::max(itemsRight + style.ItemSpacing.x, barRight - calculateVersionTextPreferredSize().x), origin.y});
}

bool StatusBarView::isInfoDotLit(std::uint64_t latestInfoOrDebugNanos, std::uint64_t nowNanos) noexcept { return nowNanos < latestInfoOrDebugNanos + static_cast<std::uint64_t>(std::chrono::nanoseconds(LookAndFeel::instance().infoDotLifetime).count()); }

ImVec2 StatusBarView::calculateTrafficLightsPreferredSize() { return ImVec2(3.f * 2.f * statusDotRadius() + 2.f * ImGui::GetStyle().ItemInnerSpacing.x, ImGui::GetFrameHeight()); }

void StatusBarView::drawTrafficLights(ImVec2 screenPosition) {
    const auto          counts   = logHistory().counts();
    const std::uint64_t errors   = counts[static_cast<std::size_t>(Level::fatal)] + counts[static_cast<std::size_t>(Level::failure)] + counts[static_cast<std::size_t>(Level::error)];
    const std::uint64_t warnings = counts[static_cast<std::size_t>(Level::warning)];
    const std::uint64_t others   = counts[static_cast<std::size_t>(Level::info)] + counts[static_cast<std::size_t>(Level::debug)] + counts[static_cast<std::size_t>(Level::trace)];
    const auto          now      = gr::settings::convertTimePointToUint64Ns(std::chrono::system_clock::now());

    const auto levelDot = [](const char* id, bool isLit, ImVec4 colour, std::uint64_t count) {
        const float radius = statusDotRadius();
        ImGui::InvisibleButton(id, ImVec2(2.f * radius, ImGui::GetFrameHeight()));
        if (ImGui::IsItemClicked()) {
            ImGui::OpenPopup(kLogPopup);
        }
        const ImVec2 centre = (ImGui::GetItemRectMin() + ImGui::GetItemRectMax()) * .5f;
        if (isLit) {
            ImGui::GetWindowDrawList()->AddCircleFilled(centre, radius, ImGui::ColorConvertFloat4ToU32(colour));
        } else {
            ImGui::GetWindowDrawList()->AddCircle(centre, radius, ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled) * ImVec4(1.f, 1.f, 1.f, LookAndFeel::instance().dashboardStyle.statusDotUnlitAlpha)));
        }
        ImGui::SetItemTooltip("%llu", static_cast<unsigned long long>(count));
    };
    ImGui::SetCursorScreenPos(screenPosition);
    levelDot("##errorDot", errors > 0U, LookAndFeel::instance().palette().errorColor, errors);
    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
    levelDot("##warningDot", warnings > 0U, LookAndFeel::instance().palette().warningColor, warnings);
    ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
    levelDot("##infoDot", isInfoDotLit(logHistory().latestInfoOrDebugNanos(), now), LookAndFeel::instance().palette().successColor, others);
}

ImVec2 StatusBarView::calculateLogPreviewPreferredSize() {
    const auto        latest       = logHistory().latestWarningOrWorse();
    const std::string renderedText = latest ? singleLineText(textOf(*latest)) : std::string{};
    return ImGui::CalcTextSize(renderedText.c_str());
}

void StatusBarView::drawLogPreview(const ImRect& region) {
    const auto        latest       = logHistory().latestWarningOrWorse();
    const std::string renderedText = latest ? singleLineText(textOf(*latest)) : std::string{};
    const std::string label        = std::format("{}###statusLine", renderedText);
    const ImVec4      textColor    = latest ? colourOf(latest->level) : ImGui::GetStyleColorVec4(ImGuiCol_Text);
    ImGui::SetCursorScreenPos(region.Min);
    {
        // the selectable would clip its label to its highlight, which reaches half the item spacing beyond `region`
        imw::StyleColor hiddenLabel(ImGuiCol_Text, ImVec4{});
        if (selectable(label.c_str(), false, ImGuiSelectableFlags_None, region.GetSize())) {
            ImGui::OpenPopup(kLogPopup);
        }
    }
    {
        imw::StyleColor colour(ImGuiCol_Text, textColor);
        ImGui::RenderTextClipped(region.Min, region.Max, renderedText.data(), renderedText.data() + renderedText.size(), nullptr, ImVec2{}, &region);
    }
    if (latest) {
        ImGui::SetItemTooltip("%s:%u", latest->location, latest->line);
    }
}

ImVec2 StatusBarView::calculateBlocksPreferredSize() const noexcept { return ImVec2(_blocksWidth, ImGui::GetFrameHeight()); }

float StatusBarView::drawBlocks(GraphSession* session, ImVec2 screenPosition) {
    _blocksWidth = 0.f;
    if (session == nullptr || _blocks.of(*session).empty()) {
        return 0.f;
    }
    ImGui::SetCursorScreenPos(screenPosition);
    {
        imw::Group blocks;
        for (const auto& block : _blocks.of(*session)) {
            imw::ChangeStrId id(std::string(block->uniqueName()).c_str());
            std::ignore = block->draw();
            ImGui::SameLine();
        }
    }
    _blocksWidth = ImGui::GetItemRectSize().x;
    return _blocksWidth;
}

ImVec2 StatusBarView::calculateVersionTextPreferredSize() const { return ImVec2(ImGui::CalcTextSize(version.c_str()).x, ImGui::GetFrameHeight()); }

void StatusBarView::drawVersionText(ImVec2 screenPosition) const {
    ImGui::SetCursorScreenPos(screenPosition);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled) * ImVec4(1.f, 1.f, 1.f, LookAndFeel::instance().dashboardStyle.infoTextAlpha), "%s", version.c_str());
    if (!versionDetails.empty()) {
        ImGui::SetItemTooltip("%s", versionDetails.c_str());
    }
}

std::string StatusBarView::selectedOrAllAsText(const std::vector<gr::log::LogRecord>& records, bool selectedOnly) const {
    std::string text;
    for (const gr::log::LogRecord& record : records) {
        if (!selectedOnly || _selectedRecords.Contains(selectionIdOf(record))) {
            std::format_to(std::back_inserter(text), "{}\t{}\t{}\t{}:{}\n", timeOfDay(record.timestampNanos), logLevelName(record.level), std::string_view(record.text, record.textLength), std::string_view(record.location, record.locationLength), record.line);
        }
    }
    return text;
}

void StatusBarView::drawLogPopup(const ImRect& anchorRegion) {
    _save.poll();

    ImGui::SetNextWindowPos(anchorRegion.Min, ImGuiCond_Always, ImVec2(0.f, 1.f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(anchorRegion.GetWidth(), 0.f), ImVec2(anchorRegion.GetWidth(), ImGui::GetMainViewport()->Size.y * .6f));
    imw::Popup popup(kLogPopup, 0);
    _logOpen = static_cast<bool>(popup);
    if (!popup) {
        return;
    }

    const std::optional<Level> levelFilterBefore   = _levelFilter;
    const std::string          messageFilterBefore = _messageFilter;

    Records       records                    = logHistory().snapshot();
    const Records visibleRecords             = filterRecords(records, _levelFilter, _messageFilter);
    _selectedRecords.UserData                = const_cast<Records*>(&visibleRecords);
    _selectedRecords.AdapterIndexToStorageId = selectionIdAt;
    const auto selected                      = std::ranges::count_if(visibleRecords, [this](const gr::log::LogRecord& record) { return _selectedRecords.Contains(selectionIdOf(record)); });
    const bool hasVisibleSelection           = selected > 0;

    const ImVec2 glyphButtonSize       = {ImGui::GetFrameHeight(), ImGui::GetFrameHeight()};
    const float  trailingControlsWidth = 4.f * (glyphButtonSize.x + ImGui::GetStyle().ItemSpacing.x);
    const auto   glyphButton           = [&glyphButtonSize](const char* label, const std::string& tooltip) {
        bool clicked = false;
        {
            imw::Font glyphs(LookAndFeel::instance().fontIconsSolid);
            clicked = button(label, glyphButtonSize);
        }
        ImGui::SetItemTooltip("%s", tooltip.c_str());
        return clicked;
    };
    const std::string scope = hasVisibleSelection ? std::format("{} selected", selected) : std::string("all");

    ImGui::SameLine();
    static const std::array kLevelFilterNames = [] {
        std::array<std::string_view, kLogLevelsComboData.size() + 1UZ> names{levelFilterName(std::nullopt)};
        std::ranges::transform(kLogLevelsComboData, names.begin() + 1, logLevelName);
        return names;
    }();
    ImGui::SetNextItemWidth(comboWidthForValues(kLevelFilterNames));
    const std::string levelFilterPreview(levelFilterName(_levelFilter));
    if (auto combo = ComboBox("##levelFilter", levelFilterPreview.c_str(), 0)) {
        if (ImGui::Selectable("All", !_levelFilter)) {
            _levelFilter.reset();
        }
        for (const Level level : kLogLevelsComboData) {
            const std::string label(logLevelName(level));
            if (ImGui::Selectable(label.c_str(), _levelFilter == level)) {
                _levelFilter = level;
            }
        }
    }

    ImGui::SameLine();
    ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - trailingControlsWidth));
    ImGui::InputTextWithHint("##logTextFilter", "Filter messages", &_messageFilter);

    auto triggerNewSelectionID = [this] { _selectionId = (_selectionId == std::numeric_limits<int>::max() ? 0 : _selectionId + 1); };

    if (_levelFilter != levelFilterBefore || _messageFilter != messageFilterBefore) {
        _selectedRecords.Clear();
        triggerNewSelectionID();
    }

    {
        imw::Disabled disabledButtons(visibleRecords.size() == 0);
        ImGui::SameLine();
        if (glyphButton(kGlyphClear, "Clear the log")) {
            logHistory().clear();
            _selectedRecords.Clear();
            triggerNewSelectionID();
            records.clear();
        }

        ImGui::SameLine();
        if (glyphButton(kGlyphCopy, std::format("Copy {} (Ctrl+C)", scope)) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C)) {
            ImGui::SetClipboardText(selectedOrAllAsText(visibleRecords, hasVisibleSelection).c_str());
        }
        ImGui::SameLine();
        {
            imw::Disabled _(visibleRecords.size() != 0 && _save.isSaving());
            if (glyphButton(kGlyphSave, std::format("Save {} to file", scope))) {
                _save.open(selectedOrAllAsText(visibleRecords, hasVisibleSelection), "opendigitizer.log");
            }
        }
    }
    ImGui::SameLine();
    if (glyphButton(kGlyphClose, "Close")) {
        ImGui::CloseCurrentPopup();
    }

    _save.draw();

    if (const std::uint64_t dropped = logHistory().dropped(); dropped > 0U) {
        ImGui::TextDisabled("(%llu records not kept: logged while the history was read)", static_cast<unsigned long long>(dropped));
    }

    imw::Table table("##statusBarRecords", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY, ImVec2(0.f, ImGui::GetMainViewport()->Size.y * .5f), 0.f);
    if (!table) {
        return;
    }
    ImGui::TableSetupColumn("time");
    ImGui::TableSetupColumn("level");
    ImGui::TableSetupColumn("message", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("source");
    ImGui::TableHeadersRow();

    // ImGui forgets the previous selection
    imw::ChangeId _(_selectionId);
    auto*         multiSelect = ImGui::BeginMultiSelect(ImGuiMultiSelectFlags_BoxSelect1d | ImGuiMultiSelectFlags_ClearOnClickVoid, _selectedRecords.Size, static_cast<int>(visibleRecords.size()));
    _selectedRecords.ApplyRequests(multiSelect);
    for (std::size_t index = 0UZ; index < visibleRecords.size(); ++index) {
        const gr::log::LogRecord& record             = visibleRecords[index];
        const auto*               currentTable       = GImGui->CurrentTable;
        const float               messageColumnWidth = std::max(1.f, currentTable != nullptr && currentTable->ColumnsCount > 2 ? currentTable->Columns[2].WidthGiven - 2.f * ImGui::GetStyle().CellPadding.x : 1.f);
        const float               rowMinHeight       = std::max(ImGui::GetFrameHeight(), ImGui::CalcTextSize(record.text, record.text + record.textLength, false, messageColumnWidth).y + 2.f * ImGui::GetStyle().CellPadding.y);
        ImGui::TableNextRow(0, rowMinHeight);
        ImGui::TableNextColumn();
        ImGui::SetNextItemSelectionUserData(static_cast<ImGuiSelectionUserData>(index));
        selectable(std::format("{}###record{}", timeOfDay(record.timestampNanos), index).c_str(), _selectedRecords.Contains(selectionIdOf(record)), ImGuiSelectableFlags_SpanAllColumns, ImVec2(0.f, rowMinHeight));
        ImGui::TableNextColumn();
        ImGui::TextColored(colourOf(record.level), "%.*s", static_cast<int>(logLevelName(record.level).size()), logLevelName(record.level).data());
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%.*s", static_cast<int>(record.textLength), record.text);
        ImGui::TableNextColumn();
        if (record.locationLength > 0U) {
            ImGui::TextDisabled("%s:%u", record.location, record.line);
        }
    }
    _selectedRecords.ApplyRequests(ImGui::EndMultiSelect());
}

} // namespace gr::od
