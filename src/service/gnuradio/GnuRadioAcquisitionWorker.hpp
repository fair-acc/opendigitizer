#ifndef OPENDIGITIZER_SERVICE_GNURADIOACQUISITIONWORKER_H
#define OPENDIGITIZER_SERVICE_GNURADIOACQUISITIONWORKER_H

#include "gnuradio-4.0/Message.hpp"
#include <daq_api.hpp>

#include <majordomo/Worker.hpp>

#include <gnuradio-4.0/Graph.hpp>
#include <gnuradio-4.0/Graph_yaml_importer.hpp>
#include <gnuradio-4.0/PmtTypeHelpers.hpp>
#include <gnuradio-4.0/Scheduler.hpp>
#include <gnuradio-4.0/ValueHelper.hpp>

#include "blocks/DataSink.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <stdex/cast.hpp>

namespace opendigitizer::gnuradio {

using namespace opendigitizer::acq;
using namespace std::string_literals;

namespace detail {
template<typename T>
inline std::expected<T, std::string> get(const gr::property_map& m, std::string_view key) {
    const auto it = m.find(key);
    if (it == m.end()) {
        return std::unexpected(std::format("Missing key '{}'", key));
    }

    if constexpr (std::is_same_v<T, std::string>) {
        if (it->second.is_string()) {
            return it->second.value_or(std::string{});
        } else {
            return std::unexpected(std::format("Inconvertible type for tag '{}', received type is not convertible to std::string", key));
        }
    }
    auto res = gr::pmt::convert_safely<T>(it->second);
    if (res) {
        return res.value();
    } else {
        std::string receivedType;
        gr::pmt::ValueVisitor([&receivedType](const auto& arg) { receivedType = gr::meta::type_name<std::decay_t<decltype(arg)>>(); }).visit(it->second);
        return std::unexpected(std::format("Inconvertible type for tag '{}', received type {} not convertible to  {}", key, receivedType, gr::meta::type_name<T>()));
    }
}

inline auto findTrigger(std::span<const std::pair<std::ptrdiff_t, gr::property_map>> tags) {
    struct {
        std::string   name;
        std::uint64_t time = 0ULL;
    } result;

    for (const auto& [diff, map] : tags) {
        if (auto triggerNameIt = map.find(gr::tag::kTriggerName); triggerNameIt != map.end()) {
            std::string name = triggerNameIt->second.value_or(std::string());

            if (auto contextIt = map.find(gr::tag::kContext); contextIt != map.end()) {
                const auto context = contextIt->second.value_or(std::string());
                if (!context.empty()) {
                    name = std::format("{}/{}", name, context);
                }
            }

            if (auto timeIt = map.find(gr::tag::kTriggerTime); timeIt != map.end()) {
                result = {name, timeIt->second.value_or(std::uint64_t{0})};
            } else {
                result = {name, std::uint64_t{0}};
            }
            break;
        }
    }

    return result;
}

template<typename T>
inline std::optional<T> getSetting(const std::shared_ptr<gr::BlockModel>& block, const std::string& key) {
    const auto setting = block->settings().get(key);
    if (!setting) {
        return {};
    }
    const gr::pmt::Value& val = setting.value();
    if constexpr (std::is_same_v<T, std::pmr::string> || std::is_same_v<T, std::string>) {
        if (const auto sv = val.get_if<std::string_view>(); sv) {
            return T(*sv);
        }
    } else {
        if (const T* v = val.get_if<T>(); v != nullptr) {
            return *v;
        }
    }
    return {};
}

template<typename TEnum>
[[nodiscard]] inline TEnum convertToEnum(std::string_view strEnum) {
    std::string name(strEnum);
    std::erase(name, '_'); // `full_cycle` matches FullCycle
    auto enumType = magic_enum::enum_cast<TEnum>(name, magic_enum::case_insensitive);
    if (!enumType.has_value()) {
        throw std::invalid_argument(std::format("Unknown value. Cannot convert string '{}' to enum '{}'", strEnum, gr::meta::type_name<TEnum>()));
    }
    return enumType.value();
}

} // namespace detail

using namespace gr;
using namespace gr::message;
using enum gr::message::Command;
using namespace opencmw::majordomo;
using namespace std::chrono_literals;

enum class AcquisitionMode { Continuous, Triggered, Multiplexed, Snapshot, DataSet, FullCycle, PostMortem };

struct PollerKey {
    AcquisitionMode          mode;
    std::string              channelNameFilter;       // the broker sends updates of `A` only to clients of `A`, not to those of `A,B`
    std::string              signalName;              // `signal@1kHz` selects a decimated sample rate
    std::string              triggerNameFilter;       // capture modes
    std::size_t              preSamples        = 0;   // Trigger, PostMortem
    std::size_t              postSamples       = 0;   // Trigger
    std::size_t              maximumWindowSize = 0;   // Multiplexed
    std::chrono::nanoseconds snapshotDelay     = 0ns; // Snapshot

    auto operator<=>(const PollerKey&) const noexcept = default;
};

enum class SignalType {
    DataSet, ///< DataSet stream, only allows acquisition mode "dataset"
    Plain    ///< Plain data, allows all acquisition modes other than "dataset"
};

struct SignalEntry {
    std::string          name;
    std::string          quantity;
    std::string          unit;
    std::optional<float> sampleRate;
    std::optional<float> signalMin;
    std::optional<float> signalMax;
    SignalType           type = SignalType::Plain;

    auto operator<=>(const SignalEntry&) const noexcept = default;
};

struct TimingEventState {
    static constexpr int kCmdBpStartEventNumber = 256;

    bool         valid              = false;
    int          processIndex       = 0;
    int          sequenceIndex      = 0;
    int          chainIndex         = 0;
    int          eventNumber        = 0;
    int          timingGroupID      = 0;
    std::int64_t acquisitionStamp   = 0;
    std::int64_t eventStamp         = 0;
    std::int64_t processStartStamp  = 0;
    std::int64_t sequenceStartStamp = 0;
    std::int64_t chainStartStamp    = 0;

