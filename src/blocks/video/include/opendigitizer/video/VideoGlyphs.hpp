#ifndef OPENDIGITIZER_VIDEO_VIDEOGLYPHS_HPP
#define OPENDIGITIZER_VIDEO_VIDEOGLYPHS_HPP

#include <gnuradio-4.0/meta/utils.hpp>

namespace opendigitizer::video::glyph { // in the style of gr::glyph (gnuradio-4.0/BlockGlyphs.hpp), for what it lacks

inline constexpr gr::meta::fixed_string kCamera = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="6 6 36 36" fill="none" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"><path d="M9 16h8l3 -4h8l3 4h8v20H9ZM30 26a6 6 0 1 1 -12 0a6 6 0 1 1 12 0Z" stroke="currentColor"/></svg>)svg";
inline constexpr gr::meta::fixed_string kCrop   = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="6 6 36 36" fill="none" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"><path d="M15 8v25h25M8 15h25v25" stroke="currentColor"/><path d="M21 21h6v6h-6Z" stroke="#1a73e8"/></svg>)svg";

} // namespace opendigitizer::video::glyph

#endif // OPENDIGITIZER_VIDEO_VIDEOGLYPHS_HPP
