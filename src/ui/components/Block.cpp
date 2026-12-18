#include "Block.hpp"
#include "BlockNeighboursPreview.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <string_view>

#include <gnuradio-4.0/PmtTypeHelpers.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <misc/cpp/imgui_stdlib.h>

#include "../GraphModel.hpp"
#include "../blocks/TargetMap.hpp"
#include "../common/LookAndFeel.hpp"
#include "Dialog.hpp"
#include "Keypad.hpp"
#include "SliderAndSpinner.hpp"
#include "StyledWidgets.hpp"
#include "ThemeLayout.hpp"

using namespace gr::od;

using namespace std::string_literals;

namespace {
std::size_t countOtherBlocksWithProperty(UiGraphModel& model, const UiGraphBlock& block, const std::string& property) {
    std::size_t count = 0UZ;
    model.recursiveForEachBlock([&](const UiGraphModel::FindBlockResult& element) {
        if (element.block != std::addressof(model.rootBlock) && element.block != std::addressof(block) && !element.block->isHidden() && element.block->blockSettings.contains(property)) {
            ++count;
        }
    });
    return count;
}

std::vector<components::UiControlConnection> uiControlConnectionsFor(UiGraphBlock& block, const std::string& property) {
    using namespace components;

    std::vector<UiControlConnection> connections;
    if (!block.ownerGraph) {
        return connections;
    }
    const auto propertyNamesToListOfUiControlConnections  = block.ownerGraph->uiControlledProperties(block);
    const auto uiControlConnectionsForOurPropertyIterator = propertyNamesToListOfUiControlConnections.find(property);
    if (uiControlConnectionsForOurPropertyIterator == propertyNamesToListOfUiControlConnections.end()) {
        return connections;
    }
    for (UiGraphBlock* control : uiControlConnectionsForOurPropertyIterator->second) {
        const auto targets = control->uiControlTargetMap();
        if (!targets) {
            continue;
        }
        for (const TargetEntry& entry : targets->entries()) {
            switch (entry.relationshipToTarget(block.blockName, property)) {
            case TargetRelationship::TargetingSpecifically:
                connections.push_back({
                    .controlUniqueName = control->blockUniqueName,
                    .controlName       = control->blockName,
                    .allBlocks         = false,
                    .keep              = true,
                });
                break;
            case TargetRelationship::TargetingViaGlob:
                connections.push_back({
                    .controlUniqueName = control->blockUniqueName,
                    .controlName       = control->blockName,
                    .allBlocks         = true,
                    .keep              = true,
                });
                break;
            case TargetRelationship::NotTargeting: break;
            }
        }
    }
    return connections;
}

} // namespace

