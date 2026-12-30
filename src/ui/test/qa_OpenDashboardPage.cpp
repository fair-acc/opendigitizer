#include "App.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardFiles.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>

#include <gnuradio-4.0/BlockRegistry.hpp>

#include <Dashboard.hpp>
#include <OpenDashboardPage.hpp>

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>

using namespace gr::od;

CMRC_DECLARE(ui_test_assets);

using namespace boost;
using namespace boost::ut;

namespace {
using namespace std::chrono_literals;
using ListViewMode = OpenDashboardPage::ListViewMode;

// three dashboards that differ in every property which filters and sorts them
constexpr const char* kFavoriteHeader  = "favorite: true\nlastUsed: \"2026-01-01\"\ntags: [\"beam\"]\nkeyValueTags:\n  machine: sis18\n";
constexpr const char* kRecentHeader    = "favorite: false\nlastUsed: \"2026-03-01\"\ntags: [\"beam\", \"night\"]\nkeyValueTags:\n  machine: sis100\n";
constexpr const char* kNeverUsedHeader = "favorite: false\n";

constexpr std::chrono::sys_days kBetweenBothLastUsedDates{2026y / std::chrono::February / 1};

struct TestState : test::TestDashboardRunner {
    test::TemporaryDirectory              directory{"qa"}; // short, so that the sidebar has room for its paths
    std::unique_ptr<OpenDashboardPage>    selection;
    std::shared_ptr<DashboardDescription> requestedDashboard;
    std::size_t                           numLoadRequests  = 0UZ;
    std::size_t                           numCloseRequests = 0UZ;

    [[nodiscard]] std::string dashboardsPath() const { return (directory.path / "dashboards").native(); }

