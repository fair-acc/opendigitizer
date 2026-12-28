#ifndef OPENDIGITIZER_CHARTS_TEXTCHART_HPP
#define OPENDIGITIZER_CHARTS_TEXTCHART_HPP

#include "../components/MarkdownView.hpp"
#include "Chart.hpp"
#include "SignalSink.hpp"

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/basic/FormatText.hpp>
#include <gnuradio-4.0/formatter/ValueFormatter.hpp>

#include <imgui.h>

#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>

namespace gr::od::charts {

struct TextChart : gr::Block<TextChart, gr::Drawable<gr::UICategory::Content, "ImGui">>, Chart {
    using Description = gr::Doc<R""(@brief shows Markdown with formulas and pictures: its `text`, or a text that an event brings, e.g. a FormatText block's caption.

- the newest event whose `user_data` holds `key` replaces `text`;
- a picture `![alt](name)` is that event's entry `name`, else the app's embedded asset of that path.)"">;
    template<typename T, gr::meta::fixed_string description = "", typename... Arguments>
    using A = gr::Annotated<T, description, Arguments...>;

    static constexpr SignalKind       kSupportedSignals = SignalKind::Events;
    static constexpr std::string_view kChartTypeName    = "TextChart";
    static constexpr float            kTextScale        = 1.3f;        // of the chart font: a caption reads from a distance
    static constexpr float            kMinTextPoints    = 10.f;        // the text shrinks to this before it scrolls
    static constexpr float            kPixelsPerPoint   = 96.f / 72.f; // at 96 dpi, before the UI's font scale
    static constexpr float            kLeastShrink      = .95f;        // per frame, so the fit ends within a few frames

    enum class Scroll : std::uint8_t { none, vertical, horizontal, both };

    A<std::string, "chart name", gr::Visible>                                                                                      chart_name;
    A<std::string, "chart title">                                                                                                  chart_title;
    A<std::vector<std::string>, "data sinks", gr::Visible>                                                                         data_sinks = {};
    A<std::string, "key", gr::Visible, gr::Doc<"entry of an event's user_data shown">>                                             key        = "text";
    A<std::string, "text", gr::Visible, gr::Doc<"Markdown shown until an event holds `key`">>                                      text;
    A<Scroll, "scroll", gr::Visible, gr::Doc<"scrollbars offered once the text, shrunk to 10 pt, still does not fit; none clips">> scroll           = Scroll::both;
    A<bool, "wrap", gr::Visible, gr::Doc<"lines wrap at the pane's width">>                                                        wrap             = true;
    A<bool, "keep line breaks", gr::Visible, gr::Doc<"lines end as written; else, as in Markdown, a paragraph's lines join">>      keep_line_breaks = false;

    GR_MAKE_REFLECTABLE(TextChart, chart_name, chart_title, data_sinks, key, text, scroll, wrap, keep_line_breaks);

    MarkdownPane _pane;                  // its resources' identity: the time of the event whose pictures it holds
    float        _fittedSize      = 0.f; // the text size that fits _fittedPane
    float        _fittedStartSize = 0.f; // the size the fit started from; zero: not fitted yet
    bool         _fittedWraps     = true;
    ImVec2       _fittedPane;
    ImVec2       _drawnExtent; // last frame's, at _fittedSize

    gr::work::Result work(std::size_t = std::numeric_limits<std::size_t>::max()) noexcept { return {0UZ, 0UZ, gr::work::Status::OK}; }