namespace gr::od::components {

bool ModifyUiConnectionsPopup::draw(UiGraphModel* graphModel) {
    UiGraphBlock* block = graphModel ? graphModel->recursiveFindBlockByUniqueName(this->blockUniqueName).block : nullptr;
    if (!block) {
        return false;
    }

    constexpr const char* kDialogName = "Modify Connections";
    if (!std::exchange(this->opened, true)) {
        ImGui::OpenPopup(kDialogName);
    }

    enum class Action { none, apply, cancel };
    Action action = Action::none;

    if (auto popup = Popup(kDialogName, PopupOptions{.flags = PopupFlags::WantsExclusiveFocus | PopupFlags::Modal, .desktopWindowFlags = ImGuiWindowFlags_AlwaysAutoResize})) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            action = Action::cancel;
            closeCurrentPopup();
        }
        {
            const std::string globWarning = std::format("Disconnecting this connection will also disconnect {} other controls", countOtherBlocksWithProperty(*graphModel, *block, this->property));

            // reserve room for the warning under every glob connection, so the popup keeps its size when a warning appears
            const ImGuiStyle& style              = ImGui::GetStyle();
            const auto        nGlobConnections   = static_cast<float>(std::ranges::count(this->connections, true, &UiControlConnection::allBlocks));
            const float       listContentsHeight = (static_cast<float>(this->connections.size()) * ImGui::GetFrameHeightWithSpacing()) + (nGlobConnections * ImGui::GetTextLineHeightWithSpacing());
            const float       maximumListHeight  = ImGui::GetMainViewport()->Size.y * 0.5F;
            const ImVec2      listSize{
                std::max(380.F, ImGui::CalcTextSize(globWarning.c_str()).x + (style.WindowPadding.x * 2.F) + style.ScrollbarSize),
                std::clamp(listContentsHeight + (style.WindowPadding.y * 2.F), 160.F, std::max(160.F, maximumListHeight)),
            };

            imw::Child list("##connections", listSize, true, 0);
            int        index = 0;
            for (auto& connection : this->connections) {
                checkbox(std::format("##connected{}", index++).c_str(), &connection.keep);
                ImGui::SameLine(0.F, ImGui::GetStyle().ItemInnerSpacing.x);
                ImGui::TextUnformatted(connection.controlName.c_str());
                ImGui::SameLine(0.F, ImGui::GetStyle().ItemInnerSpacing.x);
                {
                    imw::Font icon(LookAndFeel::instance().fontIconsSolid);
                    ImGui::TextUnformatted("\u{f061}"); // arrow pointing from the control to its selector
                }
                ImGui::SameLine(0.F, ImGui::GetStyle().ItemInnerSpacing.x);
                ImGui::Text("\"%s:%s\"", connection.allBlocks ? "*" : block->blockName.c_str(), this->property.c_str());
                if (!connection.keep && connection.allBlocks) {
                    ImGui::TextDisabled("%s", globWarning.c_str());
                }
            }
        }
        const float halfWidth = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.F;
        if (textButton("Done", ImVec2(halfWidth, 0.F))) {
            action = Action::apply;
            closeCurrentPopup();
        }
        ImGui::SameLine();
        if (textButton("Cancel", ImVec2(halfWidth, 0.F))) {
            action = Action::cancel;
            closeCurrentPopup();
        }
    }

    if (action == Action::apply && graphModel) {
        for (const auto& connection : this->connections) {
            if (!connection.keep) {
                graphModel->removeUiControlConnection(connection.controlUniqueName, connection.allBlocks ? std::string_view("*") : std::string_view(block->blockName), this->property);
            }
        }
    }
    if (action != Action::none || (this->opened && !ImGui::IsPopupOpen(kDialogName))) {
        return false;
    }
    return true;
}

bool JumpToControlPopup::draw(UiGraphModel* graphModel, std::function<void(const std::string&)> focusBlockCallback) {
    UiGraphBlock* block = graphModel ? graphModel->recursiveFindBlockByUniqueName(this->blockUniqueName).block : nullptr;
    if (!block) {
        return false;
    }

    constexpr const char* kPopupName = "Jump to Control";
    if (!std::exchange(this->opened, true)) {
        ImGui::OpenPopup(kPopupName);
    }

    if (auto popup = Popup(kPopupName, PopupOptions{})) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            closeCurrentPopup();
        }
        ImGui::TextUnformatted(kPopupName);
        ImGui::Separator();
        {
            imw::Child list("##controls", ImVec2(240.F, 140.F), true, 0);
            const auto controlled    = graphModel->uiControlledProperties(*block);
            const auto controllersIt = controlled.find(this->property);
            if (controllersIt != controlled.end()) {
                for (UiGraphBlock* control : controllersIt->second) {
                    // using a button instead of a selectable will prevent the selection from closing the popup
                    if (textButton(control->blockName.c_str(), ImVec2{0.f, ImGui::GetFrameHeightWithSpacing()}) && focusBlockCallback) {
                        focusBlockCallback(control->blockUniqueName);
                    }
                }
            }
        }
        const float doneWidth = 100.F;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.F, (ImGui::GetContentRegionAvail().x - doneWidth) / 2.F));
        if (textButton("Done", ImVec2(doneWidth, 0.F))) {
            closeCurrentPopup();
        }
    }
    if (this->opened && !ImGui::IsPopupOpen(kPopupName)) {
        return false;
    }
    return true;
}

std::optional<ModifyUiConnectionsPopup> unlinkUiControlledProperty(UiGraphBlock& block, const std::string& property) {
    auto connections = uiControlConnectionsFor(block, property);
    if (connections.size() == 1UZ && !connections.front().allBlocks) {
        block.ownerGraph->removeUiControlConnection(connections.front().controlUniqueName, block.blockName, property);
        return std::nullopt;
    }
    if (connections.empty()) {
        return std::nullopt;
    }
    return ModifyUiConnectionsPopup{.blockUniqueName = block.blockUniqueName, .property = property, .connections = std::move(connections)};
}

