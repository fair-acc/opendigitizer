#include "App.hpp"
#include "FlowgraphPage.hpp"
#include "FlowgraphTestApp.hpp"
#include "ImGuiTestApp.hpp"
#include "TestDashboardRunner.hpp"

#include <boost/ut.hpp>
#include <cmrc/cmrc.hpp>
#include <imgui_node_editor_internal.h>

#include <array>
#include <cstdlib>
#include <numeric>
#include <print>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

CMRC_DECLARE(sample_dashboards);
CMRC_DECLARE(ui_test_assets);

using namespace gr::od;
using namespace boost::ut;

namespace {

struct LayoutCase {
    std::string_view                  name;
    std::string_view                  path; // in the sample dashboards, or in the test assets
    std::size_t                       maxCrossings = 0UZ;
    std::size_t                       cLinks       = 0UZ;   // into a block of a feedback path, whose input faces the way the take-off's output does
    std::span<const std::string_view> mirrored     = {};    // drawn right to left
    std::size_t                       upright      = 0UZ;   // of a filter ladder: delays drawn top to bottom, adders summing upwards
    bool                              stress       = false; // only laid out without overlaps
};

constexpr std::array<std::string_view, 2UZ> kFeedbackPaths{"sensor", "memory"};
constexpr std::array<std::string_view, 4UZ> kFeedbackGains{"a1_I", "a2_I", "a1_II", "a2_II"};

// crossings at most as many as now; no block overlaps another or lies under a connection, no connection leaves or enters against its port
constexpr std::array kLayoutCases{
    LayoutCase{"DemoDashboard", "assets/sampleDashboards/DemoDashboard.grc", 0UZ},
    LayoutCase{"ExtendedDemo", "examples/qa_layout_extended_demo.grc", 0UZ},
    LayoutCase{"UIControlledSines", "assets/sampleDashboards/UIControlledSines.grc", 0UZ},
    LayoutCase{"PropertyControl", "examples/qa_layout_property_control.grc", 0UZ},
    LayoutCase{"SpectrumRangeDemo", "assets/sampleDashboards/SpectrumRangeDemo.grc", 0UZ},
    LayoutCase{"FMRadio", "assets/sampleDashboards/FMRadio.grc", 0UZ},
    LayoutCase{"BlockOutlines", "examples/qa_layout_block_outlines.grc", 1UZ},
    LayoutCase{"FeedbackLoops", "assets/sampleDashboards/FeedbackLoops.grc", 0UZ, 2UZ, kFeedbackPaths},
    LayoutCase{"IirFilter", "assets/sampleDashboards/IirFilter.grc", 0UZ, 0UZ, kFeedbackGains, 10UZ},
    LayoutCase{"FirFilter", "assets/sampleDashboards/FirFilter.grc", 0UZ},
    LayoutCase{"Regions", "assets/sampleDashboards/Regions.grc", 0UZ},
    LayoutCase{"ExContextBeams", "assets/sampleDashboards/ExContextBeams.grc", 0UZ},
    LayoutCase{.name = "ExLocalisation", .path = "assets/sampleDashboards/ExLocalisation.grc", .stress = true},
};

std::string grcOf(const LayoutCase& layoutCase) {
    const auto file = layoutCase.path.starts_with("examples/") ? cmrc::ui_test_assets::get_filesystem().open(std::string(layoutCase.path)) : cmrc::sample_dashboards::get_filesystem().open(std::string(layoutCase.path));
    return {file.begin(), file.end()};
}

struct LayoutMetrics {
    std::size_t overlaps     = 0UZ;
    std::size_t throughNodes = 0UZ;
    std::size_t crossings    = 0UZ;
    std::size_t hooks        = 0UZ;
    std::size_t cLinks       = 0UZ;
    std::size_t unhopped     = 0UZ;
    std::size_t sharedRuns   = 0UZ;
};

struct Run {
    ImVec2             from, to;
    const UiGraphEdge* edge;
    std::size_t        link;
};

[[nodiscard]] bool isVertical(const Run& run) { return std::abs(run.from.x - run.to.x) < 1e-3f && std::abs(run.from.y - run.to.y) >= .5f; } // a hop's arc is neither
[[nodiscard]] bool isHorizontal(const Run& run) { return std::abs(run.from.y - run.to.y) < 1e-3f && std::abs(run.from.x - run.to.x) >= .5f; }

[[nodiscard]] bool crossesUnhopped(const Run& horizontal, const Run& vertical) {
    const float x = vertical.from.x, y = horizontal.from.y;
    return x > std::min(horizontal.from.x, horizontal.to.x) && x < std::max(horizontal.from.x, horizontal.to.x) && y > std::min(vertical.from.y, vertical.to.y) && y < std::max(vertical.from.y, vertical.to.y);
}

[[nodiscard]] bool sharesRun(const Run& a, const Run& b) {
    const auto overlap = [](float a0, float a1, float b0, float b1) { return std::min(std::max(a0, a1), std::max(b0, b1)) - std::max(std::min(a0, a1), std::min(b0, b1)) > 1.f; };
    if (isVertical(a) && isVertical(b)) {
        return std::abs(a.from.x - b.from.x) < 1.f && overlap(a.from.y, a.to.y, b.from.y, b.to.y);
    }
    return isHorizontal(a) && isHorizontal(b) && std::abs(a.from.y - b.from.y) < 1.f && overlap(a.from.x, a.to.x, b.from.x, b.to.x);
}

bool segmentsCross(ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d) {
    const auto  cross = [](ImVec2 o, ImVec2 p, ImVec2 q) { return (p.x - o.x) * (q.y - o.y) - (p.y - o.y) * (q.x - o.x); };
    const float d1 = cross(c, d, a), d2 = cross(c, d, b), d3 = cross(a, b, c), d4 = cross(a, b, d);
    return ((d1 > 0.f) != (d2 > 0.f)) && ((d3 > 0.f) != (d4 > 0.f)) && d1 != 0.f && d2 != 0.f && d3 != 0.f && d4 != 0.f;
}

LayoutMetrics measureDrawn(ImGuiTestContext* ctx, const LayoutCase& layoutCase);

LayoutMetrics measure(ImGuiTestContext* ctx, const LayoutCase& layoutCase) {
    gState->reloadFromYamlString(grcOf(layoutCase));
    gState->waitForScheduler(ctx);
    gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
    gState->flowgraphPage.requestRelayout(); // the samples store their positions: the layout is measured as Rearrange makes it
    return measureDrawn(ctx, layoutCase);
}

LayoutMetrics measureDrawn(ImGuiTestContext* ctx, const LayoutCase& layoutCase) {
    auto& editor = gState->flowgraphPage.currentEditor();
    ctx->Yield(10);
    FlowgraphTestApp::waitForSettledView(ctx, editor);
    ctx->Yield(60);
    FlowgraphTestApp::waitForSettledView(ctx, editor);
    if (std::getenv("OD_METRICS_CAPTURE") != nullptr) {
        test::ImGuiTestApp::captureScreenshot(*ctx, ImRect({0.f, 0.f}, ImGui::GetIO().DisplaySize));
    }

    editor.makeCurrent();
    auto*                      context = imw::node_editor::toEditorContextInternal(ax::NodeEditor::GetCurrentEditor());
    std::vector<UiGraphBlock*> blocks;
    std::vector<ImRect>        rects;
    for (auto& child : gState->currentRootBlock().childBlocks) {
        if (child->isHidden()) {
            continue;
        }
        const ImRect rect = editor.nodeRectInCanvas(*child);
        if (rect.GetWidth() <= 0.f) {
            continue;
        }
        blocks.push_back(child.get());
        rects.push_back(rect);
    }
    const auto indexOf = [&](const UiGraphBlock* block) { return static_cast<std::size_t>(std::ranges::find(blocks, block) - blocks.begin()); };

    std::size_t overlaps = 0UZ;
    for (std::size_t i = 0UZ; i < rects.size(); ++i) {
        for (std::size_t j = i + 1UZ; j < rects.size(); ++j) {
            ImRect a = rects[i];
            a.Expand(-1.f);
            if (a.Overlaps(rects[j])) {
                ++overlaps;
                std::println("  overlap: {} / {}", blocks[i]->blockName, blocks[j]->blockName);
            }
        }
    }

    struct Polyline {
        std::vector<ImVec2> points;
        std::size_t         source, target;
        std::string         label;
    };
    std::vector<Polyline>    links;
    std::vector<Run>         runs;
    std::size_t              throughNodes = 0UZ, hooks = 0UZ, cLinks = 0UZ, skipping = 0UZ;
    std::vector<std::size_t> component(rects.size());
    std::iota(component.begin(), component.end(), 0UZ);
    const auto root = [&component](std::size_t i) {
        while (component[i] != i) {
            i = component[i];
        }
        return i;
    };
    for (const UiGraphEdge& edge : gState->currentRootBlock().childEdges) {
        const std::size_t a = indexOf(edge.edgeSourcePort->ownerBlock), b = indexOf(edge.edgeDestinationPort->ownerBlock);
        if (a < rects.size() && b < rects.size()) {
            component[root(a)] = root(b);
        }
    }
    for (const UiGraphEdge& edge : gState->currentRootBlock().childEdges) {
        auto* link = context->FindLink(ax::NodeEditor::LinkId(&edge));
        if (link == nullptr || link->m_StartPin == nullptr || link->m_EndPin == nullptr) {
            continue;
        }
        const std::size_t source = indexOf(edge.edgeSourcePort->ownerBlock);
        const std::size_t target = indexOf(edge.edgeDestinationPort->ownerBlock);
        if (source >= blocks.size() || target >= blocks.size()) {
            continue;
        }
        const ImCubicBezierPoints curve = link->GetCurve();
        Polyline                  line{.points = {}, .source = source, .target = target, .label = std::format("{}->{}", blocks[source]->blockName, blocks[target]->blockName)};
        for (int i = 1; i < link->m_Path.Size; ++i) {
            runs.push_back({.from = link->m_Path[i - 1], .to = link->m_Path[i], .edge = &edge, .link = links.size()});
        }
        if (link->m_Path.Size >= 2) { // angled, see link_routing::route()
            for (const ImVec2& corner : link->m_Path) {
                if (!line.points.empty()) {
                    const ImVec2 from = line.points.back();
                    for (int i = 1; i < 10; ++i) {
                        line.points.push_back(ImLerp(from, corner, static_cast<float>(i) / 10.f));
                    }
                }
                line.points.push_back(corner);
            }
        } else {
            for (int i = 0; i <= 40; ++i) {
                line.points.push_back(ImCubicBezier(curve.P0, curve.P1, curve.P2, curve.P3, static_cast<float>(i) / 40.f));
            }
        }
        for (std::size_t n = 0UZ; n < rects.size(); ++n) {
            if (n == source || n == target) {
                continue;
            }
            ImRect inner = rects[n];
            inner.Expand(-2.f);
            if (std::ranges::any_of(line.points, [&inner](ImVec2 p) { return inner.Contains(p); })) {
                ++throughNodes;
                std::println("  through: {} crosses {}", line.label, blocks[n]->blockName);
            }
        }
        const ImVec2 startDir = link->m_StartPin->m_Dir;
        const ImVec2 endDir   = link->m_EndPin->m_Dir;
        const bool   angled   = link->m_Path.Size >= 2;
        const ImVec2 leaving  = angled ? link->m_Path[1] - link->m_Path[0] : curve.P3 - curve.P0; // an angled link leaves along its first run, arrives along its last
        const ImVec2 arriving = angled ? link->m_Path[link->m_Path.Size - 1] - link->m_Path[link->m_Path.Size - 2] : curve.P3 - curve.P0;
        const bool   hookOut  = (leaving.x * startDir.x + leaving.y * startDir.y) < 0.f;
        const bool   hookIn   = (-arriving.x * endDir.x - arriving.y * endDir.y) < 0.f;
        if (startDir.x * endDir.x + startDir.y * endDir.y > 0.99f) {
            ++cLinks; // both ports face one way, as into a block of a feedback path: a C by necessity
        } else if (hookOut || hookIn) {
            ++hooks;
            std::println("  hook ({}): {} start dir ({:.2f},{:.2f}) end dir ({:.2f},{:.2f})", hookOut ? "out" : "in", line.label, startDir.x, startDir.y, endDir.x, endDir.y);
        }
        const int     fromColumn = static_cast<int>(std::lround(rects[source].Min.x / 8.f));
        const int     toColumn   = static_cast<int>(std::lround(rects[target].Min.x / 8.f));
        std::set<int> columns;
        for (std::size_t n = 0UZ; n < rects.size(); ++n) {
            if (root(n) == root(source)) {
                columns.insert(static_cast<int>(std::lround(rects[n].Min.x / 8.f)));
            }
        }
        const auto between = std::ranges::count_if(columns, [&](int c) { return c > fromColumn && c < toColumn; });
        if (between > 0) {
            ++skipping;
            std::println("  long: {} skips {} column(s)", line.label, between);
        }
        links.push_back(std::move(line));
    }
    std::size_t crossings = 0UZ;
    for (std::size_t i = 0UZ; i < links.size(); ++i) {
        for (std::size_t j = i + 1UZ; j < links.size(); ++j) {
            const auto& a = links[i];
            const auto& b = links[j];
            if (a.source == b.source || a.target == b.target || a.source == b.target || a.target == b.source) {
                continue;
            }
            bool crossed = false;
            for (std::size_t p = 1UZ; p < a.points.size() && !crossed; ++p) {
                for (std::size_t q = 1UZ; q < b.points.size() && !crossed; ++q) {
                    crossed = segmentsCross(a.points[p - 1UZ], a.points[p], b.points[q - 1UZ], b.points[q]);
                }
            }
            crossings += crossed ? 1UZ : 0UZ;
        }
    }
    std::size_t unhopped = 0UZ, sharedRuns = 0UZ;
    for (std::size_t i = 0UZ; i < runs.size(); ++i) {
        for (std::size_t j = i + 1UZ; j < runs.size(); ++j) {
            const Run& a = runs[i];
            const Run& b = runs[j];
            if (a.edge->edgeSourcePort == b.edge->edgeSourcePort || std::ranges::contains(editor.linksHit(*a.edge), b.edge)) { // a merged bus runs as one
                continue;
            }
            if ((isHorizontal(a) && isVertical(b) && crossesUnhopped(a, b)) || (isVertical(a) && isHorizontal(b) && crossesUnhopped(b, a))) {
                ++unhopped;
                std::println("  unhopped crossing at ({:.1f},{:.1f}): {} / {}", isVertical(a) ? a.from.x : b.from.x, isVertical(a) ? b.from.y : a.from.y, links[a.link].label, links[b.link].label);
            } else if (sharesRun(a, b)) {
                ++sharedRuns;
                std::println("  shared run ({:.0f},{:.0f})-({:.0f},{:.0f}): {} / {}", a.from.x, a.from.y, a.to.x, a.to.y, links[a.link].label, links[b.link].label);
            }
        }
    }
    ImRect bounds = rects.empty() ? ImRect{} : rects.front();
    for (const ImRect& rect : rects) {
        bounds.Add(rect);
    }
    std::println("METRICS {:28s} nodes {:3d} links {:3d} overlaps {:2d} through-nodes {:2d} crossings {:3d} hooks {:2d} c-links {:2d} long {:2d} unhopped {:2d} shared-runs {:2d} bbox {:.0f}x{:.0f} (aspect {:.2f})", layoutCase.name, rects.size(), links.size(), overlaps, throughNodes, crossings, hooks, cLinks, skipping, unhopped, sharedRuns, bounds.GetWidth(), bounds.GetHeight(), bounds.GetWidth() / std::max(1.f, bounds.GetHeight()));
    return {.overlaps = overlaps, .throughNodes = throughNodes, .crossings = crossings, .hooks = hooks, .cLinks = cLinks, .unhopped = unhopped, .sharedRuns = sharedRuns};
}

} // namespace

