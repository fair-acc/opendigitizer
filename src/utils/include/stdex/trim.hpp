#ifndef OPENDIGITIZER_UTILS_TRIM_H
#define OPENDIGITIZER_UTILS_TRIM_H

#include <string_view>

namespace digitizer::utils {

/// `text` without the whitespace at its start and at its end
[[nodiscard]] constexpr std::string_view trimWhitespace(std::string_view text) {
    constexpr std::string_view kWhitespace = " \t\n\v\f\r";
    const std::size_t          first       = text.find_first_not_of(kWhitespace);
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(kWhitespace) - first + 1UZ);
}

} // namespace digitizer::utils

#endif
