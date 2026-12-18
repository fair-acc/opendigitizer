#include "layout/SvgLayout.hpp"

#include <boost/ut.hpp>

#include <lunasvg.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <fstream>
#include <iterator>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace boost::ut;
using namespace gr::od::layout;
using namespace gr::od::layout::detail;

namespace {

/// `body` inside an SVG root element without layout attributes
std::string svgDocumentWithBody(std::string_view body) { return std::format(R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="200" height="200" viewBox="0 0 200 200">{}</svg>)svg", body); }

SvgLayout parsedLayout(std::string_view svgText) {
    auto layout = parseSvgLayout(svgText);
    expect(layout.has_value()) << "the layout parses:" << layout.error_or("") << fatal;
    return std::move(*layout);
}

/// a layout whose only layout element is a rect with `attributes`
SvgLayout parsedLayoutOfRectWithAttributes(std::string_view attributes) {
    SvgLayout layout = parsedLayout(svgDocumentWithBody(std::format(R"svg(<rect id="node" x="0" y="0" width="10" height="10" {}/>)svg", attributes)));
    expect(eq(layout.nodes.size(), 1UZ)) << fatal;
    return layout;
}

const LayoutNode& nodeWithId(const SvgLayout& layout, std::string_view id) {
    const auto found = std::ranges::find(layout.nodes, id, &LayoutNode::id);
    expect(found != layout.nodes.end()) << "a layout node with the id" << id << fatal;
    return *found;
}

/// the ids of the displayed nodes, separated by spaces
std::string idsOfDisplayedNodes(const SvgLayout& layout, const std::vector<bool>& displayed) {
    expect(eq(displayed.size(), layout.nodes.size())) << fatal;
    std::string ids;
    for (std::size_t nodeIndex = 0UZ; nodeIndex < layout.nodes.size(); ++nodeIndex) {
        if (displayed[nodeIndex]) {
            ids += ids.empty() ? layout.nodes[nodeIndex].id : " " + layout.nodes[nodeIndex].id;
        }
    }
    return ids;
}

/// the ids of all nodes, separated by spaces
std::string idsOfNodes(const SvgLayout& layout) { return idsOfDisplayedNodes(layout, std::vector<bool>(layout.nodes.size(), true)); }

bool anyWarningMentions(const std::vector<std::string>& warnings, std::string_view text) {
    return std::ranges::any_of(warnings, [text](const std::string& warning) { return warning.contains(text); });
}

LayoutSize layoutSizeOfKind(LayoutSize::Kind kind, float value = 0.f) { return LayoutSize{.kind = kind, .value = value}; }

std::string textOfFile(const char* path) {
    std::ifstream file(path);
    expect(file.is_open()) << "the file" << path << "exists" << fatal;
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

} // namespace

const boost::ut::suite<"SvgLayoutParser attributes"> attributeTests = [] {
    using enum LayoutSize::Kind;

    "every layout data tag is read into the node, with whitespace around the value trimmed"_test = [] {
        const SvgLayout   layout = parsedLayoutOfRectWithAttributes(R"svg(data-display-mode="grid" data-grid-rows="content, auto, 12px, 25%" data-grid-columns="auto,40px"
            data-h-size="30px" data-v-size="50%" data-aspect-ratio="square" data-align-in="parent" data-display-conditions="editable,!compact"
            data-widget=" clock " data-fill-color="highlight01" data-text-color="text01" data-statusbar="")svg");
        const LayoutNode& node   = layout.nodes.front();
        expect(layout.warnings.empty());
        expect(node.displayMode == DisplayMode::Grid);
        expect(node.gridRows == std::vector{layoutSizeOfKind(Content), layoutSizeOfKind(Auto), layoutSizeOfKind(Pixels, 12.f), layoutSizeOfKind(Percent, 25.f)});
        expect(node.gridColumns == std::vector{layoutSizeOfKind(Auto), layoutSizeOfKind(Pixels, 40.f)});
        expect(node.horizontalSize == layoutSizeOfKind(Pixels, 30.f));
        expect(node.verticalSize == layoutSizeOfKind(Percent, 50.f));
        expect(node.aspectRatio == AspectRatio::Square);
        expect(node.alignIn == AlignIn::Parent);
        expect(node.displayConditions == std::vector{DisplayCondition{.name = "editable", .negated = false}, DisplayCondition{.name = "compact", .negated = true}});
        expect(node.widget == "clock");
        expect(node.fillColor == "highlight01");
        expect(node.textColor == "text01");
        expect(node.isStatusBar);
    };

    "a node has the default values for the attributes it does not have"_test = [] {
        const SvgLayout   layout = parsedLayoutOfRectWithAttributes(R"svg(data-h-size="content")svg");
        const LayoutNode& node   = layout.nodes.front();
        expect(node.widget.empty());
        expect(node.displayMode == DisplayMode::None);
        expect(node.gridRows.empty());
        expect(node.gridColumns.empty());
        expect(node.verticalSize == layoutSizeOfKind(Content));
        expect(node.aspectRatio == AspectRatio::Free);
        expect(node.alignIn == AlignIn::Cell);
        expect(node.displayConditions.empty());
        expect(node.fillColor.empty());
        expect(node.textColor.empty());
        expect(!node.isStatusBar);
        expect(!node.parent.has_value());
        expect(node.children.empty());
        expect(layout.warnings.empty());
    };

    "every display mode is read"_test = [] {
        for (const auto& [text, displayMode] : std::vector<std::pair<std::string, DisplayMode>>{{"grid", DisplayMode::Grid}, {"hbox", DisplayMode::Hbox}, {"vbox", DisplayMode::Vbox}, {"stack", DisplayMode::Stack}}) {
            const SvgLayout layout = parsedLayoutOfRectWithAttributes(std::format("data-display-mode=\"{}\"", text));
            expect(layout.nodes.front().displayMode == displayMode) << text;
            expect(layout.warnings.empty());
        }
    };

    "unknown values of the named attributes are warned about and replaced by the defaults"_test = [] {
        const SvgLayout   layout = parsedLayoutOfRectWithAttributes(R"svg(data-display-mode="flex" data-aspect-ratio="wide" data-align-in="window")svg");
        const LayoutNode& node   = layout.nodes.front();
        expect(node.displayMode == DisplayMode::None);
        expect(node.aspectRatio == AspectRatio::Free);
        expect(node.alignIn == AlignIn::Cell);
        expect(eq(layout.warnings.size(), 3UZ));
        expect(anyWarningMentions(layout.warnings, "flex"));
        expect(anyWarningMentions(layout.warnings, "wide"));
        expect(anyWarningMentions(layout.warnings, "window"));
    };

    "sizes are content, auto, pixels or percent"_test = [] {
        const std::vector<std::pair<std::string, LayoutSize>> validSizes{
            {"content", layoutSizeOfKind(Content)},
            {"auto", layoutSizeOfKind(Auto)},
            {"12px", layoutSizeOfKind(Pixels, 12.f)},
            {"0px", layoutSizeOfKind(Pixels, 0.f)},
            {"12.5px", layoutSizeOfKind(Pixels, 12.5f)},
            {"40%", layoutSizeOfKind(Percent, 40.f)},
            {"150%", layoutSizeOfKind(Percent, 150.f)},
        };
        for (const auto& [text, size] : validSizes) {
            expect(parseLayoutSize(text) == size) << text;
        }
        for (const std::string text : {"px", "nanpx", "-5px", "12", "12em", "7 px"}) {
            expect(!parseLayoutSize(text).has_value()) << text;
        }
    };

    "an invalid size is warned about and read as content"_test = [] {
        const SvgLayout layout = parsedLayoutOfRectWithAttributes(R"svg(data-h-size="12em")svg");
        expect(layout.nodes.front().horizontalSize == layoutSizeOfKind(Content));
        expect(eq(layout.warnings.size(), 1UZ));
        expect(anyWarningMentions(layout.warnings, "data-h-size"));
    };

    "an invalid track of a grid is warned about and read as content, the other tracks stay as written"_test = [] {
        const SvgLayout layout = parsedLayoutOfRectWithAttributes(R"svg(data-display-mode="grid" data-grid-columns="10px, wide, auto,")svg");
        expect(layout.nodes.front().gridColumns == std::vector{layoutSizeOfKind(Pixels, 10.f), layoutSizeOfKind(Content), layoutSizeOfKind(Auto), layoutSizeOfKind(Content)});
        expect(eq(layout.warnings.size(), 2UZ)) << "one for the unknown word, one for the empty track after the trailing comma";
        expect(anyWarningMentions(layout.warnings, "wide"));
    };

    "kebab case becomes Pascal case"_test = [] {
        expect(eq(kebabToPascalCase("hbox"), std::string{"Hbox"}));
        expect(eq(kebabToPascalCase("bottom-dock"), std::string{"BottomDock"}));
        expect(eq(kebabToPascalCase(""), std::string{}));
    };

    "display conditions are separated by commas and negated by an exclamation mark"_test = [] {
        expect(std::ranges::equal(parseDisplayConditionsList(" editable , !compact,!isLandscape"), std::vector{DisplayCondition{.name = "editable", .negated = false}, DisplayCondition{.name = "compact", .negated = true}, DisplayCondition{.name = "isLandscape", .negated = true}}));
        expect(std::ranges::equal(parseDisplayConditionsList("editable,"), std::vector{DisplayCondition{.name = "editable", .negated = false}, DisplayCondition{.name = "", .negated = false}})) << "an empty item is a condition with an empty name";
    };

    "attributes may be quoted with apostrophes and have whitespace around the equals sign"_test = [] { expect(std::ranges::equal(parseAttributesFromStartTag(R"svg(rect data-widget = 'page' data-v-size= 'auto' data-tooltip='say "hi"'/)svg"), Attributes{{"data-widget", "page"}, {"data-v-size", "auto"}, {"data-tooltip", R"(say "hi")"}})); };

    "a > inside an attribute value does not end the tag"_test = [] {
        constexpr std::string_view kSource = R"svg(<rect data-tooltip="x>y" width="10"/><rect/>)svg";
        expect(eq(findEndOfSvgTag(kSource, 0UZ), kSource.find("/>") + 1UZ));
    };

    "the elements of a text are in document order, each linked to its parent, with comments, CDATA and declarations left out"_test = [] {
        const std::vector<SvgElement> elements = parseSvgElements(R"svg(<?xml version="1.0"?><!DOCTYPE svg><svg><!-- <rect id="comment"/> --><g><style><![CDATA[ g > rect {} ]]></style><rect/></g><circle/></svg>)svg");
        expect(std::ranges::equal(elements | std::views::transform(&SvgElement::name), std::vector<std::string_view>{"svg", "g", "style", "rect", "circle"}));
        expect(elements.size() == 5UZ && !elements[0].parent && elements[1].parent == 0UZ && elements[2].parent == 1UZ && elements[3].parent == 1UZ && elements[4].parent == 0UZ);
    };

    "only layout data tags make a layout node, not other attributes or style declarations"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <g id="root" data-display-mode="vbox" class="page" inkscape:label="Layer 1" style="fill:red;stroke:blue">
              <rect id="styled" style="data-widget: clock" width="10" height="10"/>
              <rect id="classified" class="data-widget" data="widget" width="10" height="10"/>
              <rect id="unknownDataOnly" data-tooltip="hello" width="10" height="10"/>
              <rect id="statusBar" data-statusbar="" width="10" height="10"/>
            </g>)svg"));
        expect(eq(idsOfNodes(layout), std::string{"root statusBar"}));
        expect(nodeWithId(layout, "statusBar").isStatusBar);
        expect(layout.warnings.empty());
    };
};

