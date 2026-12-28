#include <boost/ut.hpp>

#include <opendigitizer/formula/Formula.hpp>

#include <cstdint>
#include <expected>
#include <format>
#include <string>
#include <string_view>

using namespace boost::ut;
using namespace opendigitizer::formula;

namespace {

constexpr std::uint32_t kOpaqueWhite = 0xFFFFFFFFU;
constexpr std::uint32_t kOpaqueRed   = 0xFF0000FFU; // ImGui packs 0xAABBGGRR

[[nodiscard]] std::uint8_t alphaAt(const Formula& image, std::uint32_t x, std::uint32_t y) { return image.rgba[(static_cast<std::size_t>(y) * image.width + x) * 4UZ + 3UZ]; }

[[nodiscard]] std::size_t inkedPixels(const Formula& image) {
    std::size_t inked = 0UZ;
    for (std::size_t pixel = 3UZ; pixel < image.rgba.size(); pixel += 4UZ) {
        inked += image.rgba[pixel] > 128U ? 1UZ : 0UZ;
    }
    return inked;
}

} // namespace

// Ground truth: TeX's typesetting rules and glyph shapes, never a stored picture (counters are holes, fractions stack)
const suite<"Formula"> formulaTests = [] {
    "a formula rasterises to something with ink in it"_test = [] {
        const auto formula = renderFormula("x^2 + y^2 = z^2", 48.0f, kOpaqueWhite, false);
        expect(formula.has_value()) << (formula.has_value() ? std::string{} : formula.error());
        if (!formula.has_value()) {
            return;
        }
        expect(gt(formula->width, 0U));
        expect(gt(formula->height, 0U));
        expect(eq(formula->rgba.size(), static_cast<std::size_t>(formula->width) * formula->height * 4UZ));
        expect(gt(inkedPixels(formula.value()), 100UZ)) << "the bitmap came back blank";
        expect(gt(formula->width, formula->height)) << "this equation is wider than it is tall";
        expect(gt(formula->baseline, 0.0f));
        expect(lt(formula->baseline, static_cast<float>(formula->height)));
    };

    "a glyph with a counter keeps its hole"_test = [] {
        // outlines go to plutovg because a draw list fills one simple polygon, so a zero would come out solid
        const auto zero = renderFormula("0", 96.0f, kOpaqueWhite, false);
        expect(zero.has_value()) << (zero.has_value() ? std::string{} : zero.error());
        if (!zero.has_value()) {
            return;
        }
        const Formula&      image   = *zero;
        const std::uint32_t middleY = image.height / 2U;
        expect(lt(alphaAt(image, image.width / 2U, middleY), std::uint8_t{64})) << "the centre of a zero is filled in, so holes are being ignored";

        std::size_t crossings = 0UZ;
        bool        inside    = false;
        for (std::uint32_t x = 0U; x < image.width; ++x) {
            const bool ink = alphaAt(image, x, middleY) > 128U;
            crossings += ink && !inside ? 1UZ : 0UZ;
            inside = ink;
        }
        expect(eq(crossings, 2UZ)) << "a horizontal cut through the middle of a zero crosses its stroke exactly twice";
    };

    "a fraction is taller than the things it is made of"_test = [] {
        const auto plain    = renderFormula("1", 48.0f, kOpaqueWhite, false);
        const auto fraction = renderFormula("\\frac{1}{2}", 48.0f, kOpaqueWhite, false);
        expect(plain.has_value() && fraction.has_value());
        if (!plain.has_value() || !fraction.has_value()) {
            return;
        }
        // Ground truth: TeX sets numerator and denominator at script size, about 0.7, around a rule with a gap
        expect(gt(fraction->height, plain->height * 3U / 2U)) << "the fraction was not stacked";
    };

    "display style sets a sum's limits above and below it"_test = [] {
        const auto text    = renderFormula("\\sum_{i=1}^{n} i", 48.0f, kOpaqueWhite, false);
        const auto display = renderFormula("\\sum_{i=1}^{n} i", 48.0f, kOpaqueWhite, true);
        expect(text.has_value() && display.has_value());
        if (!text.has_value() || !display.has_value()) {
            return;
        }
        // Ground truth: TeX's rule -- the formula gets taller and narrower when its limits move above and below
        expect(gt(display->height, text->height)) << "display style did not grow the operator";
        expect(lt(display->width, text->width)) << "display style did not stack the limits";
    };

    "the colour asked for is the colour drawn"_test = [] {
        const auto red = renderFormula("A", 64.0f, kOpaqueRed, false);
        expect(red.has_value());
        if (!red.has_value()) {
            return;
        }
        bool sawRed = false;
        for (std::size_t pixel = 0UZ; pixel + 3UZ < red->rgba.size(); pixel += 4UZ) {
            sawRed = sawRed || (red->rgba[pixel + 3UZ] > 200U && red->rgba[pixel] > 200U && red->rgba[pixel + 1UZ] < 60U && red->rgba[pixel + 2UZ] < 60U);
        }
        expect(sawRed) << "the glyph was not drawn in the colour that was asked for";
    };

    "a formula that yields nothing comes back as a message"_test = [] {
        const auto broken = renderFormula("\\begin{matrix}", 48.0f, kOpaqueWhite, false); // an environment that is opened and never closed
        expect(!broken.has_value()) << "a formula with no extent must not pretend to have rendered";
        if (!broken.has_value()) {
            expect(!broken.error().empty()) << "the author needs to be told what went wrong";
        }
        expect(!renderFormula("", 48.0f, kOpaqueWhite, false).has_value());
    };

    "a formula whose command needs a font that is not loaded is caught, not fatal"_test = [] {
        // `\mathcal` wants a family that is not loaded, so the engine throws; Emscripten must generate the catch
        const auto thrown = renderFormula("\\mathcal{F}", 48.0f, kOpaqueWhite, false);
        expect(!thrown.has_value()) << "an unsupported command must not pretend to have rendered";
        if (!thrown.has_value()) {
            expect(!thrown.error().empty()) << "the author needs to be told what went wrong";
        }
    };

    "a formula larger than a bitmap may be is refused with its size, not drawn"_test = [] {
        const auto huge = renderFormula("\\rule{2000em}{1em}", 48.0f, kOpaqueWhite, false); // 2000 em at 48 px: 96000 px wide
        expect(!huge.has_value()) << "plutovg makes no surface this wide";
        if (!huge.has_value()) {
            expect(huge.error().contains("px")) << huge.error();
        }
    };

    "a formula that defines a command, an environment, a column type or a colour, is longer than 4 KiB or nests braces deeper than 64 is refused, as MicroTeX keeps definitions and parses groups by recursion"_test = [] {
        const auto nested = [](std::size_t depth) { return std::string(depth, '{') + "x" + std::string(depth, '}'); };
        expect(renderFormula(nested(64UZ), 48.0f, kOpaqueWhite, false).has_value());
        for (const std::string& refused : {std::string{"\\newcommand{\\half}{\\frac{1}{2}}\\half"}, std::string{"\\renewcommand{\\alpha}{x}\\alpha"}, std::string{"\\DeclareMathOperator{\\half}{half}\\half"}, std::string{"\\renewenvironment{matrix}{(}{)}x"}, std::string{"\\newcolumntype{y}{c}x"}, std::string{"\\definecolor{red}{rgb}{0,0,1}x"}, nested(65UZ), "x" + std::string(4096UZ, '+')}) {
            const auto formula = renderFormula(refused, 48.0f, kOpaqueWhite, false);
            expect(!formula.has_value() && !formula.error().empty()) << refused.substr(0UZ, 40UZ);
        }
    };

    "an unknown command is set as text rather than refused"_test = [] {
        // the engine does not reject an unknown command, it typesets its name
        const auto unknown = renderFormula("\\unknownmacro", 48.0f, kOpaqueWhite, false);
        expect(unknown.has_value());
        if (unknown.has_value()) {
            expect(gt(inkedPixels(unknown.value()), 100UZ));
        }
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
