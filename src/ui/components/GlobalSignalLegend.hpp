#ifndef OPENDIGITIZER_GLOBAL_SIGNAL_LEGEND_HPP
#define OPENDIGITIZER_GLOBAL_SIGNAL_LEGEND_HPP

#include "../GraphModel.hpp"
#include "../charts/Chart.hpp"
#include "../charts/SinkRegistry.hpp"
#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "StyledWidgets.hpp"
#include "SwipeGesture.hpp"

#include "AutoHide.hpp"

#include <implot.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gr::od {

/// every SinkRegistry sink: click toggles, right-click edits colour and settings, drag to charts and drop from charts
struct GlobalSignalLegend {
    enum class ClickResult { None, Left, RightColor, RightName };

    /// the buttons for every signal are submitted inside this ID scope (but the Add Signal button is not)
    static constexpr const char* kIdScope = "GlobalSignalLegend";

    struct ItemLabels {
        std::string                name;
        std::optional<std::string> imaginaryPartName;
    };

    struct Layout {
        float                      fontSize      = 0.f;
        float                      maxLabelWidth = std::numeric_limits<float>::max();
        std::vector<ImRect>        itemRects{};
        ImVec2                     size{0.f, 0.f};
        std::vector<UiGraphBlock*> sinks{}; // the signals, in the order of itemRects

        [[nodiscard]] bool isSmallerThan(ImVec2 maxSize) const noexcept { return size.x <= maxSize.x && size.y <= maxSize.y; }
    };

    ImVec2      _legendSize{0.f, 0.f};
    std::string _editingSinkUniqueName;
    bool        _openColorPopup  = false;
    bool        _dragDropEnabled = true;

    void setDragDropEnabled(bool isNowEnabled) { _dragDropEnabled = isNowEnabled; }

    [[nodiscard]] ImVec2 legendSize() const noexcept { return _legendSize; }

    [[nodiscard]] static ImVec2 legendInnerPadding(float scale) { return ImPlot::GetStyle().LegendInnerPadding * scale; } // mimic implot legends
    [[nodiscard]] static float  legendItemHeight(float scale = 1.f) { return ImGui::GetTextLineHeight() + 2.f * legendInnerPadding(scale).y; }
    [[nodiscard]] static ImVec2 legendColorRectSize() { return {ImGui::GetTextLineHeight(), ImGui::GetTextLineHeight()}; }

    [[nodiscard]] static float labelWidth(std::string_view text, float maxLabelWidth) { return std::min(ImGui::CalcTextSize(text.data(), text.data() + text.size()).x, maxLabelWidth); }

    [[nodiscard]] static ImVec2 legendItemSize(std::string_view text, float maxLabelWidth, float scale) {
        const ImVec2 innerPad = legendInnerPadding(scale);
        return {innerPad.x + legendColorRectSize().x + labelWidth(text, maxLabelWidth) + (2.f * innerPad.x), legendItemHeight(scale)};
    }

    [[nodiscard]] static float realToImaginaryPartGap(float scale) { return ImGui::GetStyle().ItemSpacing.x * scale; }

    [[nodiscard]] static float widthOfItem(const ItemLabels& labels, float maxLabelWidth, float scale) {
        const float realPartWidth = legendItemSize(labels.name, maxLabelWidth, scale).x;
        if (!labels.imaginaryPartName.has_value()) {
            return realPartWidth;
        }
        return realPartWidth + realToImaginaryPartGap(scale) + legendItemSize(*labels.imaginaryPartName, maxLabelWidth, scale).x;
    }

    [[nodiscard]] static std::string sinkLabel(const UiGraphBlock& sink) {
        const std::string signalName = sink.blockSettings.value_or<std::string>("signal_name", std::string{});
        const std::string name       = signalName.empty() ? sink.blockSettings.value_or<std::string>("name", std::string{}) : signalName;
        const auto        signal     = charts::SinkRegistry::instance().getSink(sink.blockUniqueName);
        if (signal == nullptr || signal->metadata.legendKeys.empty()) {
            return name;
        }
        const DataGuard   guard  = signal->dataGuard();
        const std::string values = signal->hasDataSets() ? charts::legendValues(*signal, signal->dataSets().back()) : std::string{};
        return values.empty() ? name : std::format("{} ({})", name, values);
    }

    /// only complex signals have an imaginary part sink
    [[nodiscard]] static std::shared_ptr<SignalSink> imaginaryPartSink(const UiGraphBlock& sink) { return charts::SinkRegistry::instance().getSink(std::format("{}{}", sink.blockUniqueName, kImaginaryPartSuffix)); }