    void applyToReply(Acquisition& reply) const {
        if (!valid) {
            return;
        }
        reply.processIndex.value()       = processIndex;
        reply.sequenceIndex.value()      = sequenceIndex;
        reply.chainIndex.value()         = chainIndex;
        reply.eventNumber.value()        = eventNumber;
        reply.timingGroupID.value()      = timingGroupID;
        reply.acquisitionStamp.value()   = acquisitionStamp;
        reply.eventStamp.value()         = eventStamp;
        reply.processStartStamp.value()  = processStartStamp;
        reply.sequenceStartStamp.value() = sequenceStartStamp;
        reply.chainStartStamp.value()    = chainStartStamp;
    }

    void updateFromTags(std::span<const gr::Tag> tags) {
        for (const auto& tag : tags) {
            updateFromTagMap(tag.map);
        }
    }

private:
    static bool hasFairTimingContext(const gr::property_map& tagMap) {
        const auto contextIt = tagMap.find(gr::tag::kContext);
        return contextIt != tagMap.end() && contextIt->second.is_string() && contextIt->second.value_or(std::string()).starts_with("FAIR-TIMING:");
    }

    static bool isFairTimingTag(const gr::property_map& tagMap, const gr::property_map& metaInfo) { return hasFairTimingContext(tagMap) || (metaInfo.contains("BPCID") && metaInfo.contains("SID") && metaInfo.contains("BPID") && metaInfo.contains("GID")); }

    void updateFromTagMap(const gr::property_map& tagMap) {
        const auto metaInfoIt = tagMap.find(gr::tag::kTriggerMetaInfo);
        if (metaInfoIt == tagMap.end()) {
            return;
        }

        const auto metaInfo = metaInfoIt->second.get_if<gr::property_map>();
        if (!metaInfo) {
            return;
        }

        if (!isFairTimingTag(tagMap, *metaInfo)) {
            return;
        }

        const auto parsedTriggerTime = detail::get<std::uint64_t>(tagMap, gr::tag::kTriggerTime);
        const auto newEventNumber    = detail::get<int>(*metaInfo, "EVENT-NO");

        if (!parsedTriggerTime || !newEventNumber) {
            return;
        }

        const auto newTriggerTime = static_cast<std::int64_t>(*parsedTriggerTime);
        const bool hadState       = valid;

        valid            = true;
        acquisitionStamp = newTriggerTime;
        eventStamp       = newTriggerTime;
        eventNumber      = *newEventNumber;

        if (*newEventNumber != kCmdBpStartEventNumber) {
            return;
        }

        const auto newProcessIndex  = detail::get<int>(*metaInfo, "BPID");
        const auto newSequenceIndex = detail::get<int>(*metaInfo, "SID");
        const auto newChainIndex    = detail::get<int>(*metaInfo, "BPCID");
        const auto newTimingGroupID = detail::get<int>(*metaInfo, "GID");

        if (!newProcessIndex || !newSequenceIndex || !newChainIndex || !newTimingGroupID) {
            return;
        }

        timingGroupID = *newTimingGroupID;

        if (!hadState || chainIndex != *newChainIndex) {
            chainStartStamp = newTriggerTime;
            chainIndex      = *newChainIndex;
        }
        if (!hadState || sequenceIndex != *newSequenceIndex) {
            sequenceStartStamp = newTriggerTime;
            sequenceIndex      = *newSequenceIndex;
        }
        if (!hadState || processIndex != *newProcessIndex) {
            processStartStamp = newTriggerTime;
            processIndex      = *newProcessIndex;
        }
    }
};

struct StreamingPollerEntry {
    using SampleType                                                       = float;
    bool                                                             inUse = false;
    std::shared_ptr<opendigitizer::Poller<PollerSample<SampleType>>> poller;
    std::optional<std::string>                                       signalName;
    std::optional<std::string>                                       signalUnit;
    std::optional<std::string>                                       signalQuantity;
    std::optional<float>                                             sampleRate;
    std::optional<float>                                             signalMin;
    std::optional<float>                                             signalMax;
    TimingEventState                                                 timingEventState;
    std::optional<std::int64_t>                                      _lastRefTimestampFromTag;
    std::optional<float>                                             _sampleRateForLastRefTimestamp;
    std::uint64_t                                                    _sampleCountFromLastRefTimestamp = 0;
    std::string                                                      _lastTriggerNameFromTag;
    std::set<std::string, std::less<>>                               _keysFromTags;

    explicit StreamingPollerEntry(std::shared_ptr<opendigitizer::Poller<PollerSample<SampleType>>> p) : poller{p} {}

    void populateFromSignalEntry(const SignalEntry& entry) {
        const auto unlessFromTags = [this]<typename T>(std::string_view key, std::optional<T>& target, const std::optional<T>& value) {
            if (!_keysFromTags.contains(key)) {
                target = value;
            }
        };
        unlessFromTags(tag::kSignalName, signalName, std::optional(entry.name));
        unlessFromTags(tag::kSignalUnit, signalUnit, std::optional(entry.unit));
        unlessFromTags(tag::kSignalQuantity, signalQuantity, std::optional(entry.quantity));
        unlessFromTags(tag::kSampleRate, sampleRate, entry.sampleRate);
        unlessFromTags(tag::kSignalMin, signalMin, entry.signalMin);
        unlessFromTags(tag::kSignalMax, signalMax, entry.signalMax);
    }

