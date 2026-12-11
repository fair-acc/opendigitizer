#include "ThemeTestSupport.hpp"

#include "common/FileIoThemeBackend.hpp"
#include "common/ThemeStore.hpp"

#include <boost/ut.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <sstream>
#include <thread>

namespace {
using namespace gr::od::theme;
using gr::od::test::kSampleDark;
using gr::od::test::kSampleLight;
using gr::od::test::MemoryThemeBackend;

struct Fixture {
    MemoryThemeBackend* backend = nullptr; // owned by the store
    ThemeStore          store;

    static Fixture make(const std::function<void(MemoryThemeBackend&)>& prepare = {}) {
        auto memory = std::make_unique<MemoryThemeBackend>();
        if (prepare) {
            prepare(*memory);
        }
        MemoryThemeBackend* raw = memory.get();
        return Fixture{raw, ThemeStore(std::move(memory), {"Classic", "Advanced", "High Contrast"})};
    }
};

[[nodiscard]] bool hasMessage(const ThemeStore& store, std::string_view part) {
    return std::ranges::any_of(store.messages(), [part](const std::string& message) { return message.find(part) != std::string::npos; });
}

void loadAll(ThemeStore& store) {
    store.refresh();
    while (!store.isReady()) {
        store.update();
        std::this_thread::yield();
    }
}

void finishSaving(ThemeStore& store) {
    while (store.isSaving()) {
        store.update();
        std::this_thread::yield();
    }
}

[[nodiscard]] std::filesystem::path makeTemporaryDirectory() {
    static std::size_t counter = 0UZ;
    const auto         path    = std::filesystem::temp_directory_path() / std::format("opendigitizer-theme-test-{}-{}", std::chrono::steady_clock::now().time_since_epoch().count(), ++counter);
    std::filesystem::create_directories(path);
    return path;
}

[[nodiscard]] std::string readFile(const std::filesystem::path& path) {
    std::ifstream     stream(path);
    std::stringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}
} // namespace

const boost::ut::suite<"ThemeFileSlug"> themeFileSlugTests = [] {
    using namespace boost::ut;
    "slugs are lower case letters and digits with single hyphens"_test = [] {
        expect(themeFileSlug("High Contrast") == "high-contrast");
        expect(themeFileSlug("  My  Theme!! v2 ") == "my-theme-v2");
        expect(themeFileSlug("Advanced (user)") == "advanced-user");
        expect(themeFileSlug("???") == "theme");
        expect(themeFileSlug("") == "theme");
    };
    "theme names compare ignoring case, spaces and hyphens"_test = [] {
        expect(themeKey("High Contrast") == themeKey("high-contrast"));
        expect(themeKey("HighContrast") == themeKey("high_contrast"));
        expect(themeKey("Classic") != themeKey("Advanced"));
    };
};

