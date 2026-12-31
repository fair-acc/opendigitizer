#include "ImGuiTestApp.hpp"

#include <boost/ut.hpp>

#include <GraphModel.hpp>
#include <common/Events.hpp>
#include <components/SignalSelector.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <concepts>
#include <format>
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace gr::od;

using namespace boost;
using namespace boost::ut;

namespace {

struct TestState {
    UiGraphModel                    graphModel;
    std::unique_ptr<SignalSelector> selector;
    bool                            wantsToOpen = false;
    std::vector<SignalData>         addedSignals;

    QueryFilters queryFilters;
    std::size_t  numQueryChanges = 0UZ;
};

TestState* gState = nullptr;

SignalData makeSignal(std::string device, std::string signalName, std::string comment, std::string accelerator, std::string quantity) {
    SignalData signal;
    signal.device      = std::move(device);
    signal.signalName  = std::move(signalName);
    signal.comment     = std::move(comment);
    signal.accelerator = std::move(accelerator);
    signal.quantity    = std::move(quantity);
    return signal;
}

template<std::ranges::input_range Signals, std::invocable<std::ranges::range_reference_t<const Signals>> NameOfSignal>
std::string joinedSignalNames(const Signals& signals, NameOfSignal nameOfSignal) {
    std::vector<std::string> names;
    for (const auto& signal : signals) {
        names.push_back(nameOfSignal(signal));
    }
    std::string joined;
    for (const std::string& name : names) {
        joined += std::format("{}{}", joined.empty() ? "" : " ", name);
    }
    return joined;
}

std::string formatListedSignals() {
    return joinedSignalNames(std::views::iota(0UZ, gState->selector->_filteredSignalIndices.size()), [](std::size_t row) { return gState->selector->signalInRow(row).signalName; });
}
std::string formatAddedSignals() {
    return joinedSignalNames(gState->addedSignals, [](const SignalData& signal) { return signal.signalName; });
}

/// the selector asks the DNS service for signals when it is created. A second request is answered after the first, also when neither reaches a server,
/// and its event is handled after every event of the first
void waitForInitialSignalQuery(ImGuiTestContext* ctx) {
    const auto isAnswered = std::make_shared<std::atomic_bool>(false);
    gState->selector->_signalList._dnsClient.querySignalsAsync([isAnswered](const std::vector<opencmw::service::dns::Entry>&) { //
        EventLoop::instance().executeLater([isAnswered] { isAnswered->store(true); });
    });
    test::waitUntil(ctx, "the selector's DNS request is answered", [isAnswered] { return isAnswered->load(); });
}

void replaceSignals(std::vector<SignalData> signals) {
    SignalSelector& selector = *gState->selector;
    selector._filteredSignalIndices.clear();
    selector._signals      = std::move(signals);
    selector._forceRefresh = true;
}

void createSelectorWithSignals(ImGuiTestContext* ctx, std::vector<SignalData> signals) {
    gState->addedSignals.clear();
    gState->selector = std::make_unique<SignalSelector>(gState->graphModel);
    waitForInitialSignalQuery(ctx);
    replaceSignals(std::move(signals));
}

std::vector<SignalData> exampleSignals() {
    return {
        makeSignal("cavityDevice", "cavity", "rf station", "sis18", "voltage"),
        makeSignal("dipoleDevice", "dipole", "ramped magnet", "sis18", "current"),
        makeSignal("quadrupoleDevice", "quadrupole", "focusing magnet", "sis100", "current"),
        makeSignal("sourceDevice", "source", "ion source", "unilac", "voltage"),
    };
}
constexpr std::string_view kAllExampleSignals = "cavity dipole quadrupole source";
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    /// the reference is the window with the filters and the list. The buttons which close the selector are clicked with clickItemInFrontmostPopup()
    static void openSelectorAndUseContentsAsRef(ImGuiTestContext* ctx) {
        gState->wantsToOpen = true;
        test::waitUntil(ctx, "the signal selector is open", [] { return frontmostPopupWindow() != nullptr && !gState->selector->_forceRefresh; });
        ctx->SetRef(frontmostPopupId());
    }

