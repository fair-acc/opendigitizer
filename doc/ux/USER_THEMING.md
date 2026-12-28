# Theming the opendigitizer UI

A theme has two parts:

1. **Values** in a YAML document: colours, roundings, paddings, typefaces, flow-graph and chart styling.
2. **Layouts** in an SVG file named by `layouts.file`: where the header, page, status bar, flow-graph tabs and block
   panel go, and the frame drawn around them. Without it, the Default layout is used.

## Choosing a theme

Bundled: Default, Aurora, Graphite, Benchtop, Neon Dusk, LCARS, each light and dark.

| Where       | How                                                                                                         |
| ----------- | ----------------------------------------------------------------------------------------------------------- |
| UI          | Developer menu (gears, top right, while editable): sun/moon toggles the mode, the brush opens **Themes**.   |
| Environment | `DIGITIZER_THEME=<name\|path\|URL>`, `DIGITIZER_DARK_MODE=true\|false`.                                     |
| Browser URL | `?theme=LCARS` or `#theme=LCARS` (fragment wins), `darkMode[=true\|false]`; a relative `*.yaml` is fetched. |
| Not set     | Default; the mode follows the desktop or `prefers-color-scheme`.                                            |

The dialog's choice is kept in `.selected-theme.yaml` and restored at start; the environment or URL overrides it
(`Default` counts as unset). A missing mode falls back to the other mode, a missing theme to Default.

## Where themes live

| Kind     | Location                                                                                                 |
| -------- | -------------------------------------------------------------------------------------------------------- |
| Bundled  | `src/ui/assets/themes/<Name>.<mode>.yaml`, compiled in.                                                  |
| User     | `${XDG_CONFIG_HOME:-~/.config}/opendigitizer/themes/<slug>.<mode>.yaml`; in the browser, `localStorage`. |
| External | A path or URL given as the theme; listed, never written.                                                 |

A user theme with a bundled name is listed as `<name> (user)`. Of two files with the same name and mode, the newer wins.
Broken files are listed under _Problems loading themes_.

## Themes without layouts

A document is a header (`schema: 1`, `name`, `mode: light|dark`) plus any subset of keys; every other key comes from
Default of the same mode. Excerpt of `Graphite.dark.yaml`:

```yaml
schema: 1
name: Graphite
mode: dark
ramps:
  gray: { 50: "#101419", 200: "#202A33" }
  blue: { 400: "#46C9D4", 600: "#2A9AA4" }
palette:
  highlights: ["@blue.400", "@orange.500", "@green.500", "@blue.600"]
colors:
  imgui: { ChildBg: "@gray.200", TabSelected: "@blue.400" }
style:
  imgui: { windowRounding: 8, childRounding: 8 }
flowgraph:
  graphPreviewStyle: bottomDock
  nodeRounding: 4
```

**Colours:** `"#RRGGBB[AA]"`, `"@ramp.step"`, `"@ramp.step/NN%"` or `"@ramp.step/#NN"` (alpha replaced), `text` (some
`palette.*` keys), `auto` (`colors.implot.*`). Ramps (`gray`, `blue`, `red`, `orange`, `green`, `magenta`) hold literal
colours; changing a step changes every key that refers to it, inherited keys included. Lists replace as a whole.

