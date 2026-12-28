#ifndef OPENDIGITIZER_MARKDOWN_SLICE_HPP
#define OPENDIGITIZER_MARKDOWN_SLICE_HPP

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace opendigitizer::markdown {

/// `text.substr(from, count)` for `noexcept` code: equal to it inside the text, an empty view for a start past the end
/// where `substr` throws `std::out_of_range`
[[nodiscard]] constexpr std::string_view slice(std::string_view text, std::size_t from, std::size_t count = std::string_view::npos) noexcept {
    if (from > text.size()) {
        return {};
    }
    return {text.data() + from, std::min(count, text.size() - from)};
}

/// `text` without the white space at either end
[[nodiscard]] constexpr std::string_view trim(std::string_view text) noexcept {
    constexpr std::string_view kBlank = " \t\n\r\f\v";
    const std::size_t          first  = text.find_first_not_of(kBlank);
    return first == std::string_view::npos ? std::string_view{} : std::string_view{text.data() + first, text.find_last_not_of(kBlank) - first + 1UZ};
}

} // namespace opendigitizer::markdown

#endif // OPENDIGITIZER_MARKDOWN_SLICE_HPP
