#ifndef OPENDIGITIZER_SERVICE_BLOCKS_DATASINK_HPP
#define OPENDIGITIZER_SERVICE_BLOCKS_DATASINK_HPP

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/BlockRegistry.hpp>
#include <gnuradio-4.0/CircularBuffer.hpp>
#include <gnuradio-4.0/DataSet.hpp>
#include <gnuradio-4.0/HistoryBuffer.hpp>
#include <gnuradio-4.0/Tag.hpp>
#include <gnuradio-4.0/TriggerMatcher.hpp>
#include <gnuradio-4.0/meta/UncertainValue.hpp>

#include <algorithm>
#include <any>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <expected>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace opendigitizer {

enum class CaptureMode : std::uint8_t {
    Trigger,     // the samples before and after a trigger
    Multiplexed, // from a start to a stop event
    Snapshot,    // one sample, some time after a trigger
    FullCycle,   // from a start to a stop event, with the events in between and a time limit
    PostMortem   // the samples before an event
};

enum class OverflowPolicy : std::uint8_t {
    Backpressure, // the sink waits for the reader, without blocking the scheduler
    Drop          // the sink drops what does not fit
};

inline constexpr std::size_t kMaximumCaptureSamples = 1UZ << 24; // for preSamples, postSamples and a window each: 256 MB of float samples

struct PollerConfig {
    OverflowPolicy           overflowPolicy    = OverflowPolicy::Backpressure;
    float                    sampleRate        = 0.f;                           // 0: input sample rate, otherwise one of kDecimatedSampleRates
    std::size_t              preSamples        = 100;                           // Trigger, PostMortem
    std::size_t              postSamples       = 100;                           // Trigger
    std::size_t              maximumWindowSize = 1000;                          // Multiplexed, 0: kMaximumCaptureSamples
    std::chrono::nanoseconds delay             = std::chrono::milliseconds{10}; // Snapshot: time from the trigger to the captured sample
    std::chrono::nanoseconds maximumDuration   = std::chrono::seconds{60};      // FullCycle: ends a cycle that has no stop event
};

struct DecimatedSampleRate {
    float            sampleRate;
    std::string_view nameSuffix;
};

inline constexpr std::array kDecimatedSampleRates{DecimatedSampleRate{10'000.f, "10kHz"}, DecimatedSampleRate{1'000.f, "1kHz"}, DecimatedSampleRate{100.f, "100Hz"}, DecimatedSampleRate{10.f, "10Hz"}, DecimatedSampleRate{1.f, "1Hz"}};

[[nodiscard]] inline std::vector<float> decimatedSampleRatesBelow(float inputSampleRate) {
    std::vector<float> sampleRates;
    for (const DecimatedSampleRate& decimated : kDecimatedSampleRates) {
        if (std::isfinite(inputSampleRate) && decimated.sampleRate < inputSampleRate) {
            sampleRates.push_back(decimated.sampleRate);
        }
    }
    return sampleRates;
}

/// e.g. `signal@1kHz`; the signal name is unchanged if `sampleRate` is not a decimated sample rate
[[nodiscard]] inline std::string signalNameAtSampleRate(std::string_view signalName, float sampleRate) {
    const auto it = std::ranges::find(kDecimatedSampleRates, sampleRate, &DecimatedSampleRate::sampleRate);
    return it == kDecimatedSampleRates.end() ? std::string(signalName) : std::format("{}@{}", signalName, it->nameSuffix);
}

/// `signal@1kHz` -> {"signal", 1000}; a name without a known suffix -> {name, 0}
[[nodiscard]] inline std::pair<std::string_view, float> splitSignalName(std::string_view name) {
    const std::size_t at = name.rfind('@');
    if (at == std::string_view::npos) {
        return {name, 0.f};
    }
    const auto it = std::ranges::find(kDecimatedSampleRates, name.substr(at + 1UZ), &DecimatedSampleRate::nameSuffix);
    return it == kDecimatedSampleRates.end() ? std::pair{name, 0.f} : std::pair{name.substr(0UZ, at), it->sampleRate};
}

template<typename T>
struct DataSink;

template<typename T>
using DataSetSink = DataSink<gr::DataSet<T>>;

namespace detail {
constexpr std::size_t data_sink_buffer_size          = 65536;
constexpr std::size_t data_sink_tag_buffer_size      = 1024;
constexpr std::size_t data_sink_data_set_buffer_size = 1024;

template<typename T>
struct PollerSampleImpl {
    using type = gr::UncertainValue<T>;
};

template<gr::DataSetLike T>
struct PollerSampleImpl<T> {
    using type = T;
};
} // namespace detail

/// streams: mean and error of each sample; DataSet inputs: the data sets as they are
template<typename T>
using PollerSample = typename detail::PollerSampleImpl<T>::type;

template<typename T>
struct Poller {
    gr::CircularBuffer<T>                                        buffer             = gr::CircularBuffer<T>(gr::DataSetLike<T> ? detail::data_sink_data_set_buffer_size : detail::data_sink_buffer_size);
    decltype(buffer.new_reader())                                reader             = buffer.new_reader();
    decltype(buffer.new_writer())                                writer             = buffer.new_writer();
    gr::CircularBuffer<std::pair<std::size_t, gr::property_map>> tagBuffer          = gr::CircularBuffer<std::pair<std::size_t, gr::property_map>>(detail::data_sink_tag_buffer_size); // not gr::Tag: it does not own its map
    decltype(tagBuffer.new_reader())                             tagReader          = tagBuffer.new_reader();
    decltype(tagBuffer.new_writer())                             tagWriter          = tagBuffer.new_writer();
    std::size_t                                                  samplesRead        = 0;
    std::atomic<bool>                                            finished           = false;
    std::atomic<std::size_t>                                     droppedSampleCount = 0;
    std::atomic<std::size_t>                                     droppedTagCount    = 0;
    std::shared_ptr<gr::Sequence>                                _progress;

    explicit Poller(std::shared_ptr<gr::Sequence> progress) : _progress(std::move(progress)) {}

