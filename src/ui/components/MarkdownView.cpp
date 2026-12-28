#include "MarkdownView.hpp"

#include "../common/LookAndFeel.hpp"
#include "../common/TextureCache.hpp"
#include "../layout/SvgRasterizer.hpp"
#include "ChoiceMenu.hpp"
#include "StyledWidgets.hpp"
#include "SwipeGesture.hpp"

#include <cmrc/cmrc.hpp>
#include <imgui_internal.h>
#include <lunasvg.h>
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <optional>
#include <ranges>
#include <set>
#include <string_view>

CMRC_DECLARE(ui_assets);

namespace gr::od {

namespace {

using opendigitizer::markdown::Alignment;
using opendigitizer::markdown::Block;
using opendigitizer::markdown::BlockKind;
using opendigitizer::markdown::InlineKind;
using opendigitizer::markdown::InlineSpan;

constexpr int                  kMaxPicturePixels = 4096;
constexpr std::size_t          kMaxPictureBytes  = 128UZ << 20U; // of a document's decoded pictures together; one beyond it shows its alternative text
constexpr std::size_t          kMaxSourceBytes   = 32UZ << 10U;  // a longer source is cut, as the parser's bracket scans are quadratic: 0.5 s at -O2 for this many unclosed `[`
constexpr float                kBlockGapEms      = 0.4f;
constexpr float                kIndentEms        = 1.4f;
constexpr std::array<float, 3> kHeadingScale{1.6f, 1.3f, 1.1f}; // levels 1, 2, then 3 and deeper
constexpr float                kAccentInkShare = .5f;           // of an accent mixed with the ink: text on the window and popup backgrounds of every bundled theme then has WCAG 2.1's 4.5:1 contrast

[[nodiscard]] std::string formulaKey(std::string_view latex, bool display) { return std::format("{}{}", display ? "$$" : "$", latex); }

[[nodiscard]] std::optional<Picture> decodedPicture(std::span<const std::uint8_t> bytes, ImU32 ink) {
    switch (imageKindOf(bytes)) {
    case ImageKind::png:
    case ImageKind::jpeg: {
        int       width = 0, height = 0, channels = 0;
        const int nBytes = static_cast<int>(bytes.size());
        if (stbi_info_from_memory(bytes.data(), nBytes, &width, &height, &channels) == 0 || width > kMaxPicturePixels || height > kMaxPicturePixels) {
            return std::nullopt;
        }
        unsigned char* pixels = stbi_load_from_memory(bytes.data(), nBytes, &width, &height, &channels, 4);
        if (pixels == nullptr) {
            return std::nullopt;
        }
        Picture picture{.width = width, .height = height, .rgba = {pixels, pixels + static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4UZ}};
        stbi_image_free(pixels);
        return picture;
    }
    case ImageKind::svg: {
        const std::string_view source{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
        if (layout::detail::unsafeContentOfSvgElements(layout::detail::parseSvgElements(source))) { // lunasvg reads an `<image href>` file while it parses
            return std::nullopt;
        }
        const std::unique_ptr<lunasvg::Document> document = lunasvg::Document::loadFromData(source.data(), source.size());
        if (document == nullptr) {
            return std::nullopt;
        }
        const float scale  = ImGui::GetIO().DisplayFramebufferScale.x;
        const int   width  = std::clamp(static_cast<int>(std::lround(document->width() * scale)), 0, kMaxPicturePixels);
        const int   height = std::clamp(static_cast<int>(std::lround(document->height() * scale)), 0, kMaxPicturePixels);
        Picture     picture{.width = width, .height = height, .rgba = layout::rasterizeSvgInTones(source, {.ink = ink, .accent = ink, .secondAccent = ink}, width, height)};
        return picture.rgba.empty() ? std::nullopt : std::optional{std::move(picture)};
    }
    case ImageKind::unknown: return std::nullopt;
    }
    return std::nullopt;
}

template<typename TFn>
void forEachSpan(const opendigitizer::markdown::Document& document, TFn&& fn) {
    for (const Block& block : document.blocks) {
        std::ranges::for_each(block.spans, fn);
        for (const auto& cell : block.cells) {
            std::ranges::for_each(cell, fn);
        }
    }
}

void rasteriseFormulas(PreparedMarkdown& prepared) {
    const auto rasterise = [&prepared](std::string_view latex, bool display) {
        const std::string key = formulaKey(latex, display);
        if (prepared.formulas.contains(key)) {
            return;
        }
        if (auto formula = opendigitizer::formula::renderFormula(latex, prepared.textSize * prepared.framebufferScale, prepared.ink, display)) {
            prepared.formulas.emplace(key, std::move(*formula));
        }
    };
    forEachSpan(prepared.document, [&](const InlineSpan& span) {
        if (span.kind == InlineKind::math) {
            rasterise(span.text, false);
        }
    });
    for (const Block& block : prepared.document.blocks) {
        if (block.kind == BlockKind::formula) {
            rasterise(block.lines | std::views::join_with(' ') | std::ranges::to<std::string>(), true);
        }
    }
}

/// an item set on a line: a word, or a picture of `text` when `texture` is set; it sits on the line's baseline
struct Item {
    std::string  text    = {};
    std::string  link    = {};
    ImFont*      font    = nullptr;
    float        size    = 0.f;
    ImU32        colour  = 0U;
    ImTextureRef texture = {};
    ImVec2       extent  = {};
    float        ascent  = 0.f; // above the baseline
};

/// fills lines between `left` and `right` from `top` down, breaking before an item that would pass `right`
struct LineSetter {
    ImDrawList*       drawList; // null: only measures
    MarkdownWords&    words;
    float             left       = 0.f;
    float             right      = 0.f;
    float             top        = 0.f;
    Alignment         alignment  = Alignment::left;
    std::vector<Item> line       = {};
    float             width      = 0.f;
    float             rightmost  = 0.f; // of the lines set so far
    float             widestItem = 0.f;

    void add(Item item) {
        if (width > 0.f && left + width + item.extent.x > right) {
            endLine();
        }
        width += item.extent.x;
        widestItem = std::max(widestItem, item.extent.x);
        line.push_back(std::move(item));
    }

    void endLine() {
        const float ascent  = std::ranges::max(line | std::views::transform(&Item::ascent), {}, [](float value) { return value; });
        const float descent = std::ranges::max(line | std::views::transform([](const Item& item) { return item.extent.y - item.ascent; }));
        const float spare   = right - left - width;
        float       x       = alignment == Alignment::left ? left : left + (alignment == Alignment::right ? spare : spare / 2.f);
        for (Item& item : line) {
            const ImVec2 at{x, top + ascent - item.ascent};
            const ImVec2 lineMin{x, top};
            const ImVec2 lineMax{x + item.extent.x, top + ascent + descent};
            x += item.extent.x;
            if (drawList == nullptr) {
                continue;
            }
            if (words.isSelected(words.placed.size())) {
                drawList->AddRectFilled(lineMin, lineMax, ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
            }
            if (item.texture.GetTexID() != ImTextureID_Invalid || item.texture._TexData != nullptr) {
                drawList->AddImage(item.texture, at, at + item.extent);
            } else {
                drawList->AddText(item.font, item.size, at, item.colour, item.text.data(), item.text.data() + item.text.size());
            }
            if (!item.link.empty()) {
                const float underline = top + ascent + 1.f;
                drawList->AddLine(ImVec2{lineMin.x, underline}, ImVec2{lineMax.x, underline}, item.colour);
            }
            words.placed.push_back({.min = lineMin, .max = lineMax, .text = std::move(item.text), .link = std::move(item.link)});
        }
        rightmost = std::max(rightmost, x);
        top += ascent + descent;
        line.clear();
        width = 0.f;
    }

    void endParagraph() {
        if (!line.empty()) {
            endLine();
            if (drawList != nullptr) {
                words.placed.back().text += '\n';
            }
        }
    }
};

[[nodiscard]] bool isWebAddress(std::string_view target) { return target.starts_with("https://") || target.starts_with("http://"); }

struct Painter {
    const std::shared_ptr<const PreparedMarkdown>& prepared;
    ImFont*                                        condensed;
    ImFont*                                        mono;
    std::array<ImU32, 4>                           accents;
    ImU32                                          dimmed;

    void words(LineSetter& setter, std::string_view text, ImFont* font, float size, ImU32 colour, std::string_view link = {}) const {
        const float ascent = font->GetFontBaked(size)->Ascent;
        for (const auto lineAsWritten : text | std::views::split('\n')) {
            const std::string_view line{lineAsWritten.begin(), lineAsWritten.end()};
            if (line.data() != text.data()) {
                setter.endParagraph();
            }
            for (const auto word : line | std::views::split(' ')) {
                const std::string_view written{word.begin(), word.end()};
                const bool             spaced = written.data() + written.size() < line.data() + line.size();
                const std::string_view shown{written.data(), written.size() + (spaced ? 1UZ : 0UZ)};
                for (const char *begin = shown.data(), *end = begin + shown.size(), *lineEnd = end; begin < end; begin = lineEnd) { // a word longer than a line breaks where the line ends
                    const ImVec2 extent = font->CalcTextSizeA(size, setter.right - setter.left, 0.f, begin, end, &lineEnd);
                    if (lineEnd == begin) {
                        lineEnd = end;
                    }
                    setter.add(Item{.text = std::string{begin, lineEnd}, .link = std::string{link}, .font = font, .size = size, .colour = colour, .extent = extent, .ascent = ascent});
                }
            }
        }
    }

    /// `owner` holds `rgba` and names its texture; `ascent` in framebuffer pixels, as `width` and `height`
    void picture(LineSetter& setter, const std::shared_ptr<const void>& owner, std::string_view text, int width, int height, std::span<const std::uint8_t> rgba, float ascent) const {
        ImTextureData* texture = cachedTexture(std::format("markdown {}", owner.get()), owner, width, height, [&] { return std::vector<std::uint8_t>(rgba.begin(), rgba.end()); });
        if (texture == nullptr) {
            return;
        }
        const float  framebufferScale = ImGui::GetIO().DisplayFramebufferScale.x;
        const ImVec2 natural{static_cast<float>(width) / framebufferScale, static_cast<float>(height) / framebufferScale};
        const float  shrink = std::min(1.f, (setter.right - setter.left) / std::max(natural.x, 1.f));
        setter.add(Item{.text = std::string{text}, .texture = texture->GetTexRef(), .extent = natural * shrink, .ascent = ascent / framebufferScale * shrink});
    }

    void spans(LineSetter& setter, std::span<const InlineSpan> spans, ImFont* font, float size, ImU32 ink) const {
        for (const InlineSpan& span : spans) {
            switch (span.kind) {
            case InlineKind::text: words(setter, span.text, font, size, ink); break;
            case InlineKind::emphasis: words(setter, span.text, font, size, accents[1]); break;
            case InlineKind::strong: words(setter, span.text, font, size, accents[0]); break;
            case InlineKind::strongEmphasis: words(setter, span.text, font, size, accents[2]); break;
            case InlineKind::code: words(setter, span.text, mono, size, ink); break;
            case InlineKind::link: words(setter, span.text, font, size, accents[3], isWebAddress(span.target) ? span.target : std::string_view{}); break;
            case InlineKind::footnote: break;
            case InlineKind::lineBreak: setter.endParagraph(); break;
            case InlineKind::math: {
                const std::string key    = formulaKey(span.text, false);
                const std::string source = std::format("${}$", span.text);
                const auto        found  = prepared->formulas.find(key);
                if (found == prepared->formulas.end()) {
                    words(setter, source, font, size, dimmed); // so the author sees what failed
                    break;
                }
                const opendigitizer::formula::Formula& formula = found->second;
                picture(setter, std::shared_ptr<const void>(prepared, &formula), source, static_cast<int>(formula.width), static_cast<int>(formula.height), formula.rgba, formula.baseline);
                break;
            }
            case InlineKind::image: {
                const auto found = prepared->pictures.find(span.target);
                if (found == prepared->pictures.end()) {
                    words(setter, span.text, font, size, dimmed);
                    break;
                }
                const Picture& shown = *found->second;
                picture(setter, found->second, span.text, shown.width, shown.height, shown.rgba, static_cast<float>(shown.height));
                break;
            }
            }
        }
        setter.endParagraph();
    }
};

} // namespace

ImageKind imageKindOf(std::span<const std::uint8_t> bytes) noexcept {
    constexpr std::array<std::uint8_t, 8UZ> kPngSignature{0x89U, 'P', 'N', 'G', 0x0DU, 0x0AU, 0x1AU, 0x0AU};
    constexpr std::array<std::uint8_t, 3UZ> kJpegStart{0xFFU, 0xD8U, 0xFFU};
    if (std::ranges::equal(bytes | std::views::take(kPngSignature.size()), kPngSignature)) {
        return ImageKind::png;
    }
    if (std::ranges::equal(bytes | std::views::take(kJpegStart.size()), kJpegStart)) {
        return ImageKind::jpeg;
    }
    const std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    const std::size_t      first = text.find_first_not_of(" \t\r\n");
    const std::string_view start = first == std::string_view::npos ? std::string_view{} : text.substr(first);
    return start.starts_with("<svg") || start.starts_with("<?xml") ? ImageKind::svg : ImageKind::unknown;
}

std::shared_ptr<const PreparedMarkdown> prepareMarkdown(std::string_view source, const gr::property_map& resources, float textSize, ImU32 ink, opendigitizer::markdown::LineBreaks lineBreaks) {
    std::size_t end = std::min(source.size(), kMaxSourceBytes);
    while (end < source.size() && end > 0UZ && (static_cast<unsigned char>(source[end]) & 0xC0U) == 0x80U) { // not inside a UTF-8 sequence
        --end;
    }
    auto prepared = std::make_shared<PreparedMarkdown>(PreparedMarkdown{.document = opendigitizer::markdown::parseMarkdown(source.substr(0UZ, end), lineBreaks, opendigitizer::markdown::Syntax::document), .textSize = textSize, .ink = ink, .framebufferScale = ImGui::GetIO().DisplayFramebufferScale.x});
    if (end < source.size()) {
        prepared->notice = std::format("the source's {} bytes are shown up to its first {}", source.size(), end);
    }
    const auto pictureBytes = [&](const std::string& name) -> std::span<const std::uint8_t> {
        if (const auto resource = resources.find(name); resource != resources.end()) {
            const auto bytes = resource->second.get_if<gr::TensorView<const std::uint8_t>>();
            return bytes ? std::span<const std::uint8_t>{bytes->data(), bytes->size()} : std::span<const std::uint8_t>{};
        }
        const cmrc::embedded_filesystem assets      = cmrc::ui_assets::get_filesystem();
        const std::size_t               extension   = std::min(name.rfind('.'), name.size());
        const std::string               darkVariant = std::format("{}_dark{}", name.substr(0UZ, extension), name.substr(extension));
        const std::string&              path        = LookAndFeel::instance().themeMode == theme::Mode::Dark && assets.is_file(darkVariant) ? darkVariant : name;
        if (!assets.is_file(path)) {
            return {};
        }
        const cmrc::file file = assets.open(path);
        return {reinterpret_cast<const std::uint8_t*>(file.begin()), file.size()};
    };
    std::size_t                pictureBytesDecoded = 0UZ;
    std::set<std::string_view> tried; // each picture is decoded once, also one left out
    forEachSpan(prepared->document, [&](const InlineSpan& span) {
        if (span.kind == InlineKind::image && tried.insert(span.target).second) {
            if (auto decoded = decodedPicture(pictureBytes(span.target), ink); decoded && pictureBytesDecoded + decoded->rgba.size() <= kMaxPictureBytes) {
                pictureBytesDecoded += decoded->rgba.size();
                prepared->pictures.emplace(span.target, std::make_shared<const Picture>(std::move(*decoded)));
            }
        }
    });
    rasteriseFormulas(*prepared);
    return prepared;
}

std::shared_ptr<const PreparedMarkdown> resizedMarkdown(const std::shared_ptr<const PreparedMarkdown>& prepared, float textSize) {
    auto resized = std::make_shared<PreparedMarkdown>(PreparedMarkdown{.document = prepared->document, .pictures = prepared->pictures, .notice = prepared->notice, .textSize = textSize, .ink = prepared->ink, .framebufferScale = prepared->framebufferScale});
    rasteriseFormulas(*resized);
    return resized;
}

std::string MarkdownWords::selectedText() const {
    std::string text;
    for (std::size_t word = 0UZ; word < placed.size(); ++word) {
        text += isSelected(word) ? placed[word].text : std::string{};
    }
    return text;
}

std::vector<float> columnWidths(std::span<const ColumnContent> columns, float available) {
    const auto  sumOf    = [&columns](float ColumnContent::*width) { return std::ranges::fold_left(columns | std::views::transform(width), 0.f, std::plus{}); };
    const float least    = sumOf(&ColumnContent::widestWord);
    const float natural  = sumOf(&ColumnContent::widestLine);
    const float widening = natural > least ? std::clamp((available - least) / (natural - least), 0.f, 1.f) : 1.f;
    return columns | std::views::transform([widening](const ColumnContent& column) { return std::lerp(column.widestWord, column.widestLine, widening); }) | std::ranges::to<std::vector>();
}

ImVec2 drawMarkdown(const std::shared_ptr<const PreparedMarkdown>& prepared, float wrapWidth, bool wraps, MarkdownWords& words, float widest) {
    words.placed.clear();
    const LookAndFeel&   lookAndFeel = LookAndFeel::instance();
    const auto           accent      = [&lookAndFeel, ink = ImGui::ColorConvertU32ToFloat4(prepared->ink)](std::size_t i) { return ImGui::GetColorU32(ImLerp(lookAndFeel.palette().highlights[i], ink, kAccentInkShare)); };
    const float          size        = prepared->textSize;
    ImFont*              body        = ImGui::GetFont();
    const Painter        painter{.prepared = prepared,
               .condensed                  = lookAndFeel.fontCondensed != nullptr ? lookAndFeel.fontCondensed : body, //
               .mono                       = lookAndFeel.fontMono != nullptr ? lookAndFeel.fontMono : body,           //
               .accents                    = {accent(0UZ), accent(1UZ), accent(2UZ), accent(3UZ)},
               .dimmed                     = ImGui::GetColorU32(ImGuiCol_TextDisabled)};
    ImDrawList&          drawList  = *ImGui::GetWindowDrawList();
    const ImVec2         origin    = ImGui::GetCursorScreenPos();
    const float          gap       = kBlockGapEms * size;
    const float          columnGap = 2.f * gap;
    const float          lineEnd   = wraps ? origin.x + wrapWidth : std::numeric_limits<float>::infinity();
    LineSetter           setter{.drawList = &drawList, .words = words, .left = origin.x, .right = lineEnd, .top = origin.y};
    std::array<int, 8UZ> ordinals{};
    const auto           blockStart = [&](float indent) {
        setter.left  = origin.x + indent;
        setter.right = lineEnd;
    };
    const auto drawUnwrapped = [&](const Block& block, const auto& widthAt, const auto& drawAt) { // `widthAt` takes the text size, `drawAt` the left edge and the text size
        const float smallest = lookAndFeel.wideBlockMinFontScale * size;
        float       textSize = size;
        while (textSize > smallest && widthAt(textSize) > widest) { // tried, not computed: a glyph advances by whole pixels, so a width is not proportional to the text size
            textSize = std::max(textSize - 1.f, smallest);
        }
        const float overflow = widthAt(textSize) - widest;
        if (overflow <= 0.f) {
            drawAt(origin.x, textSize);
            return;
        }
        const ImGuiID id     = ImGui::GetID(&block);
        float&        scroll = *ImGui::GetStateStorage()->GetFloatRef(id);
        const ImVec2  stripMin{origin.x, setter.top};
        drawList.PushClipRect(stripMin, ImVec2{origin.x + widest, FLT_MAX}, true);
        drawAt(origin.x - scroll, textSize);
        drawList.PopClipRect();

        const ImGuiIO& io         = ImGui::GetIO();
        const ImVec2   dragged    = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
        const bool     isSideways = io.MouseSource == ImGuiMouseSource_TouchScreen && std::abs(dragged.x) > std::abs(dragged.y);
        if (isSideways && ImRect(stripMin, ImVec2{origin.x + widest, setter.top}).Contains(io.MouseClickedPos[ImGuiMouseButton_Left]) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
            scroll = std::clamp(scroll - io.MouseDelta.x, 0.f, overflow);
        }
        const float barHeight = ImGui::GetStyle().ScrollbarSize;
        ImS64       position  = static_cast<ImS64>(scroll);
        if (ImGui::ScrollbarEx(ImRect(origin.x, setter.top, origin.x + widest, setter.top + barHeight), id, ImGuiAxis_X, &position, static_cast<ImS64>(widest), static_cast<ImS64>(widest + overflow))) {
            scroll = static_cast<float>(position);
        }
        suppressSwipeGestureWhileItemActive();
        setter.top += barHeight;
    };

    for (const Block& block : prepared->document.blocks) {
        if (block.kind != BlockKind::listItem) {
            ordinals.fill(0);
        }
        switch (block.kind) {
        case BlockKind::paragraph:
            blockStart(0.f);
            painter.spans(setter, block.spans, body, size, prepared->ink);
            break;
        case BlockKind::heading: {
            const float headingSize = size * kHeadingScale[static_cast<std::size_t>(std::clamp(block.level, 1, 3) - 1)];
            blockStart(0.f);
            painter.spans(setter, block.spans, painter.condensed, headingSize, prepared->ink);
            break;
        }
        case BlockKind::listItem: {
            const std::size_t depth  = static_cast<std::size_t>(std::clamp(block.level, 0, static_cast<int>(ordinals.size()) - 1));
            const float       indent = kIndentEms * size * static_cast<float>(depth + 1UZ);
            std::fill(ordinals.begin() + static_cast<std::ptrdiff_t>(depth) + 1, ordinals.end(), 0);
            const std::string marker = block.ordered ? std::format("{}.", ++ordinals[depth]) : std::string{"\xE2\x80\xA2"}; // a bullet
            drawList.AddText(body, size, ImVec2{origin.x + indent - kIndentEms * size * 0.8f, setter.top}, prepared->ink, marker.c_str());
            blockStart(indent);
            painter.spans(setter, block.spans, body, size, prepared->ink);
            break;
        }
        case BlockKind::codeBlock: {
            const auto extentOf = [&painter](const std::string& line, float textSize) { return painter.mono->CalcTextSizeA(textSize, FLT_MAX, 0.f, line.empty() ? " " : line.c_str()); };
            const auto indentAt = [](float textSize) { return kIndentEms * textSize * 0.5f; };
            const auto widthAt  = [&](float textSize) { return std::ranges::fold_left(block.lines, 0.f, [&](float widestLine, const std::string& line) { return std::max(widestLine, indentAt(textSize) + extentOf(line, textSize).x); }); };
            drawUnwrapped(block, widthAt, [&](float left, float textSize) {
                setter.left = left + indentAt(textSize);
                for (const std::string& line : block.lines) { // one item a line, so that it is never wrapped and keeps its spaces
                    setter.add(Item{.text = line.empty() ? std::string{" "} : line, .font = painter.mono, .size = textSize, .colour = prepared->ink, .extent = extentOf(line, textSize), .ascent = painter.mono->GetFontBaked(textSize)->Ascent});
                    setter.endParagraph();
                }
            });
            break;
        }
        case BlockKind::rule:
            drawList.AddLine(ImVec2{origin.x, setter.top + gap}, ImVec2{origin.x + wrapWidth, setter.top + gap}, painter.dimmed);
            setter.top += 2.f * gap;
            break;
        case BlockKind::formula: {
            const std::string key   = formulaKey(block.lines | std::views::join_with(' ') | std::ranges::to<std::string>(), true);
            const auto        found = prepared->formulas.find(key);
            blockStart(0.f);
            if (found == prepared->formulas.end()) {
                painter.words(setter, key + "$$", body, size, painter.dimmed);
            } else {
                const opendigitizer::formula::Formula& formula = found->second;
                setter.left += std::max(0.f, (wrapWidth - static_cast<float>(formula.width) / ImGui::GetIO().DisplayFramebufferScale.x) / 2.f);
                painter.picture(setter, std::shared_ptr<const void>(prepared, &formula), key + "$$", static_cast<int>(formula.width), static_cast<int>(formula.height), formula.rgba, formula.baseline);
            }
            setter.endParagraph();
            break;
        }
        case BlockKind::table: {
            const auto setCell  = [&](LineSetter& cell, std::size_t row, std::size_t column, float textSize) { painter.spans(cell, block.cellAt(row, column), row == 0UZ ? painter.condensed : body, textSize, prepared->ink); };
            const auto widthsAt = [&](float textSize) {
                std::vector<ColumnContent> contents(block.columns.size());
                for (std::size_t row = 0UZ; row < block.rowCount(); ++row) {
                    for (std::size_t column = 0UZ; column < contents.size(); ++column) {
                        LineSetter measured{.drawList = nullptr, .words = words, .right = std::numeric_limits<float>::infinity()};
                        setCell(measured, row, column, textSize);
                        contents[column].widestWord = std::max(contents[column].widestWord, std::ceil(measured.widestItem) + columnGap);
                        contents[column].widestLine = std::max(contents[column].widestLine, std::ceil(measured.rightmost) + columnGap);
                    }
                }
                return columnWidths(contents, wrapWidth);
            };
            const auto widthAt = [&widthsAt](float textSize) { return std::ranges::fold_left(widthsAt(textSize), 0.f, std::plus{}); };
            drawUnwrapped(block, widthAt, [&](float left, float textSize) {
                const std::vector<float> widths = widthsAt(textSize);
                for (std::size_t row = 0UZ; row < block.rowCount(); ++row) {
                    float cellLeft = left;
                    float bottom   = setter.top;
                    for (std::size_t column = 0UZ; column < widths.size(); ++column) {
                        LineSetter cell{.drawList = &drawList, .words = words, .left = cellLeft, .right = cellLeft + widths[column] - columnGap / 2.f, .top = setter.top, .alignment = block.columns[column]};
                        setCell(cell, row, column, textSize);
                        cellLeft += widths[column];
                        bottom = std::max(bottom, cell.top);
                    }
                    setter.top       = bottom;
                    setter.rightmost = std::max(setter.rightmost, cellLeft);
                    if (row == 0UZ) {
                        drawList.AddLine(ImVec2{left, bottom}, ImVec2{cellLeft, bottom}, painter.dimmed);
                    }
                }
            });
            break;
        }
        case BlockKind::directive:
        case BlockKind::plot: continue; // a slide's region, not text
        }
        setter.top += gap;
    }
    if (!prepared->notice.empty()) {
        blockStart(0.f);
        painter.words(setter, prepared->notice, body, size, painter.dimmed);
        setter.endParagraph();
        setter.top += gap;
    }
    const ImVec2 extent{std::max(wrapWidth, std::min(setter.rightmost - origin.x, widest)), std::max(0.f, setter.top - origin.y - gap)};
    if (words.placed.empty()) {
        ImGui::Dummy(extent);
    } else {
        ImGui::InvisibleButton("##markdown", extent); // holds the mouse while it selects, which would else move the window
    }
    return extent;
}

bool MarkdownPane::isStale(std::string_view text, double resourcesIdentity, ImU32 ink) const { return prepared == nullptr || text != source || resourcesIdentity != resourcesId || ink != prepared->ink || ImGui::GetIO().DisplayFramebufferScale.x != prepared->framebufferScale; }

bool MarkdownPane::showsPictureOf(const gr::property_map& resources) const {
    bool shows = false;
    if (prepared != nullptr) {
        forEachSpan(prepared->document, [&](const InlineSpan& span) { shows = shows || (span.kind == InlineKind::image && resources.contains(span.target)); });
    }
    return shows;
}

void MarkdownPane::prepare(std::string text, const gr::property_map& resources, double resourcesIdentity, float textSize, ImU32 ink, opendigitizer::markdown::LineBreaks lineBreaks) {
    prepared    = prepareMarkdown(text, resources, textSize, ink, lineBreaks);
    source      = std::move(text);
    resourcesId = resourcesIdentity;
    words       = {};
}

ImVec2 MarkdownPane::draw(float textSize, float wrapWidth, bool wraps, float widest) {
    if (prepared == nullptr) {
        return {};
    }
    if (textSize != prepared->textSize) {
        prepared = resizedMarkdown(prepared, textSize);
    }
    ImGui::PushFont(ImGui::GetFont(), textSize);
    const ImVec2 drawn = drawMarkdown(prepared, wrapWidth, wraps, words, widest);
    ImGui::PopFont();
    if (words.placed.empty()) {
        return drawn;
    }

    const ImGuiIO& io        = ImGui::GetIO();
    const auto     nearestTo = [this](ImVec2 at) { // on the line at `at`, else on the line nearest
        const auto beyond   = [](float value, float min, float max) { return std::max({min - value, value - max, 0.f}); };
        const auto distance = [&](const MarkdownWords::Word& word) { return std::pair{beyond(at.y, word.min.y, word.max.y), beyond(at.x, word.min.x, word.max.x)}; };
        return static_cast<std::size_t>(std::ranges::distance(words.placed.begin(), std::ranges::min_element(words.placed, {}, distance)));
    };
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left) && io.MouseSource == ImGuiMouseSource_Mouse) { // a finger scrolls
        words.selected = {nearestTo(io.MouseClickedPos[ImGuiMouseButton_Left]), nearestTo(io.MousePos)};
    } else if (ImGui::IsItemActivated()) {
        words.selected.reset();
    }
    if (words.selected && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C)) {
        ImGui::SetClipboardText(words.selectedText().c_str());
    }

