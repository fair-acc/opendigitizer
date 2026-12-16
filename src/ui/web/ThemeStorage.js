addToLibrary({
  $odThemeStorage: {
    prefix: "opendigitizer.theme.",
    documents: {},
    checkedName: function (name) {
      if (!/^[^/\\\0]+\.ya?ml$/.test(name) || lengthBytesUTF8(name) > 255) {
        throw new Error("invalid theme filename");
      }
      return name;
    },
    restore: function (directory, maxBytes) {
      const storage = globalThis.localStorage;
      FS.mkdirTree(directory);
      let firstError;
      for (let i = 0; i < storage.length; ++i) {
        const key = storage.key(i);
        if (!key.startsWith(this.prefix)) continue;
        try {
          const name = this.checkedName(key.slice(this.prefix.length));
          const text = storage.getItem(key);
          if (lengthBytesUTF8(text) > maxBytes)
            throw new Error("stored theme exceeds the byte limit");
          FS.writeFile(`${directory}/${name}`, text);
          this.documents[name] = text;
        } catch (error) {
          firstError ??= error;
        }
      }
      if (firstError) throw firstError;
    },
    store: function (directory, name, maxBytes) {
      this.checkedName(name);
      const text = FS.readFile(`${directory}/${name}`, { encoding: "utf8" });
      if (lengthBytesUTF8(text) > maxBytes)
        throw new Error("theme exceeds the byte limit");
      const storage = globalThis.localStorage;
      const current = storage.getItem(this.prefix + name);
      if (current !== (this.documents[name] ?? null) && current !== text) {
        throw new Error("theme changed in another tab; reload before saving");
      }
      storage.setItem(this.prefix + name, text);
      this.documents[name] = text;
    },
    remove: function (name) {
      this.checkedName(name);
      const storage = globalThis.localStorage;
      const current = storage.getItem(this.prefix + name);
      if (current !== null && current !== (this.documents[name] ?? null)) {
        throw new Error("theme changed in another tab; reload before deleting");
      }
      storage.removeItem(this.prefix + name);
      delete this.documents[name];
    },
  },
  odRestoreThemes__deps: [
    "$odThemeStorage",
    "$FS",
    "$UTF8ToString",
    "$stringToNewUTF8",
    "$lengthBytesUTF8",
  ],
  odRestoreThemes: function (directory, maxBytes) {
    try {
      odThemeStorage.restore(UTF8ToString(directory), maxBytes);
      return 0;
    } catch (error) {
      return stringToNewUTF8(`cannot restore browser themes: ${error.message}`);
    }
  },
  odStoreTheme__deps: [
    "$odThemeStorage",
    "$FS",
    "$UTF8ToString",
    "$stringToNewUTF8",
    "$lengthBytesUTF8",
  ],
  odStoreTheme: function (directory, fileName, maxBytes) {
    try {
      odThemeStorage.store(
        UTF8ToString(directory),
        UTF8ToString(fileName),
        maxBytes,
      );
      return 0;
    } catch (error) {
      return stringToNewUTF8(`cannot persist browser theme: ${error.message}`);
    }
  },
  odDeleteTheme__deps: [
    "$odThemeStorage",
    "$UTF8ToString",
    "$stringToNewUTF8",
    "$lengthBytesUTF8",
  ],
  odDeleteTheme: function (fileName) {
    try {
      odThemeStorage.remove(UTF8ToString(fileName));
      return 0;
    } catch (error) {
      return stringToNewUTF8(`cannot delete browser theme: ${error.message}`);
    }
  },
});
