#include "components/ThemeLayout.hpp"
#include "layout/SvgLayout.hpp"

#include <cmrc/cmrc.hpp>

#include <boost/ut.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

using namespace boost::ut;
using namespace gr::od::layout;

CMRC_DECLARE(ui_assets);

namespace {

using enum DisplayMode;

constexpr std::size_t kRootNode = 0UZ;
constexpr LayoutSize  kContent{.kind = LayoutSize::Kind::Content, .value = 0.f};
constexpr LayoutSize  kAuto{.kind = LayoutSize::Kind::Auto, .value = 0.f};

[[nodiscard]] constexpr LayoutSize pixels(float value) { return {.kind = LayoutSize::Kind::Pixels, .value = value}; }
[[nodiscard]] constexpr LayoutSize percent(float value) { return {.kind = LayoutSize::Kind::Percent, .value = value}; }

struct TestLayout {
    SvgLayout         layout;
    std::vector<bool> displayed;

    explicit TestLayout(DisplayMode rootDisplayMode) { addNode(std::nullopt, rootDisplayMode, kAuto, kAuto); }

    std::size_t addNode(std::optional<std::size_t> parent, DisplayMode displayMode, LayoutSize horizontalSize, LayoutSize verticalSize) {
        const std::size_t index = layout.nodes.size();
        LayoutNode&       node  = layout.nodes.emplace_back();
        node.id                 = std::format("node{}", index);
        node.displayMode        = displayMode;
        node.horizontalSize     = horizontalSize;
        node.verticalSize       = verticalSize;
        node.parent             = parent;
        if (parent) {
            layout.nodes[*parent].children.push_back(index);
        }
        displayed.push_back(true);
        return index;
    }

    /// a spacer when `widget` is empty
    std::size_t addWidget(std::size_t parent, std::string_view widget, LayoutSize horizontalSize, LayoutSize verticalSize) {
        const std::size_t index    = addNode(parent, none, horizontalSize, verticalSize);
        layout.nodes[index].widget = widget;
        return index;
    }

    LayoutNode& operator[](std::size_t node) { return layout.nodes[node]; }

    [[nodiscard]] NodeRegionRects place(const ImRect& root, const PreferredSizes& preferredSizes = {}) const { return resolveLayout(layout, displayed, root, preferredSizes); }
    [[nodiscard]] ImVec2          preferredSize(const PreferredSizes& preferredSizes = {}) const { return calculateLayoutPreferredSize(layout, displayed, preferredSizes); }
};

[[nodiscard]] std::string describeRect(const ImRect& rect) { return std::format("({}, {})-({}, {})", rect.Min.x, rect.Min.y, rect.Max.x, rect.Max.y); }

[[nodiscard]] ImRect placedRectOfNode(const NodeRegionRects& placed, std::size_t node, const reflection::source_location& location = reflection::source_location::current()) {
    expect(node < placed.size() and placed[node].has_value(), location) << "node " << node << " is placed" << fatal;
    return placed[node].value_or(ImRect{});
}

void expectRect(const ImRect& actual, const ImRect& expected, const reflection::source_location& location = reflection::source_location::current()) { expect(actual.Min == expected.Min && actual.Max == expected.Max, location) << "placed at " << describeRect(actual) << " instead of " << describeRect(expected); }

void expectIntervalAlongAxis(const ImRect& actual, ImGuiAxis axis, float expectedMin, float expectedMax, const reflection::source_location& location = reflection::source_location::current()) { expect(actual.Min[indexOfAxis(axis)] == expectedMin && actual.Max[indexOfAxis(axis)] == expectedMax, location) << "along axis " << indexOfAxis(axis) << " placed at " << describeRect(actual) << " instead of from " << expectedMin << " to " << expectedMax; }

[[nodiscard]] bool isWholePixel(float coordinate) { return std::floor(coordinate) == coordinate; }

[[nodiscard]] ImRect transposeRect(const ImRect& rect) { return {rect.Min.y, rect.Min.x, rect.Max.y, rect.Max.x}; }

constexpr ImVec2 kOrigin{10.f, 20.f};
constexpr float  kBoxLength = 400.f;
const ImRect     kSquareBox(kOrigin, kOrigin + ImVec2(kBoxLength, kBoxLength));

} // namespace

