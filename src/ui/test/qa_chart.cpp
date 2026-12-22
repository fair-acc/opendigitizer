#include "App.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"
#include "imgui.h"

#include <boost/ut.hpp>

#include <gnuradio-4.0/BlockRegistry.hpp>
#include <gnuradio-4.0/Graph_yaml_importer.hpp>
#include <gnuradio-4.0/Profiler.hpp>
#include <gnuradio-4.0/Scheduler.hpp>

#include <Dashboard.hpp>
#include <DashboardPage.hpp>
#include <ToolbarView.hpp>

#include "blocks/ImControlValue.hpp"
#include "blocks/ImPlotSink.hpp"
#include "blocks/ValueSource.hpp"
#include "charts/LocalisationChart.hpp"
#include "charts/SpectrumPlot.hpp"
#include "charts/SpectrumView.hpp"
#include "charts/YYChart.hpp"
#include "components/TunerView.hpp"

#include <cmrc/cmrc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

using namespace gr::od;

CMRC_DECLARE(sample_dashboards);
CMRC_DECLARE(ui_test_assets);

using namespace boost;
using namespace boost::ut;

struct TestState : public test::TestDashboardRunner {
    std::shared_ptr<DashboardPage> dashboardPage;
    DashboardPage::Mode            pageMode = DashboardPage::Mode::View; // Interaction: the legend's signals can be dragged
};

