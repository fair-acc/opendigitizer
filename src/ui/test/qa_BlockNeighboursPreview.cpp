#include "GraphModel.hpp"
#include "ImGuiTestApp.hpp"
#include "imgui_node_editor.h"

#include "components/Block.hpp"
#include "components/BlockNeighboursPreview.hpp"
#include <boost/ut.hpp>
#include <memory>
#include <string>

using namespace gr::od;

using namespace boost;

components::BlockControlsPanelContext gContext;

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "blockneighbourspreview", "basic");

        t->GuiFunc = [](ImGuiTestContext*) {
            // black edges on a black background are not readable
            imw::StyleColor style(ImGuiCol_WindowBg, ImVec4(0.9f, 0.9f, 0.9f, 1.0f));

            ImGui::Begin("Test Window", nullptr, ImGuiWindowFlags_NoSavedSettings);
            ImGui::SetWindowSize(ImVec2(500, 400));

            components::blockNeighboursPreview(gContext, ImGui::GetContentRegionAvail());

            ImGui::End();
        };

        t->TestFunc = [](ImGuiTestContext* ctx) {
            ut::test("block neighbours preview") = [ctx] {
                ctx->SetRef("Test Window");
                captureScreenshot(*ctx);
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "blockneighbourspreview";

    UiGraphModel graphModel;

    // the preview reads the node editor's style
    ax::NodeEditor::Config config;
    config.SettingsFile = nullptr;
    ax::NodeEditor::SetCurrentEditor(ax::NodeEditor::CreateEditor(&config));

    auto block       = std::make_unique<UiGraphBlock>(&graphModel, nullptr);
    block->blockName = "Test Block";

    auto sourceBlock       = std::make_unique<UiGraphBlock>(&graphModel, nullptr);
    sourceBlock->blockName = "Source";

    auto destBlock       = std::make_unique<UiGraphBlock>(&graphModel, nullptr);
    destBlock->blockName = "Destination";

    auto& blocks = graphModel.rootBlock.childBlocks;
    blocks.clear();
    blocks.push_back(std::move(block));
    blocks.push_back(std::move(sourceBlock));
    blocks.push_back(std::move(destBlock));

    gContext.graphModel            = &graphModel;
    gContext.showNeighboursPreview = true;

    auto* mainBlock = graphModel.rootBlock.childBlocks[0].get();
    auto* srcBlock  = graphModel.rootBlock.childBlocks[1].get();
    auto* dstBlock  = graphModel.rootBlock.childBlocks[2].get();

    UiGraphPort input(mainBlock);
    input.portName      = "Input";
    input.portDirection = gr::PortDirection::INPUT;
    mainBlock->_inputPorts.push_back(input);
    UiGraphPort output(mainBlock);
    output.portName      = "Output";
    output.portDirection = gr::PortDirection::OUTPUT;
    mainBlock->_outputPorts.push_back(output);

    UiGraphPort sourceOut(srcBlock);
    sourceOut.portName      = "sourceOut";
    sourceOut.portDirection = gr::PortDirection::OUTPUT;
    srcBlock->_outputPorts.push_back(sourceOut);
    UiGraphPort sinkIn(dstBlock);
    sinkIn.portName      = "sinkIn";
    sinkIn.portDirection = gr::PortDirection::INPUT;
    dstBlock->_inputPorts.push_back(sinkIn);

    UiGraphEdge inEdge;
    inEdge.edgeSourcePort      = &srcBlock->_outputPorts.back();
    inEdge.edgeDestinationPort = &mainBlock->_inputPorts.back();
    graphModel.rootBlock.childEdges.push_back(inEdge);
    UiGraphEdge outEdge;
    outEdge.edgeSourcePort      = &mainBlock->_outputPorts.back();
    outEdge.edgeDestinationPort = &dstBlock->_inputPorts.back();
    graphModel.rootBlock.childEdges.push_back(outEdge);

    {
        auto hiddenBlockOwner       = std::make_unique<UiGraphBlock>(&graphModel, nullptr);
        hiddenBlockOwner->blockName = "Hidden";
        hiddenBlockOwner->blockSettings.insert_or_assign(std::pmr::string("ui_constraints"), gr::property_map{{std::pmr::string(kHiddenBlockUiConstraintsKey), true}, {std::pmr::string(kGraphPreviewIdUiConstraintsKey), graphModel.issueGraphPreviewId()}});
        auto* hiddenBlock = hiddenBlockOwner.get();
        blocks.push_back(std::move(hiddenBlockOwner));
        UiGraphPort hiddenIn(hiddenBlock);
        hiddenIn.portName      = "hiddenIn";
        hiddenIn.portDirection = gr::PortDirection::INPUT;
        hiddenBlock->_inputPorts.push_back(hiddenIn);
        UiGraphEdge hiddenEdge;
        hiddenEdge.edgeSourcePort      = &mainBlock->_outputPorts.back();
        hiddenEdge.edgeDestinationPort = &hiddenBlock->_inputPorts.back();
        graphModel.rootBlock.childEdges.push_back(hiddenEdge);

        ut::test("hidden blocks are not shown in block neighbor preview") = [&] {
            ut::expect(hiddenBlock->isHidden());
            const auto downstream = components::visibleNeighbourBlocks(graphModel, *mainBlock, gr::PortDirection::OUTPUT);
            ut::expect(downstream.contains(dstBlock));
            ut::expect(!downstream.contains(hiddenBlock));
            const auto upstream = components::visibleNeighbourBlocks(graphModel, *mainBlock, gr::PortDirection::INPUT);
            ut::expect(upstream.contains(srcBlock));
            ut::expect(ut::eq(upstream.size(), 1UZ));
        };
    }

    gContext.setSelectedBlock(mainBlock, &graphModel);

    TestApp app(options);
    return app.runTests() ? 0 : 1;
}
