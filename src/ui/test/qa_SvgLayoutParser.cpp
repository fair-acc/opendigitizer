#include "layout/SvgLayout.hpp"

#include <boost/ut.hpp>

#include <lunasvg.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <filesystem>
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

std::string svgDocumentWithBody(std::string_view body) { return std::format(R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="200" height="200" viewBox="0 0 200 200">{}</svg>)svg", body); }

SvgLayout parsedLayout(std::string_view svgText) {
    auto layout = parseSvgLayout(svgText);
    expect(layout.has_value()) << "the layout parses:" << layout.error_or("") << fatal;
    return std::move(*layout);
}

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
            data-widget=" clock " data-fill-color="highlights.0" data-text-color="text01" data-statusbar="")svg");
        const LayoutNode& node   = layout.nodes.front();
        expect(layout.warnings.empty());
        expect(node.displayMode == DisplayMode::grid);
        expect(node.gridRows == std::vector{layoutSizeOfKind(Content), layoutSizeOfKind(Auto), layoutSizeOfKind(Pixels, 12.f), layoutSizeOfKind(Percent, 25.f)});
        expect(node.gridColumns == std::vector{layoutSizeOfKind(Auto), layoutSizeOfKind(Pixels, 40.f)});
        expect(node.horizontalSize == layoutSizeOfKind(Pixels, 30.f));
        expect(node.verticalSize == layoutSizeOfKind(Percent, 50.f));
        expect(node.aspectRatio == AspectRatio::square);
        expect(node.alignIn == AlignIn::parent);
        expect(node.displayConditions == std::vector{DisplayCondition{.name = "editable", .negated = false}, DisplayCondition{.name = "compact", .negated = true}});
        expect(node.widget == "clock");
        expect(node.fillColor == "highlights.0");
        expect(node.textColor == "text01");
        expect(node.isStatusBar);
    };

    "a node has the default values for the attributes it does not have"_test = [] {
        const SvgLayout   layout = parsedLayoutOfRectWithAttributes(R"svg(data-h-size="content")svg");
        const LayoutNode& node   = layout.nodes.front();
        expect(node.widget.empty());
        expect(node.displayMode == DisplayMode::none);
        expect(node.gridRows.empty());
        expect(node.gridColumns.empty());
        expect(node.verticalSize == layoutSizeOfKind(Content));
        expect(node.aspectRatio == AspectRatio::free);
        expect(node.alignIn == AlignIn::cell);
        expect(node.displayConditions.empty());
        expect(node.fillColor.empty());
        expect(node.textColor.empty());
        expect(!node.isStatusBar);
        expect(!node.parent.has_value());
        expect(node.children.empty());
        expect(layout.warnings.empty());
    };

    "every display mode is read"_test = [] {
        for (const auto& [text, displayMode] : std::vector<std::pair<std::string, DisplayMode>>{{"grid", DisplayMode::grid}, {"hbox", DisplayMode::hbox}, {"vbox", DisplayMode::vbox}, {"stack", DisplayMode::stack}}) {
            const SvgLayout layout = parsedLayoutOfRectWithAttributes(std::format("data-display-mode=\"{}\"", text));
            expect(layout.nodes.front().displayMode == displayMode) << text;
            expect(layout.warnings.empty());
        }
    };

    "unknown values of the named attributes are warned about and replaced by the defaults"_test = [] {
        const SvgLayout   layout = parsedLayoutOfRectWithAttributes(R"svg(data-display-mode="flex" data-aspect-ratio="wide" data-align-in="window")svg");
        const LayoutNode& node   = layout.nodes.front();
        expect(node.displayMode == DisplayMode::none);
        expect(node.aspectRatio == AspectRatio::free);
        expect(node.alignIn == AlignIn::cell);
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

    "sizes beyond the maximum are warned about and read as content"_test = [] {
        expect(!parseLayoutSize("65537px").has_value());
        expect(!parseLayoutSize("1e30%").has_value());
        expect(parseLayoutSize("65536px").has_value());
        const SvgLayout layout = parsedLayoutOfRectWithAttributes(R"svg(data-h-size="100000px")svg");
        expect(layout.nodes.front().horizontalSize == layoutSizeOfKind(Content));
        expect(anyWarningMentions(layout.warnings, "100000px"));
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
        const std::vector<SvgElement> elements = parseSvgElements(R"svg(<?xml version="1.0"?><!DOCTYPE svg><svg><!-- <rect id="comment"/> --><g><style><![CDATA[ g > rect {} /* <g> */ ]]></style><rect/></g><circle/></svg>)svg");
        expect(std::ranges::equal(elements | std::views::transform(&SvgElement::name), std::vector<std::string_view>{"svg", "g", "style", "rect", "circle"}));
        expect(elements.size() == 5UZ && !elements[0].parent && elements[1].parent == 0UZ && elements[2].parent == 1UZ && elements[3].parent == 1UZ && elements[4].parent == 0UZ);
        expect(std::ranges::equal(elements | std::views::transform(&SvgElement::depth), std::vector{0UZ, 1UZ, 2UZ, 2UZ, 1UZ}));
    };

    "a document nested too deeply is refused"_test = [] {
        std::string body;
        for (std::size_t depth = 0UZ; depth < kMaxSvgElementDepth; ++depth) {
            body += "<g>";
        }
        body += R"svg(<rect data-widget="page" width="1" height="1"/>)svg";
        for (std::size_t depth = 0UZ; depth < kMaxSvgElementDepth; ++depth) {
            body += "</g>";
        }
        const auto parsed = parseSvgLayout(svgDocumentWithBody(body));
        expect(!parsed.has_value());
        expect(!parsed.has_value() && parsed.error().contains("deep"));
    };

    "a document that would read outside of itself or multiply its contents is refused before it is rendered"_test = [] {
        constexpr std::string_view kPage = R"svg(<rect data-widget="page" width="1" height="1"/>)svg";
        for (const std::string& body : {std::format(R"svg(<image href="/etc/hostname" width="1" height="1"/>{})svg", kPage), std::format(R"svg(<svg:image xlink:href="data:," width="1" height="1"/>{})svg", kPage), std::format(R"svg(<use href="other.svg#shape"/>{})svg", kPage), std::format(R"svg(<defs><g id="one"><rect width="1" height="1"/></g><g id="two"><use href="#one"/><use href="#one"/></g></defs><use href="#two"/>{})svg", kPage)}) {
            const auto parsed = parseSvgLayout(svgDocumentWithBody(body));
            expect(!parsed.has_value()) << body;
        }
        std::string manyUses = R"svg(<defs><rect id="shape" width="1" height="1"/></defs>)svg";
        for (std::size_t use = 0UZ; use <= kMaxSvgUseElements; ++use) {
            manyUses += R"svg(<use href="#shape"/>)svg";
        }
        expect(!parseSvgLayout(svgDocumentWithBody(manyUses + std::string(kPage))).has_value()) << "too many <use>";
        expect(parseSvgLayout(svgDocumentWithBody(std::format(R"svg(<defs><rect id="shape" width="1" height="1"/></defs><use href="#shape"/><use xlink:href=" #shape"/>{})svg", kPage))).has_value()) << "a <use> of an element of the document";
        std::string manyElements;
        for (std::size_t element = 0UZ; element < kMaxSvgElements; ++element) {
            manyElements += "<g/>";
        }
        expect(!parseSvgLayout(svgDocumentWithBody(manyElements + std::string(kPage))).has_value()) << "too many elements";
    };

    "warnings name the line of their element, and beyond the maximum count they are summed up"_test = [] {
        std::string body = R"svg(<g id="root" data-display-mode="vbox">)svg";
        for (std::size_t item = 0UZ; item <= kMaxLayoutWarnings; ++item) {
            body += "\n<rect data-display-mode=\"unknown\" width=\"1\" height=\"1\"/>";
        }
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(body + "</g>"));
        expect(eq(layout.warnings.size(), kMaxLayoutWarnings + 1UZ));
        expect(layout.warnings.front().starts_with("line 2, <rect>")) << layout.warnings.front();
        expect(layout.warnings[1UZ].starts_with("line 3, <rect>")) << layout.warnings[1UZ];
        expect(layout.warnings.back().contains("more warnings")) << layout.warnings.back();
    };

    "an id used by more than one element is warned about"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <g id="root" data-display-mode="vbox">
              <rect id="twin" data-fill-color="highlights.0" width="10" height="10"/>
              <rect id="twin" width="10" height="10"/>
            </g>)svg"));
        expect(eq(layout.warnings.size(), 1UZ));
        expect(anyWarningMentions(layout.warnings, "twin"));
    };

    "a rect with only geometry under groups without effects is a plain rect"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <g id="root" data-display-mode="vbox">
              <rect id="plain" data-fill-color="a" x="1" y="2" width="10" height="10"/>
              <rect id="rounded" data-fill-color="a" rx="2" width="10" height="10"/>
              <rect id="empty" data-fill-color="a" width="0" height="10"/>
              <path id="path" data-fill-color="a" d="M0,0 H10 V10 H0 Z"/>
              <g transform="rotate(10)"><rect id="rotated" data-fill-color="a" width="10" height="10"/></g>
              <g fill="none"><rect id="unfilled" data-fill-color="a" width="10" height="10"/></g>
              <g fill-opacity="0.5"><rect id="translucent" data-fill-color="a" width="10" height="10"/></g>
              <g inkscape:label="Layer"><rect id="labelled" data-fill-color="a" width="10" height="10"/></g>
            </g>)svg"));
        expect(nodeWithId(layout, "plain").isPlainRect);
        expect(nodeWithId(layout, "labelled").isPlainRect) << "an editor's own attributes change nothing";
        for (const std::string_view id : {"root", "rounded", "empty", "path", "rotated", "unfilled", "translucent"}) {
            expect(!nodeWithId(layout, id).isPlainRect) << id;
        }
        const SvgLayout styled = parsedLayout(svgDocumentWithBody(R"svg(<style>rect { opacity: 0.5 }</style><rect id="plain" data-fill-color="a" width="10" height="10"/>)svg"));
        expect(!nodeWithId(styled, "plain").isPlainRect) << "a style sheet may change any rect";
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
        expect(layout.nodes[0].displayMode == DisplayMode::stack);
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
            <g id="root" data-display-mode="stack" data-fill-color="highlights.0">
              <rect id="page" data-widget="page" width="10" height="10"/>
            </g>)svg"));
        expect(nodeWithId(layout, "root").fillColor.empty());
        expect(eq(layout.warnings.size(), 1UZ));
        expect(anyWarningMentions(layout.warnings, "data-fill-color"));
    };

    "a node with layout children but no display mode is warned about and stacks them"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <g id="root" data-v-size="auto"><rect id="page" data-widget="page" width="10" height="10"/></g>)svg"));
        expect(nodeWithId(layout, "root").displayMode == DisplayMode::stack);
        expect(eq(layout.warnings.size(), 1UZ));
    };

    "nodes without an id get one that is unique in the document and can be found in it"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(
            <g data-display-mode="vbox">
              <rect id="layout-node-1" width="10" height="10"/>
              <rect data-fill-color="highlights.0" x="0" y="0" width="10" height="10"/>
              <rect id="authored" data-widget="page" width="10" height="10"/>
              <rect data-fill-color="highlights.1" x="0" y="20" width="10" height="10"/>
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

    "every bundled layout parses without warnings"_test = [] {
        for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(OD_SOURCE_DIR "/ui/assets/layouts")) {
            if (entry.path().extension() != ".svg") {
                continue;
            }
            const std::string text          = textOfFile(entry.path().c_str());
            std::size_t       layoutsOfFile = 0UZ;
            for (const std::string_view id : {"mainWindow", "flowgraphPage", "blockPanel", "popupFrame"}) {
                if (const std::expected<std::string, std::string> selected = svgDocumentOfElementWithId(text, id); selected) {
                    const SvgLayout layout = parsedLayout(*selected);
                    expect(layout.warnings.empty()) << entry.path().string() << "#" << id << (layout.warnings.empty() ? std::string{} : layout.warnings.front());
                    ++layoutsOfFile;
                }
            }
            if (layoutsOfFile == 0UZ) { // the file of one layout, as LCARS_PopupFrame.svg
                const SvgLayout layout = parsedLayout(text);
                expect(layout.warnings.empty()) << entry.path().string() << (layout.warnings.empty() ? std::string{} : layout.warnings.front());
            }
        }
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

const boost::ut::suite<"SvgLayoutParser drawings"> drawingTests = [] {
    // a frame drawn 300 x 200: 18 px corner rows, a band of 12 % of the height between two that share the rest, 4 px apart
    constexpr std::string_view kFrame = R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="300" height="200" viewBox="0 0 300 200">
  <g data-fill-color="highlights.0"><rect x="0" y="0" width="16" height="200"/></g>
  <rect id="across" data-stretch="x" x="22" y="0" width="256" height="200"/>
  <rect id="upper" data-stretch="y" data-share="44%" x="0" y="18" width="300" height="66"/>
  <rect id="middle" data-stretch="y" data-share="12%" x="0" y="88" width="300" height="24"/>
  <rect id="lower" data-stretch="y" data-share="44%" x="0" y="116" width="300" height="66"/>
  <rect id="contents" data-widget="contents" x="16" y="5" width="268" height="190"/>
  <rect id="middleArea" data-widget="middleArea" x="0" y="88" width="16" height="24"/>
</svg>)svg";

    "bands without a share grow by their drawn length, bands with one by that part of the growth"_test = [] {
        const std::array<StretchBand, 2UZ> byLength{StretchBand{.from = 10.f, .to = 20.f}, StretchBand{.from = 40.f, .to = 70.f}};
        expect(eq(stretchedCoordinate(byLength, 100.f, 140.f, 5.f), 5.f));
        expect(eq(stretchedCoordinate(byLength, 100.f, 140.f, 20.f), 30.f));
        expect(eq(stretchedCoordinate(byLength, 100.f, 140.f, 70.f), 110.f));
        expect(eq(stretchedCoordinate(byLength, 100.f, 140.f, 100.f), 140.f));
        const std::array<StretchBand, 2UZ> byShare{StretchBand{.from = 10.f, .to = 20.f, .share = .75f}, StretchBand{.from = 40.f, .to = 70.f}};
        expect(eq(stretchedCoordinate(byShare, 100.f, 140.f, 20.f), 50.f));
        expect(eq(stretchedCoordinate(byShare, 100.f, 140.f, 100.f), 140.f));
    };

    "a drawing whose fixed parts do not fit is compressed to the length, never past it"_test = [] {
        const std::array<StretchBand, 1UZ> narrowBand{StretchBand{.from = 40.f, .to = 60.f}}; // 80 of 100 do not stretch
        expect(eq(stretchedCoordinate(narrowBand, 100.f, 90.f, 100.f), 90.f)) << "the band takes up the shrinking";
        expect(eq(stretchedCoordinate(narrowBand, 100.f, 40.f, 100.f), 40.f));
        expect(eq(stretchedCoordinate(narrowBand, 100.f, 40.f, 40.f), 20.f));
        expect(eq(stretchedCoordinate(narrowBand, 100.f, 40.f, 60.f), 20.f)) << "the band is gone";
    };

    "a drawing has its widgets' areas, bands and fill colors, and hides the areas and bands"_test = [&kFrame] {
        const SvgLayout layout = parsedLayout(kFrame);
        expect(layout.warnings.empty()) << std::format("{}", layout.warnings);
        expect(layout.drawing != nullptr) << fatal;
        expect(eq(layout.drawing->size.x, 300.f) && eq(layout.drawing->size.y, 200.f));
        expect(eq(layout.drawing->bands[indexOfAxis(ImGuiAxis_X)].size(), 1UZ));
        expect(eq(layout.drawing->bands[indexOfAxis(ImGuiAxis_Y)].size(), 3UZ));
        expect(eq(layout.drawing->bands[indexOfAxis(ImGuiAxis_Y)][1].share, .12f));
        expect(eq(layout.nodes.size(), 4UZ));
        expect(layout.nodes[1].isPartOfDrawing && eq(layout.nodes[1].fillColor, std::string{"highlights.0"}));
        expect(eq(layout.nodes[2].widget, std::string{"contents"}) && eq(layout.nodes[2].drawnRect.Min.x, 16.f) && eq(layout.nodes[2].drawnRect.Max.y, 195.f));
        expect(std::ranges::contains(layout.drawing->bandAndAreaIds, std::string{"middle"}) && std::ranges::contains(layout.drawing->bandAndAreaIds, std::string{"contents"}));
    };

    "a band with a share of the growth keeps its part of the whole when it was drawn with it"_test = [&kFrame] {
        const SvgLayout layout = parsedLayout(kFrame);
        const auto      shown  = resolveDisplayedNodes(layout, {}).isDisplayed;
        for (const float height : {60.f, 137.f, 200.f, 451.f, 1000.f}) {
            const NodeRegionRects placed = resolveLayout(layout, shown, ImRect{ImVec2{10.f, 20.f}, ImVec2{410.f, 20.f + height}}, {});
            expect(placed[3].has_value()) << fatal;
            expect(std::abs(placed[3]->GetHeight() - .12f * height) <= 1.f) << std::format("the middle band at a height of {}", height);
            expect(std::abs(placed[3]->Min.y - (20.f + 18.f + 4.f + .5f * (height - 44.f - .12f * height))) <= 1.f) << std::format("its top at a height of {}", height);
            expect(eq(placed[2]->Min.x, 26.f) && eq(placed[2]->Max.x, 394.f) && eq(placed[2]->Min.y, 25.f) && eq(placed[2]->Max.y, 15.f + height));
        }
    };

    "a drawing prefers the size which gives its widgets their preferred sizes, and at least what does not stretch"_test = [&kFrame] {
        const SvgLayout layout = parsedLayout(kFrame);
        const auto      shown  = resolveDisplayedNodes(layout, {}).isDisplayed;
        const ImVec2    large  = calculateLayoutPreferredSize(layout, shown, {{"contents", {.size = ImVec2{500.f, 300.f}}}});
        expect(eq(large.x, 532.f) && eq(large.y, 310.f));
        const ImVec2 small = calculateLayoutPreferredSize(layout, shown, {{"contents", {.size = ImVec2{1.f, 1.f}}}});
        expect(eq(small.x, 44.f) && eq(small.y, 44.f));
    };

    "a region of a drawing lays out what it holds in where it is stretched to, and drawn shapes can depend on conditions"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(<rect id="band" data-stretch="x" x="50" y="0" width="100" height="200"/>
  <rect id="filler" data-fill-color="highlights.0" data-display-conditions="!editable" x="0" y="0" width="10" height="10"/>
  <svg id="row" data-display-mode="hbox" x="20" y="30" width="160" height="40"><g data-widget="left" data-h-size="30px"/><g data-h-size="auto"/><g data-widget="right" data-h-size="20px" data-v-size="auto"/></svg>)svg"));
        expect(layout.warnings.empty()) << std::format("{}", layout.warnings);
        const auto find = [&layout](std::string_view id) { return static_cast<std::size_t>(std::ranges::find(layout.nodes, id, &LayoutNode::id) - layout.nodes.begin()); };
        expect(eq(layout.nodes[find("row")].drawnRect.Min.x, 20.f) && eq(layout.nodes[find("row")].drawnRect.Max.y, 70.f));
        expect(layout.nodes[find("filler")].isPartOfDrawing && !layout.nodes[find("row")].isPartOfDrawing);
        expect(std::ranges::contains(layout.drawing->bandAndAreaIds, std::string{"row"}) && !std::ranges::contains(layout.drawing->bandAndAreaIds, std::string{"filler"}));

        const DisplayedNodes  shown  = resolveDisplayedNodes(layout, {{"editable", true}});
        const NodeRegionRects placed = resolveLayout(layout, shown.isDisplayed, ImRect{ImVec2{0.f, 0.f}, ImVec2{300.f, 200.f}}, {});
        expect(!placed[find("filler")].has_value());
        const auto rightWidget = std::ranges::find(layout.nodes, std::string_view{"right"}, [](const LayoutNode& node) { return std::string_view{node.widget}; }) - layout.nodes.begin();
        const auto leftWidget  = std::ranges::find(layout.nodes, std::string_view{"left"}, [](const LayoutNode& node) { return std::string_view{node.widget}; }) - layout.nodes.begin();
        expect(eq(placed[static_cast<std::size_t>(leftWidget)]->Min.x, 20.f) && eq(placed[static_cast<std::size_t>(leftWidget)]->Max.x, 50.f));
        expect(eq(placed[static_cast<std::size_t>(rightWidget)]->Min.x, 260.f) && eq(placed[static_cast<std::size_t>(rightWidget)]->Max.x, 280.f));
        expect(eq(placed[static_cast<std::size_t>(rightWidget)]->Min.y, 30.f) && eq(placed[static_cast<std::size_t>(rightWidget)]->Max.y, 70.f));
    };

    "one document holds several layouts, each an <svg> of its own id"_test = [] {
        constexpr std::string_view                    kMaster = R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="900" height="400">
  <style>.band { fill: #7292DF; }</style>
  <svg id="popupFrame" x="0" y="0" width="300" height="200">
    <rect class="band" data-stretch="x" x="100" y="0" width="100" height="200"/>
    <rect data-widget="popupContents" x="10" y="10" width="280" height="180"/>
  </svg>
  <svg id="blockPanel" x="400" y="0" width="400" height="300" data-display-mode="vbox"><g data-widget="blockPropertiesEditor" data-v-size="auto"/></svg>
</svg>)svg";
        const std::expected<std::string, std::string> popup   = svgDocumentOfElementWithId(kMaster, "popupFrame");
        expect(popup.has_value()) << fatal;
        expect(popup->starts_with("<svg") && popup->contains(".band") && !popup->contains("blockPanel"));
        const SvgLayout popupLayout = parsedLayout(*popup);
        expect(popupLayout.drawing != nullptr) << fatal;
        expect(eq(popupLayout.drawing->size.x, 300.f) && eq(popupLayout.drawing->size.y, 200.f)) << "x and y of the layer do not move it";

        const std::expected<std::string, std::string> panel = svgDocumentOfElementWithId(kMaster, "blockPanel");
        expect(panel.has_value()) << fatal;
        const SvgLayout panelLayout = parsedLayout(*panel);
        expect(panelLayout.drawing == nullptr && std::ranges::contains(panelLayout.nodes, std::string{"blockPropertiesEditor"}, &LayoutNode::widget));

        expect(!svgDocumentOfElementWithId(kMaster, "missing").has_value());
        expect(!svgDocumentOfElementWithId(R"svg(<svg xmlns="http://www.w3.org/2000/svg"><g id="group"/></svg>)svg", "group").has_value()) << "only an <svg> is a layout";
        const std::expected<std::string, std::string> withoutNamespace = svgDocumentOfElementWithId(R"svg(<svg><svg id="inner" width="10" height="10"><rect data-widget="w" width="1" height="1"/></svg></svg>)svg", "inner");
        expect(withoutNamespace.has_value() && withoutNamespace->contains(R"(xmlns="http://www.w3.org/2000/svg")"));

        constexpr std::string_view                    kSingle = R"svg(<svg xmlns="http://www.w3.org/2000/svg" id="mainWindow" width="10" height="10"><defs id="defs1"/><style>.a{}</style><rect data-widget="page" width="1" height="1"/></svg>)svg";
        const std::expected<std::string, std::string> root    = svgDocumentOfElementWithId(kSingle, "mainWindow");
        expect(root.has_value() && *root == kSingle) << "the root, as it is";
    };

    "a drawing warns about the attributes of solved layouts and about overlapping bands"_test = [] {
        const SvgLayout layout = parsedLayout(svgDocumentWithBody(R"svg(<rect data-stretch="x" x="10" y="0" width="50" height="10"/><rect data-stretch="x" x="40" y="0" width="50" height="10"/><rect data-widget="contents" data-h-size="auto" x="0" y="0" width="10" height="10"/>)svg"));
        expect(eq(layout.drawing->bands[indexOfAxis(ImGuiAxis_X)].size(), 1UZ));
        expect(std::ranges::any_of(layout.warnings, [](const std::string& warning) { return warning.contains("overlaps"); })) << std::format("{}", layout.warnings);
        expect(std::ranges::any_of(layout.warnings, [](const std::string& warning) { return warning.contains("data-h-size"); })) << std::format("{}", layout.warnings);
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
            const DisplayedNodes displayedNodes = resolveDisplayedNodes(layout, LayoutConditions{{"editable", editable}, {"compact", compact}});
            expect(displayedNodes.warnings.empty());
            return idsOfDisplayedNodes(layout, displayedNodes.isDisplayed);
        };
        expect(eq(idsDisplayedWhen(false, false), std::string{"root always"}));
        expect(eq(idsDisplayedWhen(true, false), std::string{"root always editableAndNotCompact"}));
        expect(eq(idsDisplayedWhen(false, true), std::string{"root always onlyCompact clockInCompact"}));
        expect(eq(idsDisplayedWhen(true, true), std::string{"root always onlyCompact clockInCompact logoInCompactWhenEditable"}));
    };

    "a condition missing from the given conditions is warned about and is false"_test = [&conditionalLayout] {
        const SvgLayout      layout         = parsedLayout(conditionalLayout);
        const DisplayedNodes displayedNodes = resolveDisplayedNodes(layout, LayoutConditions{{"editable", true}});
        expect(eq(idsOfDisplayedNodes(layout, displayedNodes.isDisplayed), std::string{"root always editableAndNotCompact"})) << "!compact holds, compact does not";
        expect(eq(displayedNodes.warnings.size(), 2UZ)) << "one for each node with the missing condition";
        expect(anyWarningMentions(displayedNodes.warnings, "compact"));
    };

    "an empty display condition is unknown, so it hides its node"_test = [] {
        const SvgLayout      layout         = parsedLayout(svgDocumentWithBody(R"svg(
            <g id="root" data-display-mode="vbox">
              <rect id="page" data-widget="page" data-display-conditions="editable,,compact" width="10" height="10"/>
            </g>)svg"));
        const DisplayedNodes displayedNodes = resolveDisplayedNodes(layout, LayoutConditions{{"editable", true}, {"compact", true}});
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

        const DisplayedNodes inLandscape = resolveDisplayedNodes(layout, LayoutConditions{{"isLandscape", true}});
        expect(eq(idsOfDisplayedNodes(layout, inLandscape.isDisplayed), std::string{"root landscapeClock firstPage"}));
        expect(eq(inLandscape.warnings.size(), 2UZ)) << "one for each page after the first; the clock in the hidden group is no duplicate";
        expect(anyWarningMentions(inLandscape.warnings, "secondPage"));
        expect(anyWarningMentions(inLandscape.warnings, "thirdPage"));

        const DisplayedNodes inPortrait = resolveDisplayedNodes(layout, LayoutConditions{{"isLandscape", false}});
        expect(eq(idsOfDisplayedNodes(layout, inPortrait.isDisplayed), std::string{"root portraitGroup portraitClock firstPage"})) << "the hidden first clock does not count";
        expect(eq(inPortrait.warnings.size(), 2UZ));
    };
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
