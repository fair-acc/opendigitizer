#include "../ui/common/Imw.hpp"
#include "ImGuiTestApp.hpp"

#include "components/Docking.hpp"
#include <boost/ut.hpp>
#include <format>

using namespace boost;
using namespace gr::od;

struct TestState {
    DockSpace          dockspace;
    DockSpace::Windows windows;
    int                contextMenuActionCount = 0;
};

TestState* gState = nullptr;

std::shared_ptr<DockSpace::Window> createWindow(const std::string& name) {
    auto window                          = std::make_shared<DockSpace::Window>(name);
    window->renderFunc                   = [] { ImGui::Button("click me"); };
    window->renderDockingContextMenuFunc = [] {
        if (ImGui::Button("context action")) {
            ++gState->contextMenuActionCount;
        }
    };
    return window;
}

void createButtonGroup(DockSpace& dockspace) {

    imw::Group group;

    if (ImGui::Button("row")) {
        dockspace.setLayoutType(DockingLayoutType::Row);
    }

    ImGui::SameLine();
    if (ImGui::Button("col")) {
        dockspace.setLayoutType(DockingLayoutType::Column);
    }

    ImGui::SameLine();
    if (ImGui::Button("grid")) {
        dockspace.setLayoutType(DockingLayoutType::Grid);
    }

    ImGui::SameLine();
    if (ImGui::Button("free")) {
        dockspace.setLayoutType(DockingLayoutType::Free);
    }

    ImGui::SameLine();
    if (ImGui::Button("add window")) {
        static int extraWinId = 1;
        extraWinId++;
        gState->windows.push_back(createWindow(std::format("window-{}", extraWinId)));
    }

    ImGui::SameLine();
    ImGui::TextUnformatted(std::string(gr::meta::enumName(dockspace.layoutType()).value_or("")).c_str());
}

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "docking", "docking layouts");

        t->GuiFunc = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(1600, 1000));
            imw::Window window("Test Window", nullptr,
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | //
                    ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |   //
                    ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus);

            createButtonGroup(gState->dockspace);
            gState->dockspace.render(gState->windows, ImGui::GetContentRegionAvail(), false);
        };

        t->TestFunc = [](ImGuiTestContext* ctx) {
            ut::test("test button states") = [ctx] {
                ctx->SetRef("Test Window");

                ctx->ItemClick("row");
                captureScreenshot(*ctx);

                ctx->ItemClick("col");
                captureScreenshot(*ctx);

                ctx->ItemClick("grid");
                captureScreenshot(*ctx);

                ctx->ItemClick("add window");
                captureScreenshot(*ctx);
            };
        };

        ImGuiTest* contextMenuTest = IM_REGISTER_TEST(engine(), "docking", "context menu for windows in layout mode");

        contextMenuTest->GuiFunc = [](ImGuiTestContext*) {
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(1600, 1000));
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus);
            gState->dockspace.render(gState->windows, ImGui::GetContentRegionAvail(), true);
        };

        contextMenuTest->TestFunc = [](ImGuiTestContext* ctx) {
            ut::test("right click a layout-able window to get the layouting window context menu") = [ctx] {
                const ImGuiWindow* dockedWindow = ImGui::FindWindowByName("dock0");
                ut::expect(dockedWindow != nullptr) << ut::fatal;
                ctx->MouseMoveToPos(dockedWindow->Rect().GetCenter());
                ctx->MouseClick(ImGuiMouseButton_Right);
                test::waitUntil(ctx, "a popup appears to be open", [] { return GImGui->OpenPopupStack.Size > 0 && GImGui->OpenPopupStack.back().Window != nullptr; });
                ctx->SetRef(GImGui->OpenPopupStack.back().Window);
                ctx->ItemClick("context action");
                ut::expect(ut::eq(gState->contextMenuActionCount, 1));
                ctx->PopupCloseAll();
            };
        };
    }
};

int main(int argc, char* argv[]) {
    auto options             = test::TestOptions::fromArgs(argc, argv);
    options.screenshotPrefix = "docking";

    TestApp   app(options);
    TestState state;
    gState = std::addressof(state);
    for (int i = 0; i < 4; ++i) {
        state.windows.push_back(createWindow(std::format("dock{}", i)));
    }
    return app.runTests() ? 0 : 1;
}