const boost::ut::suite<"SvgLayoutParser tree"> treeTests = [] {
    "layout nodes are in document order, each linked to its nearest layout ancestor, with plain groups and shapes in between"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <g id="root" data-display-mode="vbox">
              <rect width="200" height="200" fill="black"/>
              <g id="header" data-display-mode="hbox">
                <g>
                  <rect id="logo" data-widget="logo" width="10" height="10"/>
                </g>
                <rect id="title" data-widget="title" width="10" height="10"/>
              </g>
              <rect id="page" data-widget="page" width="10" height="10"/>
            </g>)svg"));
        expect(eq(idsOfNodes(layout), std::string{"root header logo title page"}));
        expect(!layout.nodes[0].parent.has_value());
        expect(layout.nodes[0].children == std::vector<std::size_t>{1UZ, 4UZ});
        expect(layout.nodes[1].parent == 0UZ);
        expect(layout.nodes[1].children == std::vector<std::size_t>{2UZ, 3UZ});
        expect(layout.nodes[2].parent == 1UZ) << "through the plain group";
        expect(layout.nodes[3].parent == 1UZ);
        expect(layout.nodes[4].parent == 0UZ);
        expect(layout.warnings.empty());
    };

    "the root SVG element can be the root layout node"_test = [] {
        const SvgLayout layout = parsedLayout(R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 50" data-display-mode="stack"><rect data-widget="page" width="100" height="50"/></svg>)svg");
        expect(eq(layout.nodes.size(), 2UZ));
        expect(layout.nodes[0].displayMode == DisplayMode::Stack);
        expect(layout.nodes[1].parent == 0UZ);
    };

    "only the first outermost layout node is the root, later ones are warned about and left out with their subtrees"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <rect id="background" width="200" height="200"/>
            <g id="first" data-display-mode="vbox"><rect id="page" data-widget="page" width="10" height="10"/></g>
            <g id="second" data-display-mode="vbox"><rect id="clock" data-widget="clock" width="10" height="10"/></g>)svg"));
        expect(eq(idsOfNodes(layout), std::string{"first page"}));
        expect(eq(layout.warnings.size(), 1UZ));
    };

    "the children of a widget are warned about and left out"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <g id="root" data-display-mode="vbox">
              <g id="page" data-widget="page">
                <rect id="inner" data-widget="clock" width="10" height="10"/>
                <g id="innerGroup" data-display-mode="hbox"><rect id="innerMost" data-widget="logo" width="10" height="10"/></g>
              </g>
              <rect id="after" data-widget="title" width="10" height="10"/>
            </g>)svg"));
        expect(eq(idsOfNodes(layout), std::string{"root page after"}));
        expect(nodeWithId(layout, "page").children.empty());
        expect(nodeWithId(layout, "after").parent == 0UZ);
        expect(eq(layout.warnings.size(), 2UZ)) << "one for each layout child of the widget";
    };

    "a fill color on a node with layout children is warned about and ignored"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <g id="root" data-display-mode="stack" data-fill-color="highlight01">
              <rect id="page" data-widget="page" width="10" height="10"/>
            </g>)svg"));
        expect(nodeWithId(layout, "root").fillColor.empty());
        expect(eq(layout.warnings.size(), 1UZ));
        expect(anyWarningMentions(layout.warnings, "data-fill-color"));
    };

    "a node with layout children but no display mode is warned about and stacks them"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <g id="root" data-v-size="auto"><rect id="page" data-widget="page" width="10" height="10"/></g>)svg"));
        expect(nodeWithId(layout, "root").displayMode == DisplayMode::Stack);
        expect(eq(layout.warnings.size(), 1UZ));
    };

    "nodes without an id get one that is unique in the document and can be found in it"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <g data-display-mode="vbox">
              <rect id="layout-node-1" width="10" height="10"/>
              <rect data-fill-color="highlight01" x="0" y="0" width="10" height="10"/>
              <rect id="authored" data-widget="page" width="10" height="10"/>
              <rect data-fill-color="highlight02" x="0" y="20" width="10" height="10"/>
            </g>)svg"));
        expect(eq(layout.nodes.size(), 4UZ)) << fatal;
        expect(layout.document != nullptr) << fatal;
        std::vector<std::string> ids = layout.nodes | std::views::transform(&LayoutNode::id) | std::ranges::to<std::vector>();
        expect(eq(ids[2], std::string{"authored"})) << "authored ids are kept";
        expect(std::ranges::none_of(ids, [](const std::string& id) { return id.empty() || id == "layout-node-1"; })) << "generated ids differ from the ids of shapes";
        std::ranges::sort(ids);
        expect(std::ranges::adjacent_find(ids) == ids.end()) << "the ids are unique";
        for (const LayoutNode& node : layout.nodes) {
            expect(!layout.document->getElementById(node.id).isNull()) << node.id;
        }
        expect(eq(layout.document->getElementById(layout.nodes[3].id).getBoundingBox().y, 20.f)) << "each generated id names its own element";
    };

    "an SVG file as written by Inkscape parses, with what comments contain left out"_test = [] {
        const SvgLayout layout = parsedLayout(textOfFile(OD_SOURCE_DIR "/ui/test/examples/layouts/qa_inkscape_layout.svg"));
        expect(eq(idsOfNodes(layout), std::string{"layer1 rect1 rect2"}));
        expect(nodeWithId(layout, "rect2").parent == 0UZ);
        expect(layout.warnings.empty());
    };

    "text that is not an SVG document with a layout node is an error"_test = [] {
        const std::vector<std::string> invalidTexts{
            "",
            "hello",
            R"svg(<html><body data-widget="page"></body></html>)svg",
            R"svg(<svg xmlns="http://www.w3.org/2000/svg"><g data-display-mode="vbox"><rect data-widget="page"/></svg>)svg",
            svgDocumentWithBody(R"svg(<g id="group" data-tooltip="hello"><rect width="10" height="10"/></g>)svg"),
        };
        for (const std::string& text : invalidTexts) {
            expect(!parseSvgLayout(text).has_value()) << text;
        }
    };
};

