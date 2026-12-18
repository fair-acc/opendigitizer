#include "ThemeTestSupport.hpp"

#include "common/FileIoThemeBackend.hpp"
#include "common/LookAndFeel.hpp"
#include "common/ThemeStore.hpp"

#include <boost/ut.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <thread>

namespace {
using namespace gr::od::theme;
using gr::od::test::kSampleDark;
using gr::od::test::kSampleLight;
using gr::od::test::MemoryThemeBackend;
using gr::od::test::TemporaryDirectory;

struct Fixture {
    MemoryThemeBackend* backend = nullptr; // owned by the store
    ThemeStore          store;

    static Fixture make(const std::function<void(MemoryThemeBackend&)>& prepare = {}) {
        auto memory = std::make_unique<MemoryThemeBackend>();
        if (prepare) {
            prepare(*memory);
        }
        MemoryThemeBackend* raw = memory.get();
        return Fixture{raw, ThemeStore(std::move(memory), {"Default"}, gr::od::LookAndFeel::themeSchema())};
    }
};

[[nodiscard]] bool hasMessage(const ThemeStore& store, std::string_view part) {
    return std::ranges::any_of(store.messages(), [part](std::string_view message) { return message.contains(part); });
}

void loadAll(ThemeStore& store) {
    store.refresh();
    while (!store.isReady()) {
        store.update();
        std::this_thread::yield();
    }
}

void loadExternalAndWait(ThemeStore& store, const std::string& source) {
    store.loadExternal(source);
    while (store.isLoadingExternal(source)) {
        store.update();
        std::this_thread::yield();
    }
}

[[nodiscard]] std::string readFile(const std::filesystem::path& path) {
    std::ifstream     stream(path);
    std::stringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

/// polls the store until the file written through FileIO has its contents
void waitForFile(ThemeStore& store, const std::filesystem::path& path, std::string_view expected) {
    while (readFile(path) != expected) {
        store.update();
        std::this_thread::yield();
    }
}
} // namespace

const boost::ut::suite<"ThemeFileSlug"> themeFileSlugTests = [] {
    using namespace boost::ut;
    "slugs are lower case letters and digits with single hyphens"_test = [] {
        expect(themeFileSlug("High Contrast") == "high-contrast");
        expect(themeFileSlug("  My  Theme!! v2 ") == "my-theme-v2");
        expect(themeFileSlug("Default (user)") == "default-user");
        expect(themeFileSlug("???") == "theme");
        expect(themeFileSlug("") == "theme");
    };
    "theme names compare ignoring case, spaces and hyphens"_test = [] {
        expect(themeKey("High Contrast") == themeKey("high-contrast"));
        expect(themeKey("HighContrast") == themeKey("high_contrast"));
        expect(themeKey("Mine") != themeKey("Default"));
    };
};

const boost::ut::suite<"ThemeStore"> themeStoreTests = [] {
    using namespace boost::ut;

    "a setting is a theme document when it is a path or a URL"_test = [] {
        for (const char* source : {"theme.yaml", "/etc/themes/mine.yml", "./a/b.yaml", "https://example.org/t.yaml", "file:///tmp/t"}) {
            expect(isThemeSource(source)) << source;
        }
        for (const char* name : {"Default", "High Contrast", "yaml", ""}) {
            expect(!isThemeSource(name)) << name;
        }
    };

    "an external theme document is listed and found, never saved, and does not complete a refresh"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.external["/somewhere/ext.yaml"] = kSampleDark; });
        loadExternalAndWait(fixture.store, "/somewhere/ext.yaml");
        expect(!fixture.store.isReady()) << "only refresh() makes the store ready";
        expect(fixture.store.externalThemeName("/somewhere/ext.yaml") == std::optional<std::string>("Sample"));
        expect(fixture.store.find("sample", Mode::Dark) != nullptr);
        expect(fixture.store.find("sample", Mode::Light) == nullptr);
        const auto list = fixture.store.list();
        expect(list.size() == 1UZ && list.front().name == "Sample" && (list.front().dark != nullptr) && !(list.front().light != nullptr));
        expect(!fixture.store.remove("Sample")) << "an external theme cannot be deleted";

        fixture.store.refresh();
        expect(fixture.store.isReady());
        expect(fixture.store.find("sample", Mode::Dark) != nullptr) << "it survives a refresh";
    };

    "an external theme that cannot be read or parsed is reported"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.external["/bad.yaml"] = "schema: 9\nname: X\nmode: dark\n"; });
        loadExternalAndWait(fixture.store, "/missing.yaml");
        loadExternalAndWait(fixture.store, "/bad.yaml");
        expect(!fixture.store.externalThemeName("/missing.yaml").has_value());
        expect(!fixture.store.externalThemeName("/bad.yaml").has_value());
        expect(hasMessage(fixture.store, "/missing.yaml"));
        expect(hasMessage(fixture.store, "/bad.yaml"));
        expect(fixture.store.list().empty());
    };

    "an external theme with a bundled name is listed as '<name> (user)'"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.external["/d.yaml"] = "schema: 1\nname: Default\nmode: light\n"; });
        loadExternalAndWait(fixture.store, "/d.yaml");
        expect(fixture.store.externalThemeName("/d.yaml") == std::optional<std::string>("Default (user)"));
    };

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
        expect(list.front().name == "Sample" && (list.front().light != nullptr) && (list.front().dark != nullptr));
    };

    "storage notices do not complete pending file reads or start another refresh"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) {
            backend.put("sample.light.yaml", kSampleLight);
            backend.put("sample.dark.yaml", kSampleDark);
            backend.readLimit = 1UZ;
            backend.notices.push_back({.fileName = "/themes", .text = std::unexpected("storage denied")});
        });
        fixture.store.refresh();
        fixture.store.update();
        expect(!fixture.store.isReady());
        expect(hasMessage(fixture.store, "storage denied"));
        fixture.store.refresh();
        fixture.store.update();
        expect(fixture.store.isReady());
        expect(fixture.store.contains("Sample", Mode::Light));
        expect(fixture.store.contains("Sample", Mode::Dark));
    };

    "themes are found by name and mode, ignoring case and spaces"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.put("sample.light.yaml", kSampleLight); });
        loadAll(fixture.store);
        expect(fixture.store.find("sample", Mode::Light) != nullptr);
        expect(fixture.store.find("S a m p l e", Mode::Light) != nullptr);
        expect(fixture.store.find("Sample", Mode::Dark) == nullptr);
        expect(fixture.store.find("Other", Mode::Light) == nullptr);
        const auto list = fixture.store.list();
        expect(list.size() == 1UZ && (list.front().light != nullptr) && !(list.front().dark != nullptr));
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
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.put("a.light.yaml", "schema: 1\nname: Default\nmode: light\n"); });
        loadAll(fixture.store);
        const auto list = fixture.store.list();
        expect(list.size() == 1UZ && list.front().name == "Default (user)");
        expect(fixture.store.find("Default (user)", Mode::Light) != nullptr);
        expect(fixture.store.find("Default", Mode::Light) == nullptr) << "the bundled one is not the store's business";
        expect(hasMessage(fixture.store, "bundled theme"));
        expect(fixture.store.displayNameFor("default") == "default (user)");
        expect(fixture.store.displayNameFor("Mine") == "Mine");
    };

    "literal user suffixes do not collide with renamed bundled themes"_test = [] {
        auto fixture = Fixture::make();
        loadAll(fixture.store);
        for (const char* name : {"Default", "Default (user)", "Default (user) (user)"}) {
            const auto saved = fixture.store.save(std::format("schema: 1\nname: {}\nmode: light\n", name));
            expect(saved.has_value() && !saved->replaced);
        }
        fixture.store.update();
        loadAll(fixture.store);
        expect(fixture.store.list().size() == 3UZ);
        for (const char* name : {"Default (user)", "Default (user) (user)", "Default (user) (user) (user)"}) {
            expect(fixture.store.contains(name, Mode::Light)) << name;
        }
    };

    "the newest file wins for a theme and mode"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) {
            backend.put("old.light.yaml", kSampleLight);
            backend.put("new.light.yaml", "schema: 1\nname: Sample\nmode: light\npalette:\n  window:\n    clear: \"#AABBCC\"\n");
        });
        loadAll(fixture.store);
        expect(fixture.store.list().size() == 1UZ);
        const ParsedTheme* sample = fixture.store.find("Sample", Mode::Light);
        expect(sample != nullptr);
        if (sample != nullptr) {
            const auto resolved = resolveTheme(*sample, nullptr);
            expect(resolved.colour("palette.window.clear").value().rgba == Rgba{0xAA, 0xBB, 0xCC, 0xFF});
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
        fixture.store.update(); // delivers the result of the write
        expect(fixture.store.generation() > before);
        expect(fixture.backend->files.contains("sample.dark.yaml"));
        expect(fixture.backend->files["sample.dark.yaml"] == kSampleDark);
        expect(fixture.store.find("Sample", Mode::Dark) != nullptr);
        expect(fixture.store.contains("Sample", Mode::Dark));

        const auto again = fixture.store.save(kSampleDark);
        expect(again.has_value() && again->replaced);
        fixture.store.update(); // delivers the result of the write
        expect(fixture.store.list().size() == 1UZ);
    };

    "save refuses what cannot be a theme"_test = [] {
        auto fixture = Fixture::make();
        loadAll(fixture.store);
        expect(!fixture.store.save("schema: 1\nmode: light\n").has_value()) << "no name";
        expect(!fixture.store.save("schema: 9\nname: X\nmode: light\n").has_value());
        expect(!fixture.store.save("not yaml: [").has_value());
        expect(fixture.backend->files.empty());
    };

    "distinct identities with colliding slugs keep separate files"_test = [] {
        auto fixture = Fixture::make();
        loadAll(fixture.store);
        for (const std::string name : {"A.B", "A/B", "???", "!!!"}) {
            const auto saved = fixture.store.save(std::format("schema: 1\nname: \"{}\"\nmode: light\n", name));
            expect(saved.has_value() && !saved->replaced);
        }
        fixture.store.update();
        expect(fixture.backend->files.size() == 4UZ);
        loadAll(fixture.store);
        for (const char* name : {"A.B", "A/B", "???", "!!!"}) {
            expect(fixture.store.contains(name, Mode::Light)) << name;
        }
    };

    "refresh waits for pending saves before replacing the cache"_test = [] {
        auto fixture = Fixture::make();
        loadAll(fixture.store);
        fixture.backend->hold = true;
        expect(fixture.store.save(kSampleLight).has_value());
        expect(fixture.backend->files.empty());
        fixture.store.refresh();
        fixture.store.update();
        expect(fixture.store.contains("Sample", Mode::Light));
        fixture.backend->release();
        fixture.store.update();
        expect(!fixture.store.isReady());
        fixture.store.update();
        expect(fixture.store.isReady());
        expect(fixture.store.contains("Sample", Mode::Light));
        expect(fixture.backend->files.at("sample.light.yaml") == kSampleLight);
    };

    "a new theme does not overwrite an invalid file with the same slug"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.put("sample.light.yaml", "not a theme"); });
        loadAll(fixture.store);
        expect(fixture.store.save(kSampleLight).has_value());
        fixture.store.update();
        expect(fixture.backend->files.at("sample.light.yaml") == "not a theme");
        expect(fixture.backend->files.at("sample-2.light.yaml") == kSampleLight);
        loadAll(fixture.store);
        expect(fixture.store.contains("Sample", Mode::Light));
    };

    "replacing an imported file keeps its filename and deleting it persists"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.put("manual.yaml", kSampleLight); });
        loadAll(fixture.store);
        const std::string replacement = "schema: 1\nname: Sample\nmode: light\nstyle:\n  imgui:\n    windowRounding: 3\n";
        const auto        saved       = fixture.store.save(replacement);
        expect(saved.has_value() && saved->replaced);
        fixture.store.update();
        expect(fixture.backend->files.size() == 1UZ);
        expect(fixture.backend->files.at("manual.yaml") == replacement);
        expect(fixture.store.remove("Sample"));
        loadAll(fixture.store);
        expect(fixture.backend->files.empty());
        expect(!fixture.store.contains("Sample", Mode::Light));
    };

    "deleting a theme removes its older duplicate files too"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) {
            backend.put("old.yaml", kSampleLight);
            backend.put("new.yaml", kSampleLight);
        });
        loadAll(fixture.store);
        expect(fixture.store.list().size() == 1UZ);
        expect(fixture.store.remove("Sample"));
        loadAll(fixture.store);
        expect(fixture.backend->files.empty());
        expect(fixture.store.list().empty());
    };

    "generated filenames stay within filesystem limits for long names"_test = [] {
        auto fixture = Fixture::make();
        loadAll(fixture.store);
        expect(fixture.store.save(std::format("schema: 1\nname: {}\nmode: light\n", std::string(300UZ, 'a'))).has_value());
        fixture.store.update();
        expect(fixture.backend->files.size() == 1UZ);
        expect(fixture.backend->files.begin()->first.size() < 255UZ);
        loadAll(fixture.store);
        expect(fixture.store.list().size() == 1UZ);
    };

    "saving over a bundled name keeps the bundled one and saves as (user)"_test = [] {
        auto fixture = Fixture::make();
        loadAll(fixture.store);
        const auto saved = fixture.store.save("schema: 1\nname: Default\nmode: dark\n");
        expect(saved && saved->displayName == "Default (user)");
        fixture.store.update(); // delivers the result of the write
        expect(fixture.backend->files.contains("default-user.dark.yaml"));
    };

    "a failed write is reported"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.failWrites = true; });
        loadAll(fixture.store);
        expect(fixture.store.save(kSampleLight).has_value());
        fixture.store.update(); // delivers the result of the write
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
        expect(!fixture.store.remove("Sample"));
        expect(hasMessage(fixture.store, "cannot delete"));
        expect(fixture.store.contains("Sample", Mode::Light));
    };

    "refresh picks up files that appeared meanwhile"_test = [] {
        auto fixture = Fixture::make();
        loadAll(fixture.store);
        expect(fixture.store.list().empty());
        fixture.backend->put("late.light.yaml", "schema: 1\nname: Late\nmode: light\n");
        loadAll(fixture.store);
        expect(fixture.store.list().size() == 1UZ);
    };

    "the remembered theme selection is restored by the next store and is not listed as a theme"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.put("sample.dark.yaml", kSampleDark); });
        loadAll(fixture.store);
        expect(!fixture.store.rememberedSelection().has_value());
        fixture.store.rememberSelection({.name = "Sample", .mode = Mode::Dark});
        fixture.store.update();
        expect(fixture.backend->files.contains(kThemeSelectionFileName));

        auto restarted = Fixture::make([&fixture](MemoryThemeBackend& backend) { backend.files = fixture.backend->files; });
        loadAll(restarted.store);
        expect(restarted.store.rememberedSelection() == std::optional(ThemeSelection{.name = "Sample", .mode = Mode::Dark}));
        expect(restarted.store.list().size() == 1UZ);
        expect(restarted.store.messages().empty());
    };

    "a store with only a remembered selection becomes ready, and an unreadable selection is reported"_test = [] {
        auto fixture = Fixture::make([](MemoryThemeBackend& backend) { backend.put(std::string(kThemeSelectionFileName), "name: LCARS\nmode: light\n"); });
        loadAll(fixture.store);
        expect(fixture.store.rememberedSelection() == std::optional(ThemeSelection{.name = "LCARS", .mode = Mode::Light}));
        expect(fixture.store.list().empty());

        auto broken = Fixture::make([](MemoryThemeBackend& backend) { backend.put(std::string(kThemeSelectionFileName), "name: LCARS\nmode: sepia\n"); });
        loadAll(broken.store);
        expect(!broken.store.rememberedSelection().has_value());
        expect(hasMessage(broken.store, kThemeSelectionFileName));
    };
};