    template<typename THandler>
    requires std::invocable<THandler&, std::span<const T>> || std::invocable<THandler&, std::span<const T>, std::span<const gr::Tag>>
    [[nodiscard]] bool process(THandler fnc, std::size_t requested = std::numeric_limits<std::size_t>::max()) {
        auto callHandler = [&fnc](std::span<const T> data, std::span<const gr::Tag> tags) {
            if constexpr (std::invocable<THandler&, std::span<const T>, std::span<const gr::Tag>>) {
                fnc(data, tags);
            } else {
                fnc(data);
            }
        };

        const std::size_t nProcess = std::min(reader.available(), requested);
        if (nProcess == 0UZ) {
            return false;
        }

        {
            gr::ReaderSpanLike auto readData     = reader.get(nProcess);
            gr::ReaderSpanLike auto tags         = tagReader.get();
            const auto              it           = std::ranges::find_if_not(tags, [until = samplesRead + nProcess](const auto& tag) { return tag.first < until; });
            const auto              relevantTags = std::span(tags.begin(), it) | std::views::transform([this](const auto& v) { return gr::Tag{v.first - samplesRead, v.second}; }) | std::ranges::to<std::vector>();
            callHandler(readData, relevantTags);
            std::ignore = tags.consume(relevantTags.size());
            std::ignore = readData.consume(nProcess);
        }
        samplesRead += nProcess;
        _progress->incrementAndGet();
        _progress->notify_all();
        return true;
    }
};

struct DataSinkQuery {
    std::optional<std::string> _sink_name;
    std::optional<std::string> _signal_name;

    static DataSinkQuery signalName(std::string_view name) { return {{}, std::string{name}}; }

    static DataSinkQuery sinkName(std::string_view name) { return {std::string{name}, {}}; }
};

struct DataSinkRegistry {
    std::mutex                                   _mutex;
    std::map<std::string, std::any, std::less<>> _sink_by_signal_name;

    template<typename T>
    [[nodiscard]] std::expected<void, gr::Error> registerSink(DataSink<T>* sink, std::source_location location = std::source_location::current()) {
        std::lock_guard lg{_mutex};

        if (sink->_registered || sink->signal_name.value.empty()) {
            return {};
        }

        const std::string signalName{std::string_view(sink->signal_name)};
        if (_sink_by_signal_name.contains(signalName)) {
            return std::unexpected(gr::Error(std::format("Failed to register sink `{}`. Sink with the signal_name `{}` is already registered.", sink->name, signalName), location));
        }

        _sink_by_signal_name[signalName] = sink;
        sink->_registered                = true;
        return {};
    }

    template<typename T>
    void unregisterSink(DataSink<T>* sink) {
        std::lock_guard lg{_mutex};
        std::erase_if(_sink_by_signal_name, [sink](const auto& entry) { return asSink<DataSink<T>>(entry.second) == sink; });
        sink->_registered = false;
    }

    template<typename T>
    [[nodiscard]] std::expected<void, gr::Error> updateSignalName(DataSink<T>* sink, std::string_view newName, std::source_location location = std::source_location::current()) {
        std::lock_guard lg{_mutex};

        if (newName.empty()) {
            return std::unexpected(gr::Error(std::format("Failed to update signal_name of sink `{}`. The new signal_name is an empty string.", sink->name), location));
        }

        const auto it = _sink_by_signal_name.find(newName);
        if (it != _sink_by_signal_name.end() && asSink<DataSink<T>>(it->second) != sink) {
            return std::unexpected(gr::Error(std::format("Failed to update signal_name of sink `{}`. Sink with signal_name `{}` is already registered.", sink->name, newName), location));
        }

        std::erase_if(_sink_by_signal_name, [sink](const auto& entry) { return asSink<DataSink<T>>(entry.second) == sink; });
        _sink_by_signal_name[std::string(newName)] = sink;
        return {};
    }

    /// `DataSinkQuery::signalName("signal@1kHz")` returns a 1 kHz poller of the sink of `signal`
    template<typename T>
    std::shared_ptr<Poller<PollerSample<T>>> getPoller(const DataSinkQuery& query, PollerConfig config = {}) {
        std::lock_guard lg{_mutex};
        auto            sink = find<DataSink<T>>(query, config.sampleRate);
        return sink ? sink->getPoller(config) : nullptr;
    }

    template<typename T, gr::trigger::Matcher TMatcher>
    std::shared_ptr<Poller<gr::DataSet<PollerSample<T>>>> getPoller(const DataSinkQuery& query, CaptureMode mode, TMatcher&& matcher, PollerConfig config = {}) {
        std::lock_guard lg{_mutex};
        auto            sink = find<DataSink<T>>(query, config.sampleRate);
        return sink ? sink->getPoller(mode, std::forward<TMatcher>(matcher), config) : nullptr;
    }

    template<typename TSink>
    static TSink* asSink(const std::any& value) {
        const auto* sink = std::any_cast<TSink*>(&value);
        return sink != nullptr ? *sink : nullptr;
    }

    /// sets `sampleRate` if the signal name selects a decimated sample rate, e.g. `signal@1kHz`
    template<typename TSink>
    TSink* find(const DataSinkQuery& query, float& sampleRate) {
        if (query._signal_name) {
            if (const auto it = _sink_by_signal_name.find(*query._signal_name); it != _sink_by_signal_name.end()) {
                return asSink<TSink>(it->second);
            }
            const auto [signalName, decimatedSampleRate] = splitSignalName(*query._signal_name);
            const auto it                                = _sink_by_signal_name.find(signalName);
            if (decimatedSampleRate == 0.f || it == _sink_by_signal_name.end()) {
                return nullptr;
            }
            sampleRate = decimatedSampleRate;
            return asSink<TSink>(it->second);
        }
        for (const std::any& value : std::views::values(_sink_by_signal_name)) {
            TSink* sink = asSink<TSink>(value);
            if (sink != nullptr && query._sink_name && std::string_view{*query._sink_name} == std::string_view{sink->name.value}) {
                return sink;
            }
        }
        return nullptr;
    }
};