const boost::ut::suite<"SvgLayoutSolver boxes"> boxTests = [] {
    "along a box, pixel, percent and content items take their length and auto items share the rest equally"_test = [] {
        constexpr float   kPixelLength   = 40.f;
        constexpr float   kPercentage    = 25.f;
        constexpr float   kContentLength = 30.f;
        TestLayout        layout(hbox);
        const std::size_t pixelItem   = layout.addWidget(kRootNode, "", pixels(kPixelLength), kAuto);
        const std::size_t percentItem = layout.addWidget(kRootNode, "", percent(kPercentage), kAuto);
        const std::size_t contentItem = layout.addWidget(kRootNode, "widget", kContent, kAuto);
        const std::size_t firstAuto   = layout.addWidget(kRootNode, "", kAuto, kAuto);
        const std::size_t secondAuto  = layout.addWidget(kRootNode, "", kAuto, kAuto);

        const NodeRegionRects placed = layout.place(kSquareBox, {{"widget", {.size = {kContentLength, 0.f}}}});

        const float percentLength = kBoxLength * kPercentage / 100.f;
        const float percentStart  = kOrigin.x + kPixelLength;
        const float contentStart  = percentStart + percentLength;
        const float autoStart     = contentStart + kContentLength;
        const float autoLength    = .5f * (kBoxLength - kPixelLength - percentLength - kContentLength);
        expectIntervalAlongAxis(placedRectOfNode(placed, pixelItem), ImGuiAxis_X, kOrigin.x, percentStart);
        expectIntervalAlongAxis(placedRectOfNode(placed, percentItem), ImGuiAxis_X, percentStart, contentStart);
        expectIntervalAlongAxis(placedRectOfNode(placed, contentItem), ImGuiAxis_X, contentStart, autoStart);
        expectIntervalAlongAxis(placedRectOfNode(placed, firstAuto), ImGuiAxis_X, autoStart, autoStart + autoLength);
        expectIntervalAlongAxis(placedRectOfNode(placed, secondAuto), ImGuiAxis_X, autoStart + autoLength, kOrigin.x + kBoxLength);
        for (const std::size_t item : {pixelItem, percentItem, contentItem, firstAuto, secondAuto}) {
            expectIntervalAlongAxis(placedRectOfNode(placed, item), ImGuiAxis_Y, kOrigin.y, kOrigin.y + kBoxLength);
        }
    };

    "across a box, auto items fill it and the other items take their length, centered"_test = [] {
        constexpr float   kMainLength    = 10.f;
        constexpr float   kContentLength = 30.f;
        constexpr float   kPixelLength   = 50.f;
        constexpr float   kPercentage    = 25.f;
        TestLayout        layout(hbox);
        const std::size_t autoItem    = layout.addWidget(kRootNode, "", pixels(kMainLength), kAuto);
        const std::size_t contentItem = layout.addWidget(kRootNode, "widget", pixels(kMainLength), kContent);
        const std::size_t pixelItem   = layout.addWidget(kRootNode, "", pixels(kMainLength), pixels(kPixelLength));
        const std::size_t percentItem = layout.addWidget(kRootNode, "", pixels(kMainLength), percent(kPercentage));

        const NodeRegionRects placed = layout.place(kSquareBox, {{"widget", {.size = {0.f, kContentLength}}}});

        const auto expectCentered = [&placed](std::size_t item, float length, const reflection::source_location& location = reflection::source_location::current()) { expectIntervalAlongAxis(placedRectOfNode(placed, item), ImGuiAxis_Y, kOrigin.y + .5f * (kBoxLength - length), kOrigin.y + .5f * (kBoxLength + length), location); };
        expectIntervalAlongAxis(placedRectOfNode(placed, autoItem), ImGuiAxis_Y, kOrigin.y, kOrigin.y + kBoxLength);
        expectCentered(contentItem, kContentLength);
        expectCentered(pixelItem, kPixelLength);
        expectCentered(percentItem, kBoxLength * kPercentage / 100.f);
    };

    "an item longer than the box across starts at the start of the box and overflows its end"_test = [] {
        constexpr float   kContentLength = 2.f * kBoxLength;
        TestLayout        layout(hbox);
        const std::size_t item = layout.addWidget(kRootNode, "widget", kAuto, kContent);

        const NodeRegionRects placed = layout.place(kSquareBox, {{"widget", {.size = {0.f, kContentLength}}}});

        expectIntervalAlongAxis(placedRectOfNode(placed, item), ImGuiAxis_Y, kOrigin.y, kOrigin.y + kContentLength);
    };

    "items that do not fit continue past the end of the box, and auto items shrink to nothing"_test = [] {
        constexpr float   kPercentage    = 80.f;
        constexpr float   kContentLength = .5f * kBoxLength;
        constexpr float   kLastLength    = .3f * kBoxLength;
        TestLayout        layout(hbox);
        const std::size_t first       = layout.addWidget(kRootNode, "", percent(kPercentage), kAuto);
        const std::size_t contentItem = layout.addWidget(kRootNode, "widget", kContent, kAuto);
        const std::size_t autoItem    = layout.addWidget(kRootNode, "", kAuto, kAuto);
        const std::size_t last        = layout.addWidget(kRootNode, "", pixels(kLastLength), kAuto);

        const NodeRegionRects placed = layout.place(kSquareBox, {{"widget", {.size = {kContentLength, 0.f}}}});

        const float contentStart = kOrigin.x + kBoxLength * kPercentage / 100.f;
        const float autoStart    = contentStart + kContentLength;
        expectIntervalAlongAxis(placedRectOfNode(placed, first), ImGuiAxis_X, kOrigin.x, contentStart);
        expectIntervalAlongAxis(placedRectOfNode(placed, contentItem), ImGuiAxis_X, contentStart, autoStart);
        expectIntervalAlongAxis(placedRectOfNode(placed, autoItem), ImGuiAxis_X, autoStart, autoStart);
        expectIntervalAlongAxis(placedRectOfNode(placed, last), ImGuiAxis_X, autoStart, autoStart + kLastLength);
    };

    "hidden items take no space and neither they nor their descendants are placed"_test = [] {
        TestLayout        layout(hbox);
        const std::size_t first  = layout.addWidget(kRootNode, "", kAuto, kAuto);
        const std::size_t hidden = layout.addNode(kRootNode, hbox, pixels(kBoxLength), pixels(kBoxLength));
        const std::size_t child  = layout.addWidget(hidden, "widget", kAuto, kAuto);
        const std::size_t second = layout.addWidget(kRootNode, "", kAuto, kAuto);
        layout.displayed[hidden] = false;

        const NodeRegionRects placed = layout.place(kSquareBox, {{"widget", {.size = {kBoxLength, kBoxLength}}}});

        const float middle = kOrigin.x + .5f * kBoxLength;
        expectIntervalAlongAxis(placedRectOfNode(placed, first), ImGuiAxis_X, kOrigin.x, middle);
        expectIntervalAlongAxis(placedRectOfNode(placed, second), ImGuiAxis_X, middle, kOrigin.x + kBoxLength);
        expect(!placed[hidden].has_value());
        expect(!placed[child].has_value());
    };

    "widgets without a preferred size and spacers have no content size"_test = [] {
        TestLayout        layout(hbox);
        const std::size_t unknownWidget = layout.addWidget(kRootNode, "unknown", kContent, kContent);
        const std::size_t spacer        = layout.addWidget(kRootNode, "", kContent, kContent);

        const NodeRegionRects placed = layout.place(kSquareBox);

        for (const std::size_t item : {unknownWidget, spacer}) {
            const ImRect rect = placedRectOfNode(placed, item);
            expect(eq(rect.GetWidth(), 0.f) and eq(rect.GetHeight(), 0.f)) << describeRect(rect);
        }
    };

    "a vertical box places its items like a horizontal box with the axes swapped"_test = [] {
        const ImRect         horizontalRoot(10.f, 20.f, 410.f, 320.f);
        const PreferredSizes horizontalPreferredSizes{{"first", {.size = {30.f, 20.f}}}, {"second", {.size = {15.f, 45.f}}}};
        const PreferredSizes verticalPreferredSizes{{"first", {.size = {20.f, 30.f}}}, {"second", {.size = {45.f, 15.f}}}};
        const auto           buildMixedBox = [](DisplayMode displayMode) {
            TestLayout layout(displayMode);
            const auto addAlongAndAcross = [&layout, displayMode](std::string_view widget, LayoutSize alongSize, LayoutSize acrossSize) { return displayMode == hbox ? layout.addWidget(kRootNode, widget, alongSize, acrossSize) : layout.addWidget(kRootNode, widget, acrossSize, alongSize); };
            addAlongAndAcross("", pixels(40.f), kAuto);
            addAlongAndAcross("", percent(25.f), pixels(50.f));
            addAlongAndAcross("first", kContent, kContent);
            const std::size_t aligned = addAlongAndAcross("", kAuto, percent(30.f));
            addAlongAndAcross("second", kContent, kContent);
            addAlongAndAcross("", kAuto, kAuto);
            layout[aligned].alignIn = AlignIn::parent;
            return layout;
        };

        const NodeRegionRects horizontal = buildMixedBox(hbox).place(horizontalRoot, horizontalPreferredSizes);
        const NodeRegionRects vertical   = buildMixedBox(vbox).place(transposeRect(horizontalRoot), verticalPreferredSizes);

        expect(fatal(eq(vertical.size(), horizontal.size())));
        for (std::size_t node = 0UZ; node < horizontal.size(); ++node) {
            expectRect(placedRectOfNode(vertical, node), transposeRect(placedRectOfNode(horizontal, node)));
        }
    };
};

