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
#include <system_error>
#include <tuple>

#ifndef __EMSCRIPTEN__
#include <filesystem>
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

#ifndef __EMSCRIPTEN__
constexpr inline const char* kSaveLogPopup          = "Save log to file##statusBarLogSave";
constexpr inline const char* kSaveLogOverwritePopup = "Overwrite file##statusBarLogOverwrite";
#endif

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
    std::ignore = _autoHide.update(home, logHistory().latestWarningOrWorse().has_value() || _logOpen || _saving.has_value());
}

void StatusBarView::draw(GraphSession* session) {
    if (_autoHide.hidden >= 1.f) {
        return;
    }
    // the bar's top part, at the bottom edge: it slides out of sight downwards
    imw::Child     bar("##StatusBar", ImVec2(ImGui::GetContentRegionAvail().x, (1.f - _autoHide.hidden) * ImGui::GetFrameHeight()), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2   pos       = ImGui::GetWindowPos();
    const uint32_t lineColor = ImGui::ColorConvertFloat4ToU32(LookAndFeel::instance().palette().toolbarLineColor);
    ImGui::GetWindowDrawList()->AddLine(pos, ImVec2(pos.x + ImGui::GetWindowWidth(), pos.y), lineColor);

    const float logAndBlocksWidth = .9f * ImGui::GetContentRegionAvail().x;
    drawLogLine(std::max(1.f, logAndBlocksWidth - _blocksWidth - ImGui::GetStyle().ItemSpacing.x));
    drawLogPopup();
    _logOpen = ImGui::IsPopupOpen(kLogPopup);

    _blocksWidth = 0.f;
    if (session != nullptr && !_blocks.of(*session).empty()) {
        ImGui::SameLine();
        {
            imw::Group blocks;
            for (const auto& block : _blocks.of(*session)) {
                imw::ChangeStrId id(std::string(block->uniqueName()).c_str());
                std::ignore = block->draw();
                ImGui::SameLine();
            }
        }
        _blocksWidth = ImGui::GetItemRectSize().x;
    }
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(version.c_str()).x));
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled) * ImVec4(1.f, 1.f, 1.f, LookAndFeel::instance().dashboardStyle.infoTextAlpha), "%s", version.c_str());
    if (!versionDetails.empty()) {
        ImGui::SetItemTooltip("%s", versionDetails.c_str());
    }
}

bool StatusBarView::isInfoDotLit(std::uint64_t latestInfoOrDebugNanos, std::uint64_t nowNanos) noexcept { return nowNanos < latestInfoOrDebugNanos + static_cast<std::uint64_t>(std::chrono::nanoseconds(LookAndFeel::instance().infoDotLifetime).count()); }

