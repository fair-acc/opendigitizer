#ifndef OPENDIGITIZER_BLOCKS_SOURCE_CHOOSER_HPP
#define OPENDIGITIZER_BLOCKS_SOURCE_CHOOSER_HPP

#include "DeviceChannels.hpp"

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockGlyphs.hpp>
#include <gnuradio-4.0/Tag.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace gr::od {

enum class SignalSource : std::uint32_t { automatic = 0U, live = 1U, replay = 2U, simulation = 3U };

/// the source forwarded: automatic takes live while its newest samples are at most `timeout` old, else the replay on the same terms, else the simulation
[[nodiscard]] constexpr SignalSource forwardedSource(SignalSource source, std::optional<std::chrono::nanoseconds> sinceLive, std::optional<std::chrono::nanoseconds> sinceReplay, std::chrono::nanoseconds timeout) noexcept {
    if (source != SignalSource::automatic) {
        return source;
    }
    const auto fresh = [timeout](std::optional<std::chrono::nanoseconds> since) { return since.has_value() && *since <= timeout; };
    if (fresh(sinceLive)) {
        return SignalSource::live;
    }
    return fresh(sinceReplay) ? SignalSource::replay : SignalSource::simulation;
}

template<typename T>
struct SourceChooser : gr::Block<SourceChooser<T>, gr::NoTagPropagation> {
    using Description = gr::Doc<R""(@brief forwards the first of its sources that delivers:

1. `live`, until it is silent for `timeout`;
2. `replay`, its interleaved samples dealt to the outputs by each file's `num_channels` tag, on the same terms;
3. `simulation`.

- `source` forces one of them;
- each output carries the sample rate and the range (`signal_min`, `signal_max`) of the source it forwards;
- live samples the outputs have no room for are dropped, as a live source cannot wait; the replay and the simulation wait instead.)"">;
    using Icon        = gr::BlockIcon<gr::glyph::kSwitch, gr::BlockShape::splitting>;
    template<typename U, gr::meta::fixed_string description = "", typename... Arguments>
    using A = gr::Annotated<U, description, Arguments...>;

    std::vector<gr::PortIn<T, gr::Async, gr::Optional>> live;
    gr::PortIn<T, gr::Async, gr::Optional>              replay;
    std::vector<gr::PortIn<T, gr::Async, gr::Optional>> simulation;
    std::vector<gr::PortOut<T, gr::Async>>              outputs;

    A<gr::Size_t, "n_channels", gr::Doc<"live and simulation inputs, and outputs">, gr::Limits<1U, 8U>>                        n_channels       = 4U;
    A<SignalSource, "source", gr::Visible, gr::Doc<"automatic: live while it delivers, else the replay, else the simulation">> source           = SignalSource::automatic;
    A<double, "timeout", gr::Unit<"s">, gr::Doc<"automatic: how long live or the replay may be silent">>                       timeout          = 1.;
    A<float, "simulation range", gr::Unit<"V">, gr::Doc<"the scope range the simulation inputs stand for, ±">>                 simulation_range = 10.f;
    A<bool, "forwards live", gr::Doc<"written by the block: the outputs carry the live inputs">>                               forwards_live    = false;

    GR_MAKE_REFLECTABLE(SourceChooser, live, replay, simulation, outputs, n_channels, source, timeout, simulation_range, forwards_live);

    DeviceChannels                                       _liveChannels;
    std::optional<std::chrono::steady_clock::time_point> _lastReplay;
    std::optional<SignalSource>                          _forwarded;            // what the last call forwarded
    std::size_t                                          _replayChannels = 1UZ; // of the file being replayed
    float                                                _liveRate       = 0.f;
    float                                                _replayRate     = 0.f;
    float                                                _simulationRate = 0.f;
    std::vector<float>                                   _liveRanges;   // per channel, ±; 0: none seen
    std::vector<float>                                   _replayRanges; // per channel of the file being replayed, ±; 0: none seen
    std::vector<float>                                   _sentRates;    // per output, the sample rate it last carried
    std::vector<float>                                   _sentRanges;   // per output, the range it last carried

