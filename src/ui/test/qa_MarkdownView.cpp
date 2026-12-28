#include "ImGuiTestApp.hpp"

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include "../components/MarkdownView.hpp"

#include <boost/ut.hpp>
#include <gnuradio-4.0/meta/utils.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace gr::od;
using namespace boost;

namespace {

constexpr float kTextSize  = 20.f;
constexpr float kWrapWidth = 300.f;

[[nodiscard]] gr::Tensor<std::uint8_t> bytesOf(std::string_view text) {
    gr::Tensor<std::uint8_t> bytes(gr::extents_from, {text.size()});
    std::ranges::copy(text, reinterpret_cast<char*>(bytes.data()));
    return bytes;
}

const std::map<std::string, std::string, std::less<>> kSources{
    {"one line", "a short line"},
    {"two lines", "a line just too long for three hundred pixels"},
    {"two paragraphs", "first\n\nsecond"},
    {"fraction", "half is $\\frac{1}{2}$"},
    {"broken formula", "broken $\\begin{matrix}$"},
    {"picture", "![box](box)"},
    {"missing picture", "![no such picture](absent)"},
    {"embedded svg", "![logo](assets/opencmw/logo_b.svg)"},
    {"embedded png", "![logo](assets/fair-logo/FAIR_Logo_rgb_72dpi.png)"},
    {"oversized png", "![too big](huge)"},
};

// a refused formula shows its source, in glyphs those of the same characters written as text
const std::map<std::string, std::string, std::less<>> kRefusedFormulas{
    {"inline", "broken $\\begin{matrix}$"},
    {"inline, as text", "broken \\$\\\\begin{matrix}\\$"},
    {"display", "$$\n\\begin{matrix}\n$$"},
    {"display, as text", "\\$\\$\\\\begin{matrix}\\$\\$"},
};

// beside a word, a picture's and a formula's baseline is the word's at any framebuffer scale
const std::map<std::string, std::string, std::less<>> kBesideAWord{
    {"picture", "box ![box](box)"},
    {"formula", "x $\\frac{1}{2}$"},
};

using Glyph = std::array<float, 4UZ>; // a drawn glyph's top-left corner from the text's origin, then its atlas position

[[nodiscard]] gr::Tensor<std::uint8_t> pngHeaderOf(std::uint32_t side) {
    std::array<std::uint8_t, 33UZ> header{0x89U, 'P', 'N', 'G', 0x0DU, 0x0AU, 0x1AU, 0x0AU, 0U, 0U, 0U, 13U, 'I', 'H', 'D', 'R'}; // ISO/IEC 15948: signature, IHDR length and type
    for (const std::size_t at : {16UZ, 20UZ}) {                                                                                   // width, then height, big-endian
        for (std::size_t byte = 0UZ; byte < 4UZ; ++byte) {
            header[at + byte] = static_cast<std::uint8_t>(side >> (8U * (3U - byte)));
        }
    }
    header[24UZ] = 8U; // bits per channel
    header[25UZ] = 6U; // RGBA
    gr::Tensor<std::uint8_t> bytes(gr::extents_from, {header.size()});
    std::ranges::copy(header, bytes.data());
    return bytes;
}

struct Heights {
    std::map<std::string, float, std::less<>>              drawn;
    std::optional<ImVec2>                                  unwrapped; // "two lines" drawn without wrapping
    std::map<std::string, std::vector<Glyph>, std::less<>> glyphs;    // of kRefusedFormulas
    std::map<std::string, float, std::less<>>              atScaleOne;
    std::map<std::string, float, std::less<>>              atScaleTwo;
};

} // namespace

struct TestApp : public test::ImGuiTestApp {
    using test::ImGuiTestApp::ImGuiTestApp;