constexpr const char* kAddContextPopupId    = "Add Context";
constexpr const char* kRemoveContextPopupId = "Remove Context";

void drawAddContextPopup(UiGraphBlock* block) {
    ImGui::SetNextWindowSize(LookAndFeel::instance().addContextPopupSize, ImGuiCond_Once);
    if (auto popup = Popup(kAddContextPopupId, PopupOptions{.flags = PopupFlags::WantsExclusiveFocus | PopupFlags::Modal, .desktopWindowFlags = ImGuiWindowFlags_None})) {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Name:");
        ImGui::SameLine();
        static std::string name;
        if (ImGui::IsWindowAppearing()) {
            name = {};
        }
        ImGui::InputText("##contextName", &name);

        const bool okEnabled = !name.empty();

        if (components::dialogButtons(okEnabled) == components::DialogButton::Ok) {
            block->addContext(UiGraphBlock::ContextTime{
                .context = name,
                .time    = 1,
            });
        }
    }
}

bool drawRemoveContextPopup(const std::string& context) {
    ImGui::SetNextWindowSize(LookAndFeel::instance().removeContextPopupSize, ImGuiCond_Once);
    if (auto popup = Popup(kRemoveContextPopupId, PopupOptions{.flags = PopupFlags::WantsExclusiveFocus | PopupFlags::Modal, .desktopWindowFlags = ImGuiWindowFlags_None})) {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Do you want to remove '%s' context?", context.c_str());
        return components::dialogButtons() == components::DialogButton::Ok;
    }
    return false;
}

static void blockContextComboBox(UiGraphBlock* block) {
    const auto& activeContext = block->activeContext;

    const std::string activeContextLabel = activeContext.context.empty() ? "Default" : activeContext.context;
    if (auto combo = ComboBox("##contextNameCombo", activeContextLabel.c_str(), 0)) {
        for (const auto& contextNameAndTime : block->contexts) {
            const bool        selected = activeContext.context == contextNameAndTime.context;
            const std::string label    = contextNameAndTime.context.empty() ? "Default" : contextNameAndTime.context;
            if (selectable(label.c_str(), selected)) {
                block->setActiveContext(contextNameAndTime);
            }
            if (selected) {
                ImGui::SetItemDefaultFocus();
            }
        }
    }

    {
        ImGui::SameLine();
        imw::Disabled disableDueDefaultAction(activeContext.context.empty());
        imw::Font     _(LookAndFeel::instance().fontIconsSolid);
        if (button("\uf146")) {
            ImGui::OpenPopup(kRemoveContextPopupId);
        }
    }
    if (ImGui::IsItemHovered()) {
        setTooltip("%s", "Remove context");
    }

    {
        ImGui::SameLine();
        imw::Font _(LookAndFeel::instance().fontIconsSolid);
        if (button("\uf0fe")) {
            ImGui::OpenPopup(kAddContextPopupId);
        }
    }
    if (ImGui::IsItemHovered()) {
        setTooltip("%s", "Add new context");
    }

    drawAddContextPopup(block);
    if (drawRemoveContextPopup(activeContext.context)) {
        block->removeContext(activeContext);
    }
}