const boost::ut::suite<"ThemeStore"> themeStoreTests = [] {
    using namespace boost::ut;

    "an empty backend is ready at once"_test = [] {
        auto fixture = Fixture::make();
        expect(!fixture.store.isReady());
        fixture.store.refresh();
        expect(fixture.store.isReady());
        expect(fixture.store.list().empty());
    };

    "ready only once every file has been read"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) {
            backend.put("sample.light.yaml", kSampleLight);
            backend.put("sample.dark.yaml", kSampleDark);
            backend.hold = true;
        });
        fixture.store.refresh();
        fixture.store.update();
        expect(!fixture.store.isReady()) << "held reads must not complete";
        fixture.backend->release();
        fixture.store.update();
        expect(fixture.store.isReady());
        const auto list = fixture.store.list();
        expect(list.size() == 1UZ);
        expect(list.front().displayName == "Sample" && list.front().hasLight && list.front().hasDark);
    };

    "themes are found by name and mode, ignoring case and spaces"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.put("sample.light.yaml", kSampleLight); });
        loadAll(fixture.store);
        expect(fixture.store.find("sample", Mode::light) != nullptr);
        expect(fixture.store.find("S a m p l e", Mode::light) != nullptr);
        expect(fixture.store.find("Sample", Mode::dark) == nullptr);
        expect(fixture.store.find("Other", Mode::light) == nullptr);
        const auto list = fixture.store.list();
        expect(list.size() == 1UZ && list.front().hasLight && !list.front().hasDark);
    };

    "invalid and nameless files are reported and skipped"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) {
            backend.put("broken.light.yaml", "schema: 7\nname: Broken\nmode: light\n");
            backend.put("syntax.light.yaml", "schema: 1\nname: [unclosed\n");
            backend.put("nameless.light.yaml", "schema: 1\nmode: light\n");
            backend.put("good.light.yaml", kSampleLight);
        });
        loadAll(fixture.store);
        expect(fixture.store.list().size() == 1UZ);
        expect(hasMessage(fixture.store, "broken.light.yaml"));
        expect(hasMessage(fixture.store, "syntax.light.yaml"));
        expect(hasMessage(fixture.store, "nameless.light.yaml"));
    };

    "a bundled name is listed as '<name> (user)'"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.put("a.light.yaml", "schema: 1\nname: Advanced\nmode: light\n"); });
        loadAll(fixture.store);
        const auto list = fixture.store.list();
        expect(list.size() == 1UZ && list.front().displayName == "Advanced (user)");
        expect(fixture.store.find("Advanced (user)", Mode::light) != nullptr);
        expect(fixture.store.find("Advanced", Mode::light) == nullptr) << "the bundled one is not the store's business";
        expect(hasMessage(fixture.store, "bundled theme"));
        expect(fixture.store.displayNameFor("high-contrast") == "high-contrast (user)");
        expect(fixture.store.displayNameFor("Mine") == "Mine");
    };

    "the newest file wins for a theme and mode"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) {
            backend.put("old.light.yaml", kSampleLight);
            backend.put("new.light.yaml", "schema: 1\nname: Sample\nmode: light\ncolors:\n  window:\n    clear: \"#AABBCC\"\n");
        });
        loadAll(fixture.store);
        expect(fixture.store.list().size() == 1UZ);
        const ParsedTheme* sample = fixture.store.find("Sample", Mode::light);
        expect(sample != nullptr);
        if (sample != nullptr) {
            const auto resolved = resolveTheme(*sample, nullptr);
            expect(resolved.colour("colors.window.clear").value().rgba == Rgba{0xAA, 0xBB, 0xCC, 0xFF});
        }
        expect(hasMessage(fixture.store, "old.light.yaml"));
    };

    "save validates, stores and writes"_test = [] {
        auto fixture = Fixture::make();
        loadAll(fixture.store);
        const std::uint64_t before = fixture.store.generation();

        const auto saved = fixture.store.save(kSampleDark);
        expect(saved.has_value());
        expect(saved && saved->displayName == "Sample" && !saved->replaced);
        expect(fixture.store.isSaving());
        finishSaving(fixture.store);
        expect(fixture.store.generation() > before);
        expect(fixture.backend->files.contains("sample.dark.yaml"));
        expect(fixture.backend->files["sample.dark.yaml"] == kSampleDark);
        expect(fixture.store.find("Sample", Mode::dark) != nullptr);
        expect(fixture.store.contains("Sample", Mode::dark));

        const auto again = fixture.store.save(kSampleDark);
        expect(again.has_value() && again->replaced);
        finishSaving(fixture.store);
        expect(fixture.store.list().size() == 1UZ);
    };

    "save refuses what cannot be a theme"_test = [] {
        auto fixture = Fixture::make();
        loadAll(fixture.store);
        expect(!fixture.store.save("schema: 1\nmode: light\n").has_value()) << "no name";
        expect(!fixture.store.save("schema: 9\nname: X\nmode: light\n").has_value());
        expect(!fixture.store.save("not yaml: [").has_value());
        expect(fixture.backend->files.empty());
        expect(!fixture.store.isSaving());
    };

    "saving over a bundled name keeps the bundled one and saves as (user)"_test = [] {
        auto fixture = Fixture::make();
        loadAll(fixture.store);
        const auto saved = fixture.store.save("schema: 1\nname: Classic\nmode: dark\n");
        expect(saved && saved->displayName == "Classic (user)");
        finishSaving(fixture.store);
        expect(fixture.backend->files.contains("classic-user.dark.yaml"));
    };

    "a failed write is reported"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.failWrites = true; });
        loadAll(fixture.store);
        expect(fixture.store.save(kSampleLight).has_value());
        finishSaving(fixture.store);
        expect(hasMessage(fixture.store, "disk full"));
    };

    "remove deletes both modes"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) {
            backend.put("sample.light.yaml", kSampleLight);
            backend.put("sample.dark.yaml", kSampleDark);
            backend.put("other.light.yaml", "schema: 1\nname: Other\nmode: light\n");
        });
        loadAll(fixture.store);
        expect(fixture.store.list().size() == 2UZ);
        expect(fixture.store.remove("sample"));
        expect(!fixture.backend->files.contains("sample.light.yaml") && !fixture.backend->files.contains("sample.dark.yaml"));
        expect(fixture.backend->files.contains("other.light.yaml"));
        expect(fixture.store.list().size() == 1UZ);
        expect(!fixture.store.remove("sample")) << "already gone";
    };

    "a failed delete is reported"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) {
            backend.put("sample.light.yaml", kSampleLight);
            backend.failRemoves = true;
        });
        loadAll(fixture.store);
        expect(fixture.store.remove("Sample"));
        expect(hasMessage(fixture.store, "cannot delete"));
    };

    "refresh picks up files that appeared meanwhile"_test = [] {
        auto fixture = Fixture::make();
        loadAll(fixture.store);
        expect(fixture.store.list().empty());
        fixture.backend->put("late.light.yaml", "schema: 1\nname: Late\nmode: light\n");
        loadAll(fixture.store);
        expect(fixture.store.list().size() == 1UZ);
    };
};