const boost::ut::suite<"SvgLayoutSolver grids and stacks"> gridAndStackTests = [] {
    "grid tracks take pixel, percent, content and auto lengths, and the children fill the cells row by row"_test = [] {
        constexpr float       kPixelColumn   = 40.f;
        constexpr float       kPercentColumn = 25.f;
        constexpr float       kPixelRow      = 30.f;
        constexpr ImVec2      kContentCellSize{50.f, 20.f};
        constexpr std::size_t kColumnCount = 4UZ;
        constexpr std::size_t kRowCount    = 3UZ;
        TestLayout            layout(grid);
        layout[kRootNode].gridColumns = {pixels(kPixelColumn), percent(kPercentColumn), kContent, kAuto};
        layout[kRootNode].gridRows    = {pixels(kPixelRow), kContent, kAuto};
        std::vector<std::size_t> cells;
        for (std::size_t cell = 0UZ; cell < kColumnCount * kRowCount; ++cell) {
            const bool isInContentRowAndColumn = cell == kColumnCount + 2UZ;
            cells.push_back(isInContentRowAndColumn ? layout.addWidget(kRootNode, "widget", kContent, kContent) : layout.addWidget(kRootNode, "", kAuto, kAuto));
        }

        const NodeRegionRects placed = layout.place(kSquareBox, {{"widget", {.size = kContentCellSize}}});

        const float      percentColumnEnd = kOrigin.x + kPixelColumn + kBoxLength * kPercentColumn / 100.f;
        const std::array columnEdges{kOrigin.x, kOrigin.x + kPixelColumn, percentColumnEnd, percentColumnEnd + kContentCellSize.x, kOrigin.x + kBoxLength};
        const std::array rowEdges{kOrigin.y, kOrigin.y + kPixelRow, kOrigin.y + kPixelRow + kContentCellSize.y, kOrigin.y + kBoxLength};
        for (std::size_t row = 0UZ; row < kRowCount; ++row) {
            for (std::size_t column = 0UZ; column < kColumnCount; ++column) {
                expectRect(placedRectOfNode(placed, cells[row * kColumnCount + column]), ImRect(columnEdges[column], rowEdges[row], columnEdges[column + 1UZ], rowEdges[row + 1UZ]));
            }
        }
    };

    "inside its cell, an item sizes and centers itself like across a box, with percentages of the cell"_test = [] {
        constexpr float kCellLength = 100.f;
        constexpr float kPixelWidth = 50.f;
        constexpr float kPercentage = 10.f;
        TestLayout      layout(grid);
        layout[kRootNode].gridColumns = {pixels(kCellLength), kAuto};
        layout[kRootNode].gridRows    = {pixels(kCellLength)};
        const std::size_t fixedItem   = layout.addWidget(kRootNode, "", pixels(kPixelWidth), percent(kPercentage));
        const std::size_t autoItem    = layout.addWidget(kRootNode, "", kAuto, kAuto);

        const NodeRegionRects placed = layout.place(kSquareBox);

        const ImVec2 firstCellCenter = kOrigin + ImVec2(.5f * kCellLength, .5f * kCellLength);
        const ImVec2 fixedItemSize(kPixelWidth, kCellLength * kPercentage / 100.f);
        expectRect(placedRectOfNode(placed, fixedItem), ImRect(firstCellCenter - fixedItemSize * .5f, firstCellCenter + fixedItemSize * .5f));
        expectRect(placedRectOfNode(placed, autoItem), ImRect(kOrigin.x + kCellLength, kOrigin.y, kOrigin.x + kBoxLength, kOrigin.y + kCellLength));
    };

    "a grid without columns has one auto column"_test = [] {
        constexpr ImVec2 kFirstSize{30.f, 10.f};
        constexpr ImVec2 kSecondSize{40.f, 20.f};
        TestLayout       layout(grid);
        layout[kRootNode].gridRows = {kContent, kContent};
        const std::size_t first    = layout.addWidget(kRootNode, "first", kAuto, kContent);
        const std::size_t second   = layout.addWidget(kRootNode, "second", kContent, kContent);

        const NodeRegionRects placed = layout.place(kSquareBox, {{"first", {.size = kFirstSize}}, {"second", {.size = kSecondSize}}});

        expectRect(placedRectOfNode(placed, first), ImRect(kOrigin, kOrigin + ImVec2(kBoxLength, kFirstSize.y)));
        const float secondLeft = kOrigin.x + .5f * (kBoxLength - kSecondSize.x);
        const float secondTop  = kOrigin.y + kFirstSize.y;
        expectRect(placedRectOfNode(placed, second), ImRect(secondLeft, secondTop, secondLeft + kSecondSize.x, secondTop + kSecondSize.y));
    };

    "children beyond the given rows get content rows of their own"_test = [] {
        constexpr float kPixelRow    = 50.f;
        constexpr float kShortHeight = 10.f;
        constexpr float kTallHeight  = 15.f;
        constexpr float kLastHeight  = 25.f;
        TestLayout      layout(grid);
        layout[kRootNode].gridColumns = {kAuto, kAuto};
        layout[kRootNode].gridRows    = {pixels(kPixelRow)};
        layout.addWidget(kRootNode, "", kAuto, kAuto);
        layout.addWidget(kRootNode, "", kAuto, kAuto);
        const std::size_t shortItem = layout.addWidget(kRootNode, "short", kAuto, kAuto);
        const std::size_t tallItem  = layout.addWidget(kRootNode, "tall", kAuto, kAuto);
        const std::size_t lastItem  = layout.addWidget(kRootNode, "last", kAuto, kAuto);

        const NodeRegionRects placed = layout.place(kSquareBox, {{"short", {.size = {0.f, kShortHeight}}}, {"tall", {.size = {0.f, kTallHeight}}}, {"last", {.size = {0.f, kLastHeight}}}});

        const float secondRowTop = kOrigin.y + kPixelRow;
        const float thirdRowTop  = secondRowTop + kTallHeight;
        const float middle       = kOrigin.x + .5f * kBoxLength;
        expectRect(placedRectOfNode(placed, shortItem), ImRect(kOrigin.x, secondRowTop, middle, thirdRowTop));
        expectRect(placedRectOfNode(placed, tallItem), ImRect(middle, secondRowTop, kOrigin.x + kBoxLength, thirdRowTop));
        expectRect(placedRectOfNode(placed, lastItem), ImRect(kOrigin.x, thirdRowTop, middle, thirdRowTop + kLastHeight));
    };

    "hidden children take no cell of a grid"_test = [] {
        constexpr float kCellLength = 100.f;
        TestLayout      layout(grid);
        layout[kRootNode].gridColumns = {pixels(kCellLength), kAuto};
        layout[kRootNode].gridRows    = {pixels(kCellLength)};
        const std::size_t hidden      = layout.addWidget(kRootNode, "", kAuto, kAuto);
        const std::size_t first       = layout.addWidget(kRootNode, "", kAuto, kAuto);
        layout.displayed[hidden]      = false;

        const NodeRegionRects placed = layout.place(kSquareBox);

        expectRect(placedRectOfNode(placed, first), ImRect(kOrigin, kOrigin + ImVec2(kCellLength, kCellLength)));
    };

    "a content track is as long as its longest item, with pixel items counting with their pixels"_test = [] {
        constexpr float kContentWidth = 30.f;
        constexpr float kPixelWidth   = 70.f;
        constexpr float kAutoContent  = 20.f;
        TestLayout      layout(grid);
        layout[kRootNode].gridColumns = {kContent, kAuto};
        const std::size_t contentItem = layout.addWidget(kRootNode, "content", kContent, kAuto);
        layout.addWidget(kRootNode, "", kAuto, kAuto);
        const std::size_t pixelItem = layout.addWidget(kRootNode, "", pixels(kPixelWidth), kAuto);
        const std::size_t neighbor  = layout.addWidget(kRootNode, "", kAuto, kAuto);
        const std::size_t autoItem  = layout.addWidget(kRootNode, "auto", kAuto, kAuto);

        const NodeRegionRects placed = layout.place(kSquareBox, {{"content", {.size = {kContentWidth, 0.f}}}, {"auto", {.size = {kAutoContent, 0.f}}}});

        const float columnEnd = kOrigin.x + kPixelWidth;
        expectIntervalAlongAxis(placedRectOfNode(placed, contentItem), ImGuiAxis_X, kOrigin.x + .5f * (kPixelWidth - kContentWidth), kOrigin.x + .5f * (kPixelWidth + kContentWidth));
        expectIntervalAlongAxis(placedRectOfNode(placed, pixelItem), ImGuiAxis_X, kOrigin.x, columnEnd);
        expectIntervalAlongAxis(placedRectOfNode(placed, autoItem), ImGuiAxis_X, kOrigin.x, columnEnd);
        expectIntervalAlongAxis(placedRectOfNode(placed, neighbor), ImGuiAxis_X, columnEnd, kOrigin.x + kBoxLength);
    };

    "every child of a stack gets the whole stack"_test = [] {
        TestLayout        layout(stack);
        const std::size_t first  = layout.addWidget(kRootNode, "", kAuto, kAuto);
        const std::size_t second = layout.addWidget(kRootNode, "", kAuto, kAuto);

        const NodeRegionRects placed = layout.place(kSquareBox);

        expectRect(placedRectOfNode(placed, first), kSquareBox);
        expectRect(placedRectOfNode(placed, second), kSquareBox);
    };

    "containers without displayed children prefer only their pixel tracks"_test = [] {
        constexpr float kPixelRow = 10.f;
        for (const DisplayMode displayMode : {hbox, vbox, grid, stack}) {
            TestLayout layout(displayMode);
            layout[kRootNode].gridRows = {kAuto, pixels(kPixelRow)};
            const std::size_t hidden   = layout.addWidget(kRootNode, "widget", kContent, kContent);
            layout.displayed[hidden]   = false;
            const PreferredSizes preferredSizes{{"widget", {.size = {kBoxLength, kBoxLength}}}};

            expectRect(placedRectOfNode(layout.place(kSquareBox, preferredSizes), kRootNode), kSquareBox);
            const ImVec2 expectedSize(0.f, displayMode == grid ? kPixelRow : 0.f);
            expect(layout.preferredSize(preferredSizes) == expectedSize);
        }
    };
};

