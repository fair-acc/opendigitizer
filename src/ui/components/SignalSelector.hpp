#ifndef OPENDIGITIZER_UI_COMPONENTS_SIGNAL_SELECTOR_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_SIGNAL_SELECTOR_HPP_

#include <array>
#include <cassert>
#include <cstddef>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <refl.hpp>

#include <ClientCommon.hpp>
#include <RestClient.hpp>

#include <gnuradio-4.0/Message.hpp>

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include <misc/cpp/imgui_stdlib.h>

#include "StyledWidgets.hpp"

#include "services/dns_client.hpp"
#include "services/dns_types.hpp"
#include "settings.hpp"

namespace gr::od {

struct UiGraphModel;

struct QueryFilter {
    static constexpr std::array kFieldNames = [] {
        constexpr auto                                    kDescriptor = ::refl::reflect<opencmw::service::dns::QueryEntry>();
        std::array<const char*, kDescriptor.members.size> names;
        std::size_t                                       index = 0;
        ::refl::util::for_each(kDescriptor.members, [&](auto member) { names[index++] = member.name.c_str(); });
        return names;
    }();

    std::string keyId;
    std::string valueId;
    std::string deleteButtonId;
    std::size_t selectedIndex = 1;
    std::string filterText;

    [[nodiscard]] std::string selectedField() const { return kFieldNames[selectedIndex]; }
};

struct QueryFilters {
    std::vector<QueryFilter> elements;
    std::function<void()>    onChange;

    void draw(); // a combo box for the field, the filter text and a delete button per filter
    void changed() {
        if (onChange) {
            onChange();
        }
    }
};

struct SignalList {
    std::function<void(const std::vector<opencmw::service::dns::Entry>&)> updateSignalsCallback;

    digitizer::Settings&           _settings      = digitizer::Settings::instance();
    opencmw::client::ClientContext _clientContext = [this]() {
        std::vector<std::unique_ptr<opencmw::client::ClientBase>> clients;
        clients.emplace_back(std::make_unique<opencmw::client::RestClient>(opencmw::client::DefaultContentTypeHeader(opencmw::MIME::BINARY), opencmw::client::VerifyServerCertificates(_settings.checkCertificates)));
        return opencmw::client::ClientContext{std::move(clients)};
    }();
    opencmw::service::dns::DnsClient _dnsClient{_clientContext, _settings.serviceUrl().path("/dns").build()};

    QueryFilters& _filters;

    std::vector<opencmw::service::dns::Entry> _signals;
    std::mutex                                _signalsMutex;

    explicit SignalList(QueryFilters& queryFilters) : _filters(queryFilters) {
        _filters.onChange = [this] { update(); };
    }
    ~SignalList() { _filters.onChange = {}; }
    SignalList(const SignalList&)            = delete;
    SignalList& operator=(const SignalList&) = delete;

    void update();
};

struct SignalData {
    std::string device;
    std::string frontend;
    std::string comment;
    std::string signalName;
    std::string subDeviceProperty;
    std::string quantity;
    std::string sampleRate;
    std::string unit;
    std::string accelerator;
    std::string deviceClass;
    std::string hostname;
    std::string protocol;
    std::string serviceName;
    int         port = -1;

    std::string uri() const { return opencmw::URI<>::UriFactory().scheme(protocol).hostName(hostname).port(static_cast<uint16_t>(port)).path(serviceName).addQueryParameter("channelNameFilter", signalName).build().str(); }
};

struct SignalSelector {
    static constexpr const char* kTextFilterInputId    = "##textFilter";
    static constexpr const char* kDomainComboId        = "##comboDomain";
    static constexpr const char* kQuantityComboId      = "##comboQuantity";
    static constexpr const char* kSelectedFiltersId    = "##selectedFilters";
    static constexpr const char* kAddSignalButtonLabel = "Add Signal";
    static constexpr const char* kCloseButtonLabel     = "Close";

    enum class Category { Domain, DeviceType, DaqM, Status, Quantity };

    static constexpr std::size_t kNumCategories = gr::meta::enumValues<Category>().size();

    using Filter            = std::pair<Category, std::string>;
    using OptionsByCategory = std::array<std::vector<std::string>, kNumCategories>;

    // in the order of Category
    static constexpr std::array<const char*, kNumCategories> kComboIds{kDomainComboId, "##comboDeviceType", "##comboDAQ", "##comboStatus", kQuantityComboId};
    static constexpr std::array<const char*, kNumCategories> kComboLabels{"Domain", "Dev. type", "DAQ-M.", "Status", "Quantity"};
    static constexpr std::array                              kColorsForLight = {ImColor(163, 217, 255), ImColor(189, 146, 221), ImColor(229, 99, 153), ImColor(238, 207, 109), ImColor(44, 165, 141)};
    static constexpr std::array                              kColorsForDark  = {ImColor(164, 130, 19), ImColor(0, 107, 184), ImColor(98, 44, 140), ImColor(157, 27, 81), ImColor(39, 145, 124)};

    std::string   _windowName = "Add Device Signals";
    QueryFilters  _querySignalFilters;
    SignalList    _signalList{_querySignalFilters};
    UiGraphModel* _graphModel = nullptr;

    std::vector<Filter> _selectedFilters; // in the order in which they were chosen

    bool _forceRefresh = false;

    std::vector<SignalData> _signals;

    std::string              _searchString;
    std::vector<std::size_t> _filteredSignalIndices; // into _signals, one per row of the list

    ImGuiSelectionBasicStorage _selectedRows; // indices into _filteredSignalIndices

    explicit SignalSelector(UiGraphModel& graphModel);
    SignalSelector(const SignalSelector&)            = delete;
    SignalSelector& operator=(const SignalSelector&) = delete;

    friend constexpr std::size_t operator+(Category category) { return static_cast<std::size_t>(category); }
    [[nodiscard]] static ImColor colorForCategory(Category category) { return LookAndFeel::instance().themeMode == theme::Mode::Light ? kColorsForLight[+category] : kColorsForDark[+category]; }

    static const std::string& categoryFieldForSignal(Category category, const SignalData& signal) {
        switch (category) {
        case Category::Domain: return signal.accelerator;
        case Category::DaqM: return signal.frontend;
        case Category::Quantity: return signal.quantity;
        case Category::Status: return signal.sampleRate;
        case Category::DeviceType: return signal.deviceClass;
        default: throw gr::exception(std::format("unknown category {} for Signal device: {}", gr::meta::enumName(category).value_or("?"), signal.device));
        }
    }

    [[nodiscard]] const SignalData& signalInRow(std::size_t row) const {
        assert(row < _filteredSignalIndices.size());
        const std::size_t signalIndex = _filteredSignalIndices[row];
        assert(signalIndex < _signals.size());
        return _signals[signalIndex];
    }

    [[nodiscard]] OptionsByCategory availableOptionsByCategory() const;

    [[nodiscard]] bool signalMatchesSearchString(const SignalData& signal) const;

    /// whether, in every category with selected filters, the signal has the value of one of them
    [[nodiscard]] bool signalMatchesSelectedFilters(const SignalData& signal) const;

    [[nodiscard]] std::optional<Filter> drawFilterCombosAndReturnClicked(const OptionsByCategory& options) const;

    [[nodiscard]] std::vector<SignalData> drawSignalSelector();

    void open() { ImGui::OpenPopup(_windowName.c_str()); }
    void close() { closeCurrentPopup(); }

    void drawElement(const SignalData& entry, std::size_t idx, const ImGuiSelectionBasicStorage& selection);

    [[nodiscard]] std::vector<SignalData> drawAndReturnSelected();
};
} // namespace gr::od

#endif
