#ifndef OPENDIGITIZER_UI_LCARS_APP_FRAME_HPP
#define OPENDIGITIZER_UI_LCARS_APP_FRAME_HPP

#include <string_view>

#include <imgui.h>
#include <imgui_internal.h>

#include "GraphSession.hpp"
#include "StatusBarView.hpp"
#include "common/ViewMode.hpp"
#include "components/AppHeader.hpp"

namespace gr::od {

struct LcarsAppFrameParameters {
    components::AppHeader& header; // its callbacks switch the page, and it adds the developer menu's buttons
    StatusBarView&         statusBar;
    GraphSession*          session; // nullptr: the status bar's blocks are not drawn
    std::string_view       title;
    ViewMode               shownMode;
    bool                   editable; // false: the dashboard is locked, the page tabs and the developer menu are inert
};

/// The LCARS theme's frame around the application, drawn into the current window in place of the header and the status
/// bar: a band along the top, down the left side and along the bottom.
///
/// The top band holds the title, the clock and the developer menu, the left band a tab for each page, and the bottom
/// band the log level dots, the latest warning or error, the status bar's blocks and the version.
/// @returns the screen rectangle inside the frame, for the toolbar and the page
ImRect drawLcarsAppFrame(const LcarsAppFrameParameters& parameters);

} // namespace gr::od

#endif