**Keys** (312; all listed in the Themes dialog's Form tab and in `Default.dark.yaml`):

| Group                      | Holds                                                                                            |
| -------------------------- | ------------------------------------------------------------------------------------------------ |
| `ramps.*`                  | colour ramps                                                                                     |
| `palette.*`                | own colours: `chart`, `flowgraph`, `header`, `highlights`, `status`, `widget`, `window`, …       |
| `colors.imgui.*`           | ImGui colours by ImGui name                                                                      |
| `colors.implot.*`          | ImPlot colours by ImPlot name                                                                    |
| `style.imgui.*`            | ImGui roundings, paddings, spacings                                                              |
| `widget.*`                 | widget variant (`native`, `spectrum`), slider, combo, keypad, notification geometry, splitter    |
| `titleStyle.*`             | header title typeface, case, `capitalsFillHeight`                                                |
| `tabLabelStyle.*`          | tab label typeface, `fontScale`, alignment                                                       |
| `flowgraph.*`              | node and link geometry, graph previews (`graphPreviewStyle`: `disabled`, `inline`, `bottomDock`) |
| `chartStyle.*`             | line widths, alphas, grid, background, markers                                                   |
| `dashboardStyle.*`         | panes, legend swatches, status dots                                                              |
| `openDashboardPageStyle.*` | dashboard previews                                                                               |
| `layouts.file`             | the SVG layout file                                                                              |

Block glyphs use three tones: `currentColor` takes the text colour, GR4's placeholders `#1a73e8` and `#d9480f` take
`palette.flowgraph.glyphAccent` and `glyphSecondAccent`.
The branches of a case region take `palette.flowgraph.caseLanes` in turn for their lane's border, label and fill.

Font files and sizes are not themeable. Numbers are clamped to their range; unknown keys and bad values are dropped with
a warning.

**Saving:** the Themes dialog writes only what differs from Default, so a theme follows later changes to Default.

**Themes dialog:** _Available themes_ selects, switches mode, exports and deletes user themes. _Edit theme_ has a
**Form** (✖ unsets a key; changes preview live) and a **YAML** tab (validated while typing); _Save as a new theme_ stores
it under its `name:` and `mode:`.

## Themes with SVG layouts

```yaml
layouts:
  file: "embedded:assets/layouts/lcars/LCARS.svg"
```

`embedded:` names a compiled-in asset; anything else is a path below the theme document's directory (no absolute paths,
URLs, `..` above it, `:`, `\`, `%`, `#`). In the browser, a custom layout is `embedded:` or served beside an external
theme document. Up to 4 MiB.

### Layout ids

| `id`            | Placed in                         | Required widget         | Without it |
| --------------- | --------------------------------- | ----------------------- | ---------- |
| `mainWindow`    | the window                        | `page`                  | Default's  |
| `flowgraphPage` | the Flowgraph page                | `flowgraphTabContents`  | Default's  |
| `blockPanel`    | the selected block's panel        | `blockPropertiesEditor` | Default's  |
| `popupFrame`    | the frame around popups and menus | `popupContents`         | no frame   |

If the current conditions hide the required widget, Default is used for that frame.

**Variants**, first match wins (`P` = `Charts`, `Flowgraph` or `Dashboards`): when compact, `Name_P_Compact.svg`, then
`Name_Compact.svg`; then `Name_P.svg`; then the layout's own file (`Name_MainWindow.svg`, `Name_FlowgraphPage.svg`,
`Name_BlockPanel.svg`, `Name_PopupFrame.svg`); then `Name.svg`. Compact turns on below 600 px on the shorter side and off
at 640 px.

### Widgets

Other `data-widget` names reserve space and draw nothing.

- **`mainWindow`:** `page`, `menuButton`, `logo`, `title`, `clock`, `developerMenu`, `dashboardPageTab`,
  `flowgraphPageTab`, `openDashboardPageTab`, `toolbar`, `trafficLights`, `logPreview`, `statusBarBlocks`, `version`.
- **`flowgraphPage`:** `flowgraphLocalTab`, `flowgraphYamlTab`, `flowgraphTabContents`.
- **`blockPanel`:** `closeCountdown`, `blockNeighboursPreview`, `blockTitle` (the editor then omits its own name line),
  `blockPropertiesEditor`.
- **`popupFrame`:** `popupContents`.

### Snapshots

Rendered with the UI's own layout code; dark mode, editable, toolbar and status bar shown.

- **Cyan:** widget regions, labelled by widget name. **Yellow:** nodes with an `id`. **Faint:** spacers.
- **Magenta / green:** `x` / `y` stretch bands of drawn layouts, labelled with drawn and placed length.
- Assumed, not computed: the block panel is 26 % of the tab contents, the neighbours preview 180×90 px.

