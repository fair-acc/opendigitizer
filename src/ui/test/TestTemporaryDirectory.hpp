#ifndef OPENDIGITIZER_UI_TEST_TEST_TEMPORARY_DIRECTORY_HPP_
#define OPENDIGITIZER_UI_TEST_TEST_TEMPORARY_DIRECTORY_HPP_

#include <cstdlib>
#include <filesystem>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace gr::od::test {

/// this class creates a directory on construction and removes it and its contents on destruction
struct TemporaryDirectory {
    std::filesystem::path path;

    explicit TemporaryDirectory(std::string_view name = "opendigitizer") {
		// NOSONAR: mkdtemp atomically creates a private directory with mode 0700.
        std::string pathTemplate = (std::filesystem::temp_directory_path() / std::format("{}_XXXXXX", name)).native();
        if (::mkdtemp(pathTemplate.data()) == nullptr) {
            throw std::runtime_error(std::format("cannot create the temporary directory {}", pathTemplate));
        }
        path = pathTemplate;
    }
    ~TemporaryDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
    TemporaryDirectory(const TemporaryDirectory&)            = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
};

} // namespace gr::od::test

#endif
