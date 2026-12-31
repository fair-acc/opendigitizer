#include "SignalSelector.hpp"

#include <gnuradio-4.0/Graph.hpp>
#include <gnuradio-4.0/Message.hpp>

#include "../blocks/RemoteSource.hpp"
#include "../common/Events.hpp"
#include "FilterComboBoxes.hpp"
#include "RemovableLabels.hpp"
#include "StyledWidgets.hpp"
#include "fair/DeviceNameHelper.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <ranges>
#include <set>
#include <string_view>
#include <utility>

using namespace std::string_literals;

namespace gr::od {

void QueryFilters::draw() {
    std::optional<std::size_t> removed;
    for (std::size_t index = 0UZ; index < elements.size(); ++index) {
        QueryFilter& filter = elements[index];
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x / 3);
        if (auto combo = ComboBox(filter.keyId.c_str(), QueryFilter::kFieldNames[filter.selectedIndex], 0)) {
            for (std::size_t i = 0; i < QueryFilter::kFieldNames.size(); i++) {
                const bool isSelected = filter.selectedIndex == i;
                if (selectable(QueryFilter::kFieldNames[i], isSelected)) {
                    if (std::ranges::any_of(elements, [&i, &filter](const QueryFilter& other) { return other.keyId != filter.keyId && other.selectedIndex == i; })) {
                        if (auto popup = Popup("Wrong Entry", PopupOptions{.flags = PopupFlags::WantsExclusiveFocus | PopupFlags::Modal, .desktopWindowFlags = ImGuiWindowFlags_AlwaysAutoResize})) {
                            ImGui::Text("Key already selected. Please select a different one");
                            if (textButton("Ok")) {
                                closeCurrentPopup();
                            }
                        }
                    } else {
                        filter.selectedIndex = i;
                        changed();
                    }
                }
                if (isSelected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x / 2);
        if (ImGui::InputText(filter.valueId.c_str(), &filter.filterText)) {
            changed();
        }
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() - ImGui::GetStyle().FramePadding.x * 2);
        if (button(filter.deleteButtonId.c_str())) {
            removed = index;
        }
    }
    if (removed.has_value()) {
        elements.erase(elements.begin() + static_cast<std::ptrdiff_t>(*removed));
        changed();
    }
}

void SignalList::update() {
    opencmw::service::dns::QueryEntry queryEntry;
    ::refl::util::for_each(::refl::reflect(queryEntry).members, [&](auto member) {
        auto it = std::ranges::find_if(_filters.elements, [&member](const QueryFilter& f) { return f.selectedField() == ::refl::descriptor::get_display_name(member); });
        if (it != _filters.elements.end() && !it->filterText.empty()) {
            using TField         = std::remove_cvref_t<decltype(member(queryEntry))>;
            const auto& strValue = it->filterText;
            if constexpr (std::is_integral_v<TField>) {
                TField val{};
                std::from_chars(strValue.data(), strValue.data() + strValue.size(), val);
                member(queryEntry) = val;
            } else if constexpr (std::is_floating_point_v<TField>) {
                member(queryEntry) = static_cast<TField>(std::strtod(strValue.c_str(), nullptr));
            } else {
                member(queryEntry) = strValue;
            }
        }
    });
    try {
        // the REST client calls back on its own thread
        _dnsClient.querySignalsAsync([this, alive = std::weak_ptr(_alive)](std::vector<opencmw::service::dns::Entry> entries) {
            EventLoop::instance().executeLater([this, alive, reply = std::move(entries)] {
                if (!alive.expired() && updateSignalsCallback) {
                    updateSignalsCallback(reply);
                }
            });
        });
    } catch (const std::exception& e) {
        std::cerr << "Error loading signals: " << e.what() << std::endl;
    }
}

SignalSelector::SignalSelector(UiGraphModel& graphModel) {
    _graphModel = std::addressof(graphModel);

    _signalList.updateSignalsCallback = [&](const std::vector<opencmw::service::dns::Entry>& signals) {
        _signals.clear();
        for (const auto& s : signals) {
            SignalData sig;
            sig.signalName  = s.signal_name;
            sig.serviceName = s.service_name;
            sig.protocol    = s.protocol;
            sig.port        = s.port;
            sig.hostname    = s.hostname;
            sig.unit        = s.signal_unit;
            sig.sampleRate  = std::to_string(s.signal_rate);

            if (::getenv("OPENDIGITIZER_LOAD_TEST_SIGNALS")) {
                const auto info       = fair::getDeviceInfo(s.signal_name);
                sig.device            = s.signal_name;
                sig.deviceClass       = "TEST deviceClass";
                sig.subDeviceProperty = "TEST subdevice";
                sig.accelerator       = "TEST accelerator";
                sig.comment           = info.deviceFunction;
                sig.device            = info.name;
                sig.frontend          = "TEST frontend";
                sig.quantity          = "1";

                {
                    SignalData internal = sig;
                    internal.signalName = "test";
                    internal.device     = "internal " + internal.device;
                    _signals.push_back(internal);
                }

                for (auto i = 0; i < 8000; ++i) {
                    // simulate a lot of devices for the UI
                    SignalData dup  = sig;
                    dup.signalName  = "TEST signal" + std::to_string(i);
                    dup.accelerator = "TEST accelerator" + std::to_string(i % 10);
                    _signals.push_back(dup);
                }
            }

            _signals.push_back(sig);
        }

        _filteredSignalIndices.clear(); // they refer to the previous signals
        _forceRefresh = true;
    };

    _signalList.update();
}

void SignalSelector::drawElement(const SignalData& entry, std::size_t idx, const ImGuiSelectionBasicStorage& selection) {
    imw::ChangeId rowId{int(idx)};

    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    const bool itemSelected = selection.Contains(static_cast<ImGuiID>(idx));
    ImGui::SetNextItemSelectionUserData(static_cast<ImGuiSelectionUserData>(idx));
    selectable(entry.device.c_str(), itemSelected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap);
    imw::StyleColor rowText(ImGuiCol_Text, selectableTextColor(itemSelected));
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(entry.signalName.c_str());
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(entry.quantity.c_str());
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(entry.unit.c_str());
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(entry.frontend.c_str());
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(entry.comment.c_str());
}

SignalSelector::OptionsByCategory SignalSelector::availableOptionsByCategory() const {
    using enum Category;
    OptionsByCategory options;
    for (const Category category : {Domain, DeviceType, Quantity}) {
        std::set<std::string_view> values;
        for (const SignalData& signal : _signals) {
            values.insert(categoryFieldForSignal(category, signal));
        }
        options[+category] = std::vector<std::string>(values.begin(), values.end());
    }
    return options;
}

bool SignalSelector::signalMatchesSearchString(const SignalData& signal) const {
    return signal.signalName.contains(_searchString) || //
           signal.comment.contains(_searchString);
}

bool SignalSelector::signalMatchesSelectedFilters(const SignalData& signal) const {
    return std::ranges::all_of(gr::meta::enumValues<Category>(), [this, &signal](Category category) {
        const bool isFiltered = std::ranges::contains(_selectedFilters, category, &Filter::first);
        return !isFiltered || std::ranges::contains(_selectedFilters, Filter{category, categoryFieldForSignal(category, signal)});
    });
}

std::optional<SignalSelector::Filter> SignalSelector::drawFilterCombosAndReturnClicked(const OptionsByCategory& options) const {
    std::optional<Filter> clicked;

    const float contentWidth          = ImGui::GetContentRegionAvail().x;
    float       remainingContentWidth = contentWidth;
    bool        isFirst               = true;
    for (const Category category : gr::meta::enumValues<Category>()) {
        const char* label        = kComboLabels[+category];
        const float desiredWidth = colorComboBoxExpectedWidth(label) * LookAndFeel::instance().filterComboWrapScale;
        if (!isFirst && remainingContentWidth > desiredWidth) {
            ImGui::SameLine();
        } else {
            remainingContentWidth = contentWidth;
        }
        remainingContentWidth -= desiredWidth;
        isFirst = false;

        const auto isSelected = [this, category](const std::string& option) { return std::ranges::contains(_selectedFilters, Filter{category, option}); };
        if (auto option = drawColorCombo(kComboIds[+category], label, colorForCategory(category), options[+category], isSelected)) {
            clicked.emplace(category, std::move(*option));
        }
    }
    return clicked;
}

std::vector<SignalData> SignalSelector::drawSignalSelector() {
    _querySignalFilters.draw();

    bool filtersChanged = std::exchange(_forceRefresh, false);

    const OptionsByCategory options       = availableOptionsByCategory();
    const auto              isUnavailable = [&options](const Filter& filter) { return !std::ranges::contains(options[+filter.first], filter.second); };
    if (std::erase_if(_selectedFilters, isUnavailable) > 0UZ) {
        filtersChanged = true;
    }

    if (auto clicked = drawFilterCombosAndReturnClicked(options)) {
        if (std::erase(_selectedFilters, *clicked) == 0UZ) {
            _selectedFilters.push_back(std::move(*clicked));
        }
        filtersChanged = true;
    }

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);

