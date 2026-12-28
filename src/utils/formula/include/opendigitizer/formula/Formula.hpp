#ifndef OPENDIGITIZER_FORMULA_FORMULA_HPP
#define OPENDIGITIZER_FORMULA_FORMULA_HPP

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace opendigitizer::formula {

struct Formula {
    std::uint32_t             width  = 0U;
    std::uint32_t             height = 0U;
    std::vector<std::uint8_t> rgba; // row by row, not premultiplied
    /// measured down from the top of the bitmap, so an inline formula sits on the text baseline
    float baseline = 0.0f;
};

/// a LaTeX formula laid out by MicroTeX at `pixels` and rasterised; `rgba` is ImGui's 0xAABBGGRR, `display` TeX's display style (`$$...$$`)
/// never throws: what MicroTeX cannot parse comes back as its message, as does a formula that defines a command (MicroTeX keeps those for the process),
/// is longer than 4 KiB or nests its braces deeper than 64
[[nodiscard]] std::expected<Formula, std::string> renderFormula(std::string_view latex, float pixels, std::uint32_t rgba, bool display);

} // namespace opendigitizer::formula

#endif // OPENDIGITIZER_FORMULA_FORMULA_HPP
