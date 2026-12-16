#ifndef OPENDIGITIZER_SETTINGS_H
#define OPENDIGITIZER_SETTINGS_H

#include <URI.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <optional>
#include <print>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <gnuradio-4.0/Logger.hpp>
#include <gnuradio-4.0/meta/formatter.hpp>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace digitizer {

namespace detail {

template<typename T>
auto toType(std::string string) {
    return T{string};
}
template<typename T>
requires std::is_arithmetic_v<T>
T toType(std::string string) {
    return static_cast<T>(std::stod(string.c_str()));
}
} // namespace detail

template<typename T>
T getValueFromEnv(std::string variableName, T defaultValue) {
    if (auto valueString = std::getenv(variableName.c_str()); valueString) {
        return detail::toType<T>(valueString);
    } else {
        return defaultValue;
    }
}

/// "High%20Contrast" -> "High Contrast"; malformed escapes are kept as they are
inline std::string percentDecode(std::string_view text) {
    std::string result;
    for (std::size_t i = 0UZ; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2UZ < text.size() && std::isxdigit(static_cast<unsigned char>(text[i + 1UZ])) != 0 && std::isxdigit(static_cast<unsigned char>(text[i + 2UZ])) != 0) {
            result.push_back(static_cast<char>(std::stoi(std::string(text.substr(i + 1UZ, 2UZ)), nullptr, 16)));
            i += 2UZ;
        } else {
            result.push_back(text[i]);
        }
    }
    return result;
}

template<>
inline bool getValueFromEnv(std::string variableName, bool defaultValue) {
    if (auto value = std::getenv(variableName.c_str()); value) {
        if (std::ranges::any_of(std::vector<std::string>{"0", "false", "False", "none"}, [value](auto a) { return a == std::string{value}; })) {
            return false;
        } else if (std::ranges::any_of(std::vector<std::string>{"1", "true", "True", "yes"}, [value](auto a) { return a == std::string{value}; })) {
            return true;
        }
    }
    return defaultValue;
}