void StatusBarView::drawLogLine(float width) {
    const auto          counts   = logHistory().counts();
    const auto          latest   = logHistory().latestWarningOrWorse();
    const std::uint64_t errors   = counts[static_cast<std::size_t>(Level::fatal)] + counts[static_cast<std::size_t>(Level::failure)] + counts[static_cast<std::size_t>(Level::error)];
    const std::uint64_t warnings = counts[static_cast<std::size_t>(Level::warning)];
    const std::uint64_t others   = counts[static_cast<std::size_t>(Level::info)] + counts[static_cast<std::size_t>(Level::debug)] + counts[static_cast<std::size_t>(Level::trace)];
    const auto          now      = gr::settings::convertTimePointToUint64Ns(std::chrono::system_clock::now());

    const float startX   = ImGui::GetCursorPosX();
    const auto  levelDot = [](const char* id, bool isLit, ImVec4 colour, std::uint64_t count) {
        const float radius = ImGui::GetFontSize() * LookAndFeel::instance().dashboardStyle.statusDotRadiusEms;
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
        ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
    };
    levelDot("##errorDot", errors > 0U, LookAndFeel::instance().palette().errorColor, errors);
    levelDot("##warningDot", warnings > 0U, LookAndFeel::instance().palette().warningColor, warnings);
    levelDot("##infoDot", isInfoDotLit(logHistory().latestInfoOrDebugNanos(), now), LookAndFeel::instance().palette().successColor, others);

    const std::string renderedText = latest ? singleLineText(textOf(*latest)) : std::string{};
    const std::string label        = std::format("{}###statusLine", renderedText);
    {
        imw::StyleColor colour(ImGuiCol_Text, latest ? colourOf(latest->level) : ImGui::GetStyleColorVec4(ImGuiCol_Text));
        if (selectable(label.c_str(), false, ImGuiSelectableFlags_None, ImVec2(std::max(1.f, width - (ImGui::GetCursorPosX() - startX)), 0.f))) {
            ImGui::OpenPopup(kLogPopup);
        }
    }
    if (latest) {
        ImGui::SetItemTooltip("%s:%u", latest->location, latest->line);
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

void StatusBarView::openSavePopup(std::string text) {
#ifdef __EMSCRIPTEN__
    static constexpr std::string_view filename = "download:/opendigitizer.log";

    _saving = SaveData{.pendingText = std::move(text),       //
        .path                       = std::string(filename), //
        .writerPath                 = std::string(filename), //
        .writer                     = {}};

    // no save popup to close on __EMSCRIPTEN__
    std::ignore = startSavePendingTextToFile();

#else
    _saving = SaveData{
        .pendingText = std::move(text),      //
        .path        = "opendigitizer.log"s, //
        .writerPath  = ""s,                  //
        .writer      = {}                    //
    };
    ImGui::OpenPopup(kSaveLogPopup);
#endif
}

bool StatusBarView::startSavePendingTextToFile() {
    if (!_saving) {
        return false;
    }

    std::vector<std::uint8_t> bytes(_saving->pendingText.begin(), _saving->pendingText.end());

    auto writerExp = gr::algorithm::fileio::writeAsync(_saving->path, bytes);
    if (!writerExp) {
        components::Notification::error(std::format("Cannot start write to '{}': {}", _saving->path, writerExp.error().message));
        return false;
    }

    _saving->writerPath = _saving->path;
    _saving->writer     = std::move(*writerExp);
    _saving->pendingText.clear();
    return true;
}

void StatusBarView::pollSaveResult() {
    if (!_saving || !_saving->writer || !_saving->writer->finished()) {
        return;
    }
    const auto result = _saving->writer->result();
    if (!result) {
        components::Notification::error(std::format("Failed to write '{}': {}", _saving->writerPath, result.error().message));
    } else {
        components::Notification::info(std::format("Saved log to '{}'", _saving->writerPath));
    }
    _saving.reset();
}

void StatusBarView::drawSavePopup() {
#ifndef __EMSCRIPTEN__
    ImGui::SetNextWindowSize({700.f, ImGui::GetFrameHeight() * 4.f}, ImGuiCond_Once);
    if (auto popup = imw::ModalPopup(kSaveLogPopup, nullptr, 0)) {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Path:");
        ImGui::SameLine();
        ImGui::InputText("##saveLogPath", &_saving->path);

        bool       closeSavePopup = false;
        const bool saveEnabled    = !_saving->path.empty();
        const bool saveBusy       = _saving->writer.has_value();

        ImGui::Separator();
        {
            imw::Disabled disabled(!saveEnabled || saveBusy);
            if ((ImGui::Button("Save###saveLogConfirm") || (saveEnabled && ImGui::IsKeyPressed(ImGuiKey_Enter))) && saveEnabled && !saveBusy) {
                std::error_code error;
                const bool      exists = std::filesystem::exists(_saving->path, error);
                if (error) {
                    components::Notification::error(std::format("Cannot inspect '{}': {}", _saving->path, error.message()));
                } else if (exists) {
                    ImGui::OpenPopup(kSaveLogOverwritePopup);
                } else {
                    closeSavePopup = startSavePendingTextToFile();
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel###saveLogCancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            _saving.reset();
            ImGui::CloseCurrentPopup();
        }

        ImGui::SetNextWindowSize(ImGui::GetWindowSize(), ImGuiCond_Always);
        if (auto overwritePopup = imw::ModalPopup(kSaveLogOverwritePopup, nullptr, 0)) {
            bool closeOverwritePopup = false;
            ImGui::TextWrapped("'%s' already exists. Overwrite it?", _saving->path.c_str());
            const bool acceptOverwrite = ImGui::Button("Overwrite###saveLogOverwrite") || (!ImGui::IsWindowAppearing() && ImGui::IsKeyPressed(ImGuiKey_Enter));
            if (acceptOverwrite && !_saving->writer.has_value()) {
                closeSavePopup      = startSavePendingTextToFile();
                closeOverwritePopup = closeSavePopup;
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel###saveLogOverwriteCancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                ImGui::CloseCurrentPopup();
            }
            if (closeOverwritePopup) {
                ImGui::CloseCurrentPopup();
            }
        }

        if (closeSavePopup) {
            ImGui::CloseCurrentPopup();
        }
    }
#endif
}

void StatusBarView::drawLogPopup() {
    pollSaveResult();

    struct ButtonText {
        const char* data;
        std::string textOnly;

        constexpr explicit ButtonText(const char* data_) : data(data_) {
            assert(data != nullptr);
            std::string_view view(data);
            const auto       pos = view.find("###");
            textOnly             = pos == std::string_view::npos ? std::string(view) : std::string(view.substr(0, pos));
            std::println("Button registered data = {}, caption = {}", data, textOnly);
        }

        operator const char*() const { return data; }
        auto width() const { return calcTextButtonSize(textOnly.c_str()).x; }
    };

    static const ButtonText clearLogsText("Clear logs###clearLogs");
    static const ButtonText closeText("Close###closeLogPopup");
    static const ButtonText copySelectedText("Copy selected###copyLog");
    static const ButtonText copyAllText("Copy all###copyLog");
    static const ButtonText saveSelectedText("Save selection to file###saveLogToFile");
    static const ButtonText saveAllText("Save to file###saveLogToFile");

    const ImVec2 barTopLeft = ImGui::GetWindowPos();
    const float  barWidth   = ImGui::GetWindowWidth();
    ImGui::SetNextWindowPos(barTopLeft, ImGuiCond_Always, ImVec2(0.f, 1.f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(barWidth, 0.f), ImVec2(barWidth, ImGui::GetMainViewport()->Size.y * .6f));
    imw::Popup popup(kLogPopup, 0);
    if (!popup) {
        return;
    }

    const std::optional<Level> levelFilterBefore   = _levelFilter;
    const std::string          messageFilterBefore = _messageFilter;

    Records       records                    = logHistory().snapshot();
    const Records visibleRecords             = filterRecords(records, _levelFilter, _messageFilter);
    _selectedRecords.UserData                = const_cast<Records*>(&visibleRecords);
    _selectedRecords.AdapterIndexToStorageId = selectionIdAt;
    const bool hasVisibleSelection           = std::any_of(visibleRecords.begin(), visibleRecords.end(), [this](const gr::log::LogRecord& record) { return _selectedRecords.Contains(selectionIdOf(record)); });

    const float clearWidth            = clearLogsText.width();
    const float closeWidth            = closeText.width();
    const float copyWidth             = (hasVisibleSelection ? copySelectedText.width() : copyAllText.width());
    const float saveWidth             = (hasVisibleSelection ? saveSelectedText.width() : saveAllText.width());
    const float trailingControlsWidth = clearWidth + copyWidth + saveWidth + closeWidth + 4.f * ImGui::GetStyle().ItemSpacing.x;

    ImGui::SameLine();
    ImGui::SetNextItemWidth(10.f * ImGui::GetFontSize());
    const std::string levelFilterPreview(levelFilterName(_levelFilter));
    if (ImGui::BeginCombo("##levelFilter", levelFilterPreview.c_str())) {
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
        if (textButton(clearLogsText)) {
            logHistory().clear();
            _selectedRecords.Clear();
            triggerNewSelectionID();
            records.clear();
        }

        ImGui::SameLine();
        if (textButton(hasVisibleSelection ? copySelectedText : copyAllText) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C)) {
            ImGui::SetClipboardText(selectedOrAllAsText(visibleRecords, hasVisibleSelection).c_str());
        }
        ImGui::SameLine();
        {
            imw::Disabled _(visibleRecords.size() != 0 && (_saving && _saving->writer.has_value()));
            if (textButton(hasVisibleSelection ? saveSelectedText : saveAllText)) {
                openSavePopup(selectedOrAllAsText(visibleRecords, hasVisibleSelection));
            }
        }
    }
    ImGui::SameLine();
    if (textButton(closeText)) {
        ImGui::CloseCurrentPopup();
    }

#ifndef __EMSCRIPTEN__
    drawSavePopup();
#endif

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