namespace {

constexpr std::string_view kDefaultBlockPanelLayoutPath = "assets/layouts/BlockPanel.svg";
constexpr const char*      kSettingsTabsId              = "settings_tabs";
constexpr const char*      kSettingsTabLabel            = "Settings";
constexpr const char*      kMoreTabLabel                = "more...";

[[nodiscard]] bool hasVisibleSettings(const UiGraphBlock& block) {
    return std::ranges::any_of(block.blockSettings, [&block](const auto& keyAndValue) {
        const auto meta = block.blockSettingsMetaInformation.find(std::string(keyAndValue.first));
        return meta != block.blockSettingsMetaInformation.end() && meta->second.isVisible;
    });
}

/// the name, context and type of `block` and its settings, in a bordered child window filling `rect`
void drawBlockPropertiesEditor(BlockControlsPanelContext& panelContext, UiGraphBlock* block, const ImRect& rect) {
    ImGui::SetCursorScreenPos(rect.Min);
    imw::Child settings("Settings", rect.GetSize(), true, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::TextUnformatted(block->blockName.c_str());

    blockContextComboBox(block);

    auto typeParams = block->ownerGraph ? block->ownerGraph->availableParametrizationsFor(block->blockTypeName) : UiGraphModel::AvailableParametrizationsResult{};

    if (typeParams.availableParametrizations && typeParams.availableParametrizations->size() > 1) {
        if (auto combo = ComboBox("##baseTypeCombo", typeParams.parametrization.c_str(), 0)) {
            for (const auto& availableParametrization : *typeParams.availableParametrizations) {
                if (selectable(availableParametrization.c_str(), availableParametrization == typeParams.parametrization)) {
                    gr::Message message;
                    assert(!panelContext.targetGraph.empty());
                    message.cmd      = gr::message::Command::Set;
                    message.endpoint = gr::scheduler::property::kReplaceBlock;
                    message.data     = gr::property_map{{"uniqueName", block->blockUniqueName},  //
                            {"type", std::move(typeParams.baseType) + availableParametrization}, //
                            {"properties", gr::property_map{{"name", block->blockName}}},        //
                            {"_targetGraph", panelContext.targetGraph}};
                    block->ownerGraph->sendMessage(std::move(message));
                }
                if (availableParametrization == typeParams.parametrization) {
                    ImGui::SetItemDefaultFocus();
                }
            }
        }
    }

    blockSettingsControls(panelContext, block);

    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
        panelContext.resetTime();
    }
}

/// a bar emptying while the panel waits to close itself
void drawCloseCountdown(const BlockControlsPanelContext& panelContext, const ImRect& rect) {
    const auto      remainingFraction = float(std::chrono::duration_cast<std::chrono::milliseconds>(panelContext.closeTime - std::chrono::system_clock::now()).count()) / float(std::chrono::duration_cast<std::chrono::milliseconds>(LookAndFeel::instance().editPaneCloseDelay).count());
    imw::StyleColor color(ImGuiCol_PlotHistogram, ImGui::GetStyle().Colors[ImGuiCol_Button]);
    ImGui::SetCursorScreenPos(rect.Min);
    ImGui::ProgressBar(1.f - remainingFraction, rect.GetSize());
}

void drawSettingsTab(BlockControlsPanelContext& panelContext, BlockControlsPanelContext::SettingsTab tab, const char* label, const ImRect& rect) {
    ImGui::SetCursorScreenPos(rect.Min);
    imw::ChangeStrId settingsTabsScope(kSettingsTabsId);
    if (tabButton(label, panelContext.selectedSettingsTab == tab, rect.GetSize())) {
        panelContext.selectedSettingsTab = tab;
    }
}

void drawBlockPanelWidget(BlockControlsPanelContext& panelContext, UiGraphBlock* block, std::string_view widget, const ImRect& rect) {
    using enum BlockControlsPanelContext::SettingsTab;
    if (widget == "blockPropertiesEditor") {
        drawBlockPropertiesEditor(panelContext, block, rect);
    } else if (widget == "blockNeighboursPreview") {
        ImGui::SetCursorScreenPos(rect.Min);
        blockNeighboursPreview(panelContext, rect.GetSize());
    } else if (widget == "closeCountdown") {
        drawCloseCountdown(panelContext, rect);
    } else if (widget == "blockSettingsTab") {
        drawSettingsTab(panelContext, Visible, kSettingsTabLabel, rect);
    } else if (widget == "blockMoreTab") {
        drawSettingsTab(panelContext, More, kMoreTabLabel, rect);
    }
}

} // namespace

