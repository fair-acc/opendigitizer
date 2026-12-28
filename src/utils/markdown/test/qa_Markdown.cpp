#include <boost/ut.hpp>

#include <opendigitizer/markdown/Markdown.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace opendigitizer::markdown;
using namespace boost::ut;

namespace {

[[nodiscard]] std::string plainText(const Block& block) {
    std::string text;
    for (const InlineSpan& span : block.spans) {
        text.append(span.text);
    }
    return text;
}

[[nodiscard]] std::string cellText(const Block& table, std::size_t row, std::size_t column) {
    std::string text;
    for (const InlineSpan& span : table.cellAt(row, column)) {
        text.append(span.text);
    }
    return text;
}
} // namespace

// Ground truth: the CommonMark examples for each construct, transcribed, plus the two directives this format adds
const suite<"Markdown"> markdownTests = [] {
    "an ATX heading carries its level and a slug derived from its text"_test = [] {
        const Document document = parseMarkdown("### Frequency domain\n");
        expect(eq(document.blocks.size(), 1UZ));
        expect(document.blocks.front().kind == BlockKind::heading);
        expect(eq(document.blocks.front().level, 3));
        expect(eq(plainText(document.blocks.front()), std::string{"Frequency domain"}));
        expect(eq(document.blocks.front().id, std::string{"frequency-domain"}));
    };

    "an explicit anchor overrides the derived slug"_test = [] {
        const Document document = parseMarkdown("# Overview {#intro}\n");
        expect(document.blocks.front().fields.empty()) << "an anchor alone is no option";
        expect(eq(document.blocks.front().id, std::string{"intro"}));
        expect(eq(plainText(document.blocks.front()), std::string{"Overview"}));
        expect(document.withId("intro") != nullptr);
        expect(document.withId("overview") == nullptr);
    };

    "consecutive lines form one paragraph and a blank line ends it"_test = [] {
        const Document document = parseMarkdown("first line\nsecond line\n\na second paragraph\n");
        expect(eq(document.blocks.size(), 2UZ));
        expect(eq(plainText(document.blocks.front()), std::string{"first line second line"}));
        expect(eq(plainText(document.blocks.back()), std::string{"a second paragraph"}));
    };

    "emphasis, strong emphasis and code spans are separated from their surrounding text"_test = [] {
        const Document document = parseMarkdown("plain *emphasised* and **strong** and `literal` text\n");
        const auto&    spans    = document.blocks.front().spans;
        expect(eq(spans.size(), 7UZ)) << "expected text, em, text, strong, text, code, text";
        expect(spans[0].kind == InlineKind::text);
        expect(eq(spans[0].text, std::string{"plain "}));
        expect(spans[1].kind == InlineKind::emphasis);
        expect(eq(spans[1].text, std::string{"emphasised"}));
        expect(spans[3].kind == InlineKind::strong);
        expect(eq(spans[3].text, std::string{"strong"}));
        expect(spans[5].kind == InlineKind::code);
        expect(eq(spans[5].text, std::string{"literal"}));
    };

    // Ground truth: Pandoc's bracketed span, `[words]{key=value}`, with the attributes this viewer reads
    "three asterisks set words bold and italic at once, and the pairs inside stay what they are"_test = [] {
        const Document                 document = parseMarkdown("plain ***both*** then **bold** and *italic*\n");
        const std::vector<InlineSpan>& spans    = document.blocks.front().spans;
        expect(eq(spans.size(), 6UZ));
        expect(spans[1].kind == InlineKind::strongEmphasis && spans[1].text == "both");
        expect(spans[3].kind == InlineKind::strong && spans[3].text == "bold");
        expect(spans[5].kind == InlineKind::emphasis && spans[5].text == "italic");
    };

    "a bracketed span sets its words in a face and a size, and the text around it keeps its own"_test = [] {
        const Document                document = parseMarkdown("say [hello there]{font=hand size=80%} to all\n");
        const std::vector<InlineSpan> expected{
            InlineSpan{.kind = InlineKind::text, .text = "say ", .target = {}},
            InlineSpan{.kind = InlineKind::text, .text = "hello there", .target = {}, .font = "hand", .size = "80%"},
            InlineSpan{.kind = InlineKind::text, .text = " to all", .target = {}},
        };
        expect(document.blocks.front().spans == expected);
    };

    "asterisks with a space inside them multiply, they do not emphasise"_test = [] {
        for (const std::string_view line : {"A * sin(x) + B * cos(x)", "2 ** 3 ** 4", "A * sin(x), C*", "*A * sin(x)"}) {
            const Document document = parseMarkdown(line);
            expect(eq(document.blocks.front().spans.size(), 1UZ) and eq(document.blocks.front().spans.front().text, std::string{line}));
        }
    };

    "a span's words keep their emphasis, code and citations, each in the span's face"_test = [] {
        const Document                document = parseMarkdown("[a **bold** `x`[^cite]]{font=mono}\n");
        const std::vector<InlineSpan> expected{
            InlineSpan{.kind = InlineKind::text, .text = "a ", .target = {}, .font = "mono"},
            InlineSpan{.kind = InlineKind::strong, .text = "bold", .target = {}, .font = "mono"},
            InlineSpan{.kind = InlineKind::text, .text = " ", .target = {}, .font = "mono"},
            InlineSpan{.kind = InlineKind::code, .text = "x", .target = {}, .font = "mono"},
            InlineSpan{.kind = InlineKind::footnote, .text = "cite", .target = "cite", .font = "mono"},
        };
        expect(document.blocks.front().spans == expected);
    };

    "a span's words take a colour, as written, in either spelling"_test = [] {
        const Document                document = parseMarkdown("[red]{colour=#c00000} and [blue]{color=#0000c0}\n");
        const std::vector<InlineSpan> expected{
            InlineSpan{.kind = InlineKind::text, .text = "red", .target = {}, .colour = "#c00000"},
            InlineSpan{.kind = InlineKind::text, .text = " and ", .target = {}},
            InlineSpan{.kind = InlineKind::text, .text = "blue", .target = {}, .colour = "#0000c0"},
        };
        expect(document.blocks.front().spans == expected);
    };

    "a span inside a span keeps its own face and takes the outer one's size"_test = [] {
        const Document                document = parseMarkdown("[a [b]{font=hand}]{font=mono size=12pt}\n");
        const std::vector<InlineSpan> expected{
            InlineSpan{.kind = InlineKind::text, .text = "a ", .target = {}, .font = "mono", .size = "12pt"},
            InlineSpan{.kind = InlineKind::text, .text = "b", .target = {}, .font = "hand", .size = "12pt"},
        };
        expect(document.blocks.front().spans == expected);
    };

    "links, citations, plain brackets and other braces are not spans"_test = [] {
        const auto spansOf = [](std::string_view source) { return parseMarkdown(std::string{source} + "\n").blocks.front().spans; };
        const auto link    = spansOf("[site](https://example.org){font=hand}");
        expect(eq(link.size(), 2UZ) && link[0].kind == InlineKind::link && link[0].font.empty()) << "a link is a link, and the braces after it text";
        const auto citation = spansOf("[^cooley]{size=80%}");
        expect(eq(citation.size(), 2UZ) && citation[0].kind == InlineKind::footnote);
        for (const std::string_view literal : {"[x]{#anchor}", "[x] {font=hand}", "[x]", "[x]{font=hand", "\\[x]{font=hand}"}) {
            const auto spans = spansOf(literal);
            expect(std::ranges::all_of(spans, [](const InlineSpan& span) { return span.font.empty() && span.size.empty(); })) << literal << " was taken as a span";
        }
    };

    "an unclosed delimiter stays literal text"_test = [] {
        const Document document = parseMarkdown("a * b c\n");
        expect(eq(document.blocks.front().spans.size(), 1UZ));
        expect(document.blocks.front().spans.front().kind == InlineKind::text);
        expect(eq(plainText(document.blocks.front()), std::string{"a * b c"}));
    };

    "links and images keep their target separate from their text"_test = [] {
        const Document document = parseMarkdown("see [the manual](docs/manual.md) and ![a diagram](figures/system.svg)\n");
        const auto&    spans    = document.blocks.front().spans;
        const auto     link     = spans[1];
        expect(link.kind == InlineKind::link);
        expect(eq(link.text, std::string{"the manual"}));
        expect(eq(link.target, std::string{"docs/manual.md"}));
        const auto image = spans[3];
        expect(image.kind == InlineKind::image);
        expect(eq(image.text, std::string{"a diagram"}));
        expect(eq(image.target, std::string{"figures/system.svg"}));
    };

    "bulleted and numbered items are distinguished and nesting sets the level"_test = [] {
        const Document document = parseMarkdown("- first\n- second\n  - nested\n1. one\n2. two\n");
        expect(eq(document.blocks.size(), 5UZ));
        expect(document.blocks[0].kind == BlockKind::listItem);
        expect(!document.blocks[0].ordered);
        expect(eq(document.blocks[0].level, 0));
        expect(eq(document.blocks[2].level, 1)) << "two spaces of indent is one level";
        expect(document.blocks[3].ordered);
        expect(eq(plainText(document.blocks[3]), std::string{"one"}));
    };

    "a fenced code block keeps its language and its content verbatim"_test = [] {
        const Document document = parseMarkdown("```cpp\nint main() {\n    return 0; // *not* emphasis\n}\n```\n\nafter\n");
        expect(eq(document.blocks.size(), 2UZ)) << "the closing fence must not open a second block";
        const Block& code = document.blocks.front();
        expect(code.kind == BlockKind::codeBlock);
        expect(eq(code.info, std::string{"cpp"}));
        expect(eq(code.lines.size(), 3UZ));
        expect(eq(code.lines[1], std::string{"    return 0; // *not* emphasis"})) << "indentation and markup survive unchanged";
        expect(eq(plainText(document.blocks.back()), std::string{"after"}));
    };

    "a thematic break is its own block"_test = [] {
        const Document document = parseMarkdown("above\n\n---\n\nbelow\n");
        expect(eq(document.blocks.size(), 3UZ));
        expect(document.blocks[1].kind == BlockKind::rule);
    };

    "a step directive advances the reveal step of every block it contains"_test = [] {
        const Document document = parseMarkdown("always visible\n\n:::step\nrevealed second\n:::\n\nalso always visible\n");
        expect(eq(document.blocks.size(), 3UZ));
        expect(eq(document.blocks[0].step, 0));
        expect(eq(document.blocks[1].step, 1));
        expect(eq(document.blocks[2].step, 1)) << "the counter does not rewind when a step closes";
        expect(eq(document.stepCount(), 2));
    };

    "successive step directives number consecutively"_test = [] {
        const Document document = parseMarkdown(":::step\none\n:::\n:::step\ntwo\n:::\n:::step\nthree\n:::\n");
        expect(eq(document.stepCount(), 4));
        expect(eq(document.blocks[0].step, 1));
        expect(eq(document.blocks[2].step, 3));
    };

    "a timed step names its delay and a manual step waits for a key"_test = [] {
        const Document document = parseMarkdown(":::step\nby key\n:::\n:::step {after=2}\ntimed\n:::\n:::step {after=0.5}\nquick\n:::\n:::step\nby key again\n:::\n");
        expect(eq(document.stepCount(), 5));
        expect(lt(document.delayBefore(1), 0.0f)) << "no delay waits for a key";
        expect(eq(document.delayBefore(2), 2.0f));
        expect(eq(document.delayBefore(3), 0.5f));
        expect(lt(document.delayBefore(4), 0.0f));
        expect(lt(document.delayBefore(0), 0.0f));
    };

    "a camera stop is a reveal step that keeps its own words and options"_test = [] {
        const Document document = parseMarkdown("intro\n\n:::stop {region=\"0.25 0.5 0.1 0.2\" box=left duration=2}\n**Bragg**\nNobel Prize(s): 1915\n:::\n\n:::stop\n:::\n");
        expect(eq(document.stepCount(), 3)) << "two stops after the opening view";
        expect(eq(document.blocks.size(), 3UZ));
        const Block& first = document.blocks[1];
        expect(first.kind == BlockKind::directive && first.info == "stop");
        expect(eq(first.step, 1));
        expect(eq(first.field("region"), std::string_view{"0.25 0.5 0.1 0.2"})) << "a quoted value keeps its spaces and loses its quotes";
        expect(eq(first.field("box"), std::string_view{"left"}));
        expect(eq(first.field("duration"), std::string_view{"2"}));
        expect(eq(first.lines.size(), 2UZ));
        expect(eq(first.lines[0], std::string{"**Bragg**"}));
        const Block& last = document.blocks[2];
        expect(eq(last.step, 2));
        expect(last.field("region").empty() && last.lines.empty()) << "an empty stop goes back to the whole picture";
    };

    "an unquoted fence option still ends at the next space"_test = [] {
        const Document document = parseMarkdown(":::left {shrink=off size=14pt}\ntext\n:::\n");
        expect(eq(document.blocks.front().field("shrink"), std::string_view{"off"}));
        expect(eq(document.blocks.front().field("size"), std::string_view{"14pt"}));
    };

    "a box whose fence is never closed is marked, and one that is closed is not"_test = [] {
        const Document open = parseMarkdown(":::left\nsome prose\n\n# Next slide\n\nmore\n");
        expect(eq(open.blocks.size(), 1UZ)) << "an open box takes every line after it, the heading included";
        expect(!open.blocks.front().closed);
        const Document shut = parseMarkdown(":::left\nsome prose\n:::\n\n# Next slide\n");
        expect(shut.blocks.front().closed);
        const Document layout = parseMarkdown(":::layout\nsource: a.svg\n\nprose without a colon\n");
        expect(!layout.blocks.front().closed) << "a configuring directive left open is marked as well";
    };

    "a bare web address or DOI is a link, without the punctuation that ends its sentence"_test = [] {
        struct Row {
            std::string_view source;
            std::string_view text; // of the only link; empty: none
            std::string_view target;
        };
        // the web addresses are the extended autolink examples of the GitHub Flavored Markdown specification, section 6.9, with a scheme written
        constexpr std::array kRows{
            Row{"Visit http://www.commonmark.org/help for more", "http://www.commonmark.org/help", "http://www.commonmark.org/help"},
            Row{"Visit http://www.commonmark.org/a.b.", "http://www.commonmark.org/a.b", "http://www.commonmark.org/a.b"},
            Row{"(https://www.google.com/search?q=Markup+(business))", "https://www.google.com/search?q=Markup+(business)", "https://www.google.com/search?q=Markup+(business)"},
            Row{"https://www.google.com/search?q=(business))+ok", "https://www.google.com/search?q=(business))+ok", "https://www.google.com/search?q=(business))+ok"},
            Row{"http://www.commonmark.org/he<lp", "http://www.commonmark.org/he", "http://www.commonmark.org/he"},
            Row{"vol. 143, 2018, doi:10.1121/1.5027765.", "10.1121/1.5027765", "https://doi.org/10.1121/1.5027765"},
            Row{"doi: 10.1109/IEEESTD.2010.5439063, 2010", "10.1109/IEEESTD.2010.5439063", "https://doi.org/10.1109/IEEESTD.2010.5439063"},
            Row{"https://doi.org/10.1063/1.1831158.", "https://doi.org/10.1063/1.1831158", "https://doi.org/10.1063/1.1831158"},
            Row{"[the manual](https://a.org/b)", "the manual", "https://a.org/b"},
            Row{"`https://a.org/b`", "", ""},
            Row{"https:// is a scheme", "", ""},
            Row{"from 10.5 to 10.25/s or 1110.1234/5", "", ""},
        };
        for (const Row& row : kRows) {
            const Document document = parseMarkdown(row.source);
            const auto     links    = document.blocks.front().spans | std::views::filter([](const InlineSpan& span) { return span.kind == InlineKind::link; }) | std::ranges::to<std::vector>();
            expect(eq(links.size(), row.text.empty() ? 0UZ : 1UZ)) << row.source;
            if (!links.empty()) {
                expect(eq(links.front().text, std::string{row.text}) and eq(links.front().target, std::string{row.target})) << row.source;
            }
        }
    };

    "lines kept as written stay apart within their paragraph, also inside emphasis, and a blank line still ends it"_test = [] {
        const Document document = parseMarkdown("first line\n**second\nthird**\n\n- item\n", LineBreaks::asWritten);
        expect(eq(document.blocks.size(), 2UZ));
        expect(eq(plainText(document.blocks.front()), std::string{"first line\nsecond\nthird"}));
        expect(document.blocks.front().spans.back().kind == InlineKind::strong);
        expect(document.blocks.back().kind == BlockKind::listItem);
    };

    "a written <br> breaks the line, in any of its spellings, but not inside code"_test = [] {
        const Document document = parseMarkdown("one<br>two<BR/>three<br />four `a<br>b`\n");
        const auto&    spans    = document.blocks.front().spans;
        expect(eq(std::ranges::count(spans, InlineKind::lineBreak, &InlineSpan::kind), 3L));
        expect(eq(spans.front().text, std::string{"one"}));
        expect(spans.back().kind == InlineKind::code && spans.back().text == "a<br>b") << "code keeps what it says";
        const Document title = parseMarkdown("# Title<br>Sub-title\n");
        expect(eq(std::ranges::count(title.blocks.front().spans, InlineKind::lineBreak, &InlineSpan::kind), 1L));
    };

    "an @step comment in code starts the lines a further step reveals, and is not itself code"_test = [] {
        const Document document = parseMarkdown("```cpp\nint a = 1;\n// @step\nint b = 2;\nint c = 3;\n# @step 3\nint d = 4;\n```\n\nafter\n");
        const Block&   code     = document.blocks.front();
        expect(eq(code.lines.size(), 4UZ)) << "the markers are dropped";
        expect(eq(code.lines[1], std::string{"int b = 2;"}));
        expect(code.lineSteps == std::vector<int>{0, 1, 1, 3}) << "@step is the next step, @step 3 the slide's third";
        expect(eq(document.stepCount(), 4));
        expect(eq(document.blocks.back().step, 3)) << "what follows the block appears with its last lines";
        expect(parseMarkdown("```cpp\n#include <x>\n```\n").blocks.front().lineSteps.empty()) << "a preprocessor line is not a marker";
        // a Markdown example has no comment of its own; the deck's `%%` annotation carries the marker there
        const Block markdown = parseMarkdown("```markdown\n%% @step\ntransition: fade\n%% @step\ntransition: crt\n```\n").blocks.front();
        expect(markdown.lineSteps == std::vector<int>{1, 2}) << "`%% @step` is a marker like `% @step`";
    };

    "@step numbers count from the slide the code is on"_test = [] {
        const auto sections = sectionsOf(parseMarkdown("# one\n\n:::step\nx\n:::\n\n# two\n\n```py\na = 1\n# @step 2\nb = 2\n```\n"));
        expect(eq(sections.size(), 2UZ));
        if (sections.size() == 2UZ) {
            const Block& code = sections[1].document.blocks[1];
            expect(code.lineSteps == std::vector<int>{0, 2});
            expect(eq(sections[1].document.stepCount(), 3));
        }
    };

    // Ground truth: the box written out in full, `:::left {size=75%}` around the same code block; shorthand reads alike
    "a code fence with area= is the box of that name holding the code, its options the box's too"_test = [] {
        const Document shorthand = parseMarkdown("```cpp {area=left size=75%}\nint a = 1;\n// @step\nint b = 2;\n```\n\nafter\n");
        const Document longhand  = parseMarkdown(":::left {size=75%}\n```cpp\nint a = 1;\n// @step\nint b = 2;\n```\n:::\n\nafter\n");
        expect(fatal(eq(shorthand.blocks.size(), longhand.blocks.size())));
        const Block& box = shorthand.blocks.front();
        expect(box.kind == BlockKind::directive && eq(box.info, longhand.blocks.front().info));
        expect(eq(box.field("size"), std::string_view{"75%"})) << "the size is the box's";
        expect(box.field("area").empty()) << "area= names the box and is no option of it";
        const Document inside   = boxDocumentOf(box.lines, shorthand);
        const Document expected = boxDocumentOf(longhand.blocks.front().lines, longhand);
        expect(fatal(eq(inside.blocks.size(), 1UZ) && eq(expected.blocks.size(), 1UZ)));
        expect(inside.blocks.front().kind == BlockKind::codeBlock && eq(inside.blocks.front().info, std::string{"cpp"}));
        expect(inside.blocks.front().lines == expected.blocks.front().lines && inside.blocks.front().lineSteps == expected.blocks.front().lineSteps);
        expect(eq(shorthand.stepCount(), longhand.stepCount())) << "a box's steps are its own, in either spelling";
        expect(eq(shorthand.blocks.back().step, longhand.blocks.back().step));
    };

    "a box opened at a slide's later step counts its own pauses on from that step"_test = [] {
        const Document slide = parseMarkdown("# slide\n\n:::step {in=fade}\n:::aside\nfirst\n\n. . .\n\nsecond\n:::\n");
        const Block&   box   = slide.blocks.back();
        expect(box.kind == BlockKind::directive && eq(box.step, 1)) << "the step before the box is the box's own";
        const Document inside = boxDocumentOf(box.lines, slide, box.step);
        expect(eq(inside.blocks.size(), 2UZ));
        expect(eq(inside.blocks[0].step, 1)) << "what the box opens with arrives with the box";
        expect(eq(inside.blocks[1].step, 2)) << "its pause is the slide's next step";
        expect(eq(boxDocumentOf(box.lines, slide).blocks[1].step, 1)) << "on its own, a box counts from zero as before";
    };

    "a step written after a slide's last block is a step of its own, on that slide"_test = [] {
        expect(eq(parseMarkdown("words\n\n:::step\n").stepCount(), 2)) << "the marker reveals nothing yet, but Next stops there";
        const auto sections = sectionsOf(parseMarkdown("# one\n\nx\n\n:::step {in=fade}\n\n# two\n\ny\n"));
        expect(eq(sections.size(), 2UZ));
        expect(eq(sections[0].document.stepCount(), 2)) << "the trailing step belongs to the slide it was written on";
        expect(eq(sections[1].document.stepCount(), 1)) << "the next slide starts afresh";
        expect(eq(sections[1].document.blocks.front().step, 0));
    };

    "a document without directives has exactly one step"_test = [] {
        expect(eq(parseMarkdown("# title\n\nbody\n").stepCount(), 1));
        expect(eq(parseMarkdown("").stepCount(), 1));
    };

    "a live-region directive collects its fields and is addressable by id"_test = [] {
        const Document document = parseMarkdown(":::gr4\nid: spectrum\nworkflow: workflows/demo.grc\nwidget: FFT Spectrum\n:::\n");
        expect(eq(document.blocks.size(), 1UZ));
        const Block& region = document.blocks.front();
        expect(region.kind == BlockKind::directive);
        expect(eq(region.info, std::string{"gr4"}));
        expect(eq(region.field("workflow"), std::string_view{"workflows/demo.grc"}));
        expect(eq(region.field("widget"), std::string_view{"FFT Spectrum"}));
        expect(region.field("category").empty()) << "a field that was not given reads empty";
        expect(document.withId("spectrum") == &region);
    };

    "prose after a directive is prose, even when it contains a colon"_test = [] {
        const Document document = parseMarkdown(":::gr4\nworkflow: demo.grc\n:::\n\nThe field is named `region:`, so the author decides where it goes.\n");
        expect(eq(document.blocks.size(), 2UZ));
        const Block& region = document.blocks.front();
        expect(region.kind == BlockKind::directive);
        expect(eq(region.fields.size(), 1UZ)) << "the sentence after the closing fence must not become a field";
        expect(eq(region.field("workflow"), std::string_view{"demo.grc"}));
        expect(document.blocks.back().kind == BlockKind::paragraph);
    };

    "a live region inside a step carries that step"_test = [] {
        const Document document = parseMarkdown(":::step\n:::gr4\nworkflow: demo.grc\n:::\n:::\n");
        expect(eq(document.blocks.front().step, 1));
    };

    "the specification's own composition example parses into its parts"_test = [] {
        const Document document = parseMarkdown("# FFT demonstration\n\nThe graph below is running inside GNU Radio 4.0.\n\n![architecture](figures/filter.svg)\n\n:::gr4\nworkflow: workflows/filter.grc\nwidget: FFT Spectrum\n:::\n");
        expect(eq(document.blocks.size(), 4UZ));
        expect(document.blocks[0].kind == BlockKind::heading);
        expect(document.blocks[1].kind == BlockKind::paragraph);
        expect(document.blocks[2].spans.front().kind == InlineKind::image);
        expect(document.blocks[3].kind == BlockKind::directive);
        expect(eq(document.blocks[3].field("widget"), std::string_view{"FFT Spectrum"}));
    };

    "carriage returns and a missing trailing newline are tolerated"_test = [] {
        const Document windows = parseMarkdown("# title\r\n\r\nbody\r\n");
        expect(eq(windows.blocks.size(), 2UZ));
        expect(eq(plainText(windows.blocks.back()), std::string{"body"}));
        expect(eq(parseMarkdown("# title").blocks.size(), 1UZ));
    };

    "an empty document has no blocks"_test = [] {
        expect(parseMarkdown("").blocks.empty());
        expect(parseMarkdown("\n\n   \n").blocks.empty());
    };

    // Ground truth: the GFM specification's own table examples, by its numbering, transcribed unchanged
    "a table takes its columns from the header and its rows from the lines below"_test = [] {
        // GFM example 198
        const Document document = parseMarkdown("| foo | bar |\n| --- | --- |\n| baz | bim |\n");
        expect(eq(document.blocks.size(), 1UZ));
        const Block& table = document.blocks.front();
        expect(table.kind == BlockKind::table);
        expect(eq(table.columns.size(), 2UZ));
        expect(eq(table.rowCount(), 2UZ)) << "the header counts as a row";
        expect(eq(cellText(table, 0UZ, 0UZ), std::string{"foo"}));
        expect(eq(cellText(table, 0UZ, 1UZ), std::string{"bar"}));
        expect(eq(cellText(table, 1UZ, 0UZ), std::string{"baz"}));
        expect(eq(cellText(table, 1UZ, 1UZ), std::string{"bim"}));
    };

    "the delimiter row sets each column's alignment, and the outer pipes are optional"_test = [] {
        // GFM example 199: no leading or trailing pipe on the delimiter or the body row
        const Document document = parseMarkdown("| abc | defghi |\n:-: | -----------:\nbar | baz\n");
        const Block&   table    = document.blocks.front();
        expect(table.kind == BlockKind::table);
        expect(table.columns.at(0UZ) == Alignment::centre);
        expect(table.columns.at(1UZ) == Alignment::right);
        expect(eq(cellText(table, 1UZ, 0UZ), std::string{"bar"}));
        expect(eq(cellText(table, 1UZ, 1UZ), std::string{"baz"}));

        const Document simple = parseMarkdown("| a | b |\n| --- | --- |\n| 1 | 2 |\n");
        expect(simple.blocks.front().columns.at(0UZ) == Alignment::left) << "no colon means left";
    };

    "an escaped pipe is content, not a cell boundary"_test = [] {
        // GFM example 200
        const Document document = parseMarkdown("| f\\|oo  |\n| ------ |\n| b `\\|` az |\n");
        const Block&   table    = document.blocks.front();
        expect(eq(table.columns.size(), 1UZ)) << "the escaped pipe must not open a second column";
        expect(eq(cellText(table, 0UZ, 0UZ), std::string{"f|oo"})) << "the backslash is consumed, the pipe is kept";
    };

    "a delimiter row of a different width is not a table at all"_test = [] {
        // GFM example 203
        const Document document = parseMarkdown("| abc | def |\n| --- |\n| bar |\n");
        for (const Block& block : document.blocks) {
            expect(block.kind != BlockKind::table) << "two header cells against one delimiter cell is prose";
        }
    };

    "rows are padded and truncated to the header's width"_test = [] {
        // GFM example 204
        const Document document = parseMarkdown("| abc | def |\n| --- | --- |\n| bar |\n| bar | baz | boo |\n");
        const Block&   table    = document.blocks.front();
        expect(eq(table.rowCount(), 3UZ));
        expect(cellText(table, 1UZ, 1UZ).empty()) << "a missing cell is empty, not absent";
        expect(eq(cellText(table, 2UZ, 1UZ), std::string{"baz"}));
        expect(eq(table.cells.size(), 6UZ)) << "the third cell of the last row is dropped, so the table stays rectangular";
    };

    "a table may have no body rows at all"_test = [] {
        // GFM example 205
        const Document document = parseMarkdown("| abc | def |\n| --- | --- |\n");
        expect(document.blocks.front().kind == BlockKind::table);
        expect(eq(document.blocks.front().rowCount(), 1UZ));
    };

    "a blank line ends a table and what follows is prose again"_test = [] {
        const Document document = parseMarkdown("| a | b |\n| - | - |\n| 1 | 2 |\n\nafter the table\n");
        expect(eq(document.blocks.size(), 2UZ));
        expect(document.blocks.front().kind == BlockKind::table);
        expect(document.blocks.back().kind == BlockKind::paragraph);
        expect(eq(plainText(document.blocks.back()), std::string{"after the table"}));
    };

    "a cell keeps its inline markup"_test = [] {
        const Document document = parseMarkdown("| name | note |\n| --- | --- |\n| **bold** | see [docs](a.md) |\n");
        const Block&   table    = document.blocks.front();
        expect(table.cellAt(1UZ, 0UZ).front().kind == InlineKind::strong);
        const std::vector<InlineSpan>& note = table.cellAt(1UZ, 1UZ);
        const auto                     link = std::ranges::find_if(note, [](const InlineSpan& span) { return span.kind == InlineKind::link; });
        expect(link != note.end()) << "a link inside a cell was flattened to text";
        if (link != note.end()) {
            expect(eq(link->target, std::string{"a.md"}));
        }
    };

    "leading and trailing whitespace are both trimmed from a line"_test = [] {
        // a length counted from the start of the text rather than from the first non-space leaves the tail on
        const Document document = parseMarkdown("   indented and trailing   \n");
        expect(eq(plainText(document.blocks.front()), std::string{"indented and trailing"}));
    };

    "a dollar pair marks maths inside running text"_test = [] {
        const Document document = parseMarkdown("the identity $e^{i\\pi} + 1 = 0$ closes the circle\n");
        const auto&    spans    = document.blocks.front().spans;
        expect(eq(spans.size(), 3UZ));
        expect(spans[1].kind == InlineKind::math);
        expect(eq(spans[1].text, std::string{"e^{i\\pi} + 1 = 0"})) << "the LaTeX is kept exactly, backslashes and all";
        expect(eq(spans[0].text, std::string{"the identity "}));
        expect(eq(spans[2].text, std::string{" closes the circle"}));
    };

    "a lone dollar is not maths"_test = [] {
        const Document document = parseMarkdown("it costs $5 to enter\n");
        expect(eq(document.blocks.front().spans.size(), 1UZ));
        expect(document.blocks.front().spans.front().kind == InlineKind::text);
        expect(eq(plainText(document.blocks.front()), std::string{"it costs $5 to enter"}));
    };

    "a doubled dollar makes a display formula on one line or on several"_test = [] {
        const Document oneLine = parseMarkdown("before\n\n$$E = mc^2$$\n\nafter\n");
        expect(eq(oneLine.blocks.size(), 3UZ));
        expect(oneLine.blocks[1].kind == BlockKind::formula);
        expect(eq(oneLine.blocks[1].lines.size(), 1UZ));
        expect(eq(oneLine.blocks[1].lines.front(), std::string{"E = mc^2"}));
        expect(oneLine.blocks[2].kind == BlockKind::paragraph) << "the closing fence must not swallow what follows";

        const Document fenced = parseMarkdown("$$\n\\int_0^\\pi \\sin x \\, dx = 2\n$$\n\nafter\n");
        expect(eq(fenced.blocks.size(), 2UZ));
        expect(fenced.blocks.front().kind == BlockKind::formula);
        expect(eq(fenced.blocks.front().lines.size(), 1UZ));
        expect(eq(fenced.blocks.front().lines.front(), std::string{"\\int_0^\\pi \\sin x \\, dx = 2"}));
        expect(eq(plainText(fenced.blocks.back()), std::string{"after"}));
    };

    "a display formula inside a step carries that step"_test = [] {
        const Document document = parseMarkdown(":::step\n$$a^2$$\n:::\n");
        expect(document.blocks.front().kind == BlockKind::formula);
        expect(eq(document.blocks.front().step, 1));
    };

    "a display formula inside a box is the box's, and the slide goes on after the box"_test = [] {
        const Document slide = parseMarkdown(":::box\nAbove.\n\n$$\nx^2\n$$\n\nBelow.\n:::\n\nAfter the box.\n");
        expect(eq(slide.blocks.size(), 2UZ));
        expect(isBox(slide.blocks.front()) && slide.blocks.front().closed) << "the formula's fences do not close the box";
        expect(eq(plainText(slide.blocks.back()), std::string{"After the box."}));
        const Document inside = boxDocumentOf(slide.blocks.front().lines, slide);
        expect(eq(inside.blocks.size(), 3UZ));
        expect(inside.blocks.size() == 3UZ && inside.blocks[1].kind == BlockKind::formula && inside.blocks[1].lines == std::vector<std::string>{"x^2"});
        expect(inside.blocks.size() == 3UZ && plainText(inside.blocks[2]) == "Below.") << "the closing $$ must not swallow the box's next paragraph";
    };

    "a plot block is data rather than source"_test = [] {
        const Document document = parseMarkdown("```plot\ntype: line\n---\nt,a\n0,1\n```\n\nafter\n");
        expect(eq(document.blocks.size(), 2UZ));
        expect(document.blocks.front().kind == BlockKind::plot);
        expect(eq(document.blocks.front().info, std::string{"plot"}));
        expect(eq(document.blocks.front().lines.size(), 4UZ)) << "the header and the rows are kept verbatim";
        expect(eq(document.blocks.front().lines.front(), std::string{"type: line"}));
        expect(parseMarkdown("```cpp\nint x;\n```\n").blocks.front().kind == BlockKind::codeBlock) << "any other language is still source";
    };

    "notes are prose, and a colon in a sentence is not a field"_test = [] {
        const Document document = parseMarkdown("# A view\n\n:::notes\nRemember: the corner is at 100 Hz.\nPause here.\n:::\n\nOn the slide.\n");
        const Block*   notes    = nullptr;
        for (const Block& block : document.blocks) {
            if (block.kind == BlockKind::directive && block.info == "notes") {
                notes = &block;
            }
        }
        expect(notes != nullptr) << "the notes directive was not kept";
        if (notes == nullptr) {
            return;
        }
        expect(notes->fields.empty()) << "a sentence with a colon became a setting";
        expect(eq(notes->lines.size(), 2UZ));
        expect(eq(notes->lines.front(), std::string{"Remember: the corner is at 100 Hz."}));
        expect(eq(notesOf(document), std::string{"Remember: the corner is at 100 Hz. Pause here."})) << "the lines of a paragraph join";
    };

    "every notes block in a view is collected, and a view without one has none"_test = [] {
        const Document two = parseMarkdown(":::notes\nfirst\n:::\n\nbody\n\n:::notes\nsecond\n:::\n");
        expect(eq(notesOf(two), std::string{"first\nsecond"}));
        expect(notesOf(parseMarkdown("# nothing to say\n")).empty());
    };

    "notes are paragraphs as in Markdown: lines join, a blank line separates, a list item keeps its line"_test = [] {
        const Document document = parseMarkdown(":::notes\nPress right arrow to advance. The address bar\nfollows the cursor.\n\n\nSecond paragraph\nends here.\n- an item\n  wrapped on\n  - nested\n2. numbered\n:::\n");
        expect(eq(notesOf(document), std::string{"Press right arrow to advance. The address bar follows the cursor.\n\nSecond paragraph ends here.\n- an item wrapped on\n  - nested\n2. numbered"}));
    };

    "notes never reach the slide's own blocks"_test = [] {
        // the renderer draws only `gr4` directives, so notes staying a directive is what keeps them off the slide
        const Document document = parseMarkdown(":::notes\nsecret\n:::\n\nvisible\n");
        for (const Block& block : document.blocks) {
            expect(block.kind != BlockKind::paragraph || plainText(block) == "visible") << "the notes leaked into the slide";
        }
    };

    "a footnote reference carries its label and its definition is not a block"_test = [] {
        const Document document = parseMarkdown("Windowing reduces leakage[^harris].\n\n[^harris]: F. J. Harris, \"On the use of windows\", Proc. IEEE, vol. 66, no. 1, 1978.\n");
        expect(eq(document.blocks.size(), 1UZ)) << "the definition must not draw where it was written";
        const auto& spans = document.blocks.front().spans;
        expect(eq(spans.size(), 3UZ)) << "text, the reference, then the full stop";
        expect(spans[1].kind == InlineKind::footnote);
        expect(eq(spans[1].target, std::string{"harris"}));
        expect(eq(spans[2].text, std::string{"."})) << "what followed the reference is still there";

        expect(eq(document.footnotes.size(), 1UZ));
        const std::vector<InlineSpan>* text = document.footnote("harris");
        expect(text != nullptr);
        if (text != nullptr) {
            expect(!text->empty());
            expect(text->front().text.starts_with("F. J. Harris"));
        }
        expect(document.footnote("absent") == nullptr);
    };

    "a bracket that is not a footnote is still a link"_test = [] {
        const Document document = parseMarkdown("see [the manual](docs/manual.md) and [^note]\n\n[^note]: an aside\n");
        const auto&    spans    = document.blocks.front().spans;
        expect(spans[1].kind == InlineKind::link);
        expect(eq(spans[1].target, std::string{"docs/manual.md"}));
        expect(spans[3].kind == InlineKind::footnote);
    };

    "footnotes are numbered by the author's label, not by position"_test = [] {
        // labels are names so that adding a footnote in the middle does not renumber the source
        const Document document = parseMarkdown("a[^second] b[^first]\n\n[^first]: one\n[^second]: two\n");
        expect(eq(document.footnotes.size(), 2UZ));
        expect(eq(document.footnotes.front().first, std::string{"first"})) << "definitions keep the order they were written in";
        expect(document.footnote("second") != nullptr);
    };

    "every view can reach every footnote"_test = [] {
        const Document             document = parseMarkdown("# One {#one}\n\ntext[^a]\n\n# Two {#two}\n\nmore[^a]\n\n[^a]: the same note\n");
        const std::vector<Section> views    = sectionsOf(document);
        expect(eq(views.size(), 2UZ));
        for (const Section& view : views) {
            expect(view.document.footnote("a") != nullptr) << "view " << view.id << " cannot reach the note it refers to";
        }
    };

    "front matter at the top of the file says what the document is"_test = [] {
        const Document document = parseMarkdown("---\ntitle: A talk\nauthor: John Doe\nemail: JD@heaven.gov\nnumbering: number-of-total\n---\n\n# One {#one}\n\nbody\n");
        expect(eq(document.front.title, std::string{"A talk"}));
        expect(eq(document.front.author, std::string{"John Doe"}));
        expect(eq(document.front.email, std::string{"JD@heaven.gov"}));
        expect(eq(document.front.numbering, std::string{"number-of-total"}));
        expect(eq(document.blocks.size(), 2UZ)) << "the front matter is the document's, not a block of it";
        expect(document.blocks.front().kind == BlockKind::heading);
    };

    "a document that declares nothing about itself has empty front matter"_test = [] {
        const Document document = parseMarkdown("# One {#one}\n\nbody\n");
        expect(document.front == FrontMatter{});
    };

    "three dashes below the first line are still a rule"_test = [] {
        const Document document = parseMarkdown("some words\n\n---\n\ntitle: not a field\n");
        expect(std::ranges::any_of(document.blocks, [](const Block& block) { return block.kind == BlockKind::rule; })) << "the rule was eaten as front matter";
        expect(document.front == FrontMatter{});
    };

    "every view carries what the document says about itself"_test = [] {
        const Document             document = parseMarkdown("---\ntitle: A talk\n---\n\n# One {#one}\n\na\n\n# Two {#two}\n\nb\n");
        const std::vector<Section> views    = sectionsOf(document);
        expect(eq(views.size(), 2UZ));
        for (const Section& view : views) {
            expect(eq(view.document.front.title, std::string{"A talk"})) << "view " << view.id << " cannot say whose talk it is";
        }
    };

    "a fence carries its box's options in braces, and they are no part of its name"_test = [] {
        const Document document = parseMarkdown(":::left {shrink=off centre}\nprose\n:::\n");
        expect(eq(document.blocks.size(), 1UZ));
        const Block& box = document.blocks.front();
        expect(eq(box.info, std::string{"left"})) << "the braces were read as part of the name";
        expect(eq(box.field("shrink"), std::string_view{"off"}));
        expect(eq(box.field("centre"), std::string_view{"on"})) << "a flag written on its own is on";
        expect(eq(box.lines.size(), 1UZ)) << "the box's prose is still its own";
    };

    "a fence inside a content box belongs to that box"_test = [] {
        // a reveal inside a box is that box's business: it must not advance the slide's counter or eat its fence
        const Document document = parseMarkdown(":::left\nbefore\n:::step\nafter\n:::\n:::\nafterwards\n");
        expect(eq(document.blocks.size(), 2UZ));
        const Block& box = document.blocks.front();
        expect(eq(box.info, std::string{"left"}));
        expect(eq(box.lines.size(), 4UZ)) << "the box did not keep the fence written inside it";
        expect(document.blocks.back().kind == BlockKind::paragraph);
        expect(eq(document.blocks.back().step, 0)) << "a step inside a box staged the slide around it";
    };

    "a fence quoted in a box's code block is code, and the box still closes"_test = [] {
        // a slide that shows its own syntax quotes `:::` lines in a fenced block; they open and close nothing
        const Document slide = parseMarkdown(":::left\n```markdown\n:::step {in=fade}\nshown\n```\n:::\nafterwards\n");
        expect(eq(slide.blocks.size(), 2UZ)) << "the quoted fence swallowed the box's closing fence";
        const Block& box = slide.blocks.front();
        expect(eq(box.lines.size(), 4UZ));
        expect(slide.blocks.back().kind == BlockKind::paragraph);
        const Document read = boxDocumentOf(box.lines, slide);
        expect(eq(read.stepCount(), 1)) << "a quoted step staged the box";
        expect(eq(read.blocks.size(), 1UZ));
        expect(read.blocks.front().kind == BlockKind::codeBlock);
        expect(eq(read.blocks.front().lines.size(), 2UZ)) << "the quoted lines are not the code block's";
    };

    "a box's own prose can stage itself"_test = [] {
        const Document slide = parseMarkdown(":::left\nbefore\n:::step\nafter\n:::\n:::\n");
        const Document box   = boxDocumentOf(slide.blocks.front().lines, slide);
        expect(eq(box.stepCount(), 2)) << "the reveal the box holds is not its own";
    };

    // Ground truth: the slide-level `:::step` behaviour recorded before the Pandoc alignment, which leaves it unchanged
    "a step at slide level is a separator, closed or not, and the words after its closer stay in it"_test = [] {
        const Document open = parseMarkdown("a\n\n:::step\n\nb\n");
        expect(eq(open.blocks.size(), 2UZ) && eq(open.blocks[0].step, 0) && eq(open.blocks[1].step, 1));
        const Document closed = parseMarkdown("a\n\n:::step\nb\n:::\nc\n");
        expect(eq(closed.blocks.size(), 3UZ)) << "a, b and c";
        expect(closed.blocks.size() == 3UZ && eq(closed.blocks[1].step, 1) && eq(closed.blocks[2].step, 1)) << "the closer ends nothing";
    };

    "a step inside a box is closed inside it, and the box goes on after it"_test = [] {
        const Document direct = parseMarkdown(":::box\nx\n:::step\ny\n:::\n:::\nz\n");
        expect(eq(direct.blocks.size(), 2UZ) && direct.blocks.front().closed);
        expect(direct.blocks.front().lines == std::vector<std::string>{"x", ":::step", "y", ":::"});
        expect(direct.blocks.size() == 2UZ && eq(direct.blocks.back().step, 0)) << "the slide's own words are not staged by the box's step";
        const Document goesOn = parseMarkdown(":::box\nx\n:::step\ny\n:::\nw\n:::\nz\n");
        expect(goesOn.blocks.front().lines == std::vector<std::string>{"x", ":::step", "y", ":::", "w"}) << "box text after the step's closer stays in the box";
    };

    "a step left open inside a box takes the box's closer, and the box the rest of the slide"_test = [] {
        const Document swallowed = parseMarkdown(":::box\nx\n:::step\ny\n:::\nz\n");
        expect(eq(swallowed.blocks.size(), 1UZ) && !swallowed.blocks.front().closed) << "the box is marked as never closed, which the problems list reports";
    };

    // Ground truth: Pandoc's fenced divs (three or more colons; one without attributes closes the innermost) and pause
    "a longer fence opens a box like a short one, and the box nests a shorter one"_test = [] {
        const Document slide = parseMarkdown("::::outer\n:::inner\nwords\n:::\n::::\nafter\n");
        expect(eq(slide.blocks.size(), 2UZ)) << "the outer box and the paragraph after it";
        expect(eq(slide.blocks.front().info, std::string{"outer"}) && slide.blocks.front().closed);
        expect(slide.blocks.front().lines == std::vector<std::string>{":::inner", "words", ":::"});
        expect(slide.blocks.back().kind == BlockKind::paragraph && eq(slide.blocks.back().step, 0));
    };

    "colons after a fence's name are decoration, as Pandoc's manual shows"_test = [] {
        const Document slide = parseMarkdown("::: Warning ::::::\nThis is a warning.\n\n::: Danger\nwithin\n:::\n::::::::::::::::::\n");
        expect(eq(slide.blocks.size(), 1UZ) && eq(slide.blocks.front().info, std::string{"Warning"}) && slide.blocks.front().closed);
    };

    "three spaced dots pause the slide, and a box"_test = [] {
        const Document slide = parseMarkdown("a\n\n. . .\n\nb\n");
        expect(eq(slide.blocks.size(), 2UZ) && eq(slide.blocks.back().step, 1)) << "the pause is no paragraph of its own";
        const Document boxed = parseMarkdown(":::box\nx\n\n. . .\n\ny\n:::\n");
        expect(eq(boxDocumentOf(boxed.blocks.front().lines, boxed).stepCount(), 2));
        const Document code = parseMarkdown("```\n. . .\n```\n");
        expect(eq(code.stepCount(), 1)) << "three dots in code are code";
    };

    "a fence's Pandoc attributes: a class is a flag, an id names the box"_test = [] {
        const Document slide = parseMarkdown(":::left {#first .striped size=80%}\nwords\n:::\n");
        const Block&   box   = slide.blocks.front();
        expect(eq(box.id, std::string{"first"}));
        expect(eq(box.field("striped"), std::string_view{"on"})) << "`.striped` is `striped`";
        expect(eq(box.field("size"), std::string_view{"80%"}));
    };

    "a fence that closes nothing and braces a configuring directive ignores are reported, a step's closer is not"_test = [] {
        expect(eq(parseMarkdown("a\n:::\n").warnings.size(), 1UZ)) << "a stray closing fence";
        expect(eq(parseMarkdown(":::layout {font=hand}\ngrid: (a)\n:::\n").warnings.size(), 1UZ)) << "braces on a configuring directive";
        expect(parseMarkdown("a\n\n:::step\nb\n:::\n").warnings.empty()) << "a slide-level step closed the Pandoc way";
        expect(parseMarkdown(":::left {font=hand}\nwords\n:::\n").warnings.empty()) << "a content box takes braces";
    };

    "an `:::animate` left open ends at the next heading, which opens its slide"_test = [] {
        const Document deck = parseMarkdown("# S\n\n:::animate\nmorph: a -> b\n# Next\n\nwords\n");
        expect(eq(std::ranges::count_if(deck.blocks, [](const Block& block) { return block.kind == BlockKind::heading && block.level == 1; }), 2));
    };
    "`:::animate` configures the slide: its lines are fields in the order written, a line without a colon is reported, not shown"_test = [] {
        const Document slide = parseMarkdown("# S\n\n:::animate\nmorph: dot-* -> bar-*\nstagger: bar-* 0.08 %% a note to the author\nloop wheels: rotate 360 1.2 infinite\nwheels turn\n:::\n\nwords\n");
        expect(fatal(eq(slide.blocks.size(), 3UZ)));
        const Block& animate = slide.blocks[1];
        expect(animate.kind == BlockKind::directive and animate.info == "animate" and !isBox(animate));
        expect(fatal(eq(animate.fields.size(), 3UZ)));
        expect(animate.fields[0] == std::pair<std::string, std::string>{"morph", "dot-* -> bar-*"});
        expect(animate.fields[1] == std::pair<std::string, std::string>{"stagger", "bar-* 0.08"}) << "the `%%` comment is gone";
        expect(animate.fields[2].first == "loop wheels") << "the key keeps its id";
        expect(animate.lines.empty()) << "the colon-less line is no text of the slide";
        expect(fatal(eq(slide.warnings.size(), 1UZ)) and slide.warnings.front().starts_with("line 7:") and slide.warnings.front().contains("'wheels turn'")) << slide.warnings.front();
    };

    "a step rule's semicolons and commas reach the plan as written"_test = [] {
        const Document slide = parseMarkdown(":::animate\nstep 2: stop a, b; start c\n:::\n");
        expect(fatal(eq(slide.blocks.size(), 1UZ)) and fatal(eq(slide.blocks[0].fields.size(), 1UZ)));
        expect(slide.blocks[0].fields[0] == std::pair<std::string, std::string>{"step 2", "stop a, b; start c"});
    };

    // Ground truth: PowerPoint's "With Previous": one step, parts arrive their own way
    "a step `with` the one before shares its number, and carries its own effect"_test = [] {
        const Document slide   = parseMarkdown("# S\n\n:::step {in=rise}\n\nclaim\n\n:::step {in=fade with dur=1}\n\nfigure\n\n:::step\n\nnext\n");
        const auto     blockOf = [&slide](std::string_view words) { return std::ranges::find_if(slide.blocks, [words](const Block& block) { return !block.spans.empty() && block.spans.front().text == words; }); };
        expect(blockOf("claim") != slide.blocks.end() && blockOf("figure") != slide.blocks.end() && blockOf("next") != slide.blocks.end());
        expect(eq(blockOf("figure")->step, blockOf("claim")->step)) << "the figure arrives with the claim";
        expect(eq(blockOf("figure")->reveal.kind, std::string{"fade"}) && blockOf("claim")->reveal.kind.empty());
        expect(blockOf("figure")->reveal.seconds.has_value() && std::abs(*blockOf("figure")->reveal.seconds - 1.0f) < 1e-6f);
        expect(eq(blockOf("next")->step, blockOf("claim")->step + 1) && blockOf("next")->reveal.kind.empty()) << "and the step after is a step again";
        expect(eq(slide.stepCount(), 3)) << "the slide as it opens, the claim with its figure, and the next";
    };

    // an unwritten duration stays open, so the effect's own decides it, else the CPU reveals' pace
    "a step's duration is absent unless written, and its direction survives the split into slides"_test = [] {
        const Document             deck     = parseMarkdown("# A\n\nfirst\n\n# B\n\nopen\n\n:::step {in=rise from=left}\n\nleft\n\n:::step {in=dissolve dur=1.5}\n\nlast\n");
        const std::vector<Section> sections = sectionsOf(deck);
        expect(eq(sections.size(), 2UZ));
        const std::vector<Document::StepReveal>& reveals = sections.back().document.stepReveals;
        expect(eq(reveals.size(), 2UZ));
        if (reveals.size() == 2UZ) {
            expect(eq(reveals[0].reveal.from, std::string{"left"})) << "the direction is the author's, on slide B as in the deck";
            expect(!reveals[0].reveal.seconds.has_value()) << "no dur= written";
            expect(reveals[1].reveal.seconds.has_value() && std::abs(*reveals[1].reveal.seconds - 1.5f) < 1e-6f);
        }
    };

    "a step that names no way of arriving takes the deck's `steps:`, on every slide and in every box"_test = [] {
        Document deck                       = parseMarkdown("# A\n\nfirst\n\n:::step\n\nplain\n\n:::step {in=rise}\n\nown\n\n. . .\n\npaused\n");
        deck.stepDefault                    = Reveal{.kind = "fade", .seconds = 0.3f, .from = {}};
        const std::vector<Section> sections = sectionsOf(deck);
        expect(fatal(eq(sections.size(), 1UZ)));
        const Document& slide = sections.front().document;
        expect(slide.revealOf(0) == nullptr) << "what is there from the start does not arrive";
        expect(slide.revealOf(1) != nullptr && slide.revealOf(1)->kind == "fade") << "a bare `:::step`";
        expect(slide.revealOf(2) != nullptr && slide.revealOf(2)->kind == "rise") << "a step's own `in=` wins";
        expect(slide.revealOf(3) != nullptr && slide.revealOf(3)->kind == "fade") << "Pandoc's pause";
        const std::vector<std::string> lines{"a", "", ":::step", "", "b"};
        const Document                 box = boxDocumentOf(lines, slide, 1);
        expect(box.revealOf(2) != nullptr && box.revealOf(2)->kind == "fade") << "a box's own step";
        expect(parseMarkdown("# A\n\n:::step\n\nb\n").revealOf(1) == nullptr) << "without a deck default, at once";
    };

    // Ground truth: a plain step's rule, that a duration is a positive number of seconds, holds for a step `with` the one before too
    "a zero duration counts as unwritten, on a step and on a step `with` the one before alike"_test = [] {
        const Document slide  = parseMarkdown("# S\n\n:::step {in=rise dur=0}\n\nclaim\n\n:::step {in=fade with dur=0}\n\nfigure\n");
        const auto     figure = std::ranges::find_if(slide.blocks, [](const Block& block) { return !block.spans.empty() && block.spans.front().text == "figure"; });
        expect(eq(slide.stepReveals.size(), 1UZ) && !slide.stepReveals.front().reveal.seconds.has_value()) << "a plain step's dur=0";
        expect(figure != slide.blocks.end() && !figure->reveal.seconds.has_value()) << "a step with the one before, dur=0";
    };

    "a step `with` nothing before it on its slide is a step of its own"_test = [] {
        const Document slide = parseMarkdown("# S\n\nfirst\n\n:::step {with}\n\nsecond\n");
        expect(eq(slide.stepCount(), 2));
    };

    "front matter keeps what is inside quotes, not the quotes"_test = [] {
        const Document document = parseMarkdown("---\ntitle: \"Spectra: a primer\"\nauthor: 'Issue #42'\n---\n# One\n");
        expect(eq(document.front.title, std::string{"Spectra: a primer"}));
        expect(eq(document.front.author, std::string{"Issue #42"}));
    };

    "a box can cite what the slide defined"_test = [] {
        const Document slide = parseMarkdown("# One {#one}\n\n:::left\ncites[^a]\n:::\n\n[^a]: the note\n");
        const Block&   box   = *std::ranges::find(slide.blocks, std::string{"left"}, &Block::info);
        const Document read  = boxDocumentOf(box.lines, slide);
        expect(read.footnote("a") != nullptr) << "a box cannot reach the citation its slide defines";
    };

    "a backslash writes the character after it"_test = [] {
        const Document document = parseMarkdown("a \\*not emphasis\\* b\n");
        expect(eq(document.blocks.size(), 1UZ));
        std::string text;
        for (const InlineSpan& span : document.blocks.front().spans) {
            text.append(span.text);
        }
        expect(eq(text, std::string{"a *not emphasis* b"})) << "got: " << text;
        expect(std::ranges::none_of(document.blocks.front().spans, [](const InlineSpan& span) { return span.kind == InlineKind::emphasis; }));
    };

    "a code fence carries options in braces, like every other fence"_test = [] {
        const Document document = parseMarkdown("```cpp {wrap=off}\nint main() {}\n```\n");
        expect(eq(document.blocks.size(), 1UZ));
        const Block& code = document.blocks.front();
        expect(code.kind == BlockKind::codeBlock);
        expect(eq(code.info, std::string{"cpp"})) << "the language read as '" << code.info << "', so nothing would be highlighted";
        expect(eq(code.field("wrap"), std::string_view{"off"}));
    };

    "a directive that configures the slide takes no options"_test = [] {
        // every unreserved key of a layout directive names an area to fill, so an option there would name one too
        const Document document = parseMarkdown(":::layout {striped}\ngrid: [(a), (b)]\n:::\n");
        expect(eq(document.blocks.size(), 1UZ));
        expect(eq(document.blocks.front().info, std::string{"layout"}));
        expect(document.blocks.front().field("striped").empty());
        expect(eq(document.blocks.front().field("grid"), std::string_view{"[(a), (b)]"}));
    };

    // Ground truth: Pandoc and Obsidian comments, `<!-- -->` and `%%` to line end; neither drawn, code keeps its own
    "a comment is not part of the slide, and a line holding only one does not end a paragraph"_test = [] {
        const Document document = parseMarkdown("first line %% why this wording\n%% a note of its own\nsecond <!-- inline --> line\n");
        expect(fatal(eq(document.blocks.size(), 1UZ)));
        expect(eq(plainText(document.blocks.front()), std::string{"first line second  line"}));
    };

    "an HTML comment across lines hides everything inside it"_test = [] {
        const Document document = parseMarkdown("# Kept\n\n<!--\n# Hidden\n\nhidden too\n-->\n\n# Also kept\n");
        expect(fatal(eq(document.blocks.size(), 2UZ)));
        expect(eq(plainText(document.blocks[0]), std::string{"Kept"}));
        expect(eq(plainText(document.blocks[1]), std::string{"Also kept"}));
    };

    "code and inline code keep their comment markers"_test = [] {
        const Document document = parseMarkdown("```python\nx = 1 %% 2  <!-- not a comment -->\n```\n\nwrite `a %% b` here\n");
        expect(fatal(eq(document.blocks.size(), 2UZ)));
        expect(eq(document.blocks[0].lines.size(), 1UZ) && document.blocks[0].lines.front() == "x = 1 %% 2  <!-- not a comment -->");
        expect(plainText(document.blocks[1]).contains("a %% b"));
    };

    // CommonMark: a code block closes only on a fence at least as long as its opener; shown fences use four backticks
    "a longer fence holds a shorter one as its text, in the flow and in a box"_test = [] {
        const Document flow = parseMarkdown("````markdown\n```plot\ntype: bar\n```\n````\n\nafter\n");
        expect(fatal(eq(flow.blocks.size(), 2UZ)));
        expect(flow.blocks[0].kind == BlockKind::codeBlock && eq(flow.blocks[0].info, std::string{"markdown"}));
        expect(flow.blocks[0].lines == std::vector<std::string>{"```plot", "type: bar", "```"}) << "the inner fence is text";
        expect(eq(plainText(flow.blocks[1]), std::string{"after"}));
        const Document boxed = parseMarkdown(":::left\n````markdown\n```plot\n:::\n```\n````\n:::\n\nafter\n");
        expect(fatal(eq(boxed.blocks.size(), 2UZ))) << "the box closes on its own fence, not on the `:::` quoted inside";
        expect(eq(plainText(boxed.blocks[1]), std::string{"after"}));
    };

    "a warning names the line the author wrote, comments included"_test = [] {
        const Document document = parseMarkdown("<!--\nthree lines\nof comment\n-->\nwords\n\n:::\n");
        expect(fatal(eq(document.warnings.size(), 1UZ)));
        expect(document.warnings.front().starts_with("line 7:")) << document.warnings.front();
    };

    "slugs collapse punctuation and trim separators"_test = [] {
        expect(eq(slugOf("Frequency Domain!"), std::string{"frequency-domain"}));
        expect(eq(slugOf("  spaced  out  "), std::string{"spaced-out"}));
        expect(eq(slugOf("GR4/OpenDigitizer"), std::string{"gr4-opendigitizer"}));
        expect(slugOf("!!!").empty());
    };

    "an area names one file for both colour schemes, or the light one and the dark one either side of a bar"_test = [] {
        expect(schemeFilesOf("figures/logo.svg") == SchemeFiles{.light = "figures/logo.svg", .dark = "figures/logo.svg"});
        expect(schemeFilesOf("figures/logo.svg | figures/logo-dark.svg") == SchemeFiles{.light = "figures/logo.svg", .dark = "figures/logo-dark.svg"});
        expect(schemeFilesOf("a.svg|b.svg") == SchemeFiles{.light = "a.svg", .dark = "b.svg"}) << "the blanks round the bar are optional";
    };

    "a name list is split on commas and trimmed"_test = [] {
        const auto names = parseNameList("architecture, demo ,  summary");
        expect(eq(names.size(), 3UZ));
        expect(eq(names.at(0UZ), std::string{"architecture"}));
        expect(eq(names.at(1UZ), std::string{"demo"})) << "surrounding space is not part of an id";
        expect(eq(names.at(2UZ), std::string{"summary"}));
    };

    "an empty or blank name list yields no names rather than empty ones"_test = [] {
        expect(parseNameList("").empty());
        expect(parseNameList("   ").empty());
        expect(parseNameList(",,").empty()) << "a blank entry is not a name";
        expect(eq(parseNameList("a,,b").size(), 2UZ));
    };

    "a value is looked up by its key, the first pair with that key winning"_test = [] {
        const std::vector<std::pair<std::string, std::string>> pairs{{"in", "fade"}, {"dur", ""}, {"in", "rise"}};
        expect(valueFor(pairs, "in") == std::optional<std::string_view>{"fade"});
        expect(valueFor(pairs, "dur") == std::optional<std::string_view>{""}) << "a key written without a value is present";
        expect(!valueFor(pairs, "from").has_value()) << "a key never written is absent";
    };

    "a box is a directive the viewer gives no meaning of its own"_test = [] {
        expect(isBox(Block{.kind = BlockKind::directive, .info = "left"}));
        expect(!isBox(Block{.kind = BlockKind::directive, .info = "layout"})) << "layout configures the slide";
        expect(!isBox(Block{.kind = BlockKind::paragraph, .info = "left"}));
    };

    "a region is named by its anchor, else by its directive"_test = [] {
        expect(eq(Block{.kind = BlockKind::directive, .id = "chart", .info = "gr4"}.name(), std::string_view{"chart"}));
        expect(eq(Block{.kind = BlockKind::directive, .info = "gr4"}.name(), std::string_view{"gr4"}));
    };

    // Ground truth: IEEE numbers works in the order they are first cited; the lists below are read off each deck by hand
    "a deck's footnotes are numbered by first citation across its sections, prose and table cells alike"_test = [] {
        const std::vector<Section> sections = sectionsOf(parseMarkdown("# One\n\nA[^b] and B[^a].\n\n# Two\n\nAgain[^b].\n\n| work |\n| --- |\n| C[^c] |\n\n[^a]: A.\n[^b]: B.\n[^c]: C.\n"));
        const Citations            cited    = citationsOf(sections);
        expect(cited.footnotes == std::vector<std::string>{"b", "a", "c"}) << "b first, a second, the repeated b not again, then the table's c";
    };

    "a link is a reference once, with the label it was first given, and a `#view` link is none"_test = [] {
        const std::vector<Section> sections = sectionsOf(parseMarkdown("# One\n\nSee [the manual](docs/manual.md) and [the next slide](#two).\n\n# Two\n\nAgain [manual](docs/manual.md), then [the demo](https://example.org).\n"));
        const Citations            cited    = citationsOf(sections);
        using Reference                     = std::pair<std::string, std::string>;
        expect(cited.references == std::vector<Reference>{{"the manual", "docs/manual.md"}, {"the demo", "https://example.org"}});
        expect(cited.footnotes.empty());
    };

    "what a box cites counts where the box stands in the file"_test = [] {
        const std::vector<Section> sections = sectionsOf(parseMarkdown("# One\n\n:::box\nIn the box[^b], see [the paper](paper.pdf).\n:::\n\nFlow[^a].\n\n# Two\n\nLater[^c].\n\n[^a]: A.\n[^b]: B.\n[^c]: C.\n"));
        const Citations            cited    = citationsOf(sections);
        expect(cited.footnotes == std::vector<std::string>{"b", "a", "c"}) << "the box stands before the flow that cites a";
        expect(eq(cited.references.size(), 1UZ) && cited.references.front().second == "paper.pdf");
    };

    "a deck without sections cites nothing"_test = [] {
        const Citations cited = citationsOf({});
        expect(cited.footnotes.empty() && cited.references.empty());
    };

    "in a document the slides' syntax is text as written, or what CommonMark makes of it"_test = [] {
        const auto written = [](const Document& document) {
            std::string text;
            for (const Block& block : document.blocks) {
                text += text.empty() ? "" : "\n";
                switch (block.kind) {
                case BlockKind::rule: text += "<rule>"; break;
                case BlockKind::directive: text += "<directive>"; break;
                case BlockKind::plot: text += "<plot>"; break;
                case BlockKind::codeBlock: text += block.lines | std::views::join_with('\n') | std::ranges::to<std::string>(); break;
                default: text += plainText(block); break;
                }
            }
            return text;
        };
        struct Row {
            std::string_view source;
            std::string_view inDocument;
        };
        constexpr std::array kRows{Row{"50 %% of range", "50 %% of range"}, Row{":::note\nkept\n:::", ":::note kept :::"}, Row{"before\n\n. . .\n\nafter", "before\n. . .\nafter"},    //
            Row{"---\ntitle: T\n---\ntext", "<rule>\ntitle: T\n<rule>\ntext"}, Row{"see [^1]\n\n[^1]: a note", "see [^1]\n[^1]: a note"}, Row{"a paragraph {#x}", "a paragraph {#x}"}, //
            Row{"# Title {#t}", "Title {#t}"}, Row{"- item {#i}", "item {#i}"}, Row{"[words]{font=hand}", "[words]{font=hand}"},                                                       //
            Row{"```cpp {area=left}\n// @step\ncode\n```", "// @step\ncode"}, Row{"```plot\nx\n```", "x"}};
        for (const Row& row : kRows) {
            expect(eq(written(parseMarkdown(row.source, LineBreaks::markdown, Syntax::document)), std::string{row.inDocument})) << row.source;
            expect(neq(written(parseMarkdown(row.source)), std::string{row.inDocument})) << "slides read it otherwise:" << row.source;
        }
        expect(parseMarkdown("---\ntitle: T\n---\n", LineBreaks::markdown, Syntax::document).front == FrontMatter{});
        expect(parseMarkdown("# Title {#t}", LineBreaks::markdown, Syntax::document).blocks.front().fields.empty());
    };

    "a heading is one to six hashes and then a blank or the line's end"_test = [] {
        struct Row {
            std::string_view source;
            BlockKind        kind;
            int              level;
        };
        constexpr std::array kRows{Row{"# one", BlockKind::heading, 1}, Row{"###### six", BlockKind::heading, 6}, Row{"#\ttab", BlockKind::heading, 1}, Row{"#", BlockKind::heading, 1}, //
            Row{"#42 failed", BlockKind::paragraph, 0}, Row{"####### seven", BlockKind::paragraph, 0}, Row{"#include <x>", BlockKind::paragraph, 0}};
        for (const Syntax syntax : {Syntax::slides, Syntax::document}) {
            for (const Row& row : kRows) {
                const Document document = parseMarkdown(row.source, LineBreaks::markdown, syntax);
                expect(eq(document.blocks.size(), 1UZ) >> fatal) << row.source;
                expect(document.blocks.front().kind == row.kind && eq(document.blocks.front().level, row.level)) << row.source;
            }
        }
    };

    "a link's target ends at its first blank, leaves out a title and keeps its balanced parentheses"_test = [] {
        struct Row {
            std::string_view source;
            std::string_view target; // empty: no link
        };
        constexpr std::array kRows{Row{"[a](https://x.org \"a title\")", "https://x.org"}, Row{"[a](https://en.wikipedia.org/wiki/Mu_(letter))", "https://en.wikipedia.org/wiki/Mu_(letter)"}, //
            Row{"[a]( b.png )", "b.png"}, Row{"![alt](pic.png 'title')", "pic.png"}, Row{"[a](f(g(x)))", "f(g(x))"}, Row{"[a](never (closed)", ""}};
        for (const Syntax syntax : {Syntax::slides, Syntax::document}) {
            for (const Row& row : kRows) {
                const std::vector<InlineSpan> spans = parseMarkdown(row.source, LineBreaks::markdown, syntax).blocks.front().spans;
                const auto                    link  = std::ranges::find_if(spans, [](const InlineSpan& span) { return span.kind == InlineKind::link || span.kind == InlineKind::image; });
                expect(eq(link == spans.end() ? std::string{} : link->target, std::string{row.target})) << row.source;
            }
        }
    };

    "underscores emphasise as asterisks do, but not inside a word"_test = [] {
        const auto kindsOf = [](std::string_view source) {
            std::string kinds;
            for (const InlineSpan& span : parseMarkdown(source, LineBreaks::markdown, Syntax::document).blocks.front().spans) {
                kinds += std::format("{}{}:{}", kinds.empty() ? "" : "|", span.kind == InlineKind::emphasis ? "em" : span.kind == InlineKind::strong ? "strong" : "other", span.text);
            }
            return kinds;
        };
        struct Row {
            std::string_view source;
            std::string_view kinds;
        };
        constexpr std::array kRows{Row{"_one_ and __two__", "em:one|other: and |strong:two"}, Row{"snake_case_name", "other:snake_case_name"}, Row{"a _private_member", "other:a _private_member"}, //
            Row{"x_ y _z", "other:x_ y _z"}, Row{"(_in brackets_)", "other:(|em:in brackets|other:)"}, Row{"_ spaced _", "other:_ spaced _"}};
        for (const Row& row : kRows) {
            expect(eq(kindsOf(row.source), std::string{row.kinds})) << row.source;
        }
    };
};