const boost::ut::suite<"FileIoThemeBackend"> fileIoBackendTests = [] {
    using namespace boost::ut;

    "test directories are private, distinct and removed at scope exit"_test = [] {
        std::filesystem::path removed;
        {
            const TemporaryDirectory first;
            const TemporaryDirectory second;
            expect(first.path != second.path);
            const auto permissions = std::filesystem::status(first.path).permissions();
            expect((permissions & (std::filesystem::perms::group_all | std::filesystem::perms::others_all)) == std::filesystem::perms::none);
            std::ofstream(first.path / "child.txt") << "owned by this test";
            removed = first.path;
        }
        expect(!std::filesystem::exists(removed));
    };

    "the default directory follows XDG_CONFIG_HOME, then HOME"_test = [] {
#ifndef __EMSCRIPTEN__
        const char*       oldXdg    = std::getenv("XDG_CONFIG_HOME");
        const char*       oldHome   = std::getenv("HOME");
        const bool        hadXdg    = oldXdg != nullptr;
        const bool        hadHome   = oldHome != nullptr;
        const std::string savedXdg  = oldXdg ? oldXdg : "";
        const std::string savedHome = oldHome ? oldHome : "";

        setenv("XDG_CONFIG_HOME", "/tmp/xdg", 1);
        expect(FileIoThemeBackend::defaultDirectory() == std::filesystem::path("/tmp/xdg/opendigitizer/themes"));
        unsetenv("XDG_CONFIG_HOME");
        setenv("HOME", "/tmp/home", 1);
        expect(FileIoThemeBackend::defaultDirectory() == std::filesystem::path("/tmp/home/.config/opendigitizer/themes"));
        unsetenv("HOME");
        expect(FileIoThemeBackend::defaultDirectory().empty());

        if (hadXdg) {
            setenv("XDG_CONFIG_HOME", savedXdg.c_str(), 1);
        }
        if (hadHome) {
            setenv("HOME", savedHome.c_str(), 1);
        }
#endif
    };

    "themes written through FileIO are listed, read back and deleted"_test = [] {
        const TemporaryDirectory temporary;
        const auto&              directory = temporary.path;
        {
            ThemeStore store(std::make_unique<FileIoThemeBackend>(directory), {"Default"}, gr::od::LookAndFeel::themeSchema());
            loadAll(store);
            expect(store.list().empty());
            expect(store.save(kSampleLight).has_value());
            expect(store.save(kSampleDark).has_value());
            waitForFile(store, directory / "sample.light.yaml", kSampleLight);
            waitForFile(store, directory / "sample.dark.yaml", kSampleDark);
        }
        {
            // a fresh store, as after a restart
            ThemeStore store(std::make_unique<FileIoThemeBackend>(directory), {"Default"}, gr::od::LookAndFeel::themeSchema());
            loadAll(store);
            const auto list = store.list();
            expect(list.size() == 1UZ && list.front().name == "Sample" && (list.front().light != nullptr) && (list.front().dark != nullptr));
            expect(store.messages().empty());
            expect(store.remove("Sample"));
            expect(!std::filesystem::exists(directory / "sample.light.yaml"));
            expect(!std::filesystem::exists(directory / "sample.dark.yaml"));
        }
    };

    "a theme selection written through FileIO is restored after a restart"_test = [] {
        const TemporaryDirectory temporary;
        const auto               path = temporary.path / kThemeSelectionFileName;
        {
            ThemeStore store(std::make_unique<FileIoThemeBackend>(temporary.path), {"Default"}, gr::od::LookAndFeel::themeSchema());
            loadAll(store);
            store.rememberSelection({.name = "Neon Dusk", .mode = Mode::Dark});
            while (!readFile(path).contains("dark")) {
                store.update();
                std::this_thread::yield();
            }
        }
        ThemeStore store(std::make_unique<FileIoThemeBackend>(temporary.path), {"Default"}, gr::od::LookAndFeel::themeSchema());
        loadAll(store);
        expect(store.rememberedSelection() == std::optional(ThemeSelection{.name = "Neon Dusk", .mode = Mode::Dark}));
        expect(store.list().empty());
        expect(store.messages().empty());
    };

    "writes to one file are ordered and deletion waits for their completion"_test = [] {
        const TemporaryDirectory temporary;
        const auto&              directory = temporary.path;
        FileIoThemeBackend       backend(directory);
        backend.beginWrite("ordered.light.yaml", kSampleLight);
        const std::string replacement = "schema: 1\nname: Sample\nmode: light\nstyle:\n  imgui:\n    windowRounding: 3\n";
        backend.beginWrite("ordered.light.yaml", replacement);
        expect(!backend.removeFile("ordered.light.yaml"));
        std::vector<ThemeBackend::ReadResult>  reads;
        std::vector<ThemeBackend::WriteResult> writes;
        while (writes.size() < 2UZ) {
            backend.poll(reads, writes);
            std::this_thread::yield();
        }
        expect(!writes[0].error && !writes[1].error);
        expect(readFile(directory / "ordered.light.yaml") == replacement);
        expect(backend.removeFile("ordered.light.yaml"));
        expect(!std::filesystem::exists(directory / "ordered.light.yaml"));
    };

    "an external theme is read from an absolute path outside the themes directory"_test = [] {
        const TemporaryDirectory themesDirectory;
        const TemporaryDirectory elsewhereDirectory;
        const auto&              themes    = themesDirectory.path;
        const auto&              elsewhere = elsewhereDirectory.path;
        const auto               document  = elsewhere / "custom.yaml";
        std::ofstream(document) << kSampleLight;

        ThemeStore store(std::make_unique<FileIoThemeBackend>(themes), {"Default"}, gr::od::LookAndFeel::themeSchema());
        loadExternalAndWait(store, document.string());
        expect(store.externalThemeName(document.string()) == std::optional<std::string>("Sample"));
        expect(store.find("Sample", Mode::Light) != nullptr);
        expect(!std::filesystem::exists(themes / "custom.yaml")) << "nothing is copied into the themes directory";
    };

    "only yaml files are themes, and a missing directory is an empty store"_test = [] {
        const TemporaryDirectory temporary;
        const auto&              directory = temporary.path;
        {
            std::ofstream(directory / "notes.txt") << "not a theme";
            std::ofstream(directory / "other.yml") << "schema: 1\nname: Other\nmode: dark\n";
        }
        ThemeStore store(std::make_unique<FileIoThemeBackend>(directory), {}, gr::od::LookAndFeel::themeSchema());
        loadAll(store);
        const auto list = store.list();
        expect(list.size() == 1UZ && list.front().name == "Other" && (list.front().dark != nullptr));
        std::filesystem::remove_all(directory);

        ThemeStore missing(std::make_unique<FileIoThemeBackend>(directory / "does-not-exist"), {}, gr::od::LookAndFeel::themeSchema());
        loadAll(missing);
        expect(missing.list().empty());
    };

    "oversized theme files stop at the input byte limit"_test = [] {
        const TemporaryDirectory temporary;
        const auto&              directory = temporary.path;
        std::ofstream(directory / "oversized.yaml") << kSampleLight << '#' << std::string(kMaxThemeBytes, 'x');
        ThemeStore store(std::make_unique<FileIoThemeBackend>(directory), {}, gr::od::LookAndFeel::themeSchema());
        loadAll(store);
        expect(store.list().empty());
        expect(hasMessage(store, "byte limit"));
    };

    "an unreadable theme file is reported, not fatal"_test = [] {
        const TemporaryDirectory temporary;
        const auto&              directory = temporary.path;
        std::ofstream(directory / "empty.yaml") << "";
        ThemeStore store(std::make_unique<FileIoThemeBackend>(directory), {}, gr::od::LookAndFeel::themeSchema());
        loadAll(store);
        expect(store.list().empty());
        expect(!store.messages().empty());
    };
};

int main() { return boost::ut::cfg<>.run({.report_errors = true}) ? 1 : 0; }
