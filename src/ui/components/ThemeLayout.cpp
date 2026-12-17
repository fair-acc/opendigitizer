#include "ThemeLayout.hpp"

#include "../common/FramePacer.hpp"
#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "../layout/SvgLayoutDecorations.hpp"

#include <cmrc/cmrc.hpp>
#include <magic_enum.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <format>
#include <print>
#include <set>
#include <utility>

CMRC_DECLARE(ui_assets);

namespace gr::od::components {

namespace {

constexpr std::string_view kEmbeddedUriScheme = "embedded:";

/// the color of the `data-text-color` of `node` or of its nearest ancestor with one, else the current color of `textColor`
[[nodiscard]] ImVec4 textColorOfNode(const layout::SvgLayout& svgLayout, std::size_t node, ImGuiCol textColor) {
    for (std::optional<std::size_t> ancestor = node; ancestor; ancestor = svgLayout.nodes[*ancestor].parent) {
        if (const std::string& paletteKey = svgLayout.nodes[*ancestor].textColor; !paletteKey.empty()) {
            return LookAndFeel::instance().colorOfPaletteKey(paletteKey).value_or(ImGui::GetStyleColorVec4(textColor));
        }
    }
    return ImGui::GetStyleColorVec4(textColor);
}

[[nodiscard]] bool hasNodeOfWidget(const layout::SvgLayout& svgLayout, std::string_view widget) {
    return std::ranges::any_of(svgLayout.nodes, [widget](const layout::LayoutNode& node) { return node.widget == widget; });
}

[[nodiscard]] layout::LayoutConditions layoutConditionsWhereOnly(std::span<const LayoutCondition> conditionsThatHold) {
    layout::LayoutConditions conditions;
    for (const LayoutCondition condition : magic_enum::enum_values<LayoutCondition>()) {
        std::string name(magic_enum::enum_name(condition));
        name.front() = static_cast<char>(std::tolower(static_cast<unsigned char>(name.front())));
        conditions.emplace(std::move(name), std::ranges::contains(conditionsThatHold, condition));
    }
    return conditions;
}

} // namespace

layout::SvgLayout readAndParseLayout(std::string_view svgFilePath) {
    const cmrc::file                              file   = cmrc::ui_assets::get_filesystem().open(std::string(svgFilePath));
    std::expected<layout::SvgLayout, std::string> parsed = layout::parseSvgLayout(std::string_view(file.begin(), file.size()));
    assert(parsed.has_value() && parsed->warnings.empty());
    return std::move(*parsed);
}

void printLayoutWarningsOnce(std::span<const std::string> warnings) {
    static std::set<std::string, std::less<>> printedWarnings; // TODO: should probably clear this when theme / layout changes
    for (const std::string& warning : warnings) {
        if (printedWarnings.insert(warning).second) {
            std::println(stderr, "layout: {}", warning);
        }
    }
}

std::optional<ImRect> rectOfWidgetInPlacedLayout(const layout::SvgLayout& svgLayout, const layout::NodeRegionRects& placed, std::string_view widget) {
    for (std::size_t node = 0UZ; node < svgLayout.nodes.size(); ++node) {
        if (svgLayout.nodes[node].widget == widget && placed[node]) {
            return placed[node];
        }
    }
    return std::nullopt;
}

bool isWidgetPlaced(const layout::SvgLayout& svgLayout, const layout::NodeRegionRects& placed, std::string_view widget) { return rectOfWidgetInPlacedLayout(svgLayout, placed, widget).has_value(); }

void drawPlacedLayout(const layout::SvgLayout& svgLayout, const layout::NodeRegionRects& placed, const std::function<void(std::size_t, const ImRect&)>& drawWidgetOfNode) {
    const ImVec2 cursorBeforeLayout = ImGui::GetCursorScreenPos();
    for (std::size_t node = 0UZ; node < svgLayout.nodes.size(); ++node) {
        const layout::LayoutNode& layoutNode = svgLayout.nodes[node];
        if (!placed[node]) {
            continue;
        }
        if (layoutNode.widget.empty()) {
            if (const std::optional<ImVec4> color = LookAndFeel::instance().colorOfPaletteKey(layoutNode.fillColor)) {
                layout::drawLayoutDecorationOfNode(*ImGui::GetWindowDrawList(), svgLayout, placed, node, *color);
            }
            continue;
        }
        const ImRect clip = layoutNode.parent ? layout::visibleRectOfNode(svgLayout, placed, *layoutNode.parent) : *placed[node];
        ImGui::PushClipRect(clip.Min, clip.Max, true);
        {
            imw::StyleColor textColor(ImGuiCol_Text, textColorOfNode(svgLayout, node, ImGuiCol_Text));
            imw::StyleColor disabledTextColor(ImGuiCol_TextDisabled, textColorOfNode(svgLayout, node, ImGuiCol_TextDisabled));
            // ImGui sizes a widget given a size of 0 to its contents
            drawWidgetOfNode(node, ImRect(placed[node]->Min, ImMax(placed[node]->Max, placed[node]->Min + ImVec2{1.f, 1.f})));
        }
        ImGui::PopClipRect();
    }
    // a widget which drew nothing left the cursor where it was placed, past the window's contents, which ImGui rejects
    ImGui::SetCursorScreenPos(cursorBeforeLayout);
}

LayoutOfUri::LayoutOfUri(std::string_view defaultLayoutPath, std::string_view requiredWidget) : _defaultLayout(defaultLayoutPath.empty() ? layout::SvgLayout{} : readAndParseLayout(defaultLayoutPath)), _requiredWidget(requiredWidget) {}

const layout::SvgLayout& LayoutOfUri::layoutOfUri(std::string_view uri) {
    if (uri != _uri) {
        startReading(uri);
    }
    receiveBytes();
    return _layout ? *_layout : _defaultLayout;
}

LayoutAndPlacement LayoutOfUri::place(const layout::SvgLayout& svgLayout, std::span<const LayoutCondition> conditionsThatHold, const ImRect& root, const layout::PreferredSizes& preferredSizes) const {
    const layout::LayoutConditions conditions  = layoutConditionsWhereOnly(conditionsThatHold);
    const auto                     placeLayout = [&conditions, &root, &preferredSizes](const layout::SvgLayout& displayedLayout) {
        const layout::NodeIsDisplayedBools displayed = layout::resolveDisplayedNodes(displayedLayout, conditions);
        printLayoutWarningsOnce(displayed.warnings);
        return layout::resolveLayout(displayedLayout, displayed.isDisplayed, root, preferredSizes);
    };
    layout::NodeRegionRects placed = placeLayout(svgLayout);
    if (isWidgetPlaced(svgLayout, placed, _requiredWidget)) {
        return {.svgLayout = svgLayout, .placed = std::move(placed)};
    }
    printLayoutWarningsOnce(std::array{std::format("a layout places no {} in this state of the application, using the default layout", _requiredWidget)});
    return {.svgLayout = _defaultLayout, .placed = placeLayout(_defaultLayout)};
}

void LayoutOfUri::startReading(std::string_view uri) {
    _uri = uri;
    _reader.reset();
    _bytes.clear();
    _readError.reset();
    _layout.reset();
    if (uri.starts_with(kEmbeddedUriScheme)) {
        const std::string path(uri.substr(kEmbeddedUriScheme.size()));
        if (const auto assets = cmrc::ui_assets::get_filesystem(); assets.is_file(path)) {
            const cmrc::file file = assets.open(path);
            acceptLayoutText(std::string_view(file.begin(), file.size()));
        } else {
            std::println(stderr, "layout '{}': no such embedded file, using the default layout", _uri);
        }
        return;
    }
    if (auto reader = gr::algorithm::fileio::readAsync(uri); reader) {
        _reader = std::move(*reader);
    } else {
        std::println(stderr, "layout '{}' cannot be read: {}, using the default layout", _uri, reader.error().message);
    }
}

void LayoutOfUri::receiveBytes() {
    bool isFinished = false;
    bool isReceived = true;
    while (_reader && isReceived && !isFinished) {
        isReceived = false;
        _reader->poll([this, &isReceived, &isFinished](const gr::algorithm::fileio::Reader::PollResult& result) {
            isReceived = true;
            isFinished = result.isFinal;
            if (result.data) {
                _bytes.append(reinterpret_cast<const char*>(result.data->data()), result.data->size());
            } else {
                _readError = result.data.error().message;
            }
        });
    }
    if (!isFinished) {
        if (_reader) {
            globalFramePacer().requestFrame(); // to poll again, also while the application is idle
        }
        return;
    }
    _reader.reset();
    if (_readError) {
        std::println(stderr, "layout '{}' cannot be read: {}, using the default layout", _uri, *_readError);
        return;
    }
    acceptLayoutText(_bytes);
}

void LayoutOfUri::acceptLayoutText(std::string_view svgText) {
    std::expected<layout::SvgLayout, std::string> parsed = layout::parseSvgLayout(svgText);
    if (!parsed) {
        std::println(stderr, "layout '{}' cannot be parsed: {}, using the default layout", _uri, parsed.error());
        return;
    }
    if (!hasNodeOfWidget(*parsed, _requiredWidget)) {
        std::println(stderr, "layout '{}' has no {} widget, using the default layout", _uri, _requiredWidget);
        return;
    }
    for (const std::string& warning : parsed->warnings) {
        std::println(stderr, "layout '{}': {}", _uri, warning);
    }
    _layout = std::move(*parsed);
}

} // namespace gr::od::components
