#include "ThemeLayout.hpp"

#include "../common/AppState.hpp"
#include "../common/FramePacer.hpp"
#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "../layout/SvgLayoutDecorations.hpp"

#include <cmrc/cmrc.hpp>
#include <gnuradio-4.0/Logger.hpp>
#include <gnuradio-4.0/meta/reflection.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <ranges>
#include <utility>
#include <vector>

CMRC_DECLARE(ui_assets);

namespace gr::od::components {

namespace {

constexpr std::string_view kEmbeddedUriScheme = "embedded:";

[[nodiscard]] ImVec4 inheritedTextColorOfNode(const layout::SvgLayout& svgLayout, std::size_t node, ImGuiCol textColor) {
    for (std::optional<std::size_t> ancestor = node; ancestor; ancestor = svgLayout.nodes[*ancestor].parent) {
        if (const std::string& paletteKey = svgLayout.nodes[*ancestor].textColor; !paletteKey.empty()) {
            return LookAndFeel::instance().colorOfPaletteKey(paletteKey).value_or(ImGui::GetStyleColorVec4(textColor));
        }
    }
    return ImGui::GetStyleColorVec4(textColor);
}

[[nodiscard]] bool doesConditionHold(LayoutCondition condition, std::span<const LayoutCondition> conditionsThatHold, const ImRect& root) {
    using enum LayoutCondition;
    switch (condition) {
    case compact: return gAppState.compact;
    case editable: return gAppState.editable;
    case isLandscape: return root.GetWidth() > root.GetHeight();
    case hasStatusBarBlocks:
    case showToolbar:
    case statusBarShown: return std::ranges::contains(conditionsThatHold, condition);
    }
    std::unreachable();
}

[[nodiscard]] layout::LayoutConditions layoutConditionsWhereOnly(std::span<const LayoutCondition> conditionsThatHold, const ImRect& root) {
    layout::LayoutConditions conditions;
    for (const LayoutCondition condition : gr::meta::enumValues<LayoutCondition>()) {
        conditions.emplace(gr::meta::enumName(condition).value_or(""), doesConditionHold(condition, conditionsThatHold, root));
    }
    return conditions;
}

[[nodiscard]] std::string withoutControlCharacters(std::string_view text) {
    return text | std::views::transform([](char character) { return static_cast<unsigned char>(character) < 0x20U || character == '\x7F' ? '?' : character; }) | std::ranges::to<std::string>();
}

template<typename... Args>
void warnAboutLayout(std::format_string<Args...> format, Args&&... args) {
    gr::log::warning("layout {}", withoutControlCharacters(std::format(format, std::forward<Args>(args)...)));
}

} // namespace

/// "file.svg#id": the layout is the <svg> element of that id in the file
[[nodiscard]] std::pair<std::string_view, std::string_view> fileAndElementIdOfUri(std::string_view uri) {
    const std::size_t hash = uri.rfind('#');
    return hash == std::string_view::npos ? std::pair{uri, std::string_view{}} : std::pair{uri.substr(0UZ, hash), uri.substr(hash + 1UZ)};
}

bool hasNodeOfWidget(const layout::SvgLayout& svgLayout, std::string_view widget) {
    return std::ranges::any_of(svgLayout.nodes, [widget](const layout::LayoutNode& node) { return node.widget == widget; });
}

layout::SvgLayout readAndParseLayout(std::string_view svgFilePath) {
    const auto [path, elementId]                       = fileAndElementIdOfUri(svgFilePath);
    const cmrc::file                              file = cmrc::ui_assets::get_filesystem().open(std::string(path));
    const std::string_view                        text(file.begin(), file.size());
    const std::expected<std::string, std::string> selected = elementId.empty() ? std::expected<std::string, std::string>{std::string(text)} : layout::detail::svgDocumentOfElementWithId(text, elementId);
    if (!selected) {
        warnAboutLayout("'{}' is embedded but {}", svgFilePath, selected.error());
        return {};
    }
    std::expected<layout::SvgLayout, std::string> parsed = layout::parseSvgLayout(*selected);
    if (!parsed) {
        warnAboutLayout("'{}' is embedded but cannot be parsed: {}", svgFilePath, parsed.error());
        return {};
    }
    for (const std::string& warning : parsed->warnings) {
        warnAboutLayout("'{}': {}", svgFilePath, warning);
    }
    return std::move(*parsed);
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
    if (svgLayout.drawing && !placed.empty() && placed.front()) {
        std::vector<layout::DrawingFill> fills;
        std::vector<std::string>         hiddenIds;
        for (std::size_t node = 0UZ; node < svgLayout.nodes.size(); ++node) {
            const layout::LayoutNode& drawn = svgLayout.nodes[node];
            if (!drawn.isPartOfDrawing) {
                continue;
            }
            if (!placed[node]) {
                hiddenIds.push_back(drawn.id);
            } else if (const std::optional<ImVec4> color = LookAndFeel::instance().colorOfPaletteKey(drawn.fillColor)) {
                fills.push_back(layout::DrawingFill{.id = drawn.id, .color = ImGui::ColorConvertFloat4ToU32(*color)});
            }
        }
        layout::drawStretched(*ImGui::GetWindowDrawList(), svgLayout.drawing, *placed.front(), fills, hiddenIds);
    }
    for (std::size_t node = 0UZ; node < svgLayout.nodes.size(); ++node) {
        const layout::LayoutNode& layoutNode = svgLayout.nodes[node];
        if (!placed[node]) {
            continue;
        }
        if (layoutNode.isPartOfDrawing) {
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
            imw::StyleColor textColor(ImGuiCol_Text, inheritedTextColorOfNode(svgLayout, node, ImGuiCol_Text));
            imw::StyleColor disabledTextColor(ImGuiCol_TextDisabled, inheritedTextColorOfNode(svgLayout, node, ImGuiCol_TextDisabled));
            // ImGui sizes a widget given a size of 0 to its contents
            drawWidgetOfNode(node, ImRect(placed[node]->Min, ImMax(placed[node]->Max, placed[node]->Min + ImVec2{1.f, 1.f})));
        }
        ImGui::PopClipRect();
    }
    // a widget which drew nothing left the cursor where it was placed, past the window's contents, which ImGui rejects
    ImGui::SetCursorScreenPos(cursorBeforeLayout);
}

LayoutOfUri::LayoutOfUri(std::string_view defaultLayoutPath, std::string_view requiredWidget) : _defaultLayout(defaultLayoutPath.empty() ? layout::SvgLayout{} : readAndParseLayout(defaultLayoutPath)), _requiredWidget(requiredWidget) {}

void LayoutOfUri::reportWarningsOnce(std::span<const std::string> warnings) {
    for (const std::string& warning : warnings) {
        if (_reportedWarnings.insert(warning).second) {
            warnAboutLayout("'{}': {}", _uri, warning);
        }
    }
}

const layout::SvgLayout& LayoutOfUri::layoutOfUri(std::string_view uri) {
    if (uri != _uri) {
        startReading(uri);
    }
    return layoutOfCurrentUri();
}

const layout::SvgLayout& LayoutOfUri::layoutOfCurrentUri() {
    receiveBytes();
    return _layout ? *_layout : _defaultLayout;
}

LayoutAndPlacement LayoutOfUri::place(const layout::SvgLayout& svgLayout, std::span<const LayoutCondition> conditionsThatHold, const ImRect& root, const layout::PreferredSizes& preferredSizes) {
    const layout::LayoutConditions conditions  = layoutConditionsWhereOnly(conditionsThatHold, root);
    const auto                     placeLayout = [this, &conditions, &root, &preferredSizes](const layout::SvgLayout& displayedLayout) {
        const layout::DisplayedNodes displayed = layout::resolveDisplayedNodes(displayedLayout, conditions);
        reportWarningsOnce(displayed.warnings);
        return layout::resolveLayout(displayedLayout, displayed.isDisplayed, root, preferredSizes);
    };
    layout::NodeRegionRects placed = placeLayout(svgLayout);
    if (isWidgetPlaced(svgLayout, placed, _requiredWidget)) {
        return {.svgLayout = svgLayout, .placed = std::move(placed)};
    }
    reportWarningsOnce(std::array{std::format("places no {} in this state of the application, using the default layout", _requiredWidget)});
    return {.svgLayout = _defaultLayout, .placed = placeLayout(_defaultLayout)};
}

void LayoutOfUri::startReading(std::string_view uri) {
    _uri = uri;
    _reader.reset();
    _bytes.clear();
    _readError.reset();
    _layout.reset();
    _reportedWarnings.clear();
    const std::string_view location = fileAndElementIdOfUri(uri).first;
    if (location.starts_with(kEmbeddedUriScheme)) {
        const std::string path(location.substr(kEmbeddedUriScheme.size()));
        if (const auto assets = cmrc::ui_assets::get_filesystem(); assets.is_file(path)) {
            const cmrc::file file = assets.open(path);
            acceptLayoutText(std::string_view(file.begin(), file.size()));
        } else {
            if (!_isFileOptional) {
                warnAboutLayout("'{}': no such embedded file, using the default layout", _uri);
            }
        }
        return;
    }
    if (auto reader = gr::algorithm::fileio::readAsync(location); reader) {
        _reader = std::move(*reader);
    } else if (!_isFileOptional) {
        warnAboutLayout("'{}' cannot be read: {}, using the default layout", _uri, reader.error().message);
    }
}

void LayoutOfUri::receiveBytes() {
    bool isFinished = false;
    bool isReceived = true;
    while (_reader && isReceived && !isFinished) {
        isReceived = false;
        _reader->poll([this, &isReceived, &isFinished](const gr::algorithm::fileio::Reader::PollResult& result) {
            isReceived = true;
            if (!result.data) {
                _readError = result.data.error().message;
            } else if (_bytes.size() + result.data->size() > kMaxLayoutBytes) {
                _readError = std::format("larger than {} bytes", kMaxLayoutBytes);
            } else if (!_readError) {
                _bytes.append(reinterpret_cast<const char*>(result.data->data()), result.data->size());
            }
            isFinished = isFinished || result.isFinal || _readError.has_value();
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
        if (!_isFileOptional) {
            warnAboutLayout("'{}' cannot be read: {}, using the default layout", _uri, *_readError);
        }
        return;
    }
    acceptLayoutText(_bytes);
}

void LayoutOfUri::acceptLayoutText(std::string_view svgText) {
    const std::string_view                  elementId = fileAndElementIdOfUri(_uri).second;
    std::expected<std::string, std::string> selected  = elementId.empty() ? std::expected<std::string, std::string>{} : layout::detail::svgDocumentOfElementWithId(svgText, elementId);
    if (!selected) {
        if (!_isIdOptional) {
            warnAboutLayout("'{}': {}, using the default layout", _uri, selected.error());
        }
        return;
    }
    std::expected<layout::SvgLayout, std::string> parsed = layout::parseSvgLayout(elementId.empty() ? svgText : std::string_view{*selected});
    if (!parsed) {
        warnAboutLayout("'{}' cannot be parsed: {}, using the default layout", _uri, parsed.error());
        return;
    }
    if (!hasNodeOfWidget(*parsed, _requiredWidget)) {
        warnAboutLayout("'{}' has no {} widget, using the default layout", _uri, _requiredWidget);
        return;
    }
    reportWarningsOnce(parsed->warnings);
    _layout = std::move(*parsed);
}

std::string variantOfLayoutsUri(std::string_view uri, std::string_view page, bool isCompact) {
    constexpr std::string_view kSvgExtension = ".svg";
    const std::string_view     name          = uri.ends_with(kSvgExtension) ? uri.substr(0UZ, uri.size() - kSvgExtension.size()) : uri;
    return std::format("{}{}{}{}{}", name, page.empty() ? "" : "_", page, isCompact ? "_Compact" : "", kSvgExtension);
}

LayoutOfTheme::LayoutOfTheme(std::string_view id, LayoutIdIs idIs, std::string_view defaultLayoutsPath, std::string_view requiredWidget) : _id(id), _baseFile(defaultLayoutsPath.empty() ? std::string{} : std::format("{}#{}", defaultLayoutsPath, id), requiredWidget), _ownFile("", requiredWidget) {
    _baseFile._isIdOptional  = idIs == LayoutIdIs::optional;
    _ownFile._isFileOptional = true;
}

bool LayoutOfTheme::isReading() const {
    return _baseFile.isReading() || _ownFile.isReading() || std::ranges::any_of(_variants, [](const auto& variantAndLoader) { return variantAndLoader.second.isReading(); });
}

ThemeLayouts& themeLayouts() {
    static ThemeLayouts layouts;
    return layouts;
}

const layout::SvgLayout& LayoutOfTheme::layout() {
    const std::string& uri = LookAndFeel::instance().layouts.file;
    if (uri.empty()) {
        return _baseFile.defaultLayout();
    }
    if (uri != _layoutsUri) {
        _layoutsUri = uri;
        _variants.clear();
        _baseFileUri = std::format("{}#{}", uri, _id);
        std::string ownName{_id};
        ownName.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(ownName.front())));
        _ownFile.startReading(variantOfLayoutsUri(uri, ownName, false));
    }
    const std::string_view   page = gAppState.shownPageLabel;
    std::array<Variant, 3UZ> candidates;
    std::size_t              candidateCount = 0UZ;
    if (gAppState.compact && !page.empty()) {
        candidates[candidateCount++] = {.page = page, .isCompact = true};
    }
    if (gAppState.compact) {
        candidates[candidateCount++] = {.page = {}, .isCompact = true};
    }
    if (!page.empty()) {
        candidates[candidateCount++] = {.page = page, .isCompact = false};
    }
    for (const Variant& variant : std::span(candidates).first(candidateCount)) {
        auto [found, isNew] = _variants.try_emplace(variant, "", _baseFile._requiredWidget);
        LayoutOfUri& loader = found->second;
        if (isNew) {
            loader._isFileOptional = true;
            loader._isIdOptional   = true;
            loader.startReading(std::format("{}#{}", variantOfLayoutsUri(uri, variant.page, variant.isCompact), _id));
        }
        if (const layout::SvgLayout& variantLayout = loader.layoutOfCurrentUri(); loader.hasLayoutOfUri()) {
            return variantLayout;
        }
    }
    if (const layout::SvgLayout& ownLayout = _ownFile.layoutOfCurrentUri(); _ownFile.hasLayoutOfUri()) {
        return ownLayout;
    }
    return _baseFile.layoutOfUri(_baseFileUri); // read once needed, to warn about a required id only where no other file has it
}

} // namespace gr::od::components