    std::vector<std::string> populateFromTags(std::span<const gr::Tag>& tags) {
        std::vector<std::string> errors;

        auto update = [this, &errors]<typename T>(const gr::property_map& map, std::string_view key, std::optional<T>& target) {
            if (!map.contains(key)) {
                return;
            }
            const auto value = detail::get<T>(map, key);
            if (value) {
                target = *value;
                _keysFromTags.emplace(key);
            } else {
                errors.push_back(value.error());
            }
        };

        for (const auto& tag : tags) {
            update(tag.map, tag::kSignalName, signalName);
            update(tag.map, tag::kSignalUnit, signalUnit);
            update(tag.map, tag::kSignalQuantity, signalQuantity);
            update(tag.map, tag::kSampleRate, sampleRate);
            update(tag.map, tag::kSignalMin, signalMin);
            update(tag.map, tag::kSignalMax, signalMax);
        }
        return errors;
    }

    void updateTimestamp(Acquisition& reply, std::span<const gr::Tag> tags, std::size_t chunkSampleCount) {
        reply.refTriggerStamp   = 0;
        reply.acqLocalTimeStamp = 0;
        reply.refTriggerName    = "NO_REF_TRIGGER";

        if (sampleRate != _sampleRateForLastRefTimestamp) {
            _lastRefTimestampFromTag.reset();
            _sampleCountFromLastRefTimestamp = 0;
        }

        if (sampleRate.has_value() && std::isfinite(*sampleRate) && *sampleRate > 0.f) {
            const auto elapsedNanoseconds = [rate = *sampleRate](std::uint64_t samples) -> std::optional<std::int64_t> {
                const double duration = std::round(static_cast<double>(samples) * 1'000'000'000. / static_cast<double>(rate));
                if (!std::isfinite(duration) || duration >= static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
                    return {};
                }
                return static_cast<std::int64_t>(duration);
            };

            std::optional<std::int64_t> refTimestamp;
            for (const auto& tag : tags) {
                const auto nameIt = tag.map.find(gr::tag::kTriggerName);
                const auto timeIt = tag.map.find(gr::tag::kTriggerTime);
                if (nameIt == tag.map.end() || timeIt == tag.map.end() || !nameIt->second.is_string() || !timeIt->second.is_integral()) {
                    continue;
                }
                const auto name   = nameIt->second.value_or(std::string{});
                const auto time   = gr::pmt::convert_safely<std::int64_t>(timeIt->second);
                const auto offset = elapsedNanoseconds(tag.index);
                if (name.empty() || !time.has_value() || !offset.has_value() || *time <= *offset) {
                    continue;
                }
                refTimestamp                     = *time - *offset;
                _lastRefTimestampFromTag         = refTimestamp;
                _sampleRateForLastRefTimestamp   = sampleRate;
                _sampleCountFromLastRefTimestamp = 0;
                _lastTriggerNameFromTag          = name;
                break;
            }
            if (!refTimestamp.has_value() && _lastRefTimestampFromTag.has_value()) {
                const auto elapsed = elapsedNanoseconds(_sampleCountFromLastRefTimestamp);
                if (elapsed.has_value() && *elapsed <= std::numeric_limits<std::int64_t>::max() - *_lastRefTimestampFromTag) {
                    refTimestamp = *_lastRefTimestampFromTag + *elapsed;
                }
            }
            if (refTimestamp.has_value()) {
                reply.refTriggerStamp        = *refTimestamp;
                reply.acqLocalTimeStamp      = reply.refTriggerStamp.value();
                reply.refTriggerName.value() = _lastTriggerNameFromTag;
            }
        }
        if (_lastRefTimestampFromTag.has_value()) {
            _sampleCountFromLastRefTimestamp += chunkSampleCount;
        }
    }
};

namespace detail {

struct Matcher {
    trigger::BasicTriggerNameCtxMatcher::MatchState filter;
    bool                                            matchesRepeatedStart = false; // GR4 ignores a start event until the stop event

    trigger::MatchResult operator()(std::string_view, const Tag& tag, property_map&) {
        const bool                 wasInStopRun = filter.waitingForStopNonMatch;
        const trigger::MatchResult result       = trigger::BasicTriggerNameCtxMatcher::match(filter, tag.map);
        const bool                 isStopEvent  = filter.waitingForStopNonMatch || (result == trigger::MatchResult::NotMatching && !wasInStopRun);
        if (!matchesRepeatedStart || isStopEvent || result == trigger::MatchResult::Matching) {
            return result;
        }

        auto restartedFilter = filter;
        restartedFilter.reset();
        const trigger::MatchResult restartResult = trigger::BasicTriggerNameCtxMatcher::match(restartedFilter, tag.map);
        if (restartedFilter.triggerActive) {
            filter = restartedFilter;
        }
        return restartResult == trigger::MatchResult::Matching ? restartResult : result;
    }
};

inline const SignalEntry* findSignalEntryByName(const std::map<std::string, SignalEntry>& signalEntryBySink, std::string_view signalName, SignalType type) {
    const auto it = std::ranges::find_if(signalEntryBySink, [signalName, type](const auto& entry) { return entry.second.type == type && entry.second.name == signalName; });
    return it == signalEntryBySink.end() ? nullptr : &it->second;
}

} // namespace detail

struct DataSetPollerEntry {
    using SampleType = float;
    std::shared_ptr<opendigitizer::Poller<gr::DataSet<PollerSample<SampleType>>>> capturePoller;
    std::shared_ptr<opendigitizer::Poller<gr::DataSet<SampleType>>>               dataSetPoller;
    bool                                                                          inUse = false;
};

template<units::basic_fixed_string serviceName, typename... Meta>
class GnuRadioAcquisitionWorker : public Worker<serviceName, TimeDomainContext, Empty, Acquisition, Meta...> {
    gr::BlockRegistry*                            _registry;
    std::jthread                                  _notifyThread;
    std::function<void(std::vector<SignalEntry>)> _updateSignalEntriesCallback;
    std::unique_ptr<MsgPortOut>                   _messagesToScheduler;
    std::unique_ptr<MsgPortIn>                    _messagesFromScheduler;

