#include "components/BlockOutline.hpp"

#include <boost/ut.hpp>

#include <gnuradio-4.0/meta/reflection.hpp>

#include <cmath>
#include <cstddef>
#include <format>
#include <string>

using namespace boost::ut;
using gr::BlockShape;
using gr::od::PortAnchor;

namespace {

constexpr float kTolerance = 1e-3f;

[[nodiscard]] bool near(ImVec2 a, ImVec2 b) { return std::abs(a.x - b.x) < kTolerance && std::abs(a.y - b.y) < kTolerance; }

[[nodiscard]] std::string show(ImVec2 v) { return std::format("({}, {})", v.x, v.y); }

const suite<"block outlines"> blockOutlineTests = [] {
    "rectangle, source and sink show name and settings, a pill only its name, the others only the glyph"_test = [] {
        for (const BlockShape shape : gr::meta::enumValues<BlockShape>()) {
            const bool framed = shape == BlockShape::rectangle || shape == BlockShape::source || shape == BlockShape::sink;
            expect(gr::od::showsName(shape, false) == (framed || shape == BlockShape::pill)) << gr::meta::enumName(shape).value_or("");
            expect(gr::od::showsSettings(shape, false) == framed) << gr::meta::enumName(shape).value_or("");
            expect(!gr::od::showsName(shape, true)) << "an own outline shows only the glyph";
        }
    };

    "a circle puts the first input left, the second at the bottom, the output right"_test = [] {
        const ImVec2 size{44.f, 44.f};
        const auto   anchors = gr::od::portAnchorsOfOutline(BlockShape::circle, size, 2UZ, 1UZ);
        expect(eq(anchors.inputs.size(), 2UZ) && eq(anchors.outputs.size(), 1UZ)) << fatal;
        expect(near(anchors.inputs[0].position, {0.f, 22.f})) << show(anchors.inputs[0].position);
        expect(near(anchors.inputs[1].position, {22.f, 44.f})) << show(anchors.inputs[1].position);
        expect(near(anchors.outputs[0].position, {44.f, 22.f})) << show(anchors.outputs[0].position);
        expect(near(anchors.inputs[1].direction, {0.f, 1.f})) << "links leave a circle radially: " << show(anchors.inputs[1].direction);
    };

    "a circle places ports beyond the four between them, a diamond stacks them on its first corner"_test = [] {
        const ImVec2 size{44.f, 44.f};
        const auto   circle = gr::od::portAnchorsOfOutline(BlockShape::circle, size, 3UZ, 2UZ);
        expect(near(circle.inputs[0].position, {0.f, 22.f}) && near(circle.inputs[1].position, {22.f, 44.f}) && near(circle.inputs[2].position, {22.f, 0.f}));
        const ImVec2 between = circle.outputs[1].position - ImVec2{22.f, 22.f};
        expect(between.x > 0.f && between.y > 0.f) << "the second output between the right and the bottom: " << show(circle.outputs[1].position);
        expect(std::abs(std::hypot(between.x, between.y) - 22.f) < kTolerance) << "on the circle";

        const auto diamond = gr::od::portAnchorsOfOutline(BlockShape::diamond, ImVec2{64.f, 56.f}, 1UZ, 3UZ);
        expect(near(diamond.inputs[0].position, {0.f, 28.f}));
        expect(near(diamond.outputs[0].position, {64.f, 28.f}) && near(diamond.outputs[1].position, {32.f, 56.f}) && near(diamond.outputs[2].position, {32.f, 0.f}));
        expect(near(diamond.outputs[1].direction, {0.f, 1.f}));
        const auto crowded = gr::od::portAnchorsOfOutline(BlockShape::diamond, ImVec2{64.f, 56.f}, 3UZ, 3UZ);
        expect(near(crowded.outputs[2].position, {64.f, 28.f})) << "beyond its corners a diamond stacks on the first: " << show(crowded.outputs[2].position);
    };

    "a source's output sits on its point, a sink's input in its notch"_test = [] {
        const ImVec2 size{168.f, 70.f};
        const auto   source = gr::od::portAnchorsOfOutline(BlockShape::source, size, 0UZ, 1UZ);
        expect(near(source.outputs[0].position, {168.f, 35.f})) << show(source.outputs[0].position);
        const auto sink = gr::od::portAnchorsOfOutline(BlockShape::sink, size, 1UZ, 0UZ);
        expect(sink.inputs[0].position.x > 0.f && std::abs(sink.inputs[0].position.y - 35.f) < kTolerance) << show(sink.inputs[0].position);
    };

    "N ports of a side sit at (i + 1/2)/N of its length"_test = [] {
        const auto merging = gr::od::portAnchorsOfOutline(BlockShape::merging, ImVec2{44.f, 48.f}, 2UZ, 1UZ);
        expect(near(merging.inputs[0].position, {0.f, 12.f}) && near(merging.inputs[1].position, {0.f, 36.f}));
        expect(near(merging.outputs[0].position, {44.f, 24.f}));
        const auto triangle = gr::od::portAnchorsOfOutline(BlockShape::triangle, ImVec2{48.f, 48.f}, 1UZ, 1UZ);
        expect(near(triangle.outputs[0].position, {48.f, 24.f})) << "the apex";
    };

    "a glyph-only outline grows along its port axis when its ports crowd, the glyph box stays inside"_test = [] {
        const ImVec2 plain   = gr::od::glyphOnlyOutlineSize(BlockShape::splitting, 1UZ, 1UZ, 30.f, 1000.f, 10.f);
        const ImVec2 crowded = gr::od::glyphOnlyOutlineSize(BlockShape::splitting, 1UZ, 8UZ, 30.f, 1000.f, 10.f);
        expect(eq(plain.x, crowded.x));
        expect(crowded.y >= 80.f - kTolerance) << "8 ports, 10 apart: " << show(crowded);
        for (const BlockShape shape : gr::meta::enumValues<BlockShape>()) {
            const ImVec2 size = gr::od::glyphOnlyOutlineSize(shape, 1UZ, 1UZ, 40.f, 1000.f, 10.f);
            const ImRect box  = gr::od::glyphBoxOfOutline(shape, size, 40.f);
            expect(box.Min.x >= 0.f && box.Min.y >= 0.f && box.Max.x <= size.x && box.Max.y <= size.y) << gr::meta::enumName(shape).value_or("");
            expect(std::abs(box.GetWidth() - box.GetHeight()) < kTolerance) << "square";
        }
    };

    "a glyph-only outline is at most as high as asked, keeping its aspect and the glyph side, and grows beyond only for crowded ports"_test = [] {
        const ImVec2 capped = gr::od::glyphOnlyOutlineSize(BlockShape::diamond, 1UZ, 1UZ, 48.f, 56.f, 10.f);
        expect(near(capped, {64.f, 56.f})) << show(capped);
        const ImRect box = gr::od::glyphBoxOfOutline(BlockShape::diamond, capped, 48.f);
        expect(near(box.GetSize(), {48.f, 48.f}) && near(box.GetCenter(), {32.f, 28.f})) << show(box.GetSize());
        const ImVec2 crowded = gr::od::glyphOnlyOutlineSize(BlockShape::merging, 9UZ, 1UZ, 60.f, 48.f, 10.f);
        expect(crowded.y >= 90.f - kTolerance) << show(crowded);
    };

    "an own outline places its glyph in gr-symbol and its ports on gr-left and gr-right"_test = [] {
        const auto outline = gr::od::parseOwnOutline(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48"><path d="M10 6H38L42 24L38 42H10Z" fill="none" stroke="currentColor"/>)"
                                                     R"(<g id="gr-layout" visibility="hidden"><rect id="gr-symbol" x="16" y="15" width="18" height="18"/>)"
                                                     R"(<path id="gr-left" d="M10 6 V42"/><path id="gr-right" d="M38 6 L42 24 L38 42"/></g></svg>)");
        expect(outline.has_value()) << fatal;
        const ImVec2 size = gr::od::ownOutlineSize(*outline, 36.f, 1000.f);
        expect(near(size, {96.f, 96.f}));
        const ImRect box = gr::od::glyphBoxOfOutline(*outline, size, 36.f);
        expect(near(box.Min, {32.f, 30.f}) && near(box.Max, {68.f, 66.f})) << show(box.Min) << show(box.Max);
        const auto anchors = gr::od::portAnchorsOfOutline(*outline, size, 2UZ, 1UZ);
        expect(near(anchors.inputs[0].position, {20.f, 30.f}) && near(anchors.inputs[1].position, {20.f, 66.f}));
        expect(near(anchors.outputs[0].position, {84.f, 48.f})) << "the middle of the right side's length: " << show(anchors.outputs[0].position);

        const auto plain        = gr::od::parseOwnOutline(R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 24"><path d="M0 0H48V24H0Z" fill="none" stroke="currentColor"/></svg>)");
        const auto plainAnchors = gr::od::portAnchorsOfOutline(*plain, ImVec2{48.f, 24.f}, 1UZ, 1UZ);
        expect(near(plainAnchors.inputs[0].position, {0.f, 12.f}) && near(plainAnchors.outputs[0].position, {48.f, 12.f})) << "without gr-layout: the left and right edges";
    };
};

} // namespace

int main() { /* tests are statically executed */ }
