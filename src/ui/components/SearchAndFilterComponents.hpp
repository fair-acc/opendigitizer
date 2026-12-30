#ifndef OPENDIGITIZER_UI_COMPONENTS_SEARCH_AND_FILTER_COMPONENTS_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_SEARCH_AND_FILTER_COMPONENTS_HPP_

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace gr::od::components {

namespace detail {
inline constexpr const char* kAddFilterButtonIcon    = "\u{f067}";
inline constexpr const char* kRemoveFilterButtonIcon = "\u{f00d}";
inline constexpr const char* kMatchAllFiltersLabel   = "All filters";
inline constexpr const char* kMatchAnyFilterLabel    = "Any filter";
} // namespace detail

struct TagFilterRow {
    static constexpr const char* kInputId = "##tagFilterInput";

    std::string pendingInput;

    [[nodiscard]] std::optional<std::string> draw(const char* strId, const char* label);
};

struct KeyValueFilterRow {
    static constexpr const char* kKeyInputId   = "##keyValueFilterKeyInput";
    static constexpr const char* kValueInputId = "##keyValueFilterValueInput";

    struct Committed {
        std::string key;
        std::string value;
    };

    std::string pendingKey;
    std::string pendingValue;

    [[nodiscard]] std::optional<Committed> draw(const char* strId);
};

struct DateFilterRow {
    static constexpr const char* kDirectionComboId = "##filterDateDirection";
    static constexpr const char* kBeforeLabel      = "Before";
    static constexpr const char* kAfterLabel       = "After";

    enum class Direction { Before, After };

    struct Committed {
        Direction                                          direction;
        std::chrono::time_point<std::chrono::system_clock> date;
    };

    Direction                                          pendingDirection = Direction::Before;
    std::chrono::time_point<std::chrono::system_clock> pendingDate      = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());

    [[nodiscard]] std::optional<Committed> draw(const char* strId, const char* rowLabel);

    [[nodiscard]] static float rowWidth(const char* rowLabel);
};

[[nodiscard]] std::optional<bool> drawMatchAnyOrAllFiltersCombo(const char* strId, bool requiresAll);

struct SortOption {
    const char* label;
    bool        enabled = true;
};

[[nodiscard]] std::optional<std::size_t> drawSortByCombo(const char* strId, const char* rowLabel, std::span<const SortOption> options, std::size_t currentIndex);

struct SearchSortInput {
    enum class Event {
        none,
        wantsRelevanceSort,
        wantsDefaultSort,
    };

    std::string text;

    [[nodiscard]] Event draw(const char* strId, const char* hint, bool sortingBySearch, float trailingWidth = 0.f);
};

[[nodiscard]] std::optional<std::size_t> drawFilterTags(const char* strId, std::span<const std::string> labels);

} // namespace gr::od::components

#endif
