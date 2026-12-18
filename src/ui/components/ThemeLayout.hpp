#ifndef OPENDIGITIZER_UI_COMPONENTS_THEME_LAYOUT_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_THEME_LAYOUT_HPP_

#include "../layout/SvgLayout.hpp"

#include <gnuradio-4.0/algorithm/fileio/FileIo.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>

namespace gr::od::components {

inline constexpr std::size_t kMaxLayoutBytes = 4UZ << 20UZ;

/// `svgFilePath` of an embedded file, followed by "#" and an id to take the <svg> of that id
[[nodiscard]] layout::SvgLayout     readAndParseLayout(std::string_view svgFilePath);
[[nodiscard]] bool                  hasNodeOfWidget(const layout::SvgLayout& svgLayout, std::string_view widget);
[[nodiscard]] std::optional<ImRect> rectOfWidgetInPlacedLayout(const layout::SvgLayout& svgLayout, const layout::NodeRegionRects& placed, std::string_view widget);
[[nodiscard]] bool                  isWidgetPlaced(const layout::SvgLayout& svgLayout, const layout::NodeRegionRects& placed, std::string_view widget);

enum class LayoutCondition { editable, hasStatusBarBlocks, showToolbar, compact, isLandscape, statusBarShown };

struct LayoutAndPlacement {
    const layout::SvgLayout& svgLayout;
    layout::NodeRegionRects  placed;
};

void drawPlacedLayout(const layout::SvgLayout& svgLayout, const layout::NodeRegionRects& placed, const std::function<void(std::size_t, const ImRect&)>& drawWidgetOfNode);

struct LayoutOfUri {
    layout::SvgLayout                            _defaultLayout;
    std::string                                  _requiredWidget;
    std::string                                  _uri;
    std::optional<gr::algorithm::fileio::Reader> _reader;
    std::string                                  _bytes;
    std::optional<std::string>                   _readError;
    std::optional<layout::SvgLayout>             _layout; // empty: the default layout
    std::set<std::string, std::less<>>           _reportedWarnings;
    bool                                         _isFileOptional = false;
    bool                                         _isIdOptional   = false;

    LayoutOfUri(std::string_view defaultLayoutPath, std::string_view requiredWidget);

    [[nodiscard]] const layout::SvgLayout& defaultLayout() const noexcept { return _defaultLayout; }
    [[nodiscard]] const layout::SvgLayout& layoutOfUri(std::string_view uri); // the default layout while reading or after a failure
    [[nodiscard]] const layout::SvgLayout& layoutOfCurrentUri();
    /// `compact` and `isLandscape` hold where the application and `root` are so, whether listed or not
    [[nodiscard]] LayoutAndPlacement place(const layout::SvgLayout& svgLayout, std::span<const LayoutCondition> conditionsThatHold, const ImRect& root, const layout::PreferredSizes& preferredSizes);
    [[nodiscard]] bool               isReading() const noexcept { return _reader.has_value(); }
    [[nodiscard]] bool               hasLayoutOfUri() const noexcept { return _layout.has_value(); }

    void startReading(std::string_view uri);
    void receiveBytes();
    void acceptLayoutText(std::string_view svgText);
    void reportWarningsOnce(std::span<const std::string> warnings);
};

inline constexpr std::string_view kDefaultLayoutsPath = "assets/layouts/Default.svg";

enum class LayoutIdIs { required, optional };

/// The layout of `id` of the theme: the <svg> of that id in the first of these files beside "Name.svg" of LookAndFeel::layouts.file
/// that has one, for the page P of gAppState.shownPageLabel: in the compact layout "Name_P_Compact.svg", "Name_Compact.svg", "Name_P.svg",
/// otherwise "Name_P.svg"; then the file of the id alone, "Name_PopupFrame.svg" for "popupFrame", which is the layout as a whole;
/// then "Name.svg" itself. The default layout where none has one, and while they are read.
struct LayoutOfTheme {
    struct Variant {
        std::string_view page; // empty: of every page
        bool             isCompact = false;

        auto operator<=>(const Variant&) const = default;
    };

    std::string                    _id;
    LayoutOfUri                    _baseFile;
    LayoutOfUri                    _ownFile;
    std::map<Variant, LayoutOfUri> _variants;
    std::string                    _layoutsUri;
    std::string                    _baseFileUri;

    LayoutOfTheme(std::string_view id, LayoutIdIs idIs, std::string_view defaultLayoutsPath, std::string_view requiredWidget);

    [[nodiscard]] const layout::SvgLayout& layout();
    [[nodiscard]] const layout::SvgLayout& defaultLayout() const noexcept { return _baseFile.defaultLayout(); }
    [[nodiscard]] LayoutAndPlacement       place(const layout::SvgLayout& svgLayout, std::span<const LayoutCondition> conditionsThatHold, const ImRect& root, const layout::PreferredSizes& preferredSizes) { return _baseFile.place(svgLayout, conditionsThatHold, root, preferredSizes); }
    [[nodiscard]] bool                     isReading() const;
};

inline constexpr std::string_view kPopupContentsWidget = "popupContents";

struct ThemeLayouts {
    LayoutOfTheme mainWindow{"mainWindow", LayoutIdIs::required, kDefaultLayoutsPath, "page"};
    LayoutOfTheme popupFrame{"popupFrame", LayoutIdIs::optional, "", kPopupContentsWidget};
    LayoutOfTheme blockPanel{"blockPanel", LayoutIdIs::optional, kDefaultLayoutsPath, "blockPropertiesEditor"};
    LayoutOfTheme flowgraphPage{"flowgraphPage", LayoutIdIs::optional, kDefaultLayoutsPath, "flowgraphTabContents"};
};

[[nodiscard]] ThemeLayouts& themeLayouts();

/// "Name.svg" -> "Name_Page_Compact.svg", without the parts of an empty `page` and of `isCompact` false
[[nodiscard]] std::string variantOfLayoutsUri(std::string_view uri, std::string_view page, bool isCompact);

} // namespace gr::od::components

#endif