struct Settings {
    std::string           hostname{"localhost"};
    std::set<std::string> bindAddresses{"mdp://*:12340", "mds://*:12350", "https://*:8443"};
    std::string           basePath;
    bool                  checkCertificates{true};
    std::optional<bool>   darkMode;         // unset: the desktop or browser decides; DIGITIZER_DARK_MODE or the URL override it
    std::string           theme{"Default"}; // a theme name, or the path or URL of a theme YAML document
    std::string           wasmServeDir{""};
    std::string           defaultDashboard{"RemoteDemo"};
    std::string           remoteDashboards{"../dashboard/defaultDashboards"};
    bool                  dashboardFromUrlFragment{false}; // set when the page URL has #dashboard=...
    std::optional<bool>   deprecatedEditable;              // v1.0 DIGITIZER_EDIT_MODE or URL fragment 'editable': overrides the .grc for one release

private:
    Settings() {
        using std::operator""sv;
        using std::operator""s;
        if (getValueFromEnv("DIGITIZER_DISABLE_HTTPS", false)) {
            std::println("DIGITIZER_DISABLE_HTTPS is deprecated, use DIGITIZER_BIND_ADDRESSES instead, disableHttps is true");
            bindAddresses.erase("https://*:8443");
            bindAddresses.insert(std::format("http://*:8080"));
        }
        if (std::uint16_t port = getValueFromEnv("DIGITIZER_PORT", static_cast<std::uint16_t>(0u)); port != 0u) {
            std::println("DIGITIZER_PORT is deprecated, use DIGITIZER_BIND_ADDRESSES instead, port={}", port);
            bindAddresses.erase("https://*:8443");
            bindAddresses.insert(std::format("https://*:{}", port));
        }
        if (std::uint16_t port = getValueFromEnv("DIGITIZER_PORT_PLAIN", static_cast<std::uint16_t>(0u)); port != 0u) {
            std::println("DIGITIZER_PORT_PLAIN is deprecated, use DIGITIZER_BIND_ADDRESSES instead, port={}", port);
            bindAddresses.erase("http://*:8080");
            bindAddresses.insert(std::format("http://*:{}", port));
        }

        if (std::string bindAddressesString = getValueFromEnv("DIGITIZER_BIND_ADDRESSES", ""s); !bindAddressesString.empty()) {
            bindAddresses = bindAddressesString | std::views::split(';') | std::views::transform([](auto&& s) { return s | std::ranges::to<std::string>(); }) | std::ranges::to<std::set>();
        }
        if (std::getenv("DIGITIZER_DARK_MODE") != nullptr) {
            darkMode = getValueFromEnv("DIGITIZER_DARK_MODE", false);
        }
        theme             = getValueFromEnv("DIGITIZER_THEME", theme); // a theme name, or the path or URL of a theme document
        checkCertificates = getValueFromEnv("DIGITIZER_CHECK_CERTIFICATES", checkCertificates);
        if (std::getenv("DIGITIZER_EDIT_MODE") != nullptr) {
            deprecatedEditable = getValueFromEnv("DIGITIZER_EDIT_MODE", true);
            gr::log::warning("DIGITIZER_EDIT_MODE is deprecated: set 'editable' in the dashboard section of the .grc");
        }
        hostname         = getValueFromEnv("DIGITIZER_HOSTNAME", hostname);
        basePath         = getValueFromEnv("DIGITIZER_PATH", basePath);
        wasmServeDir     = getValueFromEnv("DIGITIZER_WASM_SERVE_DIR", wasmServeDir);
        defaultDashboard = getValueFromEnv("DIGITIZER_DEFAULT_DASHBOARD", defaultDashboard);
        remoteDashboards = getValueFromEnv("DIGITIZER_REMOTE_DASHBOARDS", remoteDashboards);
#ifdef __EMSCRIPTEN__
        auto        finalURLChar = static_cast<char*>(EM_ASM_PTR({
            var finalURL         = window.location.href;
            var lengthBytes      = lengthBytesUTF8(finalURL) + 1;
            var stringOnWasmHeap = _malloc(lengthBytes);
            stringToUTF8(finalURL, stringOnWasmHeap, lengthBytes);
            return stringOnWasmHeap;
               }));
        std::string finalURL{finalURLChar, strlen(finalURLChar)};
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdollar-in-identifier-extension"
        EM_ASM({_free($0)}, finalURLChar);
#pragma GCC diagnostic push
        auto url = opencmw::URI<opencmw::STRICT>(finalURL);
        if (url.scheme().has_value()) {
            if (url.scheme().value() == "https") {
                bindAddresses.erase("https://*:8443");
            } else if (url.scheme().value() == "http") {
                bindAddresses.erase("http://*:8080");
            }
            bindAddresses.insert(std::format("{}://{}:{}", url.scheme().value(), url.hostName().value_or(""), url.port().value_or(url.scheme().value() == "https" ? 443 : 80)));
        }
        hostname                 = url.hostName().value_or(hostname);
        basePath                 = url.path().value_or(basePath);
        auto extractPrefixBefore = [](std::string_view uri, std::string_view trigger) -> std::string_view {
            if (!uri.ends_with(trigger) || uri.size() <= trigger.size()) {
                return {};
            }

            auto prefix = uri.substr(0, uri.size() - trigger.size());
            if (prefix.starts_with('/')) {
                prefix.remove_prefix(1);
            }
            return prefix;
        };
        basePath = extractPrefixBefore(basePath, "web/index.html"); // TODO: workaround for proxy forwarding https://my.proxy.com/prefix/web/index.html -> https://my.localdomain.com//web/index.html; all paths (incl. dashboards) need to be relative to 'prefix'

        // theme and darkMode may be in the query (?theme=...) or the fragment (#theme=...), the fragment wins
        const auto applyDisplayParam = [this](std::string_view sv) {
            if (sv.starts_with("darkMode=")) {
                darkMode = sv.substr("darkMode="sv.length()) == "true"sv;
            } else if (sv.starts_with("darkMode")) {
                darkMode = true;
            } else if (sv.starts_with("theme=")) {
                theme = percentDecode(sv.substr("theme="sv.length()));
            } else {
                return false;
            }
            return true;
        };
        const std::string query = url.queryParam().value_or("");
        for (auto param : std::ranges::split_view(query, "&"sv)) {
            applyDisplayParam(std::string_view(param.begin(), param.end()));
        }

        auto fragment = url.fragment().value_or("");
        for (auto param : std::ranges::split_view(fragment, "&"sv)) {
            auto sv = std::string_view(param.begin(), param.end());
            if (applyDisplayParam(sv)) {
                continue;
            } else if (sv.starts_with("dashboard=")) {
                defaultDashboard         = sv.substr("dashboard="sv.length());
                dashboardFromUrlFragment = true;
            } else if (sv == "editable"sv || sv.starts_with("editable="sv)) {
                deprecatedEditable = sv.substr("editable"sv.length()) != "=false"sv;
                gr::log::warning("the URL fragment 'editable' is deprecated: set 'editable' in the dashboard section of the .grc");
            }
        }
        if ((theme.ends_with(".yaml") || theme.ends_with(".yml")) && !theme.contains("://")) { // a theme document is fetched: make it relative to the page
            if (const auto pathStart = finalURL.find('/', finalURL.find("://") + 3UZ); finalURL.contains("://") && pathStart != std::string::npos) {
                const std::string origin   = finalURL.substr(0UZ, pathStart);
                const auto        pathEnd  = finalURL.find_first_of("?#", pathStart);
                const std::string pagePath = finalURL.substr(pathStart, pathEnd == std::string::npos ? std::string::npos : pathEnd - pathStart);
                theme                      = theme.starts_with('/') ? origin + theme : origin + pagePath.substr(0UZ, pagePath.rfind('/') + 1UZ) + theme;
            }
        }
#endif
        const std::string_view modeName = darkMode.transform([](bool isDark) -> std::string_view { return isDark ? "dark" : "light"; }).value_or("system");
        std::println("settings loaded: bindAddresses={}, darkMode={}, theme={}, checkCertificates={}, hostname={}, basePath='{}', wasmServeDir={}, defaultDashboard={}, remoteDashboards={}", //
            gr::join(bindAddresses), modeName, theme, checkCertificates, hostname, basePath, wasmServeDir, defaultDashboard, remoteDashboards);
    }

public:
    static Settings& instance() {
        static Settings settings;
        return settings;
    }