__attribute__((visibility("default"))) inline DataSinkRegistry& globalDataSinkRegistry() {
    static DataSinkRegistry instance;
    return instance;
}

namespace detail {

struct Metadata {
    float            sampleRate;
    std::pmr::string signalName;
    std::pmr::string signalQuantity;
    std::pmr::string signalUnit;
    float            signalMin;
    float            signalMax;

    gr::property_map toTagMap() const {
        return gr::property_map{                                          //
            {std::pmr::string(gr::tag::kSampleRate), sampleRate},         //
            {std::pmr::string(gr::tag::kSignalName), signalName},         //
            {std::pmr::string(gr::tag::kSignalQuantity), signalQuantity}, //
            {std::pmr::string(gr::tag::kSignalUnit), signalUnit},         //
            {std::pmr::string(gr::tag::kSignalMin), signalMin},           //
            {std::pmr::string(gr::tag::kSignalMax), signalMax}};
    }
};

/// meta_information key, values: "stop", "restart", "timeout", "maximum_window_size", "sample_rate_changed", "stopped"
constexpr std::string_view kEndReason = "end_reason";

template<typename T>
[[nodiscard]] inline gr::DataSet<T> createDataset(const Metadata& metadata, std::size_t reserveSize = 0UZ) {
    gr::DataSet<T> ds;
    ds.signal_names.emplace_back(metadata.signalName);
    ds.signal_quantities.emplace_back(metadata.signalQuantity);
    ds.signal_units.emplace_back(metadata.signalUnit);
    ds.signal_ranges = {{static_cast<T>(metadata.signalMin), static_cast<T>(metadata.signalMax)}};

    ds.axis_names = {"Time"};
    ds.axis_units = {"s"};

    ds.extents.resize(1UZ);
    ds.layout = gr::LayoutRight{};

    ds.timing_events.resize(1UZ);
    ds.axis_values.resize(1UZ);

    ds.meta_information.resize(1UZ);
    std::ignore = ds.meta_information[0UZ].insert_or_assign(std::string_view(gr::tag::kSampleRate), metadata.sampleRate);

    if (reserveSize != 0UZ) {
        ds.signal_values.reserve(reserveSize);
        ds.axis_values[0UZ].reserve(reserveSize);
    }

    return ds;
}

/// the time axis is in seconds, 0 at `triggerIndex`
template<typename T>
void appendSamples(gr::DataSet<T>& dataset, std::ranges::input_range auto&& samples, std::ptrdiff_t triggerIndex, float sampleRate) {
    using TValue                   = typename T::value_type;
    const std::size_t oldSize      = dataset.signal_values.size();
    const double      samplePeriod = std::isfinite(sampleRate) && sampleRate > 0.f ? 1. / static_cast<double>(sampleRate) : 1.;
    std::ranges::copy(samples, std::back_inserter(dataset.signal_values));
    const std::size_t newSize = dataset.signal_values.size();
    for (std::size_t i = oldSize; i < newSize; i++) {
        const double time = static_cast<double>(static_cast<std::ptrdiff_t>(i) - triggerIndex) * samplePeriod;
        dataset.axis_values[0UZ].push_back(static_cast<T>(static_cast<TValue>(time)));
    }
    dataset.extents[0UZ] = static_cast<std::int32_t>(newSize);
}

template<typename T>
void setEndReason(gr::DataSet<T>& dataset, std::string_view reason) {
    std::ignore = dataset.meta_information[0UZ].insert_or_assign(kEndReason, reason);
}

/// empty for a trigger capture, snapshot or post mortem with all its samples
template<typename T>
[[nodiscard]] std::string_view endReason(const gr::DataSet<T>& dataset) {
    const bool hasMetaInformation = !dataset.meta_information.empty();
    return hasMetaInformation ? dataset.meta_information[0UZ].template value_or<std::string_view>(kEndReason, std::string_view{}) : std::string_view{};
}

/// Each output sample is the mean of `decimationRatio` input samples and keeps all their tags, in order.
/// Its error combines their spread with their own errors, so with whole-number ratios, two steps give the same result as one large step.
template<typename T>
struct DecimationStage {
    float                                                 outSampleRate      = 0.f;
    double                                                decimationRatio    = 1.; // may be fractional, e.g. 4.096
    std::uint64_t                                         nInputSamples      = 0U;
    std::uint64_t                                         nOutputSamples     = 0U;
    double                                                intervalSum        = 0.;
    double                                                intervalSumSquares = 0.; // of value² + error²
    std::size_t                                           nIntervalSamples   = 0UZ;
    std::vector<gr::property_map>                         intervalTags;
    std::vector<T>                                        outSamples;
    std::vector<std::pair<std::size_t, gr::property_map>> outTags;

    DecimationStage(float outSampleRate_, double decimationRatio_) : outSampleRate(outSampleRate_), decimationRatio(decimationRatio_) {}

    [[nodiscard]] std::uint64_t nInputSamplesAtIntervalEnd() const {
        constexpr double kRoundingTolerance = 1e-6;
        return static_cast<std::uint64_t>(std::ceil(static_cast<double>(nOutputSamples + 1U) * decimationRatio - kRoundingTolerance));
    }