const boost::ut::suite<"SvgLayoutParser display conditions"> displayConditionTests = [] {
    const std::string conditionalLayout = svgDocumentWithBody(R"svg(
        <g id="root" data-display-mode="vbox">
          <rect id="always" data-widget="page" width="10" height="10"/>
          <rect id="editableAndNotCompact" data-widget="toolbar" data-display-conditions="editable,!compact" width="10" height="10"/>
          <g id="onlyCompact" data-display-mode="hbox" data-display-conditions="compact">
            <rect id="clockInCompact" data-widget="clock" width="10" height="10"/>
            <rect id="logoInCompactWhenEditable" data-widget="logo" data-display-conditions="editable" width="10" height="10"/>
          </g>
        </g>)svg");

    "a node is displayed when all of its conditions hold and its parent is displayed"_test = [&conditionalLayout] {
        const SvgLayout layout           = parsedLayout(conditionalLayout);
        const auto      idsDisplayedWhen = [&layout](bool editable, bool compact) {
            const NodeIsDisplayedBools displayedNodes = resolveDisplayedNodes(layout, LayoutConditions{{"editable", editable}, {"compact", compact}});
            expect(displayedNodes.warnings.empty());
            return idsOfDisplayedNodes(layout, displayedNodes.isDisplayed);
        };
        expect(eq(idsDisplayedWhen(false, false), std::string{"root always"}));
        expect(eq(idsDisplayedWhen(true, false), std::string{"root always editableAndNotCompact"}));
        expect(eq(idsDisplayedWhen(false, true), std::string{"root always onlyCompact clockInCompact"}));
        expect(eq(idsDisplayedWhen(true, true), std::string{"root always onlyCompact clockInCompact logoInCompactWhenEditable"}));
    };

    "a condition missing from the given conditions is warned about and is false"_test = [&conditionalLayout] {
        const SvgLayout            layout         = parsedLayout(conditionalLayout);
        const NodeIsDisplayedBools displayedNodes = resolveDisplayedNodes(layout, LayoutConditions{{"editable", true}});
        expect(eq(idsOfDisplayedNodes(layout, displayedNodes.isDisplayed), std::string{"root always editableAndNotCompact"})) << "!compact holds, compact does not";
        expect(eq(displayedNodes.warnings.size(), 2UZ)) << "one for each node with the missing condition";
        expect(anyWarningMentions(displayedNodes.warnings, "compact"));
    };

    "an empty display condition is unknown, so it hides its node"_test = [] {
        const SvgLayout            layout         = parsedLayout(svgDocumentWithBody(R"svg(
            <g id="root" data-display-mode="vbox">
              <rect id="page" data-widget="page" data-display-conditions="editable,,compact" width="10" height="10"/>
            </g>)svg"));
        const NodeIsDisplayedBools displayedNodes = resolveDisplayedNodes(layout, LayoutConditions{{"editable", true}, {"compact", true}});
        expect(eq(idsOfDisplayedNodes(layout, displayedNodes.isDisplayed), std::string{"root"}));
        expect(eq(displayedNodes.warnings.size(), 1UZ));
    };

    "of the displayed nodes with the same widget only the first is displayed, after the conditions are resolved"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <g id="root" data-display-mode="vbox">
              <rect id="landscapeClock" data-widget="clock" data-display-conditions="isLandscape" width="10" height="10"/>
              <g id="portraitGroup" data-display-mode="hbox" data-display-conditions="!isLandscape">
                <rect id="portraitClock" data-widget="clock" width="10" height="10"/>
              </g>
              <rect id="firstPage" data-widget="page" width="10" height="10"/>
              <rect id="secondPage" data-widget="page" width="10" height="10"/>
              <rect id="thirdPage" data-widget="page" width="10" height="10"/>
            </g>)svg"));

        const NodeIsDisplayedBools inLandscape = resolveDisplayedNodes(layout, LayoutConditions{{"isLandscape", true}});
        expect(eq(idsOfDisplayedNodes(layout, inLandscape.isDisplayed), std::string{"root landscapeClock firstPage"}));
        expect(eq(inLandscape.warnings.size(), 2UZ)) << "one for each page after the first; the clock in the hidden group is no duplicate";
        expect(anyWarningMentions(inLandscape.warnings, "secondPage"));
        expect(anyWarningMentions(inLandscape.warnings, "thirdPage"));

        const NodeIsDisplayedBools inPortrait = resolveDisplayedNodes(layout, LayoutConditions{{"isLandscape", false}});
        expect(eq(idsOfDisplayedNodes(layout, inPortrait.isDisplayed), std::string{"root portraitGroup portraitClock firstPage"})) << "the hidden first clock does not count";
        expect(eq(inPortrait.warnings.size(), 2UZ));
    };
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