    void resetSelectionPage() {
        std::filesystem::remove_all(dashboardsPath());
        test::writeDashboardFile(std::filesystem::path(dashboardsPath()) / "alpha.ddd", kFavoriteHeader, test::kEmptyFlowgraph);
        test::writeDashboardFile(std::filesystem::path(dashboardsPath()) / "nested/beta.ddd", kRecentHeader, test::kEmptyFlowgraph);
        test::writeDashboardFile(std::filesystem::path(dashboardsPath()) / "nested/gamma.ddd", kNeverUsedHeader, test::kEmptyFlowgraph);

        requestedDashboard.reset();
        numLoadRequests                  = 0UZ;
        numCloseRequests                 = 0UZ;
        selection                        = std::make_unique<OpenDashboardPage>(restClient);
        selection->requestCloseDashboard = [this] { ++numCloseRequests; };
        selection->requestLoadDashboard  = [this](const std::shared_ptr<DashboardDescription>& description) {
            requestedDashboard = description;
            ++numLoadRequests;
        };
        DashboardStorageInfo::get(".")->isEnabled = false; // the page always adds the working directory, whose dashboards are none of the test's
        selection->addDashboard(dashboardsPath());
    }
};

TestState* gState = nullptr;

/// an icon button of the page is identified by its label, not its icon
std::string iconButtonRef(std::string_view label) { return std::format("**/###{}", label); }

/// the test engine takes a slash for a separator of IDs
std::string escapeSlashes(std::string_view label) {
    std::string escaped;
    for (const char character : label) {
        if (character == '/') {
            escaped += '\\';
        }
        escaped += character;
    }
    return escaped;
}

/// @returns names of every dashboard joined by spaces, in the order they appear in the table
std::string formatShownDashboards(ImGuiTestContext* ctx) {
    test::waitUntil(ctx, "every dashboard is filtered and sorted", [] { return gState->selection->_sortFilterModel.isComplete(); });
    std::string names;
    for (const auto& [score, index] : gState->selection->_sortFilterModel.items()) {
        names += std::format("{}{}", names.empty() ? "" : " ", gState->selection->dashboards()[index]->name);
    }
    return names;
}

std::shared_ptr<DashboardDescription> findDashboard(std::string_view name) {
    const auto& dashboards = gState->selection->dashboards();
    const auto  found      = std::ranges::find_if(dashboards, [name](const auto& dashboard) { return std::string_view(dashboard->name).compare(name) == 0; });
    return found == dashboards.end() ? nullptr : *found;
}

ImGuiID childWindowId(ImGuiTestContext* ctx, const char* childName) {
    const ImGuiTestItemInfo child = ctx->WindowInfo(std::format("//Host/{}", childName).c_str());
    expect(child.Window != nullptr) << fatal << childName << " is drawn";
    return child.ID;
}
void useSidebarAsRef(ImGuiTestContext* ctx) { ctx->SetRef(childWindowId(ctx, OpenDashboardPage::kSidebarId)); }
void useMainContentAsRef(ImGuiTestContext* ctx) { ctx->SetRef(childWindowId(ctx, OpenDashboardPage::kMainContentId)); }
} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    static void drawPage(ImGuiTestContext*) {
        ImGui::SetNextWindowPos(ImVec2{});
        ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
        imw::Window window("Host", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
        if (gState->dashboard) {
            gState->dashboard->session.receiveMessages();
        }
        if (gState->selection) {
            gState->selection->draw(gState->dashboard.get(), nullptr);
        }
    }

    static void waitUntilNoPopupIsOpen(ImGuiTestContext* ctx) {
        test::waitUntil(ctx, "no popup is open", [] { return frontmostPopupWindow() == nullptr; });
    }

    void registerTests() override {
        ImGuiTest* filterModelTest = IM_REGISTER_TEST(engine(), "open_dashboard_page", "filters");
        filterModelTest->TestFunc  = [](ImGuiTestContext*) {
            "a filter matches the dashboards with its property, and each filter has its own label"_test = [] {
                const DashboardDescription matching{.name = "matching", .storageInfo = nullptr, .filename = "", .isFavorite = true, .lastUsed = kBetweenBothLastUsedDates, .tags = {"beam"}, .keyValueTags = {{"machine", "sis18"}}};
                const DashboardDescription neverUsed{.name = "never used", .storageInfo = nullptr, .filename = "", .isFavorite = false, .lastUsed = std::nullopt, .tags = {}, .keyValueTags = {}};

                using enum FavoritesFilter;
                struct Case {
                    DashboardFilter filter;
                    bool            matchesFirst;
                    bool            matchesNeverUsed;
                };
                const std::vector<Case> cases{
                     {{FavoriteFilter{ShowFavorited}}, true, false},
                     {{FavoriteFilter{ShowUnfavorited}}, false, true},
                     {{BeforeFilter{kBetweenBothLastUsedDates + std::chrono::days{1}}}, true, true},
                     {{BeforeFilter{kBetweenBothLastUsedDates}}, false, true},
                     {{AfterFilter{kBetweenBothLastUsedDates - std::chrono::days{1}}}, true, false},
                     {{AfterFilter{kBetweenBothLastUsedDates}}, false, false},
                     {{TagFilter{"beam"}}, true, false},
                     {{TagFilter{"bea"}}, false, false},
                     {{KeyValueFilter{"machine", "sis18"}}, true, false},
                     {{KeyValueFilter{"machine", "sis100"}}, false, false},
                     {{KeyValueFilter{"department", "sis18"}}, false, false},
                };
                std::vector<std::string> labels;
                for (const Case& testCase : cases) {
                    const std::string label = testCase.filter.label();
                    expect(eq(testCase.filter.matches(matching), testCase.matchesFirst)) << label;
                    expect(eq(testCase.filter.matches(neverUsed), testCase.matchesNeverUsed)) << label << "for a dashboard that was never used";
                    expect(!std::ranges::contains(labels, label)) << label << "is the label of one filter only";
                    labels.push_back(label);
                }
            };
        };

        ImGuiTest* sortTest = IM_REGISTER_TEST(engine(), "open_dashboard_page", "sorting");
        sortTest->GuiFunc   = &drawPage;
        sortTest->TestFunc  = [](ImGuiTestContext* ctx) {
            gState->resetSelectionPage();

            "the dashboards are sorted as chosen in the combo box"_test = [ctx] {
                constexpr std::array<std::pair<const char*, std::string_view>, 4> kOrders{{
                    {OpenDashboardPage::kSortByNameLabel, "alpha beta gamma"},
                    {OpenDashboardPage::kSortByNameReversedLabel, "gamma beta alpha"},
                    {OpenDashboardPage::kSortByLeastRecentlyUsedLabel, "gamma alpha beta"},
                    {OpenDashboardPage::kSortByMostRecentlyUsedLabel, "beta alpha gamma"},
                }};
                expect(eq(formatShownDashboards(ctx), std::string("beta alpha gamma"))) << "the most recently used come first by default";
                useMainContentAsRef(ctx);
                for (const auto& [option, expected] : kOrders) {
                    chooseComboOption(ctx, OpenDashboardPage::kSortByComboId, option);
                    expect(eq(formatShownDashboards(ctx), std::string(expected))) << option;
                }
            };

            "clicking a column sorts by it, clicking it again reverses the order"_test = [ctx] {
                useMainContentAsRef(ctx);
                ctx->ItemClick(test::itemRefAtAnyDepth(OpenDashboardPage::kNameColumnLabel).c_str());
                expect(eq(formatShownDashboards(ctx), std::string("alpha beta gamma")));
                ctx->ItemClick(test::itemRefAtAnyDepth(OpenDashboardPage::kNameColumnLabel).c_str());
                expect(eq(formatShownDashboards(ctx), std::string("gamma beta alpha")));
                ctx->ItemClick(test::itemRefAtAnyDepth(OpenDashboardPage::kLastUsedLabel).c_str());
                expect(eq(formatShownDashboards(ctx), std::string("beta alpha gamma"))) << "another column starts in its default order";
            };

            "a search puts the best match first, clearing it restores the default order"_test = [ctx] {
                ctx->SetRef("//Host");
                ctx->ItemInputValue(OpenDashboardPage::kSearchInputId, "gamma");
                expect(formatShownDashboards(ctx).starts_with("gamma")) << formatShownDashboards(ctx);
                ctx->ItemInputValue(OpenDashboardPage::kSearchInputId, "");
                test::waitUntil(ctx, "the dashboards are no longer sorted by the search", [] { return !gState->selection->_sort.byRelevance; });
                expect(eq(formatShownDashboards(ctx), std::string("beta alpha gamma")));
            };
        };

        ImGuiTest* filterTest = IM_REGISTER_TEST(engine(), "open_dashboard_page", "filtering");
        filterTest->GuiFunc   = &drawPage;
        filterTest->TestFunc  = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
            "tags and key-value tags filter the dashboards, all of them or any"_test = [ctx] {
                gState->resetSelectionPage();
                useSidebarAsRef(ctx);
                ctx->ItemInputValue(test::itemRefAtAnyDepth(components::TagFilterRow::kInputId).c_str(), "beam");
                expect(eq(formatShownDashboards(ctx), std::string("beta alpha")));

                ctx->ItemInputValue(test::itemRefAtAnyDepth(components::KeyValueFilterRow::kKeyInputId).c_str(), "machine");
                expect(eq(gState->selection->_filters.size(), 1UZ)) << "a key alone adds no filter";
                ctx->ItemInputValue(test::itemRefAtAnyDepth(components::KeyValueFilterRow::kValueInputId).c_str(), "sis100");
                expect(eq(formatShownDashboards(ctx), std::string("beta"))) << "every filter has to match by default";

                useMainContentAsRef(ctx);
                chooseComboOption(ctx, OpenDashboardPage::kMatchModeComboId, components::detail::kMatchAnyFilterLabel);
                expect(eq(formatShownDashboards(ctx), std::string("beta alpha")));
                chooseComboOption(ctx, OpenDashboardPage::kMatchModeComboId, components::detail::kMatchAllFiltersLabel);
                expect(eq(formatShownDashboards(ctx), std::string("beta")));

                ctx->ItemClick(std::format("{}/$$0/{}", OpenDashboardPage::kActiveFilterTagsId, components::detail::kRemoveFilterButtonIcon).c_str());
                expect(eq(gState->selection->_filters.size(), 1UZ)) << "only the clicked filter is removed";
                expect(eq(formatShownDashboards(ctx), std::string("beta"))) << "the key-value filter is left";
                ctx->ItemClick(std::format("{}/$$0/{}", OpenDashboardPage::kActiveFilterTagsId, components::detail::kRemoveFilterButtonIcon).c_str());
                expect(eq(formatShownDashboards(ctx), std::string("beta alpha gamma"))) << "no filter is left";
            };

            "favorites are filtered, and a dashboard leaves the list once its star is cleared"_test = [ctx] {
                gState->resetSelectionPage();
                const std::string addFilterButton = std::format("{}/{}", OpenDashboardPage::kFavoritesFilterRowId, components::detail::kAddFilterButtonIcon);
                useSidebarAsRef(ctx);
                ctx->ItemClick(addFilterButton.c_str());
                expect(eq(formatShownDashboards(ctx), std::string("alpha")));

                useMainContentAsRef(ctx);
                ctx->ItemClick(test::itemRefAtAnyDepth(OpenDashboardPage::kFavoriteButtonIcon).c_str());
                expect(eq(formatShownDashboards(ctx), std::string())) << "alpha is no favorite any more";
                expect(!findDashboard("alpha")->isFavorite);

                useSidebarAsRef(ctx);
                chooseComboOption(ctx, std::format("{}/{}", OpenDashboardPage::kFavoritesFilterRowId, OpenDashboardPage::kFavoritesFilterComboId).c_str(), OpenDashboardPage::kNotFavoritedLabel);
                ctx->ItemClick(addFilterButton.c_str());
                expect(eq(formatShownDashboards(ctx), std::string("beta alpha gamma")));
                expect(eq(gState->selection->_filters.size(), 1UZ)) << "one favorites filter replaces the other";
            };

            "dates filter the dashboards by when they were last used"_test = [ctx] {
                gState->resetSelectionPage();
                gState->selection->_dateFilterRow.pendingDate = kBetweenBothLastUsedDates;
                const std::string addFilterButton             = std::format("{}/{}", OpenDashboardPage::kDateFilterRowId, components::detail::kAddFilterButtonIcon);
                useSidebarAsRef(ctx);
                ctx->ItemClick(addFilterButton.c_str());
                expect(eq(formatShownDashboards(ctx), std::string("alpha gamma"))) << "never used counts as before";

                gState->selection->_filters.clear();
                chooseComboOption(ctx, std::format("{}/{}", OpenDashboardPage::kDateFilterRowId, components::DateFilterRow::kDirectionComboId).c_str(), components::DateFilterRow::kAfterLabel);
                ctx->ItemClick(addFilterButton.c_str());
                expect(eq(formatShownDashboards(ctx), std::string("beta")));
                ctx->ItemClick(addFilterButton.c_str());
                expect(eq(gState->selection->_filters.size(), 1UZ)) << "a second After filter replaces the first";
            };
        };

        ImGuiTest* treeTest = IM_REGISTER_TEST(engine(), "open_dashboard_page", "tree views");
        treeTest->GuiFunc   = &drawPage;
        treeTest->TestFunc  = [](ImGuiTestContext* ctx) {
            gState->resetSelectionPage();
            const auto isShown      = [ctx](const char* name) { return ctx->ItemExists(test::itemRefAtAnyDepth(name).c_str()); };
            const auto waitForShown = [ctx, isShown](const char* name, bool shown) { test::waitUntil(ctx, std::format("'{}' is {}", name, shown ? "shown" : "hidden"), [isShown, name, shown] { return isShown(name) == shown; }); };

            "the file tree folds and unfolds its folders, and a double click opens a dashboard"_test = [ctx, waitForShown] {
                useSidebarAsRef(ctx);
                ctx->ItemClick(test::itemRefAtAnyDepth(OpenDashboardPage::kFileTreeLabel).c_str());
                useMainContentAsRef(ctx);
                ctx->ItemClick(test::itemRefAtAnyDepth(OpenDashboardPage::kExpandAllButtonLabel).c_str());
                for (const char* name : {"alpha", "beta", "gamma"}) {
                    waitForShown(name, true);
                }
                ctx->ItemClick(test::itemRefAtAnyDepth(OpenDashboardPage::kCollapseAllButtonLabel).c_str());
                waitForShown("beta", false);
                ctx->ItemClick(test::itemRefAtAnyDepth(OpenDashboardPage::kExpandAllButtonLabel).c_str());
                waitForShown("beta", true);

                ctx->ItemClick("**/beta");
                expect(gState->selection->_selectedDashboard == findDashboard("beta"));
                expect(eq(gState->numLoadRequests, 0UZ)) << "one click only selects";
                ctx->ItemDoubleClick("**/gamma");
                test::waitUntil(ctx, "a dashboard is requested", [] { return gState->numLoadRequests > 0UZ; });
                expect(gState->requestedDashboard == findDashboard("gamma"));
            };

            "the custom tree shows the dashboards which have every key"_test = [ctx, isShown, waitForShown] {
                useSidebarAsRef(ctx);
                ctx->ItemClick(test::itemRefAtAnyDepth(OpenDashboardPage::kCustomTreeLabel).c_str());
                ctx->ItemInputValue(test::itemRefAtAnyDepth(components::EditableStringList::kEntryInputId).c_str(), "machine");
                expect(gState->selection->_customTreeKeys.size() == 1UZ) << fatal << "one key is entered";

                useMainContentAsRef(ctx);
                ctx->ItemClick(test::itemRefAtAnyDepth(OpenDashboardPage::kExpandAllButtonLabel).c_str());
                waitForShown("alpha", true);
                expect(isShown("sis18") && isShown("sis100")) << "the values of the key are the folders";
                expect(isShown("beta"));
                expect(!isShown("gamma")) << "it has no 'machine' tag";

                useSidebarAsRef(ctx);
                ctx->ItemClick(std::format("{}/$$0/{}", OpenDashboardPage::kCustomTreeKeysId, components::EditableStringList::kDeleteEntryButtonIcon).c_str());
                expect(gState->selection->_customTreeKeys.empty()) << "the key is deleted";
                useMainContentAsRef(ctx);
                waitForShown("gamma", true);
            };
        };

        ImGuiTest* sourceTest = IM_REGISTER_TEST(engine(), "open_dashboard_page", "sources");
        sourceTest->GuiFunc   = &drawPage;
        sourceTest->TestFunc  = [](ImGuiTestContext* ctx) {
            "a source is added, hidden, shown and removed with its dashboards"_test = [ctx] {
                gState->resetSelectionPage();
                const std::string secondSource = (gState->directory.path / "second").native();
                test::writeDashboardFile(std::filesystem::path(secondSource) / "delta.ddd", kNeverUsedHeader, test::kEmptyFlowgraph);

                useSidebarAsRef(ctx);
                ctx->ItemClick(test::itemRefAtAnyDepth(OpenDashboardPage::kAddSourceButtonLabel).c_str());
                test::waitUntil(ctx, "a popup is open", [] { return frontmostPopupWindow() != nullptr; });
                ctx->SetRef(frontmostPopupId());
                ctx->ItemInputValue(OpenDashboardPage::kSourcePathInputId, secondSource.c_str());
                waitUntilNoPopupIsOpen(ctx);
                expect(formatShownDashboards(ctx).contains("delta")) << formatShownDashboards(ctx);

                const std::string sourceId = escapeSlashes(secondSource);
                const std::string checkbox = std::format("{}/{}", sourceId, sourceId);
                useSidebarAsRef(ctx);
                ctx->ItemClick(checkbox.c_str());
                expect(!formatShownDashboards(ctx).contains("delta")) << "a disabled source hides its dashboards";
                ctx->ItemClick(checkbox.c_str());
                expect(formatShownDashboards(ctx).contains("delta"));

                ctx->ItemClick(std::format("{}/{}", sourceId, OpenDashboardPage::kRemoveSourceButtonIcon).c_str());
                expect(eq(formatShownDashboards(ctx), std::string("beta alpha gamma"))) << "the other source is kept";
                expect(findDashboard("delta") == nullptr);
                expect(std::filesystem::exists(std::filesystem::path(secondSource) / "delta.ddd")) << "the file itself is kept";
            };
        };

        ImGuiTest* currentDashboardTest = IM_REGISTER_TEST(engine(), "open_dashboard_page", "opening, saving and closing");
        currentDashboardTest->GuiFunc   = &drawPage;
        currentDashboardTest->TestFunc  = [](ImGuiTestContext* ctx) {
            "Load asks for the selected dashboard, the empty dashboard button for none"_test = [ctx] {
                gState->resetSelectionPage();
                gState->selection->_selectedDashboard = findDashboard("alpha");
                useMainContentAsRef(ctx);
                ctx->ItemClick(iconButtonRef(OpenDashboardPage::kLoadButtonLabel).c_str());
                expect(eq(gState->numLoadRequests, 1UZ));
                expect(gState->requestedDashboard == findDashboard("alpha"));

                ctx->ItemClick(iconButtonRef(OpenDashboardPage::kOpenEmptyDashboardButtonLabel).c_str());
                expect(eq(gState->numLoadRequests, 2UZ));
                expect(gState->requestedDashboard == nullptr);
            };

            "Save as writes the open dashboard to the chosen source, Save writes it there again"_test = [ctx] {
                gState->resetSelectionPage();
                gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_layout.grc", "in memory");
                gState->waitForScheduler(ctx);
                const std::filesystem::path savedFile = std::filesystem::path(gState->dashboardsPath()) / "copied.ddd";

                ctx->SetRef("//Host");
                ctx->ItemClick(iconButtonRef(OpenDashboardPage::kSaveAsButtonLabel).c_str());
                test::waitUntil(ctx, "a popup is open", [] { return frontmostPopupWindow() != nullptr; });
                ctx->SetRef(frontmostPopupId());
                ctx->ItemClick(escapeSlashes(gState->dashboardsPath()).c_str());
                ctx->ItemInputValue(OpenDashboardPage::kSaveAsNameInputId, "copied");
                waitUntilNoPopupIsOpen(ctx);
                expect(std::filesystem::exists(savedFile)) << savedFile.native();
                expect(findDashboard("copied") != nullptr) << "the saved dashboard is listed";
                expect(gState->dashboard->description == findDashboard("copied")) << "the open dashboard is now the saved one";

                std::filesystem::remove(savedFile);
                ctx->SetRef("//Host");
                ctx->ItemClick(iconButtonRef(OpenDashboardPage::kSaveButtonLabel).c_str());
                expect(std::filesystem::exists(savedFile));

                ctx->ItemClick(iconButtonRef(OpenDashboardPage::kCloseButtonLabel).c_str());
                expect(eq(gState->numCloseRequests, 1UZ));
                gState->unloadDashboard();
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "open_dashboard_page";
    TestApp app(options);
    app.initImGui();

    TestState state;
    gState = std::addressof(state);
    registerAppBlocks(gr::globalBlockRegistry());

    const bool result = app.runTests();
    state.selection.reset();
    state.unloadDashboard();
    gState = nullptr;
    return result ? 0 : 1;
}
