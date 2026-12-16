import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
import {test} from "node:test";
import {runInNewContext} from "node:vm";

const source = readFileSync(
    new URL("../../web/ThemeStorage.js", import.meta.url),
    "utf8",
);
const prefix = "opendigitizer.theme.";
const yaml = "schema: 1\nname: Sample\nmode: light\n";
const maxBytes = 65536;

function fixture(entries = [], localStorageGetter) {
    const persisted = new Map(entries);
    const files = new Map();
    const storage = {
        get length() {
            return persisted.size;
        },
        key(index) {
            return [...persisted.keys()][index] ?? null;
        },
        getItem(key) {
            return persisted.has(key) ? persisted.get(key) : null;
        },
        setItem(key, value) {
            persisted.set(key, String(value));
        },
        removeItem(key) {
            persisted.delete(key);
        },
    };
    let library;
    const context = {
        FS: {
            mkdirTree() {},
            readFile(path) {
                if (!files.has(path)) {
                    throw new Error(`ENOENT: ${path}`);
                }
                return files.get(path);
            },
            writeFile(path, value) {
                files.set(path, String(value));
            },
        },
        UTF8ToString: (value) => value,
        stringToNewUTF8: (value) => value,
        lengthBytesUTF8: (value) => Buffer.byteLength(value, "utf8"),
        addToLibrary(value) {
            library = value;
        },
    };

    runInNewContext(source, context);
    if (localStorageGetter) {
        context.localStorage = new Proxy({}, {
            get() {
                return localStorageGetter();
            },
        });
    } else {
        context.localStorage = storage;
    }
    context.odThemeStorage = library.$odThemeStorage;
    return {persisted, files, storage, context, library};
}

test("a saved theme is restored by a fresh application instance and deletion survives another reload", () => {
    const first = fixture();
    first.files.set("/themes/sample.light.yaml", yaml);
    assert.equal(
        first.library.odStoreTheme("/themes", "sample.light.yaml", maxBytes),
        0,
    );
    const reloaded = fixture(first.persisted);
    assert.equal(reloaded.library.odRestoreThemes("/themes", maxBytes), 0);
    assert.equal(reloaded.files.get("/themes/sample.light.yaml"), yaml);
    assert.equal(reloaded.library.odDeleteTheme("sample.light.yaml"), 0);
    const afterDelete = fixture(reloaded.persisted);
    assert.equal(afterDelete.library.odRestoreThemes("/themes", maxBytes), 0);
    assert.equal(afterDelete.files.size, 0);
});

test("storage failures are reported without terminating the application", () => {
    const f = fixture();
    f.files.set("/themes/sample.light.yaml", yaml);
    f.storage.setItem = () => {
        throw new Error("quota exceeded");
    };
    assert.match(
        f.library.odStoreTheme("/themes", "sample.light.yaml", maxBytes),
        /quota exceeded/,
    );
    assert.equal(f.persisted.size, 0);
    f.storage.removeItem = () => {
        throw new Error("storage disabled");
    };
    assert.match(
        f.library.odDeleteTheme("sample.light.yaml"),
        /storage disabled/,
    );

    const denied = fixture([], () => {
        throw new Error("storage denied");
    });
    assert.match(
        denied.library.odRestoreThemes("/themes", maxBytes),
        /storage denied/,
    );
});

test("restoration rejects path escapes and oversized documents while keeping valid themes", () => {
    const f = fixture([
        [prefix + "../escape.yaml", yaml],
        [prefix + "..\\escape.yaml", yaml],
        [prefix + "/absolute.yaml", yaml],
        [prefix + "bad\0name.yaml", yaml],
        [prefix + "huge.yaml", "é".repeat(maxBytes)],
        [prefix + "sample.light.yaml", yaml],
        ["unrelated.setting", "retained"],
    ]);
    assert.match(
        f.library.odRestoreThemes("/themes", maxBytes),
        /cannot restore/,
    );
    assert.deepEqual([...f.files], [["/themes/sample.light.yaml", yaml]]);
    assert.equal(f.persisted.get("unrelated.setting"), "retained");
});

test("writes reject unsafe names and enforce the byte limit before changing storage", () => {
    const f = fixture();
    for (const name of [
        "../escape.yaml",
        String.raw`x\escape.yml`,
        "not-a-theme.txt",
        "x".repeat(256) + ".yaml",
    ]) {
        assert.match(
            f.library.odStoreTheme("/themes", name, maxBytes),
            /invalid theme filename/,
        );
        assert.match(f.library.odDeleteTheme(name), /invalid theme filename/);
    }
    f.files.set("/themes/large.yaml", "x".repeat(maxBytes + 1));
    assert.match(
        f.library.odStoreTheme("/themes", "large.yaml", maxBytes),
        /byte limit/,
    );
    assert.equal(f.persisted.size, 0);
});

test("saving one theme keeps other tabs' themes and unrelated settings", () => {
    const f = fixture([
        [prefix + "other.yml", yaml],
        ["unrelated.setting", "retained"],
    ]);
    f.files.set("/themes/sample.light.yaml", yaml);
    assert.equal(
        f.library.odStoreTheme("/themes", "sample.light.yaml", maxBytes),
        0,
    );
    assert.equal(f.persisted.get(prefix + "other.yml"), yaml);
    assert.equal(f.persisted.get("unrelated.setting"), "retained");
});

test("another tab's changes cannot silently overwrite a colliding filename", () => {
    const first = fixture();
    const second = fixture();
    second.context.localStorage = first.storage;
    first.files.set("/themes/a-b.light.yaml", yaml);
    const other = yaml.replace("Sample", "Other");
    second.files.set("/themes/a-b.light.yaml", other);
    assert.equal(
        first.library.odStoreTheme("/themes", "a-b.light.yaml", maxBytes),
        0,
    );
    assert.match(
        second.library.odStoreTheme("/themes", "a-b.light.yaml", maxBytes),
        /another tab/,
    );
    assert.match(second.library.odDeleteTheme("a-b.light.yaml"), /another tab/);
    assert.equal(first.persisted.get(prefix + "a-b.light.yaml"), yaml);
});