void blockControlsPanel(BlockControlsPanelContext& panelContext, const ImVec2& pos, const ImVec2& frameSize) {
    UiGraphBlock* block = panelContext.selectedBlock();
    if (!block) {
        return;
    }

    if (panelContext.closeTime < std::chrono::system_clock::now()) {
        panelContext.close();
        return;
    }

    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(frameSize);
    imw::Window window("BlockControlsPanel", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoDocking);

    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) || InputKeypad::isVisible() || panelContext.modifyConnectionsDialog || panelContext.jumpToControlPopup) {
        panelContext.resetTime();
    }

    const ImRect                 root(ImGui::GetCursorScreenPos(), ImGui::GetCursorScreenPos() + ImGui::GetContentRegionAvail());
    const layout::PreferredSizes preferredSizes{
        {"closeCountdown", {.size = ImVec2{0.f, LookAndFeel::instance().editPaneCloseBarHeight}, .widthPerHeight = 0.f}},
        {"blockNeighboursPreview", {.size = calculateBlockNeighboursPreviewPreferredSize(panelContext), .widthPerHeight = 0.f}},
        {"blockSettingsTab", {.size = calculateTabButtonPreferredSize(kSettingsTabLabel), .widthPerHeight = 0.f}},
        {"blockMoreTab", {.size = calculateTabButtonPreferredSize(kMoreTabLabel), .widthPerHeight = 0.f}},
    };
    std::vector<LayoutCondition> conditions;
    if (hasVisibleSettings(*block)) {
        conditions.push_back(LayoutCondition::HasVisibleSettings);
    }
    if (root.GetWidth() > root.GetHeight()) {
        conditions.push_back(LayoutCondition::IsLandscape);
    }
    static LayoutOfUri       loader(kDefaultBlockPanelLayoutPath, "blockPropertiesEditor");
    const LayoutAndPlacement panel = loader.place(loader.layoutOfUri(LookAndFeel::instance().blockPanelLayoutUri), conditions, root, preferredSizes);
    drawPlacedLayout(panel.svgLayout, panel.placed, [&panelContext, &panel, block](std::size_t node, const ImRect& rect) { drawBlockPanelWidget(panelContext, block, panel.svgLayout.nodes[node].widget, rect); });

    if (panelContext.modifyConnectionsDialog && !panelContext.modifyConnectionsDialog->draw(panelContext.graphModel)) {
        panelContext.modifyConnectionsDialog.reset();
    }
    if (panelContext.jumpToControlPopup && !panelContext.jumpToControlPopup->draw(panelContext.graphModel, panelContext.focusBlockRequest)) {
        panelContext.jumpToControlPopup.reset();
    }
}

constexpr ImGuiColorEditFlags kColorFieldEditorFlags = ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoAlpha; // ColorEdit3 implies NoAlpha

