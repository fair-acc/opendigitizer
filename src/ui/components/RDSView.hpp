#ifndef OPENDIGITIZER_UI_COMPONENTS_RDSVIEW_HPP
#define OPENDIGITIZER_UI_COMPONENTS_RDSVIEW_HPP

#include "../blocks/ToolbarBlock.hpp"
#include "../charts/Chart.hpp"
#include "../charts/SinkRegistry.hpp"
#include "StyledWidgets.hpp"
#include "TouchScroll.hpp"

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/digital/RDSDecoder.hpp>

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include <imgui.h>
#include <implot.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gr::od::charts {

struct RDSView : gr::Block<RDSView, gr::Drawable<gr::UICategory::Content, "ImGui">> {
    using Description = gr::Doc<R""(@brief Radio Data System (RDS) panel with the current programme, recent tracks, station tuning, broadcast details and decoder quality.

Its signal is a TagSink after an RDSDecoder.
To tune from this panel, set `tune_targets` to "Tuner:station_frequency" and feed the tuned frequency back through the TunerView's `station_targets`, e.g. "RDSPanel:station_frequency".)"">;

    using RDSDecoder = gr::digital::RDSDecoder;
    template<typename T, gr::meta::fixed_string description = "", typename... Arguments>
    using A = gr::Annotated<T, description, Arguments...>;

    static constexpr std::array<std::string_view, 32UZ> kProgrammeTypeNames{"No programme type", "News", "Current affairs", "Information", "Sport", "Education", "Drama", "Culture", "Science", "Varied", "Pop music", "Rock music", "Easy listening", "Light classical", "Serious classical", "Other music", "Weather", "Finance", "Children's programmes", "Social affairs", "Religion", "Phone-in", "Travel", "Leisure", "Jazz music", "Country music", "National music", "Oldies music", "Folk music", "Documentary", "Alarm test", "Alarm"};
    static constexpr ImPlotFlags                        kPlotFlags           = ImPlotFlags_CanvasOnly | ImPlotFlags_NoInputs | ImPlotFlags_NoFrame;
    static constexpr std::size_t                        kGroupTypes          = 16UZ;
    static constexpr const char*                        kStationIcon         = "\u{f519}";
    static constexpr double                             kBitRateInterval     = 1.0;
    static constexpr double                             kRetuneSettleSeconds = 1.0;
    static constexpr std::string_view                   kSeparator           = " · ";
    static constexpr std::string_view                   kMissingShown        = "·";
    static constexpr std::string_view                   kNoName              = "--------";
    static constexpr double                             kSameStationWithin   = 50'000.0;
    static constexpr SignalKind                         kSupportedSignals    = SignalKind::Events;

    struct TrafficEntry {
        double                     utcSeconds{};
        RDSDecoder::TrafficMessage message;
    };

    struct EarlierItem {
        double      utcSeconds{};
        std::string title;
        std::string artist;
    };

    struct QualitySample {
        double utcSeconds{};
        float  errorFreePercent{};
    };

    struct GroupCounts {
        std::array<std::uint32_t, 2UZ * kGroupTypes> byVersion{};
        std::uint64_t                                total = 0U;
        std::uint64_t                                peak  = 0U;
    };

    struct Reception {
        static constexpr std::size_t kMaxEarlier         = 50UZ;
        static constexpr std::size_t kMaxTrafficMessages = 100UZ;
        static constexpr std::size_t kMaxQualitySamples  = 60UZ;

        RDSDecoder::Station          station;
        bool                         synchronised         = false;
        double                       lastUpdateUtcSeconds = 0.0;
        double                       nowPlayingUtcSeconds = 0.0;
        double                       clockUtcSeconds      = 0.0;
        std::vector<EarlierItem>     earlier;
        std::deque<TrafficEntry>     trafficMessages;
        std::deque<QualitySample>    quality;
        GroupCounts                  groupCounts;
        std::vector<std::uint32_t>   decoderBlockCounts;
        std::array<std::uint32_t, 3> blockCounts{};

        [[nodiscard]] bool add(double utcSeconds, const gr::property_map& tag) {
            if (tag.contains(RDSDecoder::kTrafficEventKey)) {
                addTrafficMessage(utcSeconds, tag);
            } else if (tag.contains(RDSDecoder::kProgrammeIdentificationKey)) {
                addStation(utcSeconds, tag);
                return true;
            } else if (tag.contains(RDSDecoder::kSynchronisedKey)) {
                synchronised = tag.value_or<bool>(RDSDecoder::kSynchronisedKey, false);
            }
            return false;
        }

        void addStation(double utcSeconds, const gr::property_map& tag) {
            RDSDecoder::Station next = stationOf(tag);
            if (station.programmeIdentification != 0U && next.programmeIdentification != station.programmeIdentification) {
                forgetStation();
            }
            synchronised = tag.value_or<bool>(RDSDecoder::kSynchronisedKey, true);
            if (itemChanged(next)) {
                rememberNowPlaying();
                nowPlayingUtcSeconds = utcSeconds;
            }
            if (next.clockTime && next.clockTime != station.clockTime) {
                clockUtcSeconds = utcSeconds;
            }
            station     = std::move(next);
            groupCounts = groupCountsOf(tag);
            addQualitySample(utcSeconds, listOf<std::uint32_t>(tag, RDSDecoder::kBlockCountsKey));
            lastUpdateUtcSeconds = utcSeconds;
        }

        [[nodiscard]] bool itemChanged(const RDSDecoder::Station& next) const {
            if (!station.itemTitle.empty()) {
                const bool artistChanged = !station.itemArtist.empty() && !next.itemArtist.empty() && station.itemArtist != next.itemArtist;
                return station.itemTitle != next.itemTitle || artistChanged;
            }
            if (station.radioText.empty()) {
                return !next.radioText.empty() || !next.itemTitle.empty();
            }
            return station.radioText != next.radioText && !sameTextFilling(station.radioText, next.radioText);
        }

        void rememberNowPlaying() {
            EarlierItem previous = earlierItemOf(station, nowPlayingUtcSeconds);
            if (previous.title.empty()) {
                return;
            }
            std::erase_if(earlier, [&previous](const EarlierItem& item) { return item.title == previous.title && item.artist == previous.artist; });
            earlier.push_back(std::move(previous));
            if (earlier.size() > kMaxEarlier) {
                earlier.erase(earlier.begin());
            }
        }

        void forgetStation() {
            rememberNowPlaying();
            station              = {};
            synchronised         = false;
            lastUpdateUtcSeconds = 0.0;
            nowPlayingUtcSeconds = 0.0;
            clockUtcSeconds      = 0.0;
            quality.clear();
            groupCounts = {};
            decoderBlockCounts.clear();
            blockCounts.fill(0U);
        }

        [[nodiscard]] static GroupCounts groupCountsOf(const gr::property_map& tag) {
            const auto  counts = tag.value_or<gr::Tensor<std::uint32_t>>(RDSDecoder::kGroupCountsKey, {});
            GroupCounts groups;
            const auto  size = std::min(counts.size(), groups.byVersion.size());
            for (std::size_t code = 0UZ; code < size; code += 2UZ) {
                const auto group                      = code / 2UZ;
                const auto a                          = counts[code];
                const auto b                          = code + 1UZ < size ? counts[code + 1UZ] : 0U;
                groups.byVersion[group]               = a;
                groups.byVersion[kGroupTypes + group] = b;
                const auto sum                        = std::uint64_t{a} + b;
                groups.total += sum;
                groups.peak = std::max(groups.peak, sum);
            }
            return groups;
        }

        void addQualitySample(double utcSeconds, std::vector<std::uint32_t> counts) {
            // RDSDecoder's block counters span stations, so only differences within this station count.
            const auto previous = std::exchange(decoderBlockCounts, std::move(counts));
            if (decoderBlockCounts.size() != blockCounts.size() || previous.size() != blockCounts.size()) {
                return;
            }
            std::array<std::uint32_t, 3> delta{};
            for (std::size_t i = 0; i < delta.size(); ++i) {
                if (decoderBlockCounts[i] < previous[i]) {
                    return;
                }
                delta[i] = decoderBlockCounts[i] - previous[i];
            }
            const auto total = std::accumulate(delta.begin(), delta.end(), 0U);
            if (total == 0U) {
                return;
            }
            for (auto [count, increase] : std::views::zip(blockCounts, delta)) {
                count += increase;
            }
            quality.push_back({.utcSeconds = utcSeconds, .errorFreePercent = 100.f * static_cast<float>(delta[0]) / static_cast<float>(total)});
            if (quality.size() > kMaxQualitySamples) {
                quality.pop_front();
            }
        }

        void addTrafficMessage(double utcSeconds, const gr::property_map& tag) {
            trafficMessages.push_back({
                .utcSeconds = utcSeconds,
                .message =
                    {
                        .event     = tag.value_or<std::uint16_t>(RDSDecoder::kTrafficEventKey, 0U),
                        .location  = tag.value_or<std::uint16_t>(RDSDecoder::kTrafficLocationKey, 0U),
                        .extent    = tag.value_or<std::uint8_t>(RDSDecoder::kTrafficExtentKey, 0U),
                        .direction = tag.value_or<bool>(RDSDecoder::kTrafficDirectionKey, false),
                        .duration  = knownOf<std::uint8_t>(tag, RDSDecoder::kTrafficDurationKey),
                    },
            });
            if (trafficMessages.size() > kMaxTrafficMessages) {
                trafficMessages.pop_front();
            }
        }

        [[nodiscard]] static EarlierItem earlierItemOf(const RDSDecoder::Station& station, double utcSeconds) {
            if (!station.itemTitle.empty()) {
                return {.utcSeconds = utcSeconds, .title = station.itemTitle, .artist = station.itemArtist};
            }
            return {.utcSeconds = utcSeconds, .title = station.radioText, .artist = {}};
        }

        [[nodiscard]] static RDSDecoder::Station stationOf(const gr::property_map& tag) {
            return {
                .programmeIdentification = tag.value_or<std::uint16_t>(RDSDecoder::kProgrammeIdentificationKey, 0U),
                .programmeType           = tag.value_or<std::uint8_t>(RDSDecoder::kProgrammeTypeKey, 0U),
                .programmeServiceName    = textOf(tag, RDSDecoder::kProgrammeServiceNameKey),
                .radioText               = textOf(tag, RDSDecoder::kRadioTextKey),
                .trafficProgramme        = tag.value_or<bool>(RDSDecoder::kTrafficProgrammeKey, false),
                .trafficAnnouncement     = knownOf<bool>(tag, RDSDecoder::kTrafficAnnouncementKey),
                .music                   = knownOf<bool>(tag, RDSDecoder::kMusicKey),
                .clockTime               = knownOf<std::int64_t>(tag, RDSDecoder::kClockTimeKey),
                .localTimeOffset         = tag.value_or<std::int32_t>(RDSDecoder::kLocalTimeOffsetKey, 0),
                .programmeTypeName       = textOf(tag, RDSDecoder::kProgrammeTypeNameKey),
                .stereo                  = knownOf<bool>(tag, RDSDecoder::kStereoKey),
                .dynamicProgrammeType    = knownOf<bool>(tag, RDSDecoder::kDynamicProgrammeTypeKey),
                .extendedCountryCode     = tag.value_or<std::uint8_t>(RDSDecoder::kExtendedCountryCodeKey, 0U),
                .alternativeFrequencies  = listOf<float>(tag, RDSDecoder::kAlternativeFrequenciesKey),
                .itemArtist              = textOf(tag, RDSDecoder::kItemArtistKey),
                .itemTitle               = textOf(tag, RDSDecoder::kItemTitleKey),
                .otherNetworks           = otherNetworksOf(tag),
            };
        }

        [[nodiscard]] static std::string textOf(const gr::property_map& map, std::string_view key) { return std::string(map.value_or<std::string_view>(key, "")); }

        template<typename T>
        [[nodiscard]] static std::optional<T> knownOf(const gr::property_map& map, std::string_view key) {
            return map.contains(key) ? std::optional(map.value_or<T>(key, T{})) : std::nullopt;
        }

        template<typename T>
        [[nodiscard]] static std::vector<T> listOf(const gr::property_map& map, std::string_view key) {
            const auto values = map.value_or<gr::Tensor<T>>(key, gr::Tensor<T>{});
            return {values.begin(), values.end()};
        }

        [[nodiscard]] static std::map<std::uint16_t, RDSDecoder::OtherNetwork> otherNetworksOf(const gr::property_map& tag) {
            std::map<std::uint16_t, RDSDecoder::OtherNetwork> networks;
            const auto                                        entries = tag.value_or<gr::property_map>(RDSDecoder::kOtherNetworksKey, gr::property_map{});
            for (const auto& [key, value] : entries) {
                const std::string_view code{key};
                std::uint16_t          programmeIdentification = 0U;
                if (std::from_chars(code.data(), code.data() + code.size(), programmeIdentification, 16).ec != std::errc{}) {
                    continue;
                }
                const gr::Value entry = value;
                const auto      view  = entry.get_if<gr::property_map>();
                if (!view) {
                    continue;
                }
                const gr::property_map network    = view->owned();
                networks[programmeIdentification] = {
                    .programmeServiceName   = textOf(network, RDSDecoder::kProgrammeServiceNameKey),
                    .alternativeFrequencies = listOf<float>(network, RDSDecoder::kAlternativeFrequenciesKey),
                    .trafficProgramme       = network.value_or<bool>(RDSDecoder::kTrafficProgrammeKey, false),
                    .trafficAnnouncement    = knownOf<bool>(network, RDSDecoder::kTrafficAnnouncementKey),
                    .programmeType          = knownOf<std::uint8_t>(network, RDSDecoder::kProgrammeTypeKey),
                };
            }
            return networks;
        }

        [[nodiscard]] static bool sameTextFilling(std::string_view earlier, std::string_view later) {
            constexpr char kMissing = RDSDecoder::kMissingCharacter;
            if (earlier.empty() || later.empty()) {
                return false;
            }
            const std::size_t common = std::min(earlier.size(), later.size());
            return std::ranges::all_of(std::views::iota(0UZ, common), [&](std::size_t i) { return earlier[i] == later[i] || earlier[i] == kMissing || later[i] == kMissing; });
        }
    };

    struct HeardStation {
        double        lastHeardFrequency{};
        std::uint16_t programmeIdentification{};
        std::string   name;
    };

    A<std::string, "chart name", gr::Visible>                                                                                                          chart_name;
    A<std::string, "chart title">                                                                                                                      chart_title;
    A<std::vector<std::string>, "data sinks", gr::Visible>                                                                                             data_sinks     = {};
    A<gr::Size_t, "history length", gr::Visible, gr::Doc<"earlier songs or radio texts shown, newest first">>                                          history_length = 20U;
    A<std::string, "tune targets", gr::Visible, gr::Doc<"'block:setting' a clicked station's frequency is sent to, e.g. 'Tuner:station_frequency'">>   tune_targets;
    A<double, "station frequency", gr::Unit<"Hz">, gr::Visible, gr::Doc<"station the radio is tuned to, e.g. set by a TunerView's 'station_targets'">> station_frequency = 0.0;

    GR_MAKE_REFLECTABLE(RDSView, chart_name, chart_title, data_sinks, history_length, tune_targets, station_frequency);

    std::shared_ptr<SignalSink>    _eventSink;
    Reception                      _reception;
    double                         _lastTagUtcSeconds = 0.0;
    std::size_t                    _bitsAtRateStart   = 0UZ;
    double                         _rateStartTime     = 0.0;
    std::optional<double>          _bitRate;
    double                         _heardFrequency           = 0.0;
    double                         _acceptTagsFromUtcSeconds = 0.0;
    std::map<double, HeardStation> _heardStations;

    gr::work::Result work(std::size_t = std::numeric_limits<std::size_t>::max(), gr::device::DeviceContext& = gr::device::hostBackend()) noexcept { return {0UZ, 0UZ, gr::work::Status::OK}; }

    void settingsChanged(const gr::property_map& oldSettings, const gr::property_map& /*newSettings*/) {
        const double previous = oldSettings.value_or<double>("station_frequency", station_frequency.value);
        if (station_frequency.value == previous) {
            return;
        }
        const double now = utcNow();
        if (isTuned(_heardFrequency > 0.0 ? _heardFrequency : previous)) {
            _acceptTagsFromUtcSeconds = std::max(_acceptTagsFromUtcSeconds, now);
            return;
        }
        _acceptTagsFromUtcSeconds = now + kRetuneSettleSeconds;
        _heardFrequency           = 0.0;
        _reception.forgetStation();
    }

    [[nodiscard]] std::shared_ptr<SignalSink> eventSink() const {
        for (const auto& source : data_sinks.value) {
            auto sink = SinkRegistry::instance().findSink([&source](const SignalSink& candidate) {
                if (candidate.signalKind() != SignalKind::Events) {
                    return false;
                }
                if (candidate.name() == source) {
                    return true;
                }
                const auto guard = candidate.dataGuard();
                return candidate.signalName() == source;
            });
            if (sink) {
                return sink;
            }
        }
        return {};
    }

    [[nodiscard]] std::size_t readEvents() {
        if (auto sink = eventSink(); sink != _eventSink) {
            _eventSink         = std::move(sink);
            _lastTagUtcSeconds = 0.0;
            _rateStartTime     = 0.0;
            _heardFrequency    = 0.0;
            _reception         = {};
        }
        if (!_eventSink) {
            return 0UZ;
        }
        bool        stationUpdated = false;
        std::size_t bitCount       = 0UZ;
        {
            auto   guard  = _eventSink->dataGuard();
            double newest = _lastTagUtcSeconds;
            for (const auto& [utcSeconds, tag] : _eventSink->events()) {
                if (utcSeconds > _lastTagUtcSeconds) {
                    if (utcSeconds >= _acceptTagsFromUtcSeconds && _reception.add(utcSeconds, tag)) {
                        stationUpdated = true;
                    }
                    newest = std::max(newest, utcSeconds);
                }
            }
            _lastTagUtcSeconds = newest;
            bitCount           = _eventSink->totalSampleCount();
        }
        if (stationUpdated) {
            _heardFrequency = station_frequency.value;
            rememberStation();
        }
        return bitCount;
    }

    gr::work::Status draw(const gr::property_map& config = {}) {
        const auto frame = prepareChartFrame(this->settings(), config);
        updateBitRate(readEvents());

        imw::Child        panel("##rdsPanel", frame.size, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_None);
        imw::Disabled     locked(frame.mode == ChartMode::Layout);
        const auto&       look = LookAndFeel::instance();
        imw::FontWithSize small(look.fontSmall(), look.relativeFontSize(look.fontSmall()));
        const double      now = utcNow();
        drawHeader(now);

        const float   touchHeight = gAppState.compact ? look.chartStyle.tunerTouchSize : 0.f;
        const auto    padding     = ImGui::GetStyle().FramePadding;
        imw::StyleVar framePadding(ImGuiStyleVar_FramePadding, ImVec2(padding.x, std::max(padding.y, (touchHeight - ImGui::GetFontSize()) * .5f)));
        bool          decoderVisible = false;
        if (auto tabs = imw::TabBar("##rdsTabs", ImGuiTabBarFlags_DrawSelectedOverline | ImGuiTabBarFlags_FittingPolicyShrink)) {
            const float footer      = ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
            const float height      = ImGui::GetContentRegionAvail().y - footer;
            const bool  fixedHeader = !gAppState.compact && height >= ImGui::GetFrameHeight();
            if (!fixedHeader && !locked) {
                components::scrollCurrentWindowWithOneFinger();
            }

            const float width = (ImGui::GetContentRegionAvail().x - 3.f * ImGui::GetStyle().ItemInnerSpacing.x) / 4.f;
            const auto  tab   = [&](const char* title, auto drawPage) {
                ImGui::SetNextItemWidth(width);
                if (auto item = imw::TabItem(title, nullptr, ImGuiTabItemFlags_None)) {
                    std::optional<imw::Child> body;
                    if (fixedHeader) {
                        body.emplace("##body", ImVec2(0.f, height), ImGuiChildFlags_None, ImGuiWindowFlags_None);
                        if (!locked) {
                            components::scrollCurrentWindowWithOneFinger();
                        }
                    }
                    drawPage();
                }
            };
            tab("Recent", [&] { drawRecent(now); });
            tab("Stations", [&] { drawStations(); });
            tab("Details", [&] { drawDetails(now); });
            tab("Decoder", [&] {
                decoderVisible = true;
                drawDecoder();
            });
        }
        ImGui::Separator();
        drawStatus(now, decoderVisible);
        return gr::work::Status::OK;
    }

    [[nodiscard]] bool tunerActive() const { return station_frequency.value > 0.0 && !tune_targets.value.empty(); }

    [[nodiscard]] bool isTuned(double frequency) const { return std::abs(frequency - station_frequency.value) < kSameStationWithin; }

    [[nodiscard]] bool isCurrentStation(double frequency, const HeardStation& heard) const {
        const auto pi = _reception.station.programmeIdentification;
        if (pi == 0U) {
            return isTuned(frequency);
        }
        return heard.programmeIdentification == pi && (isTuned(frequency) || isTuned(heard.lastHeardFrequency));
    }

    void tune(double frequency) {
        if (!TouchHandler<>::dragReleased) {
            toolbar::sendToTargets(this->msgOut, tune_targets.value, frequency);
        }
    }

    void rememberStation() {
        const auto pi = _reception.station.programmeIdentification;
        if (!tunerActive() || pi == 0U) {
            return;
        }
        const std::string_view stationName  = trimmed(_reception.station.programmeServiceName);
        const bool             completeName = !stationName.empty() && !stationName.contains(RDSDecoder::kMissingCharacter);
        for (auto& [frequency, heard] : _heardStations) {
            if (isCurrentStation(frequency, heard)) {
                heard.lastHeardFrequency = _heardFrequency;
                if (completeName) {
                    heard.name = stationName;
                }
                return;
            }
        }
        if (!completeName) {
            return;
        }
        std::erase_if(_heardStations, [this](const auto& entry) { return isTuned(entry.first); });
        _heardStations[_heardFrequency] = {.lastHeardFrequency = _heardFrequency, .programmeIdentification = pi, .name = std::string(stationName)};
    }

    [[nodiscard]] static std::string_view programmeTypeName(std::uint8_t programmeType) noexcept { return programmeType < kProgrammeTypeNames.size() ? kProgrammeTypeNames[programmeType] : std::string_view{}; }

    [[nodiscard]] static std::string frequencyList(std::span<const float> frequencies) {
        std::string list;
        for (const float frequency : frequencies) {
            list += std::format("{}{:.1f}", list.empty() ? "" : kSeparator, frequency);
        }
        return list + " MHz";
    }

    [[nodiscard]] static std::string durationText(double seconds) {
        seconds = std::max(0.0, seconds);
        if (seconds < 60.0) {
            return std::format("{:.0f} s", seconds);
        }
        if (seconds < 3600.0) {
            return std::format("{:.0f} min", seconds / 60.0);
        }
        return std::format("{:.0f} h", seconds / 3600.0);
    }

    [[nodiscard]] static std::string ageText(double seconds) { return seconds < 5.0 ? std::string("now") : durationText(seconds) + " ago"; }

    [[nodiscard]] static std::chrono::sys_seconds localClock(std::int64_t clockTime, std::int32_t localTimeOffset, double secondsSinceReceived) {
        using namespace std::chrono;
        return sys_seconds{seconds{clockTime}} + minutes{localTimeOffset} + seconds{static_cast<std::int64_t>(std::max(0.0, secondsSinceReceived))};
    }

    [[nodiscard]] static std::string clockTimeText(std::int64_t clockTime, std::int32_t localTimeOffset, double secondsSinceReceived) { return std::format("{:%H:%M}", localClock(clockTime, localTimeOffset, secondsSinceReceived)); }

    [[nodiscard]] static std::string clockDateText(std::int64_t clockTime, std::int32_t localTimeOffset, double secondsSinceReceived) {
        const std::int32_t offset     = std::abs(localTimeOffset);
        const std::string  zoneMinute = offset % 60 == 0 ? std::string{} : std::format(":{:02}", offset % 60);
        return std::format("{:%Y-%m-%d}{}UTC{}{}{}", localClock(clockTime, localTimeOffset, secondsSinceReceived), kSeparator, localTimeOffset < 0 ? '-' : '+', offset / 60, zoneMinute);
    }

    [[nodiscard]] static std::string shownText(std::string_view value) {
        std::string shown;
        shown.reserve(value.size());
        for (const char character : value) {
            if (character == RDSDecoder::kMissingCharacter) {
                shown += kMissingShown;
            } else {
                shown += character;
            }
        }
        return shown;
    }

    [[nodiscard]] static std::string_view trimmed(std::string_view value) {
        const std::size_t first = value.find_first_not_of(' ');
        return first == std::string_view::npos ? std::string_view{} : value.substr(first, value.find_last_not_of(' ') - first + 1UZ);
    }

    [[nodiscard]] static std::string serviceName(std::string_view value) {
        const auto text = trimmed(value);
        return shownText(text.empty() ? kNoName : text);
    }

    [[nodiscard]] static const char* flagText(std::optional<bool> flag, const char* on, const char* off, const char* unknown = "") {
        if (!flag) {
            return unknown;
        }
        return *flag ? on : off;
    }

    [[nodiscard]] static std::string joined(std::string_view left, std::string_view right) { return std::format("{}{}{}", left, left.empty() || right.empty() ? "" : kSeparator, right); }

    void updateBitRate(std::size_t bitCount) {
        const double now = ImGui::GetTime();
        if (_rateStartTime == 0.0 || bitCount < _bitsAtRateStart) {
            _bitsAtRateStart = bitCount;
            _rateStartTime   = now;
            _bitRate.reset();
            return;
        }
        if (now - _rateStartTime < kBitRateInterval) {
            return;
        }
        _bitRate         = static_cast<double>(bitCount - _bitsAtRateStart) / (now - _rateStartTime);
        _bitsAtRateStart = bitCount;
        _rateStartTime   = now;
    }

    [[nodiscard]] static imw::FontWithSize font(ImFont* face) { return imw::FontWithSize(face, LookAndFeel::instance().relativeFontSize(face, ImGui::GetFont())); }

    [[nodiscard]] static double hertzOf(float megahertz) { return 1e3 * std::round(1e3 * static_cast<double>(megahertz)); }

    [[nodiscard]] bool waiting() const { return _reception.lastUpdateUtcSeconds == 0.0; }

    [[nodiscard]] bool synced() const { return !waiting() && _reception.synchronised && (!_bitRate || *_bitRate > 0.0); }

    [[nodiscard]] std::string blockPercent(std::size_t index) const {
        const auto& counts = _reception.blockCounts;
        const auto  total  = std::accumulate(counts.begin(), counts.end(), std::uint64_t{});
        return total == 0U ? "-" : std::format("{:.1f}%", 100.0 * counts[index] / static_cast<double>(total));
    }

    static bool rightText(const std::string& value) {
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        const float gap   = right - ImGui::GetItemRectMax().x - ImGui::CalcTextSize(value.c_str()).x;
        if (gap < ImGui::GetStyle().ItemSpacing.x) {
            return false;
        }
        ImGui::SameLine(0.f, gap);
        ImGui::TextUnformatted(value.c_str());
        return true;
    }

    void drawHeader(double now) const {
        const auto& look    = LookAndFeel::instance();
        const auto& station = _reception.station;
        {
            const auto icon = font(look.fontIconsSolidLarge);
            ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_TextLink), "%s", kStationIcon);
        }
        ImGui::SameLine();
        {
            const auto heading = font(look.fontBig());
            ImGui::TextUnformatted(waiting() ? "Waiting for RDS" : serviceName(station.programmeServiceName).c_str());
        }
        if (station_frequency.value > 0.0) {
            ImGui::SameLine();
            ImGui::Text("%g MHz", station_frequency.value / 1e6);
        }
        if (waiting()) {
            ImGui::TextUnformatted("No station data yet");
            return;
        }
        if (station.clockTime) {
            const auto   clock = font(look.fontNormal());
            const double age   = now - _reception.clockUtcSeconds;
            if (rightText(clockTimeText(*station.clockTime, station.localTimeOffset, age)) && ImGui::IsItemHovered()) {
                setTooltip("%s", clockDateText(*station.clockTime, station.localTimeOffset, age).c_str());
            }
        }
        const auto subtitle = joined(programmeTypeName(station.programmeType), flagText(station.stereo, "Stereo", "Mono"));
        ImGui::TextUnformatted(subtitle.c_str());

