#include "DashboardBlocks.hpp"
#include "charts/BlockTypes.hpp"

#include <opendigitizer/localisation/DataSetToTensor.hpp>
#include <opendigitizer/localisation/DelayLocator.hpp>
#include <opendigitizer/localisation/PairDelayArrivals.hpp>
#include <opendigitizer/localisation/PointSourceArrivals.hpp>
#include <opendigitizer/localisation/PointSourceAudio.hpp>

#include <gnuradio-4.0/filter/time_domain_filter.hpp>

#if defined(OD_TRIGGER_BLOCKS)
#include <gnuradio-4.0/trigger/Coincidence.hpp>
#include <gnuradio-4.0/trigger/MultiChannelRecorder.hpp>
#include <gnuradio-4.0/trigger/SchmittTrigger.hpp>
#include <gnuradio-4.0/trigger/TagBridge.hpp>
#include <gnuradio-4.0/trigger/TagToEvent.hpp>
#include <gnuradio-4.0/trigger/ValueTrigger.hpp>
#endif

namespace gr::od {

void registerLocalisationBlocks(gr::BlockRegistry& registry) {
    std::ignore = registry.insert<opendigitizer::localisation::DelayLocator>();
    std::ignore = registry.insert<opendigitizer::localisation::PointSourceArrivals>();
    insertBlocks<opendigitizer::localisation::PairDelayArrivals, float, double>(registry);
    insertBlocks<opendigitizer::localisation::DataSetToTensor, float, double>(registry);
    std::ignore = registry.insert<gr::filter::BasicFilter<float>, "gr::filter::BasicFilter<float>">(); // the localisation dashboards' high-pass, under its alias
    std::ignore = registry.insert<opendigitizer::localisation::PointSourceAudio>();
#if defined(OD_TRIGGER_BLOCKS) // float only, under GR4's names: the whole trigger blocklib adds 35 % to index.wasm
    std::ignore = registry.insert<gr::blocks::trigger::ValueTrigger<float, gr::blocks::trigger::ValueCondition::level>, "gr::blocks::trigger::LevelTrigger<float, gr::blocks::trigger::ValueCondition::level>">();
    std::ignore = registry.insert<gr::blocks::trigger::SchmittTrigger<float, gr::trigger::InterpolationMethod::LINEAR_INTERPOLATION>, "gr::blocks::trigger::SchmittTrigger<float, gr::trigger::InterpolationMethod::LINEAR_INTERPOLATION>">();
    std::ignore = registry.insert<gr::blocks::trigger::Coincidence>();
    std::ignore = registry.insert<gr::blocks::trigger::EventToTag<float>>();
    std::ignore = registry.insert<gr::blocks::trigger::MultiChannelRecorder<float>>();
    std::ignore = registry.insert<gr::blocks::trigger::TagToEvent<float>>();
#endif
}

} // namespace gr::od