gr::pmt::Value editBlockProperty(const char* label, const std::string& propertyName, const gr::pmt::Value& currentPropertyValue, const UiGraphBlock::SettingsMetaInformation& meta) {
    gr::pmt::Value out;
    using Type = UiGraphBlock::SettingsControlType;
    switch (meta.controlType(currentPropertyValue)) {
    case Type::Color: {
        gr::pmt::ValueVisitor([label, &out]<typename T>(const T& value) {
            if constexpr (std::unsigned_integral<T> && sizeof(T) >= 4) {
                ImVec4 col = ImGui::ColorConvertU32ToFloat4(rgbToImGuiABGR(static_cast<std::uint32_t>(value)));
                float  rgb[3]{col.x, col.y, col.z};
                if (colorEdit3(label, rgb, kColorFieldEditorFlags)) {
                    out = static_cast<T>(float3ToRGB(rgb));
                }
            }
        }).visit(currentPropertyValue);
        break;
    }
    case Type::TextInput: {
        assert(meta.enumValues.empty());
        std::string current = currentPropertyValue.value_or(std::string{});
        ImGui::InputText(label, &current);
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            out = current;
        }
        break;
    }
    case Type::Combo: {
        assert(!meta.enumValues.empty());
        std::string current = currentPropertyValue.value_or(std::string{});
        if (beginCombo(label, current.c_str())) {
            for (const auto& enumName : meta.enumValues) {
                const bool isCurrent = enumName == current;
                if (selectable(enumName.c_str(), isCurrent)) {
                    out = enumName;
                }
                if (isCurrent) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            endCombo();
        }
        break;
    }
    case Type::Checkbox: {
        bool temp = currentPropertyValue.value_or(false);
        if (checkbox(label, &temp)) {
            out = temp;
        }
        break;
    }
    case Type::Slider: {
        assert(meta.minValue && meta.maxValue);
        assert(currentPropertyValue.is_arithmetic());
        gr::pmt::ValueVisitor([&out, &meta, label]<typename T>(const T& num) {
            if constexpr (std::floating_point<T>) {
                auto temp = static_cast<double>(num);
                if (sliderScalar(label, {.dataType = ImGuiDataType_Double, .data = &temp, .min = &*meta.minValue, .max = &*meta.maxValue, .format = "%g"}) != SliderAction::NotEdited) {
                    out = static_cast<T>(temp);
                }
            } else if constexpr (std::integral<T>) {
                auto                              temp      = static_cast<std::int64_t>(num);
                [[maybe_unused]] constexpr double kInt64Max = 0x1p63;
                assert(*meta.minValue >= -kInt64Max && *meta.minValue < kInt64Max && "overflow would occur when casting minValue to double");
                assert(*meta.maxValue >= -kInt64Max && *meta.maxValue < kInt64Max && "overflow would occur when casting maxValue to double");
                const auto minValue = static_cast<std::int64_t>(*meta.minValue);
                const auto maxValue = static_cast<std::int64_t>(*meta.maxValue);
                if (sliderScalar(label, {.dataType = ImGuiDataType_S64, .data = &temp, .min = &minValue, .max = &maxValue, .format = "%lld"}) != SliderAction::NotEdited) {
                    out = static_cast<T>(temp);
                }
            }
        }).visit(currentPropertyValue);
        break;
    }
    case Type::Keypad: {
        assert(currentPropertyValue.is_arithmetic());
        gr::pmt::ValueVisitor([&propertyName, label, &meta, &out]<typename T>(const T& num) {
            if constexpr (std::is_arithmetic_v<T> && sizeof(T) >= 4) {
                T temp = num;
                if (InputKeypad::edit(propertyName, label, &temp, meta.unit)) {
                    if (meta.minValue) {
                        temp = std::max(temp, clampedTo<T>(*meta.minValue));
                    }
                    if (meta.maxValue) {
                        temp = std::min(temp, clampedTo<T>(*meta.maxValue));
                    }
                    out = static_cast<T>(temp);
                }
            } else {
                assert(false && "unexpected type for keypad edited property");
            }
        }).visit(currentPropertyValue);
        break;
    }
    }
    return out;
}

static void drawUiControlledPropertyActions(BlockControlsPanelContext& panelContext, UiGraphBlock& block, const std::string& key) {
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
    {
        imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("\u{f023}"); // lock
    }
    ImGui::SameLine(0.f, spacing);
    if (textButton(std::format("Unlink##unlink_{}", key).c_str())) {
        panelContext.modifyConnectionsDialog = unlinkUiControlledProperty(block, key);
    }
    ImGui::SameLine(0.f, spacing);
    if (textButton(std::format("Jump to control##jumpToControl_{}", key).c_str())) {
        const auto                         connections = uiControlConnectionsFor(block, key);
        std::set<std::string, std::less<>> uniqueControls;
        for (const auto& connection : connections) {
            uniqueControls.insert(connection.controlUniqueName);
        }
        if (uniqueControls.size() == 1UZ) {
            if (panelContext.focusBlockRequest) {
                panelContext.focusBlockRequest(*uniqueControls.begin());
            }
        } else if (!uniqueControls.empty()) {
            panelContext.jumpToControlPopup = JumpToControlPopup{.blockUniqueName = block.blockUniqueName, .property = key};
        }
    }
}

