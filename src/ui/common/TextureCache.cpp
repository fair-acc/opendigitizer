#include "TextureCache.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <map>
#include <utility>
#include <vector>

namespace gr::od {

namespace {

constexpr std::size_t kMaxTextureBytesInFrame = 128UZ << 20UZ;

struct CachedTexture {
    std::shared_ptr<const void> owner; // keeps the address in the key from being reused while the texture exists
    ImTextureData*              texture        = nullptr;
    int                         lastDrawnFrame = 0;
};

struct TexturesOfContext {
    std::map<std::string, CachedTexture, std::less<>> drawn;
    std::vector<ImTextureData*>                       released; // until the renderer backend has destroyed them
    int                                               frameOfBytes = -1;
    std::size_t                                       bytesInFrame = 0UZ; // of the textures drawn in frameOfBytes
};

[[nodiscard]] std::map<ImGuiContext*, TexturesOfContext>& texturesOfContexts() {
    static std::map<ImGuiContext*, TexturesOfContext> texturesOfContexts;
    return texturesOfContexts;
}

void deleteTexture(ImTextureData* texture) {
    ImGui::UnregisterUserTexture(texture);
    IM_DELETE(texture);
}

void releaseTexture(ImTextureData* texture) {
    // as ImFontAtlas does: the backend destroys only textures unused for a frame, and one it never saw has nothing to destroy
    texture->WantDestroyNextFrame = true;
    texture->UnusedFrames         = 1;
    texture->SetStatus(texture->TexID == ImTextureID_Invalid ? ImTextureStatus_Destroyed : ImTextureStatus_WantDestroy);
}

void releaseTexturesNotDrawnInLastFrame(ImGuiContext* context, ImGuiContextHook* /*hook*/) {
    TexturesOfContext& textures = texturesOfContexts()[context];
    std::erase_if(textures.released, [](ImTextureData* texture) {
        if (texture->Status != ImTextureStatus_Destroyed) {
            return false;
        }
        deleteTexture(texture);
        return true;
    });
    // the hook runs before NewFrame() counts the new frame: FrameCount is the one of the frame that ended
    std::erase_if(textures.drawn, [&textures, lastFrame = context->FrameCount](const auto& keyAndTexture) {
        if (keyAndTexture.second.lastDrawnFrame == lastFrame) {
            return false;
        }
        releaseTexture(keyAndTexture.second.texture);
        textures.released.push_back(keyAndTexture.second.texture);
        return true;
    });
}

void deleteTexturesOfContext(ImGuiContext* context, ImGuiContextHook* /*hook*/) {
    const auto found = texturesOfContexts().find(context);
    for (const auto& [key, cachedTexture] : found->second.drawn) {
        deleteTexture(cachedTexture.texture);
    }
    for (ImTextureData* texture : found->second.released) {
        deleteTexture(texture);
    }
    texturesOfContexts().erase(found);
}

[[nodiscard]] TexturesOfContext& texturesOfCurrentContext() {
    ImGuiContext* context            = ImGui::GetCurrentContext();
    const auto [textures, isCreated] = texturesOfContexts().try_emplace(context);
    if (isCreated) {
        ImGuiContextHook releaseHook;
        releaseHook.Type     = ImGuiContextHookType_NewFramePre;
        releaseHook.Callback = &releaseTexturesNotDrawnInLastFrame;
        ImGui::AddContextHook(context, &releaseHook);
        ImGuiContextHook shutdownHook;
        shutdownHook.Type     = ImGuiContextHookType_Shutdown;
        shutdownHook.Callback = &deleteTexturesOfContext;
        ImGui::AddContextHook(context, &shutdownHook);
    }
    return textures->second;
}

} // namespace

ImTextureData* cachedTexture(std::string key, std::shared_ptr<const void> owner, int width, int height, const std::function<std::vector<std::uint8_t>()>& rgba) {
    TexturesOfContext& textures = texturesOfCurrentContext();
    const int          frame    = ImGui::GetFrameCount();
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
        const std::vector<std::uint8_t> pixels = rgba();
        if (pixels.empty()) {
            return nullptr;
        }
        auto* texture = IM_NEW(ImTextureData)();
        texture->Create(ImTextureFormat_RGBA32, width, height);
        std::ranges::copy(pixels, static_cast<std::uint8_t*>(texture->GetPixels()));
        ImGui::RegisterUserTexture(texture);
        found = textures.drawn.emplace(std::move(key), CachedTexture{.owner = std::move(owner), .texture = texture, .lastDrawnFrame = 0}).first;
    }
    found->second.lastDrawnFrame = frame;
    return found->second.texture;
}

} // namespace gr::od