const boost::ut::suite<"SvgLayoutSolver nesting and aspect ratios"> nestingTests = [] {
    "a content column of a grid is as wide as the content of the boxes nested in it"_test = [] {
        constexpr ImVec2 kTabSize{60.f, 20.f};
        constexpr float  kTabCount = 3.f;
        TestLayout       layout(grid);
        layout[kRootNode].gridColumns = {kContent, kAuto};
        layout[kRootNode].gridRows    = {kAuto};
        const std::size_t tabs        = layout.addNode(kRootNode, vbox, kContent, kAuto);
        for (const std::string_view tab : {"first", "second", "third"}) {
            layout.addWidget(tabs, tab, kAuto, kContent);
        }
        const std::size_t page = layout.addWidget(kRootNode, "page", kAuto, kAuto);

        const PreferredSizes  preferredSizes{{"first", {.size = kTabSize}}, {"second", {.size = kTabSize}}, {"third", {.size = kTabSize}}};
        const NodeRegionRects placed = layout.place(kSquareBox, preferredSizes);

        expectRect(placedRectOfNode(placed, tabs), ImRect(kOrigin, kOrigin + ImVec2(kTabSize.x, kBoxLength)));
        expectRect(placedRectOfNode(placed, page), ImRect(kOrigin + ImVec2(kTabSize.x, 0.f), kOrigin + ImVec2(kBoxLength, kBoxLength)));
        expect(layout.preferredSize(preferredSizes) == ImVec2(kTabSize.x, kTabCount * kTabSize.y));
    };

    "a square item is as wide as the height it is placed at"_test = [] {
        constexpr float   kRowHeight  = 50.f;
        constexpr float   kItemHeight = 30.f;
        TestLayout        layout(vbox);
        const std::size_t row               = layout.addNode(kRootNode, hbox, kAuto, pixels(kRowHeight));
        const std::size_t squareInRow       = layout.addWidget(row, "", kContent, kAuto);
        const std::size_t restOfRow         = layout.addWidget(row, "", kAuto, kAuto);
        const std::size_t squareAcrossBox   = layout.addWidget(kRootNode, "", kAuto, pixels(kItemHeight));
        layout[squareInRow].aspectRatio     = AspectRatio::square;
        layout[squareAcrossBox].aspectRatio = AspectRatio::square;

        const NodeRegionRects placed = layout.place(kSquareBox);

        expectRect(placedRectOfNode(placed, squareInRow), ImRect(kOrigin, kOrigin + ImVec2(kRowHeight, kRowHeight)));
        expectIntervalAlongAxis(placedRectOfNode(placed, restOfRow), ImGuiAxis_X, kOrigin.x + kRowHeight, kOrigin.x + kBoxLength);
        const float squareLeft = kOrigin.x + .5f * (kBoxLength - kItemHeight);
        expectRect(placedRectOfNode(placed, squareAcrossBox), ImRect(squareLeft, kOrigin.y + kRowHeight, squareLeft + kItemHeight, kOrigin.y + kRowHeight + kItemHeight));
    };

    "a widget with a width per height is that many times as wide as the height it is placed at, unless it is auto-sized"_test = [] {
        constexpr float     kWidthPerHeight = .25f;
        constexpr float     kFixedHeight    = 20.f;
        TestLayout          layout(hbox);
        const std::size_t   stretched = layout.addWidget(kRootNode, "logo", kContent, kAuto);
        const std::size_t   fixed     = layout.addWidget(kRootNode, "logo", kContent, pixels(kFixedHeight));
        const std::size_t   autoSized = layout.addWidget(kRootNode, "logo", kAuto, kAuto);
        const PreferredSize logo{.size = {1.f, 1.f}, .widthPerHeight = kWidthPerHeight};

        const NodeRegionRects placed = layout.place(kSquareBox, {{"logo", logo}});

        const float fixedLeft = kOrigin.x + kWidthPerHeight * kBoxLength;
        const float autoLeft  = fixedLeft + kWidthPerHeight * kFixedHeight;
        expectIntervalAlongAxis(placedRectOfNode(placed, stretched), ImGuiAxis_X, kOrigin.x, fixedLeft);
        expectIntervalAlongAxis(placedRectOfNode(placed, fixed), ImGuiAxis_X, fixedLeft, autoLeft);
        expectIntervalAlongAxis(placedRectOfNode(placed, fixed), ImGuiAxis_Y, kOrigin.y + .5f * (kBoxLength - kFixedHeight), kOrigin.y + .5f * (kBoxLength + kFixedHeight));
        expectIntervalAlongAxis(placedRectOfNode(placed, autoSized), ImGuiAxis_X, autoLeft, kOrigin.x + kBoxLength);
    };

    "square items and widgets with a width per height size content columns by the height of their rows"_test = [] {
        constexpr float kLogoRowHeight   = 40.f;
        constexpr float kSquareRowHeight = 80.f;
        constexpr float kWidthPerHeight  = 1.5f;
        TestLayout      layout(grid);
        layout[kRootNode].gridColumns = {kContent, kAuto};
        layout[kRootNode].gridRows    = {pixels(kLogoRowHeight), pixels(kSquareRowHeight)};
        const std::size_t logo        = layout.addWidget(kRootNode, "logo", kContent, kAuto);
        layout.addWidget(kRootNode, "", kAuto, kAuto);
        const std::size_t square   = layout.addWidget(kRootNode, "", kContent, kAuto);
        const std::size_t neighbor = layout.addWidget(kRootNode, "", kAuto, kAuto);
        layout[square].aspectRatio = AspectRatio::square;
        const PreferredSizes preferredSizes{{"logo", {.size = {}, .widthPerHeight = kWidthPerHeight}}};

        const NodeRegionRects placed = layout.place(kSquareBox, preferredSizes);

        const float columnWidth = kSquareRowHeight;
        const float logoWidth   = kWidthPerHeight * kLogoRowHeight;
        expectIntervalAlongAxis(placedRectOfNode(placed, logo), ImGuiAxis_X, kOrigin.x + .5f * (columnWidth - logoWidth), kOrigin.x + .5f * (columnWidth + logoWidth));
        expectIntervalAlongAxis(placedRectOfNode(placed, square), ImGuiAxis_X, kOrigin.x, kOrigin.x + columnWidth);
        expectIntervalAlongAxis(placedRectOfNode(placed, neighbor), ImGuiAxis_X, kOrigin.x + columnWidth, kOrigin.x + kBoxLength);
        expect(layout.preferredSize(preferredSizes) == ImVec2(columnWidth, kLogoRowHeight + kSquareRowHeight));
    };
};

