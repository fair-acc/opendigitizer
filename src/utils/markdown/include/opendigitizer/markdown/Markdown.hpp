#ifndef OPENDIGITIZER_MARKDOWN_MARKDOWN_HPP
#define OPENDIGITIZER_MARKDOWN_MARKDOWN_HPP

#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace opendigitizer::markdown {

enum class InlineKind { text, emphasis, strong, strongEmphasis, code, link, image, math, footnote, lineBreak }; // `strongEmphasis`: `***both***`; `lineBreak`: a written `<br>`

struct InlineSpan {
    InlineKind  kind = InlineKind::text;
    std::string text;        // the visible text, a '\n' where a line kept as written ends; for an image, its alternative text
    std::string target;      // link or image reference, resolved against the package root by the caller
    std::string font   = {}; // `[words]{font=hand}`: a role or a face the deck names; empty is the surrounding face
    std::string size   = {}; // `[words]{size=80%}`, as written; empty is the surrounding size
    std::string colour = {}; // `[words]{colour=#c00000}`, as written; empty is the ink around it

    bool operator==(const InlineSpan&) const = default;
};

/// how a table column's cells sit in the width the column was given
enum class Alignment : std::uint8_t { left, centre, right };

enum class BlockKind { paragraph, heading, listItem, codeBlock, rule, directive, table, plot, formula };

/// how revealed blocks arrive: the `in=`, `from=` and `dur=` of a `:::step`
struct Reveal {
    std::string          kind    = {}; // fade, rise, wipe, grow or an effect's name; empty is at once
    std::optional<float> seconds = {}; // `dur=`, positive; absent is as long as its way of arriving takes
    std::string          from    = {}; // `from=left|right|above|below`: where a rise comes from, or a wipe starts; empty is below, or left

    bool operator==(const Reveal&) const = default;
};

/// one block of a presentation document; a reveal step belongs to the block, and a `:::step` fence numbers every
/// block after it
struct Block {
    BlockKind   kind    = BlockKind::paragraph;
    int         level   = 0;     // heading level 1-6, or list nesting depth from 0
    bool        ordered = false; // a numbered rather than a bulleted list item
    int         step    = 0;     // the reveal step this block first appears at
    std::string id      = {};    // stable anchor: an explicit {#id}, else derived from a heading's text
    std::string info    = {};    // fenced-code language, or the directive's name: gr4, layout, ...

    std::vector<InlineSpan>  spans = {}; // paragraph, heading and list-item content
    std::vector<std::string> lines = {}; // fenced-code content, verbatim

    std::vector<std::pair<std::string, std::string>> fields = {}; // a directive's `key: value` lines, or a heading's `{master=blank}` options

    std::vector<Alignment>               columns = {}; // table: one entry per column, taken from the delimiter row
    std::vector<std::vector<InlineSpan>> cells   = {}; // table: row-major and rectangular, the header row first

    bool             closed    = true; // a directive whose `:::` never came, and which therefore took every line after it
    std::vector<int> lineSteps = {};   // a code block revealed in steps: the step each of its `lines` first shows at; empty shows all

    Reveal reveal = {}; // `:::step {with in=...}`: arrives with the step before, in its own way; an empty kind is the step's

    [[nodiscard]] std::string_view field(std::string_view name) const noexcept;
    /// the name a region is known by: its anchor, else its directive's name
    [[nodiscard]] std::string_view name() const noexcept { return id.empty() ? std::string_view{info} : std::string_view{id}; }

    [[nodiscard]] std::size_t rowCount() const noexcept { return columns.empty() ? 0UZ : cells.size() / columns.size(); }

    /// row 0 is the header; a row shorter than the header was padded when the table was parsed, so this never fails
    [[nodiscard]] const std::vector<InlineSpan>& cellAt(std::size_t row, std::size_t column) const noexcept { return cells[row * columns.size() + column]; }

    bool operator==(const Block&) const = default;
};

/// the document's own metadata, from YAML front matter when `---` is the very first line; elsewhere `---` stays a rule
struct FrontMatter {
    std::string title;
    std::string author;
    std::string email;
    std::string numbering; // none, number or number-of-total; empty means number

