#include <opendigitizer/formula/Formula.hpp>

#include <cmrc/cmrc.hpp>

#include <graphic/graphic.h>
#include <microtex.h>
#include <plutovg.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

CMRC_DECLARE(formula_font);

namespace opendigitizer::formula {

namespace {

constexpr int         kMarginPixels    = 2;    // keeps an anti-aliased outline from being clipped by its bounding box
constexpr int         kMaxSidePixels   = 4096; // well below plutovg's 32767 and the int overflow of a side squared times four bytes
constexpr std::size_t kMaxFormulaBytes = 4096UZ;
constexpr int         kMaxBraceDepth   = 64; // MicroTeX parses a group by recursion
constexpr float       kUnlimited       = 0.0f;
constexpr float       kNoLineSpace     = 0.0f;

// typeface calls are unreachable with `GLYPH_RENDER_TYPE=1`, so they satisfy the interface and do nothing
class PathGraphics final : public microtex::Graphics2D {
public:
    explicit PathGraphics(plutovg_canvas_t* canvas) : _canvas(canvas) {}

    void setColor(microtex::color c) override {
        _colour            = c;
        const auto channel = [c](unsigned shift) { return static_cast<float>((c >> shift) & 0xFFU) / 255.0f; };
        plutovg_canvas_set_rgba(_canvas, channel(16U), channel(8U), channel(0U), channel(24U));
    }
    [[nodiscard]] microtex::color getColor() const override { return _colour; }

    void                                  setStroke(const microtex::Stroke& s) override { setStrokeWidth(s.lineWidth); }
    [[nodiscard]] const microtex::Stroke& getStroke() const override { return _stroke; }
    void                                  setStrokeWidth(float w) override {
        _stroke.lineWidth = w;
        plutovg_canvas_set_line_width(_canvas, w);
    }

    void                             setDash(const std::vector<float>& dash) override { plutovg_canvas_set_dash_array(_canvas, dash.data(), static_cast<int>(dash.size())); }
    [[nodiscard]] std::vector<float> getDash() override { return {}; }

    [[nodiscard]] microtex::sptr<microtex::Font> getFont() const override { return nullptr; }
    void                                         setFont(const microtex::sptr<microtex::Font>&) override {}
    [[nodiscard]] float                          getFontSize() const override { return _fontSize; }
    void                                         setFontSize(float size) override { _fontSize = size; }
    void                                         drawGlyph(microtex::u16, float, float) override {}

    void translate(float dx, float dy) override { plutovg_canvas_translate(_canvas, dx, dy); }
    void scale(float sx, float sy) override {
        _scaleX *= sx;
        _scaleY *= sy;
        plutovg_canvas_scale(_canvas, sx, sy);
    }
    void rotate(float angle) override { plutovg_canvas_rotate(_canvas, angle); }
    void rotate(float angle, float px, float py) override {
        plutovg_canvas_translate(_canvas, px, py);
        plutovg_canvas_rotate(_canvas, angle);
        plutovg_canvas_translate(_canvas, -px, -py);
    }
    void reset() override {
        plutovg_canvas_reset_matrix(_canvas);
        _scaleX = 1.0f;
        _scaleY = 1.0f;
    }
    [[nodiscard]] float sx() const override { return _scaleX; }
    [[nodiscard]] float sy() const override { return _scaleY; }

    bool beginPath(microtex::i32) override { return false; } // nothing is cached, so the engine always rebuilds
    void moveTo(float x, float y) override { plutovg_canvas_move_to(_canvas, x, y); }
    void lineTo(float x, float y) override { plutovg_canvas_line_to(_canvas, x, y); }
    void cubicTo(float x1, float y1, float x2, float y2, float x3, float y3) override { plutovg_canvas_cubic_to(_canvas, x1, y1, x2, y2, x3, y3); }
    void quadTo(float x1, float y1, float x2, float y2) override { plutovg_canvas_quad_to(_canvas, x1, y1, x2, y2); }
    void closePath() override { plutovg_canvas_close_path(_canvas); }
    void fillPath(microtex::i32) override {
        // non-zero winding, so a counter cut the other way round leaves a hole rather than filling solid
        plutovg_canvas_set_fill_rule(_canvas, PLUTOVG_FILL_RULE_NON_ZERO);
        plutovg_canvas_fill(_canvas);
    }