const boost::ut::suite<"SvgLayoutSolver alignment in the parent"> alignInParentTests = [] {
    struct Neighbors {
        float before;
        float after;
    };

    "an auto item of a box aligned in its parent is centered on the parent and limited by its nearer neighbor"_test = [] {
        for (const Neighbors neighbors : {Neighbors{.before = 50.f, .after = 50.f}, Neighbors{.before = 120.f, .after = 30.f}, Neighbors{.before = 30.f, .after = 120.f}}) {
            TestLayout layout(hbox);
            layout.addWidget(kRootNode, "", pixels(neighbors.before), kAuto);
            const std::size_t title = layout.addWidget(kRootNode, "", kAuto, kAuto);
            layout.addWidget(kRootNode, "", pixels(neighbors.after), kAuto);
            layout[title].alignIn = AlignIn::parent;

            const NodeRegionRects placed = layout.place(kSquareBox);

            const float center     = kOrigin.x + .5f * kBoxLength;
            const float halfLength = .5f * kBoxLength - std::max(neighbors.before, neighbors.after);
            expectIntervalAlongAxis(placedRectOfNode(placed, title), ImGuiAxis_X, center - halfLength, center + halfLength);
            expectIntervalAlongAxis(placedRectOfNode(placed, title), ImGuiAxis_Y, kOrigin.y, kOrigin.y + kBoxLength);
        }
    };

    "an item of a box aligned in its parent whose share lies beside the center of the parent shrinks to nothing at the nearest edge of its share"_test = [] {
        constexpr float kBeforeLength = .7f * kBoxLength;
        TestLayout      layout(hbox);
        layout.addWidget(kRootNode, "", pixels(kBeforeLength), kAuto);
        const std::size_t title = layout.addWidget(kRootNode, "", kAuto, kAuto);
        layout[title].alignIn   = AlignIn::parent;

        const NodeRegionRects placed = layout.place(kSquareBox);

        const float shareStart = kOrigin.x + kBeforeLength;
        expectIntervalAlongAxis(placedRectOfNode(placed, title), ImGuiAxis_X, shareStart, shareStart);
    };

    "an item of a grid aligned in its parent is centered in its cell"_test = [] {
        constexpr float kCellLength   = 100.f;
        constexpr float kContentWidth = 60.f;
        TestLayout      layout(grid);
        layout[kRootNode].gridColumns = {pixels(kCellLength), kAuto};
        layout.addWidget(kRootNode, "", kAuto, kAuto);
        const std::size_t aligned = layout.addWidget(kRootNode, "widget", kContent, kAuto);
        layout[aligned].alignIn   = AlignIn::parent;

        const NodeRegionRects placed = layout.place(kSquareBox, {{"widget", {.size = {kContentWidth, 0.f}}}});

        const float cellCenter = kOrigin.x + .5f * (kCellLength + kBoxLength);
        expectIntervalAlongAxis(placedRectOfNode(placed, aligned), ImGuiAxis_X, cellCenter - .5f * kContentWidth, cellCenter + .5f * kContentWidth);
    };
};

