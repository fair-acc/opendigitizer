#include "DashboardBlocks.hpp"
#include "charts/BlockTypes.hpp"

#include <opendigitizer/video/AcousticImage.hpp>
#include <opendigitizer/video/BrowserMicrophonePairs.hpp>
#include <opendigitizer/video/CameraSource.hpp>
#include <opendigitizer/video/ImageTransforms.hpp>

namespace gr::od {

void registerVideoBlocks(gr::BlockRegistry& registry) {
    std::ignore = registry.insert<opendigitizer::video::CameraSource>();
    insertBlocks<opendigitizer::video::GreyScale, float, double, std::uint32_t>(registry);
    insertBlocks<opendigitizer::video::ImageCrop, float, double, std::uint32_t>(registry);
    insertBlocks<opendigitizer::video::ImageResize, float, double, std::uint32_t>(registry);
    insertBlocks<opendigitizer::video::ImageDistortion, float, double, std::uint32_t>(registry);
    std::ignore = registry.insert<opendigitizer::video::AcousticImage>();
#if defined(__EMSCRIPTEN__)
    std::ignore = registry.insert<opendigitizer::video::BrowserMicrophonePairs>();
#endif
}

} // namespace gr::od