    std::optional<gr::meta::indirect<gr::Graph>>                                           _pendingFlowGraph;
    std::unique_ptr<scheduler::Simple<scheduler::ExecutionPolicy::singleThreadedBlocking>> _scheduler;
    std::mutex                                                                             _graphChangeMutex;

public:
    using super_t = Worker<serviceName, TimeDomainContext, Empty, Acquisition, Meta...>;

    explicit GnuRadioAcquisitionWorker(opencmw::URI<opencmw::STRICT> brokerAddress, const opencmw::zmq::Context& context, gr::BlockRegistry* registry, std::chrono::milliseconds rate, Settings settings = {}) : super_t(std::move(brokerAddress), {}, context, std::move(settings)), _registry(registry) {
        // TODO: throw if the external broker does not know TimeDomainContext
        init(rate);
    }

    template<typename BrokerType>
    explicit GnuRadioAcquisitionWorker(BrokerType& broker, gr::BlockRegistry* registry, std::chrono::milliseconds rate) : super_t(broker, {}), _registry(registry) {
        // lets the broker filter subscriptions by TimeDomainContext
        opencmw::query::registerTypes(TimeDomainContext(), broker);
        init(rate);
    }

    ~GnuRadioAcquisitionWorker() {
        _notifyThread.request_stop();
        _notifyThread.join();
    }

    void scheduleGraphChange(gr::meta::indirect<gr::Graph> fg) {
        std::lock_guard lg{_graphChangeMutex};
        _pendingFlowGraph = std::move(fg);
    }

    gr::MsgPortOut& messagesToScheduler() { return *_messagesToScheduler; }
    gr::MsgPortIn&  messagesFromScheduler() { return *_messagesFromScheduler; }

    void setUpdateSignalEntriesCallback(std::function<void(std::vector<SignalEntry>)> callback) { _updateSignalEntriesCallback = std::move(callback); }