| Default `mainWindow`, 1600×1000                                 | LCARS `mainWindow`, 1600×1000                               |
| --------------------------------------------------------------- | ----------------------------------------------------------- |
| ![Default mainWindow](theming/default_mainWindow_1600x1000.png) | ![LCARS mainWindow](theming/lcars_mainWindow_1600x1000.png) |

| Default `flowgraphPage`                                               | LCARS `flowgraphPage`                                             |
| --------------------------------------------------------------------- | ----------------------------------------------------------------- |
| ![Default flowgraphPage](theming/default_flowgraphPage_1600x1000.png) | ![LCARS flowgraphPage](theming/lcars_flowgraphPage_1600x1000.png) |

| Aurora `mainWindow`, 1600×1000                                | Aurora `flowgraphPage`, drawn                                       |
| ------------------------------------------------------------- | ------------------------------------------------------------------- |
| ![Aurora mainWindow](theming/aurora_mainWindow_1600x1000.png) | ![Aurora flowgraphPage](theming/aurora_flowgraphPage_1600x1000.png) |

| Default `blockPanel`                                            | LCARS `blockPanel`                                          | Default compact, 412×915                                                      | `LCARS_Compact.svg`, 412×915                                              |
| --------------------------------------------------------------- | ----------------------------------------------------------- | ----------------------------------------------------------------------------- | ------------------------------------------------------------------------- |
| ![Default blockPanel](theming/default_blockPanel_1600x1000.png) | ![LCARS blockPanel](theming/lcars_blockPanel_1600x1000.png) | ![Default compact mainWindow](theming/default_mainWindow_compact_412x915.png) | ![LCARS compact mainWindow](theming/lcars_mainWindow_compact_412x915.png) |

| LCARS at 1920×1080, bands only                                        | `LCARS_PopupFrame.svg`, 520×330                            |
| --------------------------------------------------------------------- | ---------------------------------------------------------- |
| ![LCARS stretch bands](theming/lcars_mainWindow_guides_1920x1080.png) | ![LCARS popup frame](theming/lcars_popupFrame_520x330.png) |

### Attributes

Elements with a `data-*` attribute below are layout nodes, nested as in the SVG; the `<svg id="…">` is the root.

| Attribute                             | Meaning                                                                                     |
| ------------------------------------- | ------------------------------------------------------------------------------------------- |
| `data-widget="name"`                  | the widget's region; no children                                                            |
| `data-display-mode`                   | `vbox`, `hbox`, `grid` or `stack` (default for nodes with children, with a warning)         |
| `data-grid-rows`, `data-grid-columns` | comma-separated track sizes; unlisted rows fit their content                                |
| `data-h-size`, `data-v-size`          | `content` (default), `auto` (equal share of the rest), `<N>px`, `<N>%` of the parent        |
| `data-aspect-ratio="square"`          | width = height                                                                              |
| `data-align-in="parent"`              | centred on the parent's centre, as far as its track allows                                  |
| `data-display-conditions="a,!b"`      | shown only while all hold                                                                   |
| `data-fill-color="key"`               | leaf decoration in a palette (`highlights.0`) or ImGui (`imgui.WindowBg`) colour            |
| `data-text-color="key"`               | text colour of the widgets inside; inherited                                                |
| `data-statusbar`                      | the status bar: slides out unless held (pending warning, open log, pointer near the bottom) |
| `data-stretch="x\|y\|xy"`             | a stretch band; makes the layout a drawing                                                  |
| `data-share="N%"`                     | a band's share of the growth                                                                |

Across a box, `auto` fills the parent and other sizes are centred. Children that do not fit run past their parent; the UI
clips widgets to it.

**Conditions:** `editable`, `compact`, `isLandscape` (the region is wider than tall), and in `mainWindow` only
`showToolbar`, `statusBarShown`, `hasStatusBarBlocks`. Unknown conditions, and every condition in a popup frame, are
false.

