#ifndef OPENDIGITIZER_BLOCKS_WAV_REPLAY_HPP
#define OPENDIGITIZER_BLOCKS_WAV_REPLAY_HPP

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <gnuradio-4.0/Tag.hpp>
#include <gnuradio-4.0/fileio/WavBlocks.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
EMSCRIPTEN_KEEPALIVE inline char __em_lib_deps_od_wav_replay[] __attribute__((section("em_lib_deps"), aligned(1))) = "$FS,$UTF8ToString";
#endif

namespace gr::od {

/// when a recording of which `sent` is out must have started to be on time: at `started`, or later when more than a second is overdue, so that a replay held up goes on at its pace instead of catching up
[[nodiscard]] constexpr std::chrono::steady_clock::time_point paceFrom(std::chrono::steady_clock::time_point started, std::chrono::steady_clock::time_point now, std::chrono::nanoseconds sent) {
    const auto overdue = now - started - sent;
    return overdue > std::chrono::seconds(1) ? started + overdue : started;
}

template<typename T>
requires std::same_as<T, float>
struct WavReplay : gr::Block<WavReplay<T>> {
    using Description = gr::Doc<R""(@brief replays every WAV file a `gr::blocks::fileio::WavSink<float32>` wrote to `folder` as counts, in name order and in an endless loop, at the recorded pace.

| tag                           | on                                                   |
| ----------------------------- | ---------------------------------------------------- |
| `num_channels`, `sample_rate` | each file's first sample                             |
| `signal_min`, `signal_max`    | each channel's first sample: ± its full 16-bit range |

- a sample is its 16-bit count times its channel's value in the file's `scal` chunk;
- the folder is listed again at each pass;
- in a browser, `folder` is fetched relative to the page: the WAV files its `index.txt` names.)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kWave, gr::BlockShape::cylinder>;

    static constexpr std::size_t kMaxHeaderChunkBytes = 4096UZ; // `ds64`, `fmt ` and `scal`: a few bytes per channel

    gr::PortOut<T> out;

    gr::Annotated<std::string, "folder", gr::Visible, gr::Doc<"folder of the recordings">> folder = "recordings";

    GR_MAKE_REFLECTABLE(WavReplay, out, folder);

    std::vector<std::filesystem::path>    _files; // of this pass
    std::vector<std::filesystem::path>    _skippedFiles;
    std::size_t                           _nextFile = 0UZ;
    std::ifstream                         _file;
    std::uint64_t                         _samplesLeft = 0U; // of the open file
    std::uint64_t                         _samplesSent = 0U; // of the open file
    gr::Size_t                            _channels    = 1U;
    std::vector<float>                    _countScales; // of the open file, per channel
    std::vector<std::int16_t>             _counts;      // read, before scaling
    float                                 _sampleRate = 0.f;
    std::chrono::steady_clock::time_point _fileStarted;
    std::chrono::steady_clock::time_point _nextListing;

#ifdef __EMSCRIPTEN__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdollar-in-identifier-extension"
    // clang-format off
    void start() { // HTTP lists no folder: the browser fetches the files once into its in-memory file system, which the next listing finds
        MAIN_THREAD_EM_ASM({ (async (folder) => {
            try {
                FS.mkdirTree(folder);
                const index = await fetch(folder + "/index.txt");
                if (!index.ok) {
                    console.warn(`WavReplay: no ${folder}/index.txt served with the page (${index.status})`);
                    return;
                }
                for (const name of (await index.text()).split("\n").map((line) => line.trim()).filter((line) => line.endsWith(".wav"))) {
                    const file = await fetch(folder + "/" + name);
                    if (file.ok) {
                        FS.writeFile(folder + "/" + name, new Uint8Array(await file.arrayBuffer()));
                    } else {
                        console.warn(`WavReplay: ${folder}/${name} (${file.status})`);
                    }
                }
            } catch (error) {
                console.warn("WavReplay: " + error.message);
            }
        })(UTF8ToString($0)); }, folder.value.c_str());
    }
    // clang-format on
#pragma clang diagnostic pop
#endif

