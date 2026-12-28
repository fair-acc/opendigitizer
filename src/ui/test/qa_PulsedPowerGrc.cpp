#include <gnuradio-4.0/Graph_yaml_importer.hpp>
#include <gnuradio-4.0/PmtTypeHelpers.hpp>
#include <gnuradio-4.0/YamlPmt.hpp>
#include <gnuradio-4.0/electrical/PowerEstimators.hpp>
#include <gnuradio-4.0/filter/time_domain_filter.hpp>

#include <boost/ut.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

const std::filesystem::path kSourceDir{OD_SOURCE_DIR};

gr::property_map grcBlockParameters(const std::filesystem::path& grcFile, std::string_view blockName) {
    std::ifstream     file{grcFile};
    std::stringstream content;
    content << file.rdbuf();
    const auto yaml = gr::pmt::yaml::deserialize(content.str());
    if (!yaml) {
        return {};
    }
    const auto blocksIt = yaml->find("blocks");
    if (blocksIt == yaml->end()) {
        return {};
    }
    const gr::pmt::Value blocksValue = (*blocksIt).second;
    const auto           blocksView  = blocksValue.get_if<gr::TensorView<gr::pmt::Value>>();
    if (!blocksView) {
        return {};
    }
    for (const gr::pmt::Value& block : blocksView->owned()) {
        const auto grcBlock = block.get_if<gr::property_map>();
        if (grcBlock && gr::getProperty<std::string>(*grcBlock, "parameters", "name") == blockName) {
            return grcBlock->value_or<gr::property_map>("parameters", gr::property_map{});
        }
    }
    return {};
}

template<typename TBlock>
gr::Size_t initialisedSetting(gr::property_map parameters, auto TBlock::*setting) {
    TBlock block(std::move(parameters));
    block.init(block.progress);
    return (block.*setting).value;
}

using PowerMetrics         = gr::electrical::PowerMetrics<float>;
using DecimatingBy10Filter = gr::filter::BasicFilterProto<float, gr::Resampling<10UZ, 1UZ, false>>;

} // namespace

const boost::ut::suite<"PulsedPowerGrc"> tests = [] {
    using namespace boost::ut;

    "the service's flow graphs measure power once per mains period"_test = [](std::string_view fileName) {
        const auto parameters = grcBlockParameters(kSourceDir / "service/gnuradio/examples" / fileName, "PowerMetrics");
        expect(fatal(!parameters.empty())) << fileName;
        expect(eq(initialisedSetting(parameters, &PowerMetrics::window_periods), gr::Size_t{1})) << fileName;
    } | std::vector<std::string_view>{"pulsed_power_demo.grc", "pulsed_power_mock_demo.grc"};

    "PulsedPowerDemo.grc filters decimate by their Resampling<10, 1> ratio"_test = [](std::string_view blockName) {
        const auto parameters = grcBlockParameters(kSourceDir / "ui/assets/sampleDashboards/PulsedPowerDemo.grc", blockName);
        expect(fatal(!parameters.empty())) << blockName;
        expect(eq(initialisedSetting(parameters, &DecimatingBy10Filter::decimation), gr::Size_t{10})) << blockName;
    } | std::vector<std::string_view>{"DecimateA", "DecimateB", "DecimateC", "DecimateD"};
};

int main() { return boost::ut::cfg<boost::ut::override>.run(); }
