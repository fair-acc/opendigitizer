#include "SvgLayoutDecorations.hpp"

#include "SvgRasterizer.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace gr::od::layout {

namespace {

constexpr float       kMaxMaskPixels          = 4096.f;
constexpr float       kMaxBoundsPixels        = 1e9f;
constexpr std::size_t kMaxTextureBytesInFrame = 128UZ << 20UZ;

struct CachedTexture {
    std::shared_ptr<const void> owner; // keeps the address in the key from being reused while the texture exists
    ImTextureData*              texture        = nullptr;
    int                         lastDrawnFrame = 0;
};

struct MaskTexturesOfContext {
    std::map<std::string, CachedTexture, std::less<>> drawn;
    std::vector<ImTextureData*>                       released; // until the renderer backend has destroyed them
    int                                               frameOfBytes = -1;
    std::size_t                                       bytesInFrame = 0UZ; // of the textures drawn in frameOfBytes
};

[[nodiscard]] std::map<ImGuiContext*, MaskTexturesOfContext>& maskTexturesOfContexts() {
    static std::map<ImGuiContext*, MaskTexturesOfContext> texturesOfContexts;
    return texturesOfContexts;
}

void deleteMaskTexture(ImTextureData* texture) {
    ImGui::UnregisterUserTexture(texture);
    IM_DELETE(texture);
}

void releaseMaskTexture(ImTextureData* texture) {
    // as ImFontAtlas does: the backend destroys only textures unused for a frame, and one it never saw has nothing to destroy
    texture->WantDestroyNextFrame = true;
    texture->UnusedFrames         = 1;
    texture->SetStatus(texture->TexID == ImTextureID_Invalid ? ImTextureStatus_Destroyed : ImTextureStatus_WantDestroy);
}

void releaseMaskTexturesNotDrawnInLastFrame(ImGuiContext* context, ImGuiContextHook* /*hook*/) {
    MaskTexturesOfContext& textures = maskTexturesOfContexts()[context];
    std::erase_if(textures.released, [](ImTextureData* texture) {
        if (texture->Status != ImTextureStatus_Destroyed) {
            return false;
        }
        deleteMaskTexture(texture);
        return true;
    });
    // the hook runs before NewFrame() counts the new frame: FrameCount is the one of the frame that ended
    std::erase_if(textures.drawn, [&textures, lastFrame = context->FrameCount](const auto& keyAndTexture) {
        if (keyAndTexture.second.lastDrawnFrame == lastFrame) {
            return false;
        }
        releaseMaskTexture(keyAndTexture.second.texture);
        textures.released.push_back(keyAndTexture.second.texture);
        return true;
    });
}

void deleteMaskTexturesOfContext(ImGuiContext* context, ImGuiContextHook* /*hook*/) {
    const auto found = maskTexturesOfContexts().find(context);
    for (const auto& [key, maskTexture] : found->second.drawn) {
        deleteMaskTexture(maskTexture.texture);
    }
    for (ImTextureData* texture : found->second.released) {
        deleteMaskTexture(texture);
    }
    maskTexturesOfContexts().erase(found);
}

[[nodiscard]] MaskTexturesOfContext& maskTexturesOfCurrentContext() {
    ImGuiContext* context            = ImGui::GetCurrentContext();
    const auto [textures, isCreated] = maskTexturesOfContexts().try_emplace(context);
    if (isCreated) {
        ImGuiContextHook releaseHook;
        releaseHook.Type     = ImGuiContextHookType_NewFramePre;
        releaseHook.Callback = &releaseMaskTexturesNotDrawnInLastFrame;
        ImGui::AddContextHook(context, &releaseHook);
        ImGuiContextHook shutdownHook;
        shutdownHook.Type     = ImGuiContextHookType_Shutdown;
        shutdownHook.Callback = &deleteMaskTexturesOfContext;
        ImGui::AddContextHook(context, &shutdownHook);
    }
    return textures->second;
}

/// nullptr when `rgba` is empty
[[nodiscard]] ImTextureData* createTexture(int width, int height, std::span<const std::uint8_t> rgba) {
    if (rgba.empty()) {
        return nullptr;
    }
    auto* texture = IM_NEW(ImTextureData)();
    texture->Create(ImTextureFormat_RGBA32, width, height);
    std::ranges::copy(rgba, static_cast<std::uint8_t*>(texture->GetPixels()));
    ImGui::RegisterUserTexture(texture);
    return texture;
}

[[nodiscard]] std::vector<std::uint8_t> whiteOfCoverage(std::span<const std::uint8_t> coverage) {
    std::vector<std::uint8_t> rgba(coverage.size() * 4UZ, 0xFFU);
    for (std::size_t pixel = 0UZ; pixel < coverage.size(); ++pixel) {
        rgba[pixel * 4UZ + 3UZ] = coverage[pixel];
    }
    return rgba;
}

/// kept for this and the next frame; `create` makes it when it is not cached; none beyond the bytes of a frame
[[nodiscard]] ImTextureData* cachedTexture(std::string key, std::shared_ptr<const void> owner, int width, int height, const std::function<ImTextureData*()>& create) {
    MaskTexturesOfContext& textures = maskTexturesOfCurrentContext();
    const int              frame    = ImGui::GetFrameCount();
    if (std::exchange(textures.frameOfBytes, frame) != frame) {
        textures.bytesInFrame = 0UZ;
    }
    auto found = textures.drawn.find(key);
    if (found == textures.drawn.end() || found->second.lastDrawnFrame != frame) {
        const std::size_t bytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4UZ;
        if (textures.bytesInFrame + bytes > kMaxTextureBytesInFrame) {
            return nullptr;
        }
        textures.bytesInFrame += bytes;
    }
    if (found == textures.drawn.end()) {
        ImTextureData* texture = create();
        if (texture == nullptr) {
            return nullptr;
        }
        found = textures.drawn.emplace(std::move(key), CachedTexture{.owner = std::move(owner), .texture = texture, .lastDrawnFrame = 0}).first;
    }
    found->second.lastDrawnFrame = frame;
    return found->second.texture;
}

struct TileEdges {
    std::vector<float> drawn;
    std::vector<float> placed;
    std::vector<bool>  isStretched; // of the tile after each edge but the last
};

[[nodiscard]] TileEdges tileEdgesAlongAxis(const Drawing& drawing, ImGuiAxis alongAxis, const ImRect& target) {
    const std::size_t axis = indexOfAxis(alongAxis);
    TileEdges         edges;
    const auto        addEdge = [&](float drawn, bool isStretchedAfter) {
        if (!edges.drawn.empty() && drawn <= edges.drawn.back()) {
            edges.isStretched.back() = isStretchedAfter;
            return;
        }
        edges.drawn.push_back(drawn);
        edges.placed.push_back(detail::roundToPixel(target.Min[axis] + detail::stretchedCoordinate(drawing.bands[axis], drawing.size[axis], target.GetSize()[axis], drawn)));
        edges.isStretched.push_back(isStretchedAfter);
    };
    addEdge(0.f, false);
    for (const StretchBand& band : drawing.bands[axis]) {
        addEdge(band.from, true);
        addEdge(band.to, false);
    }
    addEdge(drawing.size[axis], false);
    edges.isStretched.pop_back();
    return edges;
}

} // namespace