    if (ImGui::InputText(kTextFilterInputId, &_searchString)) {
        filtersChanged = true;
    }

    const auto labels = _selectedFilters | std::views::transform([](const Filter& filter) { return components::RemovableLabel{.text = filter.second, .color = colorForCategory(filter.first)}; }) | std::ranges::to<std::vector>();
    if (const auto clickedIndex = components::drawRemovableLabels(kSelectedFiltersId, labels)) {
        _selectedFilters.erase(_selectedFilters.begin() + static_cast<std::ptrdiff_t>(*clickedIndex));
        filtersChanged = true;
    }

    if (filtersChanged) {
        _filteredSignalIndices.clear();
        for (std::size_t index = 0UZ; index < _signals.size(); ++index) {
            if (signalMatchesSearchString(_signals[index]) && signalMatchesSelectedFilters(_signals[index])) {
                _filteredSignalIndices.push_back(index);
            }
        }
        if (!_selectedFilters.empty()) {
            const Category firstCategory = std::ranges::min(_selectedFilters).first;
            std::ranges::stable_sort(_filteredSignalIndices, {}, [this, firstCategory](std::size_t index) -> const std::string& { return categoryFieldForSignal(firstCategory, _signals[index]); });
        }
        _selectedRows.Clear(); // the rows show other signals now
    }
    ImGui::Separator();
    ImGui::SetNextWindowSize(ImGui::GetContentRegionAvail(), ImGuiCond_Once);
    {
        imw::Child signals("Signals", ImVec2(0, -(calcTextButtonSize(kAddSignalButtonLabel).y + ImGui::GetStyle().ItemSpacing.y)), 0, 0);
        if (auto table = imw::Table("Signals", 6, static_cast<ImGuiTableFlags>(ImGuiTableFlags_BordersInnerV), ImVec2(0.0f, 0.0f), 0.0f)) {
            ImGuiMultiSelectFlags flags = ImGuiMultiSelectFlags_ClearOnEscape | ImGuiMultiSelectFlags_BoxSelect1d | ImGuiMultiSelectFlags_ClearOnClickVoid;
            auto*                 io    = ImGui::BeginMultiSelect(flags, _selectedRows.Size, static_cast<int>(_filteredSignalIndices.size()));
            _selectedRows.ApplyRequests(io);

            ImGui::TableHeader("SignalsHeader");
            ImGui::TableSetupColumn("Device");
            ImGui::TableSetupColumn("Name");
            ImGui::TableSetupColumn("Quantity");
            ImGui::TableSetupColumn("Unit");
            ImGui::TableSetupColumn("DAQ-M");
            ImGui::TableSetupColumn("Comment");
            ImGui::TableHeadersRow();

            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(_filteredSignalIndices.size()));
            if (io->RangeSrcItem != -1) {
                clipper.IncludeItemByIndex(static_cast<int>(io->RangeSrcItem));
            }

            while (clipper.Step()) {
                for (std::size_t n = static_cast<std::size_t>(clipper.DisplayStart); n < static_cast<std::size_t>(clipper.DisplayEnd); ++n) {
                    drawElement(signalInRow(n), n, _selectedRows);
                }
            }

            io = ImGui::EndMultiSelect();
            _selectedRows.ApplyRequests(io);
        }
    }

    if (textButton(kAddSignalButtonLabel)) {
        std::vector<SignalData> selectedEntries;
        void*                   it = nullptr;
        ImGuiID                 id = 0;
        while (_selectedRows.GetNextSelectedItem(&it, &id)) {
            selectedEntries.push_back(signalInRow(id));
        }

        close();
        return selectedEntries;
    }
    ImGui::SameLine();
    if (textButton("Refresh")) {
        _signalList.update();
    }

    return {};
}

std::vector<SignalData> SignalSelector::drawAndReturnSelected() {
    auto parentSize = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize(parentSize - ImVec2(32, 32), ImGuiCond_Once);
    ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_Once);

    if (auto menu = Popup(_windowName.c_str(), PopupOptions{.flags = PopupFlags::WantsExclusiveFocus | PopupFlags::Modal | PopupFlags::WantsMaxSize, .desktopWindowFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse})) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - calcTextButtonSize(kCloseButtonLabel).x);
        if (textButton(kCloseButtonLabel) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            closeCurrentPopup();
            return {};
        }

        return drawSignalSelector();
    }

    return {};
}

} // namespace gr::od