    void start() {
        _liveChannels = {};
        _lastReplay.reset();
        _forwarded.reset();
        _sentRates.assign(outputs.size(), 0.f);
        _sentRanges.assign(outputs.size(), 0.f);
    }

    template<gr::InputSpanLike TLiveSpan, gr::InputSpanLike TSimulationSpan, gr::OutputSpanLike TOutSpan>
    gr::work::Status processBulk(std::span<TLiveSpan>& lives, gr::InputSpanLike auto& replayIn, std::span<TSimulationSpan>& simulations, std::span<TOutSpan>& outs) {
        const auto now         = std::chrono::steady_clock::now();
        const auto anyDelivers = [](const auto& inputs) { return std::ranges::any_of(inputs, [](const auto& in) { return in.size() > 0UZ; }); };
        readLiveTags(lives);
        _simulationRate                = latestRate(simulations, _simulationRate);
        const std::size_t replayFrames = dealableFrames(replayIn);
        const std::size_t liveAligned  = _liveChannels.samplesInStep(lives | std::views::transform([](const auto& in) { return in.size(); }), now);
        if (replayFrames > 0UZ) {
            _lastReplay = now;
        }
        const auto         since     = [now](std::optional<std::chrono::steady_clock::time_point> last) { return last.transform([now](auto at) { return std::chrono::duration_cast<std::chrono::nanoseconds>(now - at); }); };
        const SignalSource forwarded = forwardedSource(source.value, since(_liveChannels.lastDelivery), since(_lastReplay), std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(timeout.value)));
        const auto [delivers, rate]  = [&]() -> std::pair<bool, float> {
            switch (forwarded) {
            case SignalSource::live: return {anyDelivers(lives), _liveRate};
            case SignalSource::replay: return {replayFrames > 0UZ, _replayRate};
            case SignalSource::automatic:
            case SignalSource::simulation: return {anyDelivers(simulations), _simulationRate};
            }
            std::unreachable();
        }();
        if (delivers && _forwarded != forwarded) {
            std::ignore = this->settings().setStaged({{"forwards_live", forwarded == SignalSource::live}});
            _forwarded  = forwarded;
        }

        std::vector<std::size_t> written(outs.size(), 0UZ);
        if (forwarded == SignalSource::live) {
            const std::size_t room  = outs.empty() ? 0UZ : std::ranges::min(outs | std::views::transform([](const auto& out) { return out.size(); }));
            const std::size_t nSent = std::min(liveAligned, room);
            for (std::size_t c = 0UZ; c < std::min(lives.size(), outs.size()); ++c) {
                written[c] = std::min(nSent, lives[c].size()); // a silent channel has none
                std::ranges::copy_n(lives[c].begin(), static_cast<std::ptrdiff_t>(written[c]), outs[c].begin());
            }
        } else if (forwarded == SignalSource::simulation) {
            for (std::size_t c = 0UZ; c < std::min(simulations.size(), outs.size()); ++c) {
                written[c] = std::min(simulations[c].size(), outs[c].size());
                std::ranges::copy_n(simulations[c].begin(), static_cast<std::ptrdiff_t>(written[c]), outs[c].begin());
            }
        } else if (forwarded == SignalSource::replay) {
            const std::size_t nDealt = std::min(replayFrames, std::ranges::min(outs | std::views::transform([](const auto& out) { return out.size(); })));
            for (std::size_t c = 0UZ; c < std::min(_replayChannels, outs.size()); ++c) {
                for (std::size_t i = 0UZ; i < nDealt; ++i) {
                    outs[c][i] = replayIn[i * _replayChannels + c];
                }
                written[c] = nDealt;
            }
        }

        _sentRates.resize(outs.size(), 0.f);
        _sentRanges.resize(outs.size(), 0.f);
        for (std::size_t c = 0UZ; c < outs.size(); ++c) {
            const float      range = rangeOf(forwarded, c);
            gr::property_map changed;
            if (written[c] > 0UZ && rate > 0.f && rate != _sentRates[c]) {
                gr::tag::put(changed, gr::tag::kSampleRate, rate);
                _sentRates[c] = rate;
            }
            if (written[c] > 0UZ && range > 0.f && range != _sentRanges[c]) {
                gr::tag::put(changed, gr::tag::kSignalMin, -range);
                gr::tag::put(changed, gr::tag::kSignalMax, range);
                _sentRanges[c] = range;
            }
            if (!changed.empty()) {
                outs[c].publishTag(std::move(changed), 0UZ);
            }
            outs[c].publish(written[c]);
        }