const boost::ut::suite<"FileIoThemeBackend"> fileIoBackendTests = [] {
    using namespace boost::ut;

    "the default directory follows XDG_CONFIG_HOME, then HOME"_test = [] {
#ifndef __EMSCRIPTEN__
        const char*       oldXdg    = std::getenv("XDG_CONFIG_HOME");
        const char*       oldHome   = std::getenv("HOME");
        const std::string savedXdg  = oldXdg ? oldXdg : "";
        const std::string savedHome = oldHome ? oldHome : "";

        setenv("XDG_CONFIG_HOME", "/tmp/xdg", 1);
        expect(FileIoThemeBackend::defaultDirectory() == std::filesystem::path("/tmp/xdg/opendigitizer/themes"));
        unsetenv("XDG_CONFIG_HOME");
        setenv("HOME", "/tmp/home", 1);
        expect(FileIoThemeBackend::defaultDirectory() == std::filesystem::path("/tmp/home/.config/opendigitizer/themes"));
        unsetenv("HOME");
        expect(FileIoThemeBackend::defaultDirectory().empty());

        if (oldXdg != nullptr) {
            setenv("XDG_CONFIG_HOME", savedXdg.c_str(), 1);
        }
        if (oldHome != nullptr) {
            setenv("HOME", savedHome.c_str(), 1);
        }
#endif
    };

    "themes written through FileIO are listed, read back and deleted"_test = [] {
        const auto directory = makeTemporaryDirectory();
        {
            ThemeStore store(std::make_unique<FileIoThemeBackend>(directory), {"Classic"});
            loadAll(store);
            expect(store.list().empty());
            expect(store.save(kSampleLight).has_value());
            expect(store.save(kSampleDark).has_value());
            finishSaving(store);
            expect(readFile(directory / "sample.light.yaml") == kSampleLight);
            expect(readFile(directory / "sample.dark.yaml") == kSampleDark);
        }
        {
            // a fresh store, as after a restart
            ThemeStore store(std::make_unique<FileIoThemeBackend>(directory), {"Classic"});
            loadAll(store);
            const auto list = store.list();
            expect(list.size() == 1UZ && list.front().displayName == "Sample" && list.front().hasLight && list.front().hasDark);
            expect(store.messages().empty());
            expect(store.remove("Sample"));
            expect(!std::filesystem::exists(directory / "sample.light.yaml"));
            expect(!std::filesystem::exists(directory / "sample.dark.yaml"));
        }
        std::filesystem::remove_all(directory);
    };

    "only yaml files are themes, and a missing directory is an empty store"_test = [] {
        const auto directory = makeTemporaryDirectory();
        {
            std::ofstream(directory / "notes.txt") << "not a theme";
            std::ofstream(directory / "other.yml") << "schema: 1\nname: Other\nmode: dark\n";
        }
        ThemeStore store(std::make_unique<FileIoThemeBackend>(directory), {});
        loadAll(store);
        const auto list = store.list();
        expect(list.size() == 1UZ && list.front().displayName == "Other" && list.front().hasDark);
        std::filesystem::remove_all(directory);

        ThemeStore missing(std::make_unique<FileIoThemeBackend>(directory / "does-not-exist"), {});
        loadAll(missing);
        expect(missing.list().empty());
    };

    "an unreadable theme file is reported, not fatal"_test = [] {
        const auto directory = makeTemporaryDirectory();
        std::ofstream(directory / "empty.yaml") << "";
        ThemeStore store(std::make_unique<FileIoThemeBackend>(directory), {});
        loadAll(store);
        expect(store.list().empty());
        expect(!store.messages().empty());
        std::filesystem::remove_all(directory);
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