const boost::ut::suite<"SvgLayoutSolver roots and rounding"> rootAndRoundingTests = [] {
    "the root fills the given rect whatever its own sizes say"_test = [] {
        TestLayout layout(hbox);
        layout[kRootNode].horizontalSize = pixels(10.f);
        layout[kRootNode].verticalSize   = percent(50.f);
        layout[kRootNode].aspectRatio    = AspectRatio::square;

        expectRect(placedRectOfNode(layout.place(kSquareBox), kRootNode), kSquareBox);
    };

    "a hidden root or an empty layout places nothing and prefers no size"_test = [] {
        TestLayout        layout(hbox);
        const std::size_t child     = layout.addWidget(kRootNode, "widget", kAuto, kAuto);
        layout.displayed[kRootNode] = false;
        const PreferredSizes preferredSizes{{"widget", {.size = {kBoxLength, kBoxLength}}}};

        const NodeRegionRects placed = layout.place(kSquareBox, preferredSizes);

        expect(!placed[kRootNode].has_value());
        expect(!placed[child].has_value());
        expect(layout.preferredSize(preferredSizes) == ImVec2{});
        expect(resolveLayout(SvgLayout{}, {}, kSquareBox, {}).empty());
        expect(calculateLayoutPreferredSize(SvgLayout{}, {}, {}) == ImVec2{});
    };

    "nested percentages that multiply past any screen place finite rects within the layout's pixel limit"_test = [] {
        constexpr std::size_t kNestingDepth = 12UZ;
        TestLayout            layout(vbox);
        std::size_t           innermost = kRootNode;
        for (std::size_t level = 0UZ; level < kNestingDepth; ++level) {
            innermost = layout.addNode(innermost, vbox, percent(kMaxLayoutPixels), percent(kMaxLayoutPixels));
        }
        layout.addWidget(innermost, "widget", kContent, kContent);

        for (const std::optional<ImRect>& rect : layout.place(kSquareBox)) {
            expect(fatal(rect.has_value()));
            const bool isWithinLimit = std::ranges::all_of(std::array{rect->Min.x, rect->Min.y, rect->Max.x, rect->Max.y}, [](float coordinate) { return std::isfinite(coordinate) && std::abs(coordinate) <= kMaxLayoutPixels; });
            expect(isWithinLimit) << describeRect(*rect);
        }
    };

    "edges are rounded to whole pixels and neighbors share them"_test = [] {
        constexpr std::size_t    kAutoCount = 3UZ;
        const ImRect             root(.3f, .6f, 100.7f, 50.2f);
        TestLayout               layout(hbox);
        std::vector<std::size_t> items{layout.addWidget(kRootNode, "widget", kContent, kContent)};
        for (std::size_t i = 0UZ; i < kAutoCount; ++i) {
            items.push_back(layout.addWidget(kRootNode, "widget", kAuto, kContent));
        }

        const NodeRegionRects placed = layout.place(root, {{"widget", {.size = {10.2f, 10.2f}}}});

        expect(eq(placedRectOfNode(placed, items.front()).Min.x, std::round(root.Min.x)));
        expect(eq(placedRectOfNode(placed, items.back()).Max.x, std::round(root.Max.x)));
        for (std::size_t i = 0UZ; i < items.size(); ++i) {
            const ImRect rect = placedRectOfNode(placed, items[i]);
            expect(isWholePixel(rect.Min.x) and isWholePixel(rect.Min.y) and isWholePixel(rect.Max.x) and isWholePixel(rect.Max.y)) << describeRect(rect);
            if (i + 1UZ < items.size()) {
                expect(eq(rect.Max.x, placedRectOfNode(placed, items[i + 1UZ]).Min.x)) << "item " << i << " touches the next one";
            }
        }
    };

    "a square item stays square after rounding, wherever the root lies"_test = [] {
        constexpr ImVec2  kRootSize{200.f, 33.6f};
        TestLayout        layout(hbox);
        const std::size_t square   = layout.addWidget(kRootNode, "", kContent, kAuto);
        layout[square].aspectRatio = AspectRatio::square;
        layout.addWidget(kRootNode, "widget", kContent, kAuto);

        for (const ImVec2 rootOrigin : {ImVec2{.3f, .3f}, ImVec2{-.5f, -.5f}, ImVec2{-7.5f, 2.5f}}) {
            const NodeRegionRects placed = layout.place(ImRect(rootOrigin, rootOrigin + kRootSize), {{"widget", {.size = {10.4f, 0.f}}}});

            const ImRect rect = placedRectOfNode(placed, square);
            expect(eq(rect.GetWidth(), rect.GetHeight())) << describeRect(rect);
        }
    };
};

