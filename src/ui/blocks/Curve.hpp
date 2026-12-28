#ifndef OPENDIGITIZER_BLOCKS_CURVE_HPP
#define OPENDIGITIZER_BLOCKS_CURVE_HPP

#include <gnuradio-4.0/DataSet.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory_resource>
#include <string>
#include <utility>
#include <vector>

namespace gr::od {

struct CurveLabels {
    std::pmr::string axis;
    std::pmr::string axisUnit;
    std::pmr::string signal;
    std::pmr::string quantity;
    std::pmr::string unit;
};

/// a DataSet of one signal over one axis, stamped with the present time, its range that of its values, of which there is at least one
template<typename T>
[[nodiscard]] gr::DataSet<T> curve(CurveLabels labels, std::pmr::vector<T> axisValues, std::pmr::vector<T> values) {
    const auto [lowest, highest] = std::ranges::minmax(values);
    gr::DataSet<T> dataSet;
    dataSet.timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    dataSet.axis_names.push_back(std::move(labels.axis));
    dataSet.axis_units.push_back(std::move(labels.axisUnit));
    dataSet.axis_values.push_back(std::move(axisValues));
    dataSet.extents = {static_cast<std::int32_t>(values.size())};
    dataSet.layout  = gr::LayoutRight{};
    dataSet.signal_names.push_back(std::move(labels.signal));
    dataSet.signal_quantities.push_back(std::move(labels.quantity));
    dataSet.signal_units.push_back(std::move(labels.unit));
    dataSet.signal_values = std::move(values);
    dataSet.signal_ranges = {{lowest, highest}};
    dataSet.meta_information.resize(1UZ);
    return dataSet;
}

} // namespace gr::od

#endif // OPENDIGITIZER_BLOCKS_CURVE_HPP