    void process(std::span<const T> input, std::span<const gr::Tag> inputTags) {
        using TValue = typename T::value_type;
        outSamples.clear();
        outTags.clear();
        auto tag = inputTags.begin();
        for (std::size_t i = 0UZ; i < input.size(); i++) {
            for (; tag != inputTags.end() && tag->index <= i; ++tag) {
                intervalTags.emplace_back(tag->map);
            }
            const double value = static_cast<double>(input[i].value);
            const double error = static_cast<double>(input[i].uncertainty);
            intervalSum += value;
            intervalSumSquares += value * value + error * error;
            nIntervalSamples++;
            nInputSamples++;
            if (nInputSamples >= nInputSamplesAtIntervalEnd()) {
                const double mean     = intervalSum / static_cast<double>(nIntervalSamples);
                const double variance = std::max(0., intervalSumSquares / static_cast<double>(nIntervalSamples) - mean * mean);
                outSamples.emplace_back(static_cast<TValue>(mean), static_cast<TValue>(std::sqrt(variance)));
                for (gr::property_map& tagMap : intervalTags) {
                    outTags.emplace_back(outSamples.size() - 1UZ, std::move(tagMap));
                }
                intervalTags.clear();
                intervalSum        = 0.;
                intervalSumSquares = 0.;
                nIntervalSamples   = 0UZ;
                nOutputSamples++;
            }
        }
    }
};

} // namespace detail

template<typename T>
struct DataSink : gr::Block<DataSink<T>> {
    using Description = gr::Doc<"Lets other threads read a stream (mean and error per sample) or data sets, at the input and at lower sample rates.">;

    using sample_type = PollerSample<T>;

    struct AbstractListener;

    gr::PortIn<T, gr::RequiredSamples<std::dynamic_extent, detail::data_sink_buffer_size>> in;

    gr::SampleRate     sample_rate = 1.f;
    gr::SignalName     signal_name = ""; // empty: not registered
    gr::SignalQuantity signal_quantity{};
    gr::SignalUnit     signal_unit{"a.u."};
    gr::SignalMin      signal_min = -1.0f;
    gr::SignalMax      signal_max = +1.0f;

    GR_MAKE_REFLECTABLE(DataSink, in, sample_rate, signal_name, signal_quantity, signal_unit, signal_min, signal_max);

    bool                                                       _registered = false;
    std::vector<std::unique_ptr<AbstractListener>>             _listeners;
    bool                                                       _stopped = false;
    std::mutex                                                 _listener_mutex;
    std::optional<float>                                       _stagesBuiltForSampleRate;
    std::vector<detail::DecimationStage<sample_type>>          _stages;    // highest sample rate first, each stage decimates the output of the one before
    std::vector<std::optional<gr::HistoryBuffer<sample_type>>> _histories; // by sampleRateIndex
    std::vector<sample_type>                                   _inputSamples;

    ~DataSink() { stop(); }

    void stop() noexcept {
        globalDataSinkRegistry().unregisterSink(this);
        std::lock_guard lg(_listener_mutex);
        for (auto& listener : _listeners) {
            this->invokeUserProvidedFunction("stop()", [&listener] { listener->stop(); });
        }
        _stopped = true;
    }

    void reset() {
        {
            std::lock_guard lg(_listener_mutex);
            for (auto& listener : _listeners) {
                this->invokeUserProvidedFunction("reset()", [&listener] { listener->stop(); });
            }
            _listeners.clear();
            _stagesBuiltForSampleRate.reset();
            updateStages();
            _stopped = false;
        }
        this->emitErrorMessageIfAny("reset()", globalDataSinkRegistry().registerSink(this));
    }

    [[nodiscard]] gr::work::Status processBulk(gr::InputSpanLike auto& inData) {
        std::vector<gr::Tag> tags;
        if constexpr (!gr::DataSetLike<T>) {
            for (const auto& [relIndex, tagMapRef] : inData.tags()) {
                if (relIndex == 0) {
                    tags.emplace_back(0UZ, tagMapRef.get());
                }
            }
        }

        std::lock_guard lg(_listener_mutex);
        if (gr::lifecycle::isShuttingDown(this->state())) {
            return gr::work::Status::DONE;
        }
        if (std::erase_if(_listeners, [](const auto& listener) { return listener->isExpired(); }) > 0UZ) {
            updateHistorySize();
        }
        std::size_t nSamples = inData.size();
        for (const auto& listener : _listeners) {
            if (const std::optional<std::size_t> sampleRateIndex = findSampleRateIndex(listener->_sampleRate)) {
                nSamples = std::min(nSamples, listener->nAcceptable(nSamples, tags.size() + nTagsWaitingInStages(*sampleRateIndex), totalDecimationRatio(*sampleRateIndex)));
            }
        }
        if (nSamples == 0UZ && inData.size() > 0UZ) {
            return gr::work::Status::INSUFFICIENT_OUTPUT_ITEMS;
        }
        if constexpr (!gr::DataSetLike<T>) {
            for (const auto& [relIndex, tagMapRef] : inData.tags()) {
                if (relIndex != 0 && relIndex < static_cast<std::ptrdiff_t>(nSamples)) [[unlikely]] {
                    this->emitErrorMessage("processBulk()", std::format("dropped tag at chunk offset {}, expected 0: {}", relIndex, tagMapRef.get()));
                }
            }
        }
        std::erase_if(tags, [nSamples](const gr::Tag& tag) { return tag.index >= nSamples; });

        const std::span<const T> input = inData.first(nSamples);
        if constexpr (gr::DataSetLike<T>) {
            for (auto& listener : _listeners) {
                listener->process({}, input, tags);
            }
        } else {
            _inputSamples.clear();
            std::ranges::transform(input, std::back_inserter(_inputSamples), [](const T& value) { return sample_type{value, T{0}}; });

            // tags stay at offset 0 after each stage, as the capture listeners expect
            std::vector<std::vector<gr::Tag>> tagsAt(_stages.size() + 1UZ);
            tagsAt[0UZ] = std::move(tags);
            for (std::size_t i = 0UZ; i < _stages.size(); i++) {
                _stages[i].process(samplesAt(i), tagsAt[i]);
                tagsAt[i + 1UZ] = _stages[i].outTags | std::views::transform([](const auto& tag) { return gr::Tag{tag.first, tag.second}; }) | std::ranges::to<std::vector>();
            }

            for (auto& listener : _listeners) {
                if (const std::optional<std::size_t> sampleRateIndex = findSampleRateIndex(listener->_sampleRate)) {
                    auto&                              history     = _histories[*sampleRateIndex];
                    const std::span<const sample_type> historyView = history ? history->get_span(0UZ) : std::span<const sample_type>();
                    listener->process(historyView, samplesAt(*sampleRateIndex), tagsAt[*sampleRateIndex]);
                }
            }
            for (std::size_t sampleRateIndex = 0UZ; sampleRateIndex < _histories.size(); sampleRateIndex++) {
                if (_histories[sampleRateIndex]) {
                    _histories[sampleRateIndex]->push_front(samplesAt(sampleRateIndex));
                }
            }
        }
        std::ignore = inData.consume(nSamples);
        return gr::work::Status::OK;
    }