    template<typename Fn, typename Ret = std::invoke_result_t<Fn, gr::Graph&>>
    std::optional<Ret> withGraph(Fn fn) {
        std::lock_guard lg{_graphChangeMutex};
        if (!_scheduler) {
            return {};
        } else {
            return {fn(_scheduler->graph())};
        }
    }

private:
    void init(std::chrono::milliseconds rate) {
        // TODO: callbacks instead of a polling notify thread, once callbacks can be unregistered (RAII handles as for pollers)
        _notifyThread = std::jthread([this, rate](const std::stop_token& stoken) {
            auto                                      update = std::chrono::system_clock::now();
            std::map<PollerKey, StreamingPollerEntry> streamingPollers;
            std::map<PollerKey, DataSetPollerEntry>   dataSetPollers;
            std::jthread                              schedulerThread;
            std::string                               schedulerUniqueName;
            std::map<std::string, SignalEntry>        signalEntryBySink;
            std::unique_ptr<MsgPortOut>               toScheduler;
            std::unique_ptr<MsgPortIn>                fromScheduler;

            bool finished = false;

            while (!finished) {
                const auto aboutToFinish    = stoken.stop_requested();
                auto       pendingFlowGraph = [this]() {
                    std::lock_guard lg{_graphChangeMutex};
                    return std::exchange(_pendingFlowGraph, {});
                }();
                const auto hasScheduler      = schedulerThread.joinable();
                const bool stopScheduler     = hasScheduler && (aboutToFinish || pendingFlowGraph.has_value());
                bool       schedulerFinished = false;

                if (stopScheduler) {
                    emit<Set>(*_messagesToScheduler, {{gr::message::key::kState, std::string(magic_enum::enum_name(lifecycle::State::REQUESTED_STOP))}}, {.endpoint = block::property::kLifeCycleState, .serviceName = schedulerUniqueName});
                }

                if (hasScheduler) {
                    bool signalInfoChanged = false;
                    auto messages          = _messagesFromScheduler->streamReader().get(_messagesFromScheduler->streamReader().available());
                    for (const auto& message : messages) {
                        const auto payload = gr::message::data(message);
                        if (!payload) {
                            continue;
                        }
                        const gr::property_map settings(*payload);
                        if (gr::message::endpoint(message) == block::property::kLifeCycleState) {
                            const auto state = detail::get<std::string>(settings, gr::message::key::kState);
                            if (state) {
                                if (state.value() == magic_enum::enum_name(lifecycle::State::STOPPED)) {
                                    schedulerFinished = true;
                                    continue;
                                }
                            } else {
                                // TODO
                            }
                        } else if (gr::message::endpoint(message) == block::property::kSetting) {
                            auto sinkIt = signalEntryBySink.find(std::string(gr::message::serviceName(message)));
                            if (sinkIt == signalEntryBySink.end()) {
                                continue;
                            }
                            SignalEntry& entry = sinkIt->second;

                            const auto signalName = detail::get<std::string>(settings, "signal_name");
                            const auto sampleRate = detail::get<float>(settings, "sample_rate");
                            if (signalName && signalName.value() != entry.name) {
                                entry.name        = *signalName;
                                signalInfoChanged = true;
                            }
                            if (sampleRate && entry.sampleRate != std::optional<float>{*sampleRate}) {
                                entry.sampleRate  = *sampleRate;
                                signalInfoChanged = true;
                            }
                            if (entry.type != SignalType::DataSet) {
                                const auto signalUnit = detail::get<std::string>(settings, "signal_unit");
                                if (signalUnit && signalUnit.value() != entry.unit) {
                                    entry.unit        = *signalUnit;
                                    signalInfoChanged = true;
                                }
                                const auto signalQuantity = detail::get<std::string>(settings, "signal_quantity");
                                if (signalQuantity && signalQuantity.value() != entry.quantity) {
                                    entry.quantity    = *signalQuantity;
                                    signalInfoChanged = true;
                                }
                                const auto signalMin = detail::get<float>(settings, "signal_min");
                                if (signalMin && entry.signalMin != std::optional<float>{*signalMin}) {
                                    entry.signalMin   = *signalMin;
                                    signalInfoChanged = true;
                                }
                                const auto signalMax = detail::get<float>(settings, "signal_max");
                                if (signalMax && entry.signalMax != std::optional<float>{*signalMax}) {
                                    entry.signalMax   = *signalMax;
                                    signalInfoChanged = true;
                                }
                            }
                        }
                    }

                    std::ignore = messages.consume(messages.size());

                    if (signalInfoChanged && _updateSignalEntriesCallback) {
                        auto entries = signalEntryBySink | std::views::values;
                        _updateSignalEntriesCallback(std::vector(entries.begin(), entries.end()));
                    }

                    bool pollersFinished = true;
                    do {
                        pollersFinished = handleSubscriptions(streamingPollers, dataSetPollers, signalEntryBySink);
                    } while (stopScheduler && !pollersFinished);
                }

                if (stopScheduler || schedulerFinished) {
                    if (_updateSignalEntriesCallback) {
                        _updateSignalEntriesCallback({});
                    }
                    signalEntryBySink.clear();
                    streamingPollers.clear();
                    dataSetPollers.clear();
                    _messagesFromScheduler.reset();
                    _messagesToScheduler.reset();
                    schedulerUniqueName.clear();
                    schedulerThread.join();
                }

                if (aboutToFinish) {
                    finished = true;
                    continue;
                }

                if (pendingFlowGraph.has_value()) {
                    gr::graph::forEachBlock<gr::block::Category::NormalBlock>(*pendingFlowGraph.value(), [&signalEntryBySink](const auto& block) {
                        const std::string_view typeName = block->typeName();
                        if (typeName.starts_with("opendigitizer::DataSink<gr::DataSet<") || typeName.starts_with("opendigitizer::DataSetSink<")) {
                            SignalEntry& entry = signalEntryBySink[std::string(block->uniqueName())];
                            entry.type         = SignalType::DataSet;
                            entry.name         = detail::getSetting<std::pmr::string>(block, "signal_name").value_or("");
                            entry.sampleRate   = detail::getSetting<float>(block, "sample_rate");
                        } else if (typeName.starts_with("opendigitizer::DataSink<")) {
                            SignalEntry& entry = signalEntryBySink[std::string(block->uniqueName())];
                            entry.type         = SignalType::Plain;
                            entry.name         = detail::getSetting<std::pmr::string>(block, "signal_name").value_or("");
                            entry.quantity     = detail::getSetting<std::pmr::string>(block, "signal_quantity").value_or("");
                            entry.unit         = detail::getSetting<std::pmr::string>(block, "signal_unit").value_or("");
                            entry.sampleRate   = detail::getSetting<float>(block, "sample_rate");
                            entry.signalMin    = detail::getSetting<float>(block, "signal_min");
                            entry.signalMax    = detail::getSetting<float>(block, "signal_max");
                        } else if (typeName.starts_with("gr::basic::DataSink") || typeName.starts_with("gr::basic::DataSetSink")) {
                            std::println(std::cerr, "Block '{}' ({}) is not published as a signal, use opendigitizer::DataSink instead", block->uniqueName(), typeName);
                        }
                    });
                    if (_updateSignalEntriesCallback) {
                        auto entries = signalEntryBySink | std::views::values;
                        _updateSignalEntriesCallback(std::vector(entries.begin(), entries.end()));
                    }

                    _scheduler = std::make_unique<scheduler::Simple<scheduler::ExecutionPolicy::singleThreadedBlocking>>();
                    _scheduler->attachBlockRegistry(*_registry);

                    std::ignore            = _scheduler->exchange(std::move(*pendingFlowGraph.value()));
                    _messagesToScheduler   = std::make_unique<MsgPortOut>();
                    _messagesFromScheduler = std::make_unique<MsgPortIn>();
                    std::ignore            = _messagesToScheduler->connect(_scheduler->msgIn);
                    std::ignore            = _scheduler->msgOut.connect(*_messagesFromScheduler);
                    schedulerUniqueName    = _scheduler->unique_name;
                    emit<Subscribe>(*_messagesToScheduler, {}, {.endpoint = block::property::kLifeCycleState, .serviceName = schedulerUniqueName, .clientRequestID = "GnuRadioWorker"});
                    emit<Subscribe>(*_messagesToScheduler, {}, {.endpoint = block::property::kSetting, .clientRequestID = "GnuRadioWorker"});
                    // the settings subscription may come up only after signal metadata has propagated; one Get per sink, queued behind the Subscribe
                    for (auto& sinkBlockName : signalEntryBySink | std::views::keys) {
                        emit<Get>(*_messagesToScheduler, {}, {.endpoint = block::property::kSetting, .serviceName = sinkBlockName});
                    }
                    // attach pollers before the graph runs, or initial samples are lost
                    std::ignore = handleSubscriptions(streamingPollers, dataSetPollers, signalEntryBySink);

                    {
                        std::lock_guard lg{_graphChangeMutex};
                        schedulerThread = std::jthread([scheduler = _scheduler.get()] {
                            if (auto schedulerResult = scheduler->runAndWait(); !schedulerResult) {
                                std::println(std::cerr, "Scheduler stopped with error: {}", schedulerResult.error().message);
                            }
                        });
                    }
                }

                const auto nextUpdate = update + rate;
                const auto now        = std::chrono::system_clock::now();
                if (now < nextUpdate) {
                    std::this_thread::sleep_for(nextUpdate - now);
                }
                update = nextUpdate;
            }
        });
    }

