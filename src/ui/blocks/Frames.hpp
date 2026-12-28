#ifndef OPENDIGITIZER_BLOCKS_FRAMES_HPP
#define OPENDIGITIZER_BLOCKS_FRAMES_HPP

#include "Curve.hpp"

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <gnuradio-4.0/DataSet.hpp>

#include <algorithm>
#include <cstdint>
#include <ranges>
#include <span>
#include <string>
#include <vector>

namespace gr::od {

template<typename T>
struct Frames : gr::Block<Frames<T>> {
    using Description = gr::Doc<R""(@brief cuts the stream into DataSets of `frame_length` samples each.

- the axis counts seconds from the frame's first sample;
- a partial last frame is not sent.)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kTensorMerge>;

    gr::PortIn<T>                          in;
    gr::PortOut<gr::DataSet<T>, gr::Async> out;

    gr::Annotated<gr::Size_t, "frame length", gr::Visible, gr::Limits<1U, 1U << 24U>> frame_length = 800U;
    gr::SampleRate                                                                    sample_rate  = 1.f;
    gr::SignalName                                                                    signal_name  = "signal";

    GR_MAKE_REFLECTABLE(Frames, in, out, frame_length, sample_rate, signal_name);

    gr::work::Status processBulk(gr::InputSpanLike auto& samples, gr::OutputSpanLike auto& frames) {
        const std::size_t length  = frame_length.value;
        const std::size_t nFrames = std::min(samples.size() / length, frames.size());
        for (std::size_t f = 0UZ; f < nFrames; ++f) {
            auto       seconds = std::views::iota(0UZ, length) | std::views::transform([this](std::size_t i) { return static_cast<T>(static_cast<double>(i) / static_cast<double>(sample_rate.value)); }) | std::ranges::to<std::pmr::vector<T>>();
            const auto values  = std::span<const T>(samples).subspan(f * length, length);
            frames[f]          = curve<T>({.axis = "time", .axisUnit = "s", .signal = signal_name.value, .quantity = signal_name.value, .unit = ""}, std::move(seconds), std::pmr::vector<T>(values.begin(), values.end()));
        }
        std::ignore = samples.consume(nFrames * length);
        frames.publish(nFrames);
        return gr::work::Status::OK;
    }

    void settingsChanged(const gr::property_map& /*oldSettings*/, const gr::property_map& newSettings) {
        if (newSettings.contains("frame_length")) {
            in.min_samples = frame_length.value;
        }
    }
};

} // namespace gr::od

#endif