const boost::ut::suite<"SvgLayoutSolver preferred sizes"> preferredSizeTests = [] {
    "a box prefers the sum of the lengths of its items along it and the longest of them across it"_test = [] {
        constexpr ImVec2 kFirstSize{30.f, 10.f};
        constexpr ImVec2 kSecondSize{40.f, 20.f};
        constexpr ImVec2 kPixelSize{15.f, 25.f};
        constexpr ImVec2 kAutoContentSize{5.f, 5.f};
        TestLayout       layout(hbox);
        layout.addWidget(kRootNode, "first", kContent, kContent);
        layout.addWidget(kRootNode, "second", kContent, kContent);
        layout.addWidget(kRootNode, "", pixels(kPixelSize.x), pixels(kPixelSize.y));
        layout.addWidget(kRootNode, "auto", kAuto, kAuto);
        const std::size_t hidden = layout.addWidget(kRootNode, "", pixels(kBoxLength), pixels(kBoxLength));
        layout.displayed[hidden] = false;

        const ImVec2 preferred = layout.preferredSize({{"first", {.size = kFirstSize}}, {"second", {.size = kSecondSize}}, {"auto", {.size = kAutoContentSize}}});

        const float widthSum  = kFirstSize.x + kSecondSize.x + kPixelSize.x + kAutoContentSize.x;
        const float heightMax = std::max({kFirstSize.y, kSecondSize.y, kPixelSize.y, kAutoContentSize.y});
        expect(preferred == ImVec2(widthSum, heightMax)) << "preferred " << preferred.x << " x " << preferred.y;
    };

    "a grid prefers the sum of its tracks, pixel tracks with their pixels and the others with their longest item"_test = [] {
        constexpr float kPixelColumn = 10.f;
        constexpr float kPixelRow    = 7.f;
        TestLayout      layout(grid);
        layout[kRootNode].gridColumns = {pixels(kPixelColumn), kContent, kAuto, percent(50.f)};
        layout[kRootNode].gridRows    = {kContent, pixels(kPixelRow)};
        constexpr std::array<ImVec2, 8UZ> kCellSizes{ImVec2{99.f, 3.f}, ImVec2{20.f, 4.f}, ImVec2{30.f, 5.f}, ImVec2{40.f, 6.f}, ImVec2{1.f, 99.f}, ImVec2{25.f, 99.f}, ImVec2{35.f, 1.f}, ImVec2{45.f, 1.f}};
        PreferredSizes                    preferredSizes;
        for (std::size_t cell = 0UZ; cell < kCellSizes.size(); ++cell) {
            const std::string widget = std::format("cell{}", cell);
            layout.addWidget(kRootNode, widget, kContent, kContent);
            preferredSizes[widget] = {.size = kCellSizes[cell]};
        }

        const ImVec2 preferred = layout.preferredSize(preferredSizes);

        const float longestOfEachUnfixedColumn = kCellSizes[5].x + kCellSizes[6].x + kCellSizes[7].x;
        const float longestOfFirstRow          = kCellSizes[3].y;
        expect(eq(preferred.x, kPixelColumn + longestOfEachUnfixedColumn));
        expect(eq(preferred.y, longestOfFirstRow + kPixelRow));
    };
};

