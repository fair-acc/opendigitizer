#ifndef OPENDIGITIZER_UI_COMPONENTS_MARKDOWN_VIEW_HPP
#define OPENDIGITIZER_UI_COMPONENTS_MARKDOWN_VIEW_HPP

#include <opendigitizer/formula/Formula.hpp>
#include <opendigitizer/markdown/Markdown.hpp>

#include <gnuradio-4.0/Tag.hpp>

#include <imgui.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gr::od {

enum class ImageKind : std::uint8_t { unknown, png, jpeg, svg };

/// by signature: PNG's eight bytes (ISO/IEC 15948, 5.2), JPEG's start-of-image marker FF D8 FF (ITU-T T.81, B.1.1.3), SVG as text opening with `<svg` or `<?xml`
[[nodiscard]] ImageKind imageKindOf(std::span<const std::uint8_t> bytes) noexcept;

struct Picture {
    int                       width  = 0;
    int                       height = 0;
    std::vector<std::uint8_t> rgba; // straight, row by row
};

/// a Markdown document with its formulas and pictures rasterised, drawn as long as its source, text size and ink stay
struct PreparedMarkdown {
    opendigitizer::markdown::Document                                   document;
    std::map<std::string, opendigitizer::formula::Formula, std::less<>> formulas         = {}; // by `$`, or `$$` for display style, then the LaTeX
    std::map<std::string, std::shared_ptr<const Picture>, std::less<>>  pictures         = {}; // by the resource name `![alt](name)` refers to; shared with the same document resized
    std::string                                                         notice           = {}; // what of the source is not shown, drawn dimmed as the last line; empty: all of it is
    float                                                               textSize         = 0.f;
    ImU32                                                               ink              = 0U;
    float                                                               framebufferScale = 1.f; // the DisplayFramebufferScale its formulas and pictures are rasterised at
};

/// `source` is a document, not slides (opendigitizer::markdown::Syntax), read up to 32 KiB;
/// `resources` holds each picture's bytes (gr::Tensor<std::uint8_t>) under its name;
/// any other name is a path among the app's embedded assets (`assets/...`), in the dark style its `_dark` variant where there is one;
/// a picture it cannot decode, or past 128 MiB of decoded pictures, is left out: its alternative text shows
[[nodiscard]] std::shared_ptr<const PreparedMarkdown> prepareMarkdown(std::string_view source, const gr::property_map& resources, float textSize, ImU32 ink, opendigitizer::markdown::LineBreaks lineBreaks = opendigitizer::markdown::LineBreaks::markdown);

/// `prepared` at another text size: its formulas rasterised anew, its pictures shared, so only for an unchanged framebuffer scale
[[nodiscard]] std::shared_ptr<const PreparedMarkdown> resizedMarkdown(const std::shared_ptr<const PreparedMarkdown>& prepared, float textSize);

struct ColumnContent {
    float widestWord = 0.f;
    float widestLine = 0.f; // of a cell that does not wrap
};
/// each between its widest word and its widest line, by the same share of the difference, so that a table fills `available`;
/// it is wider when its words are, narrower when no cell needs to wrap
[[nodiscard]] std::vector<float> columnWidths(std::span<const ColumnContent> columns, float available);

/// the words of a document as drawn last, in reading order, and those of them the mouse selected
struct MarkdownWords {
    struct Word {
        ImVec2      min;  // its line's top
        ImVec2      max;  // its line's bottom
        std::string text; // with the space or line end after it; a formula's source
        std::string link; // the web address a click opens
    };
    std::vector<Word>                                  placed;
    std::optional<std::pair<std::size_t, std::size_t>> selected; // first and last, in the order dragged over

    [[nodiscard]] bool        isSelected(std::size_t word) const { return selected && word >= std::min(selected->first, selected->second) && word <= std::max(selected->first, selected->second); }
    [[nodiscard]] std::string selectedText() const;
};

/// draws from the cursor, its lines wrapped at `wrapWidth` unless `wraps` is false, and moves the cursor below, as one item; `words` are placed anew;
/// tables, rules and display formulas keep to `wrapWidth` either way;
/// a fenced block, or a table of long words, takes up to `widest`, then shrinks, then scrolls sideways;
/// returns the size drawn
ImVec2 drawMarkdown(const std::shared_ptr<const PreparedMarkdown>& prepared, float wrapWidth, bool wraps, MarkdownWords& words, float widest = std::numeric_limits<float>::infinity());

/// a Markdown text kept prepared while its source, its resources (`resourcesId`), the ink and the framebuffer scale stay;
/// another text size re-rasterises only its formulas
struct MarkdownPane {
    std::shared_ptr<const PreparedMarkdown> prepared;
    std::string                             source;
    double                                  resourcesId = -1.0; // e.g. the time of the event that brought them; negative: none
    MarkdownWords                           words;

    [[nodiscard]] bool isStale(std::string_view text, double resourcesIdentity, ImU32 ink) const;
    [[nodiscard]] bool showsPictureOf(const gr::property_map& resources) const; // whether a `![alt](name)` of the prepared text names one of `resources`
    void               prepare(std::string text, const gr::property_map& resources, double resourcesIdentity, float textSize, ImU32 ink, opendigitizer::markdown::LineBreaks lineBreaks = opendigitizer::markdown::LineBreaks::markdown);
    /// at the cursor in the current font, at `textSize`; returns the size drawn;
    /// the mouse selects words, Ctrl+C copies them, a right click offers the whole source, a click opens a link in the system's browser
    ImVec2 draw(float textSize, float wrapWidth, bool wraps = true, float widest = std::numeric_limits<float>::infinity());
};

/// a GR4 block's `Description` as Markdown whose line breaks are as written:
/// its first non-blank line, if `@brief`, in bold, another line's leading `@tag` in bold, `@code` and `@endcode` as fences, `<pre>` and `</pre>` lines dropped
[[nodiscard]] std::string markdownOfBlockDescription(std::string_view description);

} // namespace gr::od

#endif // OPENDIGITIZER_UI_COMPONENTS_MARKDOWN_VIEW_HPP
