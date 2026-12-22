#ifndef OPENDIGITIZER_UI_COMPONENTS_RDSVIEW_HPP
#define OPENDIGITIZER_UI_COMPONENTS_RDSVIEW_HPP

#include "../blocks/ToolbarBlock.hpp"
#include "../charts/Chart.hpp"
#include "../charts/SinkRegistry.hpp"
#include "StyledWidgets.hpp"

#include <gnuradio-4.0/Block.hpp>
#include <gnuradio-4.0/digital/RDSDecoder.hpp>

#include "../common/Imw.hpp"
#include "../common/LookAndFeel.hpp"
#include <imgui.h>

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
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gr::od::charts {

struct RDSView : gr::Block<RDSView, gr::Drawable<gr::UICategory::Content, "ImGui">> {
    using Description = gr::Doc<R""(@brief Radio panel for the Radio Data System (RDS): station, now playing, earlier songs, alternative frequencies, traffic messages and reception quality.

Its signal is a TagSink after an RDSDecoder.
To tune from this panel, set `tune_targets` to "Tuner:station_frequency" and feed the tuned frequency back through the TunerView's `station_targets`, e.g. "RDSPanel:station_frequency".)"">;

    using RDSDecoder = gr::digital::RDSDecoder;
    using FontScope  = imw::FontWithSize;
    using FontFace   = ImFont* (LookAndFeel::*)() const;
    template<typename T, gr::meta::fixed_string description = "", typename... Arguments>
    using A = gr::Annotated<T, description, Arguments...>;

    static constexpr std::array<std::string_view, 32UZ> kProgrammeTypeNames{"no programme type", "news", "current affairs", "information", "sport", "education", "drama", "culture", "science", "varied", "pop music", "rock music", "easy listening", "light classical", "serious classical", "other music", "weather", "finance", "children's programmes", "social affairs", "religion", "phone-in", "travel", "leisure", "jazz music", "country music", "national music", "oldies music", "folk music", "documentary", "alarm test", "alarm"};
    static constexpr std::array<std::string_view, 6UZ>  kTrafficColumns{"RECEIVED", "EVENT", "LOCATION", "EXTENT", "DIRECTION", "DURATION"};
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

    struct Reception {
        static constexpr std::size_t kMaxEarlier         = 50UZ;
        static constexpr std::size_t kMaxTrafficMessages = 100UZ;
        static constexpr std::size_t kMaxQualitySamples  = 60UZ;

        RDSDecoder::Station          station;
        bool                         synchronised         = false;
        double                       lastUpdateUtcSeconds = 0.0;
        double                       radioTextUtcSeconds  = 0.0;
        double                       clockUtcSeconds      = 0.0;
        std::vector<EarlierItem>     earlier;
        std::deque<TrafficEntry>     trafficMessages;
        std::deque<QualitySample>    quality;
        std::vector<std::uint32_t>   groupCounts;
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
            if (next.radioText != station.radioText && !sameTextFilling(station.radioText, next.radioText)) {
                rememberNowPlaying();
                radioTextUtcSeconds = utcSeconds;
            }
            if (next.clockTime && next.clockTime != station.clockTime) {
                clockUtcSeconds = utcSeconds;
            }
            station     = std::move(next);
            groupCounts = listOf<std::uint32_t>(tag, RDSDecoder::kGroupCountsKey);
            addQualitySample(utcSeconds, listOf<std::uint32_t>(tag, RDSDecoder::kBlockCountsKey));
            lastUpdateUtcSeconds = utcSeconds;
        }

        void rememberNowPlaying() {
            EarlierItem previous = earlierItemOf(station, radioTextUtcSeconds);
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
            radioTextUtcSeconds  = 0.0;
            clockUtcSeconds      = 0.0;
            quality.clear();
            groupCounts.clear();
            decoderBlockCounts.clear();
            blockCounts.fill(0U);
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

    struct Colours {
        ImU32 text;
        ImU32 secondary;
        ImU32 accent;
        ImU32 success;
        ImU32 warning;
        ImU32 error;
        ImU32 subtle;
        ImU32 border;
    };

    struct Area {
        float left;
        float right;

        [[nodiscard]] float width() const noexcept { return right - left; }
    };

    struct Pill {
        std::string label;
        ImU32       colour;
        bool        on;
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
    double                         _lastTagUtcSeconds        = 0.0;
    std::size_t                    _bitsAtRateStart          = 0UZ;
    double                         _rateStartTime            = 0.0;
    double                         _bitRate                  = 0.0;
    double                         _heardFrequency           = 0.0;
    double                         _acceptTagsFromUtcSeconds = 0.0;
    std::map<double, HeardStation> _heardStations;
    Colours                        _colours{};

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
            _bitRate           = 0.0;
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

        _colours          = coloursOf();
        const double  now = utcNow();
        imw::Child    panel("##rdsPanel", frame.size, false, ImGuiWindowFlags_NoScrollbar);
        imw::Disabled locked(frame.mode == ChartMode::Layout);
        float         statusHeight = 0.f;
        {
            FontScope fontScope = font(&LookAndFeel::fontSmall);
            statusHeight        = ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
        }
        if (tunerActive() && !_heardStations.empty()) {
            card(ImGui::GetContentRegionAvail().x, [this](const Area& area) { drawHeardStations(area); });
        }
        if (_reception.lastUpdateUtcSeconds == 0.0) {
            drawWaiting(std::max(0.f, ImGui::GetContentRegionAvail().y - statusHeight));
        } else {
            drawBody(statusHeight, now);
        }
        drawStatusLine(now);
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

    void tune(double frequency) { toolbar::sendToTargets(this->msgOut, tune_targets.value, frequency); }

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

    [[nodiscard]] static std::string frequencyList(const std::vector<float>& frequencies) {
        if (frequencies.empty()) {
            return {};
        }
        std::string list;
        for (const float frequency : frequencies) {
            list += std::format("{}{:.1f}", list.empty() ? "" : kSeparator, frequency);
        }
        return list + " MHz";
    }

    [[nodiscard]] static std::string groupName(std::size_t groupCode) { return std::format("{}{}", groupCode >> 1U, (groupCode & 1U) != 0U ? 'B' : 'A'); }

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

    [[nodiscard]] static std::string clockTimeText(std::int64_t clockTime, std::int32_t localTimeOffset, double secondsSinceReceived) { return std::format("{:%H:%M:%S}", localClock(clockTime, localTimeOffset, secondsSinceReceived)); }

    [[nodiscard]] static std::string clockDateText(std::int64_t clockTime, std::int32_t localTimeOffset, double secondsSinceReceived) {
        const std::int32_t offset     = std::abs(localTimeOffset);
        const std::string  zoneMinute = offset % 60 == 0 ? std::string{} : std::format(":{:02}", offset % 60);
        return std::format("{:%Y-%m-%d}{}UTC{}{}{}", localClock(clockTime, localTimeOffset, secondsSinceReceived), kSeparator, localTimeOffset < 0 ? '-' : '+', offset / 60, zoneMinute);
    }

    [[nodiscard]] static std::string percentText(std::uint32_t part, std::uint32_t total) { return total == 0U ? std::string("-") : std::format("{:.0f} %", 100.0 * static_cast<double>(part) / static_cast<double>(total)); }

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

    void updateBitRate(std::size_t bitCount) {
        const double now = ImGui::GetTime();
        if (_rateStartTime == 0.0 || bitCount < _bitsAtRateStart) {
            _bitsAtRateStart = bitCount;
            _rateStartTime   = now;
            return;
        }
        if (now - _rateStartTime < kBitRateInterval) {
            return;
        }
        _bitRate         = static_cast<double>(bitCount - _bitsAtRateStart) / (now - _rateStartTime);
        _bitsAtRateStart = bitCount;
        _rateStartTime   = now;
    }

    [[nodiscard]] static const ChartStyle& look() { return LookAndFeel::instance().chartStyle; }

    [[nodiscard]] static ImU32 withAlpha(ImU32 colour, float alpha) {
        ImVec4 value = ImGui::ColorConvertU32ToFloat4(colour);
        value.w *= alpha;
        return ImGui::ColorConvertFloat4ToU32(value);
    }

    [[nodiscard]] static Colours coloursOf() {
        const auto& palette    = LookAndFeel::instance().palette();
        const ImU32 textColour = ImGui::GetColorU32(ImGuiCol_Text);
        return {
            .text      = textColour,
            .secondary = ImGui::GetColorU32(ImGuiCol_TextDisabled),
            .accent    = ImGui::GetColorU32(ImGuiCol_CheckMark),
            .success   = ImGui::GetColorU32(palette.status.success),
            .warning   = ImGui::GetColorU32(palette.status.warning),
            .error     = ImGui::GetColorU32(palette.status.error),
            .subtle    = withAlpha(textColour, look().rdsUnlitAlpha),
            .border    = ImGui::GetColorU32(ImGuiCol_Border),
        };
    }

    static void text(std::string_view value, ImU32 colour) {
        if (value.empty()) {
            return;
        }
        imw::StyleNamedColor scoped(ImGuiCol_Text, colour);
        ImGui::TextUnformatted(value.data(), value.data() + value.size());
    }

    static void textAt(ImVec2 position, ImU32 colour, std::string_view value) {
        if (!value.empty()) {
            ImGui::GetWindowDrawList()->AddText(position, colour, value.data(), value.data() + value.size());
        }
    }

    static void flowNext(float right, float width) {
        ImGui::SameLine();
        if (ImGui::GetCursorScreenPos().x + width > right) {
            ImGui::NewLine();
        }
    }

    static void alignRight(float right, float width) {
        flowNext(right, width);
        const ImVec2 cursor = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(std::max(cursor.x, right - width), cursor.y));
    }

    [[nodiscard]] static FontScope font(FontFace face) {
        const LookAndFeel& lnf    = LookAndFeel::instance();
        ImFont*            chosen = (lnf.*face)();
        return FontScope(chosen, lnf.relativeFontSize(chosen));
    }

    [[nodiscard]] static ImVec2 textSize(std::string_view value) { return ImGui::CalcTextSize(value.data(), value.data() + value.size()); }

    [[nodiscard]] static float localX(float screenX) { return screenX - ImGui::GetWindowPos().x + ImGui::GetScrollX(); }

    [[nodiscard]] static std::string countTitle(std::string_view title, std::size_t count) { return std::format("{}{}{}", title, kSeparator, count); }

    [[nodiscard]] static double hertzOf(float megahertz) { return 1e3 * std::round(1e3 * static_cast<double>(megahertz)); }

    template<typename Content>
    void card(float width, Content&& content) const {
        const ImVec2 padding = ImGui::GetStyle().WindowPadding;
        const ImVec2 min     = ImGui::GetCursorScreenPos();
        const Area   area{.left = min.x + padding.x, .right = min.x + width - padding.x};
        ImGui::SetCursorScreenPos(min + padding);
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(localX(area.right));
        content(area);
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        const ImVec2 max(min.x + width, ImGui::GetItemRectMax().y + padding.y);
        ImGui::GetWindowDrawList()->AddRect(min, max, _colours.border, look().rdsRounding);
        ImGui::SetCursorScreenPos(min);
        ImGui::Dummy(max - min);
    }

    void cardHeader(const Area& area, std::string_view title, std::string_view aside = {}) const {
        FontScope fontScope = font(&LookAndFeel::fontTiny);
        text(title, _colours.secondary);
        if (!aside.empty()) {
            alignRight(area.right, textSize(aside).x);
            text(aside, _colours.secondary);
        }
    }

    void note(std::string_view value) const {
        FontScope fontScope = font(&LookAndFeel::fontSmall);
        text(value, _colours.secondary);
    }

    [[nodiscard]] static ImVec2 pillSize(std::string_view label) { return textSize(label) + look().rdsPillPadding * 2.f; }

    bool pill(std::string_view label, ImU32 colour, bool on, bool clickable = false) const {
        const ImVec2  min = ImGui::GetCursorScreenPos();
        const ImRect  box(min, min + pillSize(label));
        const ImGuiID id = clickable ? ImGui::GetID(label.data(), label.data() + label.size()) : 0U;
        ImGui::ItemSize(box.GetSize(), look().rdsPillPadding.y);
        if (!ImGui::ItemAdd(box, id)) {
            return false;
        }
        bool       hovered = false;
        bool       held    = false;
        const bool pressed = clickable && ImGui::ButtonBehavior(box, id, &hovered, &held);
        if (hovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const float rounding = .5f * box.GetHeight();
        drawList->AddRectFilled(box.Min, box.Max, on ? withAlpha(colour, look().rdsLitAlpha) : _colours.subtle, rounding);
        drawList->AddRect(box.Min, box.Max, (hovered || on) ? colour : _colours.border, rounding);
        textAt(min + look().rdsPillPadding, on ? colour : _colours.secondary, label);
        return pressed;
    }

    void frequencyPill(const Area& area, int index, std::string_view label, double frequency, bool selected) {
        if (index > 0) {
            flowNext(area.right, pillSize(label).x);
        }
        imw::ChangeId pillScope(index);
        if (pill(label, _colours.accent, selected, tunerActive())) {
            tune(frequency);
        }
    }

    static void alignTextToPills() {
        ImGuiWindow* window               = ImGui::GetCurrentWindow();
        window->DC.CurrLineSize.y         = std::max(window->DC.CurrLineSize.y, ImGui::GetTextLineHeight() + 2.f * look().rdsPillPadding.y);
        window->DC.CurrLineTextBaseOffset = std::max(window->DC.CurrLineTextBaseOffset, look().rdsPillPadding.y);
    }

    void drawStation(const Area& area, double now) const {
        const auto&                 station     = _reception.station;
        const std::string_view      stationName = trimmed(station.programmeServiceName);
        const std::string_view      typeName    = programmeTypeName(station.programmeType);
        const std::array<Pill, 4UZ> flags{{
            {.label = "TP", .colour = _colours.success, .on = station.trafficProgramme},
            {.label = "TA", .colour = _colours.warning, .on = station.trafficAnnouncement.value_or(false)},
            {.label = "stereo", .colour = _colours.accent, .on = station.stereo.value_or(false)},
            {.label = station.music.value_or(true) ? "music" : "speech", .colour = _colours.accent, .on = station.music.has_value()},
        }};
        std::string                 tooltip;
        {
            FontScope fontScope = font(&LookAndFeel::fontBig);
            alignTextToPills();
            if (station.clockTime) {
                const double age = now - _reception.clockUtcSeconds;
                text(clockTimeText(*station.clockTime, station.localTimeOffset, age), _colours.secondary);
                if (ImGui::IsItemHovered()) {
                    tooltip = clockDateText(*station.clockTime, station.localTimeOffset, age);
                }
                ImGui::SameLine();
            }
            text(stationName.empty() ? std::string(kNoName) : shownText(stationName), _colours.text);
            if (ImGui::IsItemHovered()) {
                tooltip = std::format("PI {:04X}", station.programmeIdentification);
                if (station.extendedCountryCode != 0U) {
                    tooltip += std::format("{}ECC {:02X}", kSeparator, station.extendedCountryCode);
                }
            }
            flowNext(area.right, pillSize(typeName).x);
            pill(typeName, _colours.accent, true);
            if (ImGui::IsItemHovered() && !station.programmeTypeName.empty()) {
                tooltip = station.programmeTypeName;
            }
            for (const Pill& flag : flags) {
                flowNext(area.right, pillSize(flag.label).x);
                pill(flag.label, flag.colour, flag.on);
            }
        }
        if (!tooltip.empty()) {
            setTooltip("%s", tooltip.c_str());
        }
    }

    void drawNowPlaying(const Area& area, double now) const {
        const auto&       station = _reception.station;
        const std::string since   = _reception.radioTextUtcSeconds > 0.0 ? std::format("since {}", durationText(now - _reception.radioTextUtcSeconds)) : std::string{};
        cardHeader(area, "NOW PLAYING", since);
        {
            FontScope fontScope = font(&LookAndFeel::fontBigger);
            text(station.itemTitle, _colours.text);
        }
        {
            FontScope fontScope = font(&LookAndFeel::fontBig);
            text(station.itemArtist, _colours.accent);
        }
        if (station.radioText.empty()) {
            note("no radio text yet");
            return;
        }
        const bool hasItem   = !station.itemTitle.empty() || !station.itemArtist.empty();
        FontScope  fontScope = font(hasItem ? &LookAndFeel::fontSmall : &LookAndFeel::fontBig);
        text(shownText(station.radioText), hasItem ? _colours.secondary : _colours.text);
    }

    void drawEarlier(const Area& area, double now) const {
        cardHeader(area, countTitle("EARLIER", _reception.earlier.size()));
        if (_reception.earlier.empty()) {
            note("nothing yet");
            return;
        }
        for (const EarlierItem& item : _reception.earlier | std::views::reverse | std::views::take(history_length.value)) {
            const bool  plain    = item.artist.empty();
            const float top      = ImGui::GetCursorScreenPos().y;
            float       ageWidth = 0.f;
            {
                FontScope         fontScope = font(&LookAndFeel::fontSmall);
                const std::string age       = durationText(now - item.utcSeconds);
                ageWidth                    = textSize(age).x;
                textAt(ImVec2(area.right - ageWidth, top), _colours.secondary, age);
            }
            ImGui::PushTextWrapPos(localX(area.right - ageWidth - ImGui::GetStyle().ItemSpacing.x));
            {
                FontScope fontScope = font(plain ? &LookAndFeel::fontSmall : &LookAndFeel::fontNormal);
                text(item.title, plain ? _colours.secondary : _colours.text);
            }
            if (!plain) {
                FontScope fontScope = font(&LookAndFeel::fontSmall);
                text(item.artist, _colours.secondary);
            }
            ImGui::PopTextWrapPos();
        }
    }

    void drawHeardStations(const Area& area) {
        cardHeader(area, countTitle("HEARD STATIONS", _heardStations.size()), "click to tune");
        FontScope        fontScope = font(&LookAndFeel::fontSmall);
        imw::ChangeStrId flowScope("##rdsHeard");
        int              index = 0;
        for (const auto& [frequency, heard] : _heardStations) {
            frequencyPill(area, index++, std::format("{} {:g}", heard.name, frequency / 1e6), frequency, isCurrentStation(frequency, heard));
        }
    }

    void drawFrequencies(const Area& area) {
        const auto& frequencies = _reception.station.alternativeFrequencies;
        const bool  tunable     = tunerActive();
        cardHeader(area, countTitle("ALTERNATIVE FREQUENCIES (MHz)", frequencies.size()), tunable ? "click to tune" : "");
        if (frequencies.empty()) {
            note("none received yet");
            return;
        }
        FontScope        fontScope = font(&LookAndFeel::fontSmall);
        imw::ChangeStrId flowScope("##rdsAlternative");
        int              index = 0;
        for (const float frequency : frequencies) {
            const double frequencyHz = hertzOf(frequency);
            frequencyPill(area, index++, std::format("{:.1f}", frequency), frequencyHz, tunable && isTuned(frequencyHz));
        }
    }

    void drawNetwork(const Area& area) {
        const auto& networks = _reception.station.otherNetworks;
        const bool  tunable  = tunerActive();
        cardHeader(area, countTitle("NETWORK", networks.size()), tunable ? "other stations of this network, click to tune" : "other stations of this network");
        if (networks.empty()) {
            note("no other network stations received yet");
            return;
        }
        FontScope fontScope = font(&LookAndFeel::fontSmall);
        if (!ImGui::BeginTable("##rdsNetwork", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit, ImVec2(area.width(), 0.f))) {
            return;
        }
        ImGui::TableSetupColumn("name");
        ImGui::TableSetupColumn("PI");
        ImGui::TableSetupColumn("frequencies", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("traffic");
        for (const auto& [programmeIdentification, network] : networks) {
            const bool        announcing  = network.trafficAnnouncement.value_or(false);
            const std::string networkName = network.programmeServiceName.empty() ? std::string(kNoName) : network.programmeServiceName;
            ImGui::TableNextRow();
            if (announcing) {
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, withAlpha(_colours.warning, look().rdsLitAlpha));
            }
            ImGui::TableNextColumn();
            if (tunable && !network.alternativeFrequencies.empty()) {
                imw::ChangeId rowScope(programmeIdentification);
                if (ImGui::Selectable(networkName.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                    tune(hertzOf(network.alternativeFrequencies.front()));
                }
                if (ImGui::IsItemHovered()) {
                    setTooltip("tune to %.1f MHz", static_cast<double>(network.alternativeFrequencies.front()));
                }
            } else {
                text(networkName, _colours.text);
            }
            ImGui::TableNextColumn();
            text(std::format("{:04X}", programmeIdentification), _colours.secondary);
            ImGui::TableNextColumn();
            text(frequencyList(network.alternativeFrequencies), _colours.secondary);
            ImGui::TableNextColumn();
            text("TP", network.trafficProgramme ? _colours.success : _colours.border);
            ImGui::SameLine();
            text("TA", announcing ? _colours.warning : _colours.border);
        }
        ImGui::EndTable();
    }

    void drawTraffic(const Area& area, double now) const {
        cardHeader(area, countTitle("TRAFFIC MESSAGES", _reception.trafficMessages.size()), "TMC");
        if (_reception.trafficMessages.empty()) {
            note("no traffic messages (TMC) received yet");
            return;
        }
        {
            FontScope fontScope = font(&LookAndFeel::fontSmall);
            if (ImGui::BeginTable("##rdsTraffic", static_cast<int>(kTrafficColumns.size()), ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp, ImVec2(area.width(), 0.f))) {
                for (const std::string_view column : kTrafficColumns) {
                    ImGui::TableSetupColumn(column.data());
                }
                ImGui::TableHeadersRow();
                for (const auto& [utcSeconds, message] : _reception.trafficMessages | std::views::reverse) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    text(durationText(now - utcSeconds), _colours.secondary);
                    for (const std::string& value : {std::format("{}", message.event), std::format("{}", message.location), std::format("{}", message.extent), std::string(message.direction ? "negative" : "positive"), message.duration ? std::format("{}", *message.duration) : std::string("-")}) {
                        ImGui::TableNextColumn();
                        text(value, _colours.text);
                    }
                }
                ImGui::EndTable();
            }
        }
        FontScope fontScope = font(&LookAndFeel::fontTiny);
        text("Raw TMC numbers. Translating them needs the licensed location tables.", _colours.secondary);
    }

    void drawReception(const Area& area, double now) const {
        const std::uint32_t groupTotal = std::accumulate(_reception.groupCounts.begin(), _reception.groupCounts.end(), 0U);
        cardHeader(area, "RECEPTION", std::format("{} groups", groupTotal));
        if (!_reception.quality.empty()) {
            drawBlockQuality(area, now);
        }
        drawGroupHistogram(area, groupTotal);
    }

    void drawBlockQuality(const Area& area, double now) const {
        const auto&         counts = _reception.blockCounts;
        const std::uint32_t blocks = counts[0] + counts[1] + counts[2];
        {
            FontScope                                                 fontScope = font(&LookAndFeel::fontSmall);
            const std::array<std::pair<std::string_view, ImU32>, 3UZ> parts{{{"error-free", _colours.success}, {"corrected", _colours.warning}, {"lost", _colours.error}}};
            for (std::size_t i = 0UZ; i < parts.size(); ++i) {
                const std::string label = std::format("{} {}", parts[i].first, percentText(counts[i], blocks));
                if (i > 0UZ) {
                    flowNext(area.right, textSize(label).x);
                }
                text(label, parts[i].second);
            }
        }
        drawTrend(area, now);
    }

    void drawTrend(const Area& area, double now) const {
        const auto& quality   = _reception.quality;
        FontScope   fontScope = font(&LookAndFeel::fontTiny);
        if (quality.size() < 2UZ) {
            text("error-free trend follows", _colours.secondary);
            return;
        }
        const ImVec2        min = ImGui::GetCursorScreenPos();
        const ImVec2        max(area.right, min.y + look().rdsGraphHeightLines * ImGui::GetTextLineHeight());
        const float         lowest = std::min(90.f, std::ranges::min(quality, {}, &QualitySample::errorFreePercent).errorFreePercent);
        std::vector<ImVec2> points;
        points.reserve(quality.size());
        for (std::size_t i = 0UZ; i < quality.size(); ++i) {
            const float x = min.x + (max.x - min.x) * static_cast<float>(i) / static_cast<float>(quality.size() - 1UZ);
            points.emplace_back(x, max.y - (quality[i].errorFreePercent - lowest) / (100.f - lowest) * (max.y - min.y));
        }
        ImGui::GetWindowDrawList()->AddPolyline(points.data(), static_cast<int>(points.size()), _colours.success, ImDrawFlags_None, look().rdsLineWidth);
        ImGui::Dummy(max - min);
        text(std::format("error-free blocks, last {}", durationText(now - quality.front().utcSeconds)), _colours.secondary);
    }

    void drawGroupHistogram(const Area& area, std::uint32_t groupTotal) const {
        std::string tooltip;
        {
            FontScope fontScope = font(&LookAndFeel::fontTiny);
            text("GROUP TYPES", _colours.secondary);
            std::vector<std::pair<std::size_t, std::uint32_t>> groups;
            for (std::size_t code = 0UZ; code < _reception.groupCounts.size(); ++code) {
                if (_reception.groupCounts[code] > 0U) {
                    groups.emplace_back(code, _reception.groupCounts[code]);
                }
            }
            if (groups.empty()) {
                text("no groups yet", _colours.secondary);
                return;
            }
            const std::uint32_t largest  = std::ranges::max(groups | std::views::values);
            const float         line     = ImGui::GetTextLineHeight();
            const ImVec2        top      = ImGui::GetCursorScreenPos();
            const float         bottom   = top.y + 2.f * look().rdsGraphHeightLines * line;
            const float         slot     = area.width() / static_cast<float>(groups.size());
            const float         barWidth = std::min(slot - ImGui::GetStyle().ItemSpacing.x, 2.f * line);
            ImDrawList*         drawList = ImGui::GetWindowDrawList();
            for (std::size_t i = 0UZ; i < groups.size(); ++i) {
                const auto& [code, groupCount] = groups[i];
                const float       left         = area.left + static_cast<float>(i) * slot;
                const float       barLeft      = left + .5f * (slot - barWidth);
                const float       barHeight    = std::max(look().rdsLineWidth, (bottom - top.y) * static_cast<float>(groupCount) / static_cast<float>(largest));
                const std::string groupLabel   = groupName(code);
                const float       labelWidth   = textSize(groupLabel).x;
                drawList->AddRectFilled(ImVec2(barLeft, bottom - barHeight), ImVec2(barLeft + barWidth, bottom), _colours.accent);
                if (labelWidth <= slot) {
                    textAt(ImVec2(left + .5f * (slot - labelWidth), bottom), _colours.secondary, groupLabel);
                }
                if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(left, top.y), ImVec2(left + slot, bottom + line))) {
                    tooltip = std::format("{}{}{}{}{} groups", groupLabel, kSeparator, percentText(groupCount, groupTotal), kSeparator, groupCount);
                }
            }
            ImGui::Dummy(ImVec2(area.width(), bottom + line - top.y));
        }
        if (!tooltip.empty()) {
            setTooltip("%s", tooltip.c_str());
        }
    }

    void drawBody(float statusHeight, double now) {
        const float width = ImGui::GetContentRegionAvail().x;
        const bool  wide  = width >= look().rdsTwoColumnMinWidth;
        card(width, [this, now](const Area& area) { drawStation(area, now); });
        card(width, [this, now](const Area& area) { drawNowPlaying(area, now); });
        imw::Child sections("##rdsSections", ImVec2(0.f, std::max(0.f, ImGui::GetContentRegionAvail().y - statusHeight)), ImGuiChildFlags_None, ImGuiWindowFlags_None);
        drawSections(wide, now);
    }

    void drawSections(bool wide, double now) {
        const float width       = ImGui::GetContentRegionAvail().x;
        const auto  earlier     = [this, now](const Area& area) { drawEarlier(area, now); };
        const auto  frequencies = [this](const Area& area) { drawFrequencies(area); };
        const auto  network     = [this](const Area& area) { drawNetwork(area); };
        const auto  traffic     = [this, now](const Area& area) { drawTraffic(area, now); };
        const auto  reception   = [this, now](const Area& area) { drawReception(area, now); };
        if (!wide) {
            card(width, earlier);
            card(width, frequencies);
            card(width, network);
            card(width, traffic);
            card(width, reception);
            return;
        }
        const float columnWidth = .5f * (width - ImGui::GetStyle().ItemSpacing.x);
        ImGui::BeginGroup();
        card(columnWidth, earlier);
        card(columnWidth, traffic);
        ImGui::EndGroup();
        ImGui::SameLine();
        ImGui::BeginGroup();
        card(columnWidth, frequencies);
        card(columnWidth, network);
        card(columnWidth, reception);
        ImGui::EndGroup();
    }

    void drawWaiting(float height) const {
        const ImVec2      top      = ImGui::GetCursorScreenPos();
        const float       width    = ImGui::GetContentRegionAvail().x;
        constexpr auto    kTitle   = std::string_view("Waiting for RDS station data");
        const std::string subtitle = _bitRate > 0.0 ? std::format("RDS bits arrive at {:.0f} bit/s", _bitRate) : std::string("no RDS bits yet");
        ImGui::SetCursorScreenPos(ImVec2(top.x, top.y + .4f * height));
        {
            FontScope fontScope = font(&LookAndFeel::fontBig);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + .5f * (width - textSize(kTitle).x));
            text(kTitle, _colours.text);
        }
        {
            FontScope fontScope = font(&LookAndFeel::fontSmall);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + .5f * (width - textSize(subtitle).x));
            text(subtitle, _colours.secondary);
        }
        ImGui::SetCursorScreenPos(top);
        ImGui::Dummy(ImVec2(width, height));
    }

    void drawStatusLine(double now) const {
        FontScope   fontScope = font(&LookAndFeel::fontSmall);
        const float height    = ImGui::GetTextLineHeight();
        ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), ImGui::GetWindowHeight() - height - ImGui::GetStyle().WindowPadding.y));
        const ImVec2 top       = ImGui::GetCursorScreenPos();
        const float  right     = top.x + ImGui::GetContentRegionAvail().x;
        const float  gap       = ImGui::GetStyle().ItemSpacing.x;
        const bool   receiving = _bitRate > 0.0;
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(top.x + look().rdsDotRadius, top.y + .5f * height), look().rdsDotRadius, receiving ? _colours.success : _colours.secondary);
        std::string status = receiving ? std::format("{:.0f} bit/s", _bitRate) : std::string("no RDS bits");
        if (!_reception.quality.empty()) {
            const std::uint32_t blocks = _reception.blockCounts[0] + _reception.blockCounts[1] + _reception.blockCounts[2];
            status += std::format("{}{} error-free", kSeparator, percentText(_reception.blockCounts[0], blocks));
        }
        status += kSeparator;
        if (_reception.lastUpdateUtcSeconds == 0.0) {
            status += "no station data yet";
        } else if (_reception.synchronised) {
            status += std::format("data {}", ageText(now - _reception.lastUpdateUtcSeconds));
        } else {
            status += std::format("RDS sync lost{}data {}", kSeparator, ageText(now - _reception.lastUpdateUtcSeconds));
        }
        ImGui::SetCursorScreenPos(ImVec2(top.x + 2.f * look().rdsDotRadius + gap, top.y));
        text(status, _colours.secondary);
        if (_reception.lastUpdateUtcSeconds == 0.0) {
            return;
        }
        const std::string_view stationName = trimmed(_reception.station.programmeServiceName);
        std::string            identity    = std::format("{}{}PI {:04X}", stationName.empty() ? kNoName : stationName, kSeparator, _reception.station.programmeIdentification);
        if (tunerActive()) {
            identity += std::format("{}{:g} MHz", kSeparator, station_frequency.value / 1e6);
        }
        const float identityWidth = textSize(identity).x;
        if (ImGui::GetItemRectMax().x + gap + identityWidth <= right) {
            ImGui::SetCursorScreenPos(ImVec2(right - identityWidth, top.y));
            text(identity, _colours.secondary);
        }
    }

    [[nodiscard]] static double utcNow() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
};

} // namespace gr::od::charts

#endif // OPENDIGITIZER_UI_COMPONENTS_RDSVIEW_HPP