const boost::ut::suite<"SvgLayoutSolver bundled layouts"> bundledLayoutTests = [] {
    "every bundled main window keeps what it lays out inside the window, on a desktop and on a phone"_test = [] {
        const auto assets = cmrc::ui_assets::get_filesystem();
        const auto svgsIn = [&assets](this const auto& self, const std::string& directory, std::vector<std::string>& found) -> void {
            for (const cmrc::directory_entry& entry : assets.iterate_directory(directory)) {
                const std::string path = std::format("{}/{}", directory, entry.filename());
                entry.is_directory() ? self(path, found) : path.ends_with(".svg") ? found.push_back(path) : void();
            }
        };
        std::vector<std::string> files;
        svgsIn("assets/layouts", files);
        expect(files.size() >= 15UZ);
        for (const std::string& file : files) {
            const cmrc::file contents = assets.open(file);
            if (!std::string_view(contents.begin(), contents.size()).contains("id=\"mainWindow\"")) {
                continue;
            }
            const SvgLayout layout = gr::od::components::readAndParseLayout(file + "#mainWindow");
            expect(!layout.nodes.empty()) << file;
            for (const ImVec2 window : {ImVec2{1600.f, 1000.f}, ImVec2{1280.f, 720.f}, ImVec2{412.f, 915.f}, ImVec2{360.f, 740.f}}) {
                const ImRect          root{ImVec2{}, window};
                const NodeRegionRects placed = resolveLayout(layout, std::vector<bool>(layout.nodes.size(), true), root, {});
                for (std::size_t node = 0UZ; node < placed.size(); ++node) {
                    if (placed[node] && (!layout.nodes[node].widget.empty() || layout.nodes[node].isStatusBar)) {
                        const ImRect& rect = *placed[node];
                        expect(rect.Min.x >= -.5f && rect.Min.y >= -.5f && rect.Max.x <= window.x + .5f && rect.Max.y <= window.y + .5f) << std::format("{} at {}x{}: '{}' at ({}, {})-({}, {})", file, window.x, window.y, layout.nodes[node].widget, rect.Min.x, rect.Min.y, rect.Max.x, rect.Max.y);
                    }
                }
            }
        }
    };

    "a drawn frame around a status bar is shown only with it"_test = [] {
        const auto assets = cmrc::ui_assets::get_filesystem();
        const auto svgsIn = [&assets](this const auto& self, const std::string& directory, std::vector<std::string>& found) -> void {
            for (const cmrc::directory_entry& entry : assets.iterate_directory(directory)) {
                const std::string path = std::format("{}/{}", directory, entry.filename());
                entry.is_directory() ? self(path, found) : path.ends_with(".svg") ? found.push_back(path) : void();
            }
        };
        std::vector<std::string> files;
        svgsIn("assets/layouts", files);
        const std::regex statusBarPattern(R"svg(<svg id="statusBar"[^>]*\sx="([\d.]+)"\s+y="([\d.]+)"\s+width="([\d.]+)"\s+height="([\d.]+)")svg");
        const std::regex rectPattern(R"svg(<rect[^>]*\sx="([\d.]+)"\s+y="([\d.]+)"\s+width="([\d.]+)"\s+height="([\d.]+)"[^>]*>)svg");
        const auto       boxOf       = [](const std::smatch& match) { return ImRect(std::stof(match[1]), std::stof(match[2]), std::stof(match[1]) + std::stof(match[3]), std::stof(match[2]) + std::stof(match[4])); };
        std::size_t      framesFound = 0UZ;
        for (const std::string& file : files) {
            const cmrc::file  contents = assets.open(file);
            const std::string text(contents.begin(), contents.size());
            std::smatch       statusBar;
            if (!std::regex_search(text, statusBar, statusBarPattern)) {
                continue;
            }
            const ImRect statusBarBox = boxOf(statusBar);
            for (std::sregex_iterator rect(text.begin(), text.end(), rectPattern); rect != std::sregex_iterator(); ++rect) {
                const ImRect box = boxOf(*rect);
                if (box.Contains(statusBarBox) && box.GetHeight() < 2.f * statusBarBox.GetHeight()) {
                    ++framesFound;
                    expect(rect->str().contains("data-display-conditions=\"statusBarShown\"")) << std::format("{}: {}", file, rect->str());
                }
            }
        }
        expect(framesFound >= 10UZ);
    };
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