    void settingsChanged(const gr::property_map& oldSettings, const gr::property_map& /*newSettings*/) {
        const std::string oldSignalName = oldSettings.value_or<std::string>("signal_name", std::string{});
        if (oldSignalName != signal_name) {
            if (_registered) {
                this->emitErrorMessageIfAny("settingsChanged()", globalDataSinkRegistry().updateSignalName(this, signal_name));
            } else {
                this->emitErrorMessageIfAny("settingsChanged()", globalDataSinkRegistry().registerSink(this));
            }
        }
        std::lock_guard lg{_listener_mutex};
        updateStages();
        for (auto& listener : _listeners) {
            updateMetadata(*listener);
        }
    }

    std::shared_ptr<Poller<sample_type>> getPoller(PollerConfig config = {}) {
        std::lock_guard lg(_listener_mutex);
        if (!isValidSampleRate("getPoller()", config.sampleRate)) {
            return nullptr;
        }
        auto poller = makePoller<sample_type>();
        addListener(std::make_unique<StreamingListener>(poller, config));
        return poller;
    }

    template<gr::trigger::Matcher TMatcher>
    requires(!gr::DataSetLike<T>)
    std::shared_ptr<Poller<gr::DataSet<sample_type>>> getPoller(CaptureMode mode, TMatcher&& matcher, PollerConfig config = {}) {
        std::lock_guard lg(_listener_mutex);
        if (!isValidSampleRate("getPoller()", config.sampleRate)) {
            return nullptr;
        }
        auto poller = makePoller<gr::DataSet<sample_type>>();
        addListener(std::make_unique<CaptureListener<std::decay_t<TMatcher>>>(mode, checkedCaptureConfig("getPoller()", mode, config), std::forward<TMatcher>(matcher), poller));
        return poller;
    }

    /// 0: the input, i + 1: the output of _stages[i], nullopt: not available below the current input sample rate
    [[nodiscard]] std::optional<std::size_t> findSampleRateIndex(float sampleRate) const {
        if (sampleRate == 0.f || sampleRate == sample_rate.value) {
            return 0UZ;
        }
        const auto it = std::ranges::find(_stages, sampleRate, &detail::DecimationStage<sample_type>::outSampleRate);
        return it == _stages.end() ? std::nullopt : std::optional(static_cast<std::size_t>(std::distance(_stages.begin(), it)) + 1UZ);
    }

    [[nodiscard]] std::span<const sample_type> samplesAt(std::size_t sampleRateIndex) const { return sampleRateIndex == 0UZ ? std::span<const sample_type>(_inputSamples) : std::span<const sample_type>(_stages[sampleRateIndex - 1UZ].outSamples); }

    [[nodiscard]] double totalDecimationRatio(std::size_t sampleRateIndex) const {
        double ratio = 1.;
        for (std::size_t i = 0UZ; i < sampleRateIndex; i++) {
            ratio *= _stages[i].decimationRatio;
        }
        return ratio;
    }

    [[nodiscard]] std::size_t nTagsWaitingInStages(std::size_t sampleRateIndex) const {
        std::size_t nTags = 0UZ;
        for (std::size_t i = 0UZ; i < sampleRateIndex; i++) {
            nTags += _stages[i].intervalTags.size();
        }
        return nTags;
    }

    void updateStages() {
        if constexpr (!gr::DataSetLike<T>) {
            if (_stagesBuiltForSampleRate == sample_rate.value) {
                return;
            }
            for (auto& listener : _listeners) { // a data set has one sample rate and no gaps
                listener->publishOpenCaptures("sample_rate_changed");
            }
            _stages.clear();
            float stageInputSampleRate = sample_rate.value;
            for (const float outSampleRate : decimatedSampleRatesBelow(sample_rate.value)) {
                _stages.emplace_back(outSampleRate, static_cast<double>(stageInputSampleRate) / static_cast<double>(outSampleRate));
                stageInputSampleRate = outSampleRate;
            }
            _stagesBuiltForSampleRate = sample_rate.value;
            _histories.clear();
        }
        updateHistorySize();
    }

    void updateHistorySize() {
        _histories.resize(_stages.size() + 1UZ);
        for (std::size_t sampleRateIndex = 0UZ; sampleRateIndex < _histories.size(); sampleRateIndex++) {
            std::size_t nRequired = 0UZ;
            for (const auto& listener : _listeners) {
                if (findSampleRateIndex(listener->_sampleRate) == sampleRateIndex) {
                    nRequired = std::max(nRequired, listener->nHistorySamples());
                }
            }
            auto& history = _histories[sampleRateIndex];
            if (nRequired == 0UZ) {
                history.reset();
            } else if (!history) {
                history.emplace(nRequired);
            } else if (history->capacity() != nRequired) {
                history->resize(nRequired);
            }
        }
    }

    [[nodiscard]] bool isValidSampleRate(std::string_view endpoint, float sampleRate) {
        const bool isDecimated = !gr::DataSetLike<T> && std::ranges::contains(kDecimatedSampleRates, sampleRate, &DecimatedSampleRate::sampleRate);
        if (sampleRate != 0.f && !isDecimated) [[unlikely]] {
            this->emitErrorMessage(endpoint, std::format("sample rate {} Hz is not available, use 0 (the input sample rate) or one of the decimated sample rates", sampleRate));
            return false;
        }
        return true;
    }

