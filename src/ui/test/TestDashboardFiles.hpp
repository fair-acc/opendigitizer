#ifndef OPENDIGITIZER_UI_TEST_TEST_DASHBOARD_FILES_HPP_
#define OPENDIGITIZER_UI_TEST_TEST_DASHBOARD_FILES_HPP_

#include "TestTemporaryDirectory.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <stdexcept>
#include <string_view>

namespace gr::od::test {

inline constexpr const char* kEmptyFlowgraph = "blocks: []\nconnections: []\ndashboard:\n  layout: Grid\n  sources: []\n  plots: []\n";

/// a .ddd file: the offsets and sizes of the header and of the flowgraph, then both as YAML
inline void writeDashboardFile(const std::filesystem::path& path, std::string_view headerYaml, std::string_view flowgraphYaml) {
    constexpr std::uint32_t            kHeaderStart   = 32U;
    const auto                         headerSize     = static_cast<std::uint32_t>(headerYaml.size());
    const auto                         flowgraphSize  = static_cast<std::uint32_t>(flowgraphYaml.size());
    const std::uint32_t                flowgraphStart = kHeaderStart + headerSize;
    const std::array<std::uint32_t, 8> offsets{kHeaderStart, headerSize, 0U, 0U, flowgraphStart, flowgraphSize, 0U, 0U};

    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(offsets.data()), sizeof(offsets));
    stream << headerYaml << flowgraphYaml;
    if (!stream.flush()) {
        throw std::runtime_error(std::format("cannot write {}", path.native()));
    }
}

} // namespace gr::od::test

#endif