    opencmw::URI<>::UriFactory serviceUrl() const {
        using std::operator""s;
        std::string fallback;
        for (std::string_view bindAddress : bindAddresses) {
            if (bindAddress.starts_with("https://")) {
                const auto bindUri = opencmw::URI<>(std::string(bindAddress));
                // full authority: setting only the port keeps bindUri's authority and drops the port
                return opencmw::URI<>::UriFactory(bindUri).authority(std::format("{}:{}", hostname, bindUri.port().value_or(443)));
            }
            if (fallback.empty() && bindAddress.starts_with("http://")) {
                fallback = bindAddress;
            }
        }
        if (!fallback.empty()) {
            const auto bindUri = opencmw::URI<>(std::string(fallback));
            return opencmw::URI<>::UriFactory(bindUri).authority(std::format("{}:{}", hostname, bindUri.port().value_or(80)));
        }
        return opencmw::URI<>::UriFactory(opencmw::URI<>(""s));
    }

    opencmw::URI<>::UriFactory serviceUrlPlain() const {
        using std::operator""s;
        for (std::string_view bindAddress : bindAddresses) {
            if (bindAddress.starts_with("http://")) {
                const auto bindUri = opencmw::URI<>(std::string(bindAddress));
                return opencmw::URI<>::UriFactory(bindUri).authority(std::format("{}:{}", hostname, bindUri.port().value_or(80)));
            }
        }
        return opencmw::URI<>::UriFactory(opencmw::URI<>(""s));
    }
};
} // namespace digitizer

#endif // OPENDIGITIZER_SETTINGS_H
