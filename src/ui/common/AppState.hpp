#ifndef OPENDIGITIZER_UI_APPSTATE_HPP
#define OPENDIGITIZER_UI_APPSTATE_HPP

#include <chrono>
#include <cstddef>
#include <optional>
#include <string_view>

enum class WindowMode { FULLSCREEN, MAXIMISED, MINIMISED, RESTORED };

namespace gr::od {

enum class GraphPreviewStyle { Disabled, Inline, BottomDock };

/// Auto: angled where a link needs at most two bends and no block is in its way, curved elsewhere
enum class LinkStyle { Curved, Angled, Auto };

/// what a move into or out of a stacked row of a case, or a link across its region's border from there, does: it changes one branch, which then leaves its stack
enum class OneOfStackedEdit { ShownBranch, Refuse, Ask };

inline constexpr std::size_t kMaxGraphPreviewCount = 16UZ;

/// the application's state that widgets read; LookAndFeel holds only the look
struct AppState {
    WindowMode                       windowMode = WindowMode::RESTORED;
    std::chrono::milliseconds        execTime{}; // to handle the events and draw one frame
    bool                             prototypeMode = false;
    bool                             compact       = false;
    bool                             portrait      = false;
    bool                             editable      = true;
    std::string_view                 shownPageLabel;
    std::optional<GraphPreviewStyle> graphPreviewStyle;    // the session's choice, over the theme's
    std::optional<std::size_t>       graphPreviewMaxCount; // the session's choice, over the theme's; 1..kMaxGraphPreviewCount
    OneOfStackedEdit                 oneOfStackedEdit = OneOfStackedEdit::ShownBranch;
    bool                             zoomIntoGroups   = false;
};

inline AppState gAppState;

} // namespace gr::od

#endif // OPENDIGITIZER_UI_APPSTATE_HPP