const suite<"Markdown masters"> markdownMastersTests = [] {
    static const std::vector<std::pair<std::string, std::string>> kMasters{{"default", "figures/main.svg"}, {"blank", "figures/blank.svg"}};

    // Ground truth: the heading carries the slide's exceptions, as Pandoc writes attributes: `{#id key=value}`
    "a heading's braces hold its anchor and its options; prose in braces stays prose"_test = [] {
        const Document document = parseMarkdown("# One {#one master=blank}\n\n# Two {master=blank}\n\n# Set {a, b}\n\n- item {#it}\n");
        expect(eq(document.blocks[0].id, std::string{"one"}));
        expect(eq(std::string{document.blocks[0].field("master")}, std::string{"blank"}));
        expect(eq(document.blocks[1].id, std::string{"two"})) << "the slug of the text without the braces";
        expect(eq(std::string{document.blocks[1].field("master")}, std::string{"blank"}));
        expect(eq(plainText(document.blocks[2]), std::string{"Set {a, b}"})) << "no anchor, no `=`, no class: not options";
        expect(document.blocks[2].fields.empty());
        expect(eq(document.blocks[3].id, std::string{"it"})) << "a list item keeps its anchor";
    };

    "every slide without a layout source takes the default master as a layout of its own"_test = [] {
        Document document = parseMarkdown("# One {#one}\n\nwords\n\n# Two {#two}\n\n:::layout\nfigure: a.svg\n:::\n\n# Three {#three}\n\n:::layout\nsource: own.svg\n:::\n");
        applyMasters(document, kMasters);
        const std::vector<Section> sections = sectionsOf(document);
        expect(eq(sections.size(), 3UZ));
        const auto layoutOf = [](const Section& section) {
            const auto found = std::ranges::find_if(section.document.blocks, [](const Block& block) { return block.kind == BlockKind::directive && block.info == "layout"; });
            return found == section.document.blocks.end() ? std::string{"<none>"} : std::string{found->field("source")};
        };
        expect(eq(layoutOf(sections[0]), std::string{"figures/main.svg"})) << "a layout was added after the heading";
        expect(eq(sections[0].document.blocks[1].info, std::string{"layout"}));
        expect(eq(layoutOf(sections[1]), std::string{"figures/main.svg"})) << "the slide's own layout gained the source";
        expect(eq(std::string{sections[1].document.blocks[1].field("figure")}, std::string{"a.svg"})) << "and kept its pictures";
        expect(eq(layoutOf(sections[2]), std::string{"own.svg"})) << "a source named by the slide wins";
        expect(document.warnings.empty());
    };

    "a heading picks another master by name or file, none at all, and an unknown name falls back with a word"_test = [] {
        Document document = parseMarkdown("# One {#one master=blank}\n\n# Two {#two master=none}\n\n# Three {#three master=figures/other.svg}\n\n# Four {#four master=missing}\n\n# Five {#five master=blank}\n\n:::layout\nsource: own.svg\n:::\n");
        applyMasters(document, kMasters);
        const std::vector<Section> sections = sectionsOf(document);
        const auto                 sourceOf = [&sections](std::size_t index) { return sections[index].document.blocks.size() > 1UZ ? std::string{sections[index].document.blocks[1].field("source")} : std::string{"<none>"}; };
        expect(eq(sourceOf(0), std::string{"figures/blank.svg"}));
        expect(eq(sourceOf(1), std::string{"<none>"})) << "`none` keeps the slide bare";
        expect(eq(sourceOf(2), std::string{"figures/other.svg"})) << "a file is taken as written";
        expect(eq(sourceOf(3), std::string{"figures/main.svg"})) << "an unknown name takes the default";
        expect(eq(sourceOf(4), std::string{"own.svg"}));
        expect(eq(document.warnings.size(), 2UZ)) << "the unknown name and the ignored option are each named once";
        expect(document.warnings.front().contains("missing"));
        expect(document.warnings.back().contains("five"));
    };

    "without masters a document is left as written"_test = [] {
        const Document written  = parseMarkdown("# One {#one}\n\nwords\n");
        Document       document = written;
        applyMasters(document, {});
        expect(document == written);
    };

    // Ground truth: how a paper marks several references at one place, ascending, a run of three or more as a range
    "several citations at one place are marked as one: 1,4 and 1–4"_test = [] {
        expect(eq(citationMarks({4, 1}), std::string{"1,4"}));
        expect(eq(citationMarks({1, 2, 3, 4}), std::string{"1\u20134"}));
        expect(eq(citationMarks({1, 2}), std::string{"1,2"})) << "two in a row stay two";
        expect(eq(citationMarks({7, 3, 1, 2, 3}), std::string{"1\u20133,7"})) << "sorted, a repeat once";
        expect(eq(citationMarks({2, 0}), std::string{"?,2"})) << "an undefined label stays visible";
        expect(eq(citationMarks({5}), std::string{"5"}));
    };

    "a references list split across slides names the citations each slide lists"_test = [] {
        expect(citationRange("1-12") == std::optional{CitationRange{.first = 1, .last = 12}});
        expect(citationRange(" 13- ").transform(&CitationRange::open) == std::optional{true}) << "an open end runs to the last citation";
        expect(citationRange("5") == std::optional{CitationRange{.first = 5, .last = 5}});
        expect(citationRange("") == std::optional{CitationRange{}}) << "none written: every citation";
        for (const std::string_view wrong : {"12-1", "0-3", "a-b", "-4", "1-2-3"}) {
            expect(!citationRange(wrong).has_value()) << wrong;
        }

        const Document split = parseMarkdown(":::references 13-\n:::\n");
        expect(eq(split.blocks.front().info, std::string{"references"})) << "the range is no part of the directive's name";
        expect(eq(split.blocks.front().field("range"), std::string_view{"13-"}));
        expect(split.warnings.empty());
        expect(eq(parseMarkdown(":::references 12-1\n:::\n").warnings.size(), 1UZ)) << "a range it cannot read is reported";

        const std::vector<Section> deck    = sectionsOf(parseMarkdown("# Intro {#intro}\n\ntext\n\n# Sources {#sources}\n\n:::list\n:::references 1-2\n:::\n:::\n\n# More {#more}\n\n:::references 3-\n:::\n"));
        const auto                 listing = [&deck](int number) {
            const Section* found = sectionListing(deck, number);
            return found == nullptr ? std::string{} : found->id;
        };
        expect(eq(listing(2), std::string{"sources"})) << "a list inside a box";
        expect(eq(listing(3), std::string{"more"}));
        expect(eq(listing(40), std::string{"more"})) << "an open range";
        expect(sectionListing(sectionsOf(parseMarkdown("# A {#a}\n\ntext\n")), 1) == nullptr) << "no slide lists it";
    };

    "a figure flows as the slide's own lines and leaves its caption after them"_test = [] {
        const Document figure = parseMarkdown(":::figure {#fig:spectrum}\n![the spectrum](figures/spectrum.png)\n:::\n");
        expect(eq(figure.blocks.size(), 2UZ) && figure.warnings.empty());
        expect(figure.blocks.front().kind == BlockKind::paragraph) << "the picture, as any paragraph holding one";
        expect(eq(figure.blocks.back().info, std::string{"figure"}) && eq(figure.blocks.back().id, std::string{"fig:spectrum"}));
        expect(eq(figure.blocks.back().field("caption"), std::string_view{"the spectrum"})) << "the alternative text";
        expect(!isBox(figure.blocks.back())) << "never a box placed by name";

        const Document written = parseMarkdown(":::figure {#fig:s}\n![](s.png)\n\ncaption: a spectrum, measured\n:::\n");
        expect(eq(written.blocks.size(), 2UZ)) << "the caption line is no paragraph of the slide";
        expect(eq(written.blocks.back().field("caption"), std::string_view{"a spectrum, measured"}));

        expect(eq(parseMarkdown(":::figure {#fig:s}\n![a](s.png)\n").warnings.size(), 1UZ)) << "a figure never closed";
    };

    "figures are numbered across the deck in order, boxes included, unless one or the deck opts out"_test = [] {
        const std::vector<Section> deck    = sectionsOf(parseMarkdown("# One {#one}\n\n:::figure {#fig:a}\n![first](a.png)\n:::\n\n"
                                                                         "# Two {#two}\n\n:::left\n:::figure {#fig:b -}\n![aside](b.png)\n:::\n:::\n\n:::figure {#fig:c}\n![third](c.png)\n:::\n"));
        const std::vector<Figure>  figures = figuresOf(deck);
        expect(eq(figures.size(), 3UZ));
        expect(figures.size() == 3UZ && figures[0] == Figure{.id = "fig:a", .caption = "first", .sectionId = "one", .number = 1});
        expect(figures.size() == 3UZ && eq(figures[1].number, 0) && eq(figures[1].sectionId, std::string{"two"})) << "`-` opts out, inside a box";
        expect(figures.size() == 3UZ && eq(figures[2].number, 2));
        expect(figures.size() == 3UZ && eq(figures[2].name(), std::string{"Fig. 2"}) && eq(figures[2].captionLine(), std::string{"Fig. 2: third"}));
        expect(figures.size() == 3UZ && eq(figures[1].name(), std::string{"aside"})) << "an unnumbered figure is named by its caption";
        expect(std::ranges::none_of(figuresOf(deck, false), [](const Figure& figure) { return figure.number > 0; })) << "a deck that numbers none";
    };

    "styled spans nested 3000 deep are styled to the 16th level and kept as written below it"_test = [] {
        constexpr std::size_t kDepth = 3000UZ;
        std::string           source(kDepth, '[');
        source += 'x';
        for (std::size_t level = 0UZ; level < kDepth; ++level) {
            source += "]{font=a}";
        }
        const Document document = parseMarkdown(source);
        expect(eq(document.blocks.size(), 1UZ) >> fatal);
        const Block& paragraph = document.blocks.front();
        expect(std::ranges::all_of(paragraph.spans, [](const InlineSpan& span) { return span.font == "a"; })) << "the outer styles reach every span";
        expect(plainText(paragraph).starts_with(std::string(kDepth - 16UZ, '[') + "x]{font=a}")) << "the 17th level down is text";
    };

    "a slide naming a region `figure` keeps its `:::figure` box, as written before figures were numbered, and is told"_test = [] {
        const auto boxOf = [](const Document& document) { return std::ranges::find_if(document.blocks, [](const Block& block) { return block.info == "figure"; }); };

        const Document placed = parseMarkdown("# Limits {#limits}\n\n:::place\nfigure: 0.25 0.27 0.55 0.73\n:::\n\n:::figure\n![limits](limits.webp)\n:::\n");
        const auto     box    = boxOf(placed);
        expect(box != placed.blocks.end() && isBox(*box) && eq(box->lines.size(), 1UZ)) << "the region's box, its picture as its line";
        expect(figuresOf(sectionsOf(placed)).empty()) << "and no numbered figure";
        expect(eq(placed.warnings.size(), 1UZ) && placed.warnings.front().contains("`picture`")) << "a note to name the region otherwise";

        const Document gridded = parseMarkdown("# Grid {#grid}\n\n:::layout\ngrid: [(figure, 0.6), (text)]\n:::\n\n:::figure\n![a](a.png)\n:::\n");
        expect(boxOf(gridded) != gridded.blocks.end() && isBox(*boxOf(gridded))) << "a grid's region too";

        const Document later = parseMarkdown("# One {#one}\n\n:::place\nfigure: 0 0 1 1\n:::\n\n# Two {#two}\n\n:::figure\n![a](a.png)\n:::\n");
        expect(eq(figuresOf(sectionsOf(later)).size(), 1UZ) && later.warnings.empty()) << "a region on the slide before names nothing here";
        const Document prefixed = parseMarkdown("# Grid {#grid}\n\n:::layout\ngrid: [(figures), (text)]\n:::\n\n:::figure\n![a](a.png)\n:::\n");
        expect(eq(figuresOf(sectionsOf(prefixed)).size(), 1UZ)) << "`figures` is another region";
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