    bool handleSubscriptions(std::map<PollerKey, StreamingPollerEntry>& streamingPollers, std::map<PollerKey, DataSetPollerEntry>& dataSetPollers, const std::map<std::string, SignalEntry>& signalEntryBySink) {
        for (auto& entry : streamingPollers | std::views::values) {
            entry.inUse = false;
        }
        for (auto& entry : dataSetPollers | std::views::values) {
            entry.inUse = false;
        }
        bool pollersFinished = true;
        for (const auto& subscription : super_t::activeSubscriptions()) {
            const auto filterIn = opencmw::query::deserialise<TimeDomainContext>(subscription.params());
            for (std::string_view signalName : filterIn.channelNameFilter | std::ranges::views::split(',') | std::ranges::views::transform([](const auto&& r) { return std::string_view{&*r.begin(), static_cast<std::size_t>(std::ranges::distance(r))}; })) {
                try {
                    const auto acquisitionMode = detail::convertToEnum<AcquisitionMode>(filterIn.acquisitionModeFilter);
                    if (acquisitionMode == AcquisitionMode::Continuous) {
                        if (!handleStreamingSubscription(streamingPollers, signalEntryBySink, filterIn, signalName)) {
                            pollersFinished = false;
                        }
                    } else {
                        if (!handleDataSetSubscription(dataSetPollers, filterIn, acquisitionMode, signalName)) {
                            pollersFinished = false;
                        }
                    }
                } catch (const std::exception& e) { // the poller of this signal is then released, so the sink does not wait for it
                    std::println(std::cerr, "Could not handle signal '{}' of subscription {}: {}", signalName, subscription.toZmqTopic(), e.what());
                }
            }
        }
        std::erase_if(streamingPollers, [](const auto& item) { return !item.second.inUse; });
        std::erase_if(dataSetPollers, [](const auto& item) { return !item.second.inUse; });
        return pollersFinished;
    }

    auto getStreamingPoller(std::map<PollerKey, StreamingPollerEntry>& pollers, const TimeDomainContext& context, std::string_view signalName) {
        const auto key = PollerKey{.mode = AcquisitionMode::Continuous, .channelNameFilter = context.channelNameFilter, .signalName = std::string(signalName)};

        auto pollerIt = pollers.find(key);
        if (pollerIt == pollers.end()) {
            const auto query = opendigitizer::DataSinkQuery::signalName(signalName);
            pollerIt         = pollers.emplace(key, opendigitizer::globalDataSinkRegistry().getPoller<StreamingPollerEntry::SampleType>(query)).first;
        }
        return pollerIt;
    }

    bool handleStreamingSubscription(std::map<PollerKey, StreamingPollerEntry>& pollers, const std::map<std::string, SignalEntry>& signalEntryBySink, const TimeDomainContext& context, std::string_view signalName) {
        auto pollerIt = getStreamingPoller(pollers, context, signalName);
        if (pollerIt == pollers.end()) { // flushing, do not create new pollers
            return true;
        }

        auto& pollerEntry = pollerIt->second;
        if (const auto* entry = detail::findSignalEntryByName(signalEntryBySink, signalName, SignalType::Plain)) {
            pollerEntry.populateFromSignalEntry(*entry);
        }

        if (pollerEntry.poller == nullptr) {
            pollerEntry.inUse = true;
            return true;
        }
        Acquisition reply;

        auto processData = [&reply, signalName, &pollerEntry](std::span<const PollerSample<StreamingPollerEntry::SampleType>> data, std::span<const gr::Tag> tags) {
            std::vector<std::string> errors = pollerEntry.populateFromTags(tags);
            pollerEntry.updateTimestamp(reply, tags, data.size());
            pollerEntry.timingEventState.updateFromTags(tags);
            reply.channelNames      = {pollerEntry.signalName.value_or(std::string(signalName))};
            reply.channelUnits      = {pollerEntry.signalUnit.value_or("N/A")};
            reply.channelQuantities = {pollerEntry.signalQuantity.value_or("N/A")};
            reply.channelRangeMin   = {pollerEntry.signalMin ? static_cast<float>(*pollerEntry.signalMin) : std::numeric_limits<float>::lowest()};
            reply.channelRangeMax   = {pollerEntry.signalMax ? static_cast<float>(*pollerEntry.signalMax) : std::numeric_limits<float>::max()};
            pollerEntry.timingEventState.applyToReply(reply);

            const auto nSamples = static_cast<uint32_t>(data.size());
            reply.channelValues = opencmw::MultiArray<float, 2>(data | std::views::transform([](const auto& sample) { return static_cast<float>(sample.value); }) | std::ranges::to<std::vector>(), std::array<uint32_t, 2>{1U, nSamples});
            reply.channelErrors = opencmw::MultiArray<float, 2>(data | std::views::transform([](const auto& sample) { return static_cast<float>(sample.uncertainty); }) | std::ranges::to<std::vector>(), std::array<uint32_t, 2>{1U, nSamples});
            reply.channelTimeSinceRefTrigger.resize(nSamples);
            if (pollerEntry.sampleRate.has_value() && std::isfinite(*pollerEntry.sampleRate) && *pollerEntry.sampleRate > 0.f) {
                const float ts = 1.f / *pollerEntry.sampleRate;
                for (uint32_t i = 0; i < nSamples; ++i) {
                    reply.channelTimeSinceRefTrigger[i] = static_cast<float>(i) * ts;
                }
            } else {
                reply.channelTimeSinceRefTrigger.assign(nSamples, 0.f);
                errors.push_back(std::format("Missing or invalid sample_rate metadata for signal '{}'", signalName));
            }

            reply.triggerIndices.reserve(tags.size());
            reply.triggerEventNames.reserve(tags.size());
            reply.triggerTimestamps.reserve(tags.size());
            reply.triggerOffsets.reserve(tags.size());
            reply.triggerYamlPropertyMaps.reserve(tags.size());
            for (auto& [idx, tagMap] : tags) {
                reply.triggerIndices.push_back(cast_to_signed(idx));
                reply.triggerEventNames.push_back(tagMap.contains(gr::tag::kTriggerName) ? std::string(tagMap.find_value(gr::tag::kTriggerName).value_or(gr::pmt::Value{}).value_or(std::string_view{})) : ""s);
                reply.triggerTimestamps.push_back(tagMap.contains(gr::tag::kTriggerTime) ? static_cast<int64_t>(tagMap.find_value(gr::tag::kTriggerTime).value_or(gr::pmt::Value{}).value_or(std::uint64_t{0})) : 0LL);
                reply.triggerOffsets.push_back(tagMap.contains(gr::tag::kTriggerOffset) ? tagMap.find_value(gr::tag::kTriggerOffset).value_or(gr::pmt::Value{}).value_or(0.f) : 0.0f);
                reply.triggerYamlPropertyMaps.push_back(pmt::yaml::serialize(tagMap));
            }

            reply.triggerIndices.shrink_to_fit();
            reply.triggerEventNames.shrink_to_fit();
            reply.triggerTimestamps.shrink_to_fit();
            reply.triggerOffsets.shrink_to_fit();
            reply.triggerYamlPropertyMaps.shrink_to_fit();
            if (!errors.empty()) {
                reply.acqErrors = std::move(errors);
            }
        };

        const auto wasFinished = pollerEntry.poller->finished.load();
        while (pollerEntry.poller->process(processData)) {
            super_t::notify(context, reply);
            if (!wasFinished) {
                break;
            }
            reply = {};
        }
        pollerEntry.inUse = true;
        return wasFinished;
    }

