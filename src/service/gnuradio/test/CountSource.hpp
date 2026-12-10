#ifndef COUNTSOURCE_HPP
#define COUNTSOURCE_HPP

#include <deque>

template<typename T>
struct CountSource : public gr::Block<CountSource<T>> {
    using Description = gr::Doc<"Counts up or down from initial_value, publishing each timing_tags entry 'index,trigger' as a trigger tag at that sample index">;

    gr::PortOut<T> out;

    uint32_t                 n_samples       = 0; ///< Number of samples to produce, 0 means infinite
    T                        initial_value   = {};
    float                    sample_rate     = 1.;
    std::pmr::string         signal_name     = "test signal";
    std::pmr::string         signal_unit     = "test unit";
    std::pmr::string         signal_quantity = "test quantity";
    float                    signal_min      = std::numeric_limits<float>::lowest();
    float                    signal_max      = std::numeric_limits<float>::max();
    std::string              direction       = "up"; ///< direction of the count, "up" or "down"
    std::vector<std::string> timing_tags;
    struct PendingTag {
        std::size_t      index;
        gr::property_map map;
    };

    std::size_t            _produced = 0;
    std::deque<PendingTag> _pending_tags;

    GR_MAKE_REFLECTABLE(CountSource, out, n_samples, initial_value, sample_rate, signal_name, signal_unit, signal_quantity, signal_min, signal_max, direction, timing_tags);

    void settingsChanged(const gr::property_map& /*old_settings*/, const gr::property_map& /*new_settings*/) {
        _produced = 0;
        _pending_tags.clear();

        auto genTrigger = [](std::size_t index, std::string triggerName, std::string triggerCtx = {}) {
            return PendingTag{index, gr::property_map{{gr::tag::kTriggerName, std::move(triggerName)}, //
                                         {gr::tag::kTriggerTime, std::uint64_t{0}},                    //
                                         {gr::tag::kTriggerOffset, 0.f},                               //
                                         {gr::tag::kContext, std::move(triggerCtx)}}};
        };

        for (const auto& tagStr : timing_tags) {
            auto       view = tagStr | std::ranges::views::split(',');
            const auto segs = std::vector(view.begin(), view.end());
            if (segs.size() != 2) {
                std::println(std::cerr, "Invalid tag: '{}'", tagStr);
                continue;
            }
            const auto  indexStr = std::string_view(segs[0].begin(), segs[0].end());
            std::size_t index    = 0;
            if (const auto& [_, ec] = std::from_chars(indexStr.data(), indexStr.data() + indexStr.size(), index); ec != std::errc{}) {
                std::println(std::cerr, "Invalid tag index '{}'", segs[0]);
                continue;
            }
            std::string           name;
            [[maybe_unused]] bool nameEnds;
            std::string           context;
            [[maybe_unused]] bool contextEnds;
            if (const auto parsed = gr::trigger::detail::parse(std::string_view(segs[1].begin(), segs[1].end()), name, nameEnds, context, contextEnds); !parsed) {
                std::println(std::cerr, "Invalid tag '{}': {}", tagStr, parsed.error().message);
                continue;
            }
            _pending_tags.push_back(genTrigger(index, name, context));
        }
    }

    gr::work::Status processBulk(gr::OutputSpanLike auto& output) noexcept {
        auto n = output.size();
        if (n_samples > 0) {
            const auto samplesLeft = static_cast<std::size_t>(n_samples) - _produced;
            if (samplesLeft == 0) {
                this->requestStop();
            }
            n = std::min(n, samplesLeft);
        }
        // chunk data so that there's one tag max, at index 0 in the chunk
        auto tagIt = _pending_tags.begin();
        if (tagIt != _pending_tags.end()) {
            if (static_cast<std::size_t>(tagIt->index) == _produced) {
                tagIt++;
            }
            if (tagIt != _pending_tags.end()) {
                n = std::min(n, static_cast<std::size_t>(tagIt->index) - _produced);
            }
        }

        if (!_pending_tags.empty() && _pending_tags[0].index == _produced) {
            output.publishTag(_pending_tags[0].map, 0);
            _pending_tags.pop_front();
        }

        const auto subspan = std::span(output.begin(), output.end()).first(n);
        if (direction == "up") {
            std::iota(subspan.begin(), subspan.end(), initial_value + static_cast<T>(_produced));
        } else {
            std::iota(subspan.begin(), subspan.end(), initial_value - static_cast<T>(_produced + n - 1));
            std::reverse(subspan.begin(), subspan.end());
        }
        output.publish(n);
        _produced += n;
        return n > 0 ? gr::work::Status::OK : gr::work::Status::DONE;
    }
};

#endif