    [[nodiscard]] static ItemLabels itemLabels(const UiGraphBlock& sink) {
        ItemLabels labels{.name = sinkLabel(sink), .imaginaryPartName = std::nullopt};
        if (const auto imaginary = imaginaryPartSink(sink)) {
            labels.imaginaryPartName = std::string(imaginary->signalName());
        }
        return labels;
    }

    /// calculate where each item of the signal legend would go, at the given size parameters. does not do any intelligent fitting beyond wrapping items
    [[nodiscard]] static Layout layoutAtGivenFixedSize(std::span<const ItemLabels> labels, bool withAddSignalButton, float fontSize, float maxLabelWidth, float maxWidth, bool drawAsColumn) {
        const float       scale = fontSize / ImGui::GetFontSize();
        imw::FontWithSize font(ImGui::GetFont(), fontSize);
        const ImVec2      spacing     = ImGui::GetStyle().ItemSpacing * scale;
        const float       itemHeight  = legendItemHeight(scale);
        Layout            layout      = {.fontSize = fontSize, .maxLabelWidth = maxLabelWidth};
        ImVec2            cursor      = {0.f, 0.f};
        const auto        addToLayout = [&cursor, &layout, itemHeight, maxWidth, spacing](float itemWidth, bool startsRow) {
            if (cursor.x > 0.f && (startsRow || cursor.x + itemWidth > maxWidth)) {
                cursor = ImVec2{0.f, cursor.y + itemHeight + spacing.y};
            }
            layout.itemRects.emplace_back(cursor, cursor + ImVec2{itemWidth, itemHeight});
            layout.size = ImMax(layout.size, layout.itemRects.back().Max);
            cursor.x += itemWidth + spacing.x;
        };
        for (const ItemLabels& labelsOfItem : labels) {
            addToLayout(widthOfItem(labelsOfItem, maxLabelWidth, scale), drawAsColumn);
        }
        if (withAddSignalButton) {
            addToLayout(itemHeight, false);
        }
        return layout;
    }

    [[nodiscard]] static ImVec4 legendItemBackgroundColor(bool isHovered) {
        const Palette& palette = LookAndFeel::instance().palette();
        if (!isHovered) {
            return palette.legend.button;
        }
        return ImGui::IsMouseDown(ImGuiMouseButton_Left) ? palette.legend.buttonActive : palette.legend.buttonHovered;
    }

    /// When hovering the color rect, there should be a resize cursor (to indicate the color swatch can be dragged), and right clicking should open the color picker
    /// @returns whether the color swatch was right clicked
    [[nodiscard]] static bool doColorCursor(bool isHovered) {
        if (!isHovered) {
            return false;
        }
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        return ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    }

