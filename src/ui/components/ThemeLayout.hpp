#ifndef OPENDIGITIZER_UI_COMPONENTS_THEME_LAYOUT_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_THEME_LAYOUT_HPP_

#include "../layout/SvgLayout.hpp"

#include <gnuradio-4.0/algorithm/fileio/FileIo.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace gr::od::components {

[[nodiscard]] layout::SvgLayout     readAndParseLayout(std::string_view svgFilePath);
void                                printLayoutWarningsOnce(std::span<const std::string> warnings);
[[nodiscard]] std::optional<ImRect> rectOfWidgetInPlacedLayout(const layout::SvgLayout& svgLayout, const layout::NodeRegionRects& placed, std::string_view widget);
[[nodiscard]] bool                  isWidgetPlaced(const layout::SvgLayout& svgLayout, const layout::NodeRegionRects& placed, std::string_view widget);

enum class LayoutCondition { Editable, HasSession, HasStatusBarBlocks, ShowToolbar, Compact, IsLandscape, HasVisibleSettings };

struct LayoutAndPlacement {
    const layout::SvgLayout& svgLayout;
    layout::NodeRegionRects  placed;
};

void drawPlacedLayout(const layout::SvgLayout& svgLayout, const layout::NodeRegionRects& placed, const std::function<void(std::size_t, const ImRect&)>& drawWidgetOfNode);

class LayoutOfUri {
public:
    LayoutOfUri(std::string_view defaultLayoutPath, std::string_view requiredWidget);
    [[nodiscard]] const layout::SvgLayout& defaultLayout() const noexcept { return _defaultLayout; }
    [[nodiscard]] const layout::SvgLayout& layoutOfUri(std::string_view uri); // returns the default layout if failure, or if still isReading()
    [[nodiscard]] LayoutAndPlacement       place(const layout::SvgLayout& svgLayout, std::span<const LayoutCondition> conditionsThatHold, const ImRect& root, const layout::PreferredSizes& preferredSizes) const;
    [[nodiscard]] bool                     isReading() const noexcept { return _reader.has_value(); }

private:
    void startReading(std::string_view uri);
    void receiveBytes();
    void acceptLayoutText(std::string_view svgText);

    layout::SvgLayout                            _defaultLayout;
    std::string_view                             _requiredWidget;
    std::string                                  _uri;
    std::optional<gr::algorithm::fileio::Reader> _reader;
    std::string                                  _bytes;
    std::optional<std::string>                   _readError;
    std::optional<layout::SvgLayout>             _layout; // empty == default layout
};

} // namespace gr::od::components

#endif
