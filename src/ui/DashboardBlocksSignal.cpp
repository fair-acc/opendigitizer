#include "DashboardBlocks.hpp"

#include "blocks/AcLoadSimulator.hpp"
#include "blocks/RemoteSource.hpp"
#include "charts/BlockTypes.hpp"

namespace gr::od {

void registerSignalBlocks(gr::BlockRegistry& registry) {
    registerWithIdPrefix<AcLoadSimulator, float>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<RemoteStreamSource, float, gr::UncertainValue<float>>(registry, kOpendigitizerIdPrefix);
    registerWithIdPrefix<RemoteDataSetSource, float, gr::UncertainValue<float>>(registry, kOpendigitizerIdPrefix);
}

} // namespace gr::od