    void stop() {
        _file.close();
        _files.clear();
        _nextFile    = 0UZ;
        _samplesLeft = 0U;
    }

    gr::work::Status processBulk(gr::OutputSpanLike auto& output) {
        static_assert(std::endian::native == std::endian::little, "samples are read as the file stores them, and WAV is little-endian");
        if (_samplesLeft == 0U && !openNextFile()) {
            output.publish(0UZ);
            return gr::work::Status::OK;
        }
        const bool firstOfFile      = _samplesSent == 0U;
        const auto now              = std::chrono::steady_clock::now();
        _fileStarted                = paceFrom(_fileStarted, now, std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(static_cast<double>(_samplesSent / _channels) / static_cast<double>(_sampleRate))));
        const double        elapsed = std::chrono::duration<double>(now - _fileStarted).count();
        const std::uint64_t due     = static_cast<std::uint64_t>(elapsed * static_cast<double>(_sampleRate)) * _channels;
        const std::uint64_t behind  = due > _samplesSent ? due - _samplesSent : 0U;
        const std::size_t   ready   = static_cast<std::size_t>(std::min<std::uint64_t>(std::min(behind, _samplesLeft), output.size()));
        _counts.resize(ready - ready % _channels);
        _file.read(reinterpret_cast<char*>(_counts.data()), static_cast<std::streamsize>(_counts.size() * sizeof(std::int16_t)));
        const std::size_t read     = static_cast<std::size_t>(_file.gcount()) / sizeof(std::int16_t);
        const std::size_t nSamples = read - read % _channels;
        for (std::size_t i = 0UZ; i < nSamples; ++i) {
            output[i] = static_cast<T>(_counts[i]) * _countScales[i % _channels];
        }
        if (firstOfFile && nSamples > 0UZ) {
            for (std::size_t channel = 0UZ; channel < static_cast<std::size_t>(_channels); ++channel) { // interleaved: sample `channel` of the file is that channel's first
                const float      range = _countScales[channel] * gr::blocks::fileio::detail::kFullScaleCount;
                gr::property_map format;
                if (channel == 0UZ) {
                    gr::tag::put(format, gr::tag::kNumChannels, _channels);
                    gr::tag::put(format, gr::tag::kSampleRate, _sampleRate);
                }
                gr::tag::put(format, gr::tag::kSignalMin, -range);
                gr::tag::put(format, gr::tag::kSignalMax, range);
                output.publishTag(std::move(format), channel);
            }
        }
        _samplesSent += nSamples;
        _samplesLeft = _file ? _samplesLeft - nSamples : 0U; // a file cut short ends early
        output.publish(nSamples);
        return gr::work::Status::OK;
    }