    bool operator==(const FrontMatter&) const = default;
};

struct Document {
    std::vector<Block> blocks;
    FrontMatter        front;

    /// `[^label]: text` definitions, in the order they were written; a reference carries the label in its target
    std::vector<std::pair<std::string, std::vector<InlineSpan>>> footnotes;

    /// `:::step {after=2}`: a step that reveals itself that many seconds after the one before it, keyed by step number
    std::vector<std::pair<int, float>> stepDelays;

    /// `:::step {in=fade dur=0.6}`: how the blocks a step reveals arrive, keyed by step number; absent is at once
    struct StepReveal {
        int    step   = 0;
        Reveal reveal = {};

        bool operator==(const StepReveal&) const = default;
    };
    std::vector<StepReveal> stepReveals;

    /// the deck's `steps:`, for a step that names no way of arriving
    Reveal stepDefault = {};

    /// what the parser read past rather than understood, "line 12: ...", for the problems list
    std::vector<std::string> warnings = {};

    /// the step the counter stood at when the document, or the section, ended: a `:::step` after the last block is a
    /// step of its own, with nothing to show yet
    int lastStep = 0;

    [[nodiscard]] int                            stepCount() const noexcept;           // one more than the highest step any block carries, or `lastStep`
    [[nodiscard]] float                          delayBefore(int step) const noexcept; // seconds after which `step` reveals itself; negative waits for a key
    [[nodiscard]] const Reveal*                  revealOf(int step) const noexcept;    // how `step` arrives, else `stepDefault`; null is at once
    [[nodiscard]] const Block*                   withId(std::string_view id) const noexcept;
    [[nodiscard]] const std::vector<InlineSpan>* footnote(std::string_view label) const noexcept;

    bool operator==(const Document&) const = default;
};

/// a view of the presentation: the blocks under one heading, keyed by that heading's stable anchor
struct Section {
    std::string id;
    Document    document;

    bool operator==(const Section&) const = default;
};

enum class LineBreaks : std::uint8_t { markdown, asWritten }; // `markdown` joins a paragraph's lines, `asWritten` keeps them apart

/// `slides` adds the presentation format to Markdown: front matter, `%%` comments, `:::` fences, pauses, `{#anchor}`, footnotes, styled spans and `@step`;
/// in a `document` those are text as written, or what CommonMark makes of them
enum class Syntax : std::uint8_t { slides, document };

/// parses the CommonMark subset the presentation format uses; a bare web address or DOI is a link
[[nodiscard]] Document parseMarkdown(std::string_view source, LineBreaks lineBreaks = LineBreaks::markdown, Syntax syntax = Syntax::slides);

/// splits a document at headings of `level` or above; blocks before the first heading form a leading section
[[nodiscard]] std::vector<Section> sectionsOf(const Document& document, int level = 1);

/// the deck's SVG masters (`masters:` in index.yml, name and file) given to every slide: a slide whose `:::layout` names
/// no `source:` takes the one its heading picks (`{master=blank}`), else `default`; `{master=none}` takes none, a name
/// with a dot or slash is a file of its own. A `:::layout` without one is added. Runs before `sectionsOf`
void applyMasters(Document& document, std::span<const std::pair<std::string, std::string>> masters);

/// the prose a `:::<name>` box holds, parsed as a document of its own; the slide's footnotes travel with it, and its
/// steps count on from `firstStep`, the slide's step the box opened at, so a `:::step` before a box reveals it
[[nodiscard]] Document boxDocumentOf(std::span<const std::string> lines, const Document& slide, int firstStep = 0);

/// appends each footnote label a block cites, prose then table cells, that `labels` does not hold yet
void appendCitedLabels(const Block& block, std::vector<std::string>& labels);

/// what a deck cites, numbered in reading order across all its sections (IEEE), each once and first occurrence first;
/// a `:::<name>` box counts where it stands in the file; a `#view` link turns to a slide and is no reference
struct Citations {
    std::vector<std::string>                         footnotes;  // labels
    std::vector<std::pair<std::string, std::string>> references; // label, target
};
[[nodiscard]] Citations citationsOf(std::span<const Section> sections);

