#ifndef OPENDIGITIZER_UI_BLOCKS_CHARTGLYPH_HPP
#define OPENDIGITIZER_UI_BLOCKS_CHARTGLYPH_HPP

#include <gnuradio-4.0/meta/utils.hpp>

namespace gr::od::glyph { // in the style of gr::glyph (gnuradio-4.0/BlockGlyphs.hpp), for what it lacks

inline constexpr gr::meta::fixed_string kChart = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="6 6 36 36" fill="none" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"><path d="M10 8v30h30" stroke="currentColor"/><path d="M14 31l6 -9 6 5 6 -13 6 6" stroke="#1a73e8"/></svg>)svg";

} // namespace gr::od::glyph

#endif // OPENDIGITIZER_UI_BLOCKS_CHARTGLYPH_HPP