    PollerConfig checkedCaptureConfig(std::string_view endpoint, CaptureMode mode, PollerConfig config) {
        if (mode == CaptureMode::Snapshot && config.delay < std::chrono::nanoseconds::zero()) [[unlikely]] {
            this->emitErrorMessage(endpoint, std::format("snapshot delay {} is negative, 0 s is used", config.delay));
            config.delay = std::chrono::nanoseconds::zero();
        }
        const auto limitCaptureSize = [this, endpoint](std::size_t& size, std::string_view name) {
            if (size > kMaximumCaptureSamples) [[unlikely]] {
                this->emitErrorMessage(endpoint, std::format("{} {} is above the limit, {} is used", name, size, kMaximumCaptureSamples));
                size = kMaximumCaptureSamples;
            }
        };
        limitCaptureSize(config.preSamples, "preSamples");
        limitCaptureSize(config.postSamples, "postSamples");
        limitCaptureSize(config.maximumWindowSize, "maximumWindowSize");
        return config;
    }

    template<typename U>
    std::shared_ptr<Poller<U>> makePoller() {
        auto poller      = std::make_shared<Poller<U>>(this->progress);
        poller->finished = _stopped;
        return poller;
    }

    void addListener(std::unique_ptr<AbstractListener>&& l) {
        updateMetadata(*l);
        _listeners.push_back(std::move(l));
        updateHistorySize();
    }

    void updateMetadata(AbstractListener& listener) {
        if constexpr (!gr::DataSetLike<T>) {
            const float outSampleRate = listener._sampleRate == 0.f ? sample_rate.value : listener._sampleRate;
            listener.setMetadata(detail::Metadata{outSampleRate, std::pmr::string(signalNameAtSampleRate(signal_name.value, listener._sampleRate)), signal_quantity, signal_unit, signal_min, signal_max});
        }
    }

    /// how many input samples fit into `nFree` output samples; each stage can have one unfinished interval
    [[nodiscard]] static std::size_t nInputSamplesFor(std::size_t nFree, double decimationRatio) {
        constexpr std::size_t kUnfinishedIntervals = kDecimatedSampleRates.size() + 1UZ;
        if (decimationRatio <= 1.) {
            return nFree;
        }
        if (nFree <= kUnfinishedIntervals) {
            return 0UZ;
        }
        const double nInput = static_cast<double>(nFree - kUnfinishedIntervals) * decimationRatio;
        return nInput >= static_cast<double>(std::numeric_limits<std::size_t>::max()) ? std::numeric_limits<std::size_t>::max() : static_cast<std::size_t>(nInput);
    }

    struct AbstractListener {
        float _sampleRate = 0.f; // 0: input sample rate

        explicit AbstractListener(float sampleRate) : _sampleRate(sampleRate) {}
        virtual ~AbstractListener() = default;

        [[nodiscard]] virtual bool        isExpired() const                                                              = 0;
        [[nodiscard]] virtual std::size_t nAcceptable(std::size_t nAvailable, std::size_t nTags, double decimationRatio) = 0;
        [[nodiscard]] virtual std::size_t nHistorySamples() const { return 0UZ; }

        virtual void setMetadata(detail::Metadata) = 0;

        virtual void process(std::span<const sample_type> history, std::span<const sample_type> data, std::span<const gr::Tag> tags) = 0;
        virtual void publishOpenCaptures(std::string_view /*endReason*/) {}
        virtual void stop() = 0;
    };

    struct StreamingListener : AbstractListener {
        std::weak_ptr<Poller<sample_type>> _poller;
        OverflowPolicy                     _overflowPolicy    = OverflowPolicy::Backpressure;
        std::size_t                        _nPublishedSamples = 0;
        gr::property_map                   _metadataTag;
        bool                               _isMetadataPending = false;

        StreamingListener(std::shared_ptr<Poller<sample_type>> poller, const PollerConfig& config) : AbstractListener(config.sampleRate), _poller(std::move(poller)), _overflowPolicy(config.overflowPolicy) {}

        [[nodiscard]] bool isExpired() const override { return _poller.expired(); }

        [[nodiscard]] std::size_t nAcceptable(std::size_t nAvailable, std::size_t nTags, double decimationRatio) override {
            const auto poller = _poller.lock();
            if (!poller || _overflowPolicy == OverflowPolicy::Drop) {
                return nAvailable;
            }
            const std::size_t nFreeTagSlots   = poller->tagWriter.available();
            const bool        hasFreeTagSlots = nFreeTagSlots >= nTags + (_isMetadataPending ? 1UZ : 0UZ);
            const bool        isTagRingEmpty  = nFreeTagSlots == poller->tagBuffer.size(); // the reader has read all tags, so waiting does not help
            return hasFreeTagSlots || isTagRingEmpty ? std::min(nAvailable, nInputSamplesFor(poller->writer.available(), decimationRatio)) : 0UZ;
        }

        void setMetadata(detail::Metadata metadata) override {
            _metadataTag       = metadata.toTagMap();
            _isMetadataPending = true;
        }

        /// a source tag can hold the input sample rate and the signal name of the source: the sink's values replace them
        [[nodiscard]] gr::property_map withSinkMetadata(const gr::property_map_view& sourceTag) const {
            gr::property_map tagMap(sourceTag);
            for (const auto& [key, value] : _metadataTag) {
                if (tagMap.contains(key)) {
                    tagMap.insert_or_assign(key, value);
                }
            }
            return tagMap;
        }