    const bool isHovered     = ImGui::IsItemHovered();
    const bool isClicked     = isHovered && ImGui::IsItemDeactivated() && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left);
    const bool isMenuWanted  = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    const auto isUnderMouse  = [&io](const MarkdownWords::Word& word) { return ImRect(word.min, word.max).Contains(io.MousePos); };
    const auto wordUnder     = std::ranges::find_if(words.placed, isUnderMouse);
    const bool isLinkHovered = isHovered && wordUnder != words.placed.end() && !wordUnder->link.empty();
    if (isLinkHovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        setTooltip("%s", wordUnder->link.c_str());
    }
    if (isLinkHovered && isClicked) {
        ImGui::GetPlatformIO().Platform_OpenInShellFn(ImGui::GetCurrentContext(), wordUnder->link.c_str());
    }

    constexpr const char* kMenuId = "##markdown menu";
    if (isMenuWanted) {
        ImGui::OpenPopup(kMenuId);
    }
    if (auto menu = ChoiceMenu(kMenuId, ChoiceMenuFlags::None)) {
        if (choiceMenuAction("Copy all", {.icon = "\u{f0c5}"})) {
            ImGui::SetClipboardText(source.c_str());
        }
    }
    return drawn;
}

namespace {
/// but for its code spans, which bold text cannot hold, and the spaces beside them, which would keep it from being bold
std::string inBold(std::string_view text) {
    std::string bold;
    bool        isCode = false;
    for (const auto part : text | std::views::split('`')) {
        const std::string_view words{part.begin(), part.end()};
        const std::size_t      first = words.find_first_not_of(' ');
        if (isCode) {
            bold += std::format("`{}`", words);
        } else if (first == std::string_view::npos) {
            bold += words;
        } else {
            const std::size_t end = words.find_last_not_of(' ') + 1UZ;
            bold += std::format("{}**{}**{}", words.substr(0UZ, first), words.substr(first, end - first), words.substr(end));
        }
        isCode = !isCode;
    }
    return bold;
}
} // namespace

std::string markdownOfBlockDescription(std::string_view description) {
    std::string markdown;
    bool        first = true;
    for (const auto part : description | std::views::split('\n')) {
        const std::string_view line{part.begin(), part.end()};
        const auto             trimmed = line.substr(std::min(line.find_first_not_of(" \t"), line.size()));
        if (trimmed == "<pre>" || trimmed == "</pre>") {
            continue;
        }
        if (trimmed == "@code" || trimmed == "@endcode") {
            markdown += "```\n";
        } else if (first && trimmed.starts_with("@brief ")) {
            markdown += inBold(trimmed.substr(7UZ)) + "\n\n";
        } else if (trimmed.starts_with('@') && trimmed.contains(' ')) {
            const std::size_t tagEnd = trimmed.find(' ');
            markdown += std::format("**{}**{}\n", trimmed.substr(0UZ, tagEnd), trimmed.substr(tagEnd));
        } else {
            markdown += line;
            markdown += '\n';
        }
        first = first && trimmed.empty();
    }
    return markdown;
}

} // namespace gr::od