        imw::StyleVar padding(ImGuiStyleVar_CellPadding, ImGui::GetStyle().WindowPadding);
        if (auto programme = imw::Table("##programme", 1, ImGuiTableFlags_PadOuterX, ImVec2{}, 0.f)) {
            ImGui::TableNextColumn();
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(ImGuiCol_CheckMark, look.chartStyle.rdsProgrammeAlpha));
            drawProgramme(now);
        }
    }

    void drawProgramme(double now) const {
        const auto& look    = LookAndFeel::instance();
        const auto& station = _reception.station;
        const bool  track   = !station.itemTitle.empty();
        const bool  lost    = !synced();
        const bool  traffic = station.trafficProgramme && station.trafficAnnouncement.value_or(false);
        const auto& accent  = ImGui::GetStyleColorVec4(ImGuiCol_TextLink);
        const char* label   = track ? "NOW PLAYING" : "RADIOTEXT";
        if (lost) {
            label = track ? "LAST TRACK" : "LAST RADIOTEXT";
        } else if (traffic) {
            label = "TRAFFIC ANNOUNCEMENT";
        }
        ImGui::TextColored(traffic || lost ? look.palette().status.warning : accent, "%s", label);
        if (_reception.nowPlayingUtcSeconds > 0.0) {
            rightText(ageText(now - _reception.nowPlayingUtcSeconds));
        }
        const auto& title = track ? station.itemTitle : station.radioText;
        if (!title.empty()) {
            const auto heading = font(track ? look.fontBigger() : look.fontNormal());
            ImGui::TextWrapped("%s", shownText(title).c_str());
        } else {
            ImGui::TextUnformatted("No RadioText yet");
        }
        if (track && !station.itemArtist.empty()) {
            const auto      artist = font(look.fontNormal());
            imw::StyleColor colour(ImGuiCol_Text, accent);
            ImGui::TextWrapped("%s", shownText(station.itemArtist).c_str());
        }
    }

    void drawRecent(double now) const {
        if (_reception.earlier.empty() || history_length.value == 0U) {
            ImGui::TextUnformatted("No earlier songs or RadioText yet");
            return;
        }
        if (auto table = imw::Table("##recent", 2, ImGuiTableFlags_BordersInnerH, ImVec2{}, 0.f)) {
            ImGui::TableSetupColumn("Title", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Age", ImGuiTableColumnFlags_WidthFixed);
            for (const auto& item : _reception.earlier | std::views::reverse | std::views::take(history_length.value)) {
                ImGui::TableNextColumn();
                {
                    const auto title = font(LookAndFeel::instance().fontNormal());
                    ImGui::TextWrapped("%s", shownText(item.title).c_str());
                }
                if (!item.artist.empty()) {
                    ImGui::TextWrapped("%s", shownText(item.artist).c_str());
                }
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(ageText(now - item.utcSeconds).c_str());
            }
        }
    }

    void drawStations() {
        ImGui::SeparatorText("Heard stations · MHz");
        if (_heardStations.empty()) {
            ImGui::TextWrapped("%s", tunerActive() ? "No stations heard yet" : "Connect a tuner to remember stations");
        } else {
            imw::Disabled disabled(!tunerActive());
            imw::StyleVar align(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.f, .5f));
            for (const auto& [frequency, heard] : _heardStations) {
                const bool current = !waiting() && isCurrentStation(frequency, heard);
                const auto label   = std::format("{:g} · {}{}", frequency / 1e6, heard.name, current ? "  ✓" : "");
                if (selectable(label.c_str(), current, ImGuiSelectableFlags_None, ImVec2(0.f, ImGui::GetFrameHeight()))) {
                    tune(frequency);
                }
            }
        }
        if (waiting()) {
            return;
        }
        ImGui::SeparatorText("Alternative frequencies");
        const auto& frequencies = _reception.station.alternativeFrequencies;
        if (!tunerActive() && !frequencies.empty()) {
            ImGui::TextWrapped("%s", frequencyList(frequencies).c_str());
            return;
        }
        const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        bool        first = true;
        for (const float mhz : frequencies) {
            const double frequency = hertzOf(mhz);
            if (isTuned(frequency)) {
                continue;
            }
            const auto label = std::format("{:.1f} MHz", mhz);
            if (!first && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + imw::calcButtonSize(label.c_str()).x <= right) {
                ImGui::SameLine();
            }
            if (button(label.c_str())) {
                tune(frequency);
            }
            first = false;
        }
        if (first) {
            ImGui::TextUnformatted("No alternative frequencies received");
        }
    }

    void drawDetails(double now) {
        if (waiting()) {
            ImGui::TextWrapped("Waiting for the first decoded RDS group.");
            return;
        }
        const auto& station = _reception.station;
        if (auto table = imw::Table("##details", 2, ImGuiTableFlags_None, ImVec2{}, 0.f)) {
            const auto field = [](const char* label, const std::string& value) {
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", label);
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", value.empty() ? "-" : value.c_str());
            };
            field("Programme ID (PI)", std::format("{:04X}", station.programmeIdentification));
            field("Country code (ECC)", station.extendedCountryCode ? std::format("{:02X}", station.extendedCountryCode) : "-");
            field("Programme type", joined(programmeTypeName(station.programmeType), shownText(station.programmeTypeName)));
            field("Audio", joined(flagText(station.stereo, "Stereo", "Mono"), flagText(station.music, "Music", "Speech")));
            field("Traffic programme (TP)", station.trafficProgramme ? "Yes" : "No");
            field("Announcement (TA)", flagText(station.trafficAnnouncement, station.trafficProgramme ? "Active" : "Other station", "Off"));
            field("RadioText", shownText(station.radioText));
        }

        if (ImGui::CollapsingHeader(std::format("Other networks (EON) · {}###networks", station.otherNetworks.size()).c_str())) {
            drawNetworks();
        }
        if (ImGui::CollapsingHeader(std::format("Traffic messages (TMC) · {}###traffic", _reception.trafficMessages.size()).c_str())) {
            drawTraffic(now);
        }
    }

    void drawNetworks() {
        for (const auto& [pi, network] : _reception.station.otherNetworks) {
            imw::ChangeId          id(pi);
            const auto             label       = serviceName(network.programmeServiceName);
            std::span<const float> frequencies = network.alternativeFrequencies;
            if (tunerActive() && !frequencies.empty()) {
                if (button(std::format("{} · {:.1f} MHz", label, frequencies.front()).c_str())) {
                    tune(hertzOf(frequencies.front()));
                }
                frequencies = frequencies.subspan(1UZ);
            } else {
                ImGui::TextUnformatted(label.c_str());
            }
            ImGui::Text("PI %04X · TP %s · TA %s", static_cast<unsigned>(pi), network.trafficProgramme ? "on" : "off", flagText(network.trafficAnnouncement, "on", "off", "-"));
            if (!frequencies.empty()) {
                ImGui::TextWrapped("%s", frequencyList(frequencies).c_str());
            }
        }
    }

    void drawTraffic(double now) const {
        ImGui::TextUnformatted("Raw codes received this session");
        for (const auto& [utcSeconds, message] : _reception.trafficMessages | std::views::reverse) {
            ImGui::Separator();
            ImGui::TextWrapped("%s", std::format("Event {} · Location {} · {}", message.event, message.location, ageText(now - utcSeconds)).c_str());
            auto details = std::format("{} · Extent {}", message.direction ? "Negative" : "Positive", message.extent);
            if (message.duration) {
                details += std::format(" · Duration code {}", *message.duration);
            }
            ImGui::TextWrapped("%s", details.c_str());
        }
    }

    void drawDecoder() {
        if (waiting()) {
            ImGui::TextWrapped("Waiting for the first decoded RDS group.");
            return;
        }
        if (auto table = imw::Table("##quality", 3, ImGuiTableFlags_None, ImVec2{}, 0.f)) {
            const auto& look   = LookAndFeel::instance();
            const auto& status = look.palette().status;
            const auto  metric = [&](std::size_t index, const char* label, const ImVec4& colour) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(label);
                const auto large = font(look.fontBig());
                ImGui::TextColored(colour, "%s", blockPercent(index).c_str());
            };
            metric(RDSDecoder::kErrorFreeBlocks, "Error-free", status.success);
            metric(RDSDecoder::kCorrectedBlocks, "Corrected", status.warning);
            metric(RDSDecoder::kLostBlocks, "Lost", status.error);
        }
        drawTrend();
        drawGroups();
    }

    void drawTrend() {
        auto& samples = _reception.quality;
        ImGui::TextUnformatted("Error-free blocks");
        if (samples.size() < 2UZ) {
            ImGui::TextUnformatted("Waiting for more samples");
            return;
        }
        rightText(std::format("Last {} samples", samples.size()));
        const auto&  look = LookAndFeel::instance();
        const ImVec2 size(ImGui::GetContentRegionAvail().x, look.chartStyle.rdsGraphHeightLines * ImGui::GetTextLineHeight());
        if (ImPlot::BeginPlot("##trend", size, kPlotFlags)) {
            const double lower  = std::ranges::min(samples, {}, &QualitySample::errorFreePercent).errorFreePercent < 90.f ? 0.0 : 90.0;
            const double margin = .05 * (100.0 - lower);
            ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_NoDecorations, ImPlotAxisFlags_NoTickMarks);
            ImPlot::SetupAxesLimits(0.0, static_cast<double>(samples.size() - 1UZ), lower - margin, 100.0 + margin, ImPlotCond_Always);
            ImPlot::SetupAxisFormat(ImAxis_Y1, "%.0f%%");
            ImPlot::SetupAxisTicks(ImAxis_Y1, lower, 100.0, 3);
            ImPlot::SetNextLineStyle(look.palette().status.success, look.chartStyle.rdsLineWidth);
            const auto point = [](int index, void* data) {
                const auto& history = *static_cast<const std::deque<QualitySample>*>(data);
                return ImPlotPoint(index, static_cast<double>(history[static_cast<std::size_t>(index)].errorFreePercent));
            };
            ImPlot::PlotLineG("##errorFree", point, &samples, static_cast<int>(samples.size()));
            ImPlot::EndPlot();
        }
    }

    void drawGroups() const {
        const auto& groups = _reception.groupCounts;
        ImGui::TextUnformatted("RDS groups");
        rightText(std::format("{} total", groups.total));

        const auto&  look = LookAndFeel::instance();
        const ImVec2 size(ImGui::GetContentRegionAvail().x, look.chartStyle.rdsGroupHeightLines * ImGui::GetTextLineHeight());
        if (!ImPlot::BeginPlot("##groups", size, kPlotFlags & ~ImPlotFlags_NoLegend)) {
            return;
        }
        const double top         = 2.0 * std::max(1.0, std::ceil(static_cast<double>(groups.peak) / 2.0));
        const auto&  style       = ImPlot::GetStyle();
        const float  yLabelWidth = ImGui::CalcTextSize(std::format("{:.0f}", top).c_str()).x;
        const float  plotWidth   = size.x - 2.f * style.PlotPadding.x - style.LabelPadding.x - yLabelWidth;
        const bool   narrow      = plotWidth < kGroupTypes * (ImGui::CalcTextSize("15").x + ImGui::GetStyle().ItemInnerSpacing.x);
        ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_NoGridLines | ImPlotAxisFlags_NoTickMarks, ImPlotAxisFlags_NoTickMarks);
        ImPlot::SetupAxesLimits(-.5, kGroupTypes - .5, 0.0, top, ImPlotCond_Always);
        ImPlot::SetupAxisFormat(ImAxis_Y1, "%.0f");
        ImPlot::SetupAxisTicks(ImAxis_X1, 0.0, kGroupTypes - 1.0, narrow ? 6 : static_cast<int>(kGroupTypes));
        ImPlot::SetupAxisTicks(ImAxis_Y1, 0.0, top, 3);
        ImPlot::SetupLegend(ImPlotLocation_South, ImPlotLegendFlags_Outside | ImPlotLegendFlags_Horizontal | ImPlotLegendFlags_NoButtons | ImPlotLegendFlags_NoMenus);

        const char* versions[]{narrow ? "A" : "Version A", narrow ? "B" : "Version B"};
        const auto& versionA = look.palette().highlights[0];
        const auto& versionB = look.palette().highlights[2];
        ImPlot::PushStyleColor(ImPlotCol_Fill, versionB);
        ImPlot::SetNextFillStyle(versionA);
        ImPlot::PlotBarGroups(versions, groups.byVersion.data(), 2, kGroupTypes, static_cast<double>(look.chartStyle.rdsBarWidth), 0.0, ImPlotBarGroupsFlags_Stacked);
        ImPlot::PopStyleColor();

        const bool dragged = ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen && TouchHandler<>::fingerDragged;
        if (!dragged && ImGui::IsItemHovered()) {
            const auto point = ImPlot::GetPlotMousePos();
            if (ImPlot::GetPlotLimits().Contains(point)) {
                const auto group = std::min(static_cast<std::size_t>(point.x + .5), kGroupTypes - 1UZ);
                setTooltip("%s", groupTooltip(group).c_str());
            }
        }
        ImPlot::EndPlot();
    }

    [[nodiscard]] std::string groupTooltip(std::size_t group) const {
        static constexpr auto kNames = [] {
            struct Names {
                const char* a = "Open data";
                const char* b = "Open data";
            };
            std::array<Names, kGroupTypes> names{};
            names[0]    = {"Station name and frequencies", "Station name"};
            names[1].a  = "Slow labelling codes";
            names[2]    = {"RadioText (64 characters)", "RadioText (32 characters)"};
            names[3].a  = "Application identification";
            names[4].a  = "Clock time and date";
            names[8].a  = "Traffic messages or open data";
            names[10].a = "Programme type name";
            names[14]   = {"Other networks", "Traffic announcement switching"};
            names[15]   = {"Long station name", "Fast switching"};
            return names;
        }();
        const auto& counts = _reception.groupCounts.byVersion;
        return std::format("{0}A  {1} · {2}\n{0}B  {3} · {4}", group, counts[group], kNames[group].a, counts[kGroupTypes + group], kNames[group].b);
    }

    void drawStatus(double now, bool decoderVisible) const {
        const auto& status = LookAndFeel::instance().palette().status;
        const bool  locked = synced();
        {
            imw::StyleColor colour(ImGuiCol_Text, locked ? status.success : status.warning);
            ImGui::BulletText("%s", waiting() ? "Waiting for sync" : locked ? "RDS synced" : "Sync lost");
        }
        if (_bitRate) {
            ImGui::SameLine();
            ImGui::Text("%.0f bit/s", *_bitRate);
        }
        if (!waiting()) {
            if (decoderVisible || !locked || _reception.quality.empty()) {
                rightText("Data " + ageText(now - _reception.lastUpdateUtcSeconds));
            } else {
                rightText(blockPercent(RDSDecoder::kErrorFreeBlocks) + " error-free");
            }
        }
    }

    [[nodiscard]] static double utcNow() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
};

} // namespace gr::od::charts

#endif // OPENDIGITIZER_UI_COMPONENTS_RDSVIEW_HPP
