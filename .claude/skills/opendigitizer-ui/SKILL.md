---
name: opendigitizer-ui
description: load this when writing or reviewing *any* UI/UX code in opendigitizer, including UI tests
---

All color, layout, timing, and size constants related to UI/UX should go into
LookAndFeel. Always consider whether a UI component will be legible in both
light and dark mode, and under different themes.

## using Dear ImGui

Minimize usage of imgui_internal.h functions, though sometimes they are
unavoidable or make things much shorter, in which case they are fine. If you do
have to use them, though, try to encapsulate and deduplicate the usage as much
as possible (probably just put the call or accessor into a small function)

Minimize usage of the gImGui global context variable- instead of directly
comparing against g.ActiveId, just call `ImGui::IsItemActive()`. Another thing
is using the window, like getting the current window then doing
`window->DC.CursorPos` can be replaced by `ImGui::GetCursorScreenPos()`.

Wherever possible, try to avoid, flag, or at least factor out into separate
functions any instances of logic that is duplicated from ImGui. due to the way
ImGui is, this stuff is often necessary, but becomes a pain when the library is
updated in the project.

Avoid modifying class variables and having non-const draw functions. `void
drawObjectList()` which internally sets `m_selectedObject = ...;` is not great,
it would be preferable to have `Object drawObjectListAndReturnSelected()
const;`.

Try to avoid constants as much as possible, use measurement functions and style
variables to determine the sizing of things, if the thing being sized has a
clear precedent within existing code (for example a button is usually
FrameHeight tall, so get that from the style variables).

## Dear ImGui vs. Imw vs. StyledWidgets vs. ChoiceMenu and when to use them

Dear ImGui provides standard widgets, some of them in Begin/End function pairs,
such as `BeginPopup()`, `EndPopup()`, `Button()`, `MenuItem()`, etc.

Imw (`gr::od::imw`, `Imw.hpp`) is a wrapper around everything that has a
`Begin`/`End` pair to be handled by RAII. So instead of `BeginPopup` and
`EndPopup`, you can do `if (auto popup = imw::Popup(...)) { ... }`.

`StyledWidgets.hpp` defines a bunch of Dear ImGui and imw replacements,
directly in the `gr::od` namespace. Unlike both Dear ImGui and imw, these
widgets respect the LookAndFeel of the application.

Always use things from `StyledWidgets.hpp` when possible, falling back to `imw`
when no override is supplied in `StyledWidgets`, and then finally falling back
to raw `ImGui` calls if all else fails. So the canonical way to open a popup
in opendigitizer is to use `gr::od::Popup`, not `imw::Popup`, with few
exceptions.

There are other miscellaneous customized widgets, which go beyond just styling
the standard Dear ImGui widgets.

- `ChoiceMenu.hpp`: an abstraction around Dear ImGui context menus
  (ImGui::Menu, ImGui::MenuItem, nested Menus, even custom contents like toggle
  switches) which can support sheet popups with submenus, and radial menus.
- `Node.hpp`: an abstraction around `ax::NodeEditor::(Begin|End)Node` which
  supports moving nodes out of the way when one node expands, and maybe other
  improvements in the future as well.

Both of these abstractions are the most specific and should always be preferred
over even `StyledWidgets`.
