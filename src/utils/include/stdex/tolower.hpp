#ifndef OPENDIGITIZER_UTILS_TOLOWER_H
#define OPENDIGITIZER_UTILS_TOLOWER_H

#include <algorithm>
#include <cctype>
#include <ranges>
#include <string>
#include <string_view>

namespace digitizer::utils {
/// std::tolower but it does not exhibit undefined behavior when the char is not representable in an unsigned char
inline char safe_tolower(char character) { //
    return static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
}

/// `text` with its letters in upper case
inline std::string to_upper_copy(std::string_view text) {
    std::string result(text);
    std::ranges::transform(result, result.begin(), [](char character) { return static_cast<char>(std::toupper(static_cast<unsigned char>(character))); });
    return result;
}

inline bool case_insensitive_compare(char lhs, char rhs) { return digitizer::utils::safe_tolower(lhs) == digitizer::utils::safe_tolower(rhs); }

inline auto case_insensitive_search(const auto& haystack, const auto& needle) { return std::ranges::search(haystack, needle, case_insensitive_compare); }

inline auto case_insensitive_contains(const auto& haystack, const auto& needle) {
    if (needle.empty()) {
        return true;
    }

    return !case_insensitive_search(haystack, needle).empty();
}

} // namespace digitizer::utils

#endif
