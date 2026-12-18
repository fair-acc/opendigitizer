#include "SvgLayoutDecorations.hpp"

#include "SvgRasterizer.hpp"

#include <imgui_internal.h>

#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace gr::od::layout {

namespace {

struct MaskTextureKey {
    const lunasvg::Document* document = nullptr;
    std::string              elementId;
    int                      width  = 0;
    int                      height = 0;

    auto operator<=>(const MaskTextureKey&) const = default;
};

struct MaskTexture {
    std::shared_ptr<const lunasvg::Document> document; // keeps the address in the key from being reused while the texture exists
    ImTextureData*                           texture        = nullptr;
    int                                      lastDrawnFrame = 0;
};

struct MaskTexturesOfContext {
    std::map<MaskTextureKey, MaskTexture> drawn;
    std::vector<ImTextureData*>           released; // until the renderer backend has destroyed them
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
    // as ImFontAtlas releases its textures: the flag keeps the status at Destroyed once the backend has destroyed it, and the
    // backend destroys only textures unused for a frame. A texture that never reached the backend has nothing to destroy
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

/// a white texture whose alpha is the coverage of the element of `layout` with the id `elementId`, nullptr when the
/// element covers nothing
[[nodiscard]] ImTextureData* createMaskTexture(const SvgLayout& layout, const std::string& elementId, int width, int height) {
    const std::vector<std::uint8_t> coverage = rasterizeElementToAlphaMask(*layout.document, elementId, width, height);
    if (coverage.empty()) {
        return nullptr;
    }
    auto* texture = IM_NEW(ImTextureData)();
    texture->Create(ImTextureFormat_RGBA32, width, height);
    auto* pixels = static_cast<std::uint8_t*>(texture->GetPixels());
    for (std::size_t pixel = 0UZ; pixel < coverage.size(); ++pixel) {
        pixels[pixel * 4UZ]       = 0xFFU;
        pixels[pixel * 4UZ + 1UZ] = 0xFFU;
        pixels[pixel * 4UZ + 2UZ] = 0xFFU;
        pixels[pixel * 4UZ + 3UZ] = coverage[pixel];
    }
    ImGui::RegisterUserTexture(texture);
    return texture;
}

/// the mask texture of the element of `layout` with the id `elementId` at `width` x `height` pixels, kept for this and the
/// next frame
[[nodiscard]] ImTextureData* maskTextureOfElementAtSize(const SvgLayout& layout, const std::string& elementId, int width, int height) {
    MaskTexturesOfContext& textures = maskTexturesOfCurrentContext();
    const MaskTextureKey   key{.document = layout.document.get(), .elementId = elementId, .width = width, .height = height};
    auto                   found = textures.drawn.find(key);
    if (found == textures.drawn.end()) {
        ImTextureData* texture = createMaskTexture(layout, elementId, width, height);
        if (texture == nullptr) {
            return nullptr;
        }
        found = textures.drawn.emplace(key, MaskTexture{.document = layout.document, .texture = texture, .lastDrawnFrame = 0}).first;
    }
    found->second.lastDrawnFrame = ImGui::GetFrameCount();
    return found->second.texture;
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
    const ImVec2 framebufferScale = ImGui::GetIO().DisplayFramebufferScale;
    const int    width            = static_cast<int>(std::lround(rect->GetWidth() * framebufferScale.x));
    const int    height           = static_cast<int>(std::lround(rect->GetHeight() * framebufferScale.y));
    if (width <= 0 || height <= 0) {
        return;
    }
    if (ImTextureData* texture = maskTextureOfElementAtSize(layout, layoutNode.id, width, height)) {
        const ImRect visible = visibleRectOfNode(layout, placed, node);
        drawList.PushClipRect(visible.Min, visible.Max, true);
        drawList.AddImage(texture->GetTexRef(), rect->Min, rect->Max, ImVec2{0.f, 0.f}, ImVec2{1.f, 1.f}, ImGui::ColorConvertFloat4ToU32(color));
        drawList.PopClipRect();
    }
}

} // namespace gr::od::layout