    void drawLine(float x1, float y1, float x2, float y2) override {
        plutovg_canvas_move_to(_canvas, x1, y1);
        plutovg_canvas_line_to(_canvas, x2, y2);
        plutovg_canvas_stroke(_canvas);
    }
    void drawRect(float x, float y, float w, float h) override {
        plutovg_canvas_rect(_canvas, x, y, w, h);
        plutovg_canvas_stroke(_canvas);
    }
    void fillRect(float x, float y, float w, float h) override {
        plutovg_canvas_rect(_canvas, x, y, w, h);
        plutovg_canvas_fill(_canvas);
    }
    void drawRoundRect(float x, float y, float w, float h, float rx, float ry) override {
        plutovg_canvas_round_rect(_canvas, x, y, w, h, rx, ry);
        plutovg_canvas_stroke(_canvas);
    }
    void fillRoundRect(float x, float y, float w, float h, float rx, float ry) override {
        plutovg_canvas_round_rect(_canvas, x, y, w, h, rx, ry);
        plutovg_canvas_fill(_canvas);
    }

private:
    plutovg_canvas_t* _canvas = nullptr;
    microtex::color   _colour = 0xFF000000U;
    microtex::Stroke  _stroke;
    float             _fontSize = 0.0f;
    float             _scaleX   = 1.0f;
    float             _scaleY   = 1.0f;
};

// initialised once from the embedded metrics, so native and browser builds behave alike
[[nodiscard]] bool engineReady() {
    static const bool ready = [] {
        const cmrc::file            clm2 = cmrc::formula_font::get_filesystem().open("FiraMath-Regular.clm2");
        const microtex::FontSrcData source{clm2.size(), reinterpret_cast<const unsigned char*>(clm2.begin()), "FiraMath"};
        microtex::MicroTeX::init(source);
        return microtex::MicroTeX::isInited();
    }();
    return ready;
}

[[nodiscard]] int braceDepthOf(std::string_view latex) noexcept {
    int depth   = 0;
    int deepest = 0;
    for (std::size_t at = 0UZ; at < latex.size(); ++at) {
        if (latex[at] == '\\') {
            ++at;
        } else if (latex[at] == '{') {
            deepest = std::max(deepest, ++depth);
        } else if (latex[at] == '}') {
            --depth;
        }
    }
    return deepest;
}

[[nodiscard]] std::expected<std::unique_ptr<microtex::Render>, std::string> typeset(std::string_view latex, float pixels, std::uint32_t rgba, bool display) {
    if (latex.empty()) {
        return std::unexpected(std::string{"an empty formula"});
    }
    constexpr std::array<std::string_view, 5UZ> kDefinitions{"newcommand", "newenvironment", "newcolumntype", "DeclareMathOperator", "definecolor"}; // `\renew…` too: MicroTeX keeps a definition for every later formula of the process
    if (std::ranges::any_of(kDefinitions, [latex](std::string_view definition) { return latex.contains(definition); })) {
        return std::unexpected(std::string{"a formula may not define a command, an environment, a column type or a colour"});
    }
    if (latex.size() > kMaxFormulaBytes || braceDepthOf(latex) > kMaxBraceDepth) {
        return std::unexpected(std::format("the formula exceeds {} bytes or nests its braces deeper than {}", kMaxFormulaBytes, kMaxBraceDepth));
    }

    std::unique_ptr<microtex::Render> render;
    try {
        if (!engineReady()) {
            return std::unexpected(std::string{"the maths font could not be loaded"});
        }
        // the caller speaks ImGui's 0xAABBGGRR; MicroTeX wants 0xAARRGGBB
        const microtex::color            foreground = ((rgba & 0xFF000000U)) | ((rgba & 0x000000FFU) << 16U) | (rgba & 0x0000FF00U) | ((rgba & 0x00FF0000U) >> 16U);
        const microtex::OverrideTeXStyle style{display, display ? microtex::TexStyle::display : microtex::TexStyle::text};
        render.reset(microtex::MicroTeX::parse(std::string{latex}, kUnlimited, pixels, kNoLineSpace, foreground, true, style));
    } catch (const std::exception& failure) {
        return std::unexpected(std::string{failure.what()});
    } catch (...) {
        return std::unexpected(std::string{"the formula could not be parsed"});
    }
    if (render == nullptr) {
        return std::unexpected(std::string{"the formula produced nothing to draw"});
    }
    return render;
}

} // namespace

std::expected<Formula, std::string> renderFormula(std::string_view latex, float pixels, std::uint32_t rgba, bool display) {
    const auto typeSet = typeset(latex, pixels, rgba, display);
    if (!typeSet.has_value()) {
        return std::unexpected(typeSet.error());
    }
    const std::unique_ptr<microtex::Render>& render = *typeSet;

    if (render->getWidth() <= 0 || render->getHeight() <= 0) {
        return std::unexpected(std::string{"the formula has no extent"});
    }
    if (render->getWidth() > kMaxSidePixels || render->getHeight() > kMaxSidePixels) {
        return std::unexpected(std::format("the formula, {} x {} px, exceeds {} px on a side", render->getWidth(), render->getHeight(), kMaxSidePixels));
    }
    const int width  = render->getWidth() + 2 * kMarginPixels;
    const int height = render->getHeight() + 2 * kMarginPixels;

    const std::unique_ptr<plutovg_surface_t, decltype(&plutovg_surface_destroy)> surface{plutovg_surface_create(width, height), &plutovg_surface_destroy};
    if (surface == nullptr) {
        return std::unexpected(std::string{"no memory for the formula's bitmap"});
    }
    const std::unique_ptr<plutovg_canvas_t, decltype(&plutovg_canvas_destroy)> canvas{plutovg_canvas_create(surface.get()), &plutovg_canvas_destroy};
    try {
        PathGraphics graphics{canvas.get()};
        render->draw(graphics, kMarginPixels, kMarginPixels);
    } catch (const std::exception& failure) {
        return std::unexpected(std::string{failure.what()});
    } catch (...) {
        return std::unexpected(std::string{"the formula could not be drawn"});
    }

    Formula formula;
    formula.width  = static_cast<std::uint32_t>(width);
    formula.height = static_cast<std::uint32_t>(height);
    formula.rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4UZ);
    plutovg_convert_argb_to_rgba(formula.rgba.data(), plutovg_surface_get_data(surface.get()), width, height, plutovg_surface_get_stride(surface.get()));
    formula.baseline = render->getBaseline() * static_cast<float>(render->getHeight()) + static_cast<float>(kMarginPixels);
    return formula;
}

} // namespace opendigitizer::formula