    void registerTests() override {
        ImGuiTest* t = IM_REGISTER_TEST(engine(), "markdown_view", "lays out Markdown");
        t->SetVarsDataType<Heights>();

        t->GuiFunc = [](ImGuiTestContext* ctx) {
            imw::Window            window("Test Window", nullptr, ImGuiWindowFlags_NoSavedSettings);
            imw::FontWithSize      font(nullptr, kTextSize);
            const gr::property_map resources{{"box", bytesOf(R"(<svg xmlns="http://www.w3.org/2000/svg" width="40" height="60"><rect width="40" height="60"/></svg>)")}, {"huge", pngHeaderOf(5000U)}};
            auto&                  heights = ctx->GetVars<Heights>();
            MarkdownWords          words;
            const auto             drawn = [&words](const std::shared_ptr<const PreparedMarkdown>& prepared, bool wraps = true) {
                ImGui::PushID(static_cast<int>(ImGui::GetCursorScreenPos().y)); // one item each
                const ImVec2 extent = drawMarkdown(prepared, kWrapWidth, wraps, words);
                ImGui::PopID();
                return extent;
            };
            for (const auto& [name, source] : kSources) {
                heights.drawn[name] = drawn(prepareMarkdown(source, resources, kTextSize, IM_COL32_WHITE)).y;
            }
            heights.unwrapped = drawn(prepareMarkdown(kSources.at("two lines"), resources, kTextSize, IM_COL32_WHITE), false);

            for (const auto& [name, source] : kRefusedFormulas) {
                ImDrawList&        drawList    = *ImGui::GetWindowDrawList();
                const int          firstVertex = drawList.VtxBuffer.Size;
                const ImVec2       origin      = ImGui::GetCursorScreenPos();
                std::vector<Glyph> glyphs;
                std::ignore = drawn(prepareMarkdown(source, resources, kTextSize, IM_COL32_WHITE));
                for (int vertex = firstVertex; vertex < drawList.VtxBuffer.Size; vertex += 4) { // ImFont::RenderText: four vertices a glyph, its top-left first
                    const ImDrawVert& corner = drawList.VtxBuffer[vertex];
                    glyphs.push_back(Glyph{corner.pos.x - origin.x, corner.pos.y - origin.y, corner.uv.x, corner.uv.y});
                }
                heights.glyphs[name] = std::move(glyphs);
            }

            ImGuiIO&     io               = ImGui::GetIO();
            const ImVec2 framebufferScale = io.DisplayFramebufferScale;
            const auto   heightAtScale    = [&](std::string_view source, float scale) {
                io.DisplayFramebufferScale = ImVec2{scale, scale};
                const float height         = drawn(prepareMarkdown(source, resources, kTextSize, IM_COL32_WHITE)).y;
                io.DisplayFramebufferScale = framebufferScale;
                return height;
            };
            for (const auto& [name, source] : kBesideAWord) {
                heights.atScaleOne[name] = heightAtScale(source, 1.f);
                heights.atScaleTwo[name] = heightAtScale(source, 2.f);
            }
        };

        t->TestFunc = [](ImGuiTestContext* ctx) {
            const auto& heights = ctx->GetVars<Heights>().drawn;
            test::waitUntil(ctx, "a frame drew every source", [&heights] { return heights.size() == kSources.size(); });
            const ImVec2 unwrapped = ctx->GetVars<Heights>().unwrapped.value_or(ImVec2{});
            const float  line      = heights.at("one line");

            ut::test("a line is as tall as the text size, ImGui's line height")                                                 = [&] { ut::expect(ut::approx(line, kTextSize, 0.5f)); };
            ut::test("words past the wrap width break onto a second line")                                                      = [&] { ut::expect(ut::approx(heights.at("two lines"), 2.f * line, 0.5f)); };
            ut::test("unwrapped, those words stay on one line, wider than the wrap width")                                      = [&] { ut::expect(ut::approx(unwrapped.y, line, 0.5f) && ut::gt(unwrapped.x, kWrapWidth)); };
            ut::test("paragraphs are a gap of 0.4 lines apart")                                                                 = [&] { ut::expect(ut::approx(heights.at("two paragraphs"), 2.4f * line, 0.5f)); };
            ut::test("a fraction stacks, so its line grows past the text size")                                                 = [&] { ut::expect(ut::gt(heights.at("fraction"), 1.3f * line)); };
            ut::test("a formula MicroTeX refuses shows its source on one line")                                                 = [&] { ut::expect(ut::approx(heights.at("broken formula"), line, 0.5f)); };
            ut::test("a picture sits on the baseline, its 60 px above it")                                                      = [&] { ut::expect(ut::approx(heights.at("picture"), 60.f, 0.5f)); };
            ut::test("a picture without its resource shows its alternative text")                                               = [&] { ut::expect(ut::approx(heights.at("missing picture"), line, 0.5f)); };
            ut::test("an SVG among the embedded assets, 352.38 x 94.66 px, shrinks to the wrap width keeping its aspect ratio") = [&] { ut::expect(ut::approx(heights.at("embedded svg"), kWrapWidth * 94.66f / 352.38f, 0.5f)); };
            ut::test("a PNG among the embedded assets draws at its 100 px height")                                              = [&] { ut::expect(ut::approx(heights.at("embedded png"), 100.f, 0.5f)); };
            ut::test("a PNG of more than 4096 px on a side is left out undecoded, so its alternative text shows")               = [&] { ut::expect(ut::approx(heights.at("oversized png"), line, 0.5f)); };

            ctx->Yield(3); // the font atlas holds every glyph, so their atlas positions stay
            const auto& glyphs = ctx->GetVars<Heights>().glyphs;
            for (const std::string_view style : {"inline", "display"}) {
                ut::test(std::format("a refused {} formula draws its source, glyph for glyph", style)) = [&] {
                    const std::vector<Glyph>& drawn  = glyphs.at(std::string(style));
                    const std::vector<Glyph>& asText = glyphs.at(std::format("{}, as text", style));
                    ut::expect(ut::eq(drawn.size(), asText.size()) && ut::gt(drawn.size(), 15UZ)) << "longer than a string keeps in place";
                    ut::expect(drawn == asText);
                };
            }
            for (const auto& [name, source] : kBesideAWord) {
                ut::test(std::format("a {} beside a word keeps the line's height at framebuffer scale 2", name)) = [&] {
                    const auto&     heightsAtScale  = ctx->GetVars<Heights>();
                    constexpr float kFormulaMargins = 2.f; // two framebuffer pixels above and below a formula: half as tall at scale 2
                    ut::expect(ut::approx(heightsAtScale.atScaleTwo.at(name), heightsAtScale.atScaleOne.at(name), kFormulaMargins + 0.5f)) << source;
                };
            }

            ut::test("in the dark style a picture among the embedded assets is its _dark variant") = [] {
                const auto pictureIn = [](gr::od::theme::Mode mode, std::string_view name) {
                    const gr::on_scope_exit restore{[previous = LookAndFeel::instance().themeMode] { LookAndFeel::mutableInstance().themeMode = previous; }};
                    LookAndFeel::mutableInstance().themeMode = mode;
                    return prepareMarkdown(std::format("![logo]({})", name), {}, kTextSize, IM_COL32_WHITE)->pictures.at(std::string(name))->rgba;
                };
                const std::string_view logo = "assets/fair-logo/FAIR_Logo_rgb_72dpi.png";
                ut::expect(pictureIn(gr::od::theme::Mode::Dark, logo) == pictureIn(gr::od::theme::Mode::Light, "assets/fair-logo/FAIR_Logo_rgb_72dpi_dark.png"));
                ut::expect(pictureIn(gr::od::theme::Mode::Dark, logo) != pictureIn(gr::od::theme::Mode::Light, logo));
            };

            ut::test("resized, a document keeps its decoded pictures and sets its formulas at the new size") = [] {
                const std::string logo     = "assets/fair-logo/FAIR_Logo_rgb_72dpi.png";
                const std::string half     = "$\\frac{1}{2}";
                const auto        prepared = prepareMarkdown(std::format("![logo]({}) {}$", logo, half), {}, kTextSize, IM_COL32_WHITE);
                const auto        resized  = resizedMarkdown(prepared, 2.f * kTextSize);
                ut::expect(ut::eq(resized->textSize, 2.f * kTextSize));
                ut::expect(resized->pictures.at(logo) == prepared->pictures.at(logo)) << "the same decoded picture";
                ut::expect(ut::gt(resized->formulas.at(half).height, prepared->formulas.at(half).height * 3U / 2U)) << "the formula set at twice the size";
            };

            ut::test("a GR4 block description reads as Markdown: its @brief line and other tags bold, its @code block fenced") = [] {
                struct Row {
                    std::string_view description;
                    std::string_view markdown;
                };
                const std::array kRows{Row{"@brief adds two streams\n\nper sample", "**adds two streams**\n\n\nper sample\n"}, Row{"plain text", "plain text\n"},                                             //
                    Row{"<pre>\n@code\n  in ━╢ x\n@endcode\n</pre>", "```\n  in ━╢ x\n```\n"}, Row{"text\n@see DataSetSink<T>.\n@brief not first", "text\n**@see** DataSetSink<T>.\n**@brief** not first\n"}, //
                    Row{"\n@brief after a blank line", "\n**after a blank line**\n\n"}, Row{"@brief cuts it into `n` samples, `m` each.", "**cuts it into** `n` **samples,** `m` **each.**\n\n"}, Row{"@brief `n` `m`", "`n` `m`\n\n"}};
                for (const Row& row : kRows) {
                    ut::expect(ut::eq(markdownOfBlockDescription(row.description), std::string(row.markdown))) << row.description;
                }
            };

            ut::test("a Markdown pane is stale on another text, resources or ink, not on another size") = [] {
                MarkdownPane pane;
                ut::expect(pane.isStale("a", 1.0, IM_COL32_WHITE)) << "nothing prepared yet";
                pane.prepare("a", {}, 1.0, kTextSize, IM_COL32_WHITE);
                ut::expect(!pane.isStale("a", 1.0, IM_COL32_WHITE));
                ut::expect(pane.isStale("b", 1.0, IM_COL32_WHITE) and pane.isStale("a", 2.0, IM_COL32_WHITE) and pane.isStale("a", 1.0, IM_COL32_BLACK));
                std::ignore = pane.draw(2.f * kTextSize, kWrapWidth);
                ut::expect(ut::eq(pane.prepared->textSize, 2.f * kTextSize) and !pane.isStale("a", 1.0, IM_COL32_WHITE)) << "drawn at another size, still current";
            };

            ut::test("a source past 32 KiB is read up to there, not into a UTF-8 sequence, and the author told") = [] {
                constexpr std::size_t kCap     = 32UZ << 10U;
                const auto            prepared = prepareMarkdown(std::string(kCap - 1UZ, 'a') + "\u00e9 and more", {}, kTextSize, IM_COL32_WHITE);
                ut::expect(ut::eq(prepared->document.blocks.size(), 1UZ)) << ut::fatal;
                ut::expect(ut::eq(prepared->document.blocks.front().spans.front().text, std::string(kCap - 1UZ, 'a'))) << "the two-byte \u00e9 straddling the end is left out whole";
                ut::expect(prepared->notice.contains(std::to_string(kCap - 1UZ))) << prepared->notice;
                MarkdownWords words;
                std::ignore = drawMarkdown(prepared, kWrapWidth, true, words);
                ut::expect(!words.placed.empty() and words.placed.back().text == std::format("{}\n", kCap - 1UZ)) << "the notice is the last line drawn, its last word the bytes shown";
                ut::expect(prepareMarkdown(std::string(kCap, 'a'), {}, kTextSize, IM_COL32_WHITE)->notice.empty()) << "a source of exactly 32 KiB is read whole";
            };

            ut::test("an SVG picture that names a file is refused before lunasvg opens that file") = [] {
                const std::string pipe = (std::filesystem::temp_directory_path() / std::format("qa_MarkdownView_{}", ::getpid())).string();
                ut::expect(::mkfifo(pipe.c_str(), 0600) == 0) << ut::fatal;
                const int                bothEnds = ::open(pipe.c_str(), O_RDWR | O_NONBLOCK); // so a reader neither blocks nor meets the end
                const gr::on_scope_exit  remove{[&] {
                    ::close(bothEnds);
                    ::unlink(pipe.c_str());
                }};
                std::array<char, 4096UZ> bytes{};
                ut::expect(ut::eq(::write(bothEnds, bytes.data(), bytes.size()), static_cast<ssize_t>(bytes.size()))) << ut::fatal;
                const gr::property_map resources{{"probe", bytesOf(std::format(R"(<svg xmlns="http://www.w3.org/2000/svg" width="10" height="10"><image href="{}" width="10" height="10"/></svg>)", pipe))}};
                ut::expect(prepareMarkdown("![probe](probe)", resources, kTextSize, IM_COL32_WHITE)->pictures.empty());
                ut::expect(ut::eq(::read(bothEnds, bytes.data(), bytes.size()), static_cast<ssize_t>(bytes.size()))) << "nothing read the file the picture names";
            };

            ut::test("pictures past 128 MiB decoded together are left out, so their alternative text shows") = [] {
                const gr::Tensor<std::uint8_t> square   = bytesOf(R"(<svg xmlns="http://www.w3.org/2000/svg" width="4096" height="4096"><rect width="4096" height="4096"/></svg>)"); // 64 MiB of RGBA
                const auto                     prepared = prepareMarkdown("![a](a) ![b](b) ![c](c) ![c](c)", {{"a", square}, {"b", square}, {"c", square}}, kTextSize, IM_COL32_WHITE);
                ut::expect(prepared->pictures.contains("a") and prepared->pictures.contains("b") and !prepared->pictures.contains("c"));
            };

            ut::test("a fenced line is drawn whole in the mono font, which holds the light and double box-drawing lines, so a diagram keeps its columns") = [] {
                ImFont* mono = LookAndFeel::instance().fontMono;
                ut::expect(mono != nullptr) << ut::fatal;
                constexpr std::u32string_view kDiagramCharacters = U"─│┌┐└┘├┤┬┴┼═║╔╗╚╝╟╢╤╧·¦►●○~"; // what Liberation Mono 2.1.5 holds of the box-drawing and geometric blocks, so a description draws alike here and in gr4-present
                for (const char32_t codepoint : kDiagramCharacters) {
                    ut::expect(mono->IsGlyphInFont(static_cast<ImWchar>(codepoint))) << std::format("U+{:04X}", static_cast<unsigned>(codepoint));
                }
                const std::string fencedLine(60UZ, '-');
                MarkdownWords     words;
                const ImVec2      drawn = drawMarkdown(prepareMarkdown(std::format("```text\n{}\n```", fencedLine), {}, kTextSize, IM_COL32_WHITE), kWrapWidth, true, words);
                ut::expect(ut::gt(drawn.x, kWrapWidth)) << "not wrapped at the wrap width";
                ut::expect(ut::lt(drawn.y, 2.f * kTextSize)) << "on one line";
                ut::expect(ut::approx(mono->CalcTextSizeA(kTextSize, FLT_MAX, 0.f, "\u2550").x, mono->CalcTextSizeA(kTextSize, FLT_MAX, 0.f, "a").x, 1e-3f)) << "a box-drawing character as wide as a letter";
            };

            ut::test("a word longer than a line breaks where the line ends") = [] {
                const std::string word(60UZ, 'a');
                const float       right = ImGui::GetCursorScreenPos().x + kWrapWidth;
                MarkdownWords     words;
                std::ignore = drawMarkdown(prepareMarkdown(word, {}, kTextSize, IM_COL32_WHITE), kWrapWidth, true, words);
                ut::expect(ut::gt(words.placed.size(), 1UZ) and std::ranges::all_of(words.placed, [right](const MarkdownWords::Word& part) { return part.max.x <= right; }));
                ut::expect(ut::eq(words.placed | std::views::transform(&MarkdownWords::Word::text) | std::views::join | std::ranges::to<std::string>(), word + '\n')) << "copied whole";
            };

            ut::test("a table's columns share the width between their widest words and their widest lines") = [] {
                constexpr std::array kColumns{ColumnContent{.widestWord = 10.f, .widestLine = 50.f}, ColumnContent{.widestWord = 20.f, .widestLine = 20.f}};
                struct Row {
                    float                available;
                    std::array<float, 2> widths;
                };
                for (const Row& row : {Row{100.f, {50.f, 20.f}}, Row{70.f, {50.f, 20.f}}, Row{50.f, {30.f, 20.f}}, Row{30.f, {10.f, 20.f}}, Row{5.f, {10.f, 20.f}}}) {
                    ut::expect(std::ranges::equal(columnWidths(kColumns, row.available), row.widths)) << "at" << row.available;
                }
            };

            ut::test("a table's cells line up as its delimiter row says") = [] {
                MarkdownWords words;
                std::ignore         = drawMarkdown(prepareMarkdown("| name | mid | value |\n|:--|:-:|--:|\n| one | centred | 2 |\n| three | x | 1000 |", {}, kTextSize, IM_COL32_WHITE), kWrapWidth, true, words);
                const auto placedAt = [&words](std::string_view text) { return *std::ranges::find(words.placed, std::string(text) + '\n', &MarkdownWords::Word::text); };
                const auto middle   = [&placedAt](std::string_view text) { return (placedAt(text).min.x + placedAt(text).max.x) / 2.f; };
                ut::expect(ut::approx(placedAt("one").min.x, placedAt("three").min.x, 1e-2f));
                ut::expect(ut::approx(middle("centred"), middle("x"), 1e-2f));
                ut::expect(ut::approx(placedAt("2").max.x, placedAt("1000").max.x, 1e-2f));
                ut::expect(ut::eq(placedAt("one").min.y, placedAt("2").min.y));
            };

            ut::test("a resource is told apart by its signature") = [] {
                struct Row {
                    std::string_view bytes;
                    ImageKind        kind;
                };
                const std::array kRows{Row{std::string_view{"\x89PNG\r\n\x1a\n...", 11UZ}, ImageKind::png}, Row{"\xFF\xD8\xFF\xE0", ImageKind::jpeg}, Row{"<svg/>", ImageKind::svg}, Row{"\n <?xml version=\"1.0\"?><svg/>", ImageKind::svg}, //
                    Row{"\x89PNG", ImageKind::unknown}, Row{"\xFF\xD8", ImageKind::unknown}, Row{"GIF89a", ImageKind::unknown}, Row{"", ImageKind::unknown}};
                for (const Row& row : kRows) {
                    ut::expect(row.kind == imageKindOf({reinterpret_cast<const std::uint8_t*>(row.bytes.data()), row.bytes.size()})) << row.bytes;
                }
            };
        };

        ImGuiTest* mouse = IM_REGISTER_TEST(engine(), "markdown_view", "The mouse selects words, Ctrl+C copies them, the menu copies the source and a click opens a link");
        mouse->SetVarsDataType<MarkdownPane>();
        mouse->GuiFunc = [](ImGuiTestContext* ctx) {
            ImGui::SetNextWindowSize(ImVec2{400.f, 300.f});
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoSavedSettings);
            auto&       pane = ctx->GetVars<MarkdownPane>();
            if (pane.prepared == nullptr) {
                pane.prepare("first **second** third\nfourth line\n\nsee https://gnuradio.org, [a file](notes.md) and $x^2$", {}, -1.0, kTextSize, IM_COL32_WHITE, opendigitizer::markdown::LineBreaks::asWritten);
            }
            std::ignore = pane.draw(kTextSize, 380.f);
        };
        mouse->TestFunc = [](ImGuiTestContext* ctx) {
            static std::string      clipboard;
            static std::string      opened;
            ImGuiPlatformIO&        platform      = ImGui::GetPlatformIO();
            const auto              desktopSetter = std::exchange(platform.Platform_SetClipboardTextFn, [](ImGuiContext*, const char* text) { clipboard = text; });
            const auto              desktopOpener = std::exchange(platform.Platform_OpenInShellFn, [](ImGuiContext*, const char* address) {
                opened = address;
                return true;
            });
            const gr::on_scope_exit giveBack{[&] {
                platform.Platform_SetClipboardTextFn = desktopSetter;
                platform.Platform_OpenInShellFn      = desktopOpener;
            }};

            auto& pane = ctx->GetVars<MarkdownPane>();
            test::waitUntil(ctx, "the pane is drawn", [&pane] { return !pane.words.placed.empty(); });
            const auto middleOf = [&pane](std::string_view text) {
                const auto word = std::ranges::find_if(pane.words.placed, [text](const MarkdownWords::Word& placed) { return std::string_view(placed.text).starts_with(text); });
                ut::expect(word != pane.words.placed.end()) << text << ut::fatal;
                return ImVec2{(word->min.x + word->max.x) / 2.f, (word->min.y + word->max.y) / 2.f};
            };
            const auto dragOver = [&](std::string_view from, std::string_view to) {
                ctx->MouseMoveToPos(middleOf(from));
                ctx->MouseDown();
                ctx->MouseMoveToPos(middleOf(to));
                ctx->MouseUp();
            };
            struct Row {
                std::string_view from;
                std::string_view to;
                std::string_view copied;
            };
            for (const Row& row : {Row{"second", "fourth", "second third\nfourth "}, Row{"fourth", "second", "second third\nfourth "}, Row{"and", "$x^2$", "and $x^2$\n"}}) {
                dragOver(row.from, row.to);
                ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_C);
                ut::expect(ut::eq(clipboard, std::string(row.copied))) << row.from << "to" << row.to;
            }
            ut::expect(opened.empty()) << "a drag opens nothing";

            ctx->MouseMoveToPos(middleOf("first"));
            ctx->MouseClick();
            ut::expect(!pane.words.selected.has_value()) << "a click ends the selection";
            ctx->MouseClick(ImGuiMouseButton_Right);
            ctx->Yield(2);
            ctx->SetRef("//$FOCUSED");
            ctx->ItemClick("Copy all");
            ut::expect(ut::eq(clipboard, pane.source));

            ctx->MouseMoveToPos(middleOf("a "));
            ctx->MouseClick();
            ut::expect(opened.empty()) << "a link to a file is no web address";
            ctx->MouseMoveToPos(middleOf("https"));
            captureScreenshot(*ctx);
            ctx->MouseClick();
            ut::expect(ut::eq(opened, std::string("https://gnuradio.org")));
        };

        struct PaneUnderFinger {
            MarkdownPane pane;
            bool         isFinger = false; // else a mouse
        };
        ImGuiTest* sideways = IM_REGISTER_TEST(engine(), "markdown_view", "A fenced block wider than the pane shrinks, then scrolls sideways by a finger or its scrollbar, while the text around it stays");
        sideways->SetVarsDataType<PaneUnderFinger>();
        sideways->GuiFunc = [](ImGuiTestContext* ctx) {
            auto& [pane, isFinger] = ctx->GetVars<PaneUnderFinger>();
            if (isFinger) {
                ImGui::GetIO().MouseSource = ImGuiMouseSource_TouchScreen;
            }
            ImGui::SetNextWindowSize(ImVec2{400.f, 300.f});
            imw::Window window("Test Window", nullptr, ImGuiWindowFlags_NoSavedSettings);
            if (pane.prepared == nullptr) {
                pane.prepare(std::format("before\n\n```text\n{}\n```\n\nafter", std::string(100UZ, '-')), {}, -1.0, kTextSize, IM_COL32_WHITE);
            }
            std::ignore = pane.draw(kTextSize, kWrapWidth, true, kWrapWidth);
        };
        sideways->TestFunc = [](ImGuiTestContext* ctx) {
            auto& [pane, isFinger] = ctx->GetVars<PaneUnderFinger>();
            test::waitUntil(ctx, "the pane is drawn", [&pane] { return pane.words.placed.size() == 3UZ; });
            const MarkdownWords::Word& before   = pane.words.placed[0UZ];
            const MarkdownWords::Word& diagram  = pane.words.placed[1UZ];
            const MarkdownWords::Word& after    = pane.words.placed[2UZ];
            const float                left     = before.min.x;
            const float                start    = diagram.min.x;
            const float                smallest = LookAndFeel::instance().wideBlockMinFontScale * kTextSize;
            ut::expect(ut::approx(diagram.max.x - diagram.min.x, LookAndFeel::instance().fontMono->CalcTextSizeA(smallest, FLT_MAX, 0.f, std::string(100UZ, '-').c_str()).x, 1.f)) << "no smaller than legible";

            const float  hiddenPart = diagram.max.x - (left + kWrapWidth);
            const ImVec2 onDiagram{left + kWrapWidth / 2.f, (diagram.min.y + diagram.max.y) / 2.f};
            const auto   drag = [ctx](ImVec2 from, ImVec2 by) {
                ctx->MouseMoveToPos(from);
                ctx->MouseDown();
                ctx->MouseMoveToPos(from + by);
                ctx->MouseUp();
            };
            isFinger = true;
            drag(onDiagram, ImVec2{0.f, 60.f});
            ut::expect(ut::eq(diagram.min.x, start)) << "up and down is the pane's";
            drag(onDiagram, ImVec2{-100.f, 0.f});
            ut::expect(ut::approx(diagram.min.x, start - 100.f, 1.f)) << "it follows the finger";
            drag(onDiagram, ImVec2{120.f, 0.f});
            ut::expect(ut::eq(diagram.min.x, start)) << "not past its start";
            ut::expect(ut::eq(before.min.x, left) and ut::eq(after.min.x, left));

            isFinger = false;
            ctx->MouseMoveToPos(ImVec2{left + kWrapWidth - 4.f, diagram.max.y + ImGui::GetStyle().ScrollbarSize / 2.f});
            for (int page = 0; page < 2; ++page) {
                ctx->MouseClick();
                ctx->Yield();
            }
            ut::expect(ut::approx(diagram.min.x, start - hiddenPart, 1.f)) << "clicks beside the scrollbar's grab turn pages, up to the diagram's end";
            captureScreenshot(*ctx, "//Test Window");
        };
    }
};

int main(int, char**) {
    TestApp app({.useInteractiveMode = false, .screenshotPrefix = "markdown_view"});
    return app.runTests() ? 0 : 1;
}
