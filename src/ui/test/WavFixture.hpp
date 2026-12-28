#ifndef OPENDIGITIZER_TEST_WAV_FIXTURE_HPP
#define OPENDIGITIZER_TEST_WAV_FIXTURE_HPP

#include <gnuradio-4.0/fileio/WavBlocks.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <ranges>
#include <span>
#include <vector>

#include <unistd.h>

namespace gr::od::test {

struct TemporaryFolder {
    std::filesystem::path path = std::filesystem::temp_directory_path() / std::format("opendigitizer_qa_{}_{}", ::getpid(), std::chrono::steady_clock::now().time_since_epoch().count());
    TemporaryFolder() { std::filesystem::create_directories(path); }
    ~TemporaryFolder() { std::filesystem::remove_all(path); }
};

/// WavSink's header of 16-bit counts, each channel's in units of its `countScales` [V]
[[nodiscard]] inline std::vector<std::uint8_t> recordingHeader(std::span<const float> countScales, std::uint32_t sampleRate, std::uint64_t dataBytes) {
    const auto channels = static_cast<std::uint16_t>(countScales.size());
    return gr::blocks::fileio::detail::wavHeader({.formatTag = 1U, .channels = channels, .sampleRate = sampleRate, .blockAlign = static_cast<std::uint16_t>(2U * channels), .bitsPerSample = 16U}, countScales, dataBytes);
}

/// `interleaved` [V] as 16-bit counts of `countScales` [V] per channel, behind the header WavSink writes
inline void writeWav(const std::filesystem::path& file, std::span<const float> countScales, std::uint32_t sampleRate, std::span<const float> interleaved) {
    const auto                      header = recordingHeader(countScales, sampleRate, interleaved.size() * sizeof(std::int16_t));
    const std::vector<std::int16_t> counts = std::views::iota(0UZ, interleaved.size()) | std::views::transform([&](std::size_t i) { return gr::blocks::fileio::detail::countOf(interleaved[i], countScales[i % countScales.size()]); }) | std::ranges::to<std::vector>();
    std::ofstream                   stream(file, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    stream.write(reinterpret_cast<const char*>(counts.data()), static_cast<std::streamsize>(counts.size() * sizeof(std::int16_t)));
}

} // namespace gr::od::test

#endif // OPENDIGITIZER_TEST_WAV_FIXTURE_HPP