        void process(std::span<const sample_type>, std::span<const sample_type> data, std::span<const gr::Tag> tags) override {
            const auto poller = _poller.lock();
            if (!poller) {
                return;
            }

            const std::size_t nSamplesToPublish = std::min(data.size(), poller->writer.available());
            const std::size_t nTagSlots         = nSamplesToPublish > 0UZ ? poller->tagWriter.available() : 0UZ;
            const bool        publishMetadata   = _isMetadataPending && nTagSlots > 0UZ;
            const std::size_t nTagsToPublish    = std::min(tags.size(), publishMetadata ? nTagSlots - 1UZ : nTagSlots);

            if (nSamplesToPublish > 0UZ) {
                const std::size_t nTagEntries = publishMetadata ? nTagsToPublish + 1UZ : nTagsToPublish;
                if (nTagEntries > 0UZ) {
                    gr::WriterSpanLike auto outTags = poller->tagWriter.reserve(nTagEntries);
                    std::size_t             counter = 0UZ;
                    if (publishMetadata) {
                        outTags[counter++] = {_nPublishedSamples, _metadataTag};
                        _isMetadataPending = false;
                    }
                    for (const gr::Tag& tag : tags | std::views::take(nTagsToPublish)) {
                        outTags[counter++] = {_nPublishedSamples + tag.index, withSinkMetadata(tag.map)};
                    }
                    outTags.publish(nTagEntries);
                }
                gr::WriterSpanLike auto outSamples = poller->writer.reserve(nSamplesToPublish);
                std::ranges::copy(data | std::views::take(nSamplesToPublish), outSamples.begin());
                outSamples.publish(nSamplesToPublish);
            }
            poller->droppedSampleCount += data.size() - nSamplesToPublish;
            poller->droppedTagCount += tags.size() - nTagsToPublish;
            _nPublishedSamples += nSamplesToPublish;
        }

        void stop() override {
            if (const auto poller = _poller.lock()) {
                poller->finished = true;
            }
        }
    };

    struct TriggerCapture {
        gr::DataSet<sample_type> dataset;
        std::size_t              nRemainingPostSamples = 0;
        std::ptrdiff_t           triggerIndex          = 0;
    };

    struct Snapshot {
        gr::property_map tagMap;
        std::size_t      nDelaySamples     = 0;
        std::size_t      nRemainingSamples = 0;
    };

    struct WindowLimit {
        std::size_t      nSamples;
        std::string_view endReason; // of a window that reaches it
    };

    template<gr::trigger::Matcher TMatcher>
    struct CaptureListener : AbstractListener {
        CaptureMode                                     _mode;
        PollerConfig                                    _config;
        TMatcher                                        _matcher;
        std::weak_ptr<Poller<gr::DataSet<sample_type>>> _poller;
        gr::property_map                                _matcherState;
        detail::Metadata                                _metadata{};
        std::deque<TriggerCapture>                      _triggerCaptures;
        std::optional<gr::DataSet<sample_type>>         _window;    // Multiplexed, FullCycle
        std::deque<Snapshot>                            _snapshots; // sorted by nRemainingSamples: after the sample rate drops, a later trigger can be due first

        template<gr::trigger::Matcher TMatcherFW>
        CaptureListener(CaptureMode mode, const PollerConfig& config, TMatcherFW&& matcher, std::shared_ptr<Poller<gr::DataSet<sample_type>>> poller) : AbstractListener(config.sampleRate), _mode(mode), _config(config), _matcher(std::forward<TMatcherFW>(matcher)), _poller(std::move(poller)) {}

        [[nodiscard]] bool isExpired() const override { return _poller.expired(); }

        [[nodiscard]] std::size_t nHistorySamples() const override { return _mode == CaptureMode::Trigger || _mode == CaptureMode::PostMortem ? _config.preSamples : 0UZ; }

        void setMetadata(detail::Metadata metadata) override { _metadata = std::move(metadata); }

        [[nodiscard]] std::size_t nSamplesIn(std::chrono::nanoseconds duration) const {
            const double nSamples = std::round(std::chrono::duration<double>(duration).count() * static_cast<double>(_metadata.sampleRate));
            return nSamples > 0. ? static_cast<std::size_t>(nSamples) : 0UZ;
        }

        [[nodiscard]] WindowLimit windowLimit() const {
            const bool        isFullCycle = _mode == CaptureMode::FullCycle;
            const std::size_t nSamples    = isFullCycle ? std::max(nSamplesIn(_config.maximumDuration), 1UZ) : _config.maximumWindowSize;
            if (nSamples == 0UZ || nSamples > kMaximumCaptureSamples) {
                return {kMaximumCaptureSamples, "maximum_window_size"};
            }
            return {nSamples, isFullCycle ? "timeout" : "maximum_window_size"};
        }

        [[nodiscard]] std::size_t nOpenCaptures() const { return _triggerCaptures.size() + (_window ? 1UZ : 0UZ) + _snapshots.size(); }

        [[nodiscard]] std::size_t nAcceptable(std::size_t nAvailable, std::size_t nTags, double /*decimationRatio*/) override {
            const auto poller = _poller.lock();
            if (!poller || _config.overflowPolicy == OverflowPolicy::Drop) {
                return nAvailable;
            }
            const std::size_t nFree        = poller->writer.available();
            const bool        hasFreeSlots = nFree >= nOpenCaptures() + nTags;
            const bool        isRingEmpty  = nFree == poller->buffer.size(); // the reader has read everything, so waiting does not help
            return hasFreeSlots || isRingEmpty ? nAvailable : 0UZ;
        }