### Solved layouts

Without bands, the `data-*` sizes alone place the nodes; the SVG geometry is ignored. A solved layout has no aspect ratio
of its own: heights are solved first, then widths, so `data-aspect-ratio="square"` can follow a height. Use
`isLandscape` or a `_Compact` file for a different arrangement per shape. Default `flowgraphPage`, shortened:

```xml
<svg id="flowgraphPage" data-display-mode="vbox">
  <g data-display-mode="hbox" data-h-size="auto">
    <g data-widget="flowgraphLocalTab"/>
    <g data-h-size="6px"/>
    <g data-widget="flowgraphYamlTab"/>
  </g>
  <g data-v-size="6px"/>
  <g data-widget="flowgraphTabContents" data-h-size="auto" data-v-size="auto"/>
</svg>
```

A decoration's shape (`<rect>`, `<path>`, …) is stretched onto its node and tinted, e.g. an LCARS band end:

```xml
<path data-fill-color="highlights.1" data-aspect-ratio="square" data-v-size="auto" d="M0,0 H16 A16,16 0 0 1 16,32 H0 Z"/>
```

### Drawings and stretching

A layout with any `data-stretch` band is a **drawing**, drawn as it is (LCARS, Aurora, Graphite, Benchtop, Neon Dusk).
Regions are elements with a `data-display-mode` and an `x`, `y`, `width`, `height`; their children are solved inside
them. Parts with `data-fill-color` are recoloured, and hidden when their conditions fail. Bands are not drawn.

```xml
<svg id="mainWindow" width="1600" height="1000">
  <rect id="stretchAcross" data-stretch="x" x="180" y="0" width="1400" height="1000"/>
  <rect id="stretchDown" data-stretch="y" x="0" y="330" width="1600" height="570"/>
  <path id="upperBand" data-fill-color="highlights.0" d="…"/>
  <svg id="pageArea" data-display-mode="vbox" x="158" y="70" width="1432" height="886"> … </svg>
</svg>
```

How a drawing of size `W×H` fills a `w×h` area:

- **Axes are independent.** There is no uniform scaling: a different aspect ratio only widens the `x` bands or lengthens
  the `y` bands; nothing is letterboxed.
- **Outside the bands the picture keeps its drawn pixels.** Corners and band ends keep their size at any window size, so
  what a band crosses must not change along its axis.
- **The growth `w − W` is split among the axis's bands:** by `data-share`; what the shares leave goes to the other bands
  in proportion to their drawn length. Shares above 100 %, or shares on every band, are scaled to 100 %. LCARS at
  1920×1080: the one `x` band takes all 320 px, the `y` band all 80 px. The popup frame's `y` bands share 44/12/44 %, so
  its middle band stays centred.
- **Shrinking:** a band shrinks to zero at most; below the size of the fixed parts the whole axis is compressed in
  proportion.
- **Regions move with the picture:** each edge maps like any other point, then the region's widgets are solved inside.
- **Preferred size** (e.g. of a popup frame): bands at zero, grown until every region holds its content.

`data-h-size`, `data-v-size`, `data-aspect-ratio` and
`data-align-in` on a drawing's own elements are ignored with a warning.

### Editing in Inkscape

- Set `data-*` in the XML Editor (Ctrl+Shift+X).
- Copy a bundled layout folder from `src/ui/assets/layouts/` with its `_Compact`/`_PopupFrame` files, rename them
  consistently, and point `layouts.file` at the base file.
- Start a solved layout from `Default.svg`, a drawing from `LCARS.svg`: one band per axis over what may stretch, one
  region per group of widgets.
- `qa_LcarsTheme` checks the required widgets under every combination of `editable`, `hasStatusBarBlocks`,
  `showToolbar`, `isLandscape`.

Rejected (Default used instead): `<image>`, external `href`s, more than 64 `<use>`, 4096 elements or 256 nesting levels.
Other problems are logged once as `layout …` warnings with file and line, and the layout is still used.