    static ClickResult drawLegendItem(std::uint32_t color, std::string_view text, bool enabled = true, float maxLabelWidth = std::numeric_limits<float>::max(), float scale = 1.f) {
        ClickResult result = ClickResult::None;

        imw::StyleVar     resetSpacing(ImGuiStyleVar_ItemSpacing, ImVec2{}); // no space between the swatch and the name
        const ImVec2      innerPad      = legendInnerPadding(scale);
        const ImVec2      colorRectSize = legendColorRectSize();
        const ImGuiStyle& style         = ImGui::GetStyle();
        const ImVec2      totalSize     = legendItemSize(text, maxLabelWidth, scale);
        const ImVec2      groupMin      = ImGui::GetCursorScreenPos();
        const ImVec2      groupMax      = groupMin + totalSize;
        const bool        groupHovered  = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(groupMin, groupMax);
        ImDrawList*       drawList      = ImGui::GetWindowDrawList();
        drawList->AddRectFilled(groupMin, groupMax, ImGui::GetColorU32(legendItemBackgroundColor(groupHovered)), style.FrameRounding);
        if (style.FrameBorderSize > 0.f) {
            drawList->AddRect(groupMin, groupMax, ImGui::GetColorU32(ImGuiCol_Border), style.FrameRounding, ImDrawFlags_None, style.FrameBorderSize);
        }

        const DashboardStyle& dashboardStyle           = LookAndFeel::instance().dashboardStyle;
        const float           colorRectBorderThickness = dashboardStyle.legendSwatchBorderThickness;
        {
            imw::PushCursorPosition cursorRestore;
            ImGui::SetCursorScreenPos(ImGui::GetCursorScreenPos() + innerPad);
            if (ImGui::InvisibleButton("##ColorBox", colorRectSize)) {
                result = ClickResult::Left;
            }
        }

        const ImVec2 colorRectMin = groupMin + ImVec2{innerPad.x, .5f * (totalSize.y - colorRectSize.y)};
        const ImVec2 colorRectMax = colorRectMin + colorRectSize;
        drawList->AddRectFilled(colorRectMin, colorRectMax, rgbToImGuiABGR(color, enabled ? 0xFF : 0x88), style.FrameRounding);
        drawList->AddRect(colorRectMin, colorRectMax, rgbToImGuiABGR(color), style.FrameRounding, ImDrawFlags_None, colorRectBorderThickness);

        const bool colorRectHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
        if (doColorCursor(colorRectHovered)) {
            result = ClickResult::RightColor;
        }

        if (ImGui::InvisibleButton(text.data(), totalSize)) {
            result = ClickResult::Left;
        }
        const ImVec2 labelMin = groupMin + ImVec2{innerPad.x + colorRectSize.x, 0.f} + innerPad;
        const ImVec2 labelMax = labelMin + ImVec2{labelWidth(text, maxLabelWidth), ImGui::GetTextLineHeight()};
        if (labelMax.x > labelMin.x) {
            imw::StyleColor textColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled));
            ImGui::RenderTextEllipsis(drawList, labelMin, labelMax, labelMax.x, text.data(), text.data() + text.size(), nullptr);
        }
        if (doColorCursor(!colorRectHovered && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup))) {
            result = ClickResult::RightName;
        }

        return result;
    }

    /// Returns true if the block was right-clicked
    bool drawSink(UiGraphBlock& sink, int index, float maxLabelWidth, float scale) {
        imw::ChangeId itemId(index);

        const ImVec2      itemMin    = ImGui::GetCursorScreenPos();
        const auto        color      = sink.blockSettings.value_or<std::uint32_t>("color", std::uint32_t{0});
        const auto        visible    = sink.blockSettings.value_or<bool>("visible", true);
        const auto&       uniqueName = sink.blockUniqueName;
        const std::string label      = sinkLabel(sink);

        // draw the legend item
        auto clickResult = drawLegendItem(color, label, visible, maxLabelWidth, scale);
        if (ImGui::IsItemHovered() && !ImGui::GetDragDropPayload()) {
            imw::Font tooltipFont(LookAndFeel::instance().fontNormal());
            setTooltip("%s", _dragDropEnabled ? "Drag/Toggle Signal" : "Toggle Signal");
        }

        if (clickResult == ClickResult::RightColor) {
            _editingSinkUniqueName = std::string(uniqueName);
            _openColorPopup        = true;
        }
        if (clickResult == ClickResult::Left) {
            sink.setSetting("visible", !visible);
        }

        // drag source - from global legend (empty source_chart_id = no removal needed)
        if (_dragDropEnabled) {
            if (auto dndSource = imw::DragDropSource(ImGuiDragDropFlags_None)) {
                using namespace charts;
                if (const auto& signalSink = SinkRegistry::instance().getSink(sink.blockUniqueName)) {
                    dnd::setupPayload(signalSink, {});
                    drawLegendItem(color, label, visible, maxLabelWidth, scale);
                }
            }
        }
        if (const auto imaginary = imaginaryPartSink(sink)) {
            imw::ChangeStrId  imaginaryPartIdScope("imaginary part"); // both parts' items have the same labels, e.g. "##ColorBox"
            const std::string imaginaryLabel(imaginary->signalName());
            ImGui::SetCursorScreenPos(itemMin + ImVec2{legendItemSize(label, maxLabelWidth, scale).x + realToImaginaryPartGap(scale), 0.f});
            if (drawLegendItem(imaginary->color(), imaginaryLabel, visible, maxLabelWidth, scale) == ClickResult::Left) {
                sink.setSetting("visible", !visible);
            }
            if (_dragDropEnabled) {
                if (auto dndSource = imw::DragDropSource(ImGuiDragDropFlags_None)) {
                    charts::dnd::setupPayload(imaginary, {});
                    drawLegendItem(imaginary->color(), imaginaryLabel, visible, maxLabelWidth, scale);
                }
            }
        }
        return clickResult == ClickResult::RightName;
    }

    /// Decide the layout of the signal legend items before drawing.
    /// @param drawAsColumn whether to insert a newline after every item
    [[nodiscard]] static Layout fitLayout(UiGraphModel& graphModel, ImVec2 maxSize, bool drawAsColumn, bool withAddSignalButton) {
        std::vector<UiGraphBlock*> sinks = graphModel.recursiveGatherPlotSinks();
        std::vector<ItemLabels>    labels;
        for (const UiGraphBlock* sink : sinks) {
            labels.push_back(itemLabels(*sink));
        }
        Layout layout = fitLayoutOfLabels(labels, maxSize, drawAsColumn, withAddSignalButton);
        layout.sinks  = std::move(sinks);
        return layout;
    }

    /// fitLayout() for items with the given labels, without Layout::sinks
    [[nodiscard]] static Layout fitLayoutOfLabels(std::span<const ItemLabels> labels, ImVec2 maxSize, bool drawAsColumn, bool withAddSignalButton) {
        const auto layoutAt = [&](float fontSize, float maxLabelWidth) { return layoutAtGivenFixedSize(labels, withAddSignalButton, fontSize, maxLabelWidth, maxSize.x, drawAsColumn); };

        // we are doing to do a linear search to find a good font size that fits in the available space, and we iterate by whole integer pixel values
        constexpr int   kSmallestFontSize    = 1;
        constexpr float kUnlimitedLabelWidth = std::numeric_limits<float>::max();
        const float     normalFontSize       = ImGui::GetFontSize();
        const float     minFontSize          = std::max(static_cast<float>(kSmallestFontSize), std::floor(normalFontSize * LookAndFeel::instance().dashboardStyle.legendMinFontScale));
        if (Layout layout = layoutAt(normalFontSize, kUnlimitedLabelWidth); layout.isSmallerThan(maxSize)) {
            return layout;
        }
        for (int fontSize = static_cast<int>(std::ceil(normalFontSize)) - 1; static_cast<float>(fontSize) >= minFontSize; --fontSize) {
            if (Layout layout = layoutAt(static_cast<float>(fontSize), kUnlimitedLabelWidth); layout.isSmallerThan(maxSize)) {
                return layout;
            }
        }

        if (layoutAt(minFontSize, 0.f).isSmallerThan(maxSize)) {
            float fittingLabelWidth = 0.f;
            float tooWideLabelWidth = 0.f;
            {
                imw::FontWithSize font(ImGui::GetFont(), minFontSize);
                for (const ItemLabels& labelsOfItem : labels) {
                    tooWideLabelWidth = std::max(tooWideLabelWidth, ImGui::CalcTextSize(labelsOfItem.name.c_str()).x);
                    if (labelsOfItem.imaginaryPartName.has_value()) {
                        tooWideLabelWidth = std::max(tooWideLabelWidth, ImGui::CalcTextSize(labelsOfItem.imaginaryPartName->c_str()).x);
                    }
                }
            }
            constexpr float kLabelWidthPrecision = 1.f;
            while (tooWideLabelWidth - fittingLabelWidth > kLabelWidthPrecision) {
                const float labelWidth = .5f * (fittingLabelWidth + tooWideLabelWidth);
                if (layoutAt(minFontSize, labelWidth).isSmallerThan(maxSize)) {
                    fittingLabelWidth = labelWidth;
                } else {
                    tooWideLabelWidth = labelWidth;
                }
            }
            return layoutAt(minFontSize, fittingLabelWidth);
        }

        for (int fontSize = static_cast<int>(minFontSize) - 1; fontSize > kSmallestFontSize; --fontSize) {
            if (Layout layout = layoutAt(static_cast<float>(fontSize), 0.f); layout.isSmallerThan(maxSize)) {
                return layout;
            }
        }
        return layoutAt(static_cast<float>(kSmallestFontSize), 0.f);
    }

    struct DrawResult {
        std::string rightClickedSinkName; // empty if no signal was right-clicked
        bool        isAddSignalButtonPressed = false;
        ImRect      addSignalButtonRect; // where the button would be drawn if it was not hidden, empty without the button
    };

    /// Drags a popup which has a color picker that edits the "color" field of the currently selected sink
    void drawSinkColorPopup(UiGraphModel& graphModel) {
        if (_openColorPopup) {
            ImGui::OpenPopup("SinkColorPopup");
        }
        auto popup = Popup("SinkColorPopup", PopupOptions{.flags = PopupFlags::None});
        if (!popup) {
            return;
        }
        UiGraphBlock* editingSink = graphModel.recursiveFindBlockByUniqueName(_editingSinkUniqueName).block;
        if (editingSink == nullptr) {
            return;
        }
        auto          colorIter = editingSink->blockSettings.find("color");
        std::uint32_t c         = colorIter != std::end(editingSink->blockSettings) ? colorIter->second.value_or(std::uint32_t{}) : std::uint32_t{};
        ImVec4        col       = ImGui::ColorConvertU32ToFloat4(rgbToImGuiABGR(c));
        float         rgb[3]{col.x, col.y, col.z};
        if (LookAndFeel::instance().usesSheetPopups()) {
            // otherwise the colorpicker doesn't take up the full width of the sheet, so this makes better use of screen real estate
            ImGui::SetNextItemWidth(ImGui::GetFrameHeight() * LookAndFeel::instance().colorPickerWidthFrameHeightRatio);
        }
        if (ImGui::ColorPicker3("##color", rgb, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_PickerHueBar)) {
            auto newColor = float3ToRGB(rgb);
            editingSink->setSetting("color", newColor);
        }
        suppressSwipeGestureWhileItemActive();
    }

    /// Draws relative to the current cursor position.
    /// @param firstRowLineHeight the legend is centered vertically in this height, if possible
    /// @param addSignalButtonHidden draws the Add Signal button after the signals, slid out of sight by this AutoHide::hidden
    DrawResult draw(UiGraphModel& graphModel, const Layout& layout, float firstRowLineHeight = 0.f, std::optional<float> addSignalButtonHidden = std::nullopt) noexcept {
        using namespace charts;
        _openColorPopup = false;

        const float  scale          = layout.fontSize / ImGui::GetFontSize(); // of the padding and spacing
        const float  verticalOffset = std::max(0.f, .5f * (firstRowLineHeight - layout.size.y));
        const ImVec2 origin         = ImGui::GetCursorScreenPos() + ImVec2{0.f, verticalOffset};
        DrawResult   result;
        {
            imw::Group        group;
            imw::FontWithSize font(ImGui::GetFont(), layout.fontSize);
            {
                imw::ChangeStrId idScope(kIdScope);
                for (std::size_t index = 0UZ; index < layout.sinks.size(); ++index) {
                    ImGui::SetCursorScreenPos(origin + layout.itemRects[index].Min);
                    if (drawSink(*layout.sinks[index], static_cast<int>(index), layout.maxLabelWidth, scale)) {
                        result.rightClickedSinkName = layout.sinks[index]->blockUniqueName;
                    }
                }
            }
            if (addSignalButtonHidden.has_value() && layout.itemRects.size() > layout.sinks.size()) {
                result.addSignalButtonRect = ImRect(origin + layout.itemRects.back().Min, origin + layout.itemRects.back().Max);
                ImGui::SetCursorScreenPos(result.addSignalButtonRect.Min);
                result.isAddSignalButtonPressed = components::drawSlidOutOfSight(*addSignalButtonHidden, [&] { return drawAddSignalButton(result.addSignalButtonRect.GetSize()); });
            }
        }
        _legendSize = layout.size + ImVec2{0.f, verticalOffset};

        drawSinkColorPopup(graphModel);
        dnd::acceptLegendDrop();

        return result;
    }

    static bool drawAddSignalButton(ImVec2 size) {
        const Palette&  palette = LookAndFeel::instance().palette();
        imw::StyleColor buttonStyle(ImGuiCol_Button, palette.header.mainWindowButtonBackground);
        imw::StyleColor buttonActiveStyle(ImGuiCol_ButtonActive, palette.header.mainWindowButtonBackgroundActive);
        imw::StyleColor buttonHoveredStyle(ImGuiCol_ButtonHovered, palette.header.mainWindowButtonBackgroundHovered);
        imw::StyleVar   noPadding(ImGuiStyleVar_FramePadding, ImVec2{});
        const bool      isPressed = glyphButton("\u{F067}##addSignal", size, palette.header.mainWindowButtonIcon, LookAndFeel::instance().fontIconsSolid, LookAndFeel::instance().dashboardStyle.legendAddButtonIconScale * size.y);
        if (ImGui::IsItemHovered()) {
            imw::Font tooltipFont(LookAndFeel::instance().fontNormal());
            setTooltip("add signal");
        }
        return isPressed;
    }
};

} // namespace gr::od

#endif // OPENDIGITIZER_GLOBAL_SIGNAL_LEGEND_HPP
