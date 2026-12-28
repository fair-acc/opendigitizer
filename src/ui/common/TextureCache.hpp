#ifndef OPENDIGITIZER_UI_COMMON_TEXTURE_CACHE_HPP
#define OPENDIGITIZER_UI_COMMON_TEXTURE_CACHE_HPP

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gr::od {

/// a texture the renderer backend uploads, kept for this and the next frame of the current context; `rgba` gives its straight RGBA when it is not cached;
/// nullptr when that is empty, and beyond 128 MiB in a frame; `owner` keeps an address in `key` from being reused while the texture exists
[[nodiscard]] ImTextureData* cachedTexture(std::string key, std::shared_ptr<const void> owner, int width, int height, const std::function<std::vector<std::uint8_t>()>& rgba);

} // namespace gr::od

#endif // OPENDIGITIZER_UI_COMMON_TEXTURE_CACHE_HPP