TestState* gState = nullptr;

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        const auto drawDashboard = [](ImGuiTestContext*) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);

            ImGui::SetWindowPos({0, 0});
            ImGui::SetWindowSize(ImVec2(800, 800));

            if (gState->dashboard) {
                if (gState->dashboard->isInitialised) {
                    static ToolbarView toolbar;
                    test::drawToolbarAtCursor(toolbar, gState->dashboard->session, false);
                }
                if (!gState->dashboardPage) {
                    gState->dashboardPage = std::make_shared<DashboardPage>();
                    gState->dashboardPage->setDashboard(*gState->dashboard);
                }
                gState->dashboardPage->draw(gState->pageMode);
                ut::expect(!gState->dashboard->uiWindows.empty());
            }
        };

        ImGuiTest* t = IM_REGISTER_TEST(engine(), "chart_dashboard", "DashboardPage::drawPlot");
        t->GuiFunc   = drawDashboard;

        t->TestFunc = [](ImGuiTestContext* ctx) {
            gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_chart.grc");
            gState->waitForScheduler(ctx);
            gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

            "DashboardPage::drawPlot"_test = [ctx] {
                ctx->SetRef("Test Window");

                auto sinkPtr = charts::SinkRegistry::instance().findSink([](const auto& sink) { return sink.name() == "sinesSink"; });
                ut::expect(sinkPtr != nullptr);

                test::waitUntilAllSamplesDrawn(ctx, *gState->dashboard);
                ut::expect(ut::eq(sinkPtr->sampleCount(), 2000UZ)) << "n_samples_max of SineClock in qa_chart.grc";

                captureScreenshot(*ctx);
            };

            "a SpectrumView hides its top pane's frequency axis, which the waterfall below it shows"_test = [] {
                // the panes, by their axes: the spectrum's Y1 is its magnitude, the waterfall shares its frequency range
                const ImPlotPlot* spectrum = test::ImGuiTestApp::findPlot([](const ImPlotPlot& plot) { return plot.Axes[ImAxis_Y1].HasLabel() && std::string_view(plot.GetAxisLabel(plot.Axes[ImAxis_Y1])).starts_with("magnitude"); });
                expect(fatal(spectrum != nullptr)) << "the spectrum pane";
                const ImPlotAxis& frequency = spectrum->Axes[ImAxis_X1];
                expect(!frequency.HasTickLabels() && !frequency.HasLabel()) << "placement None by default";
                const ImPlotPlot* waterfall = test::ImGuiTestApp::findPlot([&](const ImPlotPlot& plot) { return &plot != spectrum && plot.Axes[ImAxis_X1].Range.Min == frequency.Range.Min && plot.Axes[ImAxis_X1].Range.Max == frequency.Range.Max; });
                expect(fatal(waterfall != nullptr)) << "the waterfall pane";
                expect(waterfall->Axes[ImAxis_X1].HasTickLabels()) << "the waterfall's linked frequency axis keeps its labels";
            };

            "YYChart scatter draws one marker per sine-cosine sample"_test = [ctx] {
                gState->dashboardPage.reset();
                gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_yy_scatter.grc");
                gState->waitForScheduler(ctx);
                expect(gState->waitUntil(ctx, "200 markers drawn", [] {
                    const auto* yy = gState->chart<const charts::YYChart>("YYChart");
                    return yy != nullptr && yy->drawnMarkers() == 200UZ;
                }));
                captureScreenshot(*ctx);
            };

            "the spectrum charts' frequency range and f0 follow their inputs; a drag overrides them, its release sends them snapped to bins, follow_inputs resets them"_test = [ctx] {
                gState->dashboardPage.reset();
                gState->reload(cmrc::sample_dashboards::get_filesystem(), "assets/sampleDashboards/SpectrumRangeDemo.grc");
                gState->waitForScheduler(ctx);
                const auto spectrum     = [] { return gState->chart<charts::SpectrumView>("SpectrumView"); };
                const auto spectrumPlot = [] { return gState->chart<charts::SpectrumPlot>("SpectrumPlot"); };
                const auto block        = [](std::string_view name) { return gState->findBlockInRootGraph(name); };
                const auto onScreen     = [](const ImVec2& p) { return p.x > 0.f && p.x < ImGui::GetIO().DisplaySize.x && p.y > 0.f && p.y < ImGui::GetIO().DisplaySize.y; };
                const auto drawn        = [&](const auto* c) { return c != nullptr && c->drawnHandles().transform([&](const auto& h) { return onScreen(h[0]) && onScreen(h[1]) && onScreen(h[2]); }).value_or(false); };
                expect(gState->waitUntil(ctx, "both charts draw the range and f0 at their inputs, on screen once the frequency axis has fitted the spectrum", [&] { return drawn(spectrum()) && drawn(spectrumPlot()); })) << fatal;
                auto* chart = spectrum();
                auto* plot  = spectrumPlot();
                if (chart == nullptr || plot == nullptr) {
                    expect(false) << "both spectrum charts found";
                    return;
                }
                expect(eq(chart->shownRange()[0], 99.8e6) && eq(chart->shownRange()[1], 100.2e6) && eq(chart->shownF0(), 100.0e6));
                const auto labelled = [&](std::string_view name) { return std::ranges::any_of(chart->drawnMarkerLabels(), [name](const std::string& l) { return l.starts_with(name); }); };
                expect(labelled("f\u208B ") && labelled("f\u208A ") && labelled("f\u2080 ")) << "f₋, f₊ and f₀ labelled";
                {
                    double lowest  = 0.0;
                    double highest = 0.0;
                    expect(plot->withNewestBins([&](std::span<const float> bins) {
                        lowest  = static_cast<double>(std::ranges::min(bins));
                        highest = static_cast<double>(std::ranges::max(bins));
                    })) << fatal;
                    const double inset     = 0.05 * (highest - lowest);
                    const auto [low, high] = plot->shownRange();
                    expect(approx(low, lowest + inset, 1e-6 * highest) && approx(high, highest - inset, 1e-6 * highest)) << std::format("unset: the visible spectrum {} .. {} inset 5 %, got {} .. {}", lowest, highest, low, high);
                    expect(approx(plot->shownF0(), 0.5 * (low + high), 1e-6 * highest)) << "unset f0: the range's centre";
                }
                for (const std::string_view name : {"fmaxDisplay", "fmaxSink", "f0Display"}) {
                    expect(block(name) != nullptr) << fatal << name;
                }
                auto*      display   = static_cast<ImControlValue<double>*>(block("fmaxDisplay")->raw());
                auto*      f0Display = static_cast<ImControlValue<double>*>(block("f0Display")->raw());
                auto*      sink      = static_cast<ImPlotSink<double>*>(block("fmaxSink")->raw());
                const auto received  = [](const auto* shown) { return shown->_received.load() ? std::optional(shown->_last.load()) : std::nullopt; };
                const auto onBin     = [&](double f) {
                    bool found = false;
                    chart->withNewestBins([&](std::span<const float> bins) { found = std::ranges::contains(bins, static_cast<float>(f)); });
                    return found;
                };

                expect(gState->waitUntil(ctx, "the sources publish their initial range and f0 to the displays", [&] { return received(display) == 100.2e6 && received(f0Display) == 100.0e6; }));
                expect(gState->waitUntil(ctx, "the time plot's sink receives the initial maximum", [&] {
                    const DataGuard guard = sink->signalSink()->dataGuard();
                    return sink->signalSink()->sampleCount() > 0UZ;
                }));

                const auto high = (*chart->drawnHandles())[1];
                ctx->MouseMoveToPos(high);
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(ImVec2(high.x - 40.f, high.y));
                expect(lt(chart->shownRange()[1], 100.2e6)) << "the drag moves the edge";
                expect(received(display) == 100.2e6) << "nothing sent while held";
                ctx->MouseUp(ImGuiMouseButton_Left);
                expect(gState->waitUntil(ctx, "the release sends the dragged maximum via fmaxSource to its display", [&] { return received(display) != 100.2e6; })) << fatal;
                const double dragged = *received(display);
                expect(eq(dragged, chart->shownRange()[1]) && onBin(dragged)) << "snapped to a frequency bin";
                expect(!chart->follow_inputs.value) << "a drag stops following the inputs";
                expect(gState->waitUntil(ctx, "the display shows it, right-aligned", [&] { return display->_drawnNumber == std::format("{:.1f}", dragged) && std::abs(display->_drawnRightGap) < 0.5f; })) << display->_drawnNumber;
                expect(gState->waitUntil(ctx, "the time plot's sink receives it", [&] {
                    const DataGuard guard = sink->signalSink()->dataGuard();
                    return sink->signalSink()->sampleCount() > 1UZ;
                }));

                const auto [low, upper, marker] = *chart->drawnHandles();
                ctx->MouseMoveToPos(upper);
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(ImVec2(low.x - 30.f, upper.y));
                ctx->MouseUp(ImGuiMouseButton_Left);
                expect(gState->waitUntil(ctx, "an edge dragged past the other stops at range_min_width", [&] { return received(display) != dragged; }));
                expect(ge(chart->shownRange()[1] - chart->shownRange()[0], chart->range_min_width.value)) << std::format("{} .. {}", chart->shownRange()[0], chart->shownRange()[1]);

                ctx->MouseMoveToPos(marker);
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(ImVec2(marker.x + 30.f, marker.y));
                ctx->MouseUp(ImGuiMouseButton_Left);
                expect(gState->waitUntil(ctx, "the release sends the dragged f0, snapped, via f0Source to its display", [&] { return received(f0Display) != 100.0e6; })) << fatal;
                const double draggedF0 = *received(f0Display);
                expect(gt(draggedF0, 100.0e6) && eq(draggedF0, chart->shownF0()) && onBin(draggedF0));

                UiGraphBlock* chartBlock = gState->dashboard->session.graphModel.recursiveFindBlockByName("spectrum").block;
                expect(chartBlock != nullptr) << fatal;
                const double draggedMax = chart->shownRange()[1];
                chartBlock->setSetting("range_max", gr::pmt::Value(100.3e6));
                expect(gState->waitUntil(ctx, "a later input reaches the setting", [&] { return chart->range_max.value == 100.3e6; }));
                expect(eq(chart->shownRange()[1], draggedMax)) << "the drag wins over the input";
                chartBlock->setSetting("follow_inputs", gr::pmt::Value(true));
                expect(gState->waitUntil(ctx, "follow_inputs returns the range and f0 to their inputs", [&] { return chart->shownRange()[1] == 100.3e6 && chart->shownF0() == chart->f0.value; }));
                captureScreenshot(*ctx);
            };

            "LocalisationChart draws the hyperbolas of the arrival events and the position the locator published"_test = [ctx] {
                gState->dashboardPage.reset();
                gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_localisation.grc");
                gState->waitForScheduler(ctx);
                const auto chart = [] { return gState->chart<charts::LocalisationChart>("LocalisationChart"); };
                expect(gState->waitUntil(ctx, "three sequential-pair hyperbolas and the published position drawn", [&] { return chart() != nullptr && chart()->drawn().curves == 3UZ && chart()->drawnPosition().has_value(); }));
                if (chart() == nullptr || !chart()->drawnPosition()) {
                    return;
                }
                const auto [x, y] = *chart()->drawnPosition();
                expect(lt(std::hypot(x - 0.3, y - 0.2), 1e-6)) << std::format("({}, {})", x, y);
                std::optional<std::uint64_t> lastGeneration;
                std::size_t                  lastTraced = 0UZ;
                std::size_t                  changes    = 0UZ;
                std::size_t                  retraced   = 0UZ; // traces at an unchanged event generation
                expect(gState->waitUntil(ctx, "three new event generations, each traced once", [&] {
                    const auto* c = chart();
                    if (c == nullptr || !c->tracedGeneration()) {
                        return false;
                    }
                    if (lastGeneration == c->tracedGeneration()) {
                        retraced += c->tracedEvents() - lastTraced;
                    } else if (lastGeneration) {
                        ++changes;
                    }
                    lastGeneration = c->tracedGeneration();
                    lastTraced     = c->tracedEvents();
                    return changes >= 3UZ;
                }));
                expect(eq(retraced, 0UZ)) << "traced once per received event, not per draw";
                const auto& drawn = chart()->drawn();
                expect(eq(drawn.receivers, 4UZ) && gt(drawn.intersections, 0UZ) && drawn.status && eq(drawn.curveLabels, 0UZ)) << "the defaults: receivers, intersections, status; no curve labels";
                captureScreenshot(*ctx);

                auto& shown              = *chart();
                shown.show_curves        = false;
                shown.show_intersections = false;
                shown.show_receivers     = false;
                shown.show_position      = false;
                shown.show_status        = false;
                expect(gState->waitUntil(ctx, "every layer switched off", [&] {
                    const auto& d = chart()->drawn();
                    return d.curves == 0UZ && d.intersections == 0UZ && d.receivers == 0UZ && !d.position && !d.status;
                }));
                shown.show_curves       = true;
                shown.show_curve_labels = true;
                expect(gState->waitUntil(ctx, "each curve labelled", [&] {
                    const auto& d = chart()->drawn();
                    return d.curves == 3UZ && d.curveLabels == 3UZ;
                }));
            };

#if defined(OD_ACOUSTIC_CAMERA) && defined(OD_TRIGGER_BLOCKS)
            "each localisation dashboard locates its simulated orbiting source in its four broadband layers (the fork arrays add a phase layer), stereo draws its one hyperbola, each shown channel marks its onset"_test = [ctx] {
                for (const std::string_view array : {"Square", "Tetrahedron", "Line", "Uma16", "Stereo"}) {
                    gState->dashboardPage.reset();
                    gState->reload(cmrc::sample_dashboards::get_filesystem(), std::format("assets/sampleDashboards/XtraLocalisation{}.grc", array).c_str());
                    gState->waitForScheduler(ctx);
                    const auto                     chart  = [] { return gState->chart<const charts::LocalisationChart>("LocalisationChart"); };
                    const bool                     stereo = array == "Stereo";
                    const std::vector<std::size_t> shown  = array == "Stereo" ? std::vector<std::size_t>{0UZ, 1UZ} : array == "Uma16" ? std::vector<std::size_t>{1UZ, 14UZ, 7UZ, 8UZ} : std::vector<std::size_t>{0UZ};
                    std::array<bool, 4UZ>          layerSeen{};
                    expect(gState->waitUntil(ctx, std::format("{}: the threshold, correlated, continuous and envelope layers draw {}", array, stereo ? "one hyperbola" : "a published position"), [&] {
                        const auto* c = chart();
                        if (c == nullptr || c->drawnLayers().size() != (array == "Square" ? 4UZ : 5UZ)) {
                            return false;
                        }
                        for (std::size_t k = 0UZ; k < layerSeen.size(); ++k) { // each layer at least once: a slow frame rate may never catch all four in one frame
                            layerSeen[k] = layerSeen[k] || (stereo ? c->drawnLayers()[k].curves == 1UZ : c->drawnPositions()[k].has_value());
                        }
                        return std::ranges::all_of(layerSeen, std::identity{});
                    })) << array;
                    const auto newest = [](std::string_view name) -> std::optional<gr::DataSet<float>> {
                        const auto block = gState->findBlockInRootGraph(name);
                        if (block == nullptr) {
                            return std::nullopt;
                        }
                        const auto*     sink  = static_cast<const ImPlotSink<gr::DataSet<float>>*>(block->raw());
                        const DataGuard guard = sink->signalSink()->dataGuard();
                        return sink->signalSink()->dataSets().empty() ? std::nullopt : std::optional(sink->signalSink()->dataSets().back());
                    };
                    expect(gState->waitUntil(ctx, std::format("{}: a triggered snapshot and a spectrum", array), [&] { return newest(std::format("snapshotSink{}", shown.front())) && newest("spectrum"); })) << array;
                    if (array != "Square") { // the fork arrays: the first two band-passed channels against each other
                        expect(gState->waitUntil(ctx, std::format("{}: the Lissajous view draws its markers", array), [] {
                            const auto* yy = gState->chart<const charts::YYChart>("YYChart");
                            return yy != nullptr && yy->drawnMarkers() > 0UZ;
                        })) << array;
                    }
                    const auto onsetAt = [](std::string name) {
                        return [name = std::move(name)](const gr::DataSet<float>& ds) -> std::optional<std::ptrdiff_t> {
                            for (const auto& [index, map] : ds.timing_events | std::views::join) {
                                if (const auto it = map.find(gr::tag::kTriggerName); it != map.end() && it->second.value_or(std::string_view{}) == name) {
                                    return index;
                                }
                            }
                            return std::nullopt;
                        };
                    };
                    const std::ptrdiff_t rate           = array == "Uma16" ? 48000 : 96000; // Hz: the UMA16v2's maximum, the other soundcards'
                    const std::ptrdiff_t cut            = rate / 100;                       // n_pre
                    const std::ptrdiff_t acrossAperture = rate / 1000;                      // 1 ms: 0.34 m, wider than either array
                    for (const std::size_t c : shown | std::views::drop(1)) {
                        std::ptrdiff_t onset = 0;
                        expect(gState->waitUntil(ctx, std::format("{}: audio{}'s snapshot, cut at audio{}'s onset, marks its own", array, c, shown.front()), [&] {
                            const auto at = newest(std::format("snapshotSink{}", c)).and_then(onsetAt(std::format("audio{}", c)));
                            onset         = at.value_or(0);
                            return at.has_value();
                        })) << array;
                        expect(std::abs(onset - cut) <= acrossAperture) << std::format("{}: audio{} {} samples from the cut", array, c, onset - cut);
                    }
                    captureScreenshot(*ctx);
                }
            };

            // disabled until the switchable dashboard's channel routing keeps its outputs aligned under load:
            // under software rendering (CI's llvmpipe) its Selectors (back_pressure false) drop samples per output, and the "line" preset's envelope layer never locates; passes on a GPU
            skip / "the array choice switches geometry, simulation and plotted channels live; every array locates its source"_test = [ctx] {
                gState->dashboardPage.reset();
                gState->reload(cmrc::sample_dashboards::get_filesystem(), "assets/sampleDashboards/XtraLocalisation.grc");
                gState->waitForScheduler(ctx);
                const auto chart        = [] { return gState->chart<const charts::LocalisationChart>("LocalisationChart"); };
                const auto onsetFromCut = [](std::size_t slot, std::size_t channel) -> std::optional<std::ptrdiff_t> {
                    const auto block = gState->findBlockInRootGraph(std::format("snapshotSink{}", slot));
                    if (block == nullptr) {
                        return std::nullopt;
                    }
                    const auto*     sink  = static_cast<const ImPlotSink<gr::DataSet<float>>*>(block->raw());
                    const DataGuard guard = sink->signalSink()->dataGuard();
                    if (sink->signalSink()->dataSets().empty()) {
                        return std::nullopt;
                    }
                    for (const auto& [index, map] : sink->signalSink()->dataSets().back().timing_events | std::views::join) {
                        if (const auto it = map.find(gr::tag::kTriggerName); it != map.end() && it->second.value_or(std::string_view{}) == std::format("audio{}", channel)) {
                            return index - 1440; // n_pre
                        }
                    }
                    return std::nullopt;
                };
                struct Preset {
                    std::string_view         name;
                    std::size_t              receivers;
                    std::vector<std::size_t> shown;
                    double                   aperture; // m, between the farthest shown microphones
                };
                for (const auto& [name, receivers, shown, aperture] : {Preset{"square", 4UZ, {0UZ, 1UZ, 2UZ, 3UZ}, 1.7}, Preset{"stereo", 2UZ, {0UZ, 1UZ}, 0.3}, Preset{"line", 4UZ, {0UZ, 1UZ, 2UZ, 3UZ}, 9.0}, Preset{"line 0.3 m", 4UZ, {0UZ, 1UZ, 2UZ, 3UZ}, 0.3}, Preset{"tetrahedron", 4UZ, {0UZ, 1UZ, 2UZ, 3UZ}, 0.3}, Preset{"UMA16", 16UZ, {1UZ, 14UZ, 7UZ, 8UZ}, 0.18}}) {
                    if (name != "square") { // the default, applied at start
                        const UiGraphBlock* control = gState->dashboard->session.graphModel.recursiveFindBlockByName("array").block;
                        expect(control != nullptr) << fatal;
                        ctx->ItemClick(test::controlItemId(ctx, "//Test Window/##Toolbar", control->blockUniqueName, "##array"));
                        ctx->ItemClick(std::format("//$FOCUSED/{}", name).c_str());
                    }
                    const bool            stereo = name == "stereo";
                    std::array<bool, 4UZ> layerSeen{};
                    expect(gState->waitUntil(ctx, std::format("{}: {} receivers and, threshold, correlated, continuous and envelope alike, {}", name, receivers, stereo ? "one hyperbola" : "a located position"), [&] {
                        const auto* c = chart();
                        if (c == nullptr || c->drawn().receivers != receivers || c->drawnLayers().size() != 5UZ) {
                            return false;
                        }
                        for (std::size_t k = 0UZ; k < layerSeen.size(); ++k) { // each layer at least once: a slow frame rate may never catch all four in one frame
                            layerSeen[k] = layerSeen[k] || (stereo ? c->drawnLayers()[k].curves == 1UZ : c->drawnPositions()[k].has_value());
                        }
                        return std::ranges::all_of(layerSeen, std::identity{});
                    })) << name;
                    const auto acrossAperture = static_cast<std::ptrdiff_t>(std::ceil(aperture / 343.0 * 48000.0)) + 2; // samples
                    for (std::size_t slot = 1UZ; slot < shown.size(); ++slot) {
                        expect(gState->waitUntil(ctx, std::format("{}: audio{} marks its onset in slot {}, within {} samples of the cut", name, shown[slot], slot, acrossAperture), [&] { //
                            return onsetFromCut(slot, shown[slot]).transform([&](std::ptrdiff_t fromCut) { return std::abs(fromCut) <= acrossAperture; }).value_or(false);
                        })) << name;
                    }
                    captureScreenshot(*ctx);
                }
            };

            "the line's band choice 'fork 440 Hz' moves to the 0.3 m line and a struck fork, which the continuous layer locates"_test = [ctx] {
                gState->dashboardPage.reset();
                gState->reload(cmrc::sample_dashboards::get_filesystem(), "assets/sampleDashboards/XtraLocalisationLine.grc");
                gState->waitForScheduler(ctx);
                const auto          chart   = [] { return gState->chart<const charts::LocalisationChart>("LocalisationChart"); };
                const UiGraphBlock* control = gState->dashboard->session.graphModel.recursiveFindBlockByName("band").block;
                expect(control != nullptr) << fatal;
                ctx->ItemClick(test::controlItemId(ctx, "//Test Window/##Toolbar", control->blockUniqueName, "##band"));
                ctx->ItemClick("//$FOCUSED/fork 440 Hz");
                constexpr double kOrbitRadius   = 0.2;  // m, LINE_FORK's orbit around (0.2, 0.5)
                constexpr double kForkTolerance = 0.05; // m, the fork's bound in qa_DelayLocalisation
                expect(gState->waitUntil(ctx, "the chart's receivers move to the 0.3 m line", [&] {
                    const auto* c = chart();
                    return c != nullptr && std::ranges::all_of(opendigitizer::localisation::pointsOf(c->element_positions.value), [](const auto& p) { return std::abs(p[0]) <= 0.15 + 1e-9; });
                }));
                const auto onOrbit = [&](std::size_t layer) {
                    const auto* c = chart();
                    return c != nullptr && c->drawnPositions().size() == 5UZ && c->drawnPositions()[layer].transform([&](const auto& p) { return std::abs(std::hypot(p[0] - 0.2, p[1] - 0.5) - kOrbitRadius) < kForkTolerance; }).value_or(false);
                };
                expect(gState->waitUntil(ctx, "the continuous layer locates the fork on its orbit", [&] { return onOrbit(2UZ); }));
                expect(gState->waitUntil(ctx, "the phase layer, framed at the fork's envelope onsets, locates it on its orbit", [&] { return onOrbit(4UZ); }));
                captureScreenshot(*ctx);
            };
#endif
        };

        ImGuiTest* drop = IM_REGISTER_TEST(engine(), "chart_drop", "a signal dropped onto a chart");
        drop->GuiFunc   = drawDashboard;
        drop->TestFunc  = [](ImGuiTestContext* ctx) {
            "a signal dropped onto the YYChart that draws it changes nothing, and the UI does not lock its sink a second time"_test = [ctx] {
                gState->dashboardPage.reset();
                gState->pageMode = DashboardPage::Mode::Interaction;
                gState->reload(cmrc::ui_test_assets::get_filesystem(), "examples/qa_yy_scatter.grc");
                gState->waitForScheduler(ctx);
                const auto yy = [] { return gState->chart<const charts::YYChart>("YYChart"); };
                expect(gState->waitUntil(ctx, "200 markers drawn", [&] { return yy() != nullptr && yy()->drawnMarkers() == 200UZ; }));
                // the correlation's X axis is named after its X signal, cosine
                const ImPlotPlot* plot = test::ImGuiTestApp::findPlot([](const ImPlotPlot& candidate) { return candidate.Axes[ImAxis_X1].HasLabel() && std::string_view(candidate.GetAxisLabel(candidate.Axes[ImAxis_X1])).starts_with("cosine"); });
                expect(fatal(plot != nullptr)) << "the YYChart's plot";
                const ImVec2 target = plot->PlotRect.GetCenter();

                ctx->SetRef("Test Window");
                ctx->MouseMove("**/cosine"); // the signal legend's entry
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(target);
                const ImGuiPayload* dragged = ImGui::GetDragDropPayload();
                expect(fatal(dragged != nullptr && dragged->IsDataType(charts::dnd::kPayloadType))) << "the signal is dragged over the chart";
                ctx->MouseUp(ImGuiMouseButton_Left);
                expect(gState->waitUntil(ctx, "the drop is handled", [] { return ImGui::GetDragDropPayload() == nullptr; }));
                expect(gState->waitUntil(ctx, "the YYChart draws its 200 markers again", [&] { return yy() != nullptr && yy()->drawnMarkers() == 200UZ; }));

                expect(eq(yy()->signalSinks().size(), 2UZ)) << "the dropped signal was drawn already";
                expect(yy()->data_sinks.value == std::vector<std::string>{"cosineSink", "sineSink"});
                gState->pageMode = DashboardPage::Mode::View;
            };
        };

        using Tuner     = std::unique_ptr<charts::TunerView>;
        ImGuiTest* band = IM_REGISTER_TEST(engine(), "chart_tuner", "band limit drag");
        band->SetVarsDataType<Tuner>();
        band->GuiFunc = [](ImGuiTestContext* ctx) {
            ImGui::SetNextWindowPos({40.f, 40.f});
            ImGui::SetNextWindowSize({580.f, 140.f});
            imw::Window window("Tuner limits", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            if (auto& tuner = ctx->GetVars<Tuner>()) {
                tuner->drawBandLimits();
                tuner->drawReadout(tuner->readoutDigits());
                tuner->sendFrequencies();
            }
        };
        band->TestFunc = [](ImGuiTestContext* ctx) {
            "Band edits retune on release"_test = [ctx] {
                auto& tuner = ctx->GetVars<Tuner>();
                tuner       = std::make_unique<charts::TunerView>(gr::property_map{{"tuner", std::string("RTLSDR:frequency")}, {"station_frequency", 87.5e6}});
                tuner->init(tuner->progress);
                gr::MsgPortIn in;
                expect(fatal(tuner->msgOut.connect(in).has_value()));
                tuner->sendFrequencies();
                {
                    auto initial = in.streamReader().get();
                    expect(eq(initial.size(), 1UZ));
                    expect(initial.consume(initial.size()));
                }

                ctx->SetRef("Tuner limits");
                ctx->MouseMove("##min");
                const ImVec2 start = ImGui::GetMousePos();
                ctx->MouseDown();
                ctx->MouseMoveToPos({start.x + 24.f, start.y});
                ctx->MouseMoveToPos({start.x + 48.f, start.y});
                expect(tuner->_bandEdit && tuner->_bandEdit->minHz > 87.5e6);
                expect(eq(tuner->station_frequency.value, 87.5e6));
                expect(eq(in.streamReader().available(), 0UZ));
                ctx->MouseUp();
                expect(tuner->station_frequency.value > 87.5e6);
                expect(eq(tuner->station_frequency.value, tuner->band_min.value));
                expect(eq(in.streamReader().available(), 1UZ));

                ctx->ItemInputValue("##min", "110");
                expect(tuner->_bandEdit.has_value());
                expect(tuner->band_min.value < 108e6);
                expect(eq(in.streamReader().available(), 1UZ));
                ctx->ItemInputValue("##max", "120");
                expect(!tuner->_bandEdit);
                expect(eq(tuner->band_min.value, 110e6));
                expect(eq(tuner->band_max.value, 120e6));
                expect(eq(tuner->station_frequency.value, 110e6));
                expect(eq(in.streamReader().available(), 2UZ));
                ctx->ItemInputValue("##typed", "112.375");
                expect(eq(tuner->station_frequency.value, 112.375e6));
                tuner.reset();
            };
        };
    }
};

namespace {
template<typename Registry>
void registerTestBlocks(Registry& registry) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
    registerWithIdPrefix<ImPlotSink, float, gr::DataSet<float>>(registry, kOpendigitizerIdPrefix);
#pragma GCC diagnostic pop
}
} // namespace

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "chart";

    auto& registry = gr::globalBlockRegistry();

    registerAppBlocks(registry);
    registerTestBlocks(registry);

    options.speedMode = ImGuiTestRunSpeed_Fast;
    TestApp app(options);

    // before the dashboard, which sets ImGui styles
    app.initImGui();
    TestState state;
    gState = std::addressof(state);

    auto result = app.runTests();
    return result ? 0 : 1;
}
