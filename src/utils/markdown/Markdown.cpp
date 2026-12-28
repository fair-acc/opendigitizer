#include <opendigitizer/markdown/Markdown.hpp>
#include <opendigitizer/markdown/Number.hpp>
#include <opendigitizer/markdown/Slice.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <optional>
#include <ranges>

namespace opendigitizer::markdown {

namespace {

constexpr std::string_view kDirectiveFence = ":::";
constexpr std::string_view kPause          = ". . .";
constexpr std::string_view kCodeFence      = "```";
constexpr std::string_view kMathFence      = "$$";
constexpr std::string_view kNotesDirective = "notes";

constexpr std::size_t kMaxHeading      = 6UZ;
constexpr int         kMaxStyleNesting = 16; // `[[…]{…}]{…}` deeper than this stays as written, so the recursion stays shallow

/// `{shrink=off centre}`: space-separated `key=value` or a bare flag, which is `key=on`
[[nodiscard]] std::vector<std::pair<std::string, std::string>> fenceOptionsOf(std::string_view braced) {
    const auto close = braced.find('}');
    if (!braced.starts_with('{') || close == std::string_view::npos) {
        return {}; // an unclosed brace is a typo, and half a setting is worse than none
    }
    std::vector<std::pair<std::string, std::string>> options;
    const std::string_view                           inside = braced.substr(1UZ, close - 1UZ);
    // words are split at spaces, except inside double quotes: `region="0.2 0.4 0.1 0.1"` is one value
    std::size_t at = 0UZ;
    while (at < inside.size()) {
        at = inside.find_first_not_of(' ', at);
        if (at == std::string_view::npos) {
            break;
        }
        std::size_t end    = at;
        bool        quoted = false;
        while (end < inside.size() && (quoted || inside[end] != ' ')) {
            quoted = inside[end] == '"' ? !quoted : quoted;
            ++end;
        }
        const std::string_view option = inside.substr(at, end - at);
        at                            = end;
        const auto       equals       = option.find('=');
        std::string_view value        = equals == std::string_view::npos ? std::string_view{"on"} : trim(option.substr(equals + 1UZ));
        if (value.size() >= 2UZ && value.front() == '"' && value.back() == '"') {
            value = value.substr(1UZ, value.size() - 2UZ);
        }
        std::string_view key = trim(option.substr(0UZ, equals));
        if (key.starts_with('.') && equals == std::string_view::npos) {
            key.remove_prefix(1UZ); // a Pandoc class, `.striped`, is the flag `striped`
        }
        options.emplace_back(std::string{key}, std::string{value});
    }
    return options;
}

[[nodiscard]] std::pair<std::string_view, std::string_view> withoutAnchor(std::string_view text) noexcept {
    if (!text.ends_with('}')) {
        return {text, {}};
    }
    const auto open = text.rfind("{#");
    if (open == std::string_view::npos) {
        return {text, {}};
    }
    return {trim(slice(text, 0UZ, open)), slice(text, open + 2UZ, text.size() - open - 3UZ)};
}

/// a heading's trailing `{#id master=blank}`: the anchor and the other options, which only a heading keeps as fields;
/// a brace group without an anchor, an `=` or a Pandoc class is prose
struct HeadingOptions {
    std::string_view                                 text;
    std::string_view                                 anchor;
    std::vector<std::pair<std::string, std::string>> fields;
};
[[nodiscard]] HeadingOptions headingOptionsOf(std::string_view text) {
    const auto open = text.ends_with('}') ? text.rfind('{') : std::string_view::npos;
    if (open == std::string_view::npos) {
        return {.text = text, .anchor = {}, .fields = {}};
    }
    const std::string_view braced = text.substr(open);
    if (!braced.contains('#') && !braced.contains('=') && !braced.starts_with("{.")) {
        return {.text = text, .anchor = {}, .fields = {}};
    }
    HeadingOptions options{.text = trim(text.substr(0UZ, open)), .anchor = {}, .fields = fenceOptionsOf(braced)};
    if (const auto anchor = std::ranges::find_if(options.fields, [](const auto& option) { return option.first.starts_with('#'); }); anchor != options.fields.end()) {
        options.anchor = text.substr(open + braced.find('#') + 1UZ, anchor->first.size() - 1UZ);
        options.fields.erase(anchor);
    }
    return options;
}

[[nodiscard]] bool isRule(std::string_view line) noexcept {
    const std::string_view body = trim(line);
    return body.size() >= 3UZ && (body.find_first_not_of('-') == std::string_view::npos || body.find_first_not_of('*') == std::string_view::npos);
}

void appendText(std::vector<InlineSpan>& spans, std::string_view text) {
    if (text.empty()) {
        return;
    }
    if (!spans.empty() && spans.back().kind == InlineKind::text && spans.back().font.empty() && spans.back().size.empty() && spans.back().colour.empty()) {
        spans.back().text.append(text);
        return;
    }
    spans.push_back(InlineSpan{.kind = InlineKind::text, .text = std::string{text}, .target = {}});
}

struct Match {
    std::size_t consumed = 0UZ; // characters of the source the construct occupies; zero when it does not close
    InlineSpan  span;
};

/// `[text](target)` and `![alt](target)`
[[nodiscard]] Match matchReference(std::string_view text, bool image) {
    const std::size_t labelStart = image ? 2UZ : 1UZ;
    const auto        labelEnd   = text.find(']', labelStart);
    if (labelEnd == std::string_view::npos || labelEnd + 1UZ >= text.size() || text[labelEnd + 1UZ] != '(') {
        return {};
    }
    // CommonMark 6.3: parentheses in a target balance, and a blank ends it; the title after it is left out
    int         openParentheses = 0;
    std::size_t targetEnd       = labelEnd + 2UZ;
    while (targetEnd < text.size() && (text[targetEnd] != ')' || openParentheses > 0)) {
        if (text[targetEnd] == '(') {
            ++openParentheses;
        } else if (text[targetEnd] == ')') {
            --openParentheses;
        }
        ++targetEnd;
    }
    if (targetEnd == text.size()) {
        return {};
    }
    const std::string_view label   = text.substr(labelStart, labelEnd - labelStart);
    const std::string_view written = trim(text.substr(labelEnd + 2UZ, targetEnd - labelEnd - 2UZ));
    const std::string_view target  = written.substr(0UZ, written.find_first_of(" \t\n"));
    return Match{.consumed = targetEnd + 1UZ, .span = InlineSpan{.kind = image ? InlineKind::image : InlineKind::link, .text = std::string{label}, .target = std::string{target}}};
}

/// a web address or a DOI in running text, without the punctuation that ends its sentence, as GitHub Flavored Markdown's extended autolinks (section 6.9)
[[nodiscard]] Match matchBareLink(std::string_view text) {
    const bool        isWebAddress = text.starts_with("https://") || text.starts_with("http://");
    const std::size_t doiDigits    = text.starts_with("10.") ? std::min(text.find_first_not_of("0123456789", 3UZ), text.size()) - 3UZ : 0UZ;
    const bool        isDoi        = doiDigits >= 4UZ && doiDigits <= 9UZ && text.substr(3UZ + doiDigits).starts_with('/');
    if (!isWebAddress && !isDoi) {
        return {};
    }
    const std::size_t prefix       = text.find('/') + (isWebAddress ? 2UZ : 1UZ);
    std::string_view  address      = text.substr(0UZ, text.find_first_of(" \t\n<>\"`"));
    const auto        endsSentence = [](std::string_view written) {
        const bool closesOutside = written.back() == ')' && std::ranges::count(written, ')') > std::ranges::count(written, '(');
        return closesOutside || std::string_view{"?!.,:;*_~'"}.contains(written.back());
    };
    while (address.size() > prefix && endsSentence(address)) {
        address.remove_suffix(1UZ);
    }
    if (address.size() <= prefix) {
        return {};
    }
    return Match{.consumed = address.size(), .span = InlineSpan{.kind = InlineKind::link, .text = std::string{address}, .target = std::format("{}{}", isDoi ? "https://doi.org/" : "", address)}};
}

/// `[words]{font=hand size=80%}`, a bracketed span: the words, and the face and size they are set in
struct StyledSpan {
    std::size_t      consumed = 0UZ;
    std::string_view words;
    std::string      font;
    std::string      size;
    std::string      colour = {}; // `colour=` or `color=`, as written
};

[[nodiscard]] StyledSpan matchStyledSpan(std::string_view text) {
    // brackets nest, so `[a citation[^x] here]{...}` closes at the bracket that matches the first
    int         depth = 0;
    std::size_t close = std::string_view::npos;
    for (std::size_t at = 0UZ; at < text.size() && close == std::string_view::npos; ++at) {
        if (text[at] == '\\') {
            ++at;
        } else if (text[at] == '[') {
            ++depth;
        } else if (text[at] == ']' && --depth == 0) {
            close = at;
        }
    }
    if (close == std::string_view::npos || close + 1UZ >= text.size() || text[close + 1UZ] != '{') {
        return {};
    }
    const auto braceEnd = text.find('}', close + 1UZ);
    if (braceEnd == std::string_view::npos) {
        return {};
    }
    StyledSpan styled{.consumed = braceEnd + 1UZ, .words = text.substr(1UZ, close - 1UZ), .font = {}, .size = {}, .colour = {}};
    for (auto& [key, value] : fenceOptionsOf(text.substr(close + 1UZ, braceEnd - close))) {
        if (key == "font") {
            styled.font = std::move(value);
        } else if (key == "size") {
            styled.size = std::move(value);
        } else if (key == "colour" || key == "color") {
            styled.colour = std::move(value);
        }
    }
    // `[x]{#id}` and other braces after a bracket are not a style, and stay as they were written
    return styled.font.empty() && styled.size.empty() && styled.colour.empty() ? StyledSpan{} : styled;
}

/// `[^label]`, a footnote or citation reference; the label goes in the target, as a link's does
[[nodiscard]] Match matchFootnoteReference(std::string_view text) {
    if (!text.starts_with("[^")) {
        return {};
    }
    const auto close = text.find(']', 2UZ);
    if (close == std::string_view::npos || close == 2UZ) {
        return {};
    }
    const std::string_view label = text.substr(2UZ, close - 2UZ);
    return Match{.consumed = close + 1UZ, .span = InlineSpan{.kind = InlineKind::footnote, .text = std::string{label}, .target = std::string{label}}};
}

[[nodiscard]] Match matchDelimited(std::string_view text, std::string_view marker, InlineKind kind) {
    const auto close = text.find(marker, marker.size());
    if (close == std::string_view::npos || close == marker.size()) {
        return {};
    }
    return Match{.consumed = close + marker.size(), .span = InlineSpan{.kind = kind, .text = std::string{text.substr(marker.size(), close - marker.size())}, .target = {}}};
}

/// GFM §6.2: with a space inside its markers it is no emphasis, as in `a * b * c`
[[nodiscard]] Match matchEmphasis(std::string_view text, std::string_view marker, InlineKind kind) {
    constexpr std::string_view kSpaces = " \t\n";
    Match                      match   = matchDelimited(text, marker, kind);
    return match.consumed == 0UZ || kSpaces.contains(match.span.text.front()) || kSpaces.contains(match.span.text.back()) ? Match{} : match;
}

/// a code line that is only a comment holding `@step` or `@step N`: N, zero for the next step, nothing for any other
/// line
[[nodiscard]] std::optional<int> codeStepMarker(std::string_view line) noexcept {
    for (const std::string_view comment : {std::string_view{"//"}, std::string_view{"#"}, std::string_view{"--"}, std::string_view{";"}, std::string_view{"%%"}, std::string_view{"%"}}) {
        if (!line.starts_with(comment)) {
            continue;
        }
        std::string_view rest = trim(slice(line, comment.size()));
        if (!rest.starts_with("@step")) {
            return std::nullopt;
        }
        rest = trim(slice(rest, 5UZ));
        if (rest.empty()) {
            return 0;
        }
        return parseNumber<int>(rest);
    }
    return std::nullopt;
}

/// the length of a `<br>`, `<br/>` or `<br />` at the front of `text`, in either case; zero when there is none
[[nodiscard]] std::size_t lineBreakTag(std::string_view text) noexcept {
    for (const std::string_view tag : {std::string_view{"<br>"}, std::string_view{"<br/>"}, std::string_view{"<br />"}}) {
        if (text.size() >= tag.size() && std::ranges::equal(slice(text, 0UZ, tag.size()), tag, [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; })) {
            return tag.size();
        }
    }
    return 0UZ;
}

[[nodiscard]] std::vector<InlineSpan> parseInlines(std::string_view text, Syntax syntax, int styleNesting = 0) {
    std::vector<InlineSpan> spans;
    std::size_t             plain = 0UZ;

    constexpr std::string_view kEscapable = "*_`$[]!\\";

    for (std::size_t index = 0UZ; index < text.size();) {
        const std::string_view rest = text.substr(index);
        if (rest.size() > 1UZ && rest.front() == '\\' && kEscapable.contains(rest[1UZ])) {
            appendText(spans, text.substr(plain, index - plain));
            appendText(spans, rest.substr(1UZ, 1UZ));
            index += 2UZ;
            plain = index;
            continue;
        }
        if (const std::size_t tag = lineBreakTag(rest); tag > 0UZ) {
            appendText(spans, text.substr(plain, index - plain));
            spans.push_back(InlineSpan{.kind = InlineKind::lineBreak, .text = {}, .target = {}});
            index += tag;
            plain = index;
            continue;
        }
        if (syntax == Syntax::slides && rest.starts_with('[') && !rest.starts_with("[^") && styleNesting < kMaxStyleNesting) {
            if (const StyledSpan styled = matchStyledSpan(rest); styled.consumed > 0UZ) {
                appendText(spans, text.substr(plain, index - plain));
                for (InlineSpan inner : parseInlines(styled.words, syntax, styleNesting + 1)) {
                    inner.font   = inner.font.empty() ? styled.font : inner.font;
                    inner.size   = inner.size.empty() ? styled.size : inner.size;
                    inner.colour = inner.colour.empty() ? styled.colour : inner.colour;
                    spans.push_back(std::move(inner));
                }
                index += styled.consumed;
                plain = index;
                continue;
            }
        }
        const bool  startsWord = index == 0UZ || std::isalnum(static_cast<unsigned char>(text[index - 1UZ])) == 0;
        const bool  isFootnote = syntax == Syntax::slides && rest.starts_with("[^");
        const Match match      = isFootnote                             ? matchFootnoteReference(rest)                           //
                                 : rest.starts_with("![")               ? matchReference(rest, true)                             //
                                 : rest.starts_with('[')                ? matchReference(rest, false)                            //
                                 : rest.starts_with("***")              ? matchEmphasis(rest, "***", InlineKind::strongEmphasis) //
                                 : rest.starts_with("**")               ? matchEmphasis(rest, "**", InlineKind::strong)          //
                                 : rest.starts_with('*')                ? matchEmphasis(rest, "*", InlineKind::emphasis)         //
                                 : rest.starts_with("__") && startsWord ? matchEmphasis(rest, "__", InlineKind::strong)          //
                                 : rest.starts_with('_') && startsWord  ? matchEmphasis(rest, "_", InlineKind::emphasis)         //
                                 : rest.starts_with('`')                ? matchDelimited(rest, "`", InlineKind::code)            //
                                 : rest.starts_with('$')                ? matchDelimited(rest, "$", InlineKind::math)            //
                                 : startsWord                           ? matchBareLink(rest)                                    //
                                                                        : Match{};
        // CommonMark 6.2: an underscore inside a word, as in `snake_case`, neither opens nor closes emphasis
        const bool endsInsideWord = rest.starts_with('_') && match.consumed < rest.size() && std::isalnum(static_cast<unsigned char>(rest[match.consumed])) != 0;
        if (match.consumed == 0UZ || endsInsideWord) {
            ++index;
            continue;
        }
        appendText(spans, text.substr(plain, index - plain));
        spans.push_back(match.span);
        index += match.consumed;
        plain = index;
    }
    appendText(spans, text.substr(plain));
    return spans;
}

/// splits a table row on unescaped pipes, dropping the optional outer ones; `\|` becomes a literal pipe in a cell
[[nodiscard]] std::vector<std::string> splitCells(std::string_view row) {
    row = trim(row);
    if (row.starts_with('|')) {
        row.remove_prefix(1UZ);
    }
    if (row.ends_with('|') && !row.ends_with("\\|")) {
        row.remove_suffix(1UZ);
    }

    std::vector<std::string> cells;
    std::string              current;
    for (std::size_t at = 0UZ; at < row.size(); ++at) {
        if (row[at] == '\\' && at + 1UZ < row.size() && row[at + 1UZ] == '|') {
            current.push_back('|');
            ++at;
        } else if (row[at] == '|') {
            cells.push_back(std::string{trim(current)});
            current.clear();
        } else {
            current.push_back(row[at]);
        }
    }
    cells.push_back(std::string{trim(current)});
    return cells;
}

/// `---`, `:--`, `--:` or `:-:` in every cell: the row that turns the line above it into a table header
[[nodiscard]] bool isDelimiterRow(std::string_view line) noexcept {
    if (!line.contains('-') || !line.contains('|')) {
        return false;
    }
    for (const std::string& cell : splitCells(line)) {
        std::string_view rest = cell;
        if (rest.starts_with(':')) {
            rest.remove_prefix(1UZ);
        }
        if (rest.ends_with(':')) {
            rest.remove_suffix(1UZ);
        }
        if (rest.empty() || rest.find_first_not_of('-') != std::string_view::npos) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] Alignment alignmentOf(std::string_view cell) noexcept {
    const bool left  = cell.starts_with(':');
    const bool right = cell.ends_with(':');
    return left && right ? Alignment::centre : right ? Alignment::right : Alignment::left;
}

struct ListMarker {
    bool             found   = false;
    bool             ordered = false;
    std::size_t      depth   = 0UZ;
    std::string_view content;
};

[[nodiscard]] ListMarker listMarkerOf(std::string_view line) noexcept {
    const std::size_t      indent = std::min(line.find_first_not_of(" \t"), line.size());
    const std::string_view body   = slice(line, indent);
    if (body.starts_with("- ") || body.starts_with("* ")) {
        return ListMarker{.found = true, .ordered = false, .depth = indent / 2UZ, .content = slice(body, 2UZ)};
    }
    const auto dot = body.find(". ");
    if (dot != std::string_view::npos && dot > 0UZ && slice(body, 0UZ, dot).find_first_not_of("0123456789") == std::string_view::npos) {
        return ListMarker{.found = true, .ordered = true, .depth = indent / 2UZ, .content = slice(body, dot + 2UZ)};
    }
    return {};
}

} // namespace

bool isConfigurationDirective(std::string_view name) noexcept {
    constexpr std::array<std::string_view, 13> kConfigurationDirectives{"layout", "regions", "place", "grid", "view", "video", "qr", "references", "gr4", "shader", "stage", "figure", "animate"};
    return std::ranges::contains(kConfigurationDirectives, name);
}

std::vector<std::string> parseNameList(std::string_view list) {
    std::vector<std::string> names;
    for (const auto part : list | std::views::split(',')) {
        const std::string_view entry{part};
        const auto             first = entry.find_first_not_of(" \t");
        if (first == std::string_view::npos) {
            continue;
        }
        const auto last = entry.find_last_not_of(" \t");
        names.emplace_back(entry.substr(first, last - first + 1UZ));
    }
    return names;
}

// a `figure` holding lines is the box of a region its slide names `figure`, written before `:::figure` numbered a
// picture; a figure's caption block holds none
bool isBox(const Block& block) noexcept { return block.kind == BlockKind::directive && (!isConfigurationDirective(block.info) || (block.info == "figure" && !block.lines.empty())); }

bool isLayoutSetting(std::string_view key) noexcept {
    constexpr std::array<std::string_view, 14> kSettings{"anchor", "transition", "region", "via", "camera", "grid", "duration", "advance", "rotate", "font", "size", "outline", "background", "overlay"};
    return std::ranges::contains(kSettings, key);
}

SchemeFiles schemeFilesOf(std::string_view value) noexcept {
    const std::size_t bar = value.find('|');
    if (bar == std::string_view::npos) {
        return {.light = trim(value), .dark = trim(value)};
    }
    return {.light = trim(slice(value, 0UZ, bar)), .dark = trim(slice(value, bar + 1UZ))};
}

std::optional<std::string_view> valueFor(std::span<const std::pair<std::string, std::string>> pairs, std::string_view key) noexcept {
    const auto entry = std::ranges::find(pairs, key, &std::pair<std::string, std::string>::first);
    return entry == pairs.end() ? std::nullopt : std::optional<std::string_view>{entry->second};
}

std::string_view Block::field(std::string_view name) const noexcept { return valueFor(fields, name).value_or(std::string_view{}); }

const Reveal* Document::revealOf(int step) const noexcept {
    const auto found = std::ranges::find(stepReveals, step, &StepReveal::step);
    if (found != stepReveals.end()) {
        return &found->reveal;
    }
    return step > 0 && !stepDefault.kind.empty() ? &stepDefault : nullptr;
}

float Document::delayBefore(int step) const noexcept {
    const auto found = std::ranges::find(stepDelays, step, &std::pair<int, float>::first);
    return found == stepDelays.end() ? -1.0f : found->second;
}

int Document::stepCount() const noexcept {
    int highest = lastStep;
    for (const Block& block : blocks) {
        highest = std::max(highest, block.step);
        for (const int lineStep : block.lineSteps) {
            highest = std::max(highest, lineStep);
        }
    }
    return highest + 1 < 1 ? 1 : highest + 1;
}

const Block* Document::withId(std::string_view id) const noexcept {
    const auto block = std::ranges::find(blocks, id, &Block::id);
    return block == blocks.end() ? nullptr : &*block;
}

const std::vector<InlineSpan>* Document::footnote(std::string_view label) const noexcept {
    const auto found = std::ranges::find(footnotes, label, &std::pair<std::string, std::vector<InlineSpan>>::first);
    return found == footnotes.end() ? nullptr : &found->second;
}
std::string slugOf(std::string_view heading) {
    std::string slug;
    slug.reserve(heading.size());
    for (const char c : heading) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
            slug.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else if (!slug.empty() && slug.back() != '-') {
            slug.push_back('-');
        }
    }
    while (!slug.empty() && slug.back() == '-') {
        slug.pop_back();
    }
    return slug;
}

std::string notesOf(const Document& document) {
    std::string notes;
    for (const Block& block : document.blocks) {
        if (block.kind != BlockKind::directive || block.info != kNotesDirective) {
            continue;
        }
        bool inParagraph = false;
        for (const std::string& line : block.lines) {
            const std::string_view text = trim(line);
            const bool             item = listMarkerOf(line).found;
            if (text.empty()) {
                if (inParagraph) {
                    notes.append("\n\n");
                }
                inParagraph = false;
                continue;
            }
            if (inParagraph && !item) {
                notes.append(" ").append(text);
                continue;
            }
            if (inParagraph) {
                notes.push_back('\n');
            }
            notes.append(item ? std::string_view{line}.substr(0UZ, line.find_last_not_of(" \t") + 1UZ) : text); // a nested item keeps its indent
            inParagraph = true;
        }
        if (inParagraph) {
            notes.push_back('\n');
        }
    }
    while (!notes.empty() && std::isspace(static_cast<unsigned char>(notes.back())) != 0) {
        notes.pop_back();
    }
    return notes;
}
Document boxDocumentOf(std::span<const std::string> lines, const Document& slide, int firstStep) {
    std::string prose;
    for (const std::string& line : lines) {
        prose += line;
        prose += '\n';
    }
    Document contents    = parseMarkdown(prose);
    contents.footnotes   = slide.footnotes;
    contents.stepDefault = slide.stepDefault;
    for (Block& block : contents.blocks) {
        block.step += firstStep;
        for (int& lineStep : block.lineSteps) {
            lineStep += firstStep;
        }
    }
    for (Document::StepReveal& reveal : contents.stepReveals) {
        reveal.step += firstStep;
    }
    for (auto& [step, unusedSeconds] : contents.stepDelays) {
        step += firstStep;
    }
    contents.lastStep += firstStep;
    return contents;
}

void applyMasters(Document& document, std::span<const std::pair<std::string, std::string>> masters) {
    const auto fileOf = [&](std::string_view name) -> std::optional<std::string> {
        if (const auto known = valueFor(masters, name)) {
            return std::string{*known};
        }
        return name.contains('.') || name.contains('/') ? std::optional{std::string{name}} : std::nullopt;
    };
    for (std::size_t index = 0UZ; index < document.blocks.size(); ++index) {
        const Block& heading = document.blocks[index];
        if (heading.kind != BlockKind::heading || heading.level != 1) {
            continue;
        }
        const std::string_view     wanted = heading.field("master");
        std::optional<std::string> file   = fileOf(wanted.empty() ? std::string_view{"default"} : wanted);
        if (wanted == "none") {
            file.reset();
        } else if (!file && !wanted.empty()) {
            document.warnings.push_back(std::format("slide {}: index.yml names no master `{}`; the default is used", heading.id, wanted));
            file = fileOf("default");
        }
        // the slide's own `:::layout`, if it has one before the next slide
        const auto next   = std::ranges::find_if(document.blocks.begin() + static_cast<std::ptrdiff_t>(index) + 1, document.blocks.end(), [](const Block& block) { return block.kind == BlockKind::heading && block.level == 1; });
        const auto layout = std::ranges::find_if(document.blocks.begin() + static_cast<std::ptrdiff_t>(index) + 1, next, [](const Block& block) { return block.kind == BlockKind::directive && block.info == "layout"; });
        if (layout != next && !layout->field("source").empty()) {
            if (!wanted.empty()) {
                document.warnings.push_back(std::format("slide {}: its `:::layout` names a `source:`, so `master={}` on its heading is ignored", heading.id, wanted));
            }
            continue;
        }
        if (!file) {
            continue;
        }
        if (layout != next) {
            layout->fields.emplace_back("source", std::move(*file));
            continue;
        }
        document.blocks.insert(document.blocks.begin() + static_cast<std::ptrdiff_t>(index) + 1, Block{.kind = BlockKind::directive, .step = heading.step, .info = "layout", .fields = {{"source", std::move(*file)}}});
    }
}

std::vector<Section> sectionsOf(const Document& document, int level) {
    std::vector<Section> sections;
    const auto           startsSection = [level](const Block& block) { return block.kind == BlockKind::heading && block.level <= level; };

    for (const Block& block : document.blocks) {
        if (sections.empty() || startsSection(block)) {
            sections.push_back(Section{.id = startsSection(block) ? block.id : std::string{}, .document = {}});
        }
        sections.back().document.blocks.push_back(block);
    }

    // every view carries all footnotes and the front matter, as a slide is drawn from its own section alone
    for (Section& section : sections) {
        section.document.footnotes   = document.footnotes;
        section.document.front       = document.front;
        section.document.stepDefault = document.stepDefault;
    }

    // steps are numbered across the whole document, so rebase each section's onto zero for its own (view, step) cursor
    for (std::size_t index = 0UZ; index < sections.size(); ++index) {
        Section&   section = sections[index];
        const auto lowest  = std::ranges::min_element(section.document.blocks, {}, &Block::step);
        if (lowest == section.document.blocks.end()) {
            continue;
        }
        const int base = lowest->step;
        // the next section's heading took the counter as it stood, so a step written after this section's last block
        // shows there; the sections after this one are still numbered across the document at this point
        const int ending          = index + 1UZ < sections.size() ? sections[index + 1UZ].document.blocks.front().step : document.lastStep;
        section.document.lastStep = ending - base;
        for (Block& block : section.document.blocks) {
            block.step -= base;
            for (int& lineStep : block.lineSteps) {
                lineStep -= base;
            }
        }
        const int last = base + section.document.stepCount();
        for (const auto& [number, seconds] : document.stepDelays) {
            if (number > base && number < last) {
                section.document.stepDelays.emplace_back(number - base, seconds);
            }
        }
        for (const Document::StepReveal& stepReveal : document.stepReveals) {
            if (stepReveal.step > base && stepReveal.step < last) {
                section.document.stepReveals.push_back(Document::StepReveal{.step = stepReveal.step - base, .reveal = stepReveal.reveal});
            }
        }
    }
    return sections;
}

void appendCitedLabels(const Block& block, std::vector<std::string>& labels) {
    const auto note = [&labels](const std::vector<InlineSpan>& spans) {
        for (const InlineSpan& span : spans) {
            if (span.kind == InlineKind::footnote && !std::ranges::contains(labels, span.target)) {
                labels.push_back(span.target);
            }
        }
    };
    note(block.spans);
    std::ranges::for_each(block.cells, note);
}

std::string citationMarks(std::vector<int> numbers) {
    std::ranges::sort(numbers);
    const auto [last, end] = std::ranges::unique(numbers);
    numbers.erase(last, end);
    std::string marks;
    for (std::size_t at = 0UZ; at < numbers.size();) {
        std::size_t run = at;
        while (numbers[at] > 0 && run + 1UZ < numbers.size() && numbers[run + 1UZ] == numbers[run] + 1) {
            ++run;
        }
        const bool range = run - at >= 2UZ;
        marks += marks.empty() ? "" : ",";
        if (numbers[at] <= 0) {
            marks += '?';
        } else {
            marks += range ? std::format("{}\u2013{}", numbers[at], numbers[run]) : std::to_string(numbers[at]);
        }
        at = range ? run + 1UZ : at + 1UZ;
    }
    return marks;
}

std::optional<CitationRange> citationRange(std::string_view written) {
    written = trim(written);
    if (written.empty()) {
        return CitationRange{};
    }
    const auto number = [](std::string_view digits) { return parseNumber<int>(digits).and_then([](int value) { return value >= 1 ? std::optional{value} : std::nullopt; }); };
    const auto dash   = written.find('-');
    const auto first  = number(trim(written.substr(0UZ, dash)));
    if (!first) {
        return std::nullopt;
    }
    if (dash == std::string_view::npos) {
        return CitationRange{.first = *first, .last = *first};
    }
    const std::string_view end = trim(written.substr(dash + 1UZ));
    if (end.empty()) {
        return CitationRange{.first = *first};
    }
    const auto last = number(end);
    if (!last || *last < *first) {
        return std::nullopt;
    }
    return CitationRange{.first = *first, .last = *last};
}

const Section* sectionListing(std::span<const Section> sections, int number) {
    const auto lists = [number](this const auto& self, const Document& document) -> bool {
        return std::ranges::any_of(document.blocks, [&](const Block& block) {
            if (block.kind != BlockKind::directive) {
                return false;
            }
            if (block.info == "references") {
                return citationRange(block.field("range")).value_or(CitationRange{}).contains(number);
            }
            return !block.lines.empty() && self(boxDocumentOf(block.lines, document));
        });
    };
    const auto found = std::ranges::find_if(sections, [&lists](const Section& section) { return lists(section.document); });
    return found == sections.end() ? nullptr : &*found;
}

std::vector<Figure> figuresOf(std::span<const Section> sections, bool numbered) {
    std::vector<Figure> figures;
    int                 number = 0;
    for (const Section& section : sections) {
        const auto collect = [&](this const auto& self, const Document& document) -> void {
            for (const Block& block : document.blocks | std::views::filter([](const Block& block) { return block.kind == BlockKind::directive; })) {
                if (block.info == "figure" && !isBox(block)) {
                    const bool counted = numbered && block.field("-").empty();
                    figures.push_back(Figure{.id = block.id, .caption = std::string{block.field("caption")}, .sectionId = section.id, .number = counted ? ++number : 0});
                } else if (!block.lines.empty()) {
                    self(boxDocumentOf(block.lines, document));
                }
            }
        };
        collect(section.document);
    }
    return figures;
}

Citations citationsOf(std::span<const Section> sections) {
    Citations  cited;
    const auto noteLinks = [&cited](const std::vector<InlineSpan>& spans) {
        for (const InlineSpan& span : spans) {
            if (span.kind == InlineKind::link && !span.target.starts_with('#') && !std::ranges::contains(cited.references, span.target, &std::pair<std::string, std::string>::second)) {
                cited.references.emplace_back(span.text, span.target);
            }
        }
    };
    const auto gather = [&](const Block& block) {
        appendCitedLabels(block, cited.footnotes);
        noteLinks(block.spans);
        std::ranges::for_each(block.cells, noteLinks);
    };
    for (const Section& section : sections) {
        for (const Block& block : section.document.blocks) {
            gather(block);
            if (isBox(block) && !block.lines.empty()) {
                std::ranges::for_each(boxDocumentOf(block.lines, section.document).blocks, gather);
            }
        }
    }
    return cited;
}

namespace {

/// reads and removes the front matter, only when the very first line is `---`
[[nodiscard]] FrontMatter frontMatterOf(std::string_view& source) {
    FrontMatter front;
    if (!source.starts_with("---")) {
        return front;
    }
    const auto firstBreak = source.find('\n');
    if (firstBreak == std::string_view::npos || trim(source.substr(0UZ, firstBreak)) != "---") {
        return front;
    }
    const auto closing = source.find("\n---", firstBreak);
    if (closing == std::string_view::npos) {
        return front; // an unclosed block is not front matter; the document keeps every line of itself
    }

    for (std::size_t at = firstBreak + 1UZ; at < closing;) {
        const auto       lineEnd = std::min(source.find('\n', at), closing);
        std::string_view line    = trim(source.substr(at, lineEnd - at));
        at                       = lineEnd + 1UZ;
        const auto colon         = line.find(':');
        if (line.empty() || line.starts_with('#') || colon == std::string_view::npos) {
            continue;
        }
        const std::string_view key   = trim(line.substr(0UZ, colon));
        std::string_view       value = trim(line.substr(colon + 1UZ));
        if (value.size() >= 2UZ && (value.front() == '"' || value.front() == '\'') && value.back() == value.front()) {
            value = value.substr(1UZ, value.size() - 2UZ);
        }
        if (key == "title") {
            front.title = value;
        } else if (key == "author") {
            front.author = value;
        } else if (key == "email") {
            front.email = value;
        } else if (key == "numbering") {
            front.numbering = value;
        }
    }

    const auto after = source.find('\n', closing + 1UZ);
    source           = after == std::string_view::npos ? std::string_view{} : source.substr(after + 1UZ);
    return front;
}

/// the run of backticks a fenced code block opens with, as CommonMark has it: three or more, else 0
[[nodiscard]] std::size_t fenceLength(std::string_view body) noexcept {
    const std::size_t run = std::min(body.find_first_not_of('`'), body.size());
    return run >= kCodeFence.size() ? run : 0UZ;
}

/// whether `body` closes a code block a fence of `opened` backticks began: a run at least as long, and nothing after
[[nodiscard]] bool closesFence(std::string_view body, std::size_t opened) noexcept {
    const std::size_t run = fenceLength(body);
    return run >= opened && trim(slice(body, run)).empty();
}

/// the lines without `%%` and `<!-- -->` comments, and which held nothing else; code keeps its own, the count stays
struct CommentFreeLines {
    std::vector<std::string> text;
    std::vector<bool>        onlyComment;
};

[[nodiscard]] CommentFreeLines withoutComments(std::string_view source, Syntax syntax) {
    CommentFreeLines result;
    std::size_t      codeFenceLength = 0UZ;
    bool             insideComment   = false;
    for (const auto lineRange : source | std::views::split('\n')) {
        std::string_view line{lineRange};
        if (line.ends_with('\r')) {
            line.remove_suffix(1UZ);
        }
        const bool insideFence = codeFenceLength > 0UZ;
        if (insideFence || (!insideComment && fenceLength(trim(line)) > 0UZ)) {
            if (!insideFence) {
                codeFenceLength = fenceLength(trim(line));
            } else if (closesFence(trim(line), codeFenceLength)) {
                codeFenceLength = 0UZ;
            }
            result.text.emplace_back(line);
            result.onlyComment.push_back(false);
            continue;
        }
        std::string kept;
        bool        hadComment = insideComment;
        for (std::size_t at = 0UZ; at < line.size();) {
            if (insideComment) {
                const std::size_t end = line.find("-->", at);
                at                    = end == std::string_view::npos ? line.size() : end + 3UZ;
                insideComment         = end == std::string_view::npos;
            } else if (line[at] == '`') { // inline code is text: its run of backticks closes it, comment markers or not
                const std::size_t run   = line.find_first_not_of('`', at) == std::string_view::npos ? line.size() - at : line.find_first_not_of('`', at) - at;
                const std::size_t close = line.find(line.substr(at, run), at + run);
                const std::size_t end   = close == std::string_view::npos ? at + run : close + run;
                kept.append(line.substr(at, end - at));
                at = end;
            } else if (line.substr(at).starts_with("<!--")) {
                insideComment = hadComment = true;
                at += 4UZ;
            } else if (syntax == Syntax::slides && line.substr(at).starts_with("%%")) {
                hadComment = true;
                break;
            } else {
                kept += line[at++];
            }
        }
        result.onlyComment.push_back(hadComment && trim(kept).empty());
        result.text.push_back(std::move(kept));
    }
    return result;
}

/// the `in=`, `from=` and `dur=` a `:::step` writes; a duration is a positive number of seconds, else the way's own decides
[[nodiscard]] Reveal writtenReveal(std::span<const std::pair<std::string, std::string>> options) {
    const std::optional<float> seconds  = parseSeconds(valueFor(options, "dur").value_or(std::string_view{}));
    const std::string_view     kind     = valueFor(options, "in").value_or(std::string_view{});
    const std::string_view     from     = valueFor(options, "from").value_or(std::string_view{});
    const bool                 positive = seconds && *seconds > 0.0f;
    return Reveal{.kind = std::string{kind}, .seconds = positive ? seconds : std::nullopt, .from = std::string{from}};
}

/// `:::figure {#fig:id}`: its lines flow as the slide's, and its closing fence leaves the caption block
struct OpenFigure {
    std::string                                      id;
    std::vector<std::pair<std::string, std::string>> options;
    int                                              step;
    int                                              openSteps;
    std::size_t                                      blocksFrom;
};

/// whether the slide being read, from its last `#` heading, names a region `name` in a `:::place`, `:::regions` or
/// `:::grid` key, or in a `:::layout`'s `grid: [(name, ...)]`
[[nodiscard]] bool slideNamesRegion(std::span<const Block> blocks, std::string_view name) {
    const auto inGrid = [name](std::string_view grid) {
        for (std::size_t at = grid.find(name); at != std::string_view::npos; at = grid.find(name, at + 1UZ)) {
            const auto bounded = [](char next) { return next == '(' || next == ')' || next == ',' || next == ' ' || next == '[' || next == ']'; };
            if ((at == 0UZ || bounded(grid[at - 1UZ])) && (at + name.size() == grid.size() || bounded(grid[at + name.size()]))) {
                return true;
            }
        }
        return false;
    };
    for (const Block& block : blocks | std::views::reverse) {
        if (block.kind == BlockKind::heading && block.level == 1) {
            return false;
        }
        if (block.kind != BlockKind::directive) {
            continue;
        }
        if ((block.info == "place" || block.info == "regions" || block.info == "grid") && std::ranges::contains(block.fields, name, [](const auto& field) { return std::string_view{field.first}; })) {
            return true;
        }
        if ((block.info == "layout" || block.info == "grid") && inGrid(block.field("grid"))) {
            return true;
        }
    }
    return false;
}

/// the caption a figure's closing fence leaves after its lines: its `caption:` line, taken out of the flow, else the
/// alternative text of its picture
[[nodiscard]] Block figureCaptionOf(std::vector<Block>& blocks, const OpenFigure& figure) {
    constexpr std::string_view kCaptionKey = "caption:";
    const auto                 isCaption   = [kCaptionKey](const Block& block) { return block.kind == BlockKind::paragraph && !block.spans.empty() && block.spans.front().kind == InlineKind::text && block.spans.front().text.starts_with(kCaptionKey); };
    const auto                 written     = std::ranges::find_if(blocks.begin() + static_cast<std::ptrdiff_t>(figure.blocksFrom), blocks.end(), isCaption);
    std::string                caption;
    if (written != blocks.end()) {
        for (const InlineSpan& span : written->spans) {
            caption += span.text;
        }
        caption = std::string{trim(std::string_view{caption}.substr(kCaptionKey.size()))};
        blocks.erase(written);
    } else {
        for (const Block& block : blocks | std::views::drop(figure.blocksFrom)) {
            if (const auto image = std::ranges::find(block.spans, InlineKind::image, &InlineSpan::kind); caption.empty() && image != block.spans.end()) {
                caption = image->text;
            }
        }
    }
    auto fields = figure.options;
    fields.emplace_back("caption", std::move(caption));
    return Block{.kind = BlockKind::directive, .step = figure.step, .id = figure.id, .info = "figure", .fields = std::move(fields)};
}

} // namespace

/// one pass over the deck's lines, each claimed by the first context that matches, in this order:
/// a comment-only line (skipped), the rest of a ```` ``` {area=…} ```` block, an open code fence (closed by one at least as long),
/// code inside a box (verbatim), Pandoc's pause, a `:::` fence (named: opens a box, step or stop; nameless: closes the innermost),
/// a box's lines (verbatim, for `boxDocumentOf`), a configuring directive's `key: value` fields, a `$$` formula,
/// then footnote, rule, heading, list item, table, paragraph; `step` only grows
Document parseMarkdown(std::string_view source, LineBreaks lineBreaks, Syntax syntax) {
    const bool slides = syntax == Syntax::slides;
    Document   document;
    document.front                      = slides ? frontMatterOf(source) : FrontMatter{};
    int                       step      = 0;
    int                       openSteps = 0;
    std::optional<OpenFigure> openFigure;
    std::size_t               codeFenceLength  = 0UZ; // non-zero inside a fenced code or plot block
    std::size_t               areaFenceLength  = 0UZ;
    int                       sectionStartStep = 0;
    // `:::step {with}` joins the step before: blocks up to the next step arrive with it, each by its own `in=`
    std::optional<std::size_t> withFrom;
    Reveal                     withReveal;
    const auto                 closeWith = [&] {
        if (withFrom) {
            for (Block& joined : document.blocks | std::views::drop(*withFrom)) {
                joined.reveal = withReveal;
            }
            withFrom.reset();
        }
    };
    bool        insideFormula      = false;
    bool        insideDirective    = false;
    std::size_t boxCodeFenceLength = 0UZ; // non-zero inside a code fence within a box
    std::size_t nestedFenceDepth   = 0UZ;
    std::size_t openDirectiveIndex = 0UZ;
    std::string paragraph;

    // a region's `:::figure` box is one before its first line arrives
    const auto insideBox = [&] { return insideDirective && !document.blocks.empty() && (isBox(document.blocks.back()) || document.blocks.back().info == "figure"); };

    const auto flushParagraph = [&] {
        const std::string_view body = trim(paragraph);
        if (!body.empty()) {
            const auto [text, anchor] = slides ? withoutAnchor(body) : std::pair{body, std::string_view{}};
            document.blocks.push_back(Block{.kind = BlockKind::paragraph, .step = step, .id = std::string{anchor}, .spans = parseInlines(text, syntax)});
        }
        paragraph.clear();
    };

    // materialised rather than streamed: a GFM table is recognised only by the line that follows its header
    const CommentFreeLines              uncommented = withoutComments(source, syntax);
    const std::vector<std::string_view> lines(uncommented.text.begin(), uncommented.text.end());

    for (std::size_t index = 0UZ; index < lines.size(); ++index) {
        if (uncommented.onlyComment[index]) {
            continue; // a note to the author, which neither ends a paragraph nor starts one
        }
        const std::string_view line = lines[index];
        const std::string_view body = trim(line);
        if (areaFenceLength > 0UZ) {
            document.blocks.back().lines.emplace_back(line);
            areaFenceLength = closesFence(body, areaFenceLength) ? 0UZ : areaFenceLength;
            continue;
        }
        if (codeFenceLength > 0UZ) {
            Block& code = document.blocks.back();
            if (closesFence(body, codeFenceLength)) {
                codeFenceLength = 0UZ;
            } else if (const std::optional<int> marked = codeStepMarker(body); slides && marked.has_value() && code.kind == BlockKind::codeBlock) {
                // `// @step` and its kin start the lines a further reveal step shows; the marker itself is not code
                step = *marked > 0 ? std::max(step + 1, sectionStartStep + *marked) : step + 1;
                code.lineSteps.resize(code.lines.size(), code.step);
            } else {
                code.lines.emplace_back(line);
                if (!code.lineSteps.empty() || step != code.step) {
                    code.lineSteps.resize(code.lines.size() - 1UZ, code.step);
                    code.lineSteps.push_back(step);
                }
            }
            continue;
        }

        // a code block inside a box is the box's verbatim, so a `:::` it quotes opens and closes nothing
        if (insideBox() && (boxCodeFenceLength > 0UZ || fenceLength(body) > 0UZ)) {
            if (boxCodeFenceLength == 0UZ) {
                boxCodeFenceLength = fenceLength(body);
            } else if (closesFence(body, boxCodeFenceLength)) {
                boxCodeFenceLength = 0UZ;
            }
            document.blocks.back().lines.emplace_back(line);
            continue;
        }

        // Pandoc's slide pause (three spaced dots) equals a bare `:::step`; inside a box it belongs to the box
        if (slides && body == kPause && !insideDirective) {
            flushParagraph();
            closeWith();
            ++step;
            continue;
        }

        if (slides && body.starts_with(kDirectiveFence)) {
            flushParagraph();
            // Pandoc: three or more colons fence; a nameless one closes the innermost box, so `::::` around `:::` nests
            std::string_view name = trim(body.substr(std::min(body.find_first_not_of(':'), body.size())));
            name                  = trim(name.substr(0UZ, name.find_last_not_of(':') + 1UZ)); // `::: Warning ::::::`, as Pandoc allows

            // a fence inside a content box belongs to that box, whose lines are parsed again on their own
            if (insideBox()) {
                if (name.empty() && nestedFenceDepth == 0UZ) {
                    insideDirective = false;
                    continue;
                }
                if (name.empty()) {
                    --nestedFenceDepth;
                } else {
                    ++nestedFenceDepth;
                }
                document.blocks.back().lines.emplace_back(line);
                continue;
            }

            // the braces say how the box behaves and are no part of its name
            const auto brace   = name.find('{');
            const auto options = brace == std::string_view::npos ? std::vector<std::pair<std::string, std::string>>{} : fenceOptionsOf(name.substr(brace));
            if (brace != std::string_view::npos) {
                name = trim(name.substr(0UZ, brace));
            }
            // `:::references 13-`: the citations this slide lists of a list split across slides
            std::string_view range = {};
            if (name.starts_with("references ")) {
                range = trim(name.substr(std::string_view{"references"}.size()));
                name  = name.substr(0UZ, std::string_view{"references"}.size());
                if (!citationRange(range)) {
                    document.warnings.push_back(std::format("line {}: `:::references {}` lists no range of citations: write `1-12`, `13-` or `5`", index + 1UZ, range));
                }
            }
            if (name.empty() && !insideDirective && openFigure && openFigure->openSteps == openSteps) {
                flushParagraph();
                document.blocks.push_back(figureCaptionOf(document.blocks, *openFigure));
                openFigure.reset();
                continue;
            }
            // a slide naming a region `figure` keeps its box, as written before `:::figure` numbered pictures
            const bool figureRegion = name == "figure" && slideNamesRegion(document.blocks, name);
            if (figureRegion) {
                document.warnings.push_back(std::format("line {}: `:::figure` fills the region `figure` this slide names; `:::figure` now numbers a picture, so name the region otherwise, e.g. `picture`", index + 1UZ));
            }
            if (name == "figure" && !figureRegion) {
                flushParagraph();
                if (openFigure) {
                    document.warnings.push_back(std::format("line {}: a `:::figure` inside another, which takes it in", index + 1UZ));
                    continue;
                }
                auto        figureOptions = options;
                const auto  anchor        = std::ranges::find_if(figureOptions, [](const auto& option) { return option.first.starts_with('#'); });
                std::string id            = anchor == figureOptions.end() ? std::string{} : anchor->first.substr(1UZ);
                if (anchor != figureOptions.end()) {
                    figureOptions.erase(anchor);
                }
                openFigure = OpenFigure{.id = std::move(id), .options = std::move(figureOptions), .step = step, .openSteps = openSteps, .blocksFrom = document.blocks.size()};
                continue;
            }
            if (name.empty()) {
                if (!insideDirective && openSteps == 0) {
                    document.warnings.push_back(std::format("line {}: a `{}` that closes nothing", index + 1UZ, body));
                }
                insideDirective = false;
                if (openSteps > 0) {
                    --openSteps;
                }
                continue;
            }
            if (name == "step") {
                closeWith();
                ++openSteps;
                if (valueFor(options, "with") && step > sectionStartStep) {
                    withFrom   = document.blocks.size();
                    withReveal = writtenReveal(options);
                    if (valueFor(options, "after")) {
                        document.warnings.push_back(std::format("line {}: a step `with` the one before has no `after=` of its own", index + 1UZ));
                    }
                    continue;
                }
                ++step;
                if (const auto after = valueFor(options, "after")) {
                    if (const std::optional<float> seconds = parseSeconds(*after); seconds) {
                        document.stepDelays.emplace_back(step, *seconds);
                    }
                }
                if (valueFor(options, "in")) {
                    document.stepReveals.push_back(Document::StepReveal{.step = step, .reveal = writtenReveal(options)});
                }
                continue;
            }
            if (name == "stop") {
                ++step; // a camera stop is a reveal step that also carries the words shown while it is current
            }
            insideDirective  = true;
            nestedFenceDepth = 0UZ;
            // a content box keeps its options as fields; a configuring directive keeps none, its keys name areas
            const bool box = !isConfigurationDirective(name) || figureRegion;
            if (!box && !options.empty()) {
                document.warnings.push_back(std::format("line {}: `:::{}` takes its settings as `key: value` lines, so the braces are ignored", index + 1UZ, name));
            }
            std::string id     = {};
            auto        fields = box ? options : std::vector<std::pair<std::string, std::string>>{};
            if (const auto anchor = std::ranges::find_if(fields, [](const auto& option) { return option.first.starts_with('#'); }); anchor != fields.end()) {
                id = anchor->first.substr(1UZ); // Pandoc's `{#id}` names the box rather than setting an option
                fields.erase(anchor);
            }
            if (!range.empty()) {
                fields.emplace_back("range", range);
            }
            document.blocks.push_back(Block{.kind = BlockKind::directive, .step = step, .id = std::move(id), .info = std::string{name}, .fields = std::move(fields)});
            openDirectiveIndex = document.blocks.size() - 1UZ;
            continue;
        }

        // content boxes and `:::notes` keep their lines as written: a sentence with a colon is a sentence
        if (insideBox()) {
            document.blocks.back().lines.emplace_back(line);
            continue;
        }

        // only while the fence is open: prose after it often contains a colon, and that is not a field
        if (insideDirective && !document.blocks.empty() && document.blocks.back().kind == BlockKind::directive && body.contains(':')) {
            const auto colon  = body.find(':');
            Block&     region = document.blocks.back();
            const auto key    = trim(body.substr(0UZ, colon));
            const auto value  = trim(body.substr(colon + 1UZ));
            region.fields.emplace_back(std::string{key}, std::string{value});
            if (key == "id") {
                region.id = std::string{value};
            }
            continue;
        }
        // an animation is lines of `key: value` only: a line without a colon is a slip, not words for the slide
        if (insideDirective && !body.empty() && !body.starts_with('#') && !document.blocks.empty() && document.blocks.back().kind == BlockKind::directive && document.blocks.back().info == "animate") {
            document.warnings.push_back(std::format("line {}: `:::animate` reads `key: value` lines; '{}' has no colon and is left out", index + 1UZ, body));
            continue;
        }

        if (insideFormula) {
            if (body.starts_with(kMathFence)) {
                insideFormula = false;
            } else {
                document.blocks.back().lines.emplace_back(line);
            }
            continue;
        }

        if (body.starts_with(kMathFence)) {
            flushParagraph();
            Block formula{.kind = BlockKind::formula, .step = step};
            if (const std::string_view inner = trim(body.substr(kMathFence.size())); inner.ends_with(kMathFence) && inner.size() >= kMathFence.size()) {
                formula.lines.emplace_back(trim(inner.substr(0UZ, inner.size() - kMathFence.size())));
            } else {
                if (!inner.empty()) {
                    formula.lines.emplace_back(inner);
                }
                insideFormula = true;
            }
            document.blocks.push_back(std::move(formula));
            continue;
        }

        if (const std::size_t fence = fenceLength(body); fence > 0UZ) {
            flushParagraph();
            codeFenceLength = fence;
            // takes the braces a `:::` fence takes, so `cpp {striped}` still highlights as cpp
            std::string_view language = trim(body.substr(fence));
            const auto       brace    = language.find('{');
            const auto       options  = brace == std::string_view::npos ? std::vector<std::pair<std::string, std::string>>{} : fenceOptionsOf(language.substr(brace));
            if (brace != std::string_view::npos) {
                language = trim(language.substr(0UZ, brace));
            }
            // ```cpp {area=left size=75%} is the box `:::left {size=75%}` holding that code block, written once
            if (const auto area = std::ranges::find(options, "area", &std::pair<std::string, std::string>::first); slides && area != options.end() && !area->second.empty()) {
                codeFenceLength    = 0UZ;
                areaFenceLength    = fence;
                auto        fields = options;
                std::string opening{line};
                const auto  token = opening.find(std::format("area={}", area->second));
                opening.erase(token, token == std::string::npos ? 0UZ : std::format("area={}", area->second).size());
                fields.erase(fields.begin() + (area - options.begin()));
                document.blocks.push_back(Block{.kind = BlockKind::directive, .step = step, .info = area->second, .lines = {std::move(opening)}, .fields = std::move(fields)});
                continue;
            }
            const std::string info{language};
            document.blocks.push_back(Block{.kind = slides && info == "plot" ? BlockKind::plot : BlockKind::codeBlock, .step = step, .info = info, .fields = options});
            continue;
        }

        // `[^label]: text` defines a footnote or citation and never draws in place
        if (slides && body.starts_with("[^")) {
            if (const auto close = body.find("]:"); close != std::string_view::npos && close > 2UZ) {
                flushParagraph();
                document.footnotes.emplace_back(std::string{body.substr(2UZ, close - 2UZ)}, parseInlines(trim(body.substr(close + 2UZ)), syntax));
                continue;
            }
        }

        if (body.empty()) {
            flushParagraph();
            continue;
        }
        if (isRule(body)) {
            flushParagraph();
            document.blocks.push_back(Block{.kind = BlockKind::rule, .step = step});
            continue;
        }
        // CommonMark 4.2: one to six hashes, then a blank or the line's end; `#42` is a paragraph
        const std::size_t hashes      = std::min(body.find_first_not_of('#'), body.size());
        const bool        hashesEnded = hashes == body.size() || body[hashes] == ' ' || body[hashes] == '\t';
        if (hashes >= 1UZ && hashes <= kMaxHeading && hashesEnded) {
            flushParagraph();
            const std::string_view title = trim(body.substr(hashes));
            auto [text, anchor, fields]  = slides ? headingOptionsOf(title) : HeadingOptions{.text = title, .anchor = {}, .fields = {}};
            if (hashes == 1UZ) {
                closeWith(); // a slide's blocks never arrive with the last step of the slide before
                sectionStartStep = step;
            }
            document.blocks.push_back(Block{.kind = BlockKind::heading, .level = static_cast<int>(hashes), .step = step, .id = anchor.empty() ? slugOf(text) : std::string{anchor}, .spans = parseInlines(text, syntax), .fields = std::move(fields)});
            continue;
        }
        if (const ListMarker marker = listMarkerOf(line); marker.found) {
            flushParagraph();
            const auto [text, anchor] = slides ? withoutAnchor(trim(marker.content)) : std::pair{trim(marker.content), std::string_view{}};
            document.blocks.push_back(Block{.kind = BlockKind::listItem, .level = static_cast<int>(marker.depth), .ordered = marker.ordered, .step = step, .id = std::string{anchor}, .spans = parseInlines(text, syntax)});
            continue;
        }

        if (body.contains('|') && index + 1UZ < lines.size() && isDelimiterRow(trim(lines[index + 1UZ]))) {
            const std::vector<std::string> header     = splitCells(body);
            const std::vector<std::string> delimiters = splitCells(trim(lines[index + 1UZ]));
            if (header.size() == delimiters.size()) { // GFM: a delimiter row of a different width is not a table
                flushParagraph();
                Block table{.kind = BlockKind::table, .step = step};
                for (const std::string& delimiter : delimiters) {
                    table.columns.push_back(alignmentOf(delimiter));
                }
                const auto appendRow = [&table, syntax](const std::vector<std::string>& row) {
                    // a short row is padded and anything past the header is dropped, so the table stays rectangular
                    for (std::size_t column = 0UZ; column < table.columns.size(); ++column) {
                        table.cells.push_back(column < row.size() ? parseInlines(row[column], syntax) : std::vector<InlineSpan>{});
                    }
                };
                appendRow(header);
                ++index;
                while (index + 1UZ < lines.size()) {
                    const std::string_view next = trim(lines[index + 1UZ]);
                    if (next.empty() || !next.contains('|')) {
                        break;
                    }
                    appendRow(splitCells(next));
                    ++index;
                }
                document.blocks.push_back(std::move(table));
                continue;
            }
        }
        if (!paragraph.empty()) {
            paragraph.push_back(lineBreaks == LineBreaks::asWritten ? '\n' : ' ');
        }
        paragraph.append(body);
    }
    flushParagraph();
    closeWith();
    if (insideDirective && openDirectiveIndex < document.blocks.size()) {
        document.blocks[openDirectiveIndex].closed = false;
    }
    if (openFigure) { // its picture shows with its caption, and the author learns of the missing fence
        document.warnings.push_back(std::format("a `:::figure {{#{}}}` whose `:::` never came", openFigure->id));
        document.blocks.push_back(figureCaptionOf(document.blocks, *openFigure));
    }
    document.lastStep = step;
    return document;
}

} // namespace opendigitizer::markdown