    gr::work::Status draw(const gr::property_map& config = {}) {
        [[maybe_unused]] auto [plotFlags, plotSize, showLegend, chartMode, showGrid, chartStyle] = prepareDrawPrologue(config);
        const ImU32 ink                                                                          = ImGui::GetColorU32(ImGuiCol_Text);
        const float startSize                                                                    = kTextScale * ImGui::GetFontSize();
        const float minSize                                                                      = kMinTextPoints * kPixelsPerPoint * ImGui::GetStyle().FontScaleMain * ImGui::GetStyle().FontScaleDpi;

        std::string      source       = text.value;
        double           eventSeconds = -1.0;
        gr::property_map resources;
        const auto       isNewText        = [&] { return _pane.prepared == nullptr || source != _pane.source; };
        const auto       arePicturesStale = [&] { return _pane.isStale(source, eventSeconds, ink); }; // the ink tones SVG pictures, the scale sets their pixels
        if (!_signalSinks.empty() && _signalSinks.front()) {
            const auto guard = _signalSinks.front()->dataGuard();
            if (const DatedMap* holder = holderOf(_signalSinks.front()->events(), key.value)) {
                source                    = *textOf(*holder, key.value);
                const auto eventResources = *holder->map.find(gr::tag::kUserData.shortKey())->second.get_if<gr::property_map>();
                eventSeconds              = isNewText() || _pane.showsPictureOf(eventResources) ? holder->utcSeconds : _pane.resourcesId; // a later event with the same text and none of its pictures changes nothing shown
                if (arePicturesStale()) {
                    resources = eventResources; // a copy, read after the guard
                }
            }
        }
        if (isNewText() || plotSize != _fittedPane || startSize != _fittedStartSize || wrap.value != _fittedWraps) {
            _fittedSize      = startSize;
            _fittedStartSize = startSize;
            _fittedWraps     = wrap.value;
            _fittedPane      = plotSize;
        } else {
            _fittedSize = fittedTextSize(_fittedSize, _drawnExtent, plotSize, wrap.value, minSize);
        }
        if (arePicturesStale()) {
            _pane.prepare(std::move(source), resources, eventSeconds, _fittedSize, ink, keep_line_breaks ? opendigitizer::markdown::LineBreaks::asWritten : opendigitizer::markdown::LineBreaks::markdown);
        }

        const float besideHorizontalBar = plotSize.y - ImGui::GetStyle().ScrollbarSize;                               // the height a horizontal scrollbar leaves, so that no vertical one appears
        ImGui::SetNextWindowContentSize(ImVec2{0.f, scroll.value == Scroll::horizontal ? besideHorizontalBar : 0.f}); // zero: as drawn
        const ImGuiWindowFlags acrossToo = scroll.value == Scroll::vertical ? ImGuiWindowFlags_None : ImGuiWindowFlags_HorizontalScrollbar;
        const ImGuiWindowFlags scrolling = scroll.value == Scroll::none ? ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse : acrossToo;
        if (ImGui::BeginChild("##text", plotSize, ImGuiChildFlags_None, scrolling)) {
            _drawnExtent = _pane.draw(_fittedSize, ImGui::GetContentRegionAvail().x, wrap.value);
        }
        ImGui::EndChild();
        return gr::work::Status::OK;
    }

    /// the next frame's text size: `size` while `drawn` fits `pane`, else smaller by the overflow (by its square root for wrapped text, whose height grows with the area of its glyphs), at least 5 % and down to `minSize`
    [[nodiscard]] static float fittedTextSize(float size, ImVec2 drawn, ImVec2 pane, bool wraps, float minSize) {
        const bool fits = drawn.y <= pane.y && (wraps || drawn.x <= pane.x);
        if (fits || size <= minSize) {
            return size;
        }
        const float ratio = wraps ? std::sqrt(pane.y / drawn.y) : std::min(pane.x / drawn.x, pane.y / drawn.y);
        return std::max(minSize, size * std::min(ratio, kLeastShrink));
    }

    /// the newest event whose `user_data` holds `key`; nullptr when none does
    [[nodiscard]] static const DatedMap* holderOf(std::span<const DatedMap> events, std::string_view key) {
        const auto holding = std::ranges::find_if(events | std::views::reverse, [key](const DatedMap& event) { return textOf(event, key).has_value(); });
        return holding == std::ranges::end(events | std::views::reverse) ? nullptr : &*holding;
    }

    /// `key` in the event's `user_data`, a number formatted; nothing when it is not there
    [[nodiscard]] static std::optional<std::string> textOf(const DatedMap& event, std::string_view key) {
        const auto userData = event.map.find(gr::tag::kUserData.shortKey());
        if (userData == event.map.end()) {
            return std::nullopt;
        }
        const std::optional<gr::property_map> entries = userData->second.get_if<gr::property_map>();
        if (!entries || !entries->contains(key)) {
            return std::nullopt;
        }
        return gr::basic::writtenText(entries->find(key)->second);
    }

    void settingsChanged(const gr::property_map& /*oldSettings*/, const gr::property_map& newSettings) {
        applyChartSettings(newSettings);
        if (newSettings.contains("keep_line_breaks")) {
            _pane = {};
        }
    }
};

} // namespace gr::od::charts

#endif // OPENDIGITIZER_CHARTS_TEXTCHART_HPP