ImRect visibleRectOfNode(const SvgLayout& layout, const NodeRegionRects& placed, std::size_t node) {
    ImRect visible = placed[node].value_or(ImRect{});
    for (std::optional<std::size_t> ancestor = layout.nodes[node].parent; ancestor; ancestor = layout.nodes[*ancestor].parent) {
        visible.ClipWithFull(placed[*ancestor].value_or(ImRect{}));
    }
    return visible;
}

void drawLayoutDecorationOfNode(ImDrawList& drawList, const SvgLayout& layout, const NodeRegionRects& placed, std::size_t node, ImVec4 color) {
    const LayoutNode&            layoutNode = layout.nodes[node];
    const std::optional<ImRect>& rect       = placed[node];
    if (layoutNode.fillColor.empty() || !rect) {
        return;
    }
    const ImRect visible = visibleRectOfNode(layout, placed, node);
    if (visible.GetWidth() <= 0.f || visible.GetHeight() <= 0.f) {
        return;
    }
    const ImU32 tint = ImGui::ColorConvertFloat4ToU32(color);
    if (layoutNode.isPlainRect) {
        drawList.AddRectFilled(visible.Min, visible.Max, tint);
        return;
    }
    const ImVec2      framebufferPixels = visible.GetSize() * ImGui::GetIO().DisplayFramebufferScale;
    const ImVec2      scale             = ImGui::GetIO().DisplayFramebufferScale * std::min(1.f, kMaxMaskPixels / std::max(framebufferPixels.x, framebufferPixels.y));
    const auto        toPixels          = [](float length) { return static_cast<int>(std::lround(std::clamp(length, 0.f, kMaxBoundsPixels))); };
    const int         boundsWidth       = toPixels(rect->GetWidth() * scale.x);
    const int         boundsHeight      = toPixels(rect->GetHeight() * scale.y);
    const PixelRegion region{.left = toPixels((visible.Min.x - rect->Min.x) * scale.x), .top = toPixels((visible.Min.y - rect->Min.y) * scale.y), .width = toPixels(visible.GetWidth() * scale.x), .height = toPixels(visible.GetHeight() * scale.y)};
    if (region.width <= 0 || region.height <= 0) {
        return;
    }
    const std::string key = std::format("mask {} {} {}x{} {},{} {}x{}", static_cast<const void*>(layout.document.get()), layoutNode.id, boundsWidth, boundsHeight, region.left, region.top, region.width, region.height);
    if (ImTextureData* texture = cachedTexture(key, layout.document, region.width, region.height, [&] { return createTexture(region.width, region.height, whiteOfCoverage(rasterizeElementToAlphaMask(*layout.document, layoutNode.id, boundsWidth, boundsHeight, region))); })) {
        drawList.AddImage(texture->GetTexRef(), visible.Min, visible.Max, ImVec2{0.f, 0.f}, ImVec2{1.f, 1.f}, tint);
    }
}