    auto getDataSetPoller(std::map<PollerKey, DataSetPollerEntry>& pollers, const TimeDomainContext& context, AcquisitionMode mode, std::string_view signalName) {
        const PollerKey key{
            .mode              = mode,
            .channelNameFilter = context.channelNameFilter,
            .signalName        = std::string(signalName),
            .triggerNameFilter = context.triggerNameFilter,
            .preSamples        = static_cast<std::size_t>(context.preSamples),
            .postSamples       = static_cast<std::size_t>(context.postSamples),
            .maximumWindowSize = static_cast<std::size_t>(context.maximumWindowSize),
            .snapshotDelay     = std::chrono::nanoseconds(context.snapshotDelay),
        };
        auto pollerIt = pollers.find(key);
        if (pollerIt == pollers.end()) {
            std::vector<std::string> errors;
            const auto               triggerFilter = trigger::BasicTriggerNameCtxMatcher::compile(context.triggerNameFilter);
            if (!triggerFilter) {
                errors.push_back(std::format("triggerNameFilter of '{}': {}", signalName, triggerFilter.error().message));
            }
            const auto isValidCaptureSize = [](std::int32_t size) { return size >= 0 && std::cmp_less_equal(size, opendigitizer::kMaximumCaptureSamples); };
            if (!isValidCaptureSize(context.preSamples) || !isValidCaptureSize(context.postSamples) || !isValidCaptureSize(context.maximumWindowSize)) {
                errors.push_back(std::format("preSamples {}, postSamples {} and maximumWindowSize {} of '{}' must be in [0, {}]", //
                    context.preSamples, context.postSamples, context.maximumWindowSize, signalName, opendigitizer::kMaximumCaptureSamples));
            }
            if (!errors.empty()) [[unlikely]] {
                Acquisition reply;
                reply.acqErrors = std::move(errors);
                super_t::notify(context, reply);
                return pollers.emplace(key, DataSetPollerEntry{}).first; // the entry has no poller, so the client gets the errors once
            }

            using SampleType    = DataSetPollerEntry::SampleType;
            auto&      registry = opendigitizer::globalDataSinkRegistry();
            const auto query    = opendigitizer::DataSinkQuery::signalName(signalName);
            const auto capture  = [&registry, &query, &triggerFilter](opendigitizer::CaptureMode captureMode, opendigitizer::PollerConfig config) {
                detail::Matcher matcher{.filter = *triggerFilter, .matchesRepeatedStart = captureMode == opendigitizer::CaptureMode::FullCycle};
                return DataSetPollerEntry{.capturePoller = registry.getPoller<SampleType>(query, captureMode, std::move(matcher), config)};
            };

            // TODO: one poller for the encompassing pre/post/window range of triggered/multiplexed subscriptions, sending each subscriber its snippet
            DataSetPollerEntry entry;
            switch (mode) {
            case AcquisitionMode::Triggered: entry = capture(opendigitizer::CaptureMode::Trigger, {.preSamples = key.preSamples, .postSamples = key.postSamples}); break;
            case AcquisitionMode::Snapshot: entry = capture(opendigitizer::CaptureMode::Snapshot, {.delay = key.snapshotDelay}); break;
            case AcquisitionMode::Multiplexed: entry = capture(opendigitizer::CaptureMode::Multiplexed, {.maximumWindowSize = key.maximumWindowSize}); break;
            case AcquisitionMode::FullCycle: entry = capture(opendigitizer::CaptureMode::FullCycle, {}); break;
            case AcquisitionMode::PostMortem: entry = capture(opendigitizer::CaptureMode::PostMortem, {.preSamples = key.preSamples}); break;
            case AcquisitionMode::DataSet: entry.dataSetPoller = registry.getPoller<gr::DataSet<SampleType>>(query); break;
            case AcquisitionMode::Continuous: break;
            }
            pollerIt = pollers.emplace(key, std::move(entry)).first;
        }
        return pollerIt;
    }

    std::vector<std::string> parseSignalNameList(std::string_view input) {
        namespace views = std::ranges::views;

        auto isNotSpace = [](char ch) { return !std::isspace(static_cast<unsigned char>(ch)); };

        std::vector<std::string> result;
        for (auto subRange : input | views::split(',')) {
            std::string str(subRange.begin(), subRange.end());

            auto lead = std::ranges::find_if(str, isNotSpace);
            if (lead == str.end()) {
                continue;
            }
            auto trailRev = std::ranges::find_if(str | views::reverse, isNotSpace);
            result.emplace_back(lead, trailRev.base());
        }
        return result;
    }