/// the marks of the citations at one place, as `1,4` or `1–4`: ascending, three or more in a row as a range, the rest by
/// commas; 0, a label no reference defines, as `?`
[[nodiscard]] std::string citationMarks(std::vector<int> numbers);

/// the citations one `:::references` slide lists when a long list is split across slides, both ends included
struct CitationRange {
    int first = 1;
    int last  = std::numeric_limits<int>::max(); // open: to the end, the deck's links included

    [[nodiscard]] bool contains(int number) const noexcept { return number >= first && number <= last; }
    [[nodiscard]] bool open() const noexcept { return last == std::numeric_limits<int>::max(); }

    bool operator==(const CitationRange&) const = default;
};

/// `1-12`, `13-` or `5`; empty is every citation; anything else, or an end before its start, is no range
[[nodiscard]] std::optional<CitationRange> citationRange(std::string_view written);

/// the first section whose `:::references`, in a box or not, lists citation `number`; none when no slide lists it
[[nodiscard]] const Section* sectionListing(std::span<const Section> sections, int number);

/// a deck's `:::figure`, numbered in order of appearance unless it opts out (`{#fig:id -}`) or the deck numbers none
struct Figure {
    std::string id;         // `fig:spectrum`, as `[](#fig:spectrum)` refers to it
    std::string caption;    // its `caption:` line, else its picture's alternative text
    std::string sectionId;  // the slide it is on
    int         number = 0; // 0: unnumbered

    /// how text refers to it: `Fig. 2`, or its caption when unnumbered
    [[nodiscard]] std::string name() const { return number > 0 ? std::format("Fig. {}", number) : caption; }
    /// what it says under it: `Fig. 2: the spectrum`
    [[nodiscard]] std::string captionLine() const { return number > 0 ? std::format("Fig. {}: {}", number, caption) : caption; }

    bool operator==(const Figure&) const = default;
};
[[nodiscard]] std::vector<Figure> figuresOf(std::span<const Section> sections, bool numbered = true);

/// the names in a comma-separated field (`next: architecture, demo`, `transitions: fade, fire`), in the author's
/// order; blank entries are dropped
[[nodiscard]] std::vector<std::string> parseNameList(std::string_view list);

/// the value of the first `key` in a list of `key: value` pairs; absent when no pair has that key
[[nodiscard]] std::optional<std::string_view> valueFor(std::span<const std::pair<std::string, std::string>> pairs, std::string_view key) noexcept;

/// whether a directive's name configures the slide; any other name is a content box whose lines are kept as written
[[nodiscard]] bool isConfigurationDirective(std::string_view name) noexcept;

/// a `:::<name>` directive the viewer gives no meaning of its own, so it is a box that holds prose
[[nodiscard]] bool isBox(const Block& block) noexcept;

/// whether a key of `:::layout` is a setting of the slide; any other key names an area of the master
[[nodiscard]] bool isLayoutSetting(std::string_view key) noexcept;

/// the file an area shows per colour scheme: `light.svg | dark.svg`, or one name for both
struct SchemeFiles {
    std::string_view light;
    std::string_view dark;

    bool operator==(const SchemeFiles&) const = default;
};

[[nodiscard]] SchemeFiles schemeFilesOf(std::string_view value) noexcept;

/// the anchor a heading gets when it carries no explicit `{#id}`: lowercase, spaces and punctuation to hyphens
[[nodiscard]] std::string slugOf(std::string_view heading);

/// the presenter notes of a document, joined from every `:::notes` block it holds; empty when it has none.
/// As in Markdown, the lines of a paragraph join with a space and a blank line separates paragraphs; a list item keeps
/// a line of its own, so each line of the result is a paragraph or an item and an empty line the gap between them
[[nodiscard]] std::string notesOf(const Document& document);

} // namespace opendigitizer::markdown

#endif // OPENDIGITIZER_MARKDOWN_MARKDOWN_HPP