        for (auto& liveIn : lives) { // a live source cannot wait: what the outputs had no room for is dropped, the same count on every channel, so a slow display never holds up the scope or the recorder beside it
            std::ignore = liveIn.consume(std::min(liveAligned, liveIn.size()));
        }
        if (forwarded == SignalSource::simulation) { // undrained otherwise, so the simulation waits instead of running unseen at the forwarded rate
            for (std::size_t c = 0UZ; c < simulations.size(); ++c) {
                std::ignore = simulations[c].consume(c < written.size() ? written[c] : simulations[c].size());
            }
        }
        if (forwarded == SignalSource::replay) { // undrained otherwise, as the simulation
            std::ignore = replayIn.consume((written.empty() ? replayFrames : written.front()) * _replayChannels);
        }
        return gr::work::Status::OK;
    }

    void settingsChanged(const gr::property_map& /*oldSettings*/, const gr::property_map& newSettings) {
        if (newSettings.contains("n_channels")) {
            live.resize(n_channels.value);
            simulation.resize(n_channels.value);
            outputs.resize(n_channels.value);
        }
    }

    [[nodiscard]] float rangeOf(SignalSource forwarded, std::size_t channel) const {
        switch (forwarded) {
        case SignalSource::live: return channel < _liveRanges.size() ? _liveRanges[channel] : 0.f;
        case SignalSource::replay: return channel < _replayRanges.size() ? _replayRanges[channel] : 0.f;
        case SignalSource::automatic:
        case SignalSource::simulation: return simulation_range.value;
        }
        std::unreachable();
    }

    [[nodiscard]] static float latestRate(const auto& inputs, float rate) {
        for (const auto& in : inputs) {
            for (const gr::Tag& tag : in.rawTags()) {
                rate = gr::Tag(tag).map.template value_or<float>(std::string(gr::tag::kSampleRate.key()), rate);
            }
        }
        return rate;
    }

    void readLiveTags(const auto& lives) {
        _liveRate = latestRate(lives, _liveRate);
        _liveRanges.resize(lives.size(), 0.f);
        for (std::size_t c = 0UZ; c < lives.size(); ++c) {
            for (const gr::Tag& view : lives[c].rawTags()) {
                _liveRanges[c] = rangeIn(gr::Tag(view).map, _liveRanges[c]);
            }
        }
    }

    /// whole frames of the file at the replay's read position; a file's first sample carries its `num_channels` and `sample_rate`, each channel's first sample its range
    std::size_t dealableFrames(const auto& replayIn) {
        std::size_t until = replayIn.size();
        for (const gr::Tag& view : replayIn.rawTags()) {
            const gr::Tag tag = view;
            if (tag.index < replayIn.streamIndex) { // already dealt
                continue;
            }
            const std::size_t at = tag.index - replayIn.streamIndex;
            if (!tag.map.contains(std::string(gr::tag::kNumChannels.key()))) {
                continue;
            }
            if (at == 0UZ) {
                _replayChannels = std::max<std::size_t>(1UZ, tag.map.template value_or<gr::Size_t>(std::string(gr::tag::kNumChannels.key()), 1U));
                _replayRate     = tag.map.template value_or<float>(std::string(gr::tag::kSampleRate.key()), _replayRate);
                _replayRanges.assign(_replayChannels, 0.f);
            } else {
                until = std::min(until, at);
            }
        }
        for (const gr::Tag& view : replayIn.rawTags()) {
            const gr::Tag tag = view;
            if (tag.index < replayIn.streamIndex) { // already dealt
                continue;
            }
            const std::size_t at = tag.index - replayIn.streamIndex;
            if (at < until && at % _replayChannels < _replayRanges.size()) {
                _replayRanges[at % _replayChannels] = rangeIn(tag.map, _replayRanges[at % _replayChannels]);
            }
        }
        return until / _replayChannels;
    }
};

} // namespace gr::od

#endif