    /// false while there is nothing to replay: an empty folder is listed again after a second
    bool openNextFile() {
        using gr::blocks::fileio::detail::bytesEqual;
        using gr::blocks::fileio::detail::readLe32;
        _file.close();
        if (_nextFile >= _files.size()) {
            const auto now = std::chrono::steady_clock::now();
            if (now < _nextListing) {
                return false;
            }
            _nextListing = now + std::chrono::seconds(1);
            std::error_code error;
            _files.clear();
            for (auto entry = std::filesystem::directory_iterator(folder.value, error); !error && entry != std::filesystem::directory_iterator{}; entry.increment(error)) {
                if (entry->path().extension() == ".wav") {
                    _files.push_back(entry->path());
                }
            }
            std::ranges::sort(_files);
            _nextFile = 0UZ;
            if (_files.empty()) {
                return false;
            }
        }
        const std::filesystem::path& path = _files[_nextFile++];
        const auto                   skip = [&](std::string_view reason) {
            if (!std::ranges::contains(_skippedFiles, path)) { // told once, not at every pass
                gr::log::warning("{}: {} {}, skipped", this->name.value, path.string(), reason);
                _skippedFiles.push_back(path);
            }
            return false;
        };
        _file.open(path, std::ios::binary);
        std::array<std::uint8_t, 12UZ> riff{};
        _file.read(reinterpret_cast<char*>(riff.data()), riff.size());
        const auto fileType = std::span(riff).first(4UZ);
        if (!_file || !(bytesEqual(fileType, "RIFF") || bytesEqual(fileType, "RF64")) || !bytesEqual(std::span(riff).subspan(8UZ, 4UZ), "WAVE")) {
            return skip("is not a WAV file");
        }
        std::optional<gr::blocks::fileio::detail::WavFormat> format;
        std::uint64_t                                        rf64DataBytes = 0xFFFFFFFFU;
        _countScales.clear();
        while (_file) { // the chunks up to `data`: `fmt ` first, others skipped
            std::array<std::uint8_t, 8UZ> chunk{};
            _file.read(reinterpret_cast<char*>(chunk.data()), chunk.size());
            const auto          chunkId    = std::span(chunk).first(4UZ);
            const std::uint32_t chunkBytes = readLe32(std::span(chunk).subspan(4UZ, 4UZ));
            if (bytesEqual(chunkId, "data") && format) {
                if (_countScales.size() != format->channels || !std::ranges::all_of(_countScales, [](float scale) { return std::isfinite(scale) && scale > 0.f; })) {
                    return skip("has no `scal` chunk with a positive value per channel");
                }
                _channels                     = format->channels;
                _sampleRate                   = static_cast<float>(format->sampleRate);
                const std::uint64_t dataBytes = chunkBytes == 0xFFFFFFFFU ? rf64DataBytes : chunkBytes;   // EBU Tech 3306: a size of -1 is in `ds64`
                _samplesLeft                  = dataBytes / sizeof(std::int16_t) / _channels * _channels; // whole frames only
                _samplesSent                  = 0U;
                _fileStarted                  = std::chrono::steady_clock::now();
                return _samplesLeft > 0U;
            }
            const std::size_t paddedBytes = std::size_t{chunkBytes} + chunkBytes % 2U; // chunks are padded to an even size
            const bool        isHeader    = bytesEqual(chunkId, "ds64") || bytesEqual(chunkId, "fmt ") || bytesEqual(chunkId, "scal");
            if (!isHeader) {
                _file.seekg(static_cast<std::streamoff>(paddedBytes), std::ios::cur);
                continue;
            }
            if (paddedBytes > kMaxHeaderChunkBytes) {
                return skip(std::format("has a {}-byte header chunk", chunkBytes));
            }
            std::vector<std::uint8_t> body(paddedBytes);
            _file.read(reinterpret_cast<char*>(body.data()), static_cast<std::streamsize>(body.size()));
            if (!_file) {
                break;
            }
            if (bytesEqual(chunkId, "ds64") && body.size() >= 16UZ) {
                rf64DataBytes = std::uint64_t{readLe32(std::span<const std::uint8_t>(body).subspan(12UZ, 4UZ))} << 32U | readLe32(std::span<const std::uint8_t>(body).subspan(8UZ, 4UZ));
            }
            if (bytesEqual(chunkId, "fmt ")) {
                const auto parsed = gr::blocks::fileio::detail::parseWavFmtChunk(std::span<const std::uint8_t>(body).first(chunkBytes));
                if (!parsed || parsed->formatTag != 1U || parsed->bitsPerSample != 16U) {
                    return skip("does not hold 16-bit samples");
                }
                format = *parsed;
            }
            if (bytesEqual(chunkId, "scal")) {
                _countScales = std::views::iota(0UZ, chunkBytes / 4UZ) | std::views::transform([&body](std::size_t c) { return std::bit_cast<float>(readLe32(std::span<const std::uint8_t>(body).subspan(4UZ * c, 4UZ))); }) | std::ranges::to<std::vector>();
            }
        }
        return skip("has no data");
    }
};

} // namespace gr::od

#endif