        void process(std::span<const sample_type> history, std::span<const sample_type> inData, std::span<const gr::Tag> tags) override {
            const auto poller         = _poller.lock();
            const auto canOpenCapture = [this, &poller] { // Backpressure: open a capture only if the poller has a free slot for it
                if (!poller || _config.overflowPolicy == OverflowPolicy::Drop || nOpenCaptures() < poller->writer.available()) {
                    return true;
                }
                poller->droppedSampleCount++;
                return false;
            };
            const auto isTrigger = [this](const gr::Tag& tag) { return !tag.map.empty() && _matcher("", tag, _matcherState) == gr::trigger::MatchResult::Matching; };

            if (_mode == CaptureMode::Trigger || _mode == CaptureMode::PostMortem) {
                for (const gr::Tag& tag : tags) {
                    if (isTrigger(tag) && canOpenCapture()) {
                        const std::size_t    nPreSamples           = std::min(_config.preSamples, history.size());
                        const auto           preSamplesOldestFirst = history.first(nPreSamples) | std::views::reverse;
                        const std::ptrdiff_t triggerIndex          = static_cast<std::ptrdiff_t>(nPreSamples);
                        const std::size_t    nPostSamples          = _mode == CaptureMode::Trigger ? _config.postSamples : 0UZ;
                        auto                 dataset               = detail::createDataset<sample_type>(_metadata, nPreSamples + nPostSamples);
                        detail::appendSamples(dataset, preSamplesOldestFirst, triggerIndex, _metadata.sampleRate);
                        dataset.timing_events[0UZ].emplace_back(triggerIndex, tag.map);
                        if (_mode == CaptureMode::PostMortem) {
                            publish(std::move(dataset));
                        } else {
                            _triggerCaptures.push_back({.dataset = std::move(dataset), .nRemainingPostSamples = nPostSamples, .triggerIndex = triggerIndex});
                        }
                    }
                }

                auto capture = _triggerCaptures.begin();
                while (capture != _triggerCaptures.end()) {
                    const std::size_t nPostSamples = std::min(capture->nRemainingPostSamples, inData.size());
                    detail::appendSamples(capture->dataset, inData.first(nPostSamples), capture->triggerIndex, _metadata.sampleRate);
                    capture->nRemainingPostSamples -= nPostSamples;

                    if (capture->nRemainingPostSamples == 0UZ) {
                        publish(std::move(capture->dataset));
                        capture = _triggerCaptures.erase(capture);
                    } else {
                        capture++;
                    }
                }
            } else if (_mode == CaptureMode::Multiplexed || _mode == CaptureMode::FullCycle) {
                for (const gr::Tag& tag : tags) {
                    const auto matchResult    = _matcher("", tag, _matcherState);
                    const bool isBoundary     = matchResult == gr::trigger::MatchResult::NotMatching || matchResult == gr::trigger::MatchResult::Matching;
                    const bool isEventInCycle = _mode == CaptureMode::FullCycle && !tag.map.empty();
                    if (_window && (isBoundary || isEventInCycle)) {
                        _window->timing_events[0UZ].emplace_back(static_cast<std::ptrdiff_t>(_window->signal_values.size()), tag.map);
                    }
                    if (_window && isBoundary) {
                        publishWindow(matchResult == gr::trigger::MatchResult::Matching ? "restart" : "stop");
                    }
                    if (matchResult == gr::trigger::MatchResult::Matching && canOpenCapture()) {
                        _window = detail::createDataset<sample_type>(_metadata, _mode == CaptureMode::Multiplexed ? _config.maximumWindowSize : 0UZ);
                        _window->timing_events[0UZ].emplace_back(0, tag.map);
                    }
                }
                if (_window) {
                    const WindowLimit limit    = windowLimit();
                    const std::size_t nMissing = limit.nSamples - _window->signal_values.size();
                    detail::appendSamples(*_window, inData.first(std::min(inData.size(), nMissing)), 0, _metadata.sampleRate);
                    if (_window->signal_values.size() == limit.nSamples) {
                        publishWindow(limit.endReason);
                    }
                }
            } else {
                const std::size_t nDelaySamples = nSamplesIn(_config.delay);
                for (const gr::Tag& tag : tags) {
                    if (isTrigger(tag) && canOpenCapture()) {
                        _snapshots.insert(std::ranges::upper_bound(_snapshots, nDelaySamples, {}, &Snapshot::nRemainingSamples), Snapshot{.tagMap = gr::property_map(tag.map), .nDelaySamples = nDelaySamples, .nRemainingSamples = nDelaySamples});
                    }
                }

                auto snapshot = _snapshots.begin();
                while (snapshot != _snapshots.end()) {
                    if (snapshot->nRemainingSamples >= inData.size()) {
                        snapshot->nRemainingSamples -= inData.size();
                        snapshot++;
                    } else {
                        const auto triggerIndex = -static_cast<std::ptrdiff_t>(snapshot->nDelaySamples);
                        auto       dataset      = detail::createDataset<sample_type>(_metadata, 1UZ);
                        dataset.timing_events[0UZ].emplace_back(triggerIndex, std::move(snapshot->tagMap));
                        detail::appendSamples(dataset, inData.subspan(snapshot->nRemainingSamples, 1UZ), triggerIndex, _metadata.sampleRate);
                        publish(std::move(dataset));
                        snapshot = _snapshots.erase(snapshot);
                    }
                }
            }
        }

        void publishWindow(std::string_view endReason) {
            detail::setEndReason(*_window, endReason);
            publish(std::move(*_window));
            _window.reset();
        }

        void publish(gr::DataSet<sample_type>&& dataSet) {
            const auto poller = _poller.lock();
            if (!poller) {
                return;
            }
            if (poller->writer.available() == 0UZ) {
                poller->droppedSampleCount++;
                return;
            }
            gr::WriterSpanLike auto out = poller->writer.reserve(1UZ);
            out[0UZ]                    = std::move(dataSet);
            out.publish(1UZ);
        }

        void publishOpenCaptures(std::string_view endReason) override {
            for (TriggerCapture& capture : std::exchange(_triggerCaptures, {})) {
                detail::setEndReason(capture.dataset, endReason);
                publish(std::move(capture.dataset));
            }
            if (_window) {
                publishWindow(endReason);
            }
        }

        void stop() override {
            _snapshots.clear();
            publishOpenCaptures("stopped");
            if (const auto poller = _poller.lock()) {
                poller->finished = true;
            }
        }
    };
};

template<typename TRegistry>
void registerDataSinkBlocks(TRegistry& registry) {
    std::ignore = registry.template insert<DataSink<float>>();
    std::ignore = registry.template insert<DataSink<double>>();
    std::ignore = registry.template insert<DataSetSink<float>, "opendigitizer::DataSetSink<float32>">();
    std::ignore = registry.template insert<DataSetSink<double>, "opendigitizer::DataSetSink<float64>">();
}

} // namespace opendigitizer

#endif // OPENDIGITIZER_SERVICE_BLOCKS_DATASINK_HPP