static void drawSettingRow(BlockControlsPanelContext& panelContext, const std::string& key, UiGraphBlock& block, const gr::pmt::Value& value, bool uiControlled) {
    if (!value.is_string() && !value.is_floating_point() && !value.is_integral()) {
        return;
    }

    auto          id = ImGui::GetID(key.c_str());
    imw::ChangeId rowId{int(id)};

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);

    auto metaInfoIter = block.blockSettingsMetaInformation.find(std::string(key));
    if (metaInfoIter == std::end(block.blockSettingsMetaInformation)) {
        assert(false);
        return;
    }
    auto& metaInfo = metaInfoIter->second;
    ImGui::TextUnformatted(metaInfo.description.c_str());
    if (metaInfo.minValue && metaInfo.maxValue) {
        ImGui::SameLine();
        ImGui::TextDisabled("(%.4g \x{e2}\x{80}\x{93} %.4g)", *metaInfo.minValue, *metaInfo.maxValue);
    }

    ImGui::TableSetColumnIndex(1);
    char label[64];
    auto labelResult = std::format_to_n(label, sizeof(label) - 1, "##parameter_{}", key);
    *labelResult.out = '\0';

    ImGui::BeginGroup();
    if (uiControlled) {
        drawUiControlledPropertyActions(panelContext, block, key);
    } else {
        ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x));
        if (auto newValue = editBlockProperty(label, key, value, metaInfo); newValue.has_value()) {
            block.setSetting(key, std::move(newValue));
        }
    }
    ImGui::EndGroup();

    if (ImGui::IsItemHovered()) {
        if (metaInfo.minValue && metaInfo.maxValue) {
            setTooltip("%s [%.4g \x{e2}\x{80}\x{93} %.4g]", key.c_str(), *metaInfo.minValue, *metaInfo.maxValue);
        } else {
            setTooltip("%s", key.c_str());
        }
    }
}

void blockSettingsControls(BlockControlsPanelContext& panelContext, UiGraphBlock* block, const ImVec2& /*size*/) {
    InputKeypad::clearIfNewBlock(block->blockUniqueName);
    const auto controlledProperties = block->ownerGraph ? block->ownerGraph->uiControlledProperties(*block) : UiGraphModel::ControlledPropertyMap{};
    const auto isPropertyLocked     = [&controlledProperties](const std::string& key) {
        const auto controls = controlledProperties.find(key);
        return controls != controlledProperties.end() && std::ranges::any_of(controls->second, [](const UiGraphBlock* control) { return !control->isViewOnlyUiControl(); });
    };
    const auto drawSettingsTable = [&](bool visibleOnly) {
        imw::StyleColor rowBg(ImGuiCol_TableRowBgAlt, LookAndFeel::instance().palette().rowBgAlt);

        if (auto table = imw::Table(visibleOnly ? "settings_visible" : "settings_more", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg, ImVec2(0, 0), 0.0f)) {
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);

            for (const auto& [key, value] : block->blockSettings) {
                std::string keyStr(key);
                auto        metaIt   = block->blockSettingsMetaInformation.find(keyStr);
                bool        isMarked = metaIt != block->blockSettingsMetaInformation.end() && metaIt->second.isVisible;
                if (isMarked != visibleOnly) {
                    continue;
                }
                drawSettingRow(panelContext, keyStr, *block, value, isPropertyLocked(keyStr));
            }
        }
    };

    drawSettingsTable(hasVisibleSettings(*block) && panelContext.selectedSettingsTab == BlockControlsPanelContext::SettingsTab::Visible);

    {
        imw::Font iconFont(LookAndFeel::instance().fontIconsSolid);
        ImGui::TextUnformatted("\uf2ea");
    }
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    if (smallButton("Reset all") && block->ownerGraph) {
        gr::Message message;
        message.serviceName = block->blockUniqueName;
        message.endpoint    = gr::block::property::kResetDefaults;
        message.cmd         = gr::message::Command::Set;
        block->ownerGraph->sendMessage(std::move(message));
    }
    if (ImGui::IsItemHovered()) {
        setTooltip("Reset all settings to defaults");
    }
}

void BlockControlsPanelContext::blockClicked(UiGraphBlock* block) {
    assert(block && block != selectedBlock());
    graphModel->selectedBlock = block;
    resetTime();
}

void BlockControlsPanelContext::close() {
    graphModel = nullptr;
    targetGraph.clear();
    mode = Mode::None;
    modifyConnectionsDialog.reset();
    jumpToControlPopup.reset();
}

void BlockControlsPanelContext::resetTime() { closeTime = std::chrono::system_clock::now() + LookAndFeel::instance().editPaneCloseDelay; }

UiGraphBlock* BlockControlsPanelContext::selectedBlock() const { return graphModel ? graphModel->selectedBlock : nullptr; }

void BlockControlsPanelContext::setSelectedBlock(UiGraphBlock* block, UiGraphModel* model) {
    graphModel = model;
    if (graphModel) {
        graphModel->selectedBlock = block;
    }
}

} // namespace gr::od::components