void drawSvgInTones(ImDrawList& drawList, std::string_view source, const ImRect& target, const IconTones& tones, bool mirrored) {
    const ImVec2 pixels = target.GetSize() * ImGui::GetIO().DisplayFramebufferScale;
    const int    width  = static_cast<int>(std::lround(std::clamp(pixels.x, 0.f, kMaxMaskPixels)));
    const int    height = static_cast<int>(std::lround(std::clamp(pixels.y, 0.f, kMaxMaskPixels)));
    if (source.empty() || width <= 0 || height <= 0) {
        return;
    }
    const auto        opaque = [](ImU32 colour) { return colour | IM_COL32_A_MASK; };
    const IconTones   drawn{.ink = opaque(tones.ink), .accent = opaque(tones.accent), .secondAccent = opaque(tones.secondAccent)};
    const std::string key = std::format("svg {:016x} {} {}x{} {:08x} {:08x} {:08x}", std::hash<std::string_view>{}(source), source.size(), width, height, drawn.ink, drawn.accent, drawn.secondAccent);
    if (ImTextureData* texture = cachedTexture(key, nullptr, width, height, [&] { return createTexture(width, height, rasterizeSvgInTones(source, drawn, width, height)); })) {
        drawList.AddImage(texture->GetTexRef(), target.Min, target.Max, ImVec2{mirrored ? 1.f : 0.f, 0.f}, ImVec2{mirrored ? 0.f : 1.f, 1.f}, IM_COL32(0xFF, 0xFF, 0xFF, tones.ink >> IM_COL32_A_SHIFT & 0xFFU));
    }
}

void drawStretched(ImDrawList& drawList, const std::shared_ptr<const Drawing>& drawing, const ImRect& target, std::span<const DrawingFill> fills, std::span<const std::string> hiddenIds) {
    const ImVec2 scale  = ImGui::GetIO().DisplayFramebufferScale * std::min(1.f, kMaxMaskPixels / std::max({drawing->size.x, drawing->size.y, 1.f}));
    const int    width  = static_cast<int>(std::lround(std::clamp(drawing->size.x * scale.x, 0.f, kMaxMaskPixels)));
    const int    height = static_cast<int>(std::lround(std::clamp(drawing->size.y * scale.y, 0.f, kMaxMaskPixels)));
    if (width <= 0 || height <= 0) {
        return;
    }
    std::string key = std::format("drawing {} {}x{}", static_cast<const void*>(drawing.get()), width, height);
    for (const DrawingFill& fill : fills) {
        key += std::format(" {}={:08x}", fill.id, fill.color);
    }
    for (const std::string& id : hiddenIds) {
        key += std::format(" -{}", id);
    }
    ImTextureData* texture = cachedTexture(std::move(key), drawing, width, height, [&] { return createTexture(width, height, rasterizeDrawing(*drawing, fills, hiddenIds, width, height)); });
    if (texture == nullptr) {
        return;
    }
    const TileEdges columns = tileEdgesAlongAxis(*drawing, ImGuiAxis_X, target);
    const TileEdges rows    = tileEdgesAlongAxis(*drawing, ImGuiAxis_Y, target);
    // a stretched tile is sampled only between the centres of its outer texels, which are what it repeats
    const ImVec2 halfTexel{.5f / static_cast<float>(width), .5f / static_cast<float>(height)};
    for (std::size_t row = 0UZ; row + 1UZ < rows.drawn.size(); ++row) {
        for (std::size_t column = 0UZ; column + 1UZ < columns.drawn.size(); ++column) {
            const ImVec2 min{columns.placed[column], rows.placed[row]};
            const ImVec2 max{columns.placed[column + 1UZ], rows.placed[row + 1UZ]};
            if (max.x <= min.x || max.y <= min.y) {
                continue;
            }
            ImVec2       uvMin{columns.drawn[column] / drawing->size.x, rows.drawn[row] / drawing->size.y};
            ImVec2       uvMax{columns.drawn[column + 1UZ] / drawing->size.x, rows.drawn[row + 1UZ] / drawing->size.y};
            const ImVec2 inset{columns.isStretched[column] ? halfTexel.x : 0.f, rows.isStretched[row] ? halfTexel.y : 0.f};
            drawList.AddImage(texture->GetTexRef(), min, max, uvMin + inset, uvMax - inset);
        }
    }
}

} // namespace gr::od::layout
