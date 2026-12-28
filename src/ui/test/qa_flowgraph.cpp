#include "App.hpp"
#include "FlowgraphPage.hpp"
#include "FlowgraphTestApp.hpp"
#include "ImGuiTestApp.hpp"
#include "PropertyLimitsTarget.hpp"
#include "TestDashboardRunner.hpp"
#include "UiControlCompatibilityTarget.hpp"
#include "charts/SinkRegistry.hpp"
#include "common/TouchHandler.hpp"

#include <ToolbarView.hpp>
#include <common/ImguiNodeEditorWrap.hpp>
#include <common/LookAndFeel.hpp>
#include <components/SheetPopup.hpp>
#include <components/ThemeLayout.hpp>
#include <layout/SvgLayout.hpp>

#include <imgui_node_editor_internal.h>

#include <boost/ut.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <gnuradio-4.0/Graph_yaml_importer.hpp>
#include <gnuradio-4.0/Profiler.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <map>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>

#include <gnuradio-4.0/device/DeviceContext.hpp>
#include <gnuradio-4.0/testing/NullSources.hpp>

#include <Dashboard.hpp>
#include <DashboardPage.hpp>

#include "blocks/ImControlChoice.hpp"
#include "blocks/ImControlNumber.hpp"
#include "blocks/ImControlText.hpp"
#include "blocks/ImControlToggle.hpp"
#include "blocks/ImControlTrigger.hpp"
#include "blocks/ImPlotSink.hpp"
#include "blocks/ImPropertyReadout.hpp"
#include "common/ProcessorGlyphs.hpp"
#include "components/DataTypeStyle.hpp"

#include <cmrc/cmrc.hpp>

#include <memory.h>

using namespace gr::od;

CMRC_DECLARE(ui_test_assets);

using namespace boost;
using namespace boost::ut;

constexpr const char* kSimpleGraph = "connections: []\n"
                                     "blocks:\n"
                                     "  - parameters:\n"
                                     "      name: \"connectSignalGenerator\"\n"
                                     "    id: \"gr::basic::SignalGenerator<float32>\"\n"
                                     "  - parameters:\n"
                                     "      name: \"connectDataSink\"\n"
                                     "    id: \"gr::basic::DataSink<float32>\"";

namespace gr::od::test {
struct TwoOutputLists : gr::Block<TwoOutputLists> {
    using Description = gr::Doc<"two lists of outputs of one value type, their names unlike">;

    gr::PortIn<float>               in;
    std::vector<gr::PortOut<float>> p = std::vector<gr::PortOut<float>>(3UZ);
    std::vector<gr::PortOut<float>> q = std::vector<gr::PortOut<float>>(1UZ);

    GR_MAKE_REFLECTABLE(TwoOutputLists, in, p, q);

    template<gr::OutputSpanLike TOutSpan>
    [[nodiscard]] gr::work::Status processBulk(gr::InputSpanLike auto& input, const std::span<TOutSpan>& pOutputs, const std::span<TOutSpan>& qOutputs) {
        for (const std::span<TOutSpan>& outputs : {pOutputs, qOutputs}) {
            for (TOutSpan& output : outputs) {
                std::ranges::copy(input, output.begin());
            }
        }
        return gr::work::Status::OK;
    }
};
} // namespace gr::od::test

using namespace test;

constexpr std::string_view kTwoChainsGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: first } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: other } }
  - { id: "gr::basic::DataSink<float32>", parameters: { name: after } }
connections:
  - [source, 0, first, 0]
  - [source, 0, other, 0]
  - [first, 0, after, 0]
dashboard: { sources: [], plots: [] }
)";

constexpr std::string_view kPlacedTwoChainsGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, ui_constraints: { x: !!float32 0, y: !!float32 0 } } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: first, ui_constraints: { x: !!float32 300, y: !!float32 0 } } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: other, ui_constraints: { x: !!float32 300, y: !!float32 120 } } }
  - { id: "gr::basic::DataSink<float32>", parameters: { name: after, ui_constraints: { x: !!float32 500, y: !!float32 0 } } }
connections:
  - [source, 0, first, 0]
  - [source, 0, other, 0]
  - [first, 0, after, 0]
dashboard: { sources: [], plots: [] }
)";

constexpr std::string_view kLinkAidsGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, ui_constraints: { x: !!float32 0, y: !!float32 0 } } }
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: spare, ui_constraints: { x: !!float32 0, y: !!float32 240 } } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: first, ui_constraints: { x: !!float32 300, y: !!float32 0 } } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: other, ui_constraints: { x: !!float32 300, y: !!float32 120 } } }
  - { id: "gr::basic::DataSink<float32>", parameters: { name: after, ui_constraints: { x: !!float32 600, y: !!float32 0 } } }
  - { id: "gr::basic::DataSink<float64>", parameters: { name: wide, ui_constraints: { x: !!float32 600, y: !!float32 240 } } }
  - { id: "gr::basic::DataSink<float32>", parameters: { name: spareSink, ui_constraints: { x: !!float32 300, y: !!float32 300 } } }
  - { id: "gr::basic::DataSink<float32>", parameters: { name: otherSink, ui_constraints: { x: !!float32 600, y: !!float32 120 } } }
connections:
  - [source, 0, first, 0]
  - [source, 0, other, 0]
  - [first, 0, after, 0]
  - [spare, 0, spareSink, 0]
  - [other, 0, otherSink, 0]
dashboard: { sources: [], plots: [] }
)";

constexpr std::string_view kAidsGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, ui_constraints: { x: !!float32 0, y: !!float32 0 } } }
  - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: scale, value: !!float32 0.5, ui_constraints: { x: !!float32 320, y: !!float32 0 } } }
  - { id: "gr::testing::AtomicCountingSink<float32>", parameters: { name: after, ui_constraints: { x: !!float32 640, y: !!float32 0 } } }
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source2, ui_constraints: { x: !!float32 0, y: !!float32 300 } } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: spare, ui_constraints: { x: !!float32 320, y: !!float32 300 } } }
  - { id: "gr::testing::AtomicCountingSink<float32>", parameters: { name: tally, ui_constraints: { x: !!float32 640, y: !!float32 300 } } }
connections:
  - [source, 0, scale, 0]
  - [scale, 0, after, 0]
dashboard: { sources: [], plots: [] }
)";

constexpr std::string_view kLoopRegionGraph = R"(blocks:
  - id: "gr::basic::SignalGenerator<float32>"
    parameters:
      name: "source"
  - id: "SUBGRAPH"
    parameters:
      name: "region"
      compute_domain: "host"
    scheduler:
      id: "gr::DeviceGroup"
    graph:
      blocks:
        - id: "gr::basic::Loop<float32>"
          parameters:
            name: "loop"
            max_iterations: !!uint32 3
        - id: "gr::testing::Copy<float32>"
          parameters:
            name: "body"
      connections:
        - [loop, out, body, in]
        - [body, out, loop, next]
      exported_ports:
        - [loop, INPUT, in, in]
        - [loop, OUTPUT, result, result]
  - id: "gr::testing::Copy<float32>"
    parameters:
      name: "after"
connections:
  - [source, out, region, in]
  - [region, result, after, in]
)";

constexpr std::string_view kTwoFoldedRegionsGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, ui_constraints: { x: !!float32 0, y: !!float32 0 } } }
  - id: SUBGRAPH
    parameters: { name: one, compute_domain: host, ui_constraints: { x: !!float32 250, y: !!float32 0, folded: true } }
    scheduler: { id: gr::DeviceGroup }
    graph:
      blocks:
        - { id: "gr::basic::Loop<float32>", parameters: { name: oneLoop, max_iterations: !!uint32 2 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: oneBody } }
      connections:
        - [oneLoop, out, oneBody, in]
        - [oneBody, out, oneLoop, next]
      exported_ports:
        - [oneLoop, INPUT, in, in]
        - [oneLoop, OUTPUT, result, result]
  - id: SUBGRAPH
    parameters: { name: two, compute_domain: host, ui_constraints: { x: !!float32 500, y: !!float32 0, folded: true } }
    scheduler: { id: gr::DeviceGroup }
    graph:
      blocks:
        - { id: "gr::basic::Loop<float32>", parameters: { name: twoLoop, max_iterations: !!uint32 2 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: twoBody } }
      connections:
        - [twoLoop, out, twoBody, in]
        - [twoBody, out, twoLoop, next]
      exported_ports:
        - [twoLoop, INPUT, in, in]
        - [twoLoop, OUTPUT, result, result]
  - { id: "gr::testing::Copy<float32>", parameters: { name: after, ui_constraints: { x: !!float32 750, y: !!float32 0 } } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: below, ui_constraints: { x: !!float32 300, y: !!float32 120 } } }
connections:
  - [source, out, one, in]
  - [one, result, two, in]
  - [two, result, after, in]
dashboard: { sources: [], plots: [] }
)";

constexpr std::string_view kGroupsInGroupGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, sample_rate: 1000, ui_constraints: { x: !!float32 0, y: !!float32 0 } } }
  - id: SUBGRAPH
    parameters: { name: one, ui_constraints: { x: !!float32 250, y: !!float32 0 } }
    graph:
      blocks:
        - { id: "gr::testing::Copy<float32>", parameters: { name: first, ui_constraints: { x: !!float32 0, y: !!float32 0 } } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: second, ui_constraints: { x: !!float32 10, y: !!float32 10 } } }
      connections:
        - [first, out, second, in]
      exported_ports:
        - [first, INPUT, in, in]
        - [second, OUTPUT, out, out]
  - id: SUBGRAPH
    parameters: { name: two, ui_constraints: { x: !!float32 500, y: !!float32 0 } }
    graph:
      blocks:
        - { id: "gr::testing::Copy<float32>", parameters: { name: beside } }
        - id: SUBGRAPH
          parameters: { name: region, compute_domain: host }
          scheduler: { id: gr::DeviceGroup }
          graph:
            blocks:
              - { id: "gr::basic::Loop<float32>", parameters: { name: loop, max_iterations: !!uint32 2 } }
              - { id: "gr::testing::Copy<float32>", parameters: { name: body } }
            connections:
              - [loop, out, body, in]
              - [body, out, loop, next]
            exported_ports:
              - [loop, INPUT, in, in]
              - [loop, OUTPUT, result, result]
      connections:
        - [beside, out, region, in]
      exported_ports:
        - [beside, INPUT, in, in]
        - [region, OUTPUT, result, out]
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: after, ui_constraints: { x: !!float32 750, y: !!float32 0 } } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: below, ui_constraints: { x: !!float32 300, y: !!float32 120 } } }
connections:
  - [source, out, one, in]
  - [one, out, two, in]
  - [two, out, after, in]
dashboard: { sources: [], plots: [] }
)";

constexpr std::string_view kBusGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, sample_rate: 1000, ui_constraints: { x: !!float32 0, y: !!float32 0 } } }
  - { id: "gr::basic::Selector<float32>", parameters: { name: split, inputs: 1, outputs: 3, map_in: !!uint32 [0, 0, 0], map_out: !!uint32 [0, 1, 2], ui_constraints: { x: !!float32 300, y: !!float32 0 } } }
  - { id: "gr::basic::Selector<float32>", parameters: { name: join, inputs: 3, outputs: 1, map_in: !!uint32 [0], map_out: !!uint32 [0], ui_constraints: { x: !!float32 500, y: !!float32 0 } } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: after, ui_constraints: { x: !!float32 700, y: !!float32 40 } } }
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: fan, sample_rate: 1000, ui_constraints: { x: !!float32 0, y: !!float32 350 } } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: fanA, ui_constraints: { x: !!float32 400, y: !!float32 330 } } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: fanB, ui_constraints: { x: !!float32 400, y: !!float32 410 } } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: fanC, ui_constraints: { x: !!float32 400, y: !!float32 490 } } }
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: spreadSource, sample_rate: 1000, ui_constraints: { x: !!float32 0, y: !!float32 700 } } }
  - { id: "gr::basic::Selector<float32>", parameters: { name: spread, inputs: 1, outputs: 3, map_in: !!uint32 [0, 0, 0], map_out: !!uint32 [0, 1, 2], ui_constraints: { x: !!float32 300, y: !!float32 700 } } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: farA, ui_constraints: { x: !!float32 1200, y: !!float32 640 } } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: farB, ui_constraints: { x: !!float32 1200, y: !!float32 720 } } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: farC, ui_constraints: { x: !!float32 1200, y: !!float32 800 } } }
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: mixSource, sample_rate: 1000, ui_constraints: { x: !!float32 0, y: !!float32 1050 } } }
  - { id: "gr::basic::Selector<float32>", parameters: { name: mix, inputs: 1, outputs: 4, map_in: !!uint32 [0, 0, 0, 0], map_out: !!uint32 [0, 1, 2, 3], ui_constraints: { x: !!float32 300, y: !!float32 1050 } } }
  - { id: "gr::basic::Selector<float32>", parameters: { name: join2, inputs: 3, outputs: 1, map_in: !!uint32 [0], map_out: !!uint32 [0], ui_constraints: { x: !!float32 560, y: !!float32 1080 } } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: after2, ui_constraints: { x: !!float32 760, y: !!float32 1100 } } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: lone, ui_constraints: { x: !!float32 560, y: !!float32 940 } } }
connections:
  - [source, 0, split, [1, 0]]
  - [split, [1, 0], join, [1, 0]]
  - [split, [1, 1], join, [1, 1]]
  - [split, [1, 2], join, [1, 2]]
  - [join, [1, 0], after, 0]
  - [fan, 0, fanA, 0]
  - [fan, 0, fanB, 0]
  - [fan, 0, fanC, 0]
  - [spreadSource, 0, spread, [1, 0]]
  - [spread, [1, 0], farA, 0]
  - [spread, [1, 1], farB, 0]
  - [spread, [1, 2], farC, 0]
  - [mixSource, 0, mix, [1, 0]]
  - [mix, [1, 0], lone, 0]
  - [mix, [1, 1], join2, [1, 0]]
  - [mix, [1, 2], join2, [1, 1]]
  - [mix, [1, 3], join2, [1, 2]]
  - [join2, [1, 0], after2, 0]
dashboard: { sources: [], plots: [] }
)";

constexpr std::string_view kUnlikeOutputsGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, sample_rate: 1000, ui_constraints: { x: !!float32 0, y: !!float32 0 } } }
  - id: SUBGRAPH
    parameters: { name: giver, ui_constraints: { x: !!float32 300, y: !!float32 0 } }
    graph:
      blocks:
        - { id: "gr::testing::Copy<float32>", parameters: { name: hub } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: low } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: middle } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: high } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: level } }
        - { id: "gr::blocks::type::converter::Convert<float32, uint32>", parameters: { name: counts } }
      connections:
        - [hub, out, low, in]
        - [hub, out, middle, in]
        - [hub, out, high, in]
        - [hub, out, level, in]
        - [hub, out, counts, in]
      exported_ports:
        - [hub, INPUT, in, in]
        - [low, OUTPUT, out, bandLow]
        - [middle, OUTPUT, out, bandMiddle]
        - [high, OUTPUT, out, bandHigh]
        - [level, OUTPUT, out, level]
        - [counts, OUTPUT, out, bandCounts]
  - id: SUBGRAPH
    parameters: { name: taker, ui_constraints: { x: !!float32 700, y: !!float32 0 } }
    graph:
      blocks:
        - { id: "gr::testing::NullSink<float32>", parameters: { name: a } }
        - { id: "gr::testing::NullSink<float32>", parameters: { name: b } }
        - { id: "gr::testing::NullSink<float32>", parameters: { name: c } }
        - { id: "gr::testing::NullSink<float32>", parameters: { name: d } }
        - { id: "gr::testing::NullSink<uint32>", parameters: { name: e } }
      exported_ports:
        - [a, INPUT, in, a]
        - [b, INPUT, in, b]
        - [c, INPUT, in, c]
        - [d, INPUT, in, d]
        - [e, INPUT, in, e]
  - { id: "opendigitizer::test::TwoOutputLists", parameters: { name: meter, ui_constraints: { x: !!float32 300, y: !!float32 500 } } }
  - { id: "gr::basic::Selector<float32>", parameters: { name: join, inputs: 4, outputs: 1, map_in: !!uint32 [0], map_out: !!uint32 [0], ui_constraints: { x: !!float32 700, y: !!float32 500 } } }
  - { id: "gr::testing::NullSink<float32>", parameters: { name: after, ui_constraints: { x: !!float32 1000, y: !!float32 500 } } }
connections:
  - [source, out, giver, in]
  - [source, out, meter, in]
  - [meter, "p#0", join, "inputs#0"]
  - [meter, "p#1", join, "inputs#1"]
  - [meter, "p#2", join, "inputs#2"]
  - [meter, "q#0", join, "inputs#3"]
  - [join, "outputs#0", after, in]
  - [giver, bandLow, taker, a]
  - [giver, bandMiddle, taker, b]
  - [giver, bandHigh, taker, c]
  - [giver, level, taker, d]
  - [giver, bandCounts, taker, e]
dashboard: { sources: [], plots: [] }
)";

constexpr std::string_view kGroupToPeekGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, sample_rate: 1000 } }
  - id: SUBGRAPH
    parameters: { name: filters }
    graph:
      blocks:
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: gain, value: 2 } }
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: trim, value: 1 } }
      connections:
        - [gain, out, trim, in]
      exported_ports:
        - [gain, INPUT, in, in]
        - [trim, OUTPUT, out, out]
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: after } }
connections:
  - [source, out, filters, in]
  - [filters, out, after, in]
dashboard: { sources: [], plots: [] }
)";

constexpr std::string_view kGroupsToOpenGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, sample_rate: 1000 } }
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: spare, sample_rate: 1000 } }
  - id: SUBGRAPH
    parameters: { name: filters }
    graph:
      blocks:
        - { id: "gr::testing::Copy<float32>", parameters: { name: gain } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: trim } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: aside } }
      connections:
        - [gain, out, trim, in]
      exported_ports:
        - [gain, INPUT, in, in]
        - [trim, OUTPUT, out, out]
  - id: SUBGRAPH
    scheduler: { id: "gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>" }
    parameters: { name: apart }
    graph:
      blocks:
        - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: inner, sample_rate: 1000 } }
        - { id: "gr::basic::DataSink<float32>", parameters: { name: innerSink } }
      connections:
        - [inner, out, innerSink, in]
  - id: SUBGRAPH
    scheduler: { id: "gr::DeviceGroup" }
    parameters: { name: region, compute_domain: host }
    graph:
      blocks:
        - { id: "gr::basic::Loop<float32>", parameters: { name: loop } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: body } }
      connections:
        - [loop, out, body, in]
        - [body, out, loop, next]
      exported_ports:
        - [loop, INPUT, in, in]
        - [loop, OUTPUT, result, result]
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: after } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: afterRegion } }
  - { id: "DigitizerUi::ImControlNumber", parameters: { name: control } }
connections:
  - [source, out, filters, in]
  - [filters, out, after, in]
  - [source, out, region, in]
  - [region, result, afterRegion, in]
dashboard: { sources: [], plots: [] }
)";

constexpr std::string_view kEditableRegionsGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, sample_rate: 1e5 } }
  - id: SUBGRAPH
    parameters: { name: region, compute_domain: host }
    scheduler: { id: gr::DeviceGroup }
    graph:
      blocks:
        - { id: "gr::basic::Loop<float32>", parameters: { name: loop, max_iterations: !!uint32 2 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: a } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: b } }
      connections:
        - [loop, out, a, in]
        - [a, out, b, in]
        - [b, out, loop, next]
      exported_ports:
        - [loop, INPUT, in, in]
        - [loop, OUTPUT, result, result]
  - id: SUBGRAPH
    parameters: { name: choose, compute_domain: host }
    scheduler: { id: gr::DeviceGroup }
    graph:
      blocks:
        - { id: "gr::basic::Case<float32>", parameters: { name: case, out: !!uint32 2 } }
        - { id: "gr::basic::SignalGenerator<uint32>", parameters: { name: selector, signal_type: Const, amplitude: 0, sample_rate: 1e9 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: x0 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: x1 } }
      connections:
        - [selector, out, case, select]
        - [case, "out#0", x0, in]
        - [x0, out, case, "next#0"]
        - [case, "out#1", x1, in]
        - [x1, out, case, "next#1"]
      exported_ports:
        - [case, INPUT, in, in]
        - [case, OUTPUT, result, result]
  - { id: "gr::testing::Copy<float32>", parameters: { name: spare } }
  - { id: "gr::basic::DataSink<float32>", parameters: { name: after } }
connections:
  - [source, out, region, in]
  - [region, result, choose, in]
  - [choose, result, after, in]
  - [source, out, spare, in]
dashboard: { sources: [], plots: [] }
)";

constexpr std::string_view kStackedCaseGraph = R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, sample_rate: 1000 } }
  - id: SUBGRAPH
    parameters: { name: choose, compute_domain: host }
    scheduler: { id: gr::DeviceGroup }
    graph:
      blocks:
        - { id: "gr::basic::Case<float32>", parameters: { name: case, out: !!uint32 6 } }
        - { id: "gr::basic::SignalGenerator<uint32>", parameters: { name: selector, signal_type: Const, amplitude: 0, sample_rate: 1e9 } }
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: g0, value: 2 } }
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: g1, value: 2 } }
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: g2, value: 3 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: c3 } }
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: g4, value: 2 } }
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: g5, value: 2 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: h0 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: h1 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: h2 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: h4 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: h5 } }
      connections:
        - [selector, out, case, select]
        - [case, "out#0", g0, in]
        - [g0, out, h0, in]
        - [h0, out, case, "next#0"]
        - [case, "out#1", g1, in]
        - [g1, out, h1, in]
        - [h1, out, case, "next#1"]
        - [case, "out#2", g2, in]
        - [g2, out, h2, in]
        - [h2, out, case, "next#2"]
        - [case, "out#3", c3, in]
        - [c3, out, case, "next#3"]
        - [case, "out#4", g4, in]
        - [g4, out, h4, in]
        - [h4, out, case, "next#4"]
        - [case, "out#5", g5, in]
        - [g5, out, h5, in]
        - [h5, out, case, "next#5"]
      exported_ports:
        - [case, INPUT, in, in]
        - [case, OUTPUT, result, result]
  - { id: "gr::basic::DataSink<float32>", parameters: { name: after } }
connections:
  - [source, out, choose, in]
  - [choose, result, after, in]
dashboard: { sources: [], plots: [] }
)";

constexpr ImVec2 kUiControlWindowSize{1024.f, 800.f};
ImVec2           gUiControlWindowSize = kUiControlWindowSize;

struct TestApp : public FlowgraphTestApp { // NOSONAR (more methods than authorized)
    using FlowgraphTestApp::FlowgraphTestApp;

    static constexpr std::array  kEditingButtons{"Add block...", "Add sub graph...", "Add remote signal...", "Rearrange blocks"};
    static constexpr const char* kLocalTabRef = "//Fit Window/Local";

    [[nodiscard]] static ImGuiTestRef toolbarButton(const char* name) {
        ImGuiWindow* overlay = ImGui::FindWindowByName("Button Overlay");
        return overlay == nullptr ? ImGuiTestRef{} : ImGuiTestRef{overlay->GetID(std::format("###{}", name).c_str())};
    }

    static constexpr auto fitGuiFunc = [](ImGuiTestContext*) {
        imw::Window window("Fit Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
        ImGui::SetWindowPos({0, 0});
        ImGui::SetWindowSize(ImVec2(640, 420));
        if (gState->dashboard) {
            gState->flowgraphPage.draw();
            gState->dashboard->session.receiveMessages();
        }
    };

    static constexpr auto phoneGuiFunc = [](ImGuiTestContext*) {
        imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
        ImGui::SetWindowPos({0, 0});
        ImGui::SetWindowSize(ImVec2(412, 915));
        if (gState->dashboard) {
            gState->flowgraphPage.draw();
            gState->dashboard->session.receiveMessages();
        }
    };

    static void showWholeGraph(ImGuiTestContext* ctx, FlowgraphEditor& editor) {
        ctx->Yield(2); // ax::NodeEditor pin positions are not resolved until the frame after the first draw
        waitForSettledView(ctx, editor);
        editor.makeCurrent();
        ctx->Yield();
        ax::NodeEditor::NavigateToContent(0.0f);
        ctx->Yield();
    }

    static ImVec2 pinCentreOnScreen(FlowgraphEditor& editor, const UiGraphPort* port) {
        editor.makeCurrent();
        const auto* pin = imw::node_editor::toEditorContextInternal(editor._editorPtr)->FindPin(ax::NodeEditor::PinId(port));
        expect(pin != nullptr) << fatal;
        return ax::NodeEditor::CanvasToScreen(pin->m_Bounds.GetCenter());
    }

    static void dragPinToPos(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphPort* fromPort, ImVec2 to) {
        ctx->MouseTeleportToPos(pinCentreOnScreen(editor, fromPort));
        ctx->Yield();
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->Yield();
        ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
        ctx->Yield();
        ctx->MouseMoveToPos(to);
        ctx->Yield();
        ctx->MouseUp(ImGuiMouseButton_Left);
    }

    [[nodiscard]] static bool peekReceivesEverySignal(const FlowgraphEditor& editor, std::size_t nSignals) { // each signal in a plot of its own, whose hidden sink has samples
        const auto& peeks = editor.graphPreviews->peeks;
        if (peeks.size() != nSignals || !std::ranges::all_of(peeks, [](const auto& peek) { return peek.has_value(); })) {
            return false;
        }
        const auto previewBlocks = gatherAllGraphPreviewBlocks(gState->dashboard->session.graphModel);
        return std::ranges::all_of(peeks, [&previewBlocks](const auto& peek) {
            const auto sinks = findGraphPreviewBlocks(previewBlocks, peek->id, GraphPreviewBlockRole::Sink);
            return sinks.size() == 1UZ && std::ranges::all_of(sinks, [](const UiGraphBlock* sink) {
                const auto signal = charts::SinkRegistry::instance().findSink([sink](const SignalSink& registered) { return registered.uniqueName() == sink->blockUniqueName; });
                return signal != nullptr && signal->totalSampleCount() > 0UZ;
            });
        });
    }

    static void dragPinToPin(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphPort* fromPort, const UiGraphPort* toPort) {
        showWholeGraph(ctx, editor);
        dragPinToPos(ctx, editor, fromPort, pinCentreOnScreen(editor, toPort));
    }

    [[nodiscard]] static bool edgeExistsIn(const UiGraphBlock& graph, std::string_view sourceBlockName, std::string_view destinationPortName) {
        return std::ranges::any_of(graph.childEdges, [&](const UiGraphEdge& edge) {
            return edge.edgeSourcePort && edge.edgeSourcePort->ownerBlock && edge.edgeSourcePort->ownerBlock->blockName == sourceBlockName && //
                   edge.edgeDestinationPort && edge.edgeDestinationPort->portName == destinationPortName;
        });
    }

    [[nodiscard]] static UiGraphPort* findFirstPortOfBlock(UiGraphBlock& graph, std::string_view blockName, gr::PortDirection direction) {
        for (auto& block : graph.childBlocks) {
            if (block->blockName != blockName) {
                continue;
            }
            auto& ports = direction == gr::PortDirection::INPUT ? block->_inputPorts : block->_outputPorts;
            return ports.empty() ? nullptr : std::addressof(ports.front());
        }
        return nullptr;
    }

    // do Yield(2) before calling this if the node was just created
    static ImVec2 nodeCentreOnScreen(FlowgraphEditor& editor, const UiGraphBlock* block) {
        const ImRect node = editor.nodeRectInCanvas(*block);
        expect(node.Min.x < FLT_MAX && node.Min.y < FLT_MAX) << fatal << "the node editor does not know about this block yet";
        expect(node.GetWidth() > 0.f && node.GetHeight() > 0.f) << fatal << "the node has not been laid out yet, probably do Yield(2) in the test";
        return ax::NodeEditor::CanvasToScreen(node.GetCenter());
    }

    static void expectNoOutsideBlockOnFrame(FlowgraphEditor& editor, const UiGraphBlock& root, const UiGraphBlock& region) {
        const ImRect frame = editor.nodeRectInCanvas(region);
        for (const auto& child : root.childBlocks) {
            if (child.get() != &region && child->storedXY) {
                expect(!frame.Overlaps(editor.nodeRectInCanvas(*child))) << std::format("{} lies outside the frame of {}", child->blockName, region.blockName);
            }
        }
    }

    static void clickNode(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* block, ImGuiMouseButton button) {
        ctx->MouseMoveToPos(nodeCentreOnScreen(editor, block));
        ctx->Yield();
        ctx->MouseClick(button);
        ctx->Yield();
    }

    static ImVec2 labelOnScreen(FlowgraphEditor& editor, const UiGraphBlock& block) {
        editor.makeCurrent();
        const float  fontSize = ImGui::GetFontSize();
        const ImVec2 padding{ax::NodeEditor::GetStyle().NodePadding.x, ax::NodeEditor::GetStyle().NodePadding.y};
        const float  glyph = LookAndFeel::instance().flowgraph.glyphSideEms * fontSize;
        return ax::NodeEditor::CanvasToScreen(editor.nodeRectInCanvas(block).Min + padding + ImVec2{glyph + 1.5f * fontSize, 0.5f * glyph});
    }

    static std::ptrdiff_t pixelsOfColour(ImGuiTestContext& ctx, const ImRect& screenRect, const ImVec4& colour) {
        return std::ranges::count_if(captureSettledPixels(ctx, screenRect).rgba, [&colour](unsigned int pixel) {
            const auto [red, green, blue] = CapturedPixels::rgb(pixel);
            return std::abs(static_cast<float>(red) / 255.f - colour.x) < .1f && std::abs(static_cast<float>(green) / 255.f - colour.y) < .1f && std::abs(static_cast<float>(blue) / 255.f - colour.z) < .1f;
        });
    }

    static void waitPastDoubleClickTime(ImGuiTestContext* ctx) {
        const double start = ImGui::GetTime();
        gState->waitUntil(ctx, "a double-click can no longer follow", [start] { return ImGui::GetTime() - start > static_cast<double>(ImGui::GetIO().MouseDoubleClickTime); });
        ctx->Yield(3); // a name field takes keyboard focus the frame after it asks for it
    }

    /// moves the mouse onto the node for real, but selects through the node editor's API: the test engine's mouse actions do not select nodes
    static void selectNode(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* block, bool addToSelection = false) {
        ctx->MouseMoveToPos(nodeCentreOnScreen(editor, block));
        ctx->Yield();
        editor.makeCurrent();
        ax::NodeEditor::SelectNode(ax::NodeEditor::NodeId(block), addToSelection);
        ctx->Yield();
    }

    static void clickInBlockContextMenu(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* block, const char* menuItem) {
        expect(gState->waitUntil(ctx, "the block types are known, so the menu gets no further rows", [] { return !gState->dashboard->session.graphModel.knownBlockTypes.empty(); })) << fatal;
        clickNode(ctx, editor, block, ImGuiMouseButton_Right);
        ctx->Yield();
        const ImGuiID contextMenuId = frontmostPopupId();
        expect(contextMenuId != 0u) << fatal << "right-clicking a block should open its context menu";
        ctx->SetRef(contextMenuId);
        ctx->ItemClick(menuItem);
        ctx->Yield();
        ctx->SetRef("Test Window");
    }

    static void pressOnCanvas(ImGuiTestContext* ctx, FlowgraphEditor& editor, ImGuiKeyChord keys) { // after a reload, the test's canvas takes keys only once clicked
        ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor));
        ctx->MouseClick(ImGuiMouseButton_Left);
        ctx->KeyPress(keys);
    }

    static const UiGraphBlock* blockNamed(std::string_view name) { return gState->dashboard->session.graphModel.recursiveFindBlockByName(std::string(name)).block; } // in the dashboard loaded last

    static bool isLinked(const UiGraphBlock* from, const UiGraphBlock* to) {
        return std::ranges::any_of(from->parentBlock->childEdges, [&](const UiGraphEdge& edge) { return edge.edgeSourcePort->ownerBlock == from && edge.edgeDestinationPort->ownerBlock == to; });
    }

    static std::pair<ImVec2, ImVec2> halfwayAlongLinkInto(FlowgraphEditor& editor, std::string_view sinkName) { // on screen, and the unit direction there
        editor.makeCurrent();
        const auto link = std::ranges::find_if(editor._linkPaths, [sinkName](const auto& entry) { return entry.first->edgeDestinationPort->ownerBlock->blockName == sinkName; });
        expect(link != editor._linkPaths.end() && link->second.size() >= 2UZ) << fatal;
        const auto path = link->second | std::views::transform([](ImVec2 point) { return ax::NodeEditor::CanvasToScreen(point); }) | std::ranges::to<std::vector>();
        const auto runs = std::views::zip(path, path | std::views::drop(1));
        float      left = .5f * std::ranges::fold_left(runs | std::views::transform([](const auto& run) { return ImLength(std::get<1>(run) - std::get<0>(run)); }), 0.f, std::plus{});
        for (const auto& [from, to] : runs) {
            if (const float length = ImLength(to - from); length >= left && length > 0.f) {
                return {from + (to - from) * (left / length), (to - from) / length};
            } else {
                left -= length;
            }
        }
        return {path.front(), ImVec2{1.f, 0.f}};
    }

    static std::string undoLabel() {
        return gState->flowgraphPage.undo.transform([](const FlowgraphUndo& undo) { return undo.label; }).value_or("none");
    }

    static FlowgraphEditor& loadLinkAidsGraph(ImGuiTestContext* ctx) {
        gState->reloadFromYamlString(std::string(kLinkAidsGraph));
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
        gState->flowgraphPage.undo.reset();
        auto& editor = gState->flowgraphPage.currentEditor();
        waitForSettledView(ctx, editor);
        return editor;
    }

    static FlowgraphEditor& applyEditedGraph(ImGuiTestContext* ctx) { // a reload replaces the editor
        expect(gState->waitUntil(ctx, "the edited flow graph is ready", [] { return gState->graphToApply.has_value(); })) << fatal;
        gState->reloadFromYamlString(*std::exchange(gState->graphToApply, std::nullopt));
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the edited graph has blocks", [] { return gState->hasBlocks(); });
        gState->waitUntil(ctx, "the block types are known, so the block search finds some", [] { return !gState->dashboard->session.graphModel.knownBlockTypes.empty(); });
        FlowgraphEditor& editor = gState->flowgraphPage.currentEditor();
        waitForSettledView(ctx, editor);
        editor.makeCurrent();
        ax::NodeEditor::NavigateToContent(0.0f);
        ctx->Yield(2);
        waitForSettledView(ctx, editor);
        return editor;
    }

    static void clickInOpenRegionMenu(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock& region, const char* menuItem) {
        const ImRect frame       = editor.nodeRectInCanvas(region);
        const ImVec4 nodePadding = ax::NodeEditor::GetStyle().NodePadding;
        ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(ImVec2{frame.GetCenter().x, frame.Min.y + nodePadding.y + 6.f})); // the frame's title row
        ctx->Yield();
        ctx->MouseClick(ImGuiMouseButton_Right);
        expect(gState->waitUntil(ctx, "the open region's menu is open", [] { return frontmostPopupId() != 0; })) << fatal;
        ctx->SetRef(frontmostPopupId());
        ctx->ItemClick(menuItem);
        ctx->SetRef("//Fit Window");
    }

    static FlowgraphEditor& loadTwoFoldedRegions(ImGuiTestContext* ctx) {
        gState->reloadFromYamlString(std::string(kTwoFoldedRegionsGraph));
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the regions know their heads", [] { return blockNamed("oneLoop") != nullptr && blockNamed("twoLoop") != nullptr && blockNamed("after") != nullptr; });
        auto& editor = gState->flowgraphPage.currentEditor();
        waitForSettledView(ctx, editor);
        return editor;
    }

    static FlowgraphEditor& loadGroupsInGroup(ImGuiTestContext* ctx) {
        gState->reloadFromYamlString(std::string(kGroupsInGroupGraph));
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the groups know their blocks", [] { return blockNamed("second") != nullptr && blockNamed("body") != nullptr && blockNamed("after") != nullptr; });
        auto& editor = gState->flowgraphPage.currentEditor();
        waitForSettledView(ctx, editor);
        return editor;
    }

    static void openOrFold(ImGuiTestContext* ctx, FlowgraphEditor& editor, std::string_view group) {
        const auto isFolded = [group] { return gr::getProperty<bool>(blockNamed(group)->blockSettings, "ui_constraints", "folded").value_or(regionHead(*blockNamed(group)) == nullptr); };
        const bool opens    = isFolded();
        showWholeGraph(ctx, editor);
        if (opens) {
            clickInBlockContextMenu(ctx, editor, blockNamed(group), "Open inline");
        } else {
            clickInOpenRegionMenu(ctx, editor, *blockNamed(group), "Fold");
        }
        expect(gState->waitUntil(ctx, "the group opened or folded", [&] { return isFolded() != opens; })) << group << fatal;
        waitForSettledView(ctx, editor);
    }

    static FlowgraphEditor& loadGroupsToOpen(ImGuiTestContext* ctx) {
        gState->reloadFromYamlString(std::string(kGroupsToOpenGraph));
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the groups know their blocks", [] { return blockNamed("aside") != nullptr && blockNamed("innerSink") != nullptr && blockNamed("after") != nullptr; });
        gState->flowgraphPage.undo.reset();
        auto& editor = gState->flowgraphPage.currentEditor();
        waitForSettledView(ctx, editor);
        return editor;
    }

    static bool isDrawn(FlowgraphEditor& editor, std::string_view name) { // as a block of its own, by its first port
        const UiGraphBlock* block = blockNamed(name);
        return block != nullptr && editor._pinPivots.contains(block->_inputPorts.empty() ? &block->_outputPorts.front() : &block->_inputPorts.front());
    }

    static bool isWarned(std::string_view text) {
        return std::ranges::any_of(ImGui::notifications, [text](const ImGuiToast& toast) { return toast.getType() == ImGuiToastType::Warning && std::string_view(toast.getContent()).contains(text); });
    }

    static std::map<std::string, std::pair<float, float>> placesOnCanvas(FlowgraphEditor& editor) {
        std::map<std::string, std::pair<float, float>> places;
        for (const auto& child : gState->currentRootBlock().childBlocks) {
            const ImVec2 at = editor.nodeRectInCanvas(*child).Min;
            places.emplace(child->blockName, std::pair{at.x, at.y});
        }
        return places;
    }

    static void openSubmenuOfBlockContextMenu(ImGuiTestContext* ctx, const char* label) {
        gState->waitUntil(ctx, "the block context menu is open", [] { return frontmostPopupId() != 0; });
        const ImGuiID contextMenuId = frontmostPopupId();
        ctx->SetRef(contextMenuId);
        ctx->ItemClick(label);
        gState->waitUntil(ctx, std::format("the submenu \"{}\" is open", label), [contextMenuId] { return frontmostPopupId() != 0 && frontmostPopupId() != contextMenuId; });
        ctx->SetRef(frontmostPopupId());
    }

    static void chooseInBlockSelector(ImGuiTestContext* ctx, const char* typeName, const char* parametrization) {
        ctx->SetRef("//New Block");
        ctx->ItemClick("**/##filterTypenameType");
        ctx->KeyCharsReplace(typeName);
        ctx->Yield();
        ctx->ItemClick(std::format("**/##{}", typeName).c_str());
        ctx->Yield();
        ctx->ItemClick(std::format("**/{}", parametrization).c_str());
        ctx->Yield();
        ctx->ItemClick("Ok");
        ctx->Yield();
        ctx->SetRef("Test Window");
    }

    static UiGraphBlock* findRootChildByUniqueName(std::string_view uniqueName) {
        auto& children = gState->currentRootBlock().childBlocks;
        auto  it       = std::ranges::find(children, uniqueName, [](const auto& child) { return std::string_view(child->blockUniqueName); });
        return it == children.end() ? nullptr : it->get();
    }

    static UiGraphBlock* findSubgraphInCurrentRoot() {
        auto& children = gState->currentRootBlock().childBlocks;
        auto  it       = std::ranges::find_if(children, [](const auto& child) { return child->isGraph() || child->isScheduler(); });
        return it == children.end() ? nullptr : it->get();
    }

    static void requestEmplaceBlock(FlowgraphEditor& editor, std::string blockType) {
        auto owner = editor.ownersForRoot();
        expect(owner.has_value()) << fatal;

        gState->dashboard->session.graphModel.send(gr::message::Command::Set, owner->scheduler, std::string(gr::scheduler::property::kEmplaceBlock), {{gr::message::key::kType, std::move(blockType)}, {gr::message::key::kTargetGraph, owner->graph}});
    }

    enum class Stored { none, scattered, stacked }; // scattered: tangled, apart; stacked: all on one spot

    static std::string sourceSinkPairsGraph(std::size_t nPairs, Stored stored = Stored::none) {
        const auto position = [stored](std::size_t seed) {
            switch (stored) {
            case Stored::scattered: return std::format("      ui_constraints:\n        x: {}\n        y: {}\n", ((seed * 7UZ) % 16UZ) % 4UZ * 360UZ, ((seed * 7UZ) % 16UZ) / 4UZ * 240UZ); // a permuted grid
            case Stored::stacked: return std::string("      ui_constraints:\n        x: 100\n        y: 100\n");
            case Stored::none: break;
            }
            return std::string{};
        };
        std::string blocks;
        std::string connections;
        for (std::size_t i = 0UZ; i < nPairs; ++i) {
            blocks += std::format("  - id: \"gr::basic::SignalGenerator<float32>\"\n    parameters:\n      name: \"source{0}\"\n{1}"
                                  "  - id: \"gr::basic::DataSink<float32>\"\n    parameters:\n      name: \"sink{0}\"\n{2}",
                i, position(2UZ * i + 1UZ), position(2UZ * i + 2UZ));
            connections += std::format("  - [source{0}, 0, sink{0}, 0]\n", i);
        }
        return std::format("blocks:\n{}connections:\n{}", blocks, connections);
    }

    static bool allNodesAboveButtonBar(FlowgraphEditor& editor, float barPixels) {
        const auto* context      = imw::node_editor::toEditorContextInternal(editor._editorPtr);
        const float barTopCanvas = context->GetViewRect().Max.y - barPixels * context->GetViewRect().GetHeight() / context->GetRect().GetHeight();
        return contentBounds(editor).Max.y <= barTopCanvas;
    }

    static ImRect contentBounds(FlowgraphEditor& editor) {
        editor.makeCurrent();
        ImRect bounds(ImVec2(std::numeric_limits<float>::max(), std::numeric_limits<float>::max()), ImVec2(std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()));
        for (const auto& block : gState->blocks()) {
            const auto id       = ax::NodeEditor::NodeId(block.get());
            const auto position = ax::NodeEditor::GetNodePosition(id);
            bounds.Add(ImRect(position, position + ax::NodeEditor::GetNodeSize(id)));
        }
        return bounds;
    }

    static std::vector<ImVec2> nodePositions(FlowgraphEditor& editor) {
        editor.makeCurrent();
        std::vector<ImVec2> positions;
        for (const auto& block : gState->blocks()) {
            positions.push_back(ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(block.get())));
        }
        return positions;
    }

    static bool allNodesInView(FlowgraphEditor& editor) {
        const auto* context = imw::node_editor::toEditorContextInternal(editor._editorPtr);
        return context->GetViewRect().Contains(contentBounds(editor));
    }

    static FlowgraphEditor& loadGraph(ImGuiTestContext* ctx, std::size_t nPairs, Stored stored = Stored::none) {
        gState->reloadFromYamlString(sourceSinkPairsGraph(nPairs, stored));
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
        return gState->flowgraphPage.currentEditor();
    }

    static gr::Size_t samplesAt(std::string_view name) {
        const UiGraphBlock* block  = blockNamed(name);
        auto                blocks = gState->dashboard->session.graph().blocks();
        const auto          found  = block == nullptr ? blocks.end() : std::ranges::find(blocks, block->blockUniqueName, &gr::BlockModel::uniqueName);
        return found == blocks.end() ? 0U : gr::atomic_ref(static_cast<gr::testing::AtomicCountingSink<float>*>((*found)->raw())->count.value).load_acquire();
    }

    static bool samplesKeepArriving(ImGuiTestContext* ctx, std::string_view sink) {
        constexpr gr::Size_t kMoreThanLinksHold = 1000U; // a second of the generators' free-running 1 kHz, written in chunks of 100
        constexpr auto       kDeadline          = std::chrono::seconds(10);
        const gr::Size_t     target             = samplesAt(sink) + kMoreThanLinksHold;
        const auto           giveUpAt           = std::chrono::steady_clock::now() + kDeadline;
        std::println("\twaiting at most {} until samples keep arriving at '{}'", kDeadline, sink);
        while (!ctx->IsError() && samplesAt(sink) < target && std::chrono::steady_clock::now() < giveUpAt) {
            ctx->Yield();
        }
        return samplesAt(sink) >= target;
    }

    static FlowgraphEditor& loadAidsGraph(ImGuiTestContext* ctx) {
        gState->reloadFromYamlString(std::string(kAidsGraph));
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks() && blockNamed("spare") != nullptr; });
        gState->waitUntil(ctx, "the block types are known, so a block menu keeps its items", [] { return !gState->dashboard->session.graphModel.knownBlockTypes.empty(); });
        gState->flowgraphPage.undo.reset();
        auto& editor = gState->flowgraphPage.currentEditor();
        waitForSettledView(ctx, editor);
        editor.makeCurrent();
        ax::NodeEditor::NavigateToContent(0.0f); // a stored placement is not fitted to the view
        ctx->Yield(2);
        waitForSettledView(ctx, editor);
        return editor;
    }

    static FlowgraphEditor& loadUiControlGraph(ImGuiTestContext* ctx, const char* grc) {
        gState->flowgraphPage.showEditorControls = false; // make sure mouse can click everything within the view rect
        gState->reload(cmrc::ui_test_assets::get_filesystem(), grc, "uicontrol");
        gState->waitForScheduler(ctx);
        gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
        ctx->SetRef("Test Window");
        auto& editor = gState->flowgraphPage.currentEditor();
        ctx->Yield(2);
        waitForSettledView(ctx, editor);
        editor.makeCurrent();
        ax::NodeEditor::NavigateToContent(0.0f);
        ctx->Yield(2);
        return editor;
    }

    static ImVec2 centerUiControlDragHandleInView(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* control) {
        const ImGuiTestItemInfo info = ctx->ItemInfo(std::format("**/{}.uiDragHandle", control->blockName).c_str());
        expect(info.ID != 0u) << fatal << "no drag handle item found for " << control->blockName;
        editor.makeCurrent();
        return ax::NodeEditor::CanvasToScreen(info.RectFull.GetCenter());
    }

    static void pressAndHoldUiControlDragHandle(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* control) {
        gState->waitUntilApplied(ctx, control->blockName); // the labels of a control just connected take room
        waitForSettledView(ctx, editor);
        editor.makeCurrent();
        ax::NodeEditor::NavigateToContent(0.0f);
        waitForSettledView(ctx, editor);
        ctx->MouseTeleportToPos(centerUiControlDragHandleInView(ctx, editor, control));
        ctx->Yield();
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->Yield();
        expect(editor._blockDragConnect.has_value()) << fatal << "pressing the handle starts a drag";
        ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
    }

    static void dragUiControlDragHandleToPosition(ImGuiTestContext* ctx, FlowgraphEditor& editor, const UiGraphBlock* control, ImVec2 dropScreenPos) {
        // the edit panel may cover the view, e.g. when releasing a drag selected a block
        editor._editPaneContext.setSelectedBlock(nullptr, nullptr);
        ctx->Yield();
        pressAndHoldUiControlDragHandle(ctx, editor, control);
        ctx->Yield();
        ctx->MouseMoveToPos(dropScreenPos);
        ctx->Yield();
        ctx->MouseUp(ImGuiMouseButton_Left);
        ctx->Yield(2); // one frame to handle the drop, one to open the popup
    }

    static const UiGraphBlock& shownGraph(const FlowgraphEditor& editor) {
        const UiGraphBlock* root = editor.rootBlock();
        if (root == nullptr) {
            throw std::runtime_error("the editor shows no graph");
        }
        return *root;
    }

    static ImVec2 findEmptySpotInFlowgraph(FlowgraphEditor& editor) {
        editor.makeCurrent();
        const auto*  context = imw::node_editor::toEditorContextInternal(editor._editorPtr);
        const ImRect view    = context->GetRect();
        for (const float fractionX : {0.9f, 0.1f, 0.5f}) {
            for (const float fractionY : {0.5f, 0.1f, 0.9f}) {
                const ImVec2 screenPos{view.Min.x + view.GetWidth() * fractionX, view.Min.y + view.GetHeight() * fractionY};
                const ImVec2 canvasPos = ax::NodeEditor::ScreenToCanvas(screenPos);
                const bool   onNode    = std::ranges::any_of(shownGraph(editor).childBlocks, [&](const auto& block) { return editor.nodeRectInCanvas(*block).Contains(canvasPos); });
                if (!onNode) {
                    return screenPos;
                }
            }
        }
        expect(false) << fatal << "flowgraph view is completely full of blocks?";
        return {};
    }

    static ImGuiID rightClickBackgroundAndReturnContextMenu(ImGuiTestContext* ctx, FlowgraphEditor& editor) {
        ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor));
        ctx->Yield();
        ctx->MouseClick(ImGuiMouseButton_Right);
        ctx->Yield();
        const ImGuiID contextMenuId = frontmostPopupId();
        expect(contextMenuId != 0u) << fatal << "right-clicking the graph background should open its context menu";
        return contextMenuId;
    }

    static std::string getTargetMapForBlock(const char* controlName) { return gState->setting(controlName, "target_map").value_or(std::string{}); }

    /// drags a selection from the top-left to the bottom-right corner; after NavigateToContent, where both are empty space and therefore clickable
    static void selectAllVisibleNodes(ImGuiTestContext* ctx, FlowgraphEditor& editor) {
        const auto*  context = imw::node_editor::toEditorContextInternal(editor._editorPtr);
        const ImRect view    = context->GetRect();
        const ImVec2 inset{4.f, 4.f};
        ctx->MouseTeleportToPos(view.Min + inset);
        ctx->Yield();
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
        ctx->MouseMoveToPos(view.Max - inset);
        ctx->MouseUp(ImGuiMouseButton_Left);
        ctx->Yield();
    }

    static void finishUiControlTest() {
        gState->flowgraphPage.showEditorControls = true;
        gState->stopScheduler();
    }

    /// expect()s `condition` once every setting sent to `blocks` so far, and in the frame after, has been applied
    static void expectStaysTrue(ImGuiTestContext* ctx, std::initializer_list<std::string_view> blocks, const std::function<bool()>& condition, const char* what) {
        for (const std::string_view block : blocks) {
            gState->waitUntilApplied(ctx, block);
        }
        ctx->Yield();
        for (const std::string_view block : blocks) {
            gState->waitUntilApplied(ctx, block);
        }
        expect(condition()) << what << fatal;
    }

    static ImGuiWindow* blockPanelWindow(std::string_view part) {
        const auto found = std::ranges::find_if(ImGui::GetCurrentContext()->Windows, [part](const ImGuiWindow* window) { return window->WasActive && std::string_view(window->Name).starts_with("BlockControlsPanel/") && std::string_view(window->Name).contains(part); });
        return found == ImGui::GetCurrentContext()->Windows.end() ? nullptr : *found;
    }

    [[nodiscard]] static bool isTooltipShown() {
        return std::ranges::any_of(ImGui::GetCurrentContext()->Windows, [](const ImGuiWindow* window) { return window->WasActive && std::string_view(window->Name).contains("##Tooltip"); });
    }

    static void openBlockPanel(ImGuiTestContext* ctx, FlowgraphEditor& editor, UiGraphBlock* block) {
        editor._editPaneContext.setSelectedBlock(block, std::addressof(gState->dashboard->session.graphModel));
        setBlockPanelAlwaysOpen(editor);
        gState->waitUntil(ctx, "the block panel has finished opening", [&editor] { return editor._splitter.animState == components::SplitterState::State::Shown; });
    }

    static void openBlockPropertyPanelWaitMetainfo(ImGuiTestContext* ctx, FlowgraphEditor& editor, std::string_view blockName) {
        UiGraphBlock* block = findRootChildByName(blockName);
        expect(block != nullptr) << fatal << blockName << " not found";
        gState->waitUntil(ctx, "the meta information of the setting is known", [block] { return block->blockSettingsMetaInformation.contains("value"); });
        openBlockPanel(ctx, editor, block);
        ctx->SetRef("//BlockControlsPanel");
        ctx->Yield(2);
    }

    /// clicks one of the buttons which the block panel draws in place of the editor of a UI-controlled property, for example "**/Unlink##unlink_signal_name"
    static void clickLockedPropertyButton(ImGuiTestContext* ctx, FlowgraphEditor& editor, const char* buttonRef) {
        setBlockPanelAlwaysOpen(editor);
        ctx->SetRef("//BlockControlsPanel");
        ctx->ItemClick(buttonRef);
        ctx->Yield();
        ctx->SetRef("Test Window");
    }

    static void dragAndDropControlToTargetAndUsePopupAsRef(ImGuiTestContext* ctx, FlowgraphEditor& editor, std::string_view controlName, std::string_view targetName) {
        const UiGraphBlock* control = findRootChildByName(controlName);
        const UiGraphBlock* target  = findRootChildByName(targetName);
        expect(control != nullptr) << fatal << controlName << " not found";
        expect(target != nullptr) << fatal << targetName << " not found";
        dragUiControlDragHandleToPosition(ctx, editor, control, nodeCentreOnScreen(editor, target));
        ctx->SetRef(getFrontmostPopupID(ctx));
    }

    static bool isPropertyCheckboxEnabled(ImGuiTestContext* ctx, std::string_view property) {
        const ImGuiTestItemInfo info = ctx->ItemInfo(std::format("**/{}", property).c_str());
        expect(info.ID != 0u) << fatal << property << " is offered in the popup";
        return (info.ItemFlags & ImGuiItemFlags_Disabled) == 0;
    }

    static bool doesItemWithPropertyNameExist(ImGuiTestContext* ctx, std::string_view property) { return ctx->ItemExists(std::format("**/{}", property).c_str()); }

    static void closePopupWithDone(ImGuiTestContext* ctx) {
        ctx->ItemClick("**/Done");
        ctx->SetRef("Test Window");
        ctx->Yield();
    }

    static void closePopupWithEscape(ImGuiTestContext* ctx) {
        ctx->SetRef("Test Window");
        ctx->KeyPress(ImGuiKey_Escape);
        gState->waitUntil(ctx, "escape closed the popup", [] { return frontmostPopupId() == 0u; });
    }

    static bool targetMapHasExactly(const char* controlName, const std::vector<TargetEntry>& expected) {
        const auto targets = TargetMap::fromString(getTargetMapForBlock(controlName));
        return targets && targets->entries().size() == expected.size() && std::ranges::all_of(expected, [&targets](const TargetEntry& entry) { return targets->contains(entry); });
    }

    static void dragAndDropConnectToTargetAndProperty(ImGuiTestContext* ctx, FlowgraphEditor& editor, const char* controlName, const char* targetName, const char* property) {
        dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, controlName, targetName);
        ctx->ItemClick(std::format("**/{}", property).c_str());
        closePopupWithDone(ctx);
        gState->waitUntil(ctx, std::format("{} is connected to {}:{}", controlName, targetName, property), [controlName, targetName, property] {
            const auto targets = TargetMap::fromString(getTargetMapForBlock(controlName));
            return targets && targets->contains({targetName, property});
        });
    }

    void registerTests() override { // NOSONAR (cognitive complexity)
        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "drawBlockShape draws each gr::BlockShape inside its rectangle, each with its own outline");
            t->TestFunc  = [](ImGuiTestContext*) {
                constexpr ImU32 kFill = IM_COL32(10, 20, 30, 255);
                const ImRect    rect({0.f, 0.f}, {200.f, 60.f});
                constexpr float kBorder        = 2.f;
                constexpr int   kProbesPerSide = 21;
                constexpr float kOffCentre     = .37f; // no probe on the diagonal two fill triangles share
                const auto      filledAt       = [](const ImDrawList& drawList, ImVec2 point) {
                    for (int i = 0; i + 2 < drawList.IdxBuffer.Size; i += 3) {
                        const ImDrawVert& a = drawList.VtxBuffer[static_cast<int>(drawList.IdxBuffer[i])];
                        const ImDrawVert& b = drawList.VtxBuffer[static_cast<int>(drawList.IdxBuffer[i + 1])];
                        const ImDrawVert& c = drawList.VtxBuffer[static_cast<int>(drawList.IdxBuffer[i + 2])];
                        if (a.col != kFill || b.col != kFill || c.col != kFill) {
                            continue;
                        }
                        if (ImTriangleContainsPoint(a.pos, b.pos, c.pos, point)) {
                            return true;
                        }
                    }
                    return false;
                };

                std::vector<std::vector<bool>> coverages;
                for (const gr::BlockShape shape : gr::meta::enumValues<gr::BlockShape>()) {
                    const std::string_view shapeName = gr::meta::enumName(shape).value_or("");
                    ImDrawList             drawList(ImGui::GetDrawListSharedData());
                    drawList._ResetForNewFrame();
                    drawList.Flags &= ~(ImDrawListFlags_AntiAliasedLines | ImDrawListFlags_AntiAliasedLinesUseTex | ImDrawListFlags_AntiAliasedFill); // mitred joins would reach past the rectangle
                    drawList.PushClipRectFullScreen();
                    gr::od::drawBlockShape(drawList, rect, shape, kFill, IM_COL32_WHITE, kBorder, 0.f);
                    expect(drawList.VtxBuffer.Size > 0) << shapeName;
                    const ImRect bounds(rect.Min - ImVec2(kBorder, kBorder), rect.Max + ImVec2(kBorder, kBorder));
                    expect(std::ranges::all_of(drawList.VtxBuffer, [&bounds](const ImDrawVert& vertex) { return bounds.Contains(vertex.pos); })) << shapeName << " stays inside its rectangle";

                    std::vector<bool> coverage;
                    for (int row = 0; row < kProbesPerSide; ++row) {
                        for (int column = 0; column < kProbesPerSide; ++column) {
                            const ImVec2 fraction{(static_cast<float>(column) + kOffCentre) / kProbesPerSide, (static_cast<float>(row) + .5f) / kProbesPerSide};
                            coverage.push_back(filledAt(drawList, rect.Min + rect.GetSize() * fraction));
                        }
                    }
                    expect(coverage[(kProbesPerSide * kProbesPerSide) / 2]) << shapeName << " fills its centre";
                    if (shape == gr::BlockShape::rectangle) {
                        expect(std::ranges::all_of(coverage, std::identity{})) << "the rectangle fills it all";
                    } else {
                        expect(!std::ranges::all_of(coverage, std::identity{})) << shapeName << " leaves part of its rectangle free";
                    }
                    coverages.push_back(std::move(coverage));
                }
                std::ranges::sort(coverages);
                expect(std::ranges::adjacent_find(coverages) == coverages.end()) << "no two shapes cover the same probes";

                const ImRect upright{ImVec2{0.f, 0.f}, ImVec2{60.f, 100.f}}; // a triangle's swapped box, as drawn top to bottom
                for (const auto& [orientation, apex, baseCorner] : {std::tuple{flowgraph_layout::Orientation::topToBottom, ImVec2{30.f, 95.f}, ImVec2{5.f, 5.f}}, std::tuple{flowgraph_layout::Orientation::bottomToTop, ImVec2{30.f, 5.f}, ImVec2{5.f, 95.f}}}) {
                    ImDrawList drawList(ImGui::GetDrawListSharedData());
                    drawList._ResetForNewFrame();
                    drawList.PushClipRectFullScreen();
                    gr::od::drawBlockShape(drawList, upright, gr::BlockShape::triangle, kFill, IM_COL32_WHITE, kBorder, 0.f, orientation);
                    const ImVec2 besideApex{5.f, apex.y};
                    expect(filledAt(drawList, apex) && filledAt(drawList, baseCorner)) << "a turned triangle fills its apex and its base";
                    expect(!filledAt(drawList, besideApex)) << "and points along the flow, its apex's sides free";
                }
            };
        }

        constexpr auto basicGuiFunc = [](ImGuiTestContext*) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowPos({0, 0});
            ImGui::SetWindowSize(ImVec2(800, 800));
            gState->drawGraph();
            gState->dashboard->session.receiveMessages();
        };

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Drawing, deleting and filtering test");

            t->GuiFunc = basicGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                "FlowgraphPage::drawNodeEditor"_test = [ctx] {
                    ctx->SetRef("Test Window");

                    gState->waitForScheduler(ctx);
                    gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                    test::waitUntilAllSamplesDrawn(ctx, *gState->dashboard);

                    std::string firstBlockName = gState->nameOfFirstBlock();
                    expect(that % !firstBlockName.empty()) << "There should be at least one block";

                    const auto numBlocksBefore = gState->blocks().size();

                    gState->deleteBlock(firstBlockName);
                    ctx->Yield();

                    // deletion is asynchronous: wait for kBlockRemoved
                    const auto expectedBlockCount = numBlocksBefore - 1;
                    gState->waitForGraphModelUpdate(ctx, expectedBlockCount);

                    const auto numBlocksAfter = gState->blocks().size();

                    expect(that % (numBlocksAfter == numBlocksBefore - 1)) << "Exactly one block should be removed";

                    ctx->Yield();

                    gState->stopScheduler();
                    captureScreenshot(*ctx);

                    if (!gState->blocks().empty()) {
                        gState->setFilterBlock(gState->blocks()[0].get());
                        captureScreenshot(*ctx);
                    }
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Export port by dragging outside subgraph bounds");

            t->GuiFunc = basicGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                gState->enterSubgraphEditor();
                expect(gState->flowgraphPage.editorCount() > 1) << fatal;

                auto& editor = gState->flowgraphPage.currentEditor();

                const auto findTargetPort = []() -> UiGraphPort* {
                    for (auto& block : gState->currentRootBlock().childBlocks) {
                        if (!block->_outputPorts.empty()) {
                            return &block->_outputPorts.front();
                        }
                    }
                    return nullptr;
                };
                UiGraphPort* targetPort = findTargetPort();
                expect(targetPort != nullptr) << fatal;

                ctx->Yield(2); // ax::NodeEditor pin positions resolve only the frame after the first draw

                waitForSettledView(ctx, gState->flowgraphPage.currentEditor());
                gState->flowgraphPage.currentEditor().makeCurrent();
                ctx->Yield();
                ax::NodeEditor::NavigateToContent(0.0f);
                ctx->Yield();

                auto  pinId         = ax::NodeEditor::PinId(targetPort);
                auto* editorContext = imw::node_editor::toEditorContextInternal(editor._editorPtr);
                auto* pin           = editorContext->FindPin(pinId);
                expect(pin) << fatal;
                ImVec2 pinCanvasPosition = pin->m_Bounds.GetCenter();
                ImVec2 pinScreenPosition = ax::NodeEditor::CanvasToScreen(pinCanvasPosition);

                ctx->MouseTeleportToPos(pinScreenPosition);
                ctx->Yield();
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->Yield();
                ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                ctx->Yield();
                // canvas-space bounding box for qa_subgraph.grc is min: (-402 19), max: (796 294)
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen({400, 400}));
                ctx->Yield();
                ctx->MouseUp(ImGuiMouseButton_Left);

                const bool receivedReplyAboutExport = gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort);
                expect(receivedReplyAboutExport) << "Scheduler never responded about the request to export a port\n";

                // a second message follows the export confirmation (receivedReplyAboutExport): the full block update to wait for
                expect(gState->waitUntil(ctx, "the graph model follows", [&] {
                    auto* port = findTargetPort();
                    return port && port->isExportedTo(editor.exportPortTargetBlock());
                })) << "ui action should have caused port to become exported\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Export and unexport a port with the block context menu");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                gState->enterSubgraphEditor();
                expect(gState->flowgraphPage.editorCount() > 1) << fatal;

                ctx->SetRef("Test Window");
                auto& editor = gState->flowgraphPage.currentEditor();
                ctx->Yield(2); // nodeeditor node positions need a frame to resolve their positions
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                ax::NodeEditor::NavigateToContent(0.0f);
                ctx->Yield(2);

                // this function needs to be called again every frame as the graph may change
                const auto findTargetPort = []() -> UiGraphPort* {
                    for (auto& block : gState->currentRootBlock().childBlocks) {
                        if (!block->_outputPorts.empty()) {
                            return &block->_outputPorts.front();
                        }
                    }
                    return nullptr;
                };
                const auto isTargetPortExported = [&] {
                    const UiGraphPort* port = findTargetPort();
                    return port != nullptr && port->isExportedTo(editor.exportPortTargetBlock());
                };
                const auto toggleTargetPortInContextMenu = [&] {
                    const UiGraphPort* port = findTargetPort();
                    if (port == nullptr) {
                        expect(false) << fatal << "a block in the subgraph has an output port";
                        std::unreachable();
                    }
                    const std::string portName = port->portName;
                    clickNode(ctx, editor, port->ownerBlock, ImGuiMouseButton_Right);
                    openSubmenuOfBlockContextMenu(ctx, "Exported output ports...");
                    ctx->ItemClick(portName.c_str());
                    ctx->PopupCloseAll();
                    ctx->SetRef("Test Window");
                };
                expect(!isTargetPortExported()) << fatal;

                "exported name popup"_test = [&] {
                    toggleTargetPortInContextMenu();
                    expect(editor.exportPortRequest.has_value()) << "pressing the toggle opens the name input popup";
                    gState->waitUntil(ctx, "the exported name input popup is open", [] { return frontmostPopupId() != 0; });
                    ctx->SetRef(frontmostPopupId());
                    ctx->ItemClick("OK");
                    ctx->SetRef("Test Window");
                    expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort)) << fatal;
                    expect(gState->waitUntil(ctx, "the port is exported", isTargetPortExported));
                };

                "if a port doesn't have external edges then disconnecting/unexporting it just works without confirmation"_test = [&] {
                    toggleTargetPortInContextMenu();
                    expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort)) << fatal;
                    expect(gState->waitUntil(ctx, "the port is not exported", [&] { return !isTargetPortExported(); }));
                };

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Connect root graph block to exported input port");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                // emplaced separately: a scheduler loaded together with its contents does not reproduce this
                requestEmplaceBlock(gState->flowgraphPage.currentEditor(), "gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlockEmplaced)) << "Scheduler never responded about the request to create the subgraph\n" << fatal;

                const auto findSubgraphBlock = []() -> UiGraphBlock* {
                    for (auto& block : gState->currentRootBlock().childBlocks) {
                        if (block->isScheduler()) {
                            return block.get();
                        }
                    }
                    return nullptr;
                };
                expect(gState->waitUntil(ctx, "the graph model follows",
                    [&] {
                        auto* subgraphBlock = findSubgraphBlock();
                        return subgraphBlock && !subgraphBlock->childBlocks.empty();
                    }))
                    << "subgraph and its child graph should appear in the model\n"
                    << fatal;

                gState->enterSubgraphEditor();
                expect(gState->flowgraphPage.editorCount() > 1) << fatal;

                requestEmplaceBlock(gState->flowgraphPage.currentEditor(), "gr::basic::DataSink<float32>");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlockEmplaced)) << "Scheduler never responded about the request to create the DataSink\n" << fatal;

                const auto findSinkPort = []() -> UiGraphPort* {
                    for (auto& block : gState->currentRootBlock().childBlocks) {
                        if (block->blockTypeName.starts_with("gr::basic::DataSink") && !block->_inputPorts.empty()) {
                            return std::addressof(block->_inputPorts.front());
                        }
                    }
                    return nullptr;
                };
                expect(gState->waitUntil(ctx, "the graph model follows", [&] { return findSinkPort() != nullptr; })) << "the DataSink should appear in the subgraph\n" << fatal;

                {
                    auto& subgraphEditor = gState->flowgraphPage.currentEditor();
                    auto* sinkPort       = findSinkPort();
                    expect(sinkPort) << fatal;

                    subgraphEditor.requestExportPort({
                        .uniqueBlockName = sinkPort ? sinkPort->ownerBlock->blockUniqueName : "", // -Werror=null-dereference
                        .portDirection   = "input",
                        .portName        = sinkPort ? sinkPort->portName : "", // -Werror=null-dereference
                        .exportedName    = "exported_in",
                        .exportFlag      = true,
                    });
                    expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort)) << "Scheduler never responded about the request to export a port\n" << fatal;
                    // re-find the port each time, the model may have been rebuilt in the meantime
                    expect(gState->waitUntil(ctx, "the graph model follows",
                        [&] {
                            auto* port = findSinkPort();
                            return port && port->isExportedTo(gState->flowgraphPage.currentEditor().exportPortTargetBlock());
                        }))
                        << "port should be exported\n"
                        << fatal;
                }

                gState->flowgraphPage.popEditor();
                expect(gState->flowgraphPage.editorCount() == 1_ul) << fatal;

                // the full model update triggered by popEditor() gives the subgraph block in the root graph the exported input port
                const auto findExportedPort = [&]() -> UiGraphPort* {
                    auto* subgraphBlock = findSubgraphBlock();
                    if (!subgraphBlock) {
                        return nullptr;
                    }
                    auto portIterator = std::ranges::find_if(subgraphBlock->_inputPorts, [](const UiGraphPort& port) { return port.portName == "exported_in"; });
                    return portIterator != subgraphBlock->_inputPorts.end() ? std::addressof(*portIterator) : nullptr;
                };
                expect(gState->waitUntil(ctx, "the graph model follows", [&] { return findExportedPort() != nullptr; })) << "exported input port should appear on the subgraph block in the root graph\n" << fatal;

                auto* sourcePort = findFirstPortOfBlock(gState->currentRootBlock(), "connectSignalGenerator", gr::PortDirection::OUTPUT);
                expect(sourcePort != nullptr) << fatal;

                dragPinToPin(ctx, gState->flowgraphPage.currentEditor(), sourcePort, findExportedPort());

                expect(gState->waitUntil(ctx, "the graph model follows", [] { return edgeExistsIn(gState->currentRootBlock(), "connectSignalGenerator", "exported_in"); })) << "edge from root graph block to exported input port should appear in the UI\n";

                gState->enterSubgraphEditor();
                const auto frameLabels = [] { return gState->flowgraphPage.currentEditor().portsOnFrame() | std::views::transform(&FlowgraphEditor::PortOnFrame::label) | std::ranges::to<std::vector>(); };
                expect(gState->waitUntil(ctx, "inside, the frame names the exported port's partner", [&] { return frameLabels() == std::vector<std::string>{"exported_in · from connectSignalGenerator"}; })) << std::format("{}", frameLabels());

                auto& groupEditor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, groupEditor);
                const ImGuiTestItemInfo inLabel = ctx->ItemInfo(std::format("**/frameLabel {}.in", findSinkPort()->ownerBlock->blockUniqueName).c_str());
                expect(inLabel.ID != 0) << fatal;
                groupEditor.makeCurrent();
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(inLabel.RectFull.GetCenter()));
                ctx->MouseClick(ImGuiMouseButton_Left);
                ctx->Yield(2);
                ctx->KeyCharsReplaceEnter("renamed_in");
                expect(gState->waitUntil(ctx, "a renamed port keeps its outside link, all its requests confirmed", [&] { return frameLabels() == std::vector<std::string>{"renamed_in · from connectSignalGenerator"} && !gState->dashboard->session.graphModel.requestSequence.has_value(); })) << std::format("{}", frameLabels());
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A pin dropped beyond the group's frame is exported and shown on the frame's edge, where a click on its label renames it");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                gState->enterSubgraphEditor();
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                const auto dropBeyondFrame = [&](const UiGraphPort* port) {
                    editor.makeCurrent();
                    editor.fitIntoView(*editor.rootBlock());
                    ctx->Yield(2);
                    waitForSettledView(ctx, editor);
                    editor.makeCurrent();
                    const auto*  pin    = imw::node_editor::toEditorContextInternal(editor._editorPtr)->FindPin(ax::NodeEditor::PinId(port));
                    const ImRect canvas = imw::node_editor::toEditorContextInternal(editor._editorPtr)->GetRect();
                    expect(pin != nullptr) << fatal;
                    const ImVec2 start = ax::NodeEditor::CanvasToScreen(pin->m_Bounds.GetCenter());
                    ctx->MouseTeleportToPos(start);
                    ctx->MouseDown(ImGuiMouseButton_Left);
                    ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                    ctx->MouseMoveToPos(ImVec2(port->portDirection == gr::PortDirection::INPUT ? canvas.Min.x + 10.f : canvas.Max.x - 10.f, start.y));
                    ctx->Yield(2);
                    ctx->MouseUp(ImGuiMouseButton_Left);
                    expect(gState->waitUntil(ctx, "the dropped pin is exported", [&] { return port->isExportedTo(editor.exportPortTargetBlock()); })) << fatal << port->portName;
                    waitForSettledView(ctx, editor);
                };
                dropBeyondFrame(findFirstPortOfBlock(gState->currentRootBlock(), "subgraphSignalGenerator", gr::PortDirection::OUTPUT));
                dropBeyondFrame(findFirstPortOfBlock(gState->currentRootBlock(), "gr::basic::DataSink<float32>", gr::PortDirection::INPUT));
                const auto labels = editor.portsOnFrame() | std::views::transform(&FlowgraphEditor::PortOnFrame::label) | std::ranges::to<std::set>();
                expect(labels == std::set<std::string>{"out · unconnected", "in · unconnected"}) << std::format("{}", labels);
                captureScreenshot(*ctx, "//Test Window");

                const UiGraphBlock* generator = gState->dashboard->session.graphModel.recursiveFindBlockByName("subgraphSignalGenerator").block;
                editor.requestExportPort({.uniqueBlockName = generator->blockUniqueName, .portDirection = "output", .portName = "out", .exportedName = "again", .exportFlag = true});
                expect(gState->waitUntil(ctx, "exporting a port twice is refused and marks its block", [generator] { return !generator->errorText.empty(); })) << fatal;

                const ImGuiTestItemInfo outLabel = ctx->ItemInfo(std::format("**/frameLabel {}.out", generator->blockUniqueName).c_str());
                expect(outLabel.ID != 0) << fatal;
                editor.makeCurrent();
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(outLabel.RectFull.GetCenter())); // node editor items are in canvas space
                ctx->MouseClick(ImGuiMouseButton_Left);
                ctx->Yield(2);
                const UiGraphPort* sinkIn = findFirstPortOfBlock(gState->currentRootBlock(), "gr::basic::DataSink<float32>", gr::PortDirection::INPUT);
                ctx->KeyCharsReplaceEnter(sinkIn->getExportedName(editor.exportPortTargetBlock()).value_or("").c_str());
                ctx->Yield(2);
                expect(ImGui::GetIO().WantTextInput) << "a name another port has keeps the field open";
                ctx->KeyCharsReplaceEnter("spectrum");
                const auto frameLabels = [&editor] { return editor.portsOnFrame() | std::views::transform(&FlowgraphEditor::PortOnFrame::label) | std::ranges::to<std::set>(); };
                expect(gState->waitUntil(ctx, "a click on the port's label renames it", [&] { return frameLabels() == std::set<std::string>{"spectrum · unconnected", "in · unconnected"}; })) << std::format("{}", frameLabels());
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Connect two pins dragging backwards from input to output");

            t->GuiFunc = basicGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                auto* sourcePort      = findFirstPortOfBlock(gState->currentRootBlock(), "connectSignalGenerator", gr::PortDirection::OUTPUT);
                auto* destinationPort = findFirstPortOfBlock(gState->currentRootBlock(), "connectDataSink", gr::PortDirection::INPUT);
                expect(sourcePort != nullptr) << fatal;
                expect(destinationPort != nullptr) << fatal;

                dragPinToPin(ctx, gState->flowgraphPage.currentEditor(), destinationPort, sourcePort);

                expect(gState->waitUntil(ctx, "the graph model follows", [] { return edgeExistsIn(gState->currentRootBlock(), "connectSignalGenerator", "in"); })) << "edge should appear in the UI when connecting backwards\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Export all unused ports");

            t->GuiFunc = basicGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                gState->enterSubgraphEditor();
                expect(gState->flowgraphPage.editorCount() > 1) << fatal;

                auto& editor = gState->flowgraphPage.currentEditor();

                const auto isConnected = [](const UiGraphPort& port) {
                    return std::ranges::any_of(gState->currentRootBlock().childEdges, [&port](const auto& edge) { //
                        return edge.edgeSourcePort == &port || edge.edgeDestinationPort == &port;
                    });
                };

                std::size_t totalUnconnectedPorts = 0;
                for (auto& block : gState->currentRootBlock().childBlocks) {
                    for (const auto& port : block->_inputPorts) {
                        totalUnconnectedPorts += isConnected(port) ? 0 : 1;
                    }
                    for (const auto& port : block->_outputPorts) {
                        totalUnconnectedPorts += isConnected(port) ? 0 : 1;
                    }
                }
                expect(totalUnconnectedPorts > 0_ul) << "subgraph should have unconnected ports";

                const auto expectAndUnexportAllWithFilter = [ctx, &editor, &isConnected](std::span<UiGraphPort> ports, UiGraphPort* filter = nullptr, std::source_location location = std::source_location::current()) {
                    for (const auto& port : ports) {
                        if (std::addressof(port) == filter || isConnected(port)) {
                            continue;
                        }
                        expect(gState->waitUntil(ctx, "the graph model follows", [&] { return port.isExportedTo(editor.exportPortTargetBlock()); })) << "all ports should be exported, this was not: " << port.portName << " of " << port.ownerBlock->blockName << std::format(" - line {}\n", location.line());
                        editor.requestExportPort({
                            .uniqueBlockName = port.ownerBlock->blockUniqueName,
                            .portDirection   = port.portDirection == gr::PortDirection::INPUT ? "input" : "output",
                            .portName        = port.portName,
                            .exportedName    = {},
                            .exportFlag      = false,
                        });
                        expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort)) << "Scheduler never responded about the request to un-export a port\n" << fatal;
                        expect(gState->waitUntil(ctx, "the graph model follows", [&] { return !port.isExportedTo(editor.exportPortTargetBlock()); })) << "failed to un-export" << port.portName << "of" << port.ownerBlock->blockName << std::format("- line {}\n", location.line()) << fatal;
                    }
                };

                "export all unconnected ports"_test = [ctx, &editor, &expectAndUnexportAllWithFilter, totalUnconnectedPorts] {
                    editor.exportAllUnusedPorts();
                    std::println("waitForRepliesOnEndpoint() about to be called for all port messages, {} in total...", totalUnconnectedPorts);
                    expect(gState->waitForReplies(ctx, gr::graph::property::kSubgraphExportedPort, totalUnconnectedPorts)) << "Scheduler never responded about the request to export all ports\n" << fatal;

                    for (const auto& block : gState->currentRootBlock().childBlocks) {
                        expectAndUnexportAllWithFilter(block->_outputPorts);
                        expectAndUnexportAllWithFilter(block->_inputPorts);
                    }
                };

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Selection does not report blocks deleted by grouping");

            t->GuiFunc = basicGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR (cognitive complexity)
                gState->reloadGrouping();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                auto& graphModel = gState->dashboard->session.graphModel;
                auto& editor     = gState->flowgraphPage.currentEditor();

                UiGraphBlock* loner1 = graphModel.recursiveFindBlockByName("loner1").block;
                UiGraphBlock* loner2 = graphModel.recursiveFindBlockByName("loner2").block;
                expect(loner1 != nullptr && loner2 != nullptr) << fatal;
                const std::vector<std::string> groupedNames{loner1->blockUniqueName, loner2->blockUniqueName};

                ctx->Yield(2); // the node editor needs a frame before nodes become selectable

                editor.makeCurrent();
                ax::NodeEditor::SelectNode(ax::NodeEditor::NodeId(loner1), true);
                ax::NodeEditor::SelectNode(ax::NodeEditor::NodeId(loner2), true);
                expect(eq(editor.selectedBlockUniqueNames().size(), 2UZ)) << fatal << "both blocks should report as selected before grouping";

                editor.requestBlocksGrouping("gr::Graph", groupedNames);
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksGrouped)) << "scheduler should confirm grouping";

                const auto groupedBlocksLeftRootGraph = [&] {
                    return std::ranges::none_of(gState->currentRootBlock().childBlocks, [&](const auto& child) { //
                        return std::ranges::contains(groupedNames, child->blockUniqueName);
                    });
                };
                gState->waitUntil(ctx, "the grouped blocks moved into the subgraph", groupedBlocksLeftRootGraph);

                ctx->Yield(); // draw a frame so the editor can observe the model change

                const std::vector<std::string> selectedAfter = editor.selectedBlockUniqueNames();
                for (const std::string& name : selectedAfter) {
                    expect(graphModel.recursiveFindBlockByUniqueName(name).block != nullptr) << "selection reported a block that does not exist: " << name;
                }
                expect(selectedAfter.empty()) << "blocks deleted by grouping should not be reported as selected";

                gState->stopScheduler();
            };
        }

        {
            // an embedding host draws the page away from the screen origin
            static constexpr ImVec2 kHostPos{200.f, 150.f};
            ImGuiTest*              t = IM_REGISTER_TEST(engine(), "flowgraph", "Button overlay stays inside an offset host window");

            t->GuiFunc = [](ImGuiTestContext*) {
                imw::Window window("Offset Host", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
                ImGui::SetWindowPos(kHostPos);
                ImGui::SetWindowSize(ImVec2(800, 600));
                if (gState->dashboard) {
                    gState->flowgraphPage.draw();
                    gState->dashboard->session.receiveMessages();
                }
            };

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                ctx->Yield(2);

                const ImGuiWindow* host    = ImGui::FindWindowByName("Offset Host");
                const ImGuiWindow* overlay = ImGui::FindWindowByName("Button Overlay");
                expect(host != nullptr && overlay != nullptr) << fatal;
                const ImRect hostRect(host->Pos, host->Pos + host->Size);
                expect(hostRect.Contains(ImRect(overlay->Pos, overlay->Pos + overlay->Size))) << std::format("overlay at ({}, {}) outside host at ({}, {}) size ({}, {})", overlay->Pos.x, overlay->Pos.y, host->Pos.x, host->Pos.y, host->Size.x, host->Size.y);

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Place a block using the new block selector");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                auto& graphModel = gState->dashboard->session.graphModel;
                graphModel.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the graph model follows", [&graphModel] { return graphModel.knownBlockTypes.contains("gr::blocks::math::AddPair"); })) << fatal << "the block registry should have reached the UI before the selector is opened\n";

                const auto addPairBlockCount = [] { return std::ranges::count_if(gState->currentRootBlock().childBlocks, [](const auto& child) { return child->blockTypeName == "gr::blocks::math::AddPair<float64, std::plus<float64>>"; }); };
                expect(addPairBlockCount() == 0) << fatal << "initial number of blocks should be 0, verifying that it increases to 1";

                ctx->SetRef("Test Window");
                ctx->ItemClick(toolbarButton("Add block..."));
                ctx->Yield();

                chooseInBlockSelector(ctx, "gr::blocks::math::AddPair", "<float64, std::plus<float64>>");

                expect(gState->waitUntil(ctx, "the graph model follows", [&] { return addPairBlockCount() == 1; })) << "the type chosen in the dialog should be emplaced into the graph\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "The YAML tab copies its text to the clipboard and pastes the clipboard's in its place");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                static std::string testClipboard;
                ImGuiPlatformIO&   platform      = ImGui::GetPlatformIO();
                const auto         desktopGetter = std::exchange(platform.Platform_GetClipboardTextFn, [](ImGuiContext*) -> const char* { return testClipboard.c_str(); });
                const auto         desktopSetter = std::exchange(platform.Platform_SetClipboardTextFn, [](ImGuiContext*, const char* text) { testClipboard = text; });

                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                const std::string& grc = gState->flowgraphPage._localYaml;
                ctx->SetRef("Test Window");
                ctx->ItemClick("**/Local - YAML");
                gState->waitUntil(ctx, "the tab shows the graph's YAML", [&grc] { return grc.contains("blocks:"); });

                ctx->ItemClick("**/Copy");
                expect(testClipboard == grc) << "Copy puts the tab's YAML on the clipboard";

                constexpr std::string_view kPasted = "blocks: []\n";
                testClipboard                      = kPasted;
                ctx->ItemClick("**/Paste");
                expect(gState->waitUntil(ctx, "the pasted text replaces the tab's", [&grc, kPasted] { return grc == kPasted; })) << "Paste replaces the tab's YAML with the clipboard's text";

                ctx->ItemClick("**/Local");
                platform.Platform_GetClipboardTextFn = desktopGetter;
                platform.Platform_SetClipboardTextFn = desktopSetter;
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Deleting a block clears the node selection");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadGrouping();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                ctx->SetRef("Test Window");
                auto& editor = gState->flowgraphPage.currentEditor();
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                ax::NodeEditor::NavigateToContent(0.0f);
                ctx->Yield(2);

                UiGraphBlock* middleA = findRootChildByName("middleA");
                UiGraphBlock* middleB = findRootChildByName("middleB");
                UiGraphBlock* loner1  = findRootChildByName("loner1");
                expect(middleA != nullptr && middleB != nullptr && loner1 != nullptr) << fatal;
                const std::string loner1UniqueName = loner1->blockUniqueName;

                selectNode(ctx, editor, middleA);
                selectNode(ctx, editor, middleB, /*addToSelection*/ true);
                expect(eq(editor.selectedBlockUniqueNames().size(), 2UZ)) << fatal << "both blocks should be selected before the deletion\n";

                editor.requestBlockDeletion(loner1UniqueName);
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlockRemoved)) << fatal << "scheduler did not confirm the removal\n";
                expect(gState->waitUntil(ctx, "the graph model follows", [&] { return findRootChildByUniqueName(loner1UniqueName) == nullptr; })) << fatal << "the deleted block should disappear from the graph model\n";
                ctx->Yield(); // let the editor draw once, which is where stale node ids are dropped

                expect(findRootChildByName("middleA") != nullptr && findRootChildByName("middleB") != nullptr) << "the selected blocks themselves should still be there\n";
                expect(editor.selectedBlockUniqueNames().empty()) << "deleting a block should clear the node editor selection\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Group and ungroup blocks from the context menu");

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gState->reloadGrouping();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                ctx->SetRef("Test Window");
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor); // a zoom-to-fill would push blocks added by grouping under the button bar

                UiGraphBlock* middleA = findRootChildByName("middleA");
                UiGraphBlock* middleB = findRootChildByName("middleB");
                expect(middleA != nullptr && middleB != nullptr) << fatal;
                const std::vector<std::string> groupedNames{middleA->blockUniqueName, middleB->blockUniqueName};

                selectNode(ctx, editor, middleA);
                selectNode(ctx, editor, middleB, /*addToSelection*/ true);
                expect(eq(editor.selectedBlockUniqueNames().size(), 2UZ)) << fatal << "clicking and ctrl-clicking should select both blocks\n";

                clickInBlockContextMenu(ctx, editor, middleB, "Group (Ctrl+G)");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksGrouped)) << fatal << "the menu item should have asked the scheduler to group the selection\n";

                expect(gState->waitUntil(ctx, "the graph model follows",
                    [&] {
                        UiGraphBlock* subgraph = findSubgraphInCurrentRoot();
                        UiGraphBlock* interior = subgraph && subgraph->isScheduler() ? (subgraph->childBlocks.empty() ? nullptr : subgraph->childBlocks.front().get()) : subgraph;
                        return interior && std::ranges::all_of(groupedNames, [interior](const std::string& name) { //
                            return interior->findBlockByUniqueName(name) != nullptr && findRootChildByUniqueName(name) == nullptr;
                        });
                    }))
                    << fatal << "both selected blocks should have moved into a new subgraph\n";

                editor.requestRelayout();
                waitForSettledView(ctx, editor);

                UiGraphBlock* subgraph = findSubgraphInCurrentRoot();
                expect(subgraph != nullptr) << fatal;
                clickInBlockContextMenu(ctx, editor, subgraph, "Ungroup (Ctrl+Shift+G)");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksUngrouped)) << fatal << "the menu item should have asked the scheduler to ungroup\n";

                expect(gState->waitUntil(ctx, "the graph model follows", [&] {
                    return findSubgraphInCurrentRoot() == nullptr && //
                           std::ranges::all_of(groupedNames, [](const std::string& name) { return findRootChildByUniqueName(name) != nullptr; });
                })) << "ungrouping through the context menu should bring both blocks back to the root graph\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Ctrl+G groups the selection in place under its members' names, and Ctrl+Shift+G puts the members back");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGraph(ctx, 2UZ);
                waitForSettledView(ctx, editor);
                const auto rootGroup = [] {
                    const auto found = std::ranges::find_if(gState->blocks(), [](const auto& block) { return block->isGraph(); });
                    return found == gState->blocks().end() ? nullptr : found->get();
                };
                const auto groupWithKeys = [&](std::initializer_list<const char*> memberNames) {
                    ctx->Yield(2);
                    waitForSettledView(ctx, editor);
                    ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor));
                    ctx->MouseClick(ImGuiMouseButton_Left);
                    bool addToSelection = false;
                    for (const char* memberName : memberNames) {
                        selectNode(ctx, editor, findRootChildByName(memberName), std::exchange(addToSelection, true));
                    }
                    ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_G);
                    expect(gState->waitUntil(ctx, "a group replaces the selection", [&] { return rootGroup() != nullptr; })) << fatal;
                };
                const auto ungroupWithKeys = [&] {
                    ctx->Yield(2);
                    waitForSettledView(ctx, editor);
                    selectNode(ctx, editor, rootGroup());
                    ctx->KeyPress(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_G);
                    expect(gState->waitUntil(ctx, "the blocks are back in place of the group", [&] { return rootGroup() == nullptr && gState->blocks().size() == 4UZ; })) << fatal;
                };

                const auto nodeRectOf = [&editor](const UiGraphBlock* block) {
                    editor.makeCurrent();
                    const auto id = ax::NodeEditor::NodeId(block);
                    return ImRect(ax::NodeEditor::GetNodePosition(id), ax::NodeEditor::GetNodePosition(id) + ax::NodeEditor::GetNodeSize(id));
                };
                const UiGraphBlock* handPlaced = findRootChildByName("sink1");
                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, handPlaced));
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, handPlaced) + ImVec2{60.f, 0.f});
                ctx->MouseUp(ImGuiMouseButton_Left);
                ctx->Yield(2);
                expect(!editor._ownsLayout) << fatal << "a hand move hands the layout to the user";

                const ImRect source0Before = nodeRectOf(findRootChildByName("source0"));
                const ImVec2 source1Before = nodeRectOf(findRootChildByName("source1")).Min;
                const ImVec2 sink1Before   = nodeRectOf(findRootChildByName("sink1")).Min;
                const ImVec2 sink0Before   = nodeRectOf(findRootChildByName("sink0")).Min;

                groupWithKeys({"source0", "sink0"});
                expect(eq(rootGroup()->blockName, std::string("source0 → sink0")));
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                expect(nodeRectOf(rootGroup()).Min == source0Before.Min) << "the group takes the place of its first member";
                expect(nodeRectOf(findRootChildByName("source1")).Min == source1Before && nodeRectOf(findRootChildByName("sink1")).Min == sink1Before) << "the blocks outside the group keep their place once the user placed one by hand";
                captureScreenshot(*ctx, "Test Window");
                const std::string& grc = gState->dashboard->session.graphModel.localFlowgraphGrc;
                gState->flowgraphPage.requestLocalYamlRefresh();
                expect(gState->waitUntil(ctx, "the saved graph carries the group's name", [&grc] { return grc.contains("source0 → sink0"); }));
                ungroupWithKeys();
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                expect(nodeRectOf(findRootChildByName("source0")).Min == source0Before.Min && nodeRectOf(findRootChildByName("sink0")).Min == sink0Before) << "ungrouping puts the members back in place";

                groupWithKeys({"source0", "sink0", "source1", "sink1"});
                const UiGraphBlock* const groupOfFourBlock = rootGroup();
                const std::string         groupOfFour      = groupOfFourBlock == nullptr ? std::string("no group") : groupOfFourBlock->blockName;
                expect(groupOfFour.ends_with(" → … (4 blocks)")) << groupOfFour;
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                captureScreenshot(*ctx, "Test Window");
                selectNode(ctx, editor, rootGroup());
                ctx->KeyPress(ImGuiKey_Tab);
                expect(gState->waitUntil(ctx, "the group's content is shown", [] { return gState->flowgraphPage.editorCount() == 2UZ; })) << fatal;
                ctx->Yield(2);
                waitForSettledView(ctx, gState->flowgraphPage.currentEditor());
                captureScreenshot(*ctx, "//Test Window");
                ctx->KeyPress(ImGuiKey_Escape);
                expect(gState->waitUntil(ctx, "the parent is shown", [] { return gState->flowgraphPage.editorCount() == 1UZ; })) << fatal;
                ungroupWithKeys();

                groupWithKeys({"source1"});
                const UiGraphBlock* const groupOfOneBlock = rootGroup();
                const std::string         groupOfOne      = groupOfOneBlock == nullptr ? std::string("no group") : groupOfOneBlock->blockName;
                expect(groupOfOne != "source1" && groupOfOne.starts_with("source1")) << "a group of one takes its member's name, made unique:" << groupOfOne;
                ungroupWithKeys();
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Tab enters the selected group; Esc, Tab on nothing, the back arrow and a crumb leave it with the group selected");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                ctx->SetRef("Test Window");
                auto& rootEditor = gState->flowgraphPage.currentEditor();
                ctx->Yield(2);
                waitForSettledView(ctx, rootEditor);
                const auto group = std::ranges::find_if(gState->blocks(), [](const auto& block) { return block->isScheduler(); });
                expect(group != gState->blocks().end()) << fatal << "qa_subgraph.grc holds a scheduler group";
                const std::string groupName  = (*group)->blockUniqueName;
                const auto        breadcrumb = [] {
                    const auto found = std::ranges::find_if(GImGui->Windows, [](const ImGuiWindow* window) { return std::string_view(window->Name).contains("/Breadcrumb_"); });
                    expect(found != GImGui->Windows.end()) << fatal << "a group's view shows the breadcrumb";
                    return *found;
                };
                const auto enterWithTab = [&] {
                    selectNode(ctx, rootEditor, gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(groupName).block);
                    ctx->KeyPress(ImGuiKey_Tab);
                    expect(gState->waitUntil(ctx, "the group's content is shown", [] { return gState->flowgraphPage.editorCount() == 2UZ; })) << fatal;
                    ctx->Yield(2);
                    ctx->SetRef(breadcrumb());
                    expect(ctx->ItemExists("$$0/Local")) << "the breadcrumb starts at the top-level graph";
                    ctx->SetRef("Test Window");
                };
                const auto leaveAndExpectGroupSelected = [&](std::string_view how, auto&& leave) {
                    gState->clearMessages();
                    leave();
                    expect(gState->waitUntil(ctx, "the parent is shown", [] { return gState->flowgraphPage.editorCount() == 1UZ; })) << fatal << how;
                    expect(gState->waitForReplies(ctx, gr::scheduler::property::kSchedulerInspected)) << fatal << how << " updates the parent's model";
                    ctx->Yield(2);
                    expect(rootEditor.selectedBlockUniqueNames() == std::vector{groupName}) << how << " selects the group that was left";
                };

                selectNode(ctx, rootEditor, gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(groupName).block);
                ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Tab);
                ctx->Yield(3);
                expect(eq(gState->flowgraphPage.editorCount(), 1UZ)) << "Ctrl+Tab is not Tab";

                enterWithTab();
                leaveAndExpectGroupSelected("Esc", [&] { ctx->KeyPress(ImGuiKey_Escape); });

                enterWithTab();
                leaveAndExpectGroupSelected("Tab with nothing selected", [&] {
                    gState->flowgraphPage.currentEditor().makeCurrent();
                    ax::NodeEditor::ClearSelection();
                    ctx->Yield();
                    ctx->KeyPress(ImGuiKey_Tab);
                });

                enterWithTab();
                captureScreenshot(*ctx, "//Test Window");
                leaveAndExpectGroupSelected("the back arrow", [&] { ctx->ItemClick(breadcrumb()->GetID("###Back (Esc)")); });

                selectNode(ctx, rootEditor, gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(groupName).block);
                ctx->MouseMoveToPos(labelOnScreen(rootEditor, *gState->dashboard->session.graphModel.recursiveFindBlockByUniqueName(groupName).block));
                ctx->MouseDoubleClick(ImGuiMouseButton_Left);
                expect(gState->waitUntil(ctx, "a double-click on the selected group's label enters it", [] { return gState->flowgraphPage.editorCount() == 2UZ; })) << fatal;
                waitPastDoubleClickTime(ctx);
                expect(!ImGui::GetIO().WantTextInput) << "the double-click does not also rename the group";
                leaveAndExpectGroupSelected("Esc after a double-click", [&] { ctx->KeyPress(ImGuiKey_Escape); });

                enterWithTab();
                leaveAndExpectGroupSelected("the top-level crumb", [&] {
                    ctx->SetRef(breadcrumb());
                    ctx->ItemClick("$$0/Local");
                    ctx->SetRef("Test Window");
                });
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "F2 and a click on a selected block's label rename it in place; a click on an unselected label, a drag and typing do nothing else");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGraph(ctx, 1UZ);
                waitForSettledView(ctx, editor);
                const auto blockNamed = [](std::string_view name) {
                    const auto found = std::ranges::find_if(gState->blocks(), [name](const auto& block) { return block->blockName == name; });
                    return found == gState->blocks().end() ? nullptr : found->get();
                };

                ctx->WindowFocus("//Test Window");
                selectNode(ctx, editor, blockNamed("source0"));
                editor.makeCurrent();
                ax::NodeEditor::NavigateToSelection(false, 0.f);
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                const ImRect viewBefore = imw::node_editor::toEditorContextInternal(editor._editorPtr)->GetViewRect();
                ctx->KeyPress(ImGuiKey_F2);
                ctx->Yield(2);
                ctx->KeyPress(ImGuiKey_Delete);
                ctx->KeyCharsReplaceEnter("filter");
                expect(gState->waitUntil(ctx, "F2 renames the selected block", [&] { return blockNamed("filter") != nullptr; })) << fatal;
                const ImRect viewAfter = imw::node_editor::toEditorContextInternal(editor._editorPtr)->GetViewRect();
                expect(viewAfter.Min == viewBefore.Min && viewAfter.Max == viewBefore.Max) << "typing 'f' into the name does not fit the view";
                expect(eq(gState->blocks().size(), 2UZ)) << "Delete in the name deletes no block";

                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                const UiGraphBlock* labelled = blockNamed("filter"); // left of the settings pane that selecting opens
                editor.makeCurrent();
                ax::NodeEditor::ClearSelection();
                ax::NodeEditor::NavigateToContent(0.f);
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                ctx->MouseMoveToPos(labelOnScreen(editor, *labelled));
                ctx->MouseClick(ImGuiMouseButton_Left);
                waitPastDoubleClickTime(ctx);
                expect(!ImGui::GetIO().WantTextInput) << "a click on the label of a block not yet selected does not rename it";

                selectNode(ctx, editor, labelled);
                ctx->MouseMoveToPos(labelOnScreen(editor, *labelled));
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(labelOnScreen(editor, *labelled) - ImVec2{40.f, 0.f});
                ctx->MouseUp(ImGuiMouseButton_Left);
                waitPastDoubleClickTime(ctx);
                expect(!ImGui::GetIO().WantTextInput) << "dragging a selected block by its label does not rename it";

                ctx->Yield(2);
                selectNode(ctx, editor, labelled);
                ctx->MouseMoveToPos(labelOnScreen(editor, *labelled));
                ctx->MouseClick(ImGuiMouseButton_Left);
                waitPastDoubleClickTime(ctx);
                expect(gState->waitUntil(ctx, "a click on the label of the selected block opens its name field", [] { return ImGui::GetIO().WantTextInput; })) << fatal;
                ctx->KeyCharsReplaceEnter("byLabel");
                expect(gState->waitUntil(ctx, "the label's new name arrives", [&] { return blockNamed("byLabel") != nullptr; })) << fatal;
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "On a phone, an action bar groups the blocks tapped in Select mode, renames the group and ungroups it");
            t->GuiFunc   = phoneGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&             editor    = loadGraph(ctx, 2UZ);
                ImGuiIO&          io        = ImGui::GetIO();
                const auto        previous  = io.MouseSource;
                gr::on_scope_exit restore   = [&io, previous] { io.AddMouseSourceEvent(previous); };
                const auto        block     = [](std::string_view name) { return gState->dashboard->session.graphModel.recursiveFindBlockByName(std::string(name)).block; };
                const auto        selection = [&editor] { return editor.selectedBlockUniqueNames() | std::ranges::to<std::set>(); };
                const auto        tap       = [&](std::string_view name) { // the test engine resets the touch source on its own mouse events
                    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                    selectNode(ctx, editor, block(name));
                    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                    ctx->Yield(3);
                };

                const auto barButton = [](const char* name) -> ImGuiID { // the test engine does not resolve a "###" name
                    ImGuiWindow* window = ImGui::FindWindowByName("Touch Actions");
                    return window != nullptr && window->WasActive ? window->GetID(std::format("###{}", name).c_str()) : 0U;
                };

                waitForSettledView(ctx, editor);
                expect(eq(barButton("Select"), 0U)) << "no bar without a selection";
                tap("source0");
                expect(gState->waitUntil(ctx, "a tap selects the block and shows the bar", [&] { return barButton("Select") != 0U && ctx->ItemExists(barButton("Select")); })) << fatal;
                const ImGuiWindow* bar = ImGui::FindWindowByName("Touch Actions");
                expect(bar != nullptr && bar->Size.x <= 412.f) << std::format("the bar fits the phone's width: {}", bar ? bar->Size.x : 0.f);
                ctx->ItemClick(barButton("Select"));
                tap("sink0");
                expect(selection() == std::set<std::string>{block("source0")->blockUniqueName, block("sink0")->blockUniqueName}) << "a tap in Select mode adds the block";
                tap("source0");
                expect(selection() == std::set<std::string>{block("sink0")->blockUniqueName}) << "a second tap removes it";
                const auto click = [&](std::string_view name) {
                    clickNode(ctx, editor, block(name), ImGuiMouseButton_Left);
                    ctx->Yield(2);
                };
                const auto names = [&](std::initializer_list<std::string_view> blockNames) { return blockNames | std::views::transform([&](std::string_view name) { return block(name)->blockUniqueName; }) | std::ranges::to<std::set>(); };
                click("source1");
                expect(selection() == names({"sink0", "source1"})) << "a click in Select mode adds the block";
                expect(editor._editPaneContext.selectedBlock() != block("source1") && blockPanelWindow("source1") == nullptr) << "a click in Select mode opens no settings pane";
                click("source1");
                expect(selection() == names({"sink0"})) << "a second click takes it off";
                ctx->MouseMoveToPos(labelOnScreen(editor, *block("sink0")));
                ctx->MouseClick(ImGuiMouseButton_Left);
                waitPastDoubleClickTime(ctx);
                expect(!io.WantTextInput) << "a click on a selected block's label in Select mode does not rename it";
                expect(selection() == names({"sink0"})) << "nor changes the selection";
                click("source1");
                gState->deleteBlock(block("source1")->blockUniqueName);
                expect(gState->waitUntil(ctx, "a selected block is removed", [&] { return block("source1") == nullptr; })) << fatal;
                tap("source0");
                captureScreenshot(*ctx, "//Test Window");
                ctx->ItemClick(barButton("Group"));
                expect(gState->waitUntil(ctx, "the tapped blocks are grouped, the removed one left out", [&] { return block("source0 → sink0") != nullptr; })) << fatal;
                waitForSettledView(ctx, editor);
                if (!selection().contains(block("source0 → sink0")->blockUniqueName)) {
                    tap("source0 → sink0");
                }
                ctx->ItemClick(barButton("Rename"));
                ctx->KeyCharsReplaceEnter("pair");
                expect(gState->waitUntil(ctx, "the group takes the name typed", [&] { return block("pair") != nullptr; })) << fatal;
                ctx->ItemClick(barButton("Ungroup"));
                expect(gState->waitUntil(ctx, "the group is gone, its blocks are back", [&] { return block("pair") == nullptr && block("source0") != nullptr && block("source0")->parentBlock == editor.rootBlock(); }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Esc cancels renaming inside a group without leaving it");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                gState->enterSubgraphEditor();
                ctx->SetRef("Test Window");
                const std::size_t editorsInside = gState->flowgraphPage.editorCount();
                auto&             innerEditor   = gState->flowgraphPage.currentEditor();
                ctx->Yield(2);
                waitForSettledView(ctx, innerEditor);
                UiGraphBlock* sink = gState->dashboard->session.graphModel.recursiveFindBlockByName("gr::basic::DataSink<float32>").block;
                expect(sink != nullptr) << fatal;
                const std::string nameBefore = sink->blockName;
                ctx->WindowFocus("//Test Window");
                selectNode(ctx, innerEditor, sink);
                ctx->KeyPress(ImGuiKey_F2);
                ctx->Yield(2);
                expect(ImGui::GetIO().WantTextInput) << fatal << "F2 opens the name for editing";
                ctx->KeyPress(ImGuiKey_Escape);
                ctx->Yield(3);
                expect(!ImGui::GetIO().WantTextInput) << "Esc ends editing";
                expect(eq(gState->flowgraphPage.editorCount(), editorsInside)) << "the Esc that cancels does not leave the group";
                expect(eq(sink->blockName, nameBefore));
                gState->stopScheduler();
            };
        }

        for (bool asScheduler : {false, true}) {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Group blocks inside a subgraph editor");
            t->SetOwnedName(asScheduler ? "Group blocks inside a subgraph editor as a scheduler of their own" : "Group blocks inside a subgraph editor, unmanaged subgraph");
            t->ArgVariant = asScheduler ? 1 : 0;

            t->GuiFunc = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                const bool groupAsScheduler = ctx->Test->ArgVariant == 1;

                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });

                gState->enterSubgraphEditor();
                expect(gState->flowgraphPage.editorCount() > 1) << fatal;

                auto& graphModel = gState->dashboard->session.graphModel;
                graphModel.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the graph model follows", [&graphModel] { return graphModel.knownSchedulerTypes.contains("gr::scheduler::Simple"); })) << fatal << "the scheduler registry should have reached the UI\n";

                ctx->SetRef("Test Window");
                auto& editor = gState->flowgraphPage.currentEditor();
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                ax::NodeEditor::NavigateToContent(0.0f);
                ctx->Yield(2);

                auto& innerBlocks = gState->currentRootBlock().childBlocks;
                expect(innerBlocks.size() >= 2UZ) << fatal << "qa_subgraph.grc should have at least two blocks inside its subgraph\n";
                UiGraphBlock*                  first  = innerBlocks[0].get();
                UiGraphBlock*                  second = innerBlocks[1].get();
                const std::vector<std::string> groupedNames{first->blockUniqueName, second->blockUniqueName};

                selectNode(ctx, editor, first);
                selectNode(ctx, editor, second, /*addToSelection*/ true);
                expect(eq(editor.selectedBlockUniqueNames().size(), 2UZ)) << fatal << "both blocks inside the subgraph should be selected\n";

                if (groupAsScheduler) {
                    clickNode(ctx, editor, second, ImGuiMouseButton_Right);
                    openSubmenuOfBlockContextMenu(ctx, "Group as...");
                    ctx->ItemClick("own thread (Simple)");
                    ctx->SetRef("Test Window");
                } else {
                    clickInBlockContextMenu(ctx, editor, second, "Group (Ctrl+G)");
                }

                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksGrouped)) << fatal << "grouping inside a subgraph editor should reach the owning scheduler\n";

                expect(gState->waitUntil(ctx, "the graph model follows",
                    [&] {
                        UiGraphBlock* nested = findSubgraphInCurrentRoot();
                        if (!nested) {
                            return false;
                        }
                        UiGraphBlock* interior = nested->isScheduler() ? (nested->childBlocks.empty() ? nullptr : nested->childBlocks.front().get()) : nested;
                        return interior && std::ranges::all_of(groupedNames, [interior](const std::string& name) { return interior->findBlockByUniqueName(name) != nullptr; });
                    }))
                    << fatal << "a nested subgraph holding both blocks should appear inside the subgraph editor\n";

                UiGraphBlock* nested = findSubgraphInCurrentRoot();
                expect(nested != nullptr) << fatal;
                expect(groupAsScheduler ? nested->isScheduler() : nested->isGraph()) << "the type of subgraph should match what the user asked for\n";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Blocks and links take their compute domain's colour and glyph: grey on the host, orange on a GPU, cyan on a TPU");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                // ground truth by construction: `gpu` and `tpu` ask for domains the test serves (CPU contexts under device names),
                // `stuck` for one nobody serves, the source for none; four blocks fit the view at 1:1. The copies keep running without
                // a consumer: a graph whose blocks are all done leaves a scheduler that reads RUNNING but serves no messages
                "each block shows its compute domain"_test = [&] {
                    expect(gr::device::DeviceContextRegistry::instance().registerContext("gpu:qa_flowgraph", std::make_unique<gr::device::DeviceContextCpu>()) >> fatal);
                    expect(gr::device::DeviceContextRegistry::instance().registerContext("tpu:qa_flowgraph", std::make_unique<gr::device::DeviceContextCpu>()) >> fatal);
                    gState->reloadFromYamlString(R"(blocks:
  - id: "gr::basic::SignalGenerator<float32>"
    parameters:
      name: "source"
  - id: "gr::testing::Copy<float32>"
    parameters:
      name: "gpu"
      compute_domain: "gpu:qa_flowgraph"
      disconnect_on_done: false
  - id: "gr::testing::Copy<float32>"
    parameters:
      name: "stuck"
      compute_domain: "gpu:qa_unserved"
      disconnect_on_done: false
  - id: "gr::testing::Copy<float32>"
    parameters:
      name: "tpu"
      compute_domain: "tpu:qa_flowgraph"
      disconnect_on_done: false
connections:
  - [source, 0, gpu, 0]
  - [source, 0, stuck, 0]
  - [source, 0, tpu, 0]
)");
                    gState->waitForScheduler(ctx);
                    gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                    auto& editor = gState->flowgraphPage.currentEditor();
                    waitForSettledView(ctx, editor);

                    auto&       graphModel = gState->dashboard->session.graphModel;
                    const auto  block      = [&graphModel](std::string_view name) { return static_cast<const UiGraphBlock*>(graphModel.recursiveFindBlockByName(std::string(name)).block); };
                    const auto *source = block("source"), *gpu = block("gpu"), *stuck = block("stuck"), *tpu = block("tpu");
                    expect(source && gpu && stuck && tpu) << fatal;
                    expect(gpu->computeDomainFallbackReason.empty() && tpu->computeDomainFallbackReason.empty()) << "both run on their domains" << fatal;

                    const auto onScreen = [&editor](const UiGraphBlock* node) {
                        const ImRect rect = editor.nodeRectInCanvas(*node);
                        return ImRect(ax::NodeEditor::CanvasToScreen(rect.Min), ax::NodeEditor::CanvasToScreen(rect.Max));
                    };
                    // between two blocks' facing edges, inset past their port icons, which keep their data type's colour
                    const auto linkArea = [&onScreen](const UiGraphBlock* from, const UiGraphBlock* to) {
                        const ImRect a = onScreen(from), b = onScreen(to);
                        return ImRect(ImVec2(a.Max.x + 8.f, std::min(a.Min.y, b.Min.y)), ImVec2(b.Min.x - 8.f, std::max(a.Max.y, b.Max.y)));
                    };
                    // the glyph's upper half, clear of the bottom border that runs through it
                    const auto& style     = LookAndFeel::instance().flowgraph;
                    const auto  glyphArea = [&editor, &style](const UiGraphBlock* node) {
                        const ImVec2 corner = editor.nodeRectInCanvas(*node).Max;
                        const float  size   = style.computeDomainGlyphSize;
                        const ImVec2 min    = ax::NodeEditor::CanvasToScreen(ImVec2(corner.x - style.nodeRounding - size - 1.f, corner.y - .5f * size - 1.f));
                        const ImVec2 max    = ax::NodeEditor::CanvasToScreen(ImVec2(corner.x - style.nodeRounding + 1.f, corner.y));
                        return ImRect(min, max - ImVec2(0.f, 2.f));
                    };
                    const auto& palette  = LookAndFeel::instance().palette();
                    const auto  colourOf = [](unsigned int pixel) {
                        const auto [red, green, blue] = CapturedPixels::rgb(pixel);
                        return ImVec4(static_cast<float>(red) / 255.f, static_cast<float>(green) / 255.f, static_cast<float>(blue) / 255.f, 1.f);
                    };
                    const auto pixelsOf = [ctx](const ImRect& screenRect, const ImVec4& colour) { return pixelsOfColour(*ctx, screenRect, colour); };
                    // the chip's strokes and the links are at most 1 px wide: ink is any pixel at least 40 % of the way from the background to `colour`
                    const auto inkOf = [&colourOf](unsigned int pixel, const ImVec4& background, const ImVec4& colour) {
                        const ImVec4 seen = colourOf(pixel);
                        const ImVec4 d(colour.x - background.x, colour.y - background.y, colour.z - background.z, 0.f);
                        const ImVec4 p(seen.x - background.x, seen.y - background.y, seen.z - background.z, 0.f);
                        const float  share = (p.x * d.x + p.y * d.y + p.z * d.z) / (d.x * d.x + d.y * d.y + d.z * d.z);
                        return share > .4f && std::hypot(p.x - share * d.x, p.y - share * d.y, p.z - share * d.z) < .15f;
                    };
                    const auto inkPixelsOver = [ctx, &inkOf](const ImRect& screenRect, const ImVec4& background, const ImVec4& colour) { return std::ranges::count_if(captureSettledPixels(*ctx, screenRect).rgba, [&](unsigned int pixel) { return inkOf(pixel, background, colour); }); };
                    const auto inkPixels     = [&inkPixelsOver, &palette](const ImRect& screenRect, const ImVec4& colour) { return inkPixelsOver(screenRect, palette.flowgraph.nodeBackground, colour); };
                    const auto linkPixels    = [&inkPixelsOver](const ImRect& screenRect, const ImVec4& colour) { return inkPixelsOver(screenRect, FlowgraphEditor::canvasBackgroundColor().value_or(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg)), colour); };
                    const auto float32Style  = ImGui::ColorConvertU32ToFloat4(styleForDataType("float32").color());

                    for (char32_t codepoint = glyphs::kFirstCodepoint; codepoint <= glyphs::kLastCodepoint; ++codepoint) {
                        expect(LookAndFeel::instance().fontGlyphs->IsGlyphInFont(static_cast<ImWchar>(codepoint))) << std::format("od-glyphs has U+{:04X}", static_cast<unsigned>(codepoint));
                    }
                    // ~80 of a 1.5 px border around a 63 x 42 px block are unblended; a chip glyph's upper half inks 14 pixels, none without it
                    for (const auto& [node, colour, name] : {std::tuple{gpu, palette.flowgraph.gpu, "GPU"}, std::tuple{tpu, palette.flowgraph.tpu, "TPU"}}) {
                        const auto border = pixelsOf(onScreen(node), colour);
                        const auto glyph  = inkPixels(glyphArea(node), colour);
                        expect(border > 40) << std::format("the {} block's border: {} pixels", name, border);
                        expect(glyph > 6) << std::format("the {} block's glyph: {} pixels", name, glyph);
                    }
                    const auto gpuLink  = linkPixels(linkArea(source, gpu), palette.flowgraph.gpu); // each counts its own colour only: the three links fan out of one port
                    const auto tpuLink  = linkPixels(linkArea(source, tpu), palette.flowgraph.tpu);
                    const auto hostLink = linkPixels(linkArea(source, stuck), palette.flowgraph.hostLink);
                    // a 1 px link inks at least one pixel of every column of the gap it crosses, wherever it lies on the pixel grid
                    const auto halfGap = [&](const UiGraphBlock* to) { return static_cast<std::ptrdiff_t>(linkArea(source, to).GetWidth() / 2.f); };
                    expect(gpuLink > halfGap(gpu) && tpuLink > halfGap(tpu)) << std::format("the links into the device blocks: {} GPU, {} TPU pixels", gpuLink, tpuLink);
                    expect(hostLink > halfGap(stuck)) << std::format("the host link: {} pixels", hostLink);
                    expect(eq(pixelsOf(linkArea(source, stuck), float32Style), 0)) << "no link in its data type's colour";
                    expect(eq(pixelsOf(onScreen(source), palette.flowgraph.gpu), 0)) << "the host block's border";
                    expect(eq(pixelsOf(onScreen(stuck), palette.flowgraph.gpu), 0)) << "the block that fell back has the host's border";
                    const auto glyphOnStuck = inkPixels(glyphArea(stuck), palette.flowgraph.gpuError);
                    expect(glyphOnStuck > 10) << std::format("the red glyph of the block that fell back: {} pixels", glyphOnStuck);

                    // below the GPU block only its glyph has the GPU colour: its ink ends where the corner's rounding begins
                    const auto outsideGlyph = [&](const UiGraphBlock* node) {
                        const ImRect frame = onScreen(node);
                        const ImRect below(ImVec2(frame.Min.x, frame.Max.y + 2.f), ImVec2(frame.Max.x + 20.f, frame.Max.y + 20.f));
                        const auto   image = captureSettledPixels(*ctx, below);
                        ImRect       ink(ImVec2(FLT_MAX, FLT_MAX), ImVec2(-FLT_MAX, -FLT_MAX));
                        for (int y = 0; y < image.height; ++y) {
                            for (int x = 0; x < image.width; ++x) {
                                if (inkOf(image.rgba[static_cast<std::size_t>(y * image.width + x)], palette.flowgraph.nodeBackground, palette.flowgraph.gpu)) {
                                    ink.Add(below.Min + ImVec2(static_cast<float>(x), static_cast<float>(y)));
                                }
                            }
                        }
                        return std::pair{frame, ink};
                    };
                    const auto [gpuBlock, gpuInk] = outsideGlyph(gpu);
                    const float roundingStart     = gpuBlock.Max.x - style.nodeRounding * viewZoom(editor);
                    expect(gpuInk.Max.x <= roundingStart + .5f && gpuInk.Max.x > roundingStart - 3.f) << std::format("the glyph's ink ends at {}, where the rounding begins at {}", gpuInk.Max.x, roundingStart);

                    // zoomed out, the glyph shrinks with its block: its ink shrinks with the area, under half of it below a zoom of 0.6
                    const auto   glyphAtOne = inkPixels(glyphArea(gpu), palette.flowgraph.gpu);
                    auto*        context    = imw::node_editor::toEditorContextInternal(editor._editorPtr);
                    const ImRect view       = context->GetViewRect();
                    context->NavigateTo(ImRect(view.GetCenter() - view.GetSize(), view.GetCenter() + view.GetSize()), true, 0.f);
                    waitForSettledView(ctx, editor);
                    const float zoomedOut  = viewZoom(editor);
                    const auto  glyphSmall = inkPixels(glyphArea(gpu), palette.flowgraph.gpu);
                    expect(zoomedOut < .6f) << std::format("zoomed out: {}", zoomedOut);
                    expect(2 * glyphSmall < glyphAtOne) << std::format("the GPU glyph: {} pixels at 1:1, {} at {:.2f}", glyphAtOne, glyphSmall, zoomedOut);

                    const ImVec2 stuckCorner = editor.nodeRectInCanvas(*stuck).Max;
                    ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(ImVec2(stuckCorner.x - style.nodeRounding - .5f * style.computeDomainGlyphSize, stuckCorner.y)));
                    gState->waitUntil(ctx, "the glyph of the block that fell back shows its tooltip", [] { return std::ranges::any_of(GImGui->Windows, [](const ImGuiWindow* window) { return window->WasActive && std::string_view(window->Name).contains("##Tooltip"); }); });
                    gState->waitUntil(ctx, "the hovered block shows its signal path", [&editor, stuck] { return editor._hoveredBlock == stuck && ImGui::GetTime() - editor._hoveredSinceSeconds >= static_cast<double>(ImGui::GetStyle().HoverDelayNormal); });
                    ctx->Yield();
                    captureScreenshot(*ctx, "Fit Window");
                };
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A loop region is drawn inline, its blocks linked across the frame's edge, and moves with its frame, while a device group without a loop stays one node");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(R"(blocks:
  - id: "gr::basic::SignalGenerator<float32>"
    parameters:
      name: "source"
  - id: "SUBGRAPH"
    parameters:
      name: "region"
      compute_domain: "host"
    scheduler:
      id: "gr::DeviceGroup"
    graph:
      blocks:
        - id: "gr::basic::Loop<float32>"
          parameters:
            name: "loop"
            max_iterations: !!uint32 3
        - id: "gr::testing::Copy<float32>"
          parameters:
            name: "body"
      connections:
        - [loop, out, body, in]
        - [body, out, loop, next]
      exported_ports:
        - [loop, INPUT, in, in]
        - [loop, OUTPUT, result, result]
  - id: "gr::testing::Copy<float32>"
    parameters:
      name: "after"
  - id: "SUBGRAPH"
    parameters:
      name: "plain"
      compute_domain: "host"
    scheduler:
      id: "gr::DeviceGroup"
    graph:
      blocks:
        - id: "gr::testing::Copy<float32>"
          parameters:
            name: "inside"
      exported_ports:
        - [inside, INPUT, in, in]
        - [inside, OUTPUT, out, out]
connections:
  - [source, out, region, in]
  - [region, result, after, in]
  - [after, out, plain, in]
)");
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                const UiGraphBlock& root    = gState->currentRootBlock();
                const auto          childOf = [](const UiGraphBlock& parent, std::string_view name) {
                    const auto found = std::ranges::find(parent.childBlocks, name, [](const auto& child) { return std::string_view(child->blockName); });
                    return found == parent.childBlocks.end() ? nullptr : found->get();
                };
                const UiGraphBlock* region = childOf(root, "region");
                const UiGraphBlock* plain  = childOf(root, "plain");
                expect(region != nullptr && region->childBlocks.size() == 2UZ && plain != nullptr && plain->childBlocks.size() == 1UZ) << fatal << "both device groups and their members are in the model";
                for (const auto& member : region->childBlocks) {
                    expect(member->storedXY.has_value()) << std::format("{} is a node of the parent canvas", member->blockName);
                }
                expect(plain->storedXY.has_value() && !plain->childBlocks.front()->storedXY.has_value()) << "a device group without a loop or case is one closed node";
                expectNoOutsideBlockOnFrame(editor, root, *region);
                expect(eq(runnerName(runnerTypeOf(*plain)), std::string("on its compute domain")));

                const auto links = canvasLinks(root);
                expect(eq(links.size(), 5UZ)) << "two links inside the region, two across its edge and one to the closed group";
                expect(std::ranges::none_of(links, [&](const CanvasLink& link) { return link.source->ownerBlock == region || link.sink->ownerBlock == region; })) << "a link across the edge ends on the member port the region exports";
                const UiGraphBlock* loop          = childOf(*region, "loop");
                const ImVec2        loopBefore    = editor.nodeRectInCanvas(*loop).Min;
                const auto          titleOnScreen = [&] { return ax::NodeEditor::CanvasToScreen(editor.nodeRectInCanvas(*region).Min + ImVec2{4.f * ImGui::GetFontSize(), 14.f}); }; // between the fold and the pass count buttons
                const ImVec2        regionTitleAt = titleOnScreen();
                ctx->MouseTeleportToPos(regionTitleAt);
                ctx->Yield();
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->Yield();
                ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                ctx->Yield();
                ctx->MouseMoveToPos(regionTitleAt + ImVec2{40.f, 60.f});
                ctx->Yield();
                ctx->MouseUp(ImGuiMouseButton_Left);
                waitForSettledView(ctx, editor);
                expect(editor.nodeRectInCanvas(*loop).Min.y > loopBefore.y + 20.f) << "dragging the frame by its title moves its blocks";
                ctx->MouseMoveToPos(titleOnScreen());
                ctx->Yield();
                ctx->MouseClick(ImGuiMouseButton_Left);
                ctx->Yield(2);
                expect(editor._editPaneContext.selectedBlock() == region) << "a click on the frame's title selects the region";
                captureScreenshot(*ctx, "Fit Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Two blocks grouped as a loop from their menu become a folded region in their place that opens inline beside its neighbours, and removing the loop from its menu puts them back as they were linked");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: first } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: second } }
  - { id: "gr::basic::DataSink<float32>", parameters: { name: after } }
connections:
  - [source, 0, first, 0]
  - [first, 0, second, 0]
  - [second, 0, after, 0]
dashboard: { sources: [], plots: [] }
)");
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& model = gState->dashboard->session.graphModel;
                model.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::basic::Loop"); })) << fatal;
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);

                selectNode(ctx, editor, blockNamed("first"));
                selectNode(ctx, editor, blockNamed("second"), /*addToSelection*/ true);
                clickInBlockContextMenu(ctx, editor, blockNamed("second"), "Group as loop");
                FlowgraphEditor& grouped        = applyEditedGraph(ctx);
                const auto       regionWithHead = [] -> const UiGraphBlock* {
                    const UiGraphBlock* found = blockNamed("region");
                    return found != nullptr && regionHead(*found) != nullptr ? found : nullptr;
                };
                const bool regionArrived = gState->waitUntil(ctx, "the region arrives with its loop head", [&] { return regionWithHead() != nullptr; });
                expect(regionArrived) << fatal;
                const UiGraphBlock* region = regionWithHead();
                expect(blockNamed("first")->parentBlock == region && blockNamed("second")->parentBlock == region) << "both blocks run in the region";
                expect(isLinked(blockNamed("source"), region) && isLinked(region, blockNamed("after"))) << "the region takes the blocks' outside links";
                expect(gr::getProperty<bool>(region->blockSettings, "ui_constraints", "folded").value_or(false)) << "the region takes the blocks' place folded, as a group does";
                expectNoOutsideBlockOnFrame(grouped, gState->currentRootBlock(), *region);
                captureScreenshot(*ctx, "//Fit Window");

                clickInBlockContextMenu(ctx, grouped, region, "Open inline");
                expect(gState->waitUntil(ctx, "the region opens inline", [&] { return !gr::getProperty<bool>(regionWithHead()->blockSettings, "ui_constraints", "folded").value_or(true); })) << fatal;
                waitForSettledView(ctx, grouped);
                expectNoOutsideBlockOnFrame(grouped, gState->currentRootBlock(), *regionWithHead());
                captureScreenshot(*ctx, "//Fit Window");

                clickInOpenRegionMenu(ctx, grouped, *regionWithHead(), "Remove loop, keep blocks");
                applyEditedGraph(ctx);
                expect(blockNamed("region") == nullptr) << "the region is gone";
                expect(isLinked(blockNamed("source"), blockNamed("first")) && isLinked(blockNamed("first"), blockNamed("second")) && isLinked(blockNamed("second"), blockNamed("after"))) << "the blocks are linked as before";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest*            t                      = IM_REGISTER_TEST(engine(), "flowgraph", "Hovering a block's glyph shows its registered type and its description as Markdown, and the page around it stays visible");
            static std::ptrdiff_t nInvisibleDrawCommands = 0;
            t->GuiFunc                                   = [](ImGuiTestContext* ctx) {
                fitGuiFunc(ctx);
                const ImDrawList& page = *ImGui::FindWindowByName("Fit Window")->DrawList;
                nInvisibleDrawCommands = std::ranges::count_if(page.CmdBuffer, [&page](const ImDrawCmd& command) {
                    ImRect drawn{FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};
                    for (const ImDrawIdx index : std::span(page.IdxBuffer.Data, static_cast<std::size_t>(page.IdxBuffer.Size)).subspan(command.IdxOffset, command.ElemCount)) {
                        drawn.Add(page.VtxBuffer[static_cast<int>(index)].pos);
                    }
                    return command.ElemCount > 0U && !drawn.Overlaps(ImRect(command.ClipRect));
                });
            };

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                const UiGraphBlock* source = blockNamed("source");
                expect(source != nullptr >> fatal);
                expect(gState->waitUntil(ctx, "the block's description arrives", [source] { return !source->typeDescription.empty(); })) << fatal;

                editor.makeCurrent();
                const float  glyph = LookAndFeel::instance().flowgraph.glyphSideEms * ImGui::GetFontSize();
                const ImVec2 padding{ax::NodeEditor::GetStyle().NodePadding.x, ax::NodeEditor::GetStyle().NodePadding.y};
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(editor.nodeRectInCanvas(*source).Min + padding + ImVec2{.5f * glyph, .5f * glyph}));
                expect(gState->waitUntil(ctx, "the glyph shows the description", [&editor] { return editor._editPaneContext.descriptionTooltip.prepared != nullptr && isTooltipShown(); })) << fatal;
                const auto& document = editor._editPaneContext.descriptionTooltip.prepared->document;
                expect(!document.blocks.empty() && document.blocks.front().spans.front().kind == opendigitizer::markdown::InlineKind::code && document.blocks.front().spans.front().text == source->blockTypeName) << "the registered type first";
                expect(editor._editPaneContext.descriptionTooltip.source.contains("**generates ")) << "its @brief line in bold";
                expect(eq(nInvisibleDrawCommands, 0)) << "the tabs are drawn beside it";
                captureScreenshot(*ctx, "Fit Window");
                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Hovering a block's glyph or its name in the settings panel shows its description as on the canvas, and a click keeps it until a click outside");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                UiGraphBlock* source = gState->dashboard->session.graphModel.recursiveFindBlockByName("source").block;
                expect(source != nullptr >> fatal);
                expect(gState->waitUntil(ctx, "the block's description arrives", [source] { return !source->typeDescription.empty(); })) << fatal;
                openBlockPanel(ctx, editor, source);
                ctx->Yield(2);

                for (const auto& [part, item] : {std::pair{"glyph", "//BlockControlsPanel/**/##selectedBlock"}, std::pair{"name", "//BlockControlsPanel/##blockTitle"}}) {
                    ctx->MouseMoveToVoid();
                    expect(gState->waitUntil(ctx, "no tooltip is left", [] { return !isTooltipShown(); })) << part;
                    editor._editPaneContext.descriptionTooltip = {};
                    ctx->MouseMoveToPos(ctx->ItemInfo(item).RectFull.GetCenter());
                    expect(gState->waitUntil(ctx, "the panel shows the description", [&editor] { return isTooltipShown() && editor._editPaneContext.descriptionTooltip.source.contains("**generates "); })) << part;
                }
                captureScreenshot(*ctx, "//BlockControlsPanel");

                ctx->MouseClick();
                ctx->Yield(2);
                expect(!editor._editPaneContext.pinnedDescription.source.empty()) << "the click pins it" << fatal;
                expect(frontmostPopupId() != 0U && editor._editPaneContext.pinnedDescription.source.contains("**generates ")) << fatal;
                captureScreenshot(*ctx, frontmostPopupWindow()->Rect());
                const ImRect description = frontmostPopupWindow()->Rect();
                const ImVec2 beside{description.Min.x / 2.f, description.GetCenter().y};
                expect(gt(description.Min.x - beside.x, ImGui::GetStyle().WindowBorderHoverPadding)) << std::format("a click fits beside it: {}", description.Min.x) << fatal;
                ctx->MouseMoveToPos(beside);
                ctx->MouseClick();
                expect(gState->waitUntil(ctx, "a click outside closes it", [&editor] { return frontmostPopupId() == 0U && editor._editPaneContext.pinnedDescription.source.empty(); }));
                ctx->MouseMoveToVoid();
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "On a phone, a tap on a block's glyph in the settings panel slides its description in and a tap outside slides it out");
            t->GuiFunc   = phoneGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restoreStyle                 = [] { LookAndFeel::mutableInstance().choiceMenuStyle = ChoiceMenuStyle::Desktop; };
                LookAndFeel::mutableInstance().choiceMenuStyle = ChoiceMenuStyle::Sheet;
                gState->reloadFromYamlString(std::string(kTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                UiGraphBlock* source = gState->dashboard->session.graphModel.recursiveFindBlockByName("source").block;
                expect(source != nullptr >> fatal);
                expect(gState->waitUntil(ctx, "the block's description arrives", [source] { return !source->typeDescription.empty(); })) << fatal;
                openBlockPanel(ctx, editor, source);
                ctx->Yield(2);

                ctx->MouseMoveToPos(ctx->ItemInfo("//BlockControlsPanel/**/##selectedBlock").RectFull.GetCenter());
                ctx->MouseClick();
                expect(gState->waitUntil(ctx, "the description has slid in", [] { return frontmostPopupId() != 0U && !gr::od::detail::isAnyPopupSheetAnimating(); })) << fatal;
                expect(!isTooltipShown()) << "no tooltip beside it";
                expect(editor._editPaneContext.pinnedDescription.source.contains("**generates "));
                expect(ctx->ItemExists(ctx->GetID(gr::od::detail::kSheetCloseButtonLabel, frontmostPopupWindow()->ID))) << "it is a sheet";
                captureScreenshot(*ctx, frontmostPopupWindow()->Rect());
                ctx->MouseMoveToPos(ImVec2{206.f, 20.f});
                ctx->MouseClick();
                expect(gState->waitUntil(ctx, "the description has slid out", [&editor] { return frontmostPopupId() == 0U && editor._editPaneContext.pinnedDescription.source.empty(); }));
                ctx->MouseMoveToVoid();
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Two chains grouped as a case from their menu keep the linked one on branch 0 with a constant selector, a refused selection greys the choice, and removing the case drops the selector");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& model = gState->dashboard->session.graphModel;
                model.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the block types are known with a chain's output unlinked", [&model] { return model.knownBlockTypes.contains("gr::basic::Case"); })) << fatal;
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);

                selectNode(ctx, editor, blockNamed("source"));
                selectNode(ctx, editor, blockNamed("first"), /*addToSelection*/ true);
                clickNode(ctx, editor, blockNamed("first"), ImGuiMouseButton_Right);
                expect(gState->waitUntil(ctx, "the block menu is open", [] { return frontmostPopupId() != 0; })) << fatal;
                ctx->SetRef(frontmostPopupId());
                expect((ctx->ItemInfo("Group as case").ItemFlags & ImGuiItemFlags_Disabled) != 0) << "a selection with no incoming link cannot become a case";
                ctx->PopupCloseAll();
                ctx->SetRef("//Fit Window");

                selectNode(ctx, editor, blockNamed("first"));
                selectNode(ctx, editor, blockNamed("other"), /*addToSelection*/ true);
                clickInBlockContextMenu(ctx, editor, blockNamed("other"), "Group as case");
                FlowgraphEditor& grouped        = applyEditedGraph(ctx);
                const auto       regionWithHead = [] -> const UiGraphBlock* {
                    const UiGraphBlock* found = blockNamed("region");
                    return found != nullptr && regionHead(*found) != nullptr ? found : nullptr;
                };
                expect(gState->waitUntil(ctx, "the region arrives with its case head", [&] { return regionWithHead() != nullptr; })) << fatal;
                const UiGraphBlock* region   = regionWithHead();
                const UiGraphBlock* selector = blockNamed("selector");
                expect(blockNamed("first")->parentBlock == region && blockNamed("other")->parentBlock == region) << "both chains run in the region";
                expect(selector != nullptr && selector->parentBlock == region && isLinked(selector, regionHead(*region))) << fatal << "a constant selector picks the branch";
                expect(isLinked(blockNamed("source"), region) && isLinked(region, blockNamed("after"))) << "the region takes the chains' outside links";

                clickInBlockContextMenu(ctx, grouped, region, "Open inline");
                expect(gState->waitUntil(ctx, "the region opens inline", [&] { return !gr::getProperty<bool>(regionWithHead()->blockSettings, "ui_constraints", "folded").value_or(true); })) << fatal;
                waitForSettledView(ctx, grouped);
                expectNoOutsideBlockOnFrame(grouped, gState->currentRootBlock(), *regionWithHead());
                const ImRect headRect     = grouped.nodeRectInCanvas(*regionHead(*regionWithHead()));
                const ImRect selectorRect = grouped.nodeRectInCanvas(*blockNamed("selector"));
                const float  headInputY   = grouped._pinPivots.at(&*std::ranges::find(regionHead(*regionWithHead())->_inputPorts, "in", &UiGraphPort::portName)).y;
                expect(selectorRect.Max.x <= headRect.Min.x && selectorRect.Min.y >= headInputY + LookAndFeel::instance().flowgraph.angledLinkStub - 1.f) << "the selector feeds its head from the left, below the head's input";
                captureScreenshot(*ctx, "//Fit Window");

                clickInOpenRegionMenu(ctx, grouped, *regionWithHead(), "Remove case, keep blocks");
                applyEditedGraph(ctx);
                expect(blockNamed("region") == nullptr && blockNamed("selector") == nullptr) << "the region and its selector are gone";
                expect(isLinked(blockNamed("source"), blockNamed("first")) && isLinked(blockNamed("source"), blockNamed("other")) && isLinked(blockNamed("first"), blockNamed("after"))) << "the blocks are linked as before";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest*  t         = IM_REGISTER_TEST(engine(), "flowgraph", "On a phone held upright the graph runs top to bottom, turned sideways it runs left to right again, and a stored placement keeps its flow");
            static bool isUpright = true;
            t->GuiFunc            = [](ImGuiTestContext* ctx) { isUpright ? phoneGuiFunc(ctx) : fitGuiFunc(ctx); };

            t->TestFunc = [](ImGuiTestContext* ctx) {
                isUpright                 = true;
                gr::on_scope_exit restore = [] { isUpright = true; };
                gState->reloadFromYamlString(std::string(kTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                const auto rectOf    = [&](std::string_view name) { return editor.nodeRectInCanvas(*blockNamed(name)); };
                const auto inputOf   = [&](std::string_view name) { return editor._pinPivots.at(&*std::ranges::find(blockNamed(name)->_inputPorts, "in", &UiGraphPort::portName)); };
                const auto runsDown  = [&] { return rectOf("first").Min.y >= rectOf("source").Max.y && rectOf("after").Min.y >= rectOf("first").Max.y; };
                const auto runsRight = [&] { return rectOf("first").Min.x >= rectOf("source").Max.x && rectOf("after").Min.x >= rectOf("first").Max.x; };

                expect(gState->waitUntil(ctx, "the chain runs top to bottom", runsDown)) << fatal;
                expect(editor.orientationOf(*blockNamed("first")) == flowgraph_layout::Orientation::topToBottom) << "a block takes its input on top";
                expect(le(std::abs(inputOf("after").y - rectOf("after").Min.y), LookAndFeel::instance().flowgraph.pinWidth)) << "the sink's input pin lies on its top edge";
                captureScreenshot(*ctx, "//Test Window");

                isUpright = false;
                expect(gState->waitUntil(ctx, "turned sideways, the chain runs left to right", runsRight)) << fatal;
                expect(editor.orientationOf(*blockNamed("first")) == flowgraph_layout::Orientation::leftToRight) << "a block takes its input on the left again";

                isUpright = true;
                gState->reloadFromYamlString(std::string(kPlacedTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the placed graph has blocks", [] { return gState->hasBlocks() && blockNamed("other") != nullptr; });
                waitForSettledView(ctx, editor);
                ctx->Yield(10);
                expect(runsRight()) << "blocks placed left to right stay where they were stored";
                expect(editor.orientationOf(*blockNamed("first")) == flowgraph_layout::Orientation::leftToRight) << "and keep their inputs on the left";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "On a phone held upright an entered group runs top to bottom too, its members taking their inputs on top");
            t->GuiFunc   = phoneGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kGroupToPeekGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                clickInBlockContextMenu(ctx, editor, blockNamed("filters"), "Edit block graph...");
                expect(gState->waitUntil(ctx, "the group's content is shown", [] { return gState->flowgraphPage.editorCount() == 2UZ; })) << fatal;
                auto& entered = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, entered);
                const auto rectOf = [&](std::string_view name) { return entered.nodeRectInCanvas(*blockNamed(name)); };
                expect(gState->waitUntil(ctx, "the members run top to bottom", [&] { return rectOf("trim").Min.y >= rectOf("gain").Max.y; })) << fatal;
                expect(entered.orientationOf(*blockNamed("gain")) == flowgraph_layout::Orientation::topToBottom) << "a member takes its input on top";
                const float gainInputY = entered._pinPivots.at(&*std::ranges::find(blockNamed("gain")->_inputPorts, "in", &UiGraphPort::portName)).y;
                expect(le(std::abs(gainInputY - rectOf("gain").Min.y), LookAndFeel::instance().flowgraph.pinWidth)) << "so the exported input reaches the frame's top edge";
                const ImGuiTestItemInfo inputLabel = ctx->ItemInfo(std::format("**/frameLabel {}.in", blockNamed("gain")->blockUniqueName).c_str());
                entered.makeCurrent();
                expect(inputLabel.ID != 0 && inputLabel.RectFull.Max.y <= ax::NodeEditor::CanvasToScreen(rectOf("gain").Min).y) << "where its label sits above the frame";
                captureScreenshot(*ctx, "//Test Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "On a touchscreen, a tap on a refused Group as case shows the reason and changes nothing");
            t->GuiFunc   = [](ImGuiTestContext* ctx) {
                LookAndFeel::mutableInstance()._isTouchscreenPrimaryPointer = true;
                phoneGuiFunc(ctx);
            };

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restore = [] { LookAndFeel::mutableInstance().readTouchscreenDevices(); };
                gState->reloadFromYamlString(std::string(kTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& model = gState->dashboard->session.graphModel;
                model.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::basic::Case"); })) << fatal;
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                ImGui::notifications.clear();

                selectNode(ctx, editor, blockNamed("source"));
                selectNode(ctx, editor, blockNamed("first"), /*addToSelection*/ true);
                clickInBlockContextMenu(ctx, editor, blockNamed("first"), "Group as case");
                ctx->Yield(10);
                const bool reasonShown = std::ranges::any_of(ImGui::notifications, [](const ImGuiToast& toast) { return toast.getType() == ImGuiToastType::Warning && std::string_view(toast.getContent()).size() > 0UZ; });
                expect(reasonShown) << "the tap answers with why the blocks cannot become a case";
                expect(!gState->graphToApply.has_value()) << "the flow graph is not edited";
                expect(blockNamed("region") == nullptr) << "no region is made";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Blocks copied with Ctrl+C come back below the graph with Ctrl+V, linked among themselves under new names, Ctrl+D duplicates and Ctrl+X takes them out");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kPlacedTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& model = gState->dashboard->session.graphModel;
                model.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the block types are known", [&model] { return !model.knownBlockTypes.empty(); })) << fatal;
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                const auto pressOnSelection = [ctx](FlowgraphEditor& shownEditor, std::initializer_list<const char*> names, ImGuiKeyChord keys) {
                    ctx->MouseMoveToPos(findEmptySpotInFlowgraph(shownEditor));
                    ctx->MouseClick(ImGuiMouseButton_Left);
                    bool addToSelection = false;
                    for (const char* name : names) {
                        selectNode(ctx, shownEditor, blockNamed(name), std::exchange(addToSelection, true));
                    }
                    ctx->KeyPress(keys);
                };
                const auto   placeOf = [](FlowgraphEditor& shownEditor, const char* name) { return shownEditor.nodeRectInCanvas(*blockNamed(name)); };
                const ImRect source  = placeOf(editor, "source");
                const ImRect other   = placeOf(editor, "other");

                pressOnSelection(editor, {"first", "after"}, ImGuiMod_Ctrl | ImGuiKey_C);
                ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_V);
                FlowgraphEditor& pastedInto = applyEditedGraph(ctx);
                expect(std::string_view(ImGui::GetClipboardText()).contains("first")) << "the clipboard holds the copied blocks";
                expect(blockNamed("first 2") != nullptr && blockNamed("after 2") != nullptr) << fatal << "a paste right after the copy takes the copied blocks, under unused names";
                expect(isLinked(blockNamed("first 2"), blockNamed("after 2"))) << "the pasted blocks keep the link among them";
                expect(isLinked(blockNamed("first"), blockNamed("after"))) << "the originals stay linked";
                expect(placeOf(pastedInto, "source").Min == source.Min && placeOf(pastedInto, "other").Min == other.Min) << "the blocks placed by hand stay where they were";
                expect(placeOf(pastedInto, "first 2").Min.y > other.Max.y && placeOf(pastedInto, "after 2").Min.y > other.Max.y) << "the copies come below the graph";
                expect(placeOf(pastedInto, "after 2").Min.x - placeOf(pastedInto, "first 2").Min.x == placeOf(pastedInto, "after").Min.x - placeOf(pastedInto, "first").Min.x) << "the copies keep their arrangement";
                captureScreenshot(*ctx, "//Fit Window");

                expect(gState->waitUntil(ctx, "the reloaded graph knows its block types", [] { return !gState->dashboard->session.graphModel.knownBlockTypes.empty(); })) << fatal;
                pressOnSelection(pastedInto, {"source"}, ImGuiMod_Ctrl | ImGuiKey_D);
                FlowgraphEditor& duplicatedIn = applyEditedGraph(ctx);
                expect(blockNamed("source 2") != nullptr) << "Ctrl+D duplicates the selection";

                pressOnSelection(duplicatedIn, {"other"}, ImGuiMod_Ctrl | ImGuiKey_X);
                expect(gState->waitUntil(ctx, "the cut block leaves the graph", [] { return blockNamed("other") == nullptr; })) << fatal;
                expect(std::string_view(ImGui::GetClipboardText()).contains("other")) << "the cut block is on the clipboard";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "On a phone, Copy from a block's menu and Paste from the canvas menu add the copy");
            t->GuiFunc   = [](ImGuiTestContext* ctx) {
                LookAndFeel::mutableInstance()._isTouchscreenPrimaryPointer = true;
                phoneGuiFunc(ctx);
            };

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restore = [] { LookAndFeel::mutableInstance().readTouchscreenDevices(); };
                gState->reloadFromYamlString(std::string(kTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& model = gState->dashboard->session.graphModel;
                model.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the block types are known", [&model] { return !model.knownBlockTypes.empty(); })) << fatal;
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);

                clickInBlockContextMenu(ctx, editor, blockNamed("other"), "Copy (Ctrl+C)");
                expect(gState->waitUntil(ctx, "the clipboard holds the copy", [] { return std::string_view(ImGui::GetClipboardText()).contains("other"); })) << fatal;
                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor));
                ctx->MouseClick(ImGuiMouseButton_Right);
                ctx->Yield();
                const ImGuiID canvasMenuId = frontmostPopupId();
                expect(canvasMenuId != 0u) << fatal << "the canvas has a menu";
                ctx->SetRef(canvasMenuId);
                ctx->ItemClick("Paste (Ctrl+V)");
                ctx->SetRef("Test Window");
                applyEditedGraph(ctx);
                expect(blockNamed("other 2") != nullptr) << "the copy is added under an unused name";
                captureScreenshot(*ctx, "//Test Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "On a phone, Undo delete from the canvas menu brings the deleted block back");
            t->GuiFunc   = [](ImGuiTestContext* ctx) {
                LookAndFeel::mutableInstance()._isTouchscreenPrimaryPointer = true;
                phoneGuiFunc(ctx);
            };

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restore = [] { LookAndFeel::mutableInstance().readTouchscreenDevices(); };
                gState->reloadFromYamlString(std::string(kTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                gState->flowgraphPage.undo.reset();
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);

                clickInBlockContextMenu(ctx, editor, blockNamed("other"), "Delete this block");
                expect(gState->waitUntil(ctx, "the block is deleted, and the delete can be undone", [] { return blockNamed("other") == nullptr && gState->flowgraphPage.undo.has_value(); })) << fatal;
                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor));
                ctx->MouseClick(ImGuiMouseButton_Right);
                ctx->Yield();
                const ImGuiID canvasMenuId = frontmostPopupId();
                expect(canvasMenuId != 0u) << fatal << "the canvas has a menu";
                ctx->SetRef(canvasMenuId);
                ctx->ItemClick("Undo delete (Ctrl+Z)");
                ctx->SetRef("Test Window");
                applyEditedGraph(ctx);
                expect(blockNamed("other") != nullptr) << "the block is back";
                captureScreenshot(*ctx, "//Test Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An edit whose flow-graph file never arrives is dropped with a warning and frees the canvas for the next edit");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                editor.requestFlowgraphFile = [] {};
                ImGui::notifications.clear();
                bool applied = false;
                editor.editFlowgraph("Undo nothing", [&applied](gr::property_map&) -> std::expected<FlowgraphEditor::FlowgraphChange, std::string> {
                    applied = true;
                    return FlowgraphEditor::FlowgraphChange::None;
                });
                editor._pendingFlowgraphEdit->requested -= std::chrono::minutes(1);
                ctx->Yield(2);
                expect(!applied && !editor._pendingFlowgraphEdit) << "the edit is dropped";
                expect(std::ranges::any_of(ImGui::notifications, [](const ImGuiToast& toast) { return toast.getType() == ImGuiToastType::Warning; })) << "with a warning";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An edit keeps the text typed in the YAML tab and waits for the running graph's file, not for that text");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(kSimpleGraph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphPage& page = gState->flowgraphPage;
                ctx->SetRef("Test Window");
                ctx->ItemClick("**/Local - YAML");
                expect(gState->waitUntil(ctx, "the tab shows the graph's YAML", [&page] { return !page._localYamlAwaitsFile && page._localYaml.contains("blocks:"); })) << fatal;
                const std::string typed = "blocks: []\n";
                page._localYaml         = typed;
                ctx->ItemClick("**/Local");
                ctx->Yield(2);
                auto& editor                = page.currentEditor();
                editor.requestFlowgraphFile = [] {};
                bool applied                = false;
                editor.editFlowgraph("Undo nothing", [&applied](gr::property_map&) -> std::expected<FlowgraphEditor::FlowgraphChange, std::string> {
                    applied = true;
                    return FlowgraphEditor::FlowgraphChange::None;
                });
                ctx->Yield(3);
                expect(!applied && editor._pendingFlowgraphEdit.has_value()) << "the edit still waits for the running graph's file";
                expect(eq(page._localYaml, typed)) << "the typed text stays";
                editor._pendingFlowgraphEdit.reset();
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A YAML tab left open while another graph is loaded shows that graph's file, not the text typed for the one before");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                loadGraph(ctx, 1UZ);
                FlowgraphPage& page = gState->flowgraphPage;
                ctx->SetRef("Test Window");
                ctx->ItemClick("**/Local - YAML");
                expect(gState->waitUntil(ctx, "the tab shows the graph's file", [&page] { return page._localYaml.contains("source0"); })) << fatal;
                page._localYaml = "typed";

                loadGraph(ctx, 2UZ);
                ctx->ItemClick("**/Local - YAML");
                expect(gState->waitUntil(ctx, "the tab shows the other graph's file", [&page] { return page._localYaml.contains("source1"); }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An edit that reloads the flow graph while another context applies keeps the default context's values and that context applying with its live edits, and the blocks keep their names and places");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kPlacedTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto&      editor = gState->flowgraphPage.currentEditor();
                const auto source = [] {
                    auto& model = gState->dashboard->session.graphModel;
                    return model.recursiveFindBlockByName("renamed").block != nullptr ? model.recursiveFindBlockByName("renamed").block : model.recursiveFindBlockByName("source").block;
                };
                const auto amplitude = [](const gr::property_map& settings) { return gr::getProperty<float>(settings, "amplitude").value_or(-1.f); };
                const auto stored    = [&](const std::string& context) {
                    const auto found = source()->storedSettings.find(context);
                    return found != source()->storedSettings.end() && found->second.settings ? amplitude(*found->second.settings) : -1.f;
                };
                const auto activeAndLive = [&](const std::string& context, float value) {
                    if (ImGui::GetFrameCount() % 30 == 0) {
                        source()->getActiveContext();
                        source()->ownerGraph->send(gr::message::Command::Get, source()->blockUniqueName, gr::block::property::kSetting, {});
                    }
                    return source()->activeContext.context == context && amplitude(source()->blockSettings) == value;
                };
                waitForSettledView(ctx, editor);
                source()->setSetting("amplitude", gr::pmt::Value(1.f));
                source()->addContext("calibration");
                expect(gState->waitUntil(ctx, "the context is added", [&] { return stored("calibration") != -1.f; })) << fatal;
                source()->setStoredSetting("calibration", "amplitude", gr::pmt::Value(5.f));
                source()->setActiveContext({.context = "calibration", .time = 0});
                expect(gState->waitUntil(ctx, "the context applies", [&] { return activeAndLive("calibration", 5.f); })) << fatal;
                source()->setSetting("amplitude", gr::pmt::Value(6.f));
                expect(gState->waitUntil(ctx, "a live edit applies", [&] { return activeAndLive("calibration", 6.f); })) << fatal;
                source()->setSetting("name", gr::pmt::Value(std::string("renamed")));
                expect(gState->waitUntil(ctx, "the block is renamed", [] { return gState->dashboard->session.graphModel.recursiveFindBlockByName("renamed").block != nullptr; })) << fatal;
                const auto renamed = [] { return gState->dashboard->session.graphModel.recursiveFindBlockByName("renamed").block; };
                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, renamed()));
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, renamed()) + ImVec2{0.f, 120.f});
                ctx->MouseUp(ImGuiMouseButton_Left);
                waitForSettledView(ctx, editor);
                const ImVec2 movedTo = editor.nodeRectInCanvas(*renamed()).Min;

                editor.editFlowgraph("Undo nothing", [](gr::property_map&) -> std::expected<FlowgraphEditor::FlowgraphChange, std::string> { return FlowgraphEditor::FlowgraphChange::ApplyFile; });
                FlowgraphEditor& reloaded = applyEditedGraph(ctx);
                expect(gState->waitUntil(ctx, "the context applies again, with the live edit", [&] { return activeAndLive("calibration", 6.f); }));
                expect(gState->dashboard->session.graphModel.recursiveFindBlockByName("renamed").block != nullptr && isLinked(source(), blockNamed("first"))) << "the block keeps its name and links";
                expect(std::abs(reloaded.nodeRectInCanvas(*source()).Min.y - movedTo.y) <= 1.f) << "and the place it was moved to";
                source()->getStoredSettings("");
                source()->getStoredSettings("calibration");
                expect(gState->waitUntil(ctx, "the stored values arrive", [&] { return stored("") != -1.f && stored("calibration") != -1.f; })) << fatal;
                expect(eq(stored(""), 1.f)) << "the default context keeps its value";
                expect(eq(stored("calibration"), 6.f)) << "and the other context its own, as last edited";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Two blocks of one name in two groups keep their own context and values through an edit that reloads the flow graph");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(R"(blocks:
  - id: SUBGRAPH
    parameters: { name: left }
    graph:
      blocks:
        - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: gen, amplitude: !!float32 1 } }
  - id: SUBGRAPH
    parameters: { name: right }
    graph:
      blocks:
        - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: gen, amplitude: !!float32 2 } }
connections: []
dashboard: { sources: [], plots: [] }
)");
                gState->waitForScheduler(ctx);
                const auto genIn     = [](const char* group) { return gState->dashboard->session.graphModel.findBlockByPath(BlockPath{group, "gen"}).block; }; // a reload replaces the dashboard
                const auto amplitude = [](const UiGraphBlock* block) { return gr::getProperty<float>(block->blockSettings, "amplitude").value_or(-1.f); };
                const auto refreshed = [&genIn](const char* group) {
                    if (ImGui::GetFrameCount() % 30 == 0) {
                        genIn(group)->getActiveContext();
                        genIn(group)->ownerGraph->send(gr::message::Command::Get, genIn(group)->blockUniqueName, gr::block::property::kSetting, {});
                    }
                    return genIn(group);
                };
                expect(gState->waitUntil(ctx, "both blocks are known", [&] { return genIn("left") != nullptr && genIn("right") != nullptr; })) << fatal;
                genIn("right")->addContext("calibration");
                expect(gState->waitUntil(ctx, "the context is added", [&] {
                    const auto stored = genIn("right")->storedSettings.find("calibration");
                    return stored != genIn("right")->storedSettings.end() && stored->second.settings.has_value();
                })) << fatal;
                genIn("right")->setStoredSetting("calibration", "amplitude", gr::pmt::Value(5.f));
                genIn("right")->setActiveContext({.context = "calibration", .time = 0});
                expect(gState->waitUntil(ctx, "the context applies on the right", [&] { return refreshed("right")->activeContext.context == "calibration" && amplitude(genIn("right")) == 5.f; })) << fatal;

                gState->flowgraphPage.currentEditor().editFlowgraph("Undo nothing", [](gr::property_map&) -> std::expected<FlowgraphEditor::FlowgraphChange, std::string> { return FlowgraphEditor::FlowgraphChange::ApplyFile; });
                applyEditedGraph(ctx);
                expect(gState->waitUntil(ctx, "the context applies again on the right", [&] { return genIn("right") != nullptr && refreshed("right")->activeContext.context == "calibration" && amplitude(genIn("right")) == 5.f; }));
                expect(gState->waitUntil(ctx, "the left block's values arrive", [&] { return genIn("left") != nullptr && amplitude(refreshed("left")) != -1.f; })) << fatal;
                expect(eq(amplitude(genIn("left")), 1.f)) << "the left block keeps its own value, not the right one's default";
                expect(genIn("left")->activeContext.context != "calibration") << "and the context it never had stays off it";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Ctrl+Z after a delete brings the block back linked and in its place, and Ctrl+Z again deletes it anew");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kPlacedTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                gState->flowgraphPage.undo.reset();
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                const ImRect placed = editor.nodeRectInCanvas(*blockNamed("other"));

                clickInBlockContextMenu(ctx, editor, blockNamed("other"), "Delete this block");
                const bool deleted = gState->waitUntil(ctx, "the block is deleted, and the delete can be undone", [] { return blockNamed("other") == nullptr && gState->flowgraphPage.undo.has_value() && gState->flowgraphPage.undo->label == "Undo delete"; });
                expect(deleted) << fatal;
                pressOnCanvas(ctx, editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                FlowgraphEditor& restoredIn = applyEditedGraph(ctx);
                expect(blockNamed("other") != nullptr) << fatal << "the block is back";
                expect(isLinked(blockNamed("source"), blockNamed("other"))) << "with its link";
                expect(restoredIn.nodeRectInCanvas(*blockNamed("other")).Min == placed.Min) << "in its place";
                expect(gState->flowgraphPage.undo.has_value() && gState->flowgraphPage.undo->label == "Redo delete") << fatal << "the undo can be undone";

                pressOnCanvas(ctx, restoredIn, ImGuiMod_Ctrl | ImGuiKey_Z);
                applyEditedGraph(ctx);
                expect(blockNamed("other") == nullptr && blockNamed("first") != nullptr) << "the block is deleted again, the others stay";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A block deleted from a chain links its neighbours, and one undo brings it back between them");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadAidsGraph(ctx);
                expect(samplesKeepArriving(ctx, "after")) << fatal;
                clickInBlockContextMenu(ctx, editor, blockNamed("scale"), "Delete this block");
                expect(gState->waitUntil(ctx, "the block is gone", [] { return blockNamed("scale") == nullptr; })) << fatal;
                expect(gState->waitUntil(ctx, "its neighbours are linked", [] { return isLinked(blockNamed("source"), blockNamed("after")); })) << fatal;
                expect(samplesKeepArriving(ctx, "after")) << "the sink still receives samples";
                expect(gState->flowgraphPage.undo.has_value() && gState->flowgraphPage.undo->label == "Undo delete") << fatal;
                pressOnCanvas(ctx, editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                applyEditedGraph(ctx);
                expect(isLinked(blockNamed("source"), blockNamed("scale")) && isLinked(blockNamed("scale"), blockNamed("after"))) << "the block is back between its neighbours";
                expect(!isLinked(blockNamed("source"), blockNamed("after"))) << "which are no longer linked directly";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A block deleted from a feedback loop of two leaves its neighbour without a link onto itself");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(R"(blocks:
  - { id: "gr::testing::Copy<float32>", parameters: { name: forward } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: back } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: tap } }
connections:
  - [forward, 0, back, 0]
  - [back, 0, forward, 0]
  - [back, 0, tap, 0]
dashboard: { sources: [], plots: [] }
)");
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                gState->flowgraphPage.currentEditor().deleteBlock(*blockNamed("back"));
                expect(gState->waitUntil(ctx, "the block is gone and its other sink joined", [] { return blockNamed("back") == nullptr && isLinked(blockNamed("forward"), blockNamed("tap")); })) << fatal;
                expect(!isLinked(blockNamed("forward"), blockNamed("forward"))) << "the neighbour is not linked onto itself";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A link inside a loop's body moved to another output there replaces the link it moves");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kEditableRegionsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphEditor& editor   = gState->flowgraphPage.currentEditor();
                const auto       outputOf = [](const char* block) -> const UiGraphPort& { return *std::ranges::find(blockNamed(block)->_outputPorts, std::string("out"), &UiGraphPort::portName); };
                const auto       moved    = editor.movedLinksOf(outputOf("a"), outputOf("loop"), false);
                expect(moved.has_value()) << fatal << (moved ? std::string() : moved.error());
                editor.editLinks("Undo move link", *moved);
                applyEditedGraph(ctx);
                expect(isLinked(blockNamed("loop"), blockNamed("b"))) << "the loop's output feeds b";
                expect(!isLinked(blockNamed("a"), blockNamed("b"))) << "instead of a";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A delete refused while another change is still being applied changes nothing and keeps the undo of the edit before");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&         editor       = loadAidsGraph(ctx);
                UiGraphModel& model        = gState->dashboard->session.graphModel;
                gState->flowgraphPage.undo = FlowgraphUndo{.label = "Undo earlier", .flowGraph = {}};
                model.requestSequence.emplace(UiGraphModel::RequestSequence{.markedOnRefusal = {}, .steps = {{.request = makeMessage(gr::message::Command::Set, "root", "busy"), .inverse = {}}}});
                editor.deleteBlock(*blockNamed("scale"));
                expect(gState->waitUntil(ctx, "the delete is refused", [&editor] { return !editor._pendingFlowgraphEdit; })) << fatal;
                model.requestSequence.reset();
                expect(blockNamed("scale") != nullptr) << "the block stays";
                expect(eq(undoLabel(), std::string("Undo earlier"))) << "the undo of the edit before stays";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A setting, stored setting, context, name or exported port edited after an edit clears its undo, which would revert it");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto&      editor = gState->flowgraphPage.currentEditor();
                const auto edited = [](std::string_view name) { return gState->dashboard->session.graphModel.recursiveFindBlockByName(name).block; };
                for (const auto& [what, edit] : std::initializer_list<std::pair<std::string_view, std::function<void()>>>{
                         {"a setting", [&edited] { edited("source")->setSetting("frequency", gr::pmt::Value(2.)); }},
                         {"a stored setting", [&edited] { edited("source")->setStoredSetting("", "frequency", gr::pmt::Value(3.)); }},
                         {"an added context", [&edited] { edited("source")->addContext("beam"); }},
                         {"an exported port", [&editor] { editor.requestExportPort({.uniqueBlockName = blockNamed("other")->blockUniqueName, .portDirection = "output", .portName = "out", .exportedName = "out", .exportFlag = true}); }},
                         {"a name", [&edited] { edited("first")->setSetting("name", gr::pmt::Value(std::string("renamed"))); }},
                     }) {
                    gState->flowgraphPage.undo = FlowgraphUndo{.label = "Undo earlier", .flowGraph = {}};
                    edit();
                    ctx->Yield(2);
                    expect(!gState->flowgraphPage.undo.has_value()) << what;
                }
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A graph rebuilt during a block drag ends the drag, whose block it may have freed");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor      = gState->flowgraphPage.currentEditor();
                editor._blockDrag = FlowgraphEditor::BlockDrag{.block = blockNamed("other"), .framesAtStart = {}, .startedAt = std::nullopt};
                ++gState->dashboard->session.graphModel.blockDestructionCount;
                ctx->Yield(2);
                expect(!editor._blockDrag.has_value());
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A group is left only once the edit pending in it is done, and none is entered while one is pending");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kGroupToPeekGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks() && blockNamed("filters") != nullptr; });
                FlowgraphPage& page = gState->flowgraphPage;
                auto&          root = page.currentEditor();
                waitForSettledView(ctx, root);
                root.requestFlowgraphFile = [] {}; // so the edits stay pending
                const auto changesNothing = [](gr::property_map&) -> std::expected<FlowgraphEditor::FlowgraphChange, std::string> { return FlowgraphEditor::FlowgraphChange::None; };
                root.editFlowgraph("Undo nothing", changesNothing);
                UiGraphBlock* filters = gState->dashboard->session.graphModel.recursiveFindBlockByName("filters").block;
                root.requestGraphEdit(filters);
                expect(eq(page.editorCount(), 1UZ)) << "no group is entered while an edit is pending";
                root._pendingFlowgraphEdit.reset();
                root.requestGraphEdit(filters);
                expect(eq(page.editorCount(), 2UZ)) << fatal;
                auto& inner                = page.currentEditor();
                inner.requestFlowgraphFile = [] {};
                inner.editFlowgraph("Undo nothing", changesNothing);
                inner.requestLeave();
                ctx->Yield(3);
                expect(eq(page.editorCount(), 2UZ)) << "the group is not left while its edit is pending";
                inner._pendingFlowgraphEdit->requested -= std::chrono::minutes(1);
                expect(gState->waitUntil(ctx, "the edit, dropped, lets the group be left", [&page] { return page.editorCount() == 1UZ; }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A link drawn by any gesture onto an input the group exports and links outside asks before unexporting it, and sends nothing meanwhile");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kGroupToPeekGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks() && blockNamed("filters") != nullptr; });
                FlowgraphPage& page = gState->flowgraphPage;
                page.currentEditor().requestGraphEdit(gState->dashboard->session.graphModel.recursiveFindBlockByName("filters").block);
                expect(eq(page.editorCount(), 2UZ)) << fatal;
                auto& inner = page.currentEditor();
                page.undo   = FlowgraphUndo{.label = "Undo earlier", .flowGraph = {}};
                inner.editLinks("Undo link", FlowgraphEditor::LinkEdit{.links = {{{.block = blockNamed("trim")->blockUniqueName, .port = "out"}, {.block = blockNamed("gain")->blockUniqueName, .port = "in"}}}});
                expect(inner.unexportPortRequest.has_value() && inner.unexportPortRequest->exportedName == "in" && static_cast<bool>(inner.unexportPortRequest->thenLink)) << "the unexport waits for the user's answer, the link with it";
                expect(!inner._pendingFlowgraphEdit && eq(undoLabel(), std::string("Undo earlier"))) << "nothing is sent before";
                inner.unexportPortRequest.reset();
                inner.requestLeave();
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A link onto an input the group exports and links outside is drawn once the user agrees to unexport it");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, sample_rate: 1000 } }
  - id: SUBGRAPH
    parameters: { name: filters }
    graph:
      blocks:
        - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: gain, value: 2 } }
        - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: local, sample_rate: 1000 } }
      exported_ports:
        - [gain, INPUT, in, in]
        - [gain, OUTPUT, out, out]
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: after } }
connections:
  - [source, out, filters, in]
  - [filters, out, after, in]
dashboard: { sources: [], plots: [] }
)");
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks() && blockNamed("filters") != nullptr; });
                FlowgraphPage& page = gState->flowgraphPage;
                page.currentEditor().requestGraphEdit(gState->dashboard->session.graphModel.recursiveFindBlockByName("filters").block);
                expect(eq(page.editorCount(), 2UZ)) << fatal;
                auto& inner = page.currentEditor();
                inner.editLinks("Undo link", FlowgraphEditor::LinkEdit{.links = {{{.block = blockNamed("local")->blockUniqueName, .port = "out"}, {.block = blockNamed("gain")->blockUniqueName, .port = "in"}}}});
                expect(inner.unexportPortRequest.has_value()) << fatal;
                inner.applyEdgeConflictResolution();
                inner.unexportPortRequest.reset();
                expect(gState->waitUntil(ctx, "the input is linked inside the group", [] { return isLinked(blockNamed("local"), blockNamed("gain")); })) << fatal;
                expect(!blockNamed("gain")->_inputPorts.front().isExportedTo(inner.exportPortTargetBlock())) << "and no longer exported";
                expect(gState->waitUntil(ctx, "its link outside is gone with the export", [] { return !isLinked(blockNamed("source"), blockNamed("filters")); }));
                inner.requestLeave();
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A block replaced by another type keeps its links and the settings both types have, and one undo restores it");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&        editor  = loadAidsGraph(ctx);
                const auto   valueOf = [] { return gr::getProperty<float>(blockNamed("scale")->blockSettings, "value").value_or(0.f); };
                const ImRect placed  = editor.nodeRectInCanvas(*blockNamed("scale"));
                editor.replaceBlock(*blockNamed("scale"), "gr::blocks::math::AddConst<float32, std::plus<float32>>");
                expect(gState->waitUntil(ctx, "the block has its new type", [] { return blockNamed("scale") != nullptr && blockNamed("scale")->blockTypeName.contains("AddConst"); })) << fatal;
                expect(gState->waitUntil(ctx, "it keeps its links", [] { return isLinked(blockNamed("source"), blockNamed("scale")) && isLinked(blockNamed("scale"), blockNamed("after")); }));
                ctx->Yield(2);
                expect(editor.nodeRectInCanvas(*blockNamed("scale")).Min == placed.Min) << "and its place";
                expect(gState->waitUntil(ctx, "and the value both types have", [&valueOf] { return valueOf() == .5f; })) << std::format("value {}", valueOf());
                expect(gState->flowgraphPage.undo.has_value() && gState->flowgraphPage.undo->label == "Undo replace") << fatal;
                pressOnCanvas(ctx, editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                applyEditedGraph(ctx);
                expect(blockNamed("scale")->blockTypeName.contains("MultiplyConst")) << "one undo restores the old type";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Two selected blocks connect their free ports of one type, the one earlier along the flow feeding the other, and samples flow");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadAidsGraph(ctx);
                selectNode(ctx, editor, blockNamed("tally"));
                selectNode(ctx, editor, blockNamed("source2"), /*addToSelection*/ true);
                clickInBlockContextMenu(ctx, editor, blockNamed("tally"), "Connect the two blocks");
                expect(gState->waitUntil(ctx, "the generator without a reader feeds the sink", [] { return isLinked(blockNamed("source2"), blockNamed("tally")); })) << fatal;
                expect(gState->flowgraphPage.undo.has_value() && gState->flowgraphPage.undo->label == "Undo connect");
                expect(samplesKeepArriving(ctx, "tally")) << "the sink receives samples";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A block dragged with Alt leaves its chain, which closes behind it, and one undo puts it back in place and in the chain");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&        editor = loadAidsGraph(ctx);
                const ImRect placed = editor.nodeRectInCanvas(*blockNamed("scale"));
                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, blockNamed("scale")));
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(placed.GetCenter() + ImVec2{0.f, 3.f * placed.GetHeight()}));
                ctx->KeyDown(ImGuiMod_Alt);
                ctx->MouseUp(ImGuiMouseButton_Left);
                ctx->KeyUp(ImGuiMod_Alt);
                expect(gState->waitUntil(ctx, "the neighbours are linked", [] { return isLinked(blockNamed("source"), blockNamed("after")); })) << fatal;
                expect(gState->waitUntil(ctx, "the pulled-out block has no links", [] { return !isLinked(blockNamed("source"), blockNamed("scale")) && !isLinked(blockNamed("scale"), blockNamed("after")); }));
                expect(gState->flowgraphPage.undo.has_value() && gState->flowgraphPage.undo->label == "Undo pull out") << fatal;
                pressOnCanvas(ctx, editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                FlowgraphEditor& restoredIn = applyEditedGraph(ctx);
                expect(isLinked(blockNamed("source"), blockNamed("scale")) && isLinked(blockNamed("scale"), blockNamed("after"))) << "one undo puts it back in the chain";
                expect(restoredIn.nodeRectInCanvas(*blockNamed("scale")).Min == placed.Min) << "where its drag started";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An unlinked block dropped on a running link, from the generator or between two processing blocks, goes into it, where it was dropped, and samples keep flowing through it");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                for (const auto& [upstream, downstream] : {std::pair{"source", "scale"}, std::pair{"scale", "after"}}) {
                    auto&        editor = loadAidsGraph(ctx);
                    const auto   edge   = std::ranges::find_if(shownGraph(editor).childEdges, [&](const UiGraphEdge& candidate) { return candidate.edgeDestinationPort->ownerBlock == blockNamed(downstream); });
                    const auto&  path   = editor._linkPaths.at(&*edge);
                    const auto   middle = path.size() / 2UZ;
                    const ImVec2 onLink = (path[middle - 1UZ] + path[middle]) * .5f;
                    expect(samplesKeepArriving(ctx, "after")) << fatal;
                    ctx->MouseMoveToPos(nodeCentreOnScreen(editor, blockNamed("spare")));
                    ctx->MouseDown(ImGuiMouseButton_Left);
                    ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                    ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(onLink));
                    ctx->Yield(2);
                    const ImVec2 dropped = editor.nodeRectInCanvas(*blockNamed("spare")).Min;
                    ctx->MouseUp(ImGuiMouseButton_Left);
                    expect(gState->waitUntil(ctx, "the block sits in the link", [&] { return isLinked(blockNamed(upstream), blockNamed("spare")) && isLinked(blockNamed("spare"), blockNamed(downstream)); })) << fatal;
                    expect(gState->waitUntil(ctx, "the link no longer runs past it", [&] { return !isLinked(blockNamed(upstream), blockNamed(downstream)); })) << upstream;
                    expect(samplesKeepArriving(ctx, "after")) << "the sink still receives samples, dropped after " << upstream;
                    const ImVec2 placed = editor.nodeRectInCanvas(*blockNamed("spare")).Min;
                    expect(std::abs(placed.x - dropped.x) < 1.f && std::abs(placed.y - dropped.y) < 1.f) << "and the block stays where it was dropped";
                    gState->stopScheduler();
                }
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A block added into a running link, as a converter is, takes the samples through to the sink");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadAidsGraph(ctx);
                expect(samplesKeepArriving(ctx, "after")) << fatal;
                const std::string scale = blockNamed("scale")->blockUniqueName;
                const std::string after = blockNamed("after")->blockUniqueName;
                editor.editLinks("Undo link", {.added = FlowgraphEditor::LinkEdit::AddedBlock{.type = "gr::testing::Copy<float32>", .name = "inserted", .at = {480.f, 160.f}}, .unlinkedSinks = {{.block = after, .port = "in"}}, .links = {{{.block = scale, .port = "out"}, {.block = "inserted", .port = "in"}}, {{.block = "inserted", .port = "out"}, {.block = after, .port = "in"}}}});
                expect(gState->waitUntil(ctx, "the added block sits in the link", [] { return isLinked(blockNamed("scale"), blockNamed("inserted")) && isLinked(blockNamed("inserted"), blockNamed("after")); })) << fatal;
                expect(samplesKeepArriving(ctx, "after")) << "the sink still receives samples";
                const auto stopsAtDone = [] { return gr::getProperty<bool>(blockNamed("inserted")->blockSettings, "disconnect_on_done").value_or(false); };
                const auto giveUpAt    = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                while (!ctx->IsError() && !stopsAtDone() && std::chrono::steady_clock::now() < giveUpAt) {
                    ctx->Yield();
                }
                expect(stopsAtDone()) << "once linked, the added block stops with its readers again";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A block added between a generator without a reader and a sink takes its samples through to the sink");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&             editor    = loadAidsGraph(ctx);
                const std::string generator = blockNamed("source2")->blockUniqueName;
                const std::string tally     = blockNamed("tally")->blockUniqueName;
                editor.editLinks("Undo link", {.added = FlowgraphEditor::LinkEdit::AddedBlock{.type = "gr::testing::Copy<float32>", .name = "inserted", .at = {480.f, 300.f}}, .links = {{{.block = generator, .port = "out"}, {.block = "inserted", .port = "in"}}, {{.block = "inserted", .port = "out"}, {.block = tally, .port = "in"}}}});
                expect(gState->waitUntil(ctx, "the added block sits between them", [] { return isLinked(blockNamed("source2"), blockNamed("inserted")) && isLinked(blockNamed("inserted"), blockNamed("tally")); })) << fatal;
                expect(samplesKeepArriving(ctx, "tally")) << "the sink receives samples";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A generator whose only reader stopped without one of its own, linked to a sink, feeds it samples");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&      editor  = loadAidsGraph(ctx);
                const auto linkEnd = [](const char* name, const char* port) { return FlowgraphEditor::LinkEnd{.block = blockNamed(name)->blockUniqueName, .port = port}; };
                editor.editLinks("Undo link", {.links = {{linkEnd("source2", "out"), linkEnd("spare", "in")}}});
                expect(gState->waitUntil(ctx, "the generator feeds the copy", [] { return isLinked(blockNamed("source2"), blockNamed("spare")); })) << fatal;
                editor.editLinks("Undo link", {.links = {{linkEnd("source2", "out"), linkEnd("tally", "in")}}});
                expect(gState->waitUntil(ctx, "the generator feeds the sink beside the stopped copy", [] { return isLinked(blockNamed("source2"), blockNamed("tally")); })) << fatal;
                expect(samplesKeepArriving(ctx, "tally")) << "the sink receives samples";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A block dragged near a free output of its type is linked to it on the drop, and samples flow");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&        editor = loadAidsGraph(ctx);
                const ImVec2 output = editor._pinPivots.at(&blockNamed("source2")->_outputPorts.front());
                const ImVec2 input  = editor._pinPivots.at(&blockNamed("tally")->_inputPorts.front());
                const ImVec2 centre = editor.nodeRectInCanvas(*blockNamed("tally")).GetCenter();
                const ImVec2 near   = centre + (output + ImVec2{30.f, 0.f} - input);
                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, blockNamed("tally")));
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(near));
                ctx->Yield(2);
                ctx->MouseUp(ImGuiMouseButton_Left);
                expect(gState->waitUntil(ctx, "the free output feeds the dropped block", [] { return isLinked(blockNamed("source2"), blockNamed("tally")); })) << fatal;
                expect(samplesKeepArriving(ctx, "tally")) << "the sink receives samples";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Ctrl+Z after the run ended brings back the last sink deleted, with a redo only if the graph still sends its file");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                for (const auto& [sendsFile, undoAfterwards] : {std::pair{true, "Redo delete"}, std::pair{false, "none"}}) {
                    gState->reloadFromYamlString(std::string(kPlacedTwoChainsGraph));
                    gState->waitForScheduler(ctx);
                    gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                    gState->flowgraphPage.undo.reset();
                    auto& editor = gState->flowgraphPage.currentEditor();
                    waitForSettledView(ctx, editor);

                    clickInBlockContextMenu(ctx, editor, blockNamed("after"), "Delete this block");
                    expect(gState->waitUntil(ctx, "the sink is deleted, and the delete can be undone", [] { return blockNamed("after") == nullptr && gState->flowgraphPage.undo.has_value() && gState->flowgraphPage.undo->label == "Undo delete"; })) << fatal;
                    gState->stopScheduler();
                    expect(gState->waitUntil(ctx, "the run ends", [] { return gState->dashboard->session.state() == gr::lifecycle::State::STOPPED; })) << fatal;
                    if (!sendsFile) {
                        editor.requestFlowgraphFile = [] {};
                    }
                    pressOnCanvas(ctx, editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                    applyEditedGraph(ctx);
                    expect(blockNamed("after") != nullptr) << fatal << "the sink is back";
                    expect(isLinked(blockNamed("first"), blockNamed("after"))) << "with its link";
                    expect(eq(undoLabel(), std::string(undoAfterwards)));
                    gState->stopScheduler();
                }
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A link dropped beside an input links to it in place of its old link, one dropped on empty canvas places and links a block taking its data type, and each is one undo");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadLinkAidsGraph(ctx);
                showWholeGraph(ctx, editor);
                const ImVec2 afterInput = pinCentreOnScreen(editor, &blockNamed("after")->_inputPorts.front());
                dragPinToPos(ctx, editor, &blockNamed("other")->_outputPorts.front(), afterInput - ImVec2{.6f * ImGui::GetFrameHeight(), 0.f});
                expect(gState->waitUntil(ctx, "the drop beside the input links to it", [] { return isLinked(blockNamed("other"), blockNamed("after")) && !isLinked(blockNamed("first"), blockNamed("after")) && undoLabel() == "Undo link"; })) << fatal << "in place of the input's old link";
                pressOnCanvas(ctx, editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                auto* edited = &applyEditedGraph(ctx);
                expect(isLinked(blockNamed("first"), blockNamed("after")) && !isLinked(blockNamed("other"), blockNamed("after"))) << fatal << "one undo brings the old link back";

                showWholeGraph(ctx, *edited);
                const std::size_t nBlocks = gState->currentRootBlock().childBlocks.size();
                dragPinToPos(ctx, *edited, &blockNamed("other")->_outputPorts.front(), ax::NodeEditor::CanvasToScreen(ImVec2{450.f, 210.f})); // between the blocks, out of any port's reach
                expect(gState->waitUntil(ctx, "the block search opens", [] { return ImGui::FindWindowByName("New Block") != nullptr && ImGui::FindWindowByName("New Block")->Active; })) << fatal;
                const auto& offered = gState->flowgraphPage._newBlockSelector.data;
                expect(offered.contains("gr::testing::Copy") && offered.at("gr::testing::Copy").contains("<float32>") && !offered.at("gr::testing::Copy").contains("<float64>")) << "it offers the blocks taking float32, and only these";
                expect(!offered.contains("gr::basic::SignalGenerator") || !offered.at("gr::basic::SignalGenerator").contains("<float32>")) << "no source, which takes nothing";
                chooseInBlockSelector(ctx, "gr::testing::Copy", "<float32>");
                const auto addedLinked = [nBlocks] {
                    const auto& children = gState->currentRootBlock().childBlocks;
                    return children.size() == nBlocks + 1UZ && std::ranges::any_of(children, [](const auto& child) { return child->blockName != "first" && child->blockName != "other" && child->blockName.contains("Copy") && isLinked(blockNamed("other"), child.get()); });
                };
                expect(gState->waitUntil(ctx, "the chosen block is placed and linked", [&] { return addedLinked() && undoLabel() == "Undo new block"; })) << fatal;
                expect(eq(gState->flowgraphPage._newBlockSelector.recentTypes.front(), std::string("gr::testing::Copy"))) << "the search shows it first next time";
                pressOnCanvas(ctx, *edited, ImGuiMod_Ctrl | ImGuiKey_Z);
                applyEditedGraph(ctx);
                expect(eq(gState->currentRootBlock().childBlocks.size(), nBlocks)) << "one undo takes the placed block away";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A link end dragged onto a port of its own direction moves there, Ctrl moves every link of an output, and linking float32 to float64 offers the converters at the drop");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadLinkAidsGraph(ctx);
                dragPinToPin(ctx, editor, &blockNamed("source")->_outputPorts.front(), &blockNamed("spare")->_outputPorts.front());
                ctx->Yield(10);
                expect(isLinked(blockNamed("source"), blockNamed("first")) && isLinked(blockNamed("source"), blockNamed("other")) && eq(undoLabel(), std::string("none"))) << "without Ctrl, an output with two links keeps them";

                ctx->KeyDown(ImGuiMod_Ctrl);
                dragPinToPin(ctx, editor, &blockNamed("source")->_outputPorts.front(), &blockNamed("spare")->_outputPorts.front());
                ctx->KeyUp(ImGuiMod_Ctrl);
                expect(gState->waitUntil(ctx, "Ctrl moves both links to the spare source", [] { return isLinked(blockNamed("spare"), blockNamed("first")) && isLinked(blockNamed("spare"), blockNamed("other")) && undoLabel() == "Undo move link"; })) << fatal;
                expect(!isLinked(blockNamed("source"), blockNamed("first")) && !isLinked(blockNamed("source"), blockNamed("other")));

                dragPinToPin(ctx, editor, &blockNamed("after")->_inputPorts.front(), &blockNamed("other")->_inputPorts.front());
                expect(gState->waitUntil(ctx, "after's link moves to other's input, in place of its link", [] { return isLinked(blockNamed("first"), blockNamed("other")) && !isLinked(blockNamed("spare"), blockNamed("other")); })) << fatal;
                expect(!isLinked(blockNamed("first"), blockNamed("after")));

                dragPinToPin(ctx, editor, &blockNamed("first")->_outputPorts.front(), &blockNamed("wide")->_inputPorts.front());
                expect(gState->waitUntil(ctx, "the converter menu opens", [] { return frontmostPopupId() != 0; })) << fatal;
                ctx->SetRef(frontmostPopupId());
                ctx->ItemClick("Convert<float32, float64>");
                ctx->SetRef("//Fit Window");
                const auto throughConverter = [] {
                    const auto& children = gState->currentRootBlock().childBlocks;
                    return std::ranges::any_of(children, [](const auto& child) { return child->blockName.contains("Convert") && isLinked(blockNamed("first"), child.get()) && isLinked(child.get(), blockNamed("wide")); });
                };
                expect(gState->waitUntil(ctx, "first feeds wide through the converter chosen", throughConverter)) << fatal;
                expect(isLinked(blockNamed("first"), blockNamed("other"))) << "beside its link to other";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Alt+drag across a link cuts it as one undo, and a right-click on a link, as a long press on a phone arrives, keeps a peek of its signal");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadLinkAidsGraph(ctx);
                showWholeGraph(ctx, editor);
                const auto [middle, along] = halfwayAlongLinkInto(editor, "after");
                const ImVec2 across        = ImVec2{-along.y, along.x} * ImGui::GetFrameHeight();
                ctx->KeyDown(ImGuiMod_Alt);
                ctx->MouseMoveToPos(middle - across);
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(middle + across);
                ctx->MouseUp(ImGuiMouseButton_Left);
                ctx->KeyUp(ImGuiMod_Alt);
                expect(gState->waitUntil(ctx, "the stroke cuts the link it crosses", [] { return !isLinked(blockNamed("first"), blockNamed("after")) && undoLabel() == "Undo cut"; })) << fatal;
                expect(isLinked(blockNamed("source"), blockNamed("first")) && isLinked(blockNamed("source"), blockNamed("other"))) << "and no other";
                pressOnCanvas(ctx, editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                auto* edited = &applyEditedGraph(ctx);
                expect(isLinked(blockNamed("first"), blockNamed("after"))) << fatal << "one undo brings it back";

                showWholeGraph(ctx, *edited);
                const ImVec2 onLink = halfwayAlongLinkInto(*edited, "other").first;
                ctx->MouseMoveToPos(onLink + ImVec2{0.f, 1.f});
                ctx->Yield(3);
                ctx->MouseMoveToPos(onLink);
                ctx->Yield(3);
                ctx->MouseClick(ImGuiMouseButton_Right);
                expect(gState->waitUntil(ctx, "the right-click keeps a peek of the link's signal", [&] { return edited->_peek.has_value() && edited->_peek->pinned && edited->_peek->portNames == std::vector<std::string>{"out"} && edited->_peek->blockUniqueName == blockNamed("source")->blockUniqueName; })) << fatal;
                expect(ImGui::FindWindowByName("New Block") == nullptr || !ImGui::FindWindowByName("New Block")->Active) << "and opens no block search";
                expect(isLinked(blockNamed("source"), blockNamed("other"))) << "nor changes the link";
                pressOnCanvas(ctx, *edited, ImGuiKey_Escape);
                expect(gState->waitUntil(ctx, "Esc closes it", [&] { return !edited->_peek.has_value(); }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "On a phone, tapping an output and then an input links them");
            t->GuiFunc   = [](ImGuiTestContext* ctx) {
                LookAndFeel::mutableInstance()._isTouchscreenPrimaryPointer = true;
                phoneGuiFunc(ctx);
            };

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restore       = [] { LookAndFeel::mutableInstance().readTouchscreenDevices(); };
                auto&             editor        = loadLinkAidsGraph(ctx);
                ImGuiIO&          io            = ImGui::GetIO();
                const auto        previous      = io.MouseSource;
                gr::on_scope_exit restoreSource = [&io, previous] { io.AddMouseSourceEvent(previous); };
                const auto        tap           = [&](const UiGraphPort* port) { // the test engine resets the touch source on its own mouse events
                    ctx->MouseMoveToPos(pinCentreOnScreen(editor, port));
                    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                    ctx->MouseClick(ImGuiMouseButton_Left);
                    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                    ctx->Yield(3);
                };
                showWholeGraph(ctx, editor);
                tap(&blockNamed("spare")->_outputPorts.front());
                tap(&blockNamed("after")->_inputPorts.front());
                expect(gState->waitUntil(ctx, "the two taps link the ports", [] { return isLinked(blockNamed("spare"), blockNamed("after")) && undoLabel() == "Undo link"; })) << fatal;
                expect(gState->waitUntil(ctx, "in place of the input's old link", [] { return !isLinked(blockNamed("first"), blockNamed("after")); }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "One undo brings back both blocks of a cut, and undoes a paste and a group, while a copy leaves the undo as it was");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kPlacedTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                gState->flowgraphPage.undo.reset();
                auto& model = gState->dashboard->session.graphModel;
                expect(gState->waitUntil(ctx, "the block types are known", [&model] { return !model.knownBlockTypes.empty(); })) << fatal;
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                const auto pressOnSelection = [ctx](FlowgraphEditor& shownEditor, std::initializer_list<const char*> names, ImGuiKeyChord keys) {
                    ctx->MouseMoveToPos(findEmptySpotInFlowgraph(shownEditor));
                    ctx->MouseClick(ImGuiMouseButton_Left);
                    bool addToSelection = false;
                    for (const char* name : names) {
                        selectNode(ctx, shownEditor, blockNamed(name), std::exchange(addToSelection, true));
                    }
                    ctx->KeyPress(keys);
                };

                pressOnSelection(editor, {"other"}, ImGuiMod_Ctrl | ImGuiKey_C);
                expect(gState->waitUntil(ctx, "the clipboard holds the copy", [] { return std::string_view(ImGui::GetClipboardText()).contains("other"); })) << fatal;
                expect(eq(undoLabel(), std::string("none"))) << "a copy changes nothing to undo";

                pressOnSelection(editor, {"first", "other"}, ImGuiMod_Ctrl | ImGuiKey_X);
                expect(gState->waitUntil(ctx, "the cut blocks are gone, and the cut can be undone", [&] { return blockNamed("first") == nullptr && blockNamed("other") == nullptr && undoLabel() == "Undo cut"; })) << fatal;
                pressOnCanvas(ctx, editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                FlowgraphEditor& afterCut = applyEditedGraph(ctx);
                expect(blockNamed("first") != nullptr && blockNamed("other") != nullptr) << fatal << "one undo brings back both";
                expect(isLinked(blockNamed("source"), blockNamed("other")) && isLinked(blockNamed("first"), blockNamed("after"))) << "with their links";

                expect(gState->waitUntil(ctx, "the reloaded graph knows its block types", [] { return !gState->dashboard->session.graphModel.knownBlockTypes.empty(); })) << fatal;
                pressOnSelection(afterCut, {"other"}, ImGuiMod_Ctrl | ImGuiKey_V);
                applyEditedGraph(ctx);
                expect(blockNamed("other 2") != nullptr) << fatal;
                expect(eq(undoLabel(), std::string("Undo paste")));
                pressOnCanvas(ctx, gState->flowgraphPage.currentEditor(), ImGuiMod_Ctrl | ImGuiKey_Z);
                FlowgraphEditor& afterPasteUndone = applyEditedGraph(ctx);
                expect(blockNamed("other 2") == nullptr && blockNamed("other") != nullptr) << "the paste is undone";

                pressOnSelection(afterPasteUndone, {"first", "other"}, ImGuiMod_Ctrl | ImGuiKey_G);
                const bool grouped = gState->waitUntil(ctx, "the blocks are grouped, and the group can be undone", [&] { return blockNamed("first") != nullptr && blockNamed("first")->parentBlock != afterPasteUndone.rootBlock() && undoLabel() == "Undo group"; });
                expect(grouped) << fatal;
                pressOnCanvas(ctx, afterPasteUndone, ImGuiMod_Ctrl | ImGuiKey_Z);
                FlowgraphEditor&    afterGroupUndone = applyEditedGraph(ctx);
                const UiGraphBlock* undoneRoot       = afterGroupUndone.rootBlock();
                expect(undoneRoot != nullptr) << fatal;
                expect(blockNamed("first") != nullptr && blockNamed("first")->parentBlock == undoneRoot) << "the group is undone";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An open loop region duplicated with its frame and a block of it selected comes back once, whole, below the original");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kLoopRegionGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& model = gState->dashboard->session.graphModel;
                model.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::basic::Loop"); })) << fatal;
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor));
                ctx->MouseClick(ImGuiMouseButton_Left);
                selectNode(ctx, editor, blockNamed("region"));
                selectNode(ctx, editor, blockNamed("body"), /*addToSelection*/ true);
                ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_D);
                FlowgraphEditor&    duplicatedIn = applyEditedGraph(ctx);
                const UiGraphBlock* copy         = blockNamed("region 2");
                expect(copy != nullptr && regionHead(*copy) != nullptr) << fatal << "the region comes back with its head";
                expect(std::ranges::contains(copy->childBlocks, std::string("body"), [](const auto& member) { return member->blockName; })) << "and with its body";
                expect(blockNamed("body 2") == nullptr) << "a block inside the selected region is not copied twice";
                const ImRect original   = duplicatedIn.nodeRectInCanvas(*blockNamed("region"));
                const ImRect duplicated = duplicatedIn.nodeRectInCanvas(*copy);
                expect(!original.Overlaps(duplicated) && duplicated.Min.y > original.Min.y) << std::format("the copy's frame ({}, {})-({}, {}) is clear of and below the original's ({}, {})-({}, {})", duplicated.Min.x, duplicated.Min.y, duplicated.Max.x, duplicated.Max.y, original.Min.x, original.Min.y, original.Max.x, original.Max.y);
                captureScreenshot(*ctx, "//Fit Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A region folds into one block from its frame's button without moving other blocks, and opens inline again from its menu after a save and reload");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kLoopRegionGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                const auto isFolded           = [&] { return gr::getProperty<bool>(blockNamed("region")->blockSettings, "ui_constraints", "folded").value_or(false); };
                const auto linksOnRegionPorts = [&] { return std::ranges::count_if(canvasLinks(gState->currentRootBlock()), [&](const CanvasLink& link) { return link.source->ownerBlock == blockNamed("region") || link.sink->ownerBlock == blockNamed("region"); }); };
                expect(!isFolded() && eq(linksOnRegionPorts(), 0)) << fatal << "a region opens inline by default";

                const ImVec2 sourceBefore = editor.nodeRectInCanvas(*blockNamed("source")).Min;
                const ImVec2 afterBefore  = editor.nodeRectInCanvas(*blockNamed("after")).Min;
                const ImRect frame        = editor.nodeRectInCanvas(*blockNamed("region"));
                const ImVec4 nodePadding  = ax::NodeEditor::GetStyle().NodePadding;
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(frame.Min + ImVec2{nodePadding.x + 4.f, nodePadding.y + 6.f}));
                ctx->Yield();
                ctx->MouseClick(ImGuiMouseButton_Left);
                expect(gState->waitUntil(ctx, "the region is folded", isFolded)) << fatal;
                waitForSettledView(ctx, editor);
                expect(editor._editPaneContext.selectedBlock() == nullptr) << "the fold button does not select the region";
                expect(eq(linksOnRegionPorts(), 2)) << "a folded region's links end on its own ports";
                expect(std::ranges::none_of(canvasLinks(gState->currentRootBlock()), [&](const CanvasLink& link) { return link.source->ownerBlock->parentBlock == blockNamed("region") || link.sink->ownerBlock->parentBlock == blockNamed("region"); })) << "no link of its blocks is drawn";
                expect(ImLengthSqr(editor.nodeRectInCanvas(*blockNamed("source")).Min - sourceBefore) < 1.f && ImLengthSqr(editor.nodeRectInCanvas(*blockNamed("after")).Min - afterBefore) < 1.f) << "folding moves no other block";
                captureScreenshot(*ctx, "Fit Window");

                const std::string& grc = gState->dashboard->session.graphModel.localFlowgraphGrc;
                ctx->SetRef("");
                ctx->ItemClick("**/Local - YAML");
                expect(gState->waitUntil(ctx, "the saved graph holds the fold state", [&grc] { return grc.contains("folded: !!bool true"); })) << fatal;
                const std::string saved = grc;
                ctx->ItemClick("**/Local");
                gState->reloadFromYamlString(saved);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the reloaded graph has blocks", [&] { return gState->hasBlocks() && blockNamed("region") != nullptr; });
                waitForSettledView(ctx, editor);
                expect(isFolded()) << fatal << "the region is still folded after a reload";

                clickInBlockContextMenu(ctx, editor, blockNamed("region"), "Open inline");
                ctx->SetRef("");
                expect(gState->waitUntil(ctx, "the region is open again", [&] { return !isFolded(); })) << fatal;
                waitForSettledView(ctx, editor);
                expect(eq(linksOnRegionPorts(), 0)) << "an open region's outside links end on its blocks again";
                expectNoOutsideBlockOnFrame(editor, gState->currentRootBlock(), *blockNamed("region"));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An ordinary group opens in place from its menu, its blocks are linked, dragged, deleted and fed from outside there, and one undo brings each edit back");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto* editor = &loadGroupsToOpen(ctx);
                expect(!isDrawn(*editor, "gain") && !isDrawn(*editor, "inner")) << fatal << "an ordinary group loads as one block";
                openOrFold(ctx, *editor, "filters");
                expect(isDrawn(*editor, "gain") && isDrawn(*editor, "trim") && isDrawn(*editor, "aside")) << fatal << "its blocks stand on the canvas";
                const auto outside = canvasLinks(gState->currentRootBlock());
                expect(std::ranges::any_of(outside, [](const CanvasLink& link) { return link.source->ownerBlock == blockNamed("source") && link.sink->ownerBlock == blockNamed("gain"); })) << "a link from outside ends on the block";
                expectNoOutsideBlockOnFrame(*editor, gState->currentRootBlock(), *blockNamed("filters"));
                UiGraphBlock& filters = *gState->dashboard->session.graphModel.recursiveFindBlockByName("filters").block;
                editor->moveMembers(filters, ImVec2{0.f, -400.f}); // the topmost of the canvas
                ctx->Yield(2);
                expect(lt(editor->nodeRectInCanvas(*blockNamed("control")).Max.y, editor->nodeRectInCanvas(filters).Min.y)) << "the strip of controls stands above an open group's title";
                editor->moveMembers(filters, ImVec2{0.f, 400.f});
                ctx->Yield(2);
                captureScreenshot(*ctx, "//Fit Window");

                dragPinToPin(ctx, *editor, &blockNamed("trim")->_outputPorts.front(), &blockNamed("aside")->_inputPorts.front());
                expect(gState->waitUntil(ctx, "two blocks of the group are linked", [] { return isLinked(blockNamed("trim"), blockNamed("aside")) && undoLabel() == "Undo link"; })) << fatal;
                pressOnCanvas(ctx, *editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                editor = &applyEditedGraph(ctx);
                expect(!isLinked(blockNamed("trim"), blockNamed("aside")) && isDrawn(*editor, "gain")) << fatal << "one undo takes the link away, and the group is still open";

                dragPinToPin(ctx, *editor, &blockNamed("spare")->_outputPorts.front(), &blockNamed("gain")->_inputPorts.front());
                expect(gState->waitUntil(ctx, "the spare source feeds the group's port in place of the source", [] { return isLinked(blockNamed("spare"), blockNamed("filters")) && !isLinked(blockNamed("source"), blockNamed("filters")); })) << fatal;
                expect(samplesKeepArriving(ctx, "after")) << "samples run through the open group";

                const auto refused = editor->linkCheckOf(blockNamed("body")->_outputPorts.front(), blockNamed("aside")->_inputPorts.front());
                expect(!refused.has_value() && refused.error().contains("is no port of 'filters' yet")) << "a region's block takes no link to a port the group does not export";
                dragPinToPin(ctx, *editor, &blockNamed("body")->_outputPorts.front(), &blockNamed("gain")->_inputPorts.front());
                editor = &applyEditedGraph(ctx);
                expect(isLinked(blockNamed("region"), blockNamed("filters")) && !isLinked(blockNamed("spare"), blockNamed("filters")) && isDrawn(*editor, "gain")) << fatal << "it takes one to a port the group exports, in place of the older link";
                pressOnCanvas(ctx, *editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                editor = &applyEditedGraph(ctx);

                const auto isFaded = [&editor](std::string_view name) { return editor->makeGraphDrawContext({}, {}).isFilteredOut(*blockNamed(name)); };
                showWholeGraph(ctx, *editor);
                ctx->MouseMoveToPos(nodeCentreOnScreen(*editor, blockNamed("aside")));
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(ImGui::GetMousePos() + ImVec2{0.f, 40.f});
                expect(gState->waitUntil(ctx, "the blocks outside fade while one is dragged in its group", [&isFaded] { return isFaded("source") && isFaded("after") && !isFaded("gain"); }));
                const ImVec2 asideWas = editor->nodeRectInCanvas(*blockNamed("aside")).Min;
                ctx->MouseMoveToPos(nodeCentreOnScreen(*editor, blockNamed("source")));
                ctx->MouseUp(ImGuiMouseButton_Left);
                ctx->Yield(2);
                expect(editor->nodeRectInCanvas(*blockNamed("aside")).Min != asideWas) << fatal << "the block follows the drag";
                expect(!isFaded("source") && blockNamed("aside")->parentBlock == blockNamed("filters")) << "dropped far outside, it stays in its group";

                showWholeGraph(ctx, *editor);
                const std::size_t nMembers = blockNamed("filters")->childBlocks.size();
                ctx->MouseMoveToPos(nodeCentreOnScreen(*editor, blockNamed("spare")));
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(nodeCentreOnScreen(*editor, blockNamed("trim")) + ImVec2{0.f, 60.f});
                ctx->MouseUp(ImGuiMouseButton_Left);
                ctx->Yield(10);
                expect(blockNamed("spare")->parentBlock == &gState->currentRootBlock() && eq(blockNamed("filters")->childBlocks.size(), nMembers)) << "a block dropped on the frame stays outside";

                clickInBlockContextMenu(ctx, *editor, blockNamed("aside"), "Delete this block");
                expect(gState->waitUntil(ctx, "the block leaves the group", [] { return blockNamed("aside") == nullptr && undoLabel() == "Undo delete"; })) << fatal;
                openOrFold(ctx, *editor, "filters");
                expect(!isDrawn(*editor, "gain")) << "folded, the group is one block again";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A link across an open group's frame exports the port it needs, in place of an older link, and one undo takes both away");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto* editor = &loadGroupsToOpen(ctx);
                openOrFold(ctx, *editor, "filters");
                const auto nPorts = [] { return blockNamed("filters")->_inputPorts.size() + blockNamed("filters")->_outputPorts.size(); };
                for (const auto& [from, to] : {std::pair{"source", "aside"}, std::pair{"source", "trim"}, std::pair{"aside", "after"}}) { // onto a free input, onto one fed inside the group, out of the group
                    dragPinToPin(ctx, *editor, &blockNamed(from)->_outputPorts.front(), &blockNamed(to)->_inputPorts.front());
                    const auto isDrawnLinked = [from, to] { return std::ranges::any_of(canvasLinks(gState->currentRootBlock()), [&](const CanvasLink& link) { return link.source->ownerBlock->blockName == from && link.sink->ownerBlock->blockName == to; }); };
                    expect(gState->waitUntil(ctx, "the group exports the port and is linked by it", [&] { return isDrawnLinked() && nPorts() == 3UZ; })) << from << to << fatal;
                    expect(eq(isLinked(blockNamed("gain"), blockNamed("trim")), std::string_view(to) != "trim")) << "a block takes one link: the older one inside the group goes";
                    pressOnCanvas(ctx, *editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                    editor = &applyEditedGraph(ctx);
                    expect(!isDrawnLinked() && eq(nPorts(), 2UZ) && isLinked(blockNamed("gain"), blockNamed("trim")) && isLinked(blockNamed("filters"), blockNamed("after"))) << from << to << fatal << "one undo takes the link and the export away";
                }

                showWholeGraph(ctx, *editor);
                const std::size_t nBlocks = gState->currentRootBlock().childBlocks.size();
                dragPinToPos(ctx, *editor, &blockNamed("gain")->_inputPorts.front(), .5f * (nodeCentreOnScreen(*editor, blockNamed("source")) + nodeCentreOnScreen(*editor, blockNamed("apart"))));
                expect(gState->waitUntil(ctx, "the block search opens", [] { return ImGui::FindWindowByName("New Block") != nullptr && ImGui::FindWindowByName("New Block")->Active; })) << fatal;
                chooseInBlockSelector(ctx, "gr::basic::SignalGenerator", "<float32>");
                const auto feedsGroup = [](const auto& block) { return block->blockName.contains("SignalGenerator") && isLinked(block.get(), blockNamed("filters")); };
                expect(gState->waitUntil(ctx, "a block added at an exported port stands outside and feeds the group in place of the source", [&] { return std::ranges::any_of(gState->currentRootBlock().childBlocks, feedsGroup) && !isLinked(blockNamed("source"), blockNamed("filters")); })) << fatal;
                expect(eq(gState->currentRootBlock().childBlocks.size(), nBlocks + 1UZ) && eq(nPorts(), 2UZ));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An open group with a scheduler of its own shows its blocks and takes their settings, but refuses to change its links and blocks");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGroupsToOpen(ctx);
                openOrFold(ctx, editor, "apart");
                expect(isDrawn(editor, "inner") && isDrawn(editor, "innerSink") && isLinked(blockNamed("inner"), blockNamed("innerSink"))) << fatal;

                ImGui::notifications.clear();
                clickInBlockContextMenu(ctx, editor, blockNamed("innerSink"), "Delete this block");
                expect(gState->waitUntil(ctx, "the delete is refused with a reason", [] { return isWarned("'apart' runs on its own"); })) << fatal;
                ctx->Yield(10);
                expect(blockNamed("innerSink") != nullptr && eq(undoLabel(), std::string("none")));
                const auto linkInside = editor.linkCheckOf(blockNamed("inner")->_outputPorts.front(), blockNamed("innerSink")->_inputPorts.front());
                expect(!linkInside.has_value() && linkInside.error().contains("'apart' runs on its own")) << "a link inside is refused with the same reason";

                UiGraphBlock* inner = blockNamed("inner")->parentBlock->findBlockByUniqueName(blockNamed("inner")->blockUniqueName);
                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, inner));
                ctx->MouseClick(ImGuiMouseButton_Left);
                expect(gState->waitUntil(ctx, "a click on its block opens the block's settings", [&editor, inner] { return editor._editPaneContext.selectedBlock() == inner; }));
                inner->setSetting("amplitude", 3.f);
                expect(gState->waitUntil(ctx, "a setting arrives", [] { return gr::getProperty<float>(blockNamed("inner")->blockSettings, "amplitude").value_or(0.f) == 3.f; }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "On a phone, a tap on a region's fold button folds it and a long-press opens it inline again");
            t->GuiFunc   = phoneGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kLoopRegionGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                ImGuiIO&          io       = ImGui::GetIO();
                const auto        previous = io.MouseSource;
                gr::on_scope_exit restore  = [&io, previous] { io.AddMouseSourceEvent(previous); };
                UiGraphBlock*     region   = gState->dashboard->session.graphModel.recursiveFindBlockByName("region").block;
                const auto        isFolded = [&] { return gr::getProperty<bool>(region->blockSettings, "ui_constraints", "folded").value_or(false); };

                const ImRect frame       = editor.nodeRectInCanvas(*region);
                const ImVec4 nodePadding = ax::NodeEditor::GetStyle().NodePadding;
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(frame.Min + ImVec2{nodePadding.x + 4.f, nodePadding.y + 6.f}));
                io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                ctx->MouseClick(ImGuiMouseButton_Left);
                expect(gState->waitUntil(ctx, "a tap on the fold button folds the region", isFolded)) << fatal;
                waitForSettledView(ctx, editor);
                captureScreenshot(*ctx, "//Test Window");

                io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                clickInBlockContextMenu(ctx, editor, region, "Open inline"); // a long-press arrives as a right click
                expect(gState->waitUntil(ctx, "the long-press menu opens the region inline", [&] { return !isFolded(); })) << fatal;
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A case region shows one lane per branch, holding the blocks between the head's out and next ports of that branch");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(R"(blocks:
  - id: "gr::basic::SignalGenerator<float32>"
    parameters:
      name: "values"
  - id: "gr::basic::SignalGenerator<uint32>"
    parameters:
      name: "selector"
      signal_type: "Const"
  - id: "SUBGRAPH"
    parameters:
      name: "switch"
      compute_domain: "host"
    scheduler:
      id: "gr::DeviceGroup"
    graph:
      blocks:
        - id: "gr::basic::Case<float32>"
          parameters:
            name: "case"
            out: !!uint32 2
        - id: "gr::testing::Copy<float32>"
          parameters:
            name: "first"
        - id: "gr::testing::Copy<float32>"
          parameters:
            name: "secondA"
        - id: "gr::testing::Copy<float32>"
          parameters:
            name: "secondB"
      connections:
        - [case, "out#0", first, in]
        - [first, out, case, "next#0"]
        - [case, "out#1", secondA, in]
        - [secondA, out, secondB, in]
        - [secondB, out, case, "next#1"]
      exported_ports:
        - [case, INPUT, in, in]
        - [case, INPUT, select, select]
        - [case, OUTPUT, result, result]
  - id: "gr::testing::Copy<float32>"
    parameters:
      name: "after"
connections:
  - [values, out, switch, in]
  - [selector, out, switch, select]
  - [switch, result, after, in]
)");
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                waitForSettledView(ctx, gState->flowgraphPage.currentEditor());
                const UiGraphBlock& root   = gState->currentRootBlock();
                const auto          region = std::ranges::find(root.childBlocks, std::string("switch"), [](const auto& child) { return child->blockName; });
                expect(region != root.childBlocks.end()) << fatal;
                const auto namesOf  = [](const std::vector<const UiGraphBlock*>& branch) { return branch | std::views::transform([](const UiGraphBlock* member) { return member->blockName; }) | std::ranges::to<std::vector>(); };
                const auto branches = branchesOf(**region) | std::views::transform(namesOf) | std::ranges::to<std::vector>();
                expect(branches == std::vector<std::vector<std::string>>{{"first"}, {"secondA", "secondB"}}) << fatal << "each lane holds its branch's blocks in signal order";
                auto&        editor   = gState->flowgraphPage.currentEditor();
                const auto   rectOf   = [&](std::string_view name) { return editor.nodeRectInCanvas(**std::ranges::find(region->get()->childBlocks, name, [](const auto& member) { return std::string_view(member->blockName); })); };
                const ImRect first    = rectOf("first");
                const ImRect secondA  = rectOf("secondA");
                const ImRect secondB  = rectOf("secondB");
                const ImRect caseHead = rectOf("case");
                expect(std::abs(secondA.Min.y - secondB.Min.y) < 1.f && secondA.Max.x < secondB.Min.x) << "a branch's blocks sit in one row, in signal order";
                expect(first.Max.y < secondA.Min.y && secondA.Min.y - first.Max.y < 3.f * ImGui::GetFontSize()) << std::format("the second branch's row follows the first one's closely, with room for its tab: {} px, font {} px", secondA.Min.y - first.Max.y, ImGui::GetFontSize());
                expect(caseHead.Max.x < first.Min.x && caseHead.Max.x < secondA.Min.x) << "the head sits left of its branches";
                expectNoOutsideBlockOnFrame(editor, root, **region);
                captureScreenshot(*ctx, "Fit Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A loop's body is edited on the canvas: a block dropped on its link joins it, a nudge keeps it there, a drag out of the frame takes it out and rejoins the chain, a delete rejoins it and Ctrl+Z restores it, and a link out of the body is exported");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kEditableRegionsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                gState->flowgraphPage.undo.reset();
                FlowgraphEditor* editor = &gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, *editor);
                const auto dragNodeTo = [ctx, &editor](const char* name, ImVec2 targetOnScreen) {
                    ctx->MouseMoveToPos(nodeCentreOnScreen(*editor, blockNamed(name)));
                    ctx->MouseDown(ImGuiMouseButton_Left);
                    ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                    ctx->MouseMoveToPos(targetOnScreen);
                    ctx->MouseUp(ImGuiMouseButton_Left);
                    ctx->Yield(2);
                };
                const auto isMemberOfRegion = [](const char* name) { return blockNamed(name)->parentBlock == blockNamed("region"); };

                const ImRect aInCanvas    = editor->nodeRectInCanvas(*blockNamed("a"));
                const float  aHeight      = ax::NodeEditor::CanvasToScreen(aInCanvas.Max).y - ax::NodeEditor::CanvasToScreen(aInCanvas.Min).y;
                const ImVec2 betweenAandB = (nodeCentreOnScreen(*editor, blockNamed("a")) + nodeCentreOnScreen(*editor, blockNamed("b"))) * 0.5f - ImVec2{0.f, .3f * aHeight}; // off the link's line
                dragNodeTo("spare", betweenAandB);
                editor = &applyEditedGraph(ctx);
                expect(isMemberOfRegion("spare")) << fatal << "the block dropped on the link joins the loop";
                expect(isLinked(blockNamed("a"), blockNamed("spare")) && isLinked(blockNamed("spare"), blockNamed("b"))) << "between the blocks of the link it was dropped on";
                expect(gState->flowgraphPage.undo.has_value() && gState->flowgraphPage.undo->label == "Undo move in");

                dragNodeTo("spare", nodeCentreOnScreen(*editor, blockNamed("spare")) + ImVec2{6.f, 4.f});
                ctx->Yield(10);
                expect(!gState->graphToApply.has_value() && isMemberOfRegion("spare")) << "a nudge inside the frame keeps the block in the loop";

                const ImRect frame = editor->nodeRectInCanvas(*blockNamed("region"));
                dragNodeTo("spare", ax::NodeEditor::CanvasToScreen(ImVec2{frame.GetCenter().x, frame.Max.y + frame.GetHeight()}));
                editor = &applyEditedGraph(ctx);
                expect(!isMemberOfRegion("spare")) << fatal << "dragged clearly out of its frame, the block leaves the loop";
                expect(isLinked(blockNamed("a"), blockNamed("b"))) << "and its neighbours are linked again";

                clickInBlockContextMenu(ctx, *editor, blockNamed("a"), "Delete this block");
                editor = &applyEditedGraph(ctx);
                expect(blockNamed("a") == nullptr && isLinked(blockNamed("loop"), blockNamed("b"))) << fatal << "the head feeds b in place of the deleted block";
                pressOnCanvas(ctx, *editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                editor = &applyEditedGraph(ctx);
                expect(blockNamed("a") != nullptr && isLinked(blockNamed("loop"), blockNamed("a")) && isLinked(blockNamed("a"), blockNamed("b"))) << "Ctrl+Z brings the block back into the chain";

                dragPinToPin(ctx, *editor, &blockNamed("b")->_outputPorts.front(), &blockNamed("spare")->_inputPorts.front());
                editor = &applyEditedGraph(ctx);
                expect(isLinked(blockNamed("region"), blockNamed("spare"))) << "a link out of the body runs through a port of the region";
                expect(blockNamed("region")->exportedOutputPorts.contains(blockNamed("b")->blockUniqueName)) << "which exports b's output";

                dragPinToPin(ctx, *editor, &blockNamed("loop")->_outputPorts.front(), &blockNamed("spare")->_inputPorts.front());
                ctx->Yield(10);
                expect(!gState->graphToApply.has_value()) << "a head's port does not link out of its region";

                clickInBlockContextMenu(ctx, *editor, blockNamed("a"), "Cut (Ctrl+X)");
                editor = &applyEditedGraph(ctx);
                expect(blockNamed("a") == nullptr && isLinked(blockNamed("loop"), blockNamed("b"))) << fatal << "a cut rejoins the chain as a delete does";
                const auto clipboard = gr::pmt::yaml::deserialize(ImGui::GetClipboardText());
                expect(clipboard.has_value() && clipboard->value_or<gr::Tensor<gr::pmt::Value>>("blocks", {}).size() == 1UZ) << std::format("and leaves the block on the clipboard: {}", ImGui::GetClipboardText());
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "On a phone, a block moves into an open loop and out again from its menu");
            t->GuiFunc   = [](ImGuiTestContext* ctx) {
                LookAndFeel::mutableInstance()._isTouchscreenPrimaryPointer = true;
                phoneGuiFunc(ctx);
            };

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restore = [] { LookAndFeel::mutableInstance().readTouchscreenDevices(); };
                gState->reloadFromYamlString(std::string(kEditableRegionsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphEditor* editor = &gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, *editor);

                clickInBlockContextMenu(ctx, *editor, blockNamed("spare"), "Move into region");
                editor = &applyEditedGraph(ctx);
                expect(blockNamed("spare")->parentBlock == blockNamed("region")) << fatal << "the block joins the loop";
                expect(isLinked(blockNamed("b"), blockNamed("spare")) && isLinked(blockNamed("spare"), blockNamed("loop"))) << "on its return link";

                clickInBlockContextMenu(ctx, *editor, blockNamed("spare"), "Move out of the region");
                editor = &applyEditedGraph(ctx);
                expect(blockNamed("spare")->parentBlock != blockNamed("region")) << "and leaves it again";
                expect(isLinked(blockNamed("b"), blockNamed("loop"))) << "the return link joined again";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An Alt+drag stroke across one comb tooth of a bus cuts all three of its links, and one undo brings them back");
            t->GuiFunc   = fitGuiFunc;
            t->TestFunc  = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kBusGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                gState->flowgraphPage.undo.reset();
                FlowgraphEditor& editor      = gState->flowgraphPage.currentEditor();
                const auto       nSplitLinks = [] { return std::ranges::count_if(gState->currentRootBlock().childEdges, [](const UiGraphEdge& edge) { return edge.edgeSourcePort->ownerBlock->blockName == "split"; }); };
                const auto       busTooth    = [&editor]() -> std::optional<std::pair<ImVec2, ImVec2>> { // the lowest, from its port into the joint
                    std::optional<std::pair<ImVec2, ImVec2>> lowest;
                    for (const UiGraphEdge* edge : editor._busPortsOfLink | std::views::keys | std::views::filter([](const UiGraphEdge* edge) { return edge->edgeSourcePort->ownerBlock->blockName == "split"; })) {
                        if (const auto path = editor._linkPaths.find(edge); path != editor._linkPaths.end() && path->second.size() >= 2UZ && (!lowest || path->second[0].y > lowest->first.y)) {
                            lowest = std::pair{path->second[0], path->second[1]};
                        }
                    }
                    return lowest;
                };
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                editor.fitIntoView(*editor.rootBlock());
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                expect(gState->waitUntil(ctx, "split's three links run as one bus", [&] { return busTooth().has_value(); })) << fatal;
                editor.makeCurrent();
                const auto [port, joint] = *busTooth();
                const ImVec2 middle      = .5f * (port + joint);
                ctx->KeyDown(ImGuiMod_Alt);
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(ImVec2{joint.x + 2.f * std::abs(joint.x - port.x), middle.y})); // beside the block, from the joint's side: across this tooth only
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(ImVec2{port.x + .25f * std::abs(joint.x - port.x), middle.y}));
                ctx->MouseUp(ImGuiMouseButton_Left);
                ctx->KeyUp(ImGuiMod_Alt);
                expect(gState->waitUntil(ctx, "the stroke across one tooth cuts the bus's three links", [&] { return nSplitLinks() == 0 && undoLabel() == "Undo cut"; })) << fatal;
                pressOnCanvas(ctx, editor, ImGuiMod_Ctrl | ImGuiKey_Z);
                applyEditedGraph(ctx);
                expect(eq(nSplitLinks(), 3)) << "one undo brings all three back";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Links into one block draw as a bus only from outputs of one value type that share a name start or a port list");
            t->GuiFunc   = fitGuiFunc;
            t->TestFunc  = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kUnlikeOutputsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphEditor& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                editor.fitIntoView(*editor.rootBlock()); // a stored layout is shown as placed
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                const auto links = canvasLinks(gState->currentRootBlock());
                expect(gState->waitUntil(ctx, "the links are routed", [&] { return editor._routedLinks && editor._routedLinks->routes.size() == links.size() && !editor._routedLinks->buses.empty(); })) << fatal;
                const auto names = editor._routedLinks->buses | std::views::transform([&](const FlowgraphEditor::LinkBus& bus) { return bus.links | std::views::transform([&](std::size_t index) { return links[index].source->portName; }) | std::ranges::to<std::set>(); }) | std::ranges::to<std::set>();
                expect(names == std::set{std::set<std::string>{"bandHigh", "bandLow", "bandMiddle"}, std::set<std::string>{"p#0", "p#1", "p#2"}}) << std::format("not level, bandCounts of another type, or q#0: {}", names);
                captureScreenshot(*ctx, "//Fit Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Links from three outputs of one block draw as one bus marked 3, into one block always and to several blocks while they run together, the mark draws them apart and together again and the graph keeps that, and one output feeding three inputs stays plain links");
            t->GuiFunc   = fitGuiFunc;
            t->TestFunc  = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kBusGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphEditor& editor     = gState->flowgraphPage.currentEditor();
                const auto       blockNamed = [](std::string_view name) {
                    const auto found = std::ranges::find_if(gState->blocks(), [name](const auto& block) { return block->blockName == name; });
                    return found == gState->blocks().end() ? nullptr : found->get();
                };
                const auto busFrom = [&](std::string_view name) -> const FlowgraphEditor::LinkBus* {
                    const auto links = canvasLinks(gState->currentRootBlock());
                    if (!editor._routedLinks || editor._routedLinks->routes.size() != links.size()) {
                        return nullptr;
                    }
                    const auto found = std::ranges::find_if(editor._routedLinks->buses, [&](const FlowgraphEditor::LinkBus& bus) { return links[bus.links.front()].source->ownerBlock->blockName == name; });
                    return found == editor._routedLinks->buses.end() ? nullptr : &*found;
                };
                const auto isMerged = [&] { return busFrom("split") != nullptr && !busFrom("split")->isExpanded; };
                const auto splitBus = [&]() -> const FlowgraphEditor::LinkBus& { // routed anew once the links or blocks change
                    const FlowgraphEditor::LinkBus* bus = nullptr;
                    gState->waitUntil(ctx, "split's links are routed", [&] { return (bus = busFrom("split")) != nullptr; });
                    if (bus == nullptr) {
                        throw std::runtime_error("split's links run as no bus");
                    }
                    return *bus;
                };
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                editor.fitIntoView(*editor.rootBlock()); // a stored layout is shown as placed
                ctx->Yield(2);
                waitForSettledView(ctx, editor);
                expect(gState->waitUntil(ctx, "split's three links run as one bus", isMerged)) << fatal;
                expect(eq(busFrom("split")->signalCount, 3UZ)) << "of three signals";
                expect(ge(busFrom("split")->trunk.size(), 2UZ)) << "with a trunk drawn from the joint";
                expect(busFrom("fan") == nullptr) << "one output's fan-out is one signal, no bus";
                expect(busFrom("spread") == nullptr) << "links drawn straight to three far blocks share no run, no bus";
                expect(busFrom("mix") != nullptr && busFrom("mix")->links.size() == 3UZ) << "of four links, the three into one block are a bus and the one leaving early is not";
                captureScreenshot(*ctx, "//Fit Window");
                {
                    LookAndFeel::Flowgraph& flowgraph = LookAndFeel::mutableInstance().flowgraph;
                    gr::on_scope_exit       restore   = [&flowgraph, style = flowgraph.linkStyle] { flowgraph.linkStyle = style; };
                    flowgraph.linkStyle               = LinkStyle::Angled;
                    expect(gState->waitUntil(ctx, "angled links to three far blocks run together as one bus", [&] { return busFrom("spread") != nullptr && busFrom("spread")->trunk.size() >= 2UZ; }));
                    captureScreenshot(*ctx, "//Fit Window");
                }

                const auto clickMark = [&] {
                    const ImVec2 mark = splitBus().mark;
                    editor.makeCurrent();
                    ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(mark));
                    ctx->MouseClick(ImGuiMouseButton_Left);
                };
                clickMark();
                expect(gState->waitUntil(ctx, "a click on the mark draws the links apart, a mark left at the source", [&] { return busFrom("split") != nullptr && busFrom("split")->isExpanded; }));
                clickMark();
                expect(gState->waitUntil(ctx, "a second click merges them again", isMerged));

                const auto splitLinks = gState->currentRootBlock().childEdges | std::views::filter([](const UiGraphEdge& edge) { return edge.edgeSourcePort->ownerBlock->blockName == "split"; }) | std::views::transform([](const UiGraphEdge& edge) { return ax::NodeEditor::LinkId(&edge); }) | std::ranges::to<std::vector>();
                expect(eq(splitLinks.size(), 3UZ)) << fatal;
                editor.makeCurrent();
                ax::NodeEditor::SelectLink(splitLinks.front(), false);
                expect(gState->waitUntil(ctx, "selecting one link of the bus selects all three", [&] {
                    editor.makeCurrent();
                    return std::ranges::all_of(splitLinks, [](ax::NodeEditor::LinkId link) { return ax::NodeEditor::IsLinkSelected(link); });
                }));
                editor.makeCurrent();
                ax::NodeEditor::ClearSelection();

                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor)); // the canvas takes keys only once clicked
                ctx->MouseClick(ImGuiMouseButton_Left);
                const ImVec2 trunkEnd = splitBus().trunk.back();
                editor.makeCurrent();
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(trunkEnd - ImVec2{2.f, 0.f}));
                ctx->KeyDown(ImGuiKey_Space);
                expect(gState->waitUntil(ctx, "holding Space over the bus peeks its three signals, each in a plot of its own", [&] { return editor._peek.has_value() && editor._peek->portNames.size() == 3UZ && peekReceivesEverySignal(editor, 3UZ); }));
                ctx->Yield(3);
                captureScreenshot(*ctx, "//Fit Window");
                ctx->KeyUp(ImGuiKey_Space);
                expect(gState->waitUntil(ctx, "released, the bus peek closes", [&] { return !editor._peek.has_value(); }));

                clickMark();
                expect(gState->waitUntil(ctx, "drawn apart before saving", [&] { return busFrom("split") != nullptr && busFrom("split")->isExpanded; })) << fatal;
                const std::string& grc = gState->dashboard->session.graphModel.localFlowgraphGrc;
                ctx->SetRef("");
                ctx->ItemClick("**/Local - YAML");
                expect(gState->waitUntil(ctx, "the saved graph holds the expanded links", [&grc] { return grc.contains("links_expanded: !!bool true"); })) << fatal;
                const std::string saved = grc;
                ctx->ItemClick("**/Local");
                gState->reloadFromYamlString(saved);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the reloaded graph has blocks", [&] { return gState->hasBlocks() && blockNamed("split") != nullptr; });
                waitForSettledView(ctx, editor);
                expect(gState->waitUntil(ctx, "split's links are still drawn apart after a reload", [&] { return busFrom("split") != nullptr && busFrom("split")->isExpanded; }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Holding Space over a group peeks into it without selecting or changing anything, Shift keeps the loupe until Esc, and a click inside enters the group");
            t->GuiFunc   = fitGuiFunc;
            t->TestFunc  = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kGroupToPeekGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphEditor& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor)); // after a reload, the test's canvas takes keys only once clicked
                ctx->MouseClick(ImGuiMouseButton_Left);
                const std::vector<std::string> selectedBefore = editor.selectedBlockUniqueNames();
                const gr::property_map         settingsBefore = blockNamed("filters")->blockSettings;

                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, blockNamed("filters")));
                ctx->KeyDown(ImGuiKey_Space);
                expect(gState->waitUntil(ctx, "holding Space opens the loupe", [&] { return editor._peek.has_value() && editor._peek->blockUniqueName == blockNamed("filters")->blockUniqueName && !editor._peek->pinned; })) << fatal;
                ctx->Yield(3);
                captureScreenshot(*ctx, "//Fit Window");
                expect(ctx->ItemExists("//##peek loupe/##peek interior")) << "the loupe shows the interior";
                ctx->KeyUp(ImGuiKey_Space);
                expect(gState->waitUntil(ctx, "releasing Space closes it", [&] { return !editor._peek.has_value(); }));
                expect(editor.selectedBlockUniqueNames() == selectedBefore) << "peeking selects nothing";
                expect(blockNamed("filters")->blockSettings == settingsBefore && !editor._pendingFlowgraphEdit.has_value()) << "and changes nothing";

                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, blockNamed("filters")));
                ctx->KeyDown(ImGuiMod_Shift);
                ctx->KeyPress(ImGuiKey_Space);
                ctx->KeyUp(ImGuiMod_Shift);
                expect(gState->waitUntil(ctx, "Shift-Space keeps the loupe", [&] { return editor._peek.has_value() && editor._peek->pinned; })) << fatal;
                ctx->KeyPress(ImGuiKey_Escape);
                expect(gState->waitUntil(ctx, "Esc closes it", [&] { return !editor._peek.has_value(); }));
                expect(eq(gState->flowgraphPage.editorCount(), 1UZ)) << "before anything else Esc does";

                clickInBlockContextMenu(ctx, editor, blockNamed("filters"), "Peek (hold Space)");
                expect(gState->waitUntil(ctx, "the menu keeps the loupe open", [&] { return editor._peek.has_value() && editor._peek->pinned; })) << fatal;
                ctx->Yield(2);
                ctx->ItemClick("//##peek loupe/##peek interior");
                expect(gState->waitUntil(ctx, "a click inside enters the group", [] { return gState->flowgraphPage.editorCount() == 2UZ; }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Inside a group whose signal is previewed, the frame names the blocks linked outside, not the preview's hidden sink");
            t->GuiFunc   = fitGuiFunc;
            t->TestFunc  = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kGroupsInGroupGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphPage& page  = gState->flowgraphPage;
                UiGraphModel&  model = gState->dashboard->session.graphModel;
                waitForSettledView(ctx, page.currentEditor());
                page.currentEditor().graphPreviews->select(model, blockNamed("two")->blockUniqueName, std::chrono::steady_clock::now());
                const auto feedsHiddenSink = [](const UiGraphEdge& edge) { return edge.edgeSourcePort->ownerBlock->blockName == "two" && edge.edgeDestinationPort->ownerBlock->isHidden(); };
                expect(gState->waitUntil(ctx, "the group feeds the preview's sink", [&] { return std::ranges::any_of(gState->currentRootBlock().childEdges, feedsHiddenSink); })) << fatal;

                UiGraphBlock* group = model.recursiveFindBlockByName("two").block;
                page.pushEditor(group->blockUniqueName, model, group);
                ctx->Yield(2);
                const auto labels = page.currentEditor().portsOnFrame() | std::views::transform(&FlowgraphEditor::PortOnFrame::label) | std::ranges::to<std::vector>();
                expect(std::ranges::any_of(labels, [](const std::string& label) { return label.ends_with(" · to after"); })) << std::format("{}", labels);
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Holding Space over a block shows its signal through a hidden sink that goes on release, Shift-Space over a link keeps that one signal until Esc, and neither changes the graph or its undo");
            t->GuiFunc   = fitGuiFunc;
            t->TestFunc  = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kPlacedTwoChainsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphEditor& editor = gState->flowgraphPage.currentEditor();
                UiGraphModel&    model  = gState->dashboard->session.graphModel;
                waitForSettledView(ctx, editor);
                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor)); // after a reload, the test's canvas takes keys only once clicked
                ctx->MouseClick(ImGuiMouseButton_Left);
                const bool hadUndo       = editor.undo->has_value();
                const auto previewBlocks = [&model] { return gatherAllGraphPreviewBlocks(model); };
                const auto showsSignal   = [&](std::span<const std::string> portNames) {
                    const auto& peeks = editor.graphPreviews->peeks;
                    return peeks.size() == 1UZ && peeks.front() && peeks.front()->chart != nullptr && std::ranges::equal(peeks.front()->portNames, portNames);
                };
                const auto everySinkHasSamples = [&editor](std::size_t nSignals) { return peekReceivesEverySignal(editor, nSignals); };

                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, blockNamed("source")));
                ctx->KeyDown(ImGuiKey_Space);
                expect(gState->waitUntil(ctx, "holding Space over a block shows its signal", [&] { return editor._peek.has_value() && showsSignal({}); })) << fatal;
                expect(!previewBlocks().empty() && std::ranges::all_of(previewBlocks(), &UiGraphBlock::isHidden)) << "through a hidden sink, left out of a saved graph";
                expect(gState->waitUntil(ctx, "samples of the block's signal arrive in the loupe", [&] { return everySinkHasSamples(1UZ); }));
                ctx->Yield(3);
                captureScreenshot(*ctx, "//Fit Window");
                ctx->KeyUp(ImGuiKey_Space);
                expect(gState->waitUntil(ctx, "releasing Space closes the peek and removes its sink", [&] { return !editor._peek.has_value() && editor.graphPreviews->peeks.empty() && previewBlocks().empty(); }));

                const auto link = std::ranges::find_if(gState->currentRootBlock().childEdges, [](const UiGraphEdge& edge) { return edge.edgeSourcePort->ownerBlock->blockName == "source" && edge.edgeDestinationPort->ownerBlock->blockName == "first"; });
                expect(link != gState->currentRootBlock().childEdges.end() && editor._linkPaths.contains(std::addressof(*link))) << fatal;
                const std::vector<ImVec2>& path   = editor._linkPaths.at(std::addressof(*link));
                const std::size_t          middle = path.size() / 2UZ;
                editor.makeCurrent();
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(.5f * (path[middle - 1UZ] + path[middle])));
                ctx->KeyDown(ImGuiMod_Shift);
                ctx->KeyPress(ImGuiKey_Space);
                ctx->KeyUp(ImGuiMod_Shift);
                const std::vector<std::string> outPort{"out"};
                expect(gState->waitUntil(ctx, "Shift-Space over a link keeps a peek of its one signal", [&] { return editor._peek.has_value() && editor._peek->pinned && showsSignal(outPort); })) << fatal;
                expect(gState->waitUntil(ctx, "and its samples arrive", [&] { return everySinkHasSamples(1UZ); }));
                ctx->Yield(3);
                captureScreenshot(*ctx, "//Fit Window");
                ctx->KeyPress(ImGuiKey_Escape);
                expect(gState->waitUntil(ctx, "Esc closes it and removes its sink", [&] { return !editor._peek.has_value() && previewBlocks().empty(); }));
                expect(editor.undo->has_value() == hadUndo && !editor._pendingFlowgraphEdit.has_value()) << "peeking leaves the undo as it was";

                {
                    gr::on_scope_exit restore   = [previous = gAppState.graphPreviewStyle] { gAppState.graphPreviewStyle = previous; };
                    gAppState.graphPreviewStyle = GraphPreviewStyle::Disabled;
                    ctx->MouseMoveToPos(nodeCentreOnScreen(editor, blockNamed("source")));
                    ctx->KeyDown(ImGuiKey_Space);
                    expect(gState->waitUntil(ctx, "with graph previews off, a peek still shows the signal", [&] { return showsSignal({}) && everySinkHasSamples(1UZ); }));
                    ctx->KeyUp(ImGuiKey_Space);
                    expect(gState->waitUntil(ctx, "and its sink goes on release", [&] { return !editor._peek.has_value() && previewBlocks().empty(); }));
                }
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "With zoom into groups on, zooming in past the closest view enters the group under the pointer and zooming out past the farthest leaves it");
            t->GuiFunc   = fitGuiFunc;
            t->TestFunc  = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restore = [] { gAppState.zoomIntoGroups = false; };
                gState->reloadFromYamlString(std::string(kGroupToPeekGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                const auto& flowgraph    = LookAndFeel::instance().flowgraph;
                const auto  scaleOf      = [](const FlowgraphEditor& editor) { return imw::node_editor::toEditorContextInternal(editor._editorPtr)->GetView().Scale; };
                const auto  wheelToLimit = [&](FlowgraphEditor& editor, float direction, std::string_view which) { // notches apart, as a hand turns the wheel
                    const auto atLimit = [&] { return direction > 0.f ? scaleOf(editor) >= .99f * flowgraph.maximumZoom : scaleOf(editor) <= 1.01f * flowgraph.minimumZoom; };
                    for (int notch = 0; notch < 30 && !atLimit(); ++notch) {
                        ctx->MouseWheelY(direction);
                        ctx->SleepNoSkip(.25f, .05f);
                    }
                    expect(atLimit()) << which << " within 30 notches";
                };
                FlowgraphEditor& root = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, root);
                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(root));
                ctx->MouseClick(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(nodeCentreOnScreen(root, blockNamed("filters")));
                wheelToLimit(root, 1.f, "the closest view");

                ctx->MouseWheelY(1.f);
                ctx->Yield(3);
                expect(eq(gState->flowgraphPage.editorCount(), 1UZ)) << "with the setting off, the closest view stays";

                gAppState.zoomIntoGroups = true;
                ctx->KeyDown(ImGuiMod_Shift);
                ctx->KeyPress(ImGuiKey_Space);
                ctx->KeyUp(ImGuiMod_Shift);
                expect(gState->waitUntil(ctx, "the loupe is kept", [&] { return root._peek.has_value() && root._peek->pinned; })) << fatal;
                ctx->Yield(2);
                ctx->MouseMove("//##peek loupe/##peek interior");
                ctx->MouseWheelY(1.f);
                ctx->Yield(3);
                expect(eq(gState->flowgraphPage.editorCount(), 1UZ)) << "the wheel over the loupe in front enters nothing";
                ctx->KeyPress(ImGuiKey_Escape);
                ctx->MouseMoveToPos(nodeCentreOnScreen(root, blockNamed("filters")));
                ctx->SleepNoSkip(.5f, .1f);
                ctx->MouseWheelY(1.f);
                expect(gState->waitUntil(ctx, "one more step enters the group", [] { return gState->flowgraphPage.editorCount() == 2UZ; })) << fatal;
                FlowgraphEditor& inner = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, inner);
                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(inner));
                wheelToLimit(inner, -1.f, "the farthest view");
                expect(eq(gState->flowgraphPage.editorCount(), 2UZ)) << "zooming out to the farthest view stays inside";
                ctx->SleepNoSkip(.5f, .1f); // a pause before the next level
                ctx->MouseWheelY(-1.f);
                expect(gState->waitUntil(ctx, "one more step leaves it", [] { return gState->flowgraphPage.editorCount() == 1UZ; }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "On a phone, the menu peeks into a folded loop, its passes shown, until a tap outside");
            t->GuiFunc   = [](ImGuiTestContext* ctx) {
                LookAndFeel::mutableInstance()._isTouchscreenPrimaryPointer = true;
                phoneGuiFunc(ctx);
            };
            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restore = [] { LookAndFeel::mutableInstance().readTouchscreenDevices(); };
                std::string       graph(kLoopRegionGraph);
                graph.replace(graph.find("compute_domain: \"host\""), std::string_view("compute_domain: \"host\"").size(), "compute_domain: \"host\"\n      ui_constraints: { folded: true }");
                gState->reloadFromYamlString(graph);
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphEditor& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                clickInBlockContextMenu(ctx, editor, blockNamed("region"), "Peek (hold Space)");
                expect(gState->waitUntil(ctx, "the loupe opens, kept", [&] { return editor._peek.has_value() && editor._peek->pinned; })) << fatal;
                expect(gState->waitUntil(ctx, "the loupe shows the loop's passes", [&] { return regionHead(*blockNamed("region")) != nullptr && gr::getProperty<gr::Size_t>(regionHead(*blockNamed("region"))->blockSettings, "n_passes").has_value(); }));
                ctx->Yield(3);
                captureScreenshot(*ctx, "//Test Window");
                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor));
                ctx->MouseClick(ImGuiMouseButton_Left);
                expect(gState->waitUntil(ctx, "a tap outside closes it", [&] { return !editor._peek.has_value(); }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An open loop asks its head for the passes it runs while shown, and an open case for the branch it runs, which a constant selector names and a square-wave one changes");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kEditableRegionsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                const auto   settingOf  = [](const char* block, const char* key) { return gr::getProperty<gr::Size_t>(blockNamed(block)->blockSettings, key); };
                const double shownSince = ImGui::GetTime();
                const auto   refreshed  = [shownSince](const char* head) { return blockNamed(head)->settingsSinceSeconds > shownSince; };
                expect(gState->waitUntil(ctx, "the loop's live state is asked for and arrives", [&] { return refreshed("loop") && settingOf("loop", "n_passes").value_or(0U) > 0U; })) << fatal;
                expect(le(settingOf("loop", "n_passes").value_or(0U), gr::Size_t{2U})) << "at most the loop's two passes per value";
                expect(constantBranchOf(*blockNamed("choose")) == std::optional{0UZ}) << "the case's constant selector marks branch 0 as the one it runs";
                expect(gState->waitUntil(ctx, "the case's head is asked for the branch it runs, and names it", [&] { return refreshed("case") && settingOf("case", "active_branch").value_or(gr::Size_t{99U}) == 0U; }));
                UiGraphBlock* selector         = gState->dashboard->session.graphModel.recursiveFindBlockByName("selector").block;
                const float   amplitudeAsShown = gr::getProperty<float>(selector->blockSettings, "amplitude").value_or(0.f);
                for (const auto& [amplitude, branch] : {std::pair{-1.f, 0UZ}, std::pair{std::numeric_limits<float>::quiet_NaN(), 0UZ}, std::pair{std::numeric_limits<float>::infinity(), 4294967040UZ}}) {
                    selector->blockSettings.insert_or_assign(std::pmr::string("amplitude"), gr::pmt::Value(amplitude));
                    expect(constantBranchOf(*blockNamed("choose")) == std::optional{branch}) << std::format("a constant {} chooses branch {}", amplitude, branch);
                }
                selector->blockSettings.insert_or_assign(std::pmr::string("amplitude"), gr::pmt::Value(amplitudeAsShown));
                selector->setSetting("signal_type", gr::pmt::Value(std::string("Square")));
                selector->setSetting("amplitude", gr::pmt::Value(.5f));
                selector->setSetting("offset", gr::pmt::Value(.5f));
                selector->setSetting("frequency", gr::pmt::Value(2.));
                std::set<gr::Size_t> branchesRun;
                expect(gState->waitUntil(ctx, "a square-wave selector has the case run both branches in turn, and the head names each", [&] {
                    if (const auto running = settingOf("case", "active_branch")) {
                        branchesRun.insert(*running);
                    }
                    return branchesRun.contains(0U) && branchesRun.contains(1U);
                }));
                captureScreenshot(*ctx, "//Fit Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "On a phone, an open region GR4 refused rings an alarm and taps its bell for the reason, and a refused block inside rings on its own");
            t->GuiFunc   = [](ImGuiTestContext* ctx) {
                LookAndFeel::mutableInstance()._isTouchscreenPrimaryPointer = true;
                phoneGuiFunc(ctx);
            };

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restore         = [] { LookAndFeel::mutableInstance().readTouchscreenDevices(); };
                const double      kMidRingSeconds = .9;
                gState->reloadFromYamlString(std::string(kEditableRegionsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphEditor* editor = &gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, *editor);
                auto&      model  = gState->dashboard->session.graphModel;
                const auto refuse = [&model](std::string_view name) {
                    UiGraphBlock* refused = model.recursiveFindBlockByName(std::string(name)).block;
                    const auto    owner   = refused != nullptr ? ownersFor(*refused) : std::nullopt;
                    expect(owner.has_value()) << fatal;
                    model.sendMessage(replaceBlockMessage(*owner, *refused, "gr::testing::NoSuchBlock<float32>", {}));
                    return refused;
                };
                UiGraphBlock* region = refuse("region");
                expect(gState->waitUntil(ctx, "GR4's refusal marks the region", [region] { return !region->errorText.empty(); })) << fatal;
                region->errorSinceSeconds = ImGui::GetTime() - kMidRingSeconds;
                ctx->Yield(2);
                captureScreenshot(*ctx, "//Test Window");
                ImGui::notifications.clear();
                clickCanvasItem(ctx, *editor, std::format("**/###alarm {}", region->blockUniqueName).c_str());
                const bool toldReason = std::ranges::any_of(ImGui::notifications, [region](const ImGuiToast& toast) { return std::string_view(toast.getContent()).contains(region->errorText); });
                expect(toldReason) << "tapping the bell tells the reason";
                editor->selectBlock(*region);
                expect(region->errorText.empty()) << "selecting the region clears its alarm";

                UiGraphBlock* member = refuse("a");
                expect(gState->waitUntil(ctx, "GR4's refusal marks the region's block", [member] { return !member->errorText.empty(); })) << fatal;
                expect(region->errorText.empty()) << "the open region keeps its own colour";
                member->errorSinceSeconds = ImGui::GetTime() - kMidRingSeconds;
                ctx->Yield(2);
                captureScreenshot(*ctx, "//Test Window");
                ImGui::notifications.clear();
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A case region's title adds a pass-through branch, the cross on a lane removes it with its blocks, and the canvas menu adds a new loop");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(std::string(kEditableRegionsGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& model = gState->dashboard->session.graphModel;
                expect(gState->waitUntil(ctx, "the block types are known", [&model] { return model.knownBlockTypes.contains("gr::testing::Copy"); })) << fatal;
                FlowgraphEditor* editor = &gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, *editor);
                clickCanvasItem(ctx, *editor, std::format("**/###add branch {}", blockNamed("choose")->blockUniqueName).c_str());
                editor = &applyEditedGraph(ctx);
                expect(eq(branchesOf(*blockNamed("choose")).size(), 3UZ)) << fatal << "a third branch";
                expect(blockNamed("branch 2") != nullptr && isLinked(blockNamed("case"), blockNamed("branch 2"))) << "passing its value on";
                captureScreenshot(*ctx, "//Fit Window");

                editor->makeCurrent();
                const UiGraphBlock* firstOfLane1 = blockNamed("x1");
                const ImRect        lane1        = editor->nodeRectInCanvas(*firstOfLane1);
                ImFont*             font         = LookAndFeel::instance().fontSmall();
                const float         margin       = LookAndFeel::instance().flowgraph.pinWidth + font->LegacySize;
                const ImVec2        titleAt      = ImVec2{lane1.Min.x - .5f * margin + .25f * margin, lane1.Min.y - .5f * margin - font->LegacySize};
                const ImVec2        crossAt      = titleAt + ImVec2{font->CalcTextSizeA(font->LegacySize, FLT_MAX, 0.f, "branch 1").x + .5f * margin + .5f * font->LegacySize, .5f * font->LegacySize};
                ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(crossAt));
                ctx->MouseClick(ImGuiMouseButton_Left);
                editor = &applyEditedGraph(ctx);
                expect(blockNamed("x1") == nullptr) << "the lane's block goes with it";
                expect(eq(branchesOf(*blockNamed("choose")).size(), 2UZ)) << "two branches stay";

                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(*editor));
                ctx->MouseClick(ImGuiMouseButton_Right);
                ctx->Yield();
                const ImGuiID canvasMenuId = frontmostPopupId();
                expect(canvasMenuId != 0u) << fatal << "the canvas has a menu";
                ctx->SetRef(canvasMenuId);
                ctx->ItemClick("Add region");
                expect(gState->waitUntil(ctx, "the region submenu is open", [canvasMenuId] { return frontmostPopupId() != 0 && frontmostPopupId() != canvasMenuId; })) << fatal;
                ctx->SetRef(frontmostPopupId());
                ctx->ItemClick("Loop");
                ctx->SetRef("//Fit Window");
                editor             = &applyEditedGraph(ctx);
                const auto newLoop = std::ranges::find(shownGraph(*editor).childBlocks, std::string("loop"), [](const auto& child) { return child->blockName; });
                expect(newLoop != shownGraph(*editor).childBlocks.end() && regionHead(**newLoop) != nullptr) << "the canvas menu adds a complete loop";
                gState->stopScheduler();
            };
        }

        for (const bool onPhone : {false, true}) {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", onPhone ? "On a phone, lanes per context show as tabs titled by their contexts, light the lane of the latest context, edit all alike lanes at once, and add a lane for the next context, which a block moved in starts and a rename retitles" : "lanes per context show as tabs titled by their contexts, light the lane of the latest context, edit all alike lanes at once, and add a lane for the next context, which a block moved in starts and a rename retitles");
            t->GuiFunc   = fitGuiFunc;
            if (onPhone) {
                t->GuiFunc = [](ImGuiTestContext* ctx) {
                    LookAndFeel::mutableInstance()._isTouchscreenPrimaryPointer = true;
                    phoneGuiFunc(ctx);
                };
            }
            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restore = [] { LookAndFeel::mutableInstance().readTouchscreenDevices(); };
                gState->reloadFromYamlString(R"(blocks:
  - id: gr::basic::ClockSource
    parameters: { name: clock, sample_rate: 1000, chunk_size: 20, n_samples_max: 0, do_zero_order_hold: true, repeat_period: !!uint64 400000000, tag_times: !!uint64 [10000000, 200000000], tag_values: !!str ["CMD/A", "CMD/B"] }
  - { id: gr::basic::SignalGenerator<float32>, parameters: { name: source, sample_rate: 1000, signal_type: Const, amplitude: 1 } }
  - id: SUBGRAPH
    parameters: { name: beams }
    graph:
      blocks:
        - { id: "gr::basic::Demux<float32, 0, gr::basic::Routing::context>", parameters: { name: demux, contexts: !!str [A, B] } }
        - id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>"
          parameters: { name: "gain·A", value: 1 }
          ctx_parameters: [ { "gr:context": A, "gr:ctx_time": !!uint64 0, parameters: { value: 2 } } ]
        - id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>"
          parameters: { name: "gain·B", value: 1 }
          ctx_parameters: [ { "gr:context": B, "gr:ctx_time": !!uint64 0, parameters: { value: 2 } } ]
      connections:
        - [demux, "out#0", "gain·A", in]
        - [demux, "out#1", "gain·B", in]
      exported_ports:
        - [demux, INPUT, in, in]
        - ["gain·A", OUTPUT, out, "out·A"]
        - ["gain·B", OUTPUT, out, "out·B"]
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: sinkA } }
  - { id: gr::testing::AtomicCountingSink<float32>, parameters: { name: sinkB } }
  - { id: "gr::blocks::math::MultiplyConst<float32, std::multiplies<float32>>", parameters: { name: trim, value: 1 } }
connections:
  - [clock, out, source, clk]
  - [source, out, beams, in]
  - [beams, "out·A", sinkA, in]
  - [beams, "out·B", sinkB, in]
dashboard: { sources: [], plots: [] }
)");
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphEditor& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                const auto isDrawnFrom   = [](const char* block) { return std::ranges::any_of(canvasLinks(*gState->flowgraphPage.currentEditor().rootBlock()), [block](const CanvasLink& link) { return link.source->ownerBlock == blockNamed(block); }); };
                const auto isFed         = [](const char* block) { return std::ranges::any_of(canvasLinks(*gState->flowgraphPage.currentEditor().rootBlock()), [block](const CanvasLink& link) { return link.sink->ownerBlock == blockNamed(block); }); };
                const auto drawnFromInto = [](const char* sink) -> const UiGraphBlock* {
                    const auto links = canvasLinks(*gState->flowgraphPage.currentEditor().rootBlock());
                    const auto into  = std::ranges::find(links, blockNamed(sink), [](const CanvasLink& link) { return link.sink->ownerBlock; });
                    return into == links.end() ? nullptr : into->source->ownerBlock;
                };
                const auto valueOf = [](const char* block) { return gr::getProperty<float>(blockNamed(block)->blockSettings, "value").value_or(0.f); };
                expect(gState->waitUntil(ctx, "the lanes show as one row", [&] { return isDrawnFrom("gain\u00b7A") && !isDrawnFrom("gain\u00b7B"); })) << fatal << "alike lanes are tabs of one row, lane A shown";
                const std::string region = blockNamed("beams")->blockUniqueName;
                expect(editor._laneButtons.contains(std::format("{} tab 0", region)) && editor._laneButtons.contains(std::format("{} tab 1", region))) << "a tab for each context";
                expect(drawnFromInto("sinkB") == blockNamed("gain\u00b7A")) << "the hidden lane B's outside link is drawn from the shown lane's result";
                const UiGraphBlock* head = regionHead(*blockNamed("beams"));
                expect(gState->waitUntil(ctx, "the shown region asks its Demux for the latest context and its unmatched samples", [head] { return !head->liveContext.context.empty() && head->blockSettings.contains("n_before_first_context_runs"); })) << "lit and counted while shown";
                const char* window = LookAndFeel::instance()._isTouchscreenPrimaryPointer ? "//Test Window" : "//Fit Window";
                captureScreenshot(*ctx, window);

                const auto appliesOwnContext = [](const char* block, const char* context) {
                    UiGraphBlock* lane = gState->dashboard->session.graphModel.recursiveFindBlockByName(block).block;
                    if (ImGui::GetFrameCount() % 10 == 0) {
                        lane->getActiveContext();
                    }
                    return lane->activeContext.context == context;
                };
                expect(gState->waitUntil(ctx, "each lane applies its own context", [&] { return appliesOwnContext("gain\u00b7A", "A") && appliesOwnContext("gain\u00b7B", "B"); })) << fatal;
                gState->waitUntil(ctx, "the meta information of the setting is known", [] { return blockNamed("gain\u00b7A")->blockSettingsMetaInformation.contains("value"); });
                openBlockPanel(ctx, editor, gState->dashboard->session.graphModel.recursiveFindBlockByName("gain\u00b7A").block);
                const ImGuiWindow* settings = blockPanelWindow("Settings");
                expect(settings != nullptr) << fatal;
                expect(editor._editPaneContext.editsReachAlike) << "a lane's block starts on editing all alike lanes";
                ctx->SetRef("//BlockControlsPanel");
                ctx->ScrollToBottom(settings->ID); // the value is the block's last setting
                ctx->ItemClick("**/##parameter_value", ImGuiMouseButton_Right);
                ctx->KeyCharsReplaceEnter("7");
                expect(gState->waitUntil(ctx, "each lane's block takes the value", [&] { return valueOf("gain\u00b7A") == 7.f && valueOf("gain\u00b7B") == 7.f; })) << "a value edited on the shown lane reaches the hidden one";
                const auto storedValueOf = [](const char* block, const char* context) {
                    UiGraphBlock* lane = gState->dashboard->session.graphModel.recursiveFindBlockByName(block).block;
                    if (ImGui::GetFrameCount() % 10 == 0) {
                        lane->getStoredSettings(context);
                    }
                    const auto stored = lane->storedSettings.find(context);
                    return stored == lane->storedSettings.end() || !stored->second.settings ? 0.f : gr::getProperty<float>(*stored->second.settings, "value").value_or(0.f);
                };
                expect(gState->waitUntil(ctx, "each lane stores the value in its own context", [&] { return storedValueOf("gain\u00b7A", "A") == 7.f && storedValueOf("gain\u00b7B", "B") == 7.f; })) << "lane A's edit is stored for A, lane B's for B";
                editor._editPaneContext.setSelectedBlock(nullptr, nullptr);
                ctx->Yield(2);

                ctx->SetRef(window);
                clickCanvasItem(ctx, editor, std::format("**/###add branch {}", region).c_str());
                FlowgraphEditor& grown = applyEditedGraph(ctx);
                expect(gState->waitUntil(ctx, "a third lane appears", [] { return blockNamed("gain\u00b7C") != nullptr && laneContextsOf(*regionHead(*blockNamed("beams"))).size() == 3UZ; })) << fatal << "'+ lane' adds lane C, a copy of the shown lane";
                waitForSettledView(ctx, grown);
                captureScreenshot(*ctx, window);

                const auto laneNames = [] { return branchesOf(*blockNamed("beams")) | std::views::transform([](const auto& lane) { return lane | std::views::transform(&UiGraphBlock::blockName) | std::ranges::to<std::vector<std::string>>(); }) | std::ranges::to<std::vector>(); };
                clickInBlockContextMenu(ctx, grown, blockNamed("trim"), "Move into beams");
                FlowgraphEditor& movedIn = applyEditedGraph(ctx);
                expect(gState->waitUntil(ctx, "the moved block joins the lanes", [] { return blockNamed("trim") != nullptr && blockNamed("trim")->parentBlock == blockNamed("beams"); })) << fatal;
                expect(std::ranges::equal(laneNames(), std::vector<std::vector<std::string>>{{"trim", "gain\u00b7A"}, {"gain\u00b7B"}, {"gain\u00b7C"}})) << "it starts the shown lane only, the tabbed ones linked as before";

                clickInOpenRegionMenu(ctx, movedIn, *blockNamed("beams"), "Rename lane B...");
                expect(gState->waitUntil(ctx, "the rename asks for the context", [] { return frontmostPopupId() != 0; })) << fatal;
                ctx->SetRef(frontmostPopupId());
                ctx->ItemInputValue("##Input", "Z");
                ctx->ItemClick("OK");
                ctx->SetRef(window);
                FlowgraphEditor& renamed = applyEditedGraph(ctx);
                expect(gState->waitUntil(ctx, "lane B runs Z", [] { return blockNamed("gain\u00b7Z") != nullptr; })) << fatal;
                expect(std::ranges::equal(laneContextsOf(*regionHead(*blockNamed("beams"))), std::vector<std::string>{"A", "Z", "C"})) << "the lane's tab and context retitled";
                expect(drawnFromInto("sinkB") != nullptr) << "its result still linked outside";

                const auto titleButton = [](const char* button) { return std::format("**/###{} {}", button, blockNamed("beams")->blockUniqueName); }; // a rebuild names the region afresh
                clickCanvasItem(ctx, renamed, titleButton("stack").c_str());
                expect(gState->waitUntil(ctx, "side by side, each lane in a row of its own", [&] { return isFed("gain\u00b7Z") && isFed("gain\u00b7C") && renamed._relayout == FlowgraphEditor::Relayout::Idle; })) << fatal;
                waitForSettledView(ctx, renamed);
                const float buttonLeft   = canvasItemRect(ctx, titleButton("add branch").c_str()).Min.x;
                const auto  countsNoLane = [] { return gr::getProperty<gr::Size_t>(regionHead(*blockNamed("beams"))->blockSettings, "n_unknown_context_runs").value_or(0U) > 0U; };
                expect(gState->waitUntil(ctx, "the runs of B, which no lane takes, are counted", countsNoLane)) << fatal;
                ctx->Yield(2);
                expect(eq(canvasItemRect(ctx, titleButton("add branch").c_str()).Min.x, buttonLeft)) << "the count leaves the title's buttons in place";
                clickCanvasItem(ctx, renamed, titleButton("add branch").c_str());
                FlowgraphEditor& sideBySide = applyEditedGraph(ctx);
                expect(gState->waitUntil(ctx, "a fourth lane shows beside the others, for B, the letter the rename freed", [&] { return blockNamed("gain\u00b7B") != nullptr && isFed("gain\u00b7B") && sideBySide._relayout == FlowgraphEditor::Relayout::Idle; })) << fatal;
                waitForSettledView(ctx, sideBySide);
                const std::array laneBlocks{"demux", "trim", "gain\u00b7A", "gain\u00b7Z", "gain\u00b7C", "trim\u00b7B", "gain\u00b7B"};
                for (const auto [i, first] : std::views::zip(std::views::iota(0UZ), laneBlocks)) {
                    for (const char* second : laneBlocks | std::views::drop(static_cast<std::ptrdiff_t>(i + 1))) {
                        expect(!sideBySide.nodeRectInCanvas(*blockNamed(first)).Overlaps(sideBySide.nodeRectInCanvas(*blockNamed(second)))) << std::format("{} and {} do not overlap side by side", first, second);
                    }
                }
                for (const auto [i, frame] : std::views::zip(std::views::iota(0UZ), sideBySide._laneFrames)) {
                    expect(std::ranges::none_of(sideBySide._laneFrames | std::views::drop(static_cast<std::ptrdiff_t>(i + 1)), [&frame](const ImRect& other) { return frame.Overlaps(other); })) << std::format("lane frame {} overlaps no later one", i);
                }
                expect(eq(sideBySide._laneFrames.size(), 4UZ)) << "a frame for each lane";
                captureScreenshot(*ctx, window);
                gState->stopScheduler();
            };
        }

        for (const bool onPhone : {false, true}) {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", onPhone ? "On a phone, a case's alike branches show as one row, a value edited there reaches each of them, and unstack shows each in a row of its own" : "a case's alike branches show as one row, a value edited there reaches each of them, and unstack shows each in a row of its own");
            t->GuiFunc   = fitGuiFunc;
            if (onPhone) {
                t->GuiFunc = [](ImGuiTestContext* ctx) {
                    LookAndFeel::mutableInstance()._isTouchscreenPrimaryPointer = true;
                    phoneGuiFunc(ctx);
                };
            }

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restore = [] { LookAndFeel::mutableInstance().readTouchscreenDevices(); };
                gState->reloadFromYamlString(std::string(kStackedCaseGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                FlowgraphEditor& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                const auto isDrawn = [](const char* block) { return std::ranges::any_of(canvasLinks(*gState->flowgraphPage.currentEditor().rootBlock()), [block](const CanvasLink& link) { return link.sink->ownerBlock == blockNamed(block); }); };
                const auto valueOf = [](const char* block) { return gr::getProperty<float>(blockNamed(block)->blockSettings, "value").value_or(0.f); };
                expect(isDrawn("g0") && !isDrawn("g1") && !isDrawn("g2") && !isDrawn("g4") && !isDrawn("g5") && isDrawn("c3")) << fatal << "g0's row stands for branches 0, 1, 2, 4 and 5, c3's for branch 3";
                const UiGraphBlock* region       = blockNamed("choose");
                const auto          returnOfH0   = std::ranges::find_if(region->childEdges, [](const UiGraphEdge& edge) { return edge.edgeSourcePort != nullptr && edge.edgeSourcePort->ownerBlock == blockNamed("h0") && edge.edgeDestinationPort != nullptr && edge.edgeDestinationPort->portName == "next#0"; });
                const auto          drawnReturn  = returnOfH0 == region->childEdges.end() ? editor._linkPaths.end() : editor._linkPaths.find(std::addressof(*returnOfH0));
                ImRect              aroundRegion = editor.nodeRectInCanvas(*region);
                aroundRegion.Expand(LookAndFeel::instance().fontSmall()->LegacySize * 4.f);
                expect(drawnReturn != editor._linkPaths.end() && !drawnReturn->second.empty() && std::ranges::all_of(drawnReturn->second, [&aroundRegion](ImVec2 point) { return aroundRegion.Contains(point); })) << "h0's return into the head is drawn around the drawn rows, not around the stacked-away ones";
                const char* window = LookAndFeel::instance()._isTouchscreenPrimaryPointer ? "//Test Window" : "//Fit Window";
                captureScreenshot(*ctx, window);

                gState->waitUntil(ctx, "the meta information of the setting is known", [] { return blockNamed("g0")->blockSettingsMetaInformation.contains("value"); });
                openBlockPanel(ctx, editor, gState->dashboard->session.graphModel.recursiveFindBlockByName("g0").block);
                const ImGuiWindow* settings = blockPanelWindow("Settings");
                expect(settings != nullptr) << fatal;
                const auto typeValue = [&](const char* value) {
                    ctx->SetRef("//BlockControlsPanel");
                    for (float scrolled = 0.f; !ctx->ItemExists("**/##parameter_value") && scrolled <= settings->ScrollMax.y; scrolled += .5f * settings->Size.y) { // a short panel submits only the rows in view
                        ctx->ScrollToY(settings->ID, scrolled);
                    }
                    ctx->ItemClick("**/##parameter_value", ImGuiMouseButton_Right);
                    ctx->KeyCharsReplaceEnter(value);
                };
                typeValue("4");
                expect(gState->waitUntil(ctx, "g0 takes the value", [&] { return valueOf("g0") == 4.f; })) << fatal;
                expect(valueOf("g1") == 2.f && valueOf("g2") == 3.f) << "by default, a value edited on the shown tab's g0 changes g0 alone";
                ctx->SetRef(blockPanelWindow("Settings")->ID);
                ctx->ItemClick("**/Edit all alike branches");
                typeValue("5");
                expect(gState->waitUntil(ctx, "each tab's block takes the value", [&] { return valueOf("g0") == 5.f && valueOf("g1") == 5.f && valueOf("g2") == 5.f && valueOf("g4") == 5.f && valueOf("g5") == 5.f; })) << "with 'Edit all alike branches', it reaches the same block of each tab";
                const auto hasContext = [](const char* block) { return std::ranges::contains(blockNamed(block)->contexts, std::string("calibration"), &UiGraphBlock::ContextTime::context); };
                const auto applies    = [](const char* block) { return blockNamed(block)->activeContext.context == "calibration"; };
                ctx->SetRef(blockPanelWindow("Settings")->ID);
                ctx->ItemClick("\uf0fe");
                ctx->SetRef("//Add Context");
                ctx->ItemClick("##contextName");
                ctx->KeyCharsReplace("calibration");
                ctx->ItemClick("Ok");
                expect(gState->waitUntil(ctx, "each stacked branch stores the new context", [&] { return hasContext("g0") && hasContext("g1") && hasContext("g5"); })) << "a context added on the row reaches each branch";
                ctx->SetRef(blockPanelWindow("Settings")->ID);
                ctx->ItemClick("Activate");
                expect(gState->waitUntil(ctx, "each stacked branch applies it", [&] { return applies("g0") && applies("g1") && applies("g2") && applies("g4") && applies("g5"); })) << "and Activate switches each of them";
                ctx->SetRef(window);
                editor._editPaneContext.setSelectedBlock(nullptr, nullptr);
                ctx->Yield(2);
                const auto clickStackToggle     = [&] { clickCanvasItem(ctx, editor, std::format("**/###stack {}", blockNamed("choose")->blockUniqueName).c_str()); };
                const auto returnLinksKeepClear = [&](std::string_view mode) {
                    const float  stub    = LookAndFeel::instance().flowgraph.angledLinkStub - 1.f; // a node's position is drawn rounded to whole units
                    const ImRect frame   = editor.nodeRectInCanvas(*blockNamed("choose"));
                    const ImRect content = editor._groupContents.at(blockNamed("choose")->blockUniqueName);
                    for (const auto& [edge, path] : editor._linkPaths | std::views::filter([](const auto& entry) { return entry.first->edgeDestinationPort->portName.starts_with("next") && entry.second.size() == 6UZ; })) {
                        const auto between = std::span(path).subspan(1UZ, 4UZ);
                        expect(std::ranges::all_of(between, [&](const ImVec2& corner) { return corner.x >= frame.Min.x + stub && corner.x <= frame.Max.x - stub && corner.y <= frame.Max.y - stub; })) << std::format("{}: a return link stays a stub inside the region", mode);
                        expect(between[0].x >= content.Max.x + stub && between[1].y >= content.Max.y + stub) << std::format("{}: and a stub right of and below its lanes and blocks", mode);
                    }
                };
                const auto drawnHeadPorts = [&](std::string_view prefix) { return std::ranges::count_if(editor._pinPivots, [&](const auto& entry) { return entry.first->ownerBlock == blockNamed("case") && entry.first->portName.starts_with(prefix); }); };
                const auto headPortOf     = [](std::string_view name) { return &*std::ranges::find(blockNamed("case")->_outputPorts, name, &UiGraphPort::portName); };
                returnLinksKeepClear("as tabs");
                expect(eq(drawnHeadPorts("out#"), 2) && eq(drawnHeadPorts("next#"), 2)) << "as tabs the head draws one port into and one back from each row";
                const float tabbedHeadHeight = editor.nodeRectInCanvas(*blockNamed("case")).GetHeight();
                clickStackToggle();
                expect(gState->waitUntil(ctx, "side by side, each branch shows in a row of its own, laid out anew", [&] { return isDrawn("g1") && isDrawn("g2") && editor._relayout == FlowgraphEditor::Relayout::Idle; })) << "side by side";
                ctx->Yield(3);
                const std::array rowBlocks{"case", "selector", "g0", "g1", "g2", "c3", "g4", "g5", "h0", "h1", "h2", "h4", "h5"};
                for (const auto [i, first] : std::views::zip(std::views::iota(0UZ), rowBlocks)) {
                    for (const char* second : rowBlocks | std::views::drop(static_cast<std::ptrdiff_t>(i + 1))) {
                        expect(!editor.nodeRectInCanvas(*blockNamed(first)).Overlaps(editor.nodeRectInCanvas(*blockNamed(second)))) << std::format("{} and {} do not overlap side by side", first, second);
                    }
                }
                expect(editor._editPaneContext.stackTwinsOf(*blockNamed("g1")).empty()) << "and an edit reaches only its own branch";
                returnLinksKeepClear("side by side");
                expect(eq(drawnHeadPorts("out#"), 6) && eq(drawnHeadPorts("next#"), 6)) << "side by side one port into and one back from each branch";
                expect(editor.nodeRectInCanvas(*blockNamed("case")).GetHeight() > tabbedHeadHeight) << "and the head measured anew, taller";
                captureScreenshot(*ctx, window);
                editor._editPaneContext.setSelectedBlock(nullptr, nullptr);
                waitForSettledView(ctx, editor);
                captureScreenshot(*ctx, window);
                clickStackToggle();
                expect(gState->waitUntil(ctx, "alike branches show as tabs again", [&] { return !isDrawn("g1"); })) << fatal << "as tabs";
                editor._editPaneContext.setSelectedBlock(nullptr, nullptr);
                ctx->Yield(3);
                const ImVec2 g0At         = editor.nodeRectInCanvas(*blockNamed("g0")).Min;
                const auto   selectBranch = [&](float branch) { gState->dashboard->session.graphModel.send(gr::message::Command::Set, blockNamed("selector")->blockUniqueName, gr::block::property::kSetting, {{"amplitude", branch}}); };
                selectBranch(4.f);
                expect(gState->waitUntil(ctx, "the selector's new branch is shown", [&] { return isDrawn("g4") && !isDrawn("g0"); })) << fatal << "the tab shown follows the selector";
                ctx->Yield(2);
                expect(editor.nodeRectInCanvas(*blockNamed("g4")).Min == g0At) << "in the place of the blocks of the tab shown before";
                selectBranch(0.f);
                expect(gState->waitUntil(ctx, "branch 0 is shown again", [&] { return isDrawn("g0"); })) << fatal;

                const auto isInRegion  = [](const char* block) { return blockNamed(block) != nullptr && blockNamed(block)->parentBlock == blockNamed("choose"); };
                const auto moveOut     = [](const char* block) { return regionMoveOutOf(*blockNamed(block), 0.f, 0.f); };
                const auto clickButton = [ctx](FlowgraphEditor& shownEditor, const std::string& name) {
                    const auto button = shownEditor._laneButtons.find(std::format("{} {}", blockNamed("choose")->blockUniqueName, name));
                    expect(button != shownEditor._laneButtons.end()) << fatal << std::format("the lane draws '{}'", name);
                    shownEditor.makeCurrent();
                    ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(button->second.GetCenter()));
                    ctx->MouseClick(ImGuiMouseButton_Left);
                };
                editor._editPaneContext.setSelectedBlock(gState->dashboard->session.graphModel.recursiveFindBlockByName("g0").block, &gState->dashboard->session.graphModel);
                editor.requestFocusOnBlock(blockNamed("g0")->blockUniqueName); // beside the panel the selection opens
                waitForSettledView(ctx, editor);
                const ImRect headBefore = editor.nodeRectInCanvas(*blockNamed("case"));
                const ImVec2 out0At     = editor._pinPivots.at(headPortOf("out#0"));
                clickButton(editor, "tab 2");
                expect(gState->waitUntil(ctx, "tab 2 is shown", [&] { return isDrawn("g2") && !isDrawn("g0"); })) << fatal << "a tab shows its branch's blocks";
                ctx->Yield(2);
                expect(editor.nodeRectInCanvas(*blockNamed("case")).GetHeight() == headBefore.GetHeight() && editor._pinPivots.contains(headPortOf("out#2")) && !editor._pinPivots.contains(headPortOf("out#0"))) << "the head keeps its height and draws the shown tab's port";
                expect(editor._pinPivots.contains(headPortOf("out#2")) && editor._pinPivots.at(headPortOf("out#2")) == out0At) << "in the row's place";
                expect(editor.nodeRectInCanvas(*blockNamed("g2")).Min == g0At && editor.nodeRectInCanvas(*blockNamed("h2")).Min == editor.nodeRectInCanvas(*blockNamed("h0")).Min) << "in the place of the blocks of the tab shown before";
                expect(constantBranchOf(*blockNamed("choose")) == std::optional<std::size_t>(0UZ)) << "and the selector keeps branch 0";
                expect(editor._editPaneContext.selectedBlock() == blockNamed("g2")) << "the selection moves to the same block of the shown tab";
                editor._editPaneContext.setSelectedBlock(nullptr, nullptr);

                gAppState.oneOfStackedEdit = OneOfStackedEdit::Refuse;
                editor.editRegion("Undo move out", moveOut("g2"));
                expect(!editor._pendingFlowgraphEdit.has_value() && !editor._askedOneOfStackedEdit.has_value()) << "with Refuse, moving the shown tab's block out is refused";
                gAppState.oneOfStackedEdit = OneOfStackedEdit::ShownBranch;
                editor.editRegion("Undo move out", moveOut("g0"));
                FlowgraphEditor* shown = &applyEditedGraph(ctx);
                expect(blockNamed("g0") != nullptr && !isInRegion("g0") && isDrawn("h0") && isDrawn("g2") && !isDrawn("g1")) << fatal << "by default, moving g0 out changes branch 0 alone, which leaves the tabs, and tab 2 stays shown";
                gAppState.oneOfStackedEdit = OneOfStackedEdit::Ask;
                shown->editRegion("Undo move out", moveOut("g2"));
                expect(shown->_askedOneOfStackedEdit.has_value()) << fatal << "with Ask, it waits for an answer";
                ctx->SetRef("//##One of stacked branches");
                ctx->ItemClick("Change this branch");
                ctx->SetRef(window);
                shown = &applyEditedGraph(ctx);
                expect(blockNamed("g2") != nullptr && !isInRegion("g2") && isDrawn("h2") && isDrawn("g1") && !isDrawn("g4")) << fatal << "and confirmed, it changes branch 2 alone; the lowest of the rest is shown";
                gAppState.oneOfStackedEdit = OneOfStackedEdit::Refuse;
                ctx->Yield(2);
                clickButton(*shown, "remove 1");
                shown = &applyEditedGraph(ctx);
                expect(blockNamed("g1") == nullptr && blockNamed("h1") == nullptr && isInRegion("g4") && isInRegion("g5")) << "the cross removes the shown tab's branch alone, also with Refuse";
                gAppState.oneOfStackedEdit = OneOfStackedEdit::ShownBranch;
                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(*shown));
                ctx->MouseClick(ImGuiMouseButton_Left);
                selectNode(ctx, *shown, blockNamed("h4"), false);
                ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_X);
                shown = &applyEditedGraph(ctx);
                expect(blockNamed("h4") == nullptr && blockNamed("h5") == nullptr && isInRegion("g4") && isInRegion("g5")) << "Ctrl+X on the shown tab's h4 cuts h5 of the other tab too";

                UiGraphBlock* chooseRegion = gState->dashboard->session.graphModel.recursiveFindBlockByName("choose").block;
                gState->flowgraphPage.pushEditor(chooseRegion->blockUniqueName, gState->dashboard->session.graphModel, chooseRegion);
                FlowgraphEditor& entered = gState->flowgraphPage.currentEditor();
                ctx->Yield(3);
                expect(entered._editPaneContext.stackTwinsOf(*blockNamed("g4")).empty()) << "in the entered region, each branch is a row of its own";
                entered.editLinks("Undo cut", {.unlinkedSinks = {{.block = blockNamed("g4")->blockUniqueName, .port = "in"}}});
                applyEditedGraph(ctx);
                expect(!isLinked(blockNamed("case"), blockNamed("g4")) && isLinked(blockNamed("case"), blockNamed("g5"))) << "and unlinking g4 there leaves g5 of its other tab linked";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A loop region's title row sets how often the loop runs, and a loop with a test switches between while and do-while there");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                const auto repeatCount = [] { return gr::getProperty<gr::Size_t>(blockNamed("loop")->blockSettings, "max_iterations").value_or(0U); };
                const auto testsFirst  = [] { return gr::getProperty<bool>(blockNamed("loop")->blockSettings, "test_first").value_or(true); };
                gState->reloadFromYamlString(std::string(kLoopRegionGraph));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                waitForSettledView(ctx, gState->flowgraphPage.currentEditor());
                const auto        clickInTitle = [ctx](std::string_view button) { clickCanvasItem(ctx, gState->flowgraphPage.currentEditor(), std::format("**/###{} {}", button, blockNamed("region")->blockUniqueName).c_str()); };
                const std::string region       = blockNamed("region")->blockUniqueName;
                expect(!ctx->ItemExists(std::format("**/###test first {}", region).c_str())) << "a loop without a test only repeats";
                clickInTitle("more passes");
                expect(gState->waitUntil(ctx, "the loop runs 4 times", [&] { return repeatCount() == 4U; }));
                clickInTitle("fewer passes");
                expect(gState->waitUntil(ctx, "the loop runs 3 times", [&] { return repeatCount() == 3U; }));
                clickInTitle("fewer passes");
                expect(gState->waitUntil(ctx, "the loop runs twice", [&] { return repeatCount() == 2U; }));
                captureScreenshot(*ctx, "//Fit Window");
                gState->stopScheduler();

                gState->reloadFromYamlString(R"(blocks:
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: "source" } }
  - id: "SUBGRAPH"
    parameters: { name: "region", compute_domain: "host" }
    scheduler: { id: "gr::DeviceGroup" }
    graph:
      blocks:
        - { id: "gr::basic::Loop<float32>", parameters: { name: "loop", max_iterations: !!uint32 8 } }
        - { id: "gr::testing::Copy<float32>", parameters: { name: "body" } }
        - { id: "gr::blocks::math::Comparator<float32, uint8>", parameters: { name: "above", high: 0.5 } }
      connections:
        - [loop, out, body, in]
        - [body, out, loop, next]
        - [loop, test, above, in]
        - [above, out, loop, more]
      exported_ports:
        - [loop, INPUT, in, in]
        - [loop, OUTPUT, result, result]
  - { id: "gr::testing::Copy<float32>", parameters: { name: "after" } }
connections:
  - [source, out, region, in]
  - [region, result, after, in]
dashboard: { sources: [], plots: [] }
)");
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                waitForSettledView(ctx, gState->flowgraphPage.currentEditor());
                clickInTitle("test first");
                expect(gState->waitUntil(ctx, "the loop tests after each pass", [&] { return !testsFirst(); }));
                captureScreenshot(*ctx, "//Fit Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A case with six branches lays out six lanes inside its frame, one hue each");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                constexpr std::size_t kBranches = 6UZ;
                std::string           members;
                std::string           links;
                for (std::size_t k = 0UZ; k < kBranches; ++k) {
                    members += std::format("        - {{ id: \"gr::testing::Copy<float32>\", parameters: {{ name: \"branch{}\" }} }}\n", k);
                    links += std::format("        - [case, \"out#{0}\", branch{0}, in]\n        - [branch{0}, out, case, \"next#{0}\"]\n", k);
                }
                gState->reloadFromYamlString(std::format(R"(blocks:
  - {{ id: "gr::basic::SignalGenerator<float32>", parameters: {{ name: "values" }} }}
  - id: "SUBGRAPH"
    parameters: {{ name: "switch", compute_domain: "host" }}
    scheduler: {{ id: "gr::DeviceGroup" }}
    graph:
      blocks:
        - {{ id: "gr::basic::Case<float32>", parameters: {{ name: "case", out: !!uint32 {} }} }}
        - {{ id: "gr::basic::SignalGenerator<uint32>", parameters: {{ name: "selector", signal_type: "Const" }} }}
{}      connections:
        - [selector, out, case, select]
{}      exported_ports:
        - [case, INPUT, in, in]
        - [case, OUTPUT, result, result]
  - {{ id: "gr::testing::Copy<float32>", parameters: {{ name: "after" }} }}
connections:
  - [values, out, switch, in]
  - [switch, result, after, in]
)",
                    kBranches, members, links));
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                const UiGraphBlock* region = blockNamed("switch");
                expect(region != nullptr) << fatal;
                expect(eq(branchesOf(*region).size(), kBranches)) << fatal << "one lane per branch";
                const ImRect head       = editor.nodeRectInCanvas(*blockNamed("case"));
                const ImRect selector   = editor.nodeRectInCanvas(*blockNamed("selector"));
                const float  headInputY = editor._pinPivots.at(&*std::ranges::find(blockNamed("case")->_inputPorts, "in", &UiGraphPort::portName)).y;
                expect(selector.Max.x < head.Min.x && selector.Min.y >= headInputY + LookAndFeel::instance().flowgraph.angledLinkStub - 1.f) << "the selector sits left of its head, below the head's input so the incoming link passes above it";
                expectNoOutsideBlockOnFrame(editor, gState->currentRootBlock(), *region);
                captureScreenshot(*ctx, "//Fit Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A group on a compute domain nobody serves wears an amber chip on its frame");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(R"(blocks:
  - id: "SUBGRAPH"
    scheduler:
      id: "gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>"
    parameters:
      name: "stuckGroup"
      compute_domain: "gpu:qa_unserved"
    graph:
      blocks:
        - id: "gr::basic::SignalGenerator<float32>"
          parameters:
            name: "insideStuckGroup"
        - id: "gr::testing::NullSink<float32>"
          parameters:
            name: "insideStuckGroupSink"
      connections:
        - ["insideStuckGroup", out, "insideStuckGroupSink", in]
  - id: "SUBGRAPH"
    scheduler:
      id: "gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>"
    parameters:
      name: "hostGroup"
    graph:
      blocks:
        - id: "gr::basic::SignalGenerator<float32>"
          parameters:
            name: "insideHostGroup"
        - id: "gr::testing::NullSink<float32>"
          parameters:
            name: "insideHostGroupSink"
      connections:
        - ["insideHostGroup", out, "insideHostGroupSink", in]
connections: []
)");
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                auto&      graphModel = gState->dashboard->session.graphModel;
                const auto chipArea   = [&](std::string_view name) {
                    const UiGraphBlock* group = graphModel.recursiveFindBlockByName(std::string(name)).block;
                    expect(group != nullptr) << fatal << name;
                    editor.makeCurrent();
                    const ImRect frame(ax::NodeEditor::CanvasToScreen(editor.nodeRectInCanvas(*group).Min), ax::NodeEditor::CanvasToScreen(editor.nodeRectInCanvas(*group).Max));
                    const float  chipHalf = .5f * ImGui::GetFrameHeight();
                    return ImRect(frame.Min - ImVec2(0.f, chipHalf), ImVec2(frame.Max.x, frame.Min.y + chipHalf));
                };
                const ImVec4& amber    = LookAndFeel::instance().palette().status.warning;
                const auto    stuckInk = pixelsOfColour(*ctx, chipArea("stuckGroup"), amber);
                const auto    hostInk  = pixelsOfColour(*ctx, chipArea("hostGroup"), amber);
                expect(stuckInk > 50) << std::format("the chip of the group that fell back: {} amber pixels", stuckInk);
                expect(eq(hostInk, 0)) << "the chip of the group on the host has no amber";
                captureScreenshot(*ctx, "Fit Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A group's chip opens its menu, where Runs changes its runner and the group keeps its name, members, place, ports and links");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadGrouping();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto&      editor     = gState->flowgraphPage.currentEditor();
                auto&      graphModel = gState->dashboard->session.graphModel;
                const auto uniqueName = [&](std::string_view name) { return graphModel.recursiveFindBlockByName(std::string(name)).block->blockUniqueName; };
                graphModel.requestAvailableBlocksTypesUpdate();
                expect(gState->waitUntil(ctx, "the scheduler registry arrives", [&graphModel] { return graphModel.knownSchedulerTypes.contains("gr::scheduler::Simple"); })) << fatal;
                waitForSettledView(ctx, editor);
                editor.requestBlocksGrouping("gr::Graph", {uniqueName("middleA"), uniqueName("middleB")});
                const auto group = [] -> UiGraphBlock* {
                    const auto& children = gState->currentRootBlock().childBlocks;
                    const auto  found    = std::ranges::find_if(children, [](const auto& child) {
                        const UiGraphBlock* members = child->isScheduler() && !child->childBlocks.empty() ? child->childBlocks.front().get() : child.get();
                        return (child->isGraph() || child->isScheduler()) && members->childBlocks.size() == 2UZ;
                    });
                    return found != children.end() ? found->get() : nullptr;
                };
                expect(gState->waitUntil(ctx, "the middle blocks are grouped", [&] { return group() != nullptr && gState->currentRootBlock().childEdges.size() == 2UZ; })) << fatal;
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(group()), ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(group())) + ImVec2{40.f, 30.f});
                ctx->Yield(3);

                struct Look {
                    std::string                           name;
                    std::string                           runner;
                    std::vector<std::string>              members;
                    std::vector<std::string>              ports;
                    std::vector<std::string>              links;
                    std::optional<UiGraphBlock::StoredXY> place;
                };
                const auto look = [&group] {
                    const UiGraphBlock& g        = *group();
                    const UiGraphBlock& inside   = g.isScheduler() ? *g.childBlocks.front() : g;
                    const auto          nameOf   = [](const auto& child) { return child->blockName; };
                    const auto          portName = [](const UiGraphPort& port) { return port.portName; };
                    const auto          linkName = [](const UiGraphEdge& edge) { return std::format("{}.{} -> {}.{}", edge.edgeSourcePort->ownerBlock->blockName, edge.edgeSourcePort->portName, edge.edgeDestinationPort->ownerBlock->blockName, edge.edgeDestinationPort->portName); };
                    Look                result{.name = g.blockName, .runner = g.isGraph() ? std::string("gr::Graph") : g.blockTypeName, .members = inside.childBlocks | std::views::transform(nameOf) | std::ranges::to<std::vector>(), .ports = g._inputPorts | std::views::transform(portName) | std::ranges::to<std::vector>(), .links = gState->currentRootBlock().childEdges | std::views::transform(linkName) | std::ranges::to<std::vector>(), .place = g.storedXY};
                    result.ports.append_range(g._outputPorts | std::views::transform(portName));
                    std::ranges::sort(result.members);
                    std::ranges::sort(result.links);
                    return result;
                };
                const Look before  = look();
                const auto chipTap = [&] {
                    editor.makeCurrent();
                    const ImRect frame       = editor.nodeRectInCanvas(*group());
                    const float  spacingLeft = std::min(frame.GetWidth() * LookAndFeel::instance().flowgraph.computeDomainTagOffsetRatio, LookAndFeel::instance().flowgraph.computeDomainTagMaxOffset);
                    ctx->MouseMoveToPos(ax::NodeEditor::CanvasToScreen(frame.Min + ImVec2{spacingLeft + 0.5f * ImGui::GetFontSize(), 0.f}));
                    ctx->MouseClick(ImGuiMouseButton_Left);
                    ctx->Yield(2);
                };

                editor._multiSelection = std::vector<std::string>{};
                chipTap();
                expect(eq(frontmostPopupId(), 0U)) << "in Select mode a tap on the chip opens no menu";
                editor._multiSelection.reset();

                chipTap();
                openSubmenuOfBlockContextMenu(ctx, "Runs...");
                ctx->ItemClick("own thread (Simple)");
                ctx->SetRef("");
                expect(gState->waitUntil(ctx, "the group runs on its own thread", [&] {
                    const UiGraphBlock* current = group();
                    return current != nullptr && current->isScheduler() && !graphModel.requestSequence && !graphModel.exportsToRestore && gState->currentRootBlock().childEdges.size() == 2UZ;
                })) << fatal;
                waitForSettledView(ctx, editor);
                expect(eq(frontmostPopupId(), 0U)) << "the menu closes with the choice";
                const Look after = look();
                expect(after.name == before.name && after.members == before.members) << std::format("{} {} -> {} {}", before.name, before.members, after.name, after.members);
                expect(after.runner != before.runner) << after.runner;
                expect(after.ports == before.ports && after.links == before.links) << std::format("{} {} -> {} {}", before.ports, before.links, after.ports, after.links);
                expect(after.place.has_value() && before.place.has_value() && std::abs(after.place->x - before.place->x) < .5f && std::abs(after.place->y - before.place->y) < .5f) << std::format("the moved group stays where it was: ({}, {}) -> ({}, {})", before.place ? before.place->x : 0.f, before.place ? before.place->y : 0.f, after.place ? after.place->x : 0.f, after.place ? after.place->y : 0.f);
                captureScreenshot(*ctx, "Fit Window");
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A two-finger pinch zooms the view about the fingers, which keep the canvas point between them");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                using Touch  = TouchHandler<>;
                auto& editor = loadGraph(ctx, 2UZ);
                waitForSettledView(ctx, editor);
                auto*        context = imw::node_editor::toEditorContextInternal(editor._editorPtr);
                const ImVec2 centre  = context->GetRect().GetCenter();
                editor.makeCurrent();
                const ImVec2 canvasPointAtCentre = ax::NodeEditor::ScreenToCanvas(centre);
                const float  zoomBefore          = viewZoom(editor);

                const auto placeFingers = [&centre](float halfDistance) {
                    Touch::nFingers         = 2UZ;
                    Touch::fingerPressed[0] = Touch::fingerPressed[1] = true;
                    Touch::fingerPos[0]                               = centre - ImVec2(halfDistance, 0.f);
                    Touch::fingerPos[1]                               = centre + ImVec2(halfDistance, 0.f);
                    Touch::gestureCentre                              = centre;
                    Touch::fingerLastChangeTimeStamp[0] = Touch::fingerLastChangeTimeStamp[1] = std::chrono::system_clock::now();
                };
                for (float halfDistance = 40.f; halfDistance <= 80.f; halfDistance += 5.f) {
                    placeFingers(halfDistance);
                    ctx->Yield();
                }
                Touch::nFingers         = 0UZ;
                Touch::fingerPressed[0] = Touch::fingerPressed[1] = false;
                waitForSettledView(ctx, editor);

                expect(approx(viewZoom(editor), 2.f * zoomBefore, .05f * zoomBefore)) << std::format("spreading the fingers to twice their distance doubles the zoom: {} -> {}", zoomBefore, viewZoom(editor));
                editor.makeCurrent();
                const ImVec2 drift = ax::NodeEditor::ScreenToCanvas(centre) - canvasPointAtCentre;
                expect(std::abs(drift.x) < 2.f && std::abs(drift.y) < 2.f) << std::format("the canvas point between the fingers stays there, drift ({}, {})", drift.x, drift.y);
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A one-finger drag on the empty canvas pans the view at the same zoom; one starting on a block does not");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                using Touch  = TouchHandler<>;
                auto& editor = loadGraph(ctx, 2UZ);
                waitForSettledView(ctx, editor);
                auto*      context    = imw::node_editor::toEditorContextInternal(editor._editorPtr);
                const auto dragFinger = [&](ImVec2 from, ImVec2 to) {
                    ctx->MouseMoveToPos(from);
                    Touch::nFingers         = 1UZ;
                    Touch::fingerPressed[0] = true;
                    constexpr int kSteps    = 10;
                    for (int step = 0; step <= kSteps; ++step) {
                        Touch::fingerPos[0]                 = from + (to - from) * (static_cast<float>(step) / kSteps);
                        Touch::fingerLastChangeTimeStamp[0] = std::chrono::system_clock::now();
                        ctx->Yield();
                    }
                    Touch::nFingers          = 0UZ;
                    Touch::fingerPressed[0]  = false;
                    Touch::gestureDragActive = false;
                    ctx->Yield();
                };

                const ImVec2 emptyPoint = context->GetRect().Min + ImVec2(8.f, 8.f);
                editor.makeCurrent();
                const ImVec2 canvasPointUnderFinger = ax::NodeEditor::ScreenToCanvas(emptyPoint);
                const float  zoomBefore             = viewZoom(editor);
                const ImVec2 moveBy{120.f, 60.f};
                dragFinger(emptyPoint, emptyPoint + moveBy);
                editor.makeCurrent();
                const ImVec2 drift = ax::NodeEditor::ScreenToCanvas(emptyPoint + moveBy) - canvasPointUnderFinger;
                expect(std::abs(drift.x) < 2.f && std::abs(drift.y) < 2.f) << std::format("the canvas point under the finger follows it, drift ({}, {})", drift.x, drift.y);
                expect(approx(viewZoom(editor), zoomBefore, .01f * zoomBefore)) << "panning keeps the zoom";

                editor.makeCurrent();
                const ImVec2 blockCentre = ax::NodeEditor::CanvasToScreen(editor.nodeRectInCanvas(*gState->blocks().front()).GetCenter());
                const ImVec2 viewBefore  = context->GetViewRect().Min;
                dragFinger(blockCentre, blockCentre + moveBy);
                const ImVec2 viewMoved = context->GetViewRect().Min - viewBefore;
                expect(std::abs(viewMoved.x) < 1.f && std::abs(viewMoved.y) < 1.f) << std::format("a drag starting on a block leaves the view, moved ({}, {})", viewMoved.x, viewMoved.y);
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Editor controls are shown by default and relayout equals the button");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGraph(ctx, 2UZ);
                waitForSettledView(ctx, editor);

                const ImGuiWindow* buttonOverlay = ctx->GetWindowByRef("//Button Overlay");
                for (const char* label : kEditingButtons) {
                    expect(ctx->ItemExists(toolbarButton(label))) << std::format("'{}' shown by default", label);
                    const ImRect button = ctx->ItemInfo(toolbarButton(label)).RectFull;
                    expect(buttonOverlay != nullptr && buttonOverlay->InnerClipRect.Contains(button)) << std::format("'{}' is not cut off by the bar", label);
                }
                expect(ctx->ItemExists(kLocalTabRef)) << "tab bar shown by default";

                ctx->ItemClick(toolbarButton("Rearrange blocks"));
                waitForSettledView(ctx, editor);
                const auto arrangedByButton = nodePositions(editor);

                auto& movedBlock = *gState->blocks().front();
                expect(movedBlock.storedXY.has_value()) << fatal << "an arranged block has a stored position";
                movedBlock.storedXY = UiGraphBlock::StoredXY{movedBlock.storedXY->x + 150.f, movedBlock.storedXY->y + 90.f};
                ctx->Yield(2);
                expect(nodePositions(editor) != arrangedByButton) << fatal << "moving a block changes the layout";

                gState->flowgraphPage.requestRelayout();
                waitForSettledView(ctx, editor);
                expect(nodePositions(editor) == arrangedByButton) << "requestRelayout() arranges as the button does";
                expect(allNodesAboveButtonBar(editor, 53.f)) << "with the controls shown the fit leaves the button bar free";
                captureScreenshot(*ctx, "Fit Window");

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An added block is laid out with the graph in its earlier order; after a hand move only the new block is placed");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGraph(ctx, 3UZ);
                waitForSettledView(ctx, editor);

                const auto heightOrder = [&editor](std::size_t count) {
                    editor.makeCurrent();
                    auto blocks = gState->blocks() | std::views::take(count) | std::views::transform([](const auto& block) { return block.get(); }) | std::ranges::to<std::vector>();
                    std::ranges::stable_sort(blocks, {}, [](const UiGraphBlock* block) { return ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(block)).y; });
                    return blocks | std::views::transform([](const UiGraphBlock* block) { return block->blockUniqueName; }) | std::ranges::to<std::vector>();
                };
                const auto overlapping = [&editor] {
                    std::size_t count = 0UZ;
                    for (const auto& first : gState->blocks()) {
                        for (const auto& second : gState->blocks()) {
                            count += first.get() < second.get() && editor.nodeRectInCanvas(*first).Overlaps(editor.nodeRectInCanvas(*second));
                        }
                    }
                    return count;
                };
                const std::size_t nBlocks    = gState->blocks().size();
                const auto        laidOut    = heightOrder(nBlocks);
                const auto        addAndWait = [&](std::size_t expectedBlocks) {
                    requestEmplaceBlock(editor, "gr::blocks::math::AddPair<float64, std::plus<float64>>");
                    expect(gState->waitUntil(ctx, "the block is added", [expectedBlocks] { return gState->blocks().size() == expectedBlocks; })) << fatal;
                    ctx->Yield(3);
                    waitForSettledView(ctx, editor);
                };

                const std::size_t laidOutStructure = editor._layoutStructure;
                const auto        viewBeforeEdit   = imw::node_editor::toEditorContextInternal(editor._editorPtr)->GetViewRect();
                addAndWait(nBlocks + 1UZ);
                expect(editor._layoutStructure != laidOutStructure) << "adding a block lays the graph out again";
                expect(eq(overlapping(), 0UZ)) << "the added block is laid out with the graph, clear of the others";
                const auto viewAfterEdit = imw::node_editor::toEditorContextInternal(editor._editorPtr)->GetViewRect();
                expect(viewAfterEdit.Min.x == viewBeforeEdit.Min.x && viewAfterEdit.Max.x == viewBeforeEdit.Max.x && viewAfterEdit.Min.y == viewBeforeEdit.Min.y) << "a graph that still fits the view does not move it";
                expect(heightOrder(nBlocks) == laidOut) << "the earlier blocks keep their vertical order";

                const UiGraphBlock* moved      = gState->blocks().front().get();
                const auto          beforeDrag = nodePositions(editor);
                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, moved));
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseLiftDragThreshold(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, moved) + ImVec2{0.f, 90.f});
                ctx->MouseUp(ImGuiMouseButton_Left);
                ctx->Yield(2);
                const auto handPlaced = nodePositions(editor);
                expect(handPlaced != beforeDrag) << fatal << "dragging moves the block by hand";
                expect(!editor._ownsLayout) << "a hand move hands the layout to the user";

                addAndWait(nBlocks + 2UZ);
                const auto afterEdit = nodePositions(editor);
                expect(std::ranges::equal(afterEdit | std::views::take(handPlaced.size()), handPlaced)) << "after a hand move an edit keeps every earlier position";
                const UiGraphBlock* added = gState->blocks().back().get();
                expect(std::ranges::none_of(gState->blocks(), [&](const auto& other) { return other.get() != added && editor.nodeRectInCanvas(*other).Overlaps(editor.nodeRectInCanvas(*added)); })) << "the new block is placed clear of the others";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Hidden editor controls and a relayout that fits the graph into the view");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->flowgraphPage.showEditorControls = false;

                auto& largeEditor = loadGraph(ctx, 8UZ);
                waitForSettledView(ctx, largeEditor);

                for (const char* label : kEditingButtons) {
                    expect(toolbarButton(label).ID == 0 || !ctx->ItemExists(toolbarButton(label))) << std::format("'{}' hidden", label);
                }
                expect(!ctx->ItemExists(kLocalTabRef)) << "no tab bar";

                expect(viewZoom(largeEditor) < 1.f) << fatal << "the large graph needs shrinking to fit the view";
                expect(allNodesInView(largeEditor)) << "the first-draw arrange fits the whole graph into the view";
                captureScreenshot(*ctx, "Fit Window");

                auto& smallEditor = loadGraph(ctx, 1UZ);
                waitForSettledView(ctx, smallEditor);

                auto* context = imw::node_editor::toEditorContextInternal(smallEditor._editorPtr);
                smallEditor.makeCurrent();
                context->NavigateTo(ImRect(ImVec2(-3000.f, -3000.f), ImVec2(3000.f, 3000.f)), true, 0.f);
                waitForSettledView(ctx, smallEditor);
                expect(viewZoom(smallEditor) < 1.f) << fatal << "zoomed out before the relayout";

                gState->flowgraphPage.requestRelayout();
                waitForSettledView(ctx, smallEditor);
                expect(approx(viewZoom(smallEditor), 1.f, 1e-3f)) << "a graph that fits is shown at 1:1, never enlarged";
                expect(allNodesInView(smallEditor));
                const ImVec2 offCentre = contentBounds(smallEditor).GetCenter() - context->GetViewRect().GetCenter();
                expect(std::abs(offCentre.x) < 1.f && std::abs(offCentre.y) < 1.f) << std::format("graph centred, offset ({}, {})", offCentre.x, offCentre.y);
                captureScreenshot(*ctx, "Fit Window");

                gState->flowgraphPage.showEditorControls = true;
                gState->stopScheduler();
            };
        }

        // draws the toolbar too: ui control blocks act only when drawn
        constexpr auto uiControlGuiFunc = [](ImGuiTestContext*) {
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowPos({0, 0});
            ImGui::SetWindowSize(gUiControlWindowSize);
            if (gState->dashboard) {
                if (gState->dashboard->isInitialised) {
                    test::drawToolbarAtCursor(gState->toolbar, gState->dashboard->session, false);
                }
                gState->flowgraphPage.draw();
                gState->dashboard->session.receiveMessages();
            }
        };

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI control drag and drop lists only properties with a matching type");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_dragdrop.grc");

                struct FilterCase {
                    const char*              control;
                    std::vector<const char*> offered;
                    std::vector<const char*> notOffered;
                };
                const std::vector<FilterCase> cases{
                    {"controlToggle", {"visible", "plot_tags"}, {"signal_name", "sample_rate"}},
                    {"controlTrigger", {"visible", "plot_tags"}, {"signal_name", "sample_rate"}},
                    {"controlText", {"signal_name", "signal_unit"}, {"visible", "sample_rate", "line_style"}},
                    {"controlNumber", {"sample_rate", "signal_min"}, {"visible", "signal_name"}},
                    {"controlChoice", {"line_style"}, {"visible", "signal_name", "sample_rate"}},
                    {"readout", {"visible", "signal_name", "sample_rate", "line_style"}, {}},
                };
                for (const FilterCase& filterCase : cases) {
                    UiGraphBlock* control = findRootChildByName(filterCase.control);
                    UiGraphBlock* sink    = findRootChildByName("sink1");
                    expect(control != nullptr && sink != nullptr) << fatal;

                    dragUiControlDragHandleToPosition(ctx, editor, control, nodeCentreOnScreen(editor, sink));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    for (const char* property : filterCase.offered) {
                        expect(ctx->ItemExists(std::format("**/{}", property).c_str())) << filterCase.control << " offers " << property;
                    }
                    for (const char* property : filterCase.notOffered) {
                        expect(!ctx->ItemExists(std::format("**/{}", property).c_str())) << filterCase.control << " must not offer " << property;
                    }
                    ctx->SetRef("Test Window");
                    ctx->KeyPress(ImGuiKey_Escape);
                    gState->waitUntil(ctx, "escape closed the property selector", [] { return frontmostPopupId() == 0u; });
                    expect(frontmostPopupId() == 0u) << "escape closes the property selector";
                }

                "if there are no compatible properties then the popup is empty"_test = [&] {
                    UiGraphBlock* toggle = findRootChildByName("controlToggle");
                    UiGraphBlock* text2  = findRootChildByName("controlText2");
                    expect(toggle != nullptr && text2 != nullptr) << fatal;
                    dragUiControlDragHandleToPosition(ctx, editor, toggle, nodeCentreOnScreen(editor, text2));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    expect(!ctx->ItemExists("**/value")) << "the properties shown are not the ones expected (none of them)";
                    captureScreenshot(*ctx);
                    ctx->ItemClick("**/Done");
                    ctx->Yield();
                    ctx->SetRef("Test Window");
                    expect(frontmostPopupId() == 0u) << "Done closes the property selector";
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI control drag and drop connects when the user closes the popup");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_dragdrop.grc");

                "the connection is made when Done is pressed and not during the interaction"_test = [&] {
                    gState->waitUntil(ctx, "sink1 starts invisible", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); });

                    dragUiControlDragHandleToPosition(ctx, editor, findRootChildByName("controlToggle"), nodeCentreOnScreen(editor, findRootChildByName("sink1")));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    ctx->ItemClick("**/visible");
                    expectStaysTrue(ctx, {"controlToggle", "sink1"}, [] { return getTargetMapForBlock("controlToggle").empty() && gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); }, "unchecking something in the popup doesn't do anything");

                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "Done connects the property", [] { return getTargetMapForBlock("controlToggle") == "sink1:visible"; });
                    expectStaysTrue(ctx, {"sink1"}, [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); }, "closing the popup makes a connection but connecting does not send an initial value, the user must interact with the control first");
                };

                "a property can be set by something other than its ui controls, and the ui controls will not notice or try to change that"_test = [&] {
                    gState->sendSetting("sink1", {{"visible", true}});
                    gState->waitUntil(ctx, "settings were applied", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", true); });
                    expectStaysTrue(ctx, {"sink1"}, [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", true); }, "connection doesn't try to adjust mismatched properties");
                };

                "escape cancels the user's changes in the popup"_test = [&] {
                    expect(gState->blockHasStringKeyValuePair("sink1", "signal_name", "first")) << fatal;
                    dragUiControlDragHandleToPosition(ctx, editor, findRootChildByName("controlText"), nodeCentreOnScreen(editor, findRootChildByName("sink1")));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    ctx->ItemClick("**/signal_name");
                    ctx->SetRef("Test Window");
                    ctx->KeyPress(ImGuiKey_Escape);
                    expectStaysTrue(ctx, {"controlText", "sink1"}, [] { return getTargetMapForBlock("controlText").empty() && gState->blockHasStringKeyValuePair("sink1", "signal_name", "first"); }, "operation is cancelled after the user presses escape");
                };

                "you can try to use a UI control to control another UI control"_test = [&] {
                    dragUiControlDragHandleToPosition(ctx, editor, findRootChildByName("controlText2"), nodeCentreOnScreen(editor, findRootChildByName("controlText")));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    ctx->ItemClick("**/value");
                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "connection has completed", [] { return getTargetMapForBlock("controlText2") == "controlText:value"; });
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "add glob entries with the Multi-Select dialog");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_dragdrop.grc");

                "when opening multi-select with a number control, the popup only shows properties which are numbers (are compatible)"_test = [&] {
                    dragUiControlDragHandleToPosition(ctx, editor, findRootChildByName("controlNumber"), findEmptySpotInFlowgraph(editor));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    expect(ctx->ItemExists("**/sample_rate"));
                    expect(!ctx->ItemExists("**/visible"));
                    expect(!ctx->ItemExists("**/signal_name"));
                    ctx->SetRef("Test Window");
                    ctx->KeyPress(ImGuiKey_Escape);
                    gState->waitUntil(ctx, "escape closed the popup", [] { return frontmostPopupId() == 0u; });
                };

                "when opening multi-select for a boolean control, only compatible properties appear, and the connections about to be made are previewed"_test = [&] {
                    gState->waitUntil(ctx, "sink1 starts invisible", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); });

                    dragUiControlDragHandleToPosition(ctx, editor, findRootChildByName("controlToggle"), findEmptySpotInFlowgraph(editor));
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    expect(ctx->ItemExists("**/visible"));
                    expect(ctx->ItemExists("**/plot_tags"));
                    expect(!ctx->ItemExists("**/signal_name"));
                    expect(!ctx->ItemExists("**/sample_rate"));

                    // a hovered option previews its selection
                    ctx->MouseMove("**/visible");
                    ctx->Yield(2);
                    captureScreenshot(*ctx, "//Test Window");

                    ctx->ItemClick("**/visible");
                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "the '*' selector lands in the control's target_map", [] { return getTargetMapForBlock("controlToggle") == "*:visible"; });
                    expectStaysTrue(ctx, {"sink1"}, [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); }, "connecting does not set the value on the matching blocks");
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI controls can only be connected to compatible properties");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                "a number control can only select properties of one number type in the selection popup"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "signalGenerator1");
                    expect(isPropertyCheckboxEnabled(ctx, "input_chunk_size")) << "uint32 property is enabled initially";
                    expect(isPropertyCheckboxEnabled(ctx, "frequency")) << "float64 property is enabled initially";

                    ctx->ItemClick("**/input_chunk_size");
                    expect(!isPropertyCheckboxEnabled(ctx, "frequency")) << "selecting the uint32 property disables the float64 property";

                    ctx->ItemClick("**/frequency");
                    closePopupWithDone(ctx);
                    gState->waitUntil(ctx, "the UI recognizes that the control is connected", [] { return !getTargetMapForBlock("controlNumber").empty(); });
                    expect(targetMapHasExactly("controlNumber", {{"signalGenerator1", "input_chunk_size"}})) << "only the first selected property is connected, target_map: " << getTargetMapForBlock("controlNumber");
                };

                "a number control can't connect to a number with a disjoint range from another existing property connection"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropConnectToTargetAndProperty(ctx, editor, "controlNumber", "targetA", "low_range");

                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "targetB");
                    expect(doesItemWithPropertyNameExist(ctx, "low_range")) << "property is shown if it has the same range";
                    expect(doesItemWithPropertyNameExist(ctx, "overlapping_both_high_and_low_range")) << "property is shown if it has an overlapping range";
                    expect(!doesItemWithPropertyNameExist(ctx, "high_range")) << "property is not shown if its range does not overlap at all";
                    closePopupWithEscape(ctx);
                };

                "a number control can't connect to a number with a disjoint range from another existing property connection, even if one of the items it is connected to does overlap"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropConnectToTargetAndProperty(ctx, editor, "controlNumber", "targetA", "overlapping_both_high_and_low_range");
                    dragAndDropConnectToTargetAndProperty(ctx, editor, "controlNumber", "targetA", "low_range");

                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "targetB");
                    expect(!doesItemWithPropertyNameExist(ctx, "high_range")) << "cant connect to property even if it overlaps with the first property, as the valid range for this control has shrunk";
                    closePopupWithEscape(ctx);
                };

                "a number control can only select properties with intersecting ranges"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "targetA");
                    for (const char* property : {"low_range", "high_range", "overlapping_both_high_and_low_range"}) {
                        expect(isPropertyCheckboxEnabled(ctx, property)) << property << " is enabled initially";
                    }

                    ctx->ItemClick("**/low_range");
                    expect(!isPropertyCheckboxEnabled(ctx, "high_range")) << "selecting [0, 1] disables [10, 20]";
                    expect(isPropertyCheckboxEnabled(ctx, "overlapping_both_high_and_low_range")) << "selecting [0, 1] doesn't affect [0.5, 15]";

                    ctx->ItemClick("**/high_range");
                    ctx->ItemClick("**/overlapping_both_high_and_low_range");
                    closePopupWithDone(ctx);
                    gState->waitUntil(ctx, "the UI is aware that the control has been connected", [] { return !getTargetMapForBlock("controlNumber").empty(); });
                    expect(targetMapHasExactly("controlNumber", {{"targetA", "low_range"}, {"targetA", "overlapping_both_high_and_low_range"}})) << "the disjoint property is not connected, target_map: " << getTargetMapForBlock("controlNumber");
                };

                "selecting a property for a number control disables properties of other number types in the same popup"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "targetA");
                    for (const char* property : {"low_range", "float64_number", "int32_number"}) {
                        expect(isPropertyCheckboxEnabled(ctx, property)) << property << " is enabled before anything is selected";
                    }

                    ctx->ItemClick("**/low_range");
                    expect(!isPropertyCheckboxEnabled(ctx, "float64_number")) << "selecting a float32 property disables the float64 property";
                    expect(!isPropertyCheckboxEnabled(ctx, "int32_number")) << "selecting a float32 property disables the int32 property";
                    expect(isPropertyCheckboxEnabled(ctx, "overlapping_both_high_and_low_range")) << "selecting a float32 property keeps another float32 property enabled";

                    ctx->ItemClick("**/float64_number");
                    closePopupWithDone(ctx);
                    gState->waitUntil(ctx, "the UI is aware that the control has been connected", [] { return !getTargetMapForBlock("controlNumber").empty(); });
                    expect(targetMapHasExactly("controlNumber", {{"targetA", "low_range"}})) << "the float64 property is not connected, target_nap: " << getTargetMapForBlock("controlNumber");
                };

                "when opening a new popup for a number control, options with different number types are not shown"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropConnectToTargetAndProperty(ctx, editor, "controlNumber", "targetA", "low_range");

                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlNumber", "targetB");
                    expect(doesItemWithPropertyNameExist(ctx, "low_range")) << "float32 is valid";
                    expect(!doesItemWithPropertyNameExist(ctx, "float64_number")) << "no float64";
                    expect(!doesItemWithPropertyNameExist(ctx, "int32_number")) << "no int32";
                    closePopupWithEscape(ctx);
                };

                "selecting an enum for a choice control disables enums with other variants"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlChoice", "targetA");
                    for (const char* property : {"shape", "other_shape", "color"}) {
                        expect(isPropertyCheckboxEnabled(ctx, property)) << property << " is enabled initially";
                    }

                    ctx->ItemClick("**/shape");
                    expect(isPropertyCheckboxEnabled(ctx, "other_shape")) << "selecting a Shape enum keeps the other Shape enum enabled";
                    expect(!isPropertyCheckboxEnabled(ctx, "color")) << "selecting a Shape enum disables a selection of Color enum";

                    ctx->ItemClick("**/color");
                    ctx->ItemClick("**/other_shape");
                    closePopupWithDone(ctx);
                    gState->waitUntil(ctx, "the UI is aware that the control has been connected", [] { return !getTargetMapForBlock("controlChoice").empty(); });
                    expect(targetMapHasExactly("controlChoice", {{"targetA", "shape"}, {"targetA", "other_shape"}})) << "both Shapes and not the Color are connected, target_map " << getTargetMapForBlock("controlChoice");
                };

                "a choice control which is already connected does not get incompatible enum types when making additional connections"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_compatibility.grc");
                    dragAndDropConnectToTargetAndProperty(ctx, editor, "controlChoice", "targetA", "shape");

                    dragAndDropControlToTargetAndUsePopupAsRef(ctx, editor, "controlChoice", "targetB");
                    expect(doesItemWithPropertyNameExist(ctx, "shape")) << "the same enum type is valid";
                    expect(doesItemWithPropertyNameExist(ctx, "other_shape")) << "the same enum type is valid";
                    expect(!doesItemWithPropertyNameExist(ctx, "color")) << "different enum type is disabled";
                    closePopupWithEscape(ctx);
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A UI control is operated from its block in the flowgraph");
            t->GuiFunc   = pageGuiFunc; // without the toolbar, so the block in the flowgraph is the only place where the control is drawn

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_dragdrop.grc");
                gState->waitUntil(ctx, "sink1 is not visible to start out", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", false); });

                gState->sendSetting("controlTrigger", {{"target_map", std::string("sink1:visible")}});
                gState->waitUntil(ctx, "controlTrigger -> sink1", [] {
                    const UiGraphBlock* trigger = findRootChildByName("controlTrigger");
                    return getTargetMapForBlock("controlTrigger") == "sink1:visible" && trigger != nullptr && trigger->blockSettings.value_or<std::string>("target_map", std::string{}) == "sink1:visible";
                });
                ctx->Yield(2); // the block resizes: the node editor needs two frames to settle

                "the button for the trigger is in the block itself"_test = [&] {
                    const ImRect button = canvasItemRect(ctx, "**/Trig");
                    expect(editor.nodeRectInCanvas(*findRootChildByName("controlTrigger")).Contains(button));
                };

                "pressing the button sets the targeted property"_test = [&] {
                    clickCanvasItem(ctx, editor, "**/Trig");
                    gState->waitUntil(ctx, "sink1 is visible", [] { return gState->blockHasBasicTypeKeyValuePair<bool>("sink1", "visible", true); });
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI-controlled properties in the block properties panel are marked as locked");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                openBlockPanel(ctx, editor, findRootChildByName("sinkA"));
                ctx->SetRef("//BlockControlsPanel");

                "a locked property shows the Unlink and Jump to control buttons in place of its editor"_test = [&] {
                    expect(gState->blockHasStringKeyValuePair("sinkA", "signal_name", "alpha")) << fatal;
                    expect(!ctx->ItemExists("**/##parameter_signal_name")) << "a locked property has no editor";
                    expect(ctx->ItemExists("**/Unlink##unlink_signal_name"));
                    expect(ctx->ItemExists("**/Jump to control##jumpToControl_signal_name"));
                    captureScreenshot(*ctx);
                };

                "the buttons of a locked property are on one line"_test = [&] {
                    const ImRect unlink = ctx->ItemInfo("**/Unlink##unlink_signal_name").RectFull;
                    const ImRect jump   = ctx->ItemInfo("**/Jump to control##jumpToControl_signal_name").RectFull;
                    expect(eq(unlink.Min.y, jump.Min.y));
                    expect(unlink.Max.x <= jump.Min.x) << "the buttons do not overlap";
                };

                "an unlocked property keeps its editor and has no Unlink or Jump to control button"_test = [&] {
                    expect(ctx->ItemExists("**/##parameter_signal_unit"));
                    expect(!ctx->ItemExists("**/Unlink##unlink_signal_unit"));
                    expect(!ctx->ItemExists("**/Jump to control##jumpToControl_signal_unit"));
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "ImPropertyReadout shouldn't cause a property to become locked in the properties edit panel");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&         editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_readout.grc");
                UiGraphBlock* sink   = findRootChildByName("sinkA");
                expect(sink != nullptr) << fatal << "sinkA not found";
                openBlockPanel(ctx, editor, sink);
                ctx->SetRef("//BlockControlsPanel");

                "block is connected to signal_quantity"_test = [&] { //
                    expect(sink->ownerGraph->uiControlledProperties(*sink).contains("signal_quantity")) << fatal;
                };

                "target property still has its editor and not the UI for a locked property"_test = [&] {
                    expect(ctx->ItemExists("**/##parameter_signal_quantity"));
                    expect(!ctx->ItemExists("**/Unlink##unlink_signal_quantity"));
                    expect(!ctx->ItemExists("**/Jump to control##jumpToControl_signal_quantity"));
                };

                "locking does still work for non-viewonly controls"_test = [&] {
                    expect(!ctx->ItemExists("**/##parameter_signal_name"));
                    expect(ctx->ItemExists("**/Unlink##unlink_signal_name"));
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Unlink opens a dialog to remove or edit UI control connections");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                "a single direct connection is removed without a dialog"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    openBlockPanel(ctx, editor, findRootChildByName("sinkA"));
                    clickLockedPropertyButton(ctx, editor, "**/Unlink##unlink_signal_quantity");
                    ctx->Yield();
                    expect(frontmostPopupId() == 0u) << "no dialog should appear for a single direct connection";
                    gState->waitUntil(ctx, "the entry has been removed from the control's target_map", [] { return getTargetMapForBlock("controlA").empty(); });
                    finishUiControlTest();
                };

                "if there is a glob type connection, then the unlink dialog should open"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    openBlockPanel(ctx, editor, findRootChildByName("sinkA"));
                    clickLockedPropertyButton(ctx, editor, "**/Unlink##unlink_signal_name");
                    ctx->SetRef("Modify Connections");
                    expect(ctx->ItemExists("**/##connected0")) << fatal << "the glob connection is shown in the dialog";

                    ctx->ItemClick("**/##connected0");
                    ctx->Yield(2);
                    captureScreenshot(*ctx);
                    expectStaysTrue(ctx, {"controlB"}, [] { return getTargetMapForBlock("controlB") == "*:signal_name"; }, "unchecking doesn't change the target_map, you have to press Done");
                    ctx->ItemClick("**/Cancel");
                    gState->waitUntil(ctx, "cancel closed the popup", [] { return frontmostPopupId() == 0u; });
                    ctx->SetRef("Test Window");
                    expectStaysTrue(ctx, {"controlB"}, [] { return getTargetMapForBlock("controlB") == "*:signal_name"; }, "if you press cancel, nothing is changed");

                    clickLockedPropertyButton(ctx, editor, "**/Unlink##unlink_signal_name");
                    ctx->SetRef("Modify Connections");
                    ctx->ItemClick("**/##connected0");
                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "pressing Done applies the changes", [] { return getTargetMapForBlock("controlB").empty(); });
                    finishUiControlTest();
                };

                "multiple direct connections open the dialog as well"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    openBlockPanel(ctx, editor, findRootChildByName("sinkB"));
                    clickLockedPropertyButton(ctx, editor, "**/Unlink##unlink_signal_quantity");
                    ctx->SetRef("Modify Connections");
                    expect(ctx->ItemExists("**/##connected0") && ctx->ItemExists("**/##connected1")) << fatal << "both connections are listed";

                    ctx->ItemClick("**/##connected0");
                    ctx->ItemClick("**/##connected1");
                    ctx->ItemClick("**/##connected1");
                    expectStaysTrue(ctx, {"controlC", "controlD"}, [] { return getTargetMapForBlock("controlC") == "sinkB:signal_quantity" && getTargetMapForBlock("controlD") == "sinkB:signal_quantity"; }, "checking/unchecking should not apply changes");
                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "the one deselected connection was removed", [] { return getTargetMapForBlock("controlC").empty() != getTargetMapForBlock("controlD").empty(); });
                    expect((getTargetMapForBlock("controlC") == "sinkB:signal_quantity") != (getTargetMapForBlock("controlD") == "sinkB:signal_quantity")) << "the connection that was still selected is still present";
                    finishUiControlTest();
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "jump to control functionality");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                "if there is only one ui control, it gets focused without a dialog"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    openBlockPanel(ctx, editor, findRootChildByName("sinkA"));
                    clickLockedPropertyButton(ctx, editor, "**/Jump to control##jumpToControl_signal_name");
                    ctx->Yield();
                    expect(frontmostPopupId() == 0u) << "a single controller needs no chooser";
                    waitForSettledView(ctx, editor);
                    expectBlockCenteredAtDefaultZoom(editor, "controlB");
                    finishUiControlTest();
                };

                "if there are multiple UI control blocks controlling a property, a dialog opens asking which one to jump to"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    openBlockPanel(ctx, editor, findRootChildByName("sinkB"));
                    clickLockedPropertyButton(ctx, editor, "**/Jump to control##jumpToControl_signal_quantity");
                    const ImGuiID popupId = getFrontmostPopupID(ctx);
                    ctx->SetRef(popupId);
                    expect(ctx->ItemExists("**/controlC") && ctx->ItemExists("**/controlD")) << fatal << "both controllers are in the popup";

                    ctx->ItemClick("**/controlC");
                    waitForSettledView(ctx, editor);
                    expectBlockCenteredAtDefaultZoom(editor, "controlC");
                    expect(frontmostPopupId() != 0u) << "if you select a controller to jump to, it does not close the popup";

                    ctx->ItemClick("**/controlD");
                    waitForSettledView(ctx, editor);
                    expectBlockCenteredAtDefaultZoom(editor, "controlD");

                    ctx->ItemClick("**/Done");
                    gState->waitUntil(ctx, "done closed the popup", [] { return frontmostPopupId() == 0u; });
                    ctx->SetRef("Test Window");
                    expect(frontmostPopupId() == 0u) << "Done closes the popup";
                    finishUiControlTest();
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI control blocks connections list");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                "the label of the only control block of a property"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    clickCanvasItem(ctx, editor, "**/sinkA.signal_quantity.controlA.label");
                    waitForSettledView(ctx, editor);
                    expectBlockCenteredAtDefaultZoom(editor, "controlA");
                    finishUiControlTest();
                };

                "when several control blocks control the same property, induvidual labels still work for jumping to control"_test = [ctx] {
                    for (const char* controlName : {"controlC", "controlD"}) {
                        auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                        clickCanvasItem(ctx, editor, std::format("**/sinkB.signal_quantity.{}.label", controlName).c_str());
                        waitForSettledView(ctx, editor);
                        expectBlockCenteredAtDefaultZoom(editor, controlName);
                        finishUiControlTest();
                    }
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Using connection indicator to unlink UI control");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                "a single direct connection is removed immediately"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    moveMouseToCanvasItem(ctx, editor, "**/sinkA.signal_quantity.controlA.unlink");
                    ctx->MouseDown(ImGuiMouseButton_Left);
                    ctx->Yield();
                    captureScreenshot(*ctx);
                    expectStaysTrue(ctx, {"controlA"}, [] { return getTargetMapForBlock("controlA") == "sinkA:signal_quantity"; }, "button should be act on release not act on press");
                    ctx->MouseUp(ImGuiMouseButton_Left);
                    ctx->Yield();
                    expect(frontmostPopupId() == 0u) << "no dialog should happen";
                    gState->waitUntil(ctx, "entry has been removed from target_map", [] { return getTargetMapForBlock("controlA").empty(); });
                    finishUiControlTest();
                };

                "if there's a glob connection, then we open the ModifyConnections popup and let the user handle it explicitly"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    expect(editor._editPaneContext.selectedBlock() == nullptr) << fatal << "the block panel is closed";
                    clickCanvasItem(ctx, editor, "**/sinkA.signal_name.controlB.unlink");
                    ctx->SetRef("Modify Connections");
                    expect(ctx->ItemExists("**/##connected0")) << fatal << "the glob connection is shown in the dialog";
                    ctx->ItemClick("**/##connected0");
                    ctx->ItemClick("**/Done");
                    ctx->SetRef("Test Window");
                    gState->waitUntil(ctx, "pressing Done applies the changes", [] { return getTargetMapForBlock("controlB").empty(); });
                    finishUiControlTest();
                };

                "if there's multiple non-glob connections, it also open the Modify Connections dialog"_test = [ctx] {
                    auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                    clickCanvasItem(ctx, editor, "**/sinkB.signal_quantity.controlD.unlink");
                    ctx->SetRef("Modify Connections");
                    expect(ctx->ItemExists("**/##connected0") && ctx->ItemExists("**/##connected1")) << fatal << "both connections are listed";
                    ctx->ItemClick("**/Cancel");
                    ctx->SetRef("Test Window");
                    expectStaysTrue(ctx, {"controlC", "controlD"}, [] { return getTargetMapForBlock("controlC") == "sinkB:signal_quantity" && getTargetMapForBlock("controlD") == "sinkB:signal_quantity"; }, "Cancel should cancel the operation");
                    finishUiControlTest();
                };
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "list of targets with unlink buttons drawn below UI control blocks");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");

                static constexpr const char* specificTargetUnlinkButton = "**/controlA.target.sinkA:signal_quantity.unlink";
                static constexpr const char* globTargetUnlinkButton     = "**/controlB.target.*:signal_name.unlink";

                "the target list is drawn below the control block, within its horizontal extent"_test = [&] {
                    const ImRect button = canvasItemRect(ctx, specificTargetUnlinkButton);
                    const ImRect node   = editor.nodeRectInCanvas(*findRootChildByName("controlA"));
                    expect(ge(button.Min.y, node.Max.y)) << "drawn below the block";
                    expect(ge(button.Min.x, node.Min.x) && le(button.Max.x, node.Max.x)) << "drawn between the min and max X of the block";
                };

                "pressing the line above the dot of a target removes that entry from the target_map"_test = [&] {
                    clickCanvasItem(ctx, editor, specificTargetUnlinkButton);
                    gState->waitUntil(ctx, "the entry naming a block has been removed", [] { return getTargetMapForBlock("controlA").empty(); });
                    clickCanvasItem(ctx, editor, globTargetUnlinkButton);
                    gState->waitUntil(ctx, "the glob entry has been removed", [] { return getTargetMapForBlock("controlB").empty(); });
                    expect(getTargetMapForBlock("controlC") == "sinkB:signal_quantity" && getTargetMapForBlock("controlD") == "sinkB:signal_quantity") << "other control blocks keep their targets";
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI control drag handle");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");

                const UiGraphBlock* control = findRootChildByName("controlA");
                expect(control != nullptr) << fatal;

                "even if there are not control targets, the handle is still present"_test = [&] {
                    clickCanvasItem(ctx, editor, "**/controlA.target.sinkA:signal_quantity.unlink");
                    expect(gState->waitUntil(ctx, "the target has been removed", [] { return getTargetMapForBlock("controlA").empty(); })) << fatal;
                    expect(gState->waitUntil(ctx, "the line segment of the target is gone", [&] { return !ctx->ItemExists("**/controlA.target.sinkA:signal_quantity.unlink"); }));
                    expect(ge(canvasItemRect(ctx, "**/controlA.uiDragHandle").Min.y, editor.nodeRectInCanvas(*control).Max.y)) << "below the block";
                    captureScreenshot(*ctx);
                };

                "drag the drag handle to begin making a connection"_test = [&] {
                    pressAndHoldUiControlDragHandle(ctx, editor, control);
                    ctx->MouseMoveToPos(nodeCentreOnScreen(editor, control));
                    ctx->MouseUp(ImGuiMouseButton_Left);
                    expect(gState->waitUntil(ctx, "the drag has ended", [&] { return !editor._blockDragConnect.has_value(); }));
                    expect(frontmostPopupId() == 0u) << "no property selector opens";
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Filter and Remove filter actions");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto&               editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                const UiGraphBlock* sink   = findRootChildByName("sinkA");
                expect(sink != nullptr) << fatal;

                "filter a block from its context menu"_test = [&] {
                    expect(editor._filterBlock == nullptr) << fatal << "no filter is set after loading";
                    clickInBlockContextMenu(ctx, editor, sink, "Filter");
                    expect(editor._filterBlock == sink) << fatal;
                    expect(frontmostPopupId() == 0u) << "the menu closes";
                    captureScreenshot(*ctx);
                };

                "remove filter context menu item is present for filtered block"_test = [&] {
                    clickInBlockContextMenu(ctx, editor, sink, "Remove filter");
                    expect(editor._filterBlock == nullptr) << fatal;
                };

                "remove filter context menu option when right clicking background of flowgraph"_test = [&] {
                    expect(editor._filterBlock == nullptr) << fatal;
                    ctx->SetRef(rightClickBackgroundAndReturnContextMenu(ctx, editor));
                    expect(!ctx->ItemExists("Remove filter"));
                    ctx->PopupCloseAll();
                    ctx->Yield();

                    clickInBlockContextMenu(ctx, editor, sink, "Filter");
                    expect(editor._filterBlock == sink) << fatal;
                    ctx->SetRef(rightClickBackgroundAndReturnContextMenu(ctx, editor));
                    ctx->ItemClick("Remove filter");
                    ctx->Yield();
                    ctx->SetRef("Test Window");
                    expect(editor._filterBlock == nullptr);
                    expect(frontmostPopupId() == 0u) << "context menu closed";
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Block menu button");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&               editor     = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                const UiGraphBlock* sink       = findRootChildByName("sinkA");
                const char*         menuButton = "**/sinkA.menuButton";
                expect(sink != nullptr) << fatal;

                "blocks have menu button"_test = [&] {
                    for (const char* blockName : {"sinkA", "sinkB", "controlA"}) {
                        expect(ctx->ItemExists(std::format("**/{}.menuButton", blockName).c_str())) << blockName;
                    }
                };

                "opening menu with left click"_test = [&] {
                    editor._editPaneContext.setSelectedBlock(nullptr, nullptr);
                    ctx->Yield();
                    clickCanvasItem(ctx, editor, menuButton);
                    const ImGuiID contextMenuId = frontmostPopupId();
                    expect(contextMenuId != 0u) << fatal << "the menu opens";
                    expect(eq(editor._selectedBlockUniqueName, sink->blockUniqueName));
                    expect(!editor._editPaneContext.selectedBlock()) << "clicking the button does not select the block";

                    ctx->SetRef(contextMenuId);
                    ctx->ItemClick("Filter");
                    ctx->Yield();
                    ctx->SetRef("Test Window");
                    expect(editor._filterBlock == sink) << "the menu is the block context menu";
                    expect(frontmostPopupId() == 0u) << "the menu closes";
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A page of the block context menu sheet closes when the selected block stops drawing it");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                gr::on_scope_exit restoreStyle                 = [] { LookAndFeel::mutableInstance().choiceMenuStyle = ChoiceMenuStyle::Desktop; };
                LookAndFeel::mutableInstance().choiceMenuStyle = ChoiceMenuStyle::Sheet;

                auto&               editor          = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                const UiGraphBlock* signalGenerator = findRootChildByName("signalGenerator1");
                const UiGraphBlock* clockSource     = findRootChildByName("clockSource1");
                expect(signalGenerator != nullptr && clockSource != nullptr) << fatal;
                gState->dashboard->session.graphModel.requestAvailableBlocksTypesUpdate();
                gState->waitUntil(ctx, "the signal generator has more than one parametrization, so its menu has a \"Change type to...\" page", [signalGenerator] {
                    const auto parametrizations = gState->dashboard->session.graphModel.availableParametrizationsFor(signalGenerator->blockTypeName).availableParametrizations;
                    return parametrizations != nullptr && parametrizations->size() > 1UZ;
                });
                expect(!gState->dashboard->session.graphModel.availableParametrizationsFor(clockSource->blockTypeName).availableParametrizations) << fatal << "the clock source has no \"Change type to...\" page";

                const auto isMenuOpenAndStill = [] { return frontmostPopupWindow() != nullptr && !gr::od::detail::isAnyPopupSheetAnimating(); };
                const auto isPageShown        = [ctx] { return ctx->ItemExists(gr::od::detail::kSheetBackButtonLabel); }; // the root page has no back button

                clickNode(ctx, editor, signalGenerator, ImGuiMouseButton_Right);
                gState->waitUntil(ctx, "the block context menu sheet is open and does not move", isMenuOpenAndStill);
                ctx->SetRef(frontmostPopupWindow());
                ctx->ItemClick("**/Change type to...");
                gState->waitUntil(ctx, "the \"Change type to...\" page is shown", [&] { return isMenuOpenAndStill() && isPageShown(); });

                editor._selectedBlockUniqueName = clockSource->blockUniqueName;
                gState->waitUntil(ctx, "the root page is shown", [&] { return isMenuOpenAndStill() && !isPageShown(); });
                expect(!ctx->ItemExists("**/Change type to..."));
                expect(ctx->ItemExists("**/Filter"));

                ctx->ItemClick(gr::od::detail::kSheetCloseButtonLabel);
                gState->waitUntil(ctx, "the block context menu sheet is closed", [] { return frontmostPopupWindow() == nullptr; });
                ctx->SetRef("Test Window");
                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "change block type via submenu");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto&               editor          = loadUiControlGraph(ctx, "examples/qa_uicontrol_connections.grc");
                const UiGraphBlock* signalGenerator = findRootChildByName("signalGenerator1");
                expect(signalGenerator != nullptr) << fatal;
                UiGraphModel& graphModel = gState->dashboard->session.graphModel;
                graphModel.requestAvailableBlocksTypesUpdate();
                gState->waitUntil(ctx, "parameterizations are visible", [&graphModel, signalGenerator] {
                    const auto parametrizations = graphModel.availableParametrizationsFor(signalGenerator->blockTypeName).availableParametrizations;
                    return parametrizations != nullptr && parametrizations->size() > 1UZ;
                });
                const auto        typeParameters        = graphModel.availableParametrizationsFor(signalGenerator->blockTypeName);
                const auto        otherParametrization  = std::ranges::find_if(*typeParameters.availableParametrizations, [&typeParameters](const std::string& parametrization) { return parametrization != typeParameters.parametrization; });
                const std::string chosenParametrization = *otherParametrization;
                const std::string chosenTypeName        = typeParameters.baseType + chosenParametrization;

                clickNode(ctx, editor, signalGenerator, ImGuiMouseButton_Right);
                openSubmenuOfBlockContextMenu(ctx, "Change type to...");
                ctx->ItemClick(chosenParametrization.c_str());
                ctx->SetRef("Test Window");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlockReplaced)) << fatal;
                expect(gState->waitUntil(ctx, "the graph model reflects requested block changes", [&chosenTypeName] {
                    const UiGraphBlock* block = findRootChildByName("signalGenerator1");
                    return block != nullptr && block->blockTypeName == chosenTypeName;
                }));

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "the settings pane changes the type of a block inside a subgraph through its own scheduler");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                gState->enterSubgraphEditor();
                auto&         editor     = gState->flowgraphPage.currentEditor();
                UiGraphModel& graphModel = gState->dashboard->session.graphModel;
                UiGraphBlock* generator  = findRootChildByName("subgraphSignalGenerator");
                expect(generator != nullptr) << fatal;
                graphModel.requestAvailableBlocksTypesUpdate();
                gState->waitUntil(ctx, "parameterizations are visible", [&graphModel, generator] {
                    const auto parametrizations = graphModel.availableParametrizationsFor(generator->blockTypeName).availableParametrizations;
                    return parametrizations != nullptr && parametrizations->size() > 1UZ;
                });
                const auto        typeParameters        = graphModel.availableParametrizationsFor(generator->blockTypeName);
                const std::string chosenParametrization = *std::ranges::find_if(*typeParameters.availableParametrizations, [&typeParameters](const std::string& parametrization) { return parametrization != typeParameters.parametrization; });

                const auto        owners        = ownersFor(*generator);
                std::string       replaceSentTo = "none";
                gr::on_scope_exit restoreSend   = [&graphModel, original = graphModel.sendMessage] { graphModel.sendMessage = original; };
                graphModel.sendMessage          = [&replaceSentTo, forward = graphModel.sendMessage](gr::Message message) {
                    if (gr::message::endpoint(message) == gr::scheduler::property::kReplaceBlock) {
                        replaceSentTo = std::string(gr::message::serviceName(message));
                    }
                    forward(std::move(message));
                };

                openBlockPanel(ctx, editor, generator);
                const ImGuiWindow* settings = blockPanelWindow("Settings");
                expect(settings != nullptr) << fatal;
                ctx->SetRef(settings->ID);
                ctx->ItemClick("##baseTypeCombo");
                ctx->ItemClick(std::format("//$FOCUSED/{}", chosenParametrization).c_str());
                ctx->SetRef("Test Window");
                gState->waitUntil(ctx, "the replacement is sent", [&replaceSentTo] { return replaceSentTo != "none"; });
                expect(owners.has_value() && eq(replaceSentTo, owners->scheduler)) << "the replacement goes to the block's own scheduler, not to every scheduler";

                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "hovering a block dims the links off its signal path, and leaving restores them");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGraph(ctx, 2UZ);
                waitForSettledView(ctx, editor);
                const UiGraphBlock* hovered   = findRootChildByName("source0");
                const UiGraphBlock* otherSink = findRootChildByName("sink1");
                expect(hovered != nullptr && otherSink != nullptr) << fatal;
                const auto linkAlphaInto = [&editor](const UiGraphBlock* destination) {
                    const auto  edge = std::ranges::find_if(destination->parentBlock->childEdges, [destination](const UiGraphEdge& candidate) { return candidate.getBlock(UiGraphPort::Role::Destination) == destination; });
                    const auto* link = imw::node_editor::toEditorContextInternal(editor._editorPtr)->FindLink(ax::NodeEditor::LinkId(std::to_address(edge)));
                    return link == nullptr ? 0.f : ImGui::ColorConvertU32ToFloat4(link->m_Color).w;
                };
                const float restingAlpha = linkAlphaInto(otherSink);
                expect(restingAlpha > 0.f) << fatal;

                ctx->MouseMoveToPos(nodeCentreOnScreen(editor, hovered));
                expect(gState->waitUntil(ctx, "the other pair's link is dimmed", [&] { return linkAlphaInto(otherSink) < restingAlpha; }));
                expect(eq(linkAlphaInto(findRootChildByName("sink0")), restingAlpha)) << "the hovered block's own link stays";

                ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor));
                expect(gState->waitUntil(ctx, "the other pair's link is restored", [&] { return linkAlphaInto(otherSink) == restingAlpha; }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "a refused replacement marks its block, and its group, until the block itself is selected");
            t->GuiFunc   = pageGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadSubgraph();
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                UiGraphModel& graphModel = gState->dashboard->session.graphModel;
                UiGraphBlock* sink       = graphModel.recursiveFindBlockByName("gr::basic::DataSink<float32>").block;
                const auto    group      = std::ranges::find_if(gState->blocks(), [](const auto& block) { return block->isScheduler(); });
                expect(sink != nullptr && group != gState->blocks().end()) << fatal;
                const auto owner = ownersFor(*sink);
                expect(owner.has_value()) << fatal;

                graphModel.sendMessage(replaceBlockMessage(*owner, *sink, "gr::basic::NoSuchSink<float32>", {}));
                expect(gState->waitUntil(ctx, "the scheduler's refusal marks the sink", [sink] { return !sink->errorText.empty(); })) << fatal;
                sink->errorSinceSeconds -= static_cast<double>(LookAndFeel::instance().flowgraph.errorPulseSeconds);

                auto& rootEditor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, rootEditor);
                captureScreenshot(*ctx, "//Test Window");
                rootEditor.selectBlock(**group);
                expect(!sink->errorText.empty()) << "selecting the group leaves the mark of the block inside";

                gState->enterSubgraphEditor();
                auto& innerEditor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, innerEditor);
                UiGraphBlock* shownSink = findRootChildByName("gr::basic::DataSink<float32>");
                expect(shownSink == sink) << fatal << "entering keeps the block and its mark";
                ctx->Yield(2);
                captureScreenshot(*ctx, "//Test Window");
                innerEditor.selectBlock(*sink);
                expect(sink->errorText.empty()) << "selecting the block clears its mark";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "UI control blocks stay in the root graph when a selection which contains them is grouped");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) { // NOSONAR test lambda length
                auto& editor = loadUiControlGraph(ctx, "examples/qa_uicontrol_dragdrop.grc");

                constexpr std::array regularBlockNames{"clockSource1", "signalGenerator1", "sink1"};
                constexpr std::array controlBlockNames{"controlNumber", "controlToggle", "controlText", "controlText2", "controlTrigger", "controlChoice", "readout"};
                const auto           uniqueNamesOf = [](const auto& blockNames) {
                    std::vector<std::string> uniqueNames;
                    for (const char* blockName : blockNames) {
                        const UiGraphBlock* block = findRootChildByName(blockName);
                        expect(block != nullptr) << fatal << blockName << " is in the root graph before grouping";
                        uniqueNames.push_back(block->blockUniqueName);
                    }
                    return uniqueNames;
                };
                const std::vector<std::string> regularUniqueNames = uniqueNamesOf(regularBlockNames);
                const std::vector<std::string> controlUniqueNames = uniqueNamesOf(controlBlockNames);

                selectAllVisibleNodes(ctx, editor);
                auto selectedUniqueNames = editor.selectedBlockUniqueNames();
                auto allUniqueNames      = regularUniqueNames;
                allUniqueNames.insert(allUniqueNames.end(), controlUniqueNames.cbegin(), controlUniqueNames.cend());
                std::ranges::sort(selectedUniqueNames);
                std::ranges::sort(allUniqueNames);
                expect(selectedUniqueNames == allUniqueNames) << fatal << "selection should include the UI control blocks";

                clickInBlockContextMenu(ctx, editor, findRootChildByName("signalGenerator1"), "Group (Ctrl+G)");
                expect(gState->waitForReplies(ctx, gr::scheduler::property::kBlocksGrouped)) << fatal << "the scheduler reports that grouping was successful";

                gState->waitUntil(ctx, "non-ui blocks have been grouped normally", [&regularUniqueNames] {
                    UiGraphBlock* subgraph = findSubgraphInCurrentRoot();
                    return subgraph && std::ranges::all_of(regularUniqueNames, [subgraph](const std::string& uniqueName) { //
                        return subgraph->findBlockByUniqueName(uniqueName) != nullptr && findRootChildByUniqueName(uniqueName) == nullptr;
                    });
                });

                UiGraphBlock* subgraph = findSubgraphInCurrentRoot();
                for (const std::string& uniqueName : controlUniqueNames) {
                    const UiGraphBlock* control = findRootChildByUniqueName(uniqueName);
                    expect(control != nullptr) << fatal << uniqueName << " is a ui control which is a child of the root graph";
                    expect(subgraph->findBlockByUniqueName(uniqueName) == nullptr) << uniqueName << " is a ui control which is not present in the subgraph created by grouping";
                }
                expect(eq(gState->currentRootBlock().childBlocks.size(), controlBlockNames.size() + 1UZ)) << "the root graph holds the UI control blocks and the new subgraph";

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A chain with only one stored position grows from that block, each block right of its source");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gState->reloadFromYamlString(R"(blocks:
  - { id: "gr::basic::DataSink<float32>", parameters: { name: after } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: second } }
  - { id: "gr::testing::Copy<float32>", parameters: { name: first } }
  - { id: "gr::basic::SignalGenerator<float32>", parameters: { name: source, ui_constraints: { x: !!float32 40, y: !!float32 60 } } }
connections:
  - [source, 0, first, 0]
  - [first, 0, second, 0]
  - [second, 0, after, 0]
dashboard: { sources: [], plots: [] }
)");
                gState->waitForScheduler(ctx);
                gState->waitUntil(ctx, "the graph has blocks", [] { return gState->hasBlocks(); });
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                const auto rectOf = [&editor](std::string_view name) { return editor.nodeRectInCanvas(*blockNamed(name)); };
                expect(eq(rectOf("source").Min.x, 40.f) and eq(rectOf("source").Min.y, 60.f)) << "the stored position stays";
                for (const auto& [from, to] : {std::pair{"source", "first"}, std::pair{"first", "second"}, std::pair{"second", "after"}}) {
                    expect(gt(rectOf(to).Min.x, rectOf(from).Max.x)) << to << "right of" << from;
                }
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "An opening region pushes only the blocks in its way, and folding puts them back exactly, whichever region folds first");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto&      editor = loadTwoFoldedRegions(ctx);
                const auto closed = placesOnCanvas(editor);

                openOrFold(ctx, editor, "one");
                const auto oneOpen = placesOnCanvas(editor);
                expect(oneOpen.at("one") == closed.at("one")) << "the frame starts where the folded block was";
                expect(oneOpen.at("source") == closed.at("source")) << "nothing in the way";
                expect(gt(oneOpen.at("two").first, closed.at("two").first) and eq(oneOpen.at("two").second, closed.at("two").second)) << "pushed to the right";
                expect(gt(oneOpen.at("below").second, closed.at("below").second) and eq(oneOpen.at("below").first, closed.at("below").first)) << "pushed down";
                expectNoOutsideBlockOnFrame(editor, gState->currentRootBlock(), *blockNamed("one"));

                openOrFold(ctx, editor, "two");
                for (const std::string_view region : {"one", "two"}) {
                    expectNoOutsideBlockOnFrame(editor, gState->currentRootBlock(), *blockNamed(region));
                }
                showWholeGraph(ctx, editor);
                captureScreenshot(*ctx, "//Fit Window");

                openOrFold(ctx, editor, "one");
                expectNoOutsideBlockOnFrame(editor, gState->currentRootBlock(), *blockNamed("two"));
                openOrFold(ctx, editor, "two");
                expect(placesOnCanvas(editor) == closed);
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "After an open group is ungrouped, opening and folding another puts its neighbours back where they stood then");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGroupsInGroup(ctx);
                openOrFold(ctx, editor, "one");
                clickInOpenRegionMenu(ctx, editor, *blockNamed("one"), "Ungroup (Ctrl+Shift+G)");
                expect(gState->waitUntil(ctx, "the group's blocks are the root's", [] { return blockNamed("one") == nullptr && blockNamed("first") != nullptr && blockNamed("first")->parentBlock == &gState->currentRootBlock(); })) << fatal;
                waitForSettledView(ctx, editor);
                const auto ungrouped = placesOnCanvas(editor);
                openOrFold(ctx, editor, "two");
                expectNoOutsideBlockOnFrame(editor, gState->currentRootBlock(), *blockNamed("two"));
                openOrFold(ctx, editor, "two");
                expect(placesOnCanvas(editor) == ungrouped);
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A group whose stored positions overlap is laid out when it opens in place");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGroupsInGroup(ctx);
                openOrFold(ctx, editor, "one");
                expect(!editor.nodeRectInCanvas(*blockNamed("first")).Overlaps(editor.nodeRectInCanvas(*blockNamed("second"))));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A region inside a group opened in place is one block, whose menu peeks into it");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadGroupsInGroup(ctx);
                openOrFold(ctx, editor, "two");
                showWholeGraph(ctx, editor);
                clickInBlockContextMenu(ctx, editor, blockNamed("region"), "Peek (hold Space)");
                expect(gState->waitUntil(ctx, "the loupe shows the interior", [ctx] { return ctx->ItemExists("//##peek loupe/##peek interior"); }));
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Inside an entered group its own blocks export their ports to it, those of a group opened there do not");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& root = loadGroupsInGroup(ctx);
                root.requestGraphEdit(gState->dashboard->session.graphModel.recursiveFindBlockByName("two").block);
                expect(gState->waitUntil(ctx, "the group is entered", [] { return gState->flowgraphPage.editorCount() == 2UZ; })) << fatal;
                auto& editor = gState->flowgraphPage.currentEditor();
                waitForSettledView(ctx, editor);
                showWholeGraph(ctx, editor);
                for (const auto& [name, isExportable] : {std::pair{"beside", true}, std::pair{"body", false}}) {
                    clickNode(ctx, editor, blockNamed(name), ImGuiMouseButton_Right);
                    expect(gState->waitUntil(ctx, "the menu is open", [] { return frontmostPopupId() != 0; })) << fatal;
                    ctx->SetRef(frontmostPopupId());
                    expect(eq(ctx->ItemExists("Exported output ports..."), isExportable)) << name;
                    ctx->PopupCloseAll();
                    ctx->SetRef("Test Window");

                    const ImVec2 pin = pinCentreOnScreen(editor, &blockNamed(name)->_outputPorts.front());
                    ctx->MouseMoveToPos(pin);
                    ctx->MouseDown();
                    ctx->MouseMoveToPos(findEmptySpotInFlowgraph(editor));
                    ctx->Yield(2);
                    expect(eq(editor._draggingPinExportRequest.has_value(), isExportable)) << name << "dragged off its frame";
                    ctx->MouseMoveToPos(pin);
                    ctx->MouseUp();
                    ctx->Yield(2);
                }
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "A block dragged while a region is open stays where it was dropped when the region folds, and the others glide back");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit atOnceAgain                            = [] { LookAndFeel::mutableInstance().flowgraph.makeRoomSeconds = 0.f; };
                LookAndFeel::mutableInstance().flowgraph.makeRoomSeconds = .1f;

                auto&      editor = loadTwoFoldedRegions(ctx);
                const auto closed = placesOnCanvas(editor);
                openOrFold(ctx, editor, "one");
                showWholeGraph(ctx, editor);
                const ImVec2 below = nodeCentreOnScreen(editor, blockNamed("below"));
                ctx->MouseMoveToPos(below);
                ctx->MouseDown(ImGuiMouseButton_Left);
                ctx->MouseMoveToPos(below + ImVec2{40.f, 10.f});
                ctx->MouseUp(ImGuiMouseButton_Left);
                ctx->Yield(2);
                const auto dropped = placesOnCanvas(editor).at("below");
                expect(gt(dropped.first, closed.at("below").first)) << "dragged" << fatal;

                openOrFold(ctx, editor, "one");
                auto expected     = closed;
                expected["below"] = dropped;
                expect(placesOnCanvas(editor) == expected);
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "Stored positions that overlap are laid out on load");
            t->GuiFunc   = fitGuiFunc;
            t->TestFunc  = [](ImGuiTestContext* ctx) {
                auto& editor = loadGraph(ctx, 4UZ, Stored::stacked);
                waitForSettledView(ctx, editor);
                editor.makeCurrent();
                std::vector<ImRect> rects;
                for (const auto& block : gState->blocks()) {
                    const auto id = ax::NodeEditor::NodeId(block.get());
                    rects.emplace_back(ax::NodeEditor::GetNodePosition(id), ax::NodeEditor::GetNodePosition(id) + ax::NodeEditor::GetNodeSize(id));
                }
                const bool overlapping = std::ranges::any_of(rects, [&](const ImRect& a) { return std::ranges::any_of(rects, [&](const ImRect& b) { return &a != &b && a.Overlaps(b); }); });
                expect(!overlapping) << "no two blocks overlap";
                expect(allNodesInView(editor)) << "laid out and fitted";
                gState->stopScheduler();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "One graph with and without editor controls, as loaded and after a relayout");
            t->GuiFunc   = fitGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                for (const bool showControls : {true, false}) {
                    gState->flowgraphPage.showEditorControls = showControls;
                    auto& editor                             = loadGraph(ctx, 8UZ, Stored::scattered);
                    waitForSettledView(ctx, editor);

                    const auto stored = [] {
                        std::vector<ImVec2> positions;
                        for (const auto& block : gState->blocks()) {
                            positions.emplace_back(block->storedXY ? ImVec2(block->storedXY->x, block->storedXY->y) : ImVec2(-1.f, -1.f));
                        }
                        return positions;
                    }();
                    expect(nodePositions(editor) == stored) << "as loaded: blocks keep their stored positions, not arranged";
                    expect(approx(viewZoom(editor), 1.f, 1e-3f)) << "as loaded: not fitted";
                    captureScreenshot(*ctx, "Fit Window");

                    gState->flowgraphPage.requestRelayout();
                    waitForSettledView(ctx, editor);
                    expect(nodePositions(editor) != stored) << "after the relayout the blocks are arranged";
                    expect(allNodesInView(editor)) << "after the relayout the whole graph is visible";
                    if (showControls) {
                        expect(allNodesAboveButtonBar(editor, 53.f)) << "the button bar covers no block";
                    }
                    captureScreenshot(*ctx, "Fit Window");

                    gState->stopScheduler();
                }
                gState->flowgraphPage.showEditorControls = true;
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "we can draw valid imgui slider for values with min/max ranges, regression test");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "doubleToNumericLimit");

                "control exists"_test = [&] { expect(ctx->ItemExists("**/##parameter_value")); };

                finishUiControlTest();
            };
        }

        for (const bool onPhone : {false, true}) {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", onPhone ? "On a phone, the block panel edits a stored context without applying it, Activate applies what it showed, and an edit while it applies is kept" : "the block panel edits a stored context without applying it, Activate applies what it showed, and an edit while it applies is kept");
            t->GuiFunc   = uiControlGuiFunc;
            if (onPhone) {
                t->GuiFunc = [](ImGuiTestContext* ctx) {
                    LookAndFeel::mutableInstance()._isTouchscreenPrimaryPointer = true;
                    phoneGuiFunc(ctx);
                };
            }

            t->TestFunc = [](ImGuiTestContext* ctx) {
                gr::on_scope_exit restore = [] { LookAndFeel::mutableInstance().readTouchscreenDevices(); };
                auto&             editor  = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "doubleToNumericLimit");
                UiGraphBlock* block      = findRootChildByName("doubleToNumericLimit");
                const auto    running    = [] { return gState->setting("doubleToNumericLimit", "value").value_or(0.); };
                const auto    shownValue = [block] { return gr::getProperty<double>(block->blockSettings, "value").value_or(0.); };
                const auto    pick       = [&](const char* context) {
                    ctx->SetRef(blockPanelWindow("Settings")->ID);
                    ctx->ItemClick("##editedContext");
                    ctx->ItemClick(std::format("//$FOCUSED/{}", context).c_str());
                    ctx->SetRef("//BlockControlsPanel");
                    ctx->Yield(2);
                };
                const auto typeValue = [&](const char* value) {
                    ctx->ItemClick("**/##parameter_value", ImGuiMouseButton_Right);
                    ctx->KeyCharsReplaceEnter(value);
                };
                const auto activate = [&](std::string_view context) {
                    ctx->SetRef(blockPanelWindow("Settings")->ID);
                    ctx->ItemClick("Activate");
                    ctx->SetRef("//BlockControlsPanel");
                    expect(gState->waitUntil(ctx, "the block switches", [block, context] { return block->activeContext.context == context; })) << fatal;
                };
                typeValue("2");
                expect(gState->waitUntil(ctx, "an edit of the default context applies", [&] { return running() == 2.; })) << fatal;
                block->addContext("calibration");
                expect(gState->waitUntil(ctx, "the block lists the new context", [block] { return std::ranges::contains(block->contexts, std::string("calibration"), &UiGraphBlock::ContextTime::context); })) << fatal;

                pick("calibration");
                expect(editor._editPaneContext.editedContext == std::optional<std::string>("calibration")) << fatal << "the panel edits the chosen context";
                expect(gState->waitUntil(ctx, "its values arrive", [block] { return block->storedSettings.contains("calibration") && block->storedSettings.at("calibration").settings.has_value(); })) << fatal;
                typeValue("5");
                expect(gState->waitUntil(ctx, "the edit is stored for that context", [block] { return gr::getProperty<double>(*block->storedSettings.at("calibration").settings, "value").value_or(0.) == 5.; })) << fatal;
                expect(eq(running(), 2.)) << "and does not apply";
                captureScreenshot(*ctx, "//BlockControlsPanel");
                const auto  belowRowsTop       = [ctx] { return ctx->ItemInfo("**/Reset all").RectFull.Min.y; };
                const bool  showsAllRows       = !LookAndFeel::instance()._isTouchscreenPrimaryPointer; // a phone's panel scrolls through a few
                const float storedBelowRowsTop = showsAllRows ? belowRowsTop() : 0.f;
                if (!showsAllRows) {
                    const ImGuiWindow* settings = blockPanelWindow("Settings");
                    expect(gt(settings->ScrollMax.y, 0.f)) << fatal << "the phone's panel scrolls";
                    ctx->ScrollToBottom(settings->ID);
                    expect(le(ctx->ItemInfo("**/Reset all").RectFull.Max.y + ImGui::GetFrameHeight(), settings->InnerRect.Max.y)) << "scrolled to the end, the last button keeps clear of the row the status bar takes";
                    ctx->ScrollToTop(settings->ID);
                }

                activate("calibration");
                expect(gState->waitUntil(ctx, "the panel shows what applies", [&] { return shownValue() == 5. && running() == 5.; })) << "what it showed before";
                expect(!showsAllRows || belowRowsTop() == storedBelowRowsTop) << "the rows keep their places when the context they edit starts to apply, so a click meant for one lands on it";
                ctx->Yield(2);
                expect(!ctx->ItemExists("**/Activate")) << "nothing left to activate";

                typeValue("7");
                expect(gState->waitUntil(ctx, "an edit while it applies applies", [&] { return running() == 7.; })) << fatal;
                pick("Default");
                activate("");
                expect(gState->waitUntil(ctx, "the default's value applies again", [&] { return shownValue() == 2. && running() == 2.; })) << fatal;
                pick("calibration");
                activate("calibration");
                expect(gState->waitUntil(ctx, "the context applies again", [&] { return running() != 2.; }));
                expect(eq(running(), 7.)) << "with the edit made while it applied";
                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "a context is added from FAIR selector fields, and one as specific as a stored one is refused naming it");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "doubleToNumericLimit");
                UiGraphBlock* block      = findRootChildByName("doubleToNumericLimit");
                const auto    openAdding = [&] {
                    ctx->SetRef(blockPanelWindow("Settings")->ID);
                    ctx->ItemClick("\uf0fe");
                    ctx->SetRef("//Add Context");
                };

                openAdding();
                ctx->ItemClick("FAIR selector");
                ctx->ItemInputValue("**/C (-1: any)", 1);
                ctx->ItemInputValue("**/S (-1: any)", 2);
                expect(ctx->WindowInfo("//Add Context").Window != nullptr) << fatal << "Enter in a selector field keeps the dialog open";
                ctx->ItemClick("Ok");
                expect(gState->waitUntil(ctx, "the block stores the selector", [block] { return std::ranges::contains(block->contexts, std::string("FAIR.SELECTOR.C=1:S=2"), &UiGraphBlock::ContextTime::context); })) << fatal;
                expect(editor._editPaneContext.editedContext == std::optional<std::string>("FAIR.SELECTOR.C=1:S=2")) << "the panel edits the new context";

                openAdding();
                ctx->ItemClick("##contextName");
                ctx->KeyCharsReplace("FAIR.SELECTOR.S=2:C=1");
                ctx->Yield(2);
                expect((ctx->ItemInfo("Ok").ItemFlags & ImGuiItemFlags_Disabled) != 0) << "the same selector spelled otherwise cannot be added";
                captureScreenshot(*ctx, "//Add Context");
                ctx->ItemClick("Cancel");
                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "the block panel places the editor below the preview and from its left edge, beside and below the graph");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                const auto rectOfWindow = [](const ImGuiWindow* window) { return window != nullptr ? ImRect(window->Pos, window->Pos + window->Size) : ImRect{}; };
                auto&      editor       = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "doubleToNumericLimit");

                const auto editorBelowPreviewFromItsLeftEdge = [&] {
                    const ImRect preview     = rectOfWindow(blockPanelWindow("scroll_area"));
                    const ImRect editorChild = rectOfWindow(blockPanelWindow("Settings"));
                    return preview.GetArea() > 0.f && editorChild.GetArea() > 0.f && preview.Max.y <= editorChild.Min.y && std::abs(preview.Min.x - editorChild.Min.x) <= 1.f;
                };

                "a panel beside the graph has the neighbors preview above the editor, which starts at its left edge, and no tabs"_test = [&] {
                    expect(editorBelowPreviewFromItsLeftEdge());
                    expect(!ctx->ItemExists("**/settings_tabs/more...")) << "one list, no tabs";
                };

                "one list has the visible settings first and the others below them"_test = [&] {
                    expect(ctx->ItemExists("**/##parameter_value") && ctx->ItemExists("**/##parameter_compute_domain")) << fatal << "a visible and a further setting";
                    expect(lt(ctx->ItemInfo("**/##parameter_value").RectFull.Max.y, ctx->ItemInfo("**/##parameter_compute_domain").RectFull.Min.y)) << "the visible one first";
                };

                "the settings beside the graph fit without a horizontal scrollbar"_test = [&] {
                    const ImGuiWindow* editorChild = blockPanelWindow("Settings");
                    expect(editorChild != nullptr) << fatal;
                    expect(le(editorChild->ScrollMax.x, 0.f)) << std::format("{} px scroll", editorChild->ScrollMax.x);
                };

                "a panel below the graph has the neighbors preview above the editor too, which starts at its left edge"_test = [&] {
                    gUiControlWindowSize = ImVec2{700.f, 900.f};
                    gState->waitUntil(ctx, "the panel below the graph has the editor below the preview, from its left edge", editorBelowPreviewFromItsLeftEdge);
                    gUiControlWindowSize = kUiControlWindowSize;
                };

                "on a phone the panel's block icon is as high as the block's name, in a margin scaled with it"_test = [&] {
                    auto&             lookAndFeel              = LookAndFeel::mutableInstance();
                    gr::on_scope_exit restoreCompactThresholds = [&lookAndFeel, enter = lookAndFeel.compactEnterShortSide, leave = lookAndFeel.compactLeaveShortSide] {
                        lookAndFeel.compactEnterShortSide = enter;
                        lookAndFeel.compactLeaveShortSide = leave;
                    };
                    lookAndFeel.compactEnterShortSide = std::numeric_limits<float>::max();
                    lookAndFeel.compactLeaveShortSide = std::numeric_limits<float>::max();
                    gState->waitUntil(ctx, "the frame is compact", [] { return gAppState.compact; });
                    ctx->Yield(2);
                    const ImGuiWindow* preview = blockPanelWindow("scroll_area");
                    expect(preview != nullptr) << fatal;
                    ImGui::PushFont(lookAndFeel.fontBig());
                    const float nameHeight = ImGui::GetFontSize();
                    ImGui::PopFont();
                    const auto& flowgraph  = lookAndFeel.flowgraph;
                    const float iconHeight = flowgraph.compactPreviewCenterBlockFontMultiple * nameHeight;
                    const float margin     = flowgraph.previewMargin.y * iconHeight / flowgraph.previewCenterBlockSize;
                    expect(approx(preview->Size.y, iconHeight + 2.f * margin, 1.f)) << std::format("preview {} px, name {} px", preview->Size.y, nameHeight);
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "a one-finger drag up the settings scrolls them and leaves the graph where it is");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                using Touch          = TouchHandler<>;
                gUiControlWindowSize = ImVec2{1200.f, 360.f};
                auto& editor         = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "doubleToNumericLimit");
                const auto settingsWindow = [] { return blockPanelWindow("Settings"); };
                gState->waitUntil(ctx, "the settings overflow their list", [&] { return settingsWindow() != nullptr && settingsWindow()->ScrollMax.y > 0.f; });

                auto*        context    = imw::node_editor::toEditorContextInternal(editor._editorPtr);
                const ImVec2 viewBefore = context->GetViewRect().Min;
                const ImRect list       = settingsWindow()->InnerRect;
                const ImVec2 from{list.Min.x + 4.f, list.Max.y - 8.f};
                const ImVec2 to = from - ImVec2{0.f, list.GetHeight() / 2.f};
                ctx->MouseMoveToPos(from);
                Touch::nFingers         = 1UZ;
                Touch::fingerPressed[0] = true;
                constexpr int kSteps    = 10;
                for (int step = 0; step <= kSteps; ++step) {
                    Touch::fingerPos[0]                 = from + (to - from) * (static_cast<float>(step) / kSteps);
                    Touch::fingerLastChangeTimeStamp[0] = std::chrono::system_clock::now();
                    ctx->Yield();
                }
                Touch::nFingers          = 0UZ;
                Touch::fingerPressed[0]  = false;
                Touch::gestureDragActive = false;
                ctx->Yield();

                expect(gt(settingsWindow()->Scroll.y, 0.f)) << "the list follows the finger";
                expect(approx(settingsWindow()->Scroll.y, std::min(from.y - to.y, settingsWindow()->ScrollMax.y), 2.f));
                const ImVec2 viewDrift = context->GetViewRect().Min - viewBefore;
                expect(std::abs(viewDrift.x) < 1.f && std::abs(viewDrift.y) < 1.f) << "the graph under the panel does not pan";
                expect(!components::InputKeypad::isVisible()) << "the release opens no keypad";
                gUiControlWindowSize = kUiControlWindowSize;
                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "valid number editor for int64 with extremely large min and max values");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "int64ToNumericLimit");

                "control exists"_test = [&] { expect(ctx->ItemExists("**/##parameter_value")); };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "keypad editor field's text input");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "unlimitedDouble");

                "typing into the text input of the keypad"_test = [&] {
                    expect(gState->blockHasBasicTypeKeyValuePair<double>("unlimitedDouble", "value", 1.)) << fatal;
                    // reached by tab, without a click, which would open the keypad popup: tabbing keeps the keypad closed and does not skip the item
                    const ImGuiID fieldId = ctx->ItemInfo("**/##parameter_value").ID;
                    ctx->NavMoveTo("**/##parameter_value");
                    // the only tab-navigation target: the tab cannot leave it
                    ctx->KeyPress(ImGuiKey_Tab);
                    expect(ImGui::GetActiveID() == fieldId) << fatal << "the text input of the field is activated by tab";
                    ctx->KeyCharsReplaceEnter("5");
                    expect(!components::InputKeypad::isVisible());
                    const auto changed = [] { return gState->setting("unlimitedDouble", "value").value_or(1.) == 5.; };
                    for (int frame = 0; frame < 60 && !changed(); ++frame) {
                        gState->dashboard->session.receiveMessages();
                        ctx->Yield();
                    }
                    expect(changed()) << "the setting is " << gState->setting("unlimitedDouble", "value").value_or(1.);
                };

                finishUiControlTest();
            };
        }

        {
            ImGuiTest* t = IM_REGISTER_TEST(engine(), "flowgraph", "right clicking a slider or numeric editor to edit the value as text");
            t->GuiFunc   = uiControlGuiFunc;

            t->TestFunc = [](ImGuiTestContext* ctx) {
                auto& editor = loadUiControlGraph(ctx, "examples/qa_property_limits.grc");
                openBlockPropertyPanelWaitMetainfo(ctx, editor, "unlimitedDouble");
                const ImGuiID fieldId = ctx->ItemInfo("**/##parameter_value").ID;

                "using right click interaction can be used to set value via ui control"_test = [&] {
                    expect(gState->blockHasBasicTypeKeyValuePair<double>("unlimitedDouble", "value", 1.)) << fatal;
                    ctx->ItemClick("**/##parameter_value", ImGuiMouseButton_Right);
                    expect(ImGui::TempInputIsActive(fieldId)) << fatal << "the editor is a text input";
                    expect(!components::InputKeypad::isVisible());
                    ctx->KeyCharsReplaceEnter("5");
                    expect(!ImGui::TempInputIsActive(fieldId)) << "enter confirms changes";
                    expect(gState->waitUntil(ctx, "the value gets set on the block", [] { return gState->blockHasBasicTypeKeyValuePair<double>("unlimitedDouble", "value", 5.); }));
                };

                "end text input by clicking outside it"_test = [&] {
                    ctx->ItemClick("**/##parameter_value", ImGuiMouseButton_Right);
                    expect(ImGui::TempInputIsActive(fieldId)) << fatal << "the editor is a text input";
                    const ImGuiWindow* panel = ctx->GetWindowByRef("//BlockControlsPanel");
                    expect(panel != nullptr) << fatal;
                    ctx->MouseMoveToPos(panel->InnerRect.Max - ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));
                    expect(ImGui::GetHoveredID() == 0U) << fatal << "click was in empty space";
                    ctx->MouseClick(ImGuiMouseButton_Left);
                    expect(!ImGui::TempInputIsActive(fieldId)) << "text input is gone";
                };

                finishUiControlTest();
            };
        }
    }
};

namespace {
template<typename Registry>
void registerTestBlocks(Registry& registry) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
    registerWithIdPrefix<ImPlotSink, float, gr::DataSet<float>>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<ImControlNumber>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlToggle>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlTrigger>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlText>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImControlChoice>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<ImPropertyReadout>(registry, kDigitizerUiIdPrefix);
    registerWithIdPrefix<test::UiControlCompatibilityTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::DoubleToNumericLimitTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::Int64ToNumericLimitTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::UnlimitedDoubleTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::SliderDoubleTarget>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<test::TwoOutputLists>(registry, kOpendigitizerIdPrefix);
    // the explicit alias: GR4 does not register the block under its own name
    std::ignore = registry.template insert<gr::testing::AtomicCountingSink<float>, "gr::testing::AtomicCountingSink<float32>">();
#pragma GCC diagnostic pop
}
} // namespace

int main(int argc, char* argv[]) {
    using BoundingBox = FlowgraphEditor::BoundingBox;

    "addRectangle()"_test = [] {
        BoundingBox bb{.minX = 50, .minY = 50, .maxX = 50, .maxY = 50};
        bb.addRectangle({10, 20}, {30, 30});
        bb.addRectangle({80, 90}, {40, 40});
        expect(bb.minX == 10.0f);
        expect(bb.minY == 20.0f);
        expect(bb.maxX == 120.0f);
        expect(bb.maxY == 130.0f);
    };

    "contains()"_test = [] {
        BoundingBox bb{.minX = 0, .minY = 0, .maxX = 100, .maxY = 100};
        expect(bb.contains({50, 50}));
        expect(bb.contains({0, 0}));
        expect(bb.contains({100, 100}));
        expect(bb.contains({0, 100}));
        expect(bb.contains({100, 0}));
        expect(!bb.contains({-1, 50}));
        expect(!bb.contains({50, -1}));
        expect(!bb.contains({101, 50}));
        expect(!bb.contains({50, 101}));
    };

    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "flowgraph";

    gr::BlockRegistry& registry = gr::globalBlockRegistry();

    registerAppBlocks(registry);
    registerTestBlocks(registry);

    // qa_subgraph.grc uses the singlethreaded simple scheduler
    std::ignore = registry.insert<gr::scheduler::Simple<gr::scheduler::ExecutionPolicy::singleThreaded>>();

    TestApp app(options);
    return runTestsWithFlowgraphTestState(app);
}