struct TestApp : FlowgraphTestApp {
    using FlowgraphTestApp::FlowgraphTestApp;

    void registerTests() override {
        for (const LayoutCase& layoutCase : kLayoutCases) {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "layout", layoutCase.name.data());
            t->UserData  = const_cast<LayoutCase*>(&layoutCase);
            t->GuiFunc   = [](ImGuiTestContext*) {
                imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
                ImGui::SetWindowPos({0, 0});
                ImGui::SetWindowSize(ImGui::GetIO().DisplaySize);
                if (gState->dashboard) {
                    gState->flowgraphPage.draw();
                    gState->dashboard->session.receiveMessages();
                }
            };
            t->TestFunc = [](ImGuiTestContext* ctx) {
                const LayoutCase&   tested  = *static_cast<const LayoutCase*>(ctx->Test->UserData);
                const LayoutMetrics metrics = measure(ctx, tested);
                expect(eq(metrics.overlaps, 0UZ)) << tested.name << ": blocks overlap";
                if (tested.stress) {
                    gState->stopScheduler();
                    return;
                }
                expect(eq(metrics.throughNodes, 0UZ)) << tested.name << ": a connection passes under a block";
                expect(eq(metrics.hooks, 0UZ)) << tested.name << ": a connection leaves or enters against its port";
                expect(le(metrics.crossings, tested.maxCrossings)) << tested.name << ": more crossings than before";
                expect(eq(metrics.cLinks, tested.cLinks)) << tested.name << ": connections into a feedback path";
                expect(eq(metrics.unhopped, 0UZ)) << tested.name << ": angled connections of different outputs cross without a hop";
                expect(eq(metrics.sharedRuns, 0UZ)) << tested.name << ": angled connections of different outputs share a run";
                {
                    auto&             linkStyle    = LookAndFeel::mutableInstance().flowgraph.linkStyle;
                    gr::on_scope_exit restoreStyle = [&linkStyle, previous = std::exchange(linkStyle, LinkStyle::Angled)] { linkStyle = previous; };
                    const auto        all          = measureDrawn(ctx, tested);
                    expect(eq(all.unhopped, 0UZ)) << tested.name << ": all angled, connections of different outputs cross without a hop";
                    expect(eq(all.sharedRuns, 0UZ)) << tested.name << ": all angled, connections of different outputs share a run";
                }
                if (!tested.mirrored.empty()) {
                    using enum flowgraph_layout::Orientation;
                    auto& editor          = gState->flowgraphPage.currentEditor();
                    editor._ownsLayout    = false; // as after a hand move: edits no longer lay the graph out
                    const auto oriented   = editor._orientedBlocks;
                    const auto namesDrawn = [&oriented](auto keep) { return gState->blocks() | std::views::filter([&](const auto& block) { return oriented.contains(block->blockUniqueName) && keep(oriented.at(block->blockUniqueName)); }) | std::views::transform([](const auto& block) { return block->blockName; }) | std::ranges::to<std::unordered_set>(); };
                    const auto mirrored   = tested.mirrored | std::views::transform([](std::string_view name) { return std::string(name); }) | std::ranges::to<std::unordered_set>();
                    expect(namesDrawn([](auto orientation) { return orientation == rightToLeft; }) == mirrored) << tested.name << ": the blocks of the feedback paths are drawn right to left";
                    expect(eq(namesDrawn([](auto orientation) { return orientation != rightToLeft; }).size(), tested.upright)) << tested.name << ": the delays of a filter ladder are drawn top to bottom, its adders sum upwards";
                    editor._orientedBlocks.clear();
                    editor._orientationStructure = 0UZ; // as after an edit of a graph laid out by hand
                    ctx->Yield(3);
                    expect(editor._orientedBlocks == oriented) << tested.name << ": a graph laid out by hand keeps its feedback paths drawn right to left";
                    const LayoutMetrics afterHandMove = measureDrawn(ctx, tested);
                    expect(eq(afterHandMove.hooks, 0UZ)) << tested.name << ": after a hand move, a connection leaves or enters against its port";
                    expect(eq(afterHandMove.cLinks, tested.cLinks)) << tested.name << ": after a hand move, connections into a feedback path";
                }
                gState->stopScheduler();
            };
        }
    }
};

int main(int argc, char* argv[]) {
    auto options                = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix    = "metrics";
    gr::BlockRegistry& registry = gr::globalBlockRegistry();
    registerAppBlocks(registry);
    TestApp app(options);
    return runTestsWithFlowgraphTestState(app);
}