    bool handleDataSetSubscription(std::map<PollerKey, DataSetPollerEntry>& pollers, const TimeDomainContext& context, AcquisitionMode mode, std::string_view signalNameView) {
        const std::string signalName(signalNameView);
        auto              pollerIt = getDataSetPoller(pollers, context, mode, signalName);
        if (pollerIt == pollers.end()) { // flushing, do not create new pollers
            return true;
        }

        auto& pollerEntry = pollerIt->second;

        if (pollerEntry.capturePoller == nullptr && pollerEntry.dataSetPoller == nullptr) {
            pollerEntry.inUse = true;
            return true;
        }
        Acquisition reply;
        auto        processData = [&reply, &signalName, mode]<typename TValue>(std::span<const gr::DataSet<TValue>> dataSets) {
            const auto& dataSet = dataSets[0];

            if (!dataSet.timing_events.empty()) {
                const auto [triggerName, triggerTime] = detail::findTrigger(dataSet.timing_events[0]);
                reply.refTriggerName                  = triggerName;
                reply.refTriggerStamp                 = static_cast<std::int64_t>(triggerTime);
            }

            const std::size_t nSignals = static_cast<uint32_t>(dataSet.size());
            const std::size_t nSamples = static_cast<uint32_t>(dataSet.axisValues(0).size());

            reply.channelNames.clear();
            reply.channelNames.reserve(nSignals);
            reply.channelQuantities.clear();
            reply.channelQuantities.reserve(nSignals);
            reply.channelUnits.clear();
            reply.channelUnits.reserve(nSignals);
            reply.channelRangeMin.clear();
            reply.channelRangeMin.reserve(nSignals);
            reply.channelRangeMax.clear();
            reply.channelRangeMax.reserve(nSignals);
            reply.status.clear();
            reply.status.reserve(nSignals);
            reply.temperature.clear();
            reply.temperature.reserve(nSignals);

            for (std::size_t i = 0; i < nSignals; i++) {
                reply.channelNames.push_back(std::string(dataSet.signalName(i)));
                reply.channelQuantities.push_back(std::string(dataSet.signalQuantity(i)));
                reply.channelUnits.push_back(std::string(dataSet.signalUnit(i)));

                const auto& range = dataSet.signalRange(i);
                reply.channelRangeMin.push_back(static_cast<float>(gr::value(range.min)));
                reply.channelRangeMax.push_back(static_cast<float>(gr::value(range.max)));
            }
            // MultiArray layout: <values_signal_1><values_signal_2><values_signal_3>
            std::vector<float> values;
            std::vector<float> errors;
            values.reserve(nSignals * nSamples);
            errors.reserve(nSignals * nSamples);
            for (uint32_t i = 0; i < nSignals; ++i) {
                for (const TValue& sample : dataSet.signalValues(i)) {
                    values.push_back(static_cast<float>(gr::value(sample)));
                    errors.push_back(static_cast<float>(gr::uncertainty(sample)));
                }
            }
            reply.channelValues = opencmw::MultiArray<float, 2>(std::move(values), std::array<uint32_t, 2>{static_cast<uint32_t>(nSignals), static_cast<uint32_t>(nSamples)});
            reply.channelErrors = opencmw::MultiArray<float, 2>(std::move(errors), std::array<uint32_t, 2>{static_cast<uint32_t>(nSignals), static_cast<uint32_t>(nSamples)});

            reply.channelTimeSinceRefTrigger = dataSet.axis_values[0] | std::views::transform([](const TValue& time) { return static_cast<float>(gr::value(time)); }) | std::ranges::to<std::vector>();

            const std::string_view endReason            = opendigitizer::detail::endReason(dataSet);
            const bool             endedByEvent         = endReason == "stop" || endReason == "restart";
            const bool             endedAtRequestedSize = endReason == "maximum_window_size" && mode == AcquisitionMode::Multiplexed;
            if (!endReason.empty() && !endedByEvent && !endedAtRequestedSize) {
                reply.acqErrors = std::vector{std::format("capture of '{}' is incomplete: {}", signalName, endReason)};
            }

            // TODO: only timing_events[0] is copied
            if (!dataSet.timing_events.empty()) {
                const auto& tags = dataSet.timing_events[0];
                reply.triggerIndices.reserve(tags.size());
                reply.triggerEventNames.reserve(tags.size());
                reply.triggerTimestamps.reserve(tags.size());
                reply.triggerOffsets.reserve(tags.size());
                reply.triggerYamlPropertyMaps.reserve(tags.size());
                for (auto& [idx, tagMap] : tags) {
                    reply.triggerIndices.push_back(static_cast<int64_t>(idx));
                    reply.triggerEventNames.push_back("");
                    reply.triggerTimestamps.push_back(0LL);
                    reply.triggerOffsets.push_back(0.f);
                    reply.triggerYamlPropertyMaps.push_back(pmt::yaml::serialize(tagMap));
                }
                reply.triggerIndices.shrink_to_fit();
                reply.triggerEventNames.shrink_to_fit();
                reply.triggerTimestamps.shrink_to_fit();
                reply.triggerOffsets.shrink_to_fit();
                reply.triggerYamlPropertyMaps.shrink_to_fit();
            }
        };

        const auto drain = [this, &processData, &reply, &context](auto& poller) {
            const auto wasFinished = poller->finished.load();
            while (poller->process(processData, 1)) {
                super_t::notify(context, reply);
                reply = {};
            }
            return wasFinished;
        };
        const bool finished = pollerEntry.capturePoller ? drain(pollerEntry.capturePoller) : drain(pollerEntry.dataSetPoller);
        pollerEntry.inUse   = true;
        return finished;
    }
};

} // namespace opendigitizer::gnuradio

#endif // OPENDIGITIZER_SERVICE_GNURADIOACQUISITIONWORKER_H