    static void waitUntilSelectorIsClosed(ImGuiTestContext* ctx) {
        test::waitUntil(ctx, "the signal selector is closed", [] { return frontmostPopupWindow() == nullptr; });
    }

    void registerTests() override {
        ImGuiTest* selectorTest = IM_REGISTER_TEST(engine(), "signal_selector", "listing and adding signals");
        selectorTest->GuiFunc   = [](ImGuiTestContext*) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoSavedSettings);
            if (gState->selector == nullptr) {
                return;
            }
            if (std::exchange(gState->wantsToOpen, false)) {
                gState->selector->open();
            }
            std::ranges::move(gState->selector->drawAndReturnSelected(), std::back_inserter(gState->addedSignals));
        };
        selectorTest->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            "the signals which the DNS service reports are listed with their address"_test = [ctx] {
                createSelectorWithSignals(ctx, {});
                opencmw::service::dns::Entry entry;
                entry.protocol     = "http";
                entry.hostname     = "qa.host";
                entry.port         = 8080;
                entry.service_name = "/GnuRadio/Acquisition";
                entry.signal_name  = "reported";
                entry.signal_unit  = "V";
                gState->selector->_signalList.updateSignalsCallback({entry});
                openSelectorAndUseContentsAsRef(ctx);
                expect(eq(formatListedSignals(), entry.signal_name));

                const std::string uri = gState->selector->signalInRow(0UZ).uri();
                for (const std::string& part : {entry.protocol, entry.hostname, std::to_string(entry.port), entry.service_name, entry.signal_name}) {
                    expect(uri.contains(part)) << uri << "contains" << part;
                }
                clickItemInFrontmostPopup(ctx, SignalSelector::kCloseButtonLabel);
                waitUntilSelectorIsClosed(ctx);
            };

            "the text searches names and comments"_test = [ctx] {
                createSelectorWithSignals(ctx, exampleSignals());
                openSelectorAndUseContentsAsRef(ctx);
                expect(eq(formatListedSignals(), std::string(kAllExampleSignals)));

                constexpr std::array<std::pair<const char*, std::string_view>, 4> kSearches{{
                    {"quad", "quadrupole"},
                    {"magnet", "dipole quadrupole"},
                    {"no such signal", ""},
                    {"", kAllExampleSignals},
                }};
                for (const auto& [text, expected] : kSearches) {
                    ctx->ItemInputValue(SignalSelector::kTextFilterInputId, text);
                    expect(eq(formatListedSignals(), std::string(expected))) << "searching for '" << text << "'";
                }
                ctx->KeyPress(ImGuiKey_Escape);
                waitUntilSelectorIsClosed(ctx);
            };

            "labels of one category widen the list, labels of different categories narrow it"_test = [ctx] {
                createSelectorWithSignals(ctx, exampleSignals());
                openSelectorAndUseContentsAsRef(ctx);

                chooseComboOption(ctx, SignalSelector::kDomainComboId, "sis18");
                expect(eq(formatListedSignals(), std::string("cavity dipole")));
                chooseComboOption(ctx, SignalSelector::kDomainComboId, "sis100");
                expect(eq(formatListedSignals(), std::string("quadrupole cavity dipole"))) << "either accelerator, grouped by it in alphabetical order";
                chooseComboOption(ctx, SignalSelector::kQuantityComboId, "current");
                expect(eq(formatListedSignals(), std::string("quadrupole dipole"))) << "and the quantity, still grouped by the accelerator";
                ctx->ItemInputValue(SignalSelector::kTextFilterInputId, "ramped");
                expect(eq(formatListedSignals(), std::string("dipole"))) << "and the text";
                ctx->ItemInputValue(SignalSelector::kTextFilterInputId, "");

                chooseComboOption(ctx, SignalSelector::kDomainComboId, "sis18");
                expect(eq(formatListedSignals(), std::string("quadrupole"))) << "choosing an active label again clears it";
                ctx->ItemClick(test::removableLabelRef(SignalSelector::kSelectedFiltersId, 0UZ).c_str());
                expect(eq(formatListedSignals(), std::string("dipole quadrupole"))) << "a click on the label of the accelerator leaves the quantity";
                ctx->ItemClick(test::removableLabelRef(SignalSelector::kSelectedFiltersId, 0UZ).c_str());
                expect(gState->selector->_selectedFilters.empty());
                expect(eq(formatListedSignals(), std::string(kAllExampleSignals)));
                clickItemInFrontmostPopup(ctx, SignalSelector::kCloseButtonLabel);
                waitUntilSelectorIsClosed(ctx);
            };

            "Add Signal returns the selected signals once and closes the selector, Close returns none"_test = [ctx] {
                createSelectorWithSignals(ctx, exampleSignals());
                openSelectorAndUseContentsAsRef(ctx);
                ctx->ItemClick("**/dipoleDevice");
                clickItemInFrontmostPopup(ctx, SignalSelector::kCloseButtonLabel);
                waitUntilSelectorIsClosed(ctx);
                expect(gState->addedSignals.empty()) << "Close adds nothing";

                openSelectorAndUseContentsAsRef(ctx);
                ctx->ItemClick("**/dipoleDevice");
                ctx->KeyDown(ImGuiMod_Ctrl);
                ctx->ItemClick("**/sourceDevice");
                ctx->KeyUp(ImGuiMod_Ctrl);
                clickItemInFrontmostPopup(ctx, SignalSelector::kAddSignalButtonLabel);
                waitUntilSelectorIsClosed(ctx);
                expect(eq(formatAddedSignals(), std::string("dipole source")));
            };

            "Add Signal never adds a signal which was not selected, also when a search has shortened the list since"_test = [ctx] {
                createSelectorWithSignals(ctx, exampleSignals());
                openSelectorAndUseContentsAsRef(ctx);
                ctx->ItemClick("**/dipoleDevice");
                ctx->ItemInputValue(SignalSelector::kTextFilterInputId, "cavity");
                expect(eq(formatListedSignals(), std::string("cavity"))) << fatal << "the selected signal is no longer listed";
                clickItemInFrontmostPopup(ctx, SignalSelector::kAddSignalButtonLabel);
                waitUntilSelectorIsClosed(ctx);
                expect(gState->addedSignals.empty()) << "added:" << formatAddedSignals();
            };

            "a refresh keeps the filters which its signals still have, in the order in which they were chosen, and clears the others"_test = [ctx] {
                using enum SignalSelector::Category;
                using Filters = std::vector<SignalSelector::Filter>;
                createSelectorWithSignals(ctx, exampleSignals());
                openSelectorAndUseContentsAsRef(ctx);
                chooseComboOption(ctx, SignalSelector::kQuantityComboId, "current");
                chooseComboOption(ctx, SignalSelector::kDomainComboId, "sis18");
                chooseComboOption(ctx, SignalSelector::kDomainComboId, "sis100");
                const Filters& filters = gState->selector->_selectedFilters;
                expect(std::ranges::equal(filters, Filters{{Quantity, "current"}, {Domain, "sis18"}, {Domain, "sis100"}})) << fatal << "in the order in which they were chosen";

                replaceSignals({
                    makeSignal("kickerDevice", "kicker", "fast magnet", "sis100", "voltage"),
                    makeSignal("septumDevice", "septum", "extraction magnet", "sis100", "current"),
                });
                test::waitUntil(ctx, "the refreshed signals are listed", [] { return !gState->selector->_forceRefresh; });
                expect(std::ranges::equal(filters, Filters{{Quantity, "current"}, {Domain, "sis100"}})) << "no signal is of sis18 any more";
                expect(eq(formatListedSignals(), std::string("septum"))) << "the other filters still apply";

                replaceSignals({makeSignal("cavityDevice", "cavity", "rf station", "sis18", "voltage")});
                test::waitUntil(ctx, "the refreshed signals are listed", [] { return !gState->selector->_forceRefresh; });
                expect(filters.empty());
                expect(eq(formatListedSignals(), std::string("cavity"))) << "a filter does not come back with its option";
                clickItemInFrontmostPopup(ctx, SignalSelector::kCloseButtonLabel);
                waitUntilSelectorIsClosed(ctx);
            };

            "a DNS reply changes the selector on the UI thread only"_test = [] {
                const auto isAnswered = std::make_shared<std::atomic_bool>(false); // shared: the REST client's thread may still notify after the wait has ended
                gState->selector      = std::make_unique<SignalSelector>(gState->graphModel);
                // this request is answered after the selector's own. No frame is drawn while this test waits, so that nothing can run on the UI thread
                gState->selector->_signalList._dnsClient.querySignalsAsync([isAnswered](const std::vector<opencmw::service::dns::Entry>&) {
                    isAnswered->store(true);
                    isAnswered->notify_one();
                });
                isAnswered->wait(false);
                expect(!gState->selector->_forceRefresh) << "the reply was handled on the REST client's thread";
            };

            "a refresh which reports the same signals lists each of them once"_test = [ctx] {
                createSelectorWithSignals(ctx, {});
                std::vector<opencmw::service::dns::Entry> reply(2UZ);
                reply[0].signal_name = "first";
                reply[1].signal_name = "second";
                for (std::size_t i = 0UZ; i < 2UZ; ++i) {
                    gState->selector->_signalList.updateSignalsCallback(reply);
                }
                openSelectorAndUseContentsAsRef(ctx);
                expect(eq(formatListedSignals(), std::string("first second")));
                clickItemInFrontmostPopup(ctx, SignalSelector::kCloseButtonLabel);
                waitUntilSelectorIsClosed(ctx);
            };
            gState->selector.reset();
        };

        ImGuiTest* queryTest = IM_REGISTER_TEST(engine(), "signal_selector", "query filters");
        queryTest->GuiFunc   = [](ImGuiTestContext*) {
            ImGui::SetNextWindowSize(ImVec2{800.f, 400.f});
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoSavedSettings);
            gState->queryFilters.draw();
        };
        queryTest->TestFunc = [](ImGuiTestContext* ctx) {
            "a query filter's field and text are edited and it is deleted, each a change of the query"_test = [ctx] {
                constexpr const char* kFirstKeyId          = "##firstKey";
                constexpr const char* kFirstValueId        = "##firstValue";
                constexpr const char* kFirstDeleteButtonId = "X##firstDelete";
                constexpr const char* kSecondKeyId         = "##secondKey";
                constexpr std::size_t kFirstField          = 0UZ;
                constexpr std::size_t kSecondField         = 1UZ;
                constexpr std::size_t kFreeField           = 2UZ;
                QueryFilters&         filters              = gState->queryFilters;
                filters.elements                           = {
                    QueryFilter{.keyId = kFirstKeyId, .valueId = kFirstValueId, .deleteButtonId = kFirstDeleteButtonId, .selectedIndex = kFirstField, .filterText = ""},
                    QueryFilter{.keyId = kSecondKeyId, .valueId = "##secondValue", .deleteButtonId = "X##secondDelete", .selectedIndex = kSecondField, .filterText = ""},
                };
                filters.onChange           = [] { ++gState->numQueryChanges; };
                const auto takeQueryChange = [] { return std::exchange(gState->numQueryChanges, 0UZ) > 0UZ; };
                ctx->SetRef("Test Window");

                ctx->ItemInputValue(kFirstValueId, "http");
                expect(eq(filters.elements[0].filterText, std::string("http")));
                expect(takeQueryChange()) << "a new text";

                chooseComboOption(ctx, kFirstKeyId, QueryFilter::kFieldNames[kFreeField]);
                expect(eq(filters.elements[0].selectedField(), std::string(QueryFilter::kFieldNames[kFreeField])));
                expect(takeQueryChange()) << "a new field";

                chooseComboOption(ctx, kFirstKeyId, QueryFilter::kFieldNames[kSecondField]);
                expect(eq(filters.elements[0].selectedIndex, kFreeField)) << "the second filter has that field already";
                expect(!takeQueryChange());

                ctx->ItemClick(kFirstDeleteButtonId);
                expect(eq(filters.elements.size(), 1UZ)) << fatal;
                expect(eq(filters.elements[0].keyId, std::string(kSecondKeyId))) << "the other filter is kept";
                expect(takeQueryChange()) << "a deleted filter";
                filters = {};
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "signal_selector";
    TestApp app(options);
    app.initImGui();

    TestState state;
    gState            = std::addressof(state);
    const bool result = app.runTests();
    state.selector.reset();
    gState = nullptr;
    return result ? 0 : 1;
}
