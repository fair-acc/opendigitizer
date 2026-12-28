# Built-in mono face

Markdown code and fenced diagrams are set in Liberation Mono, release 2.1.5, under SIL OFL 1.1 (`LICENSE.txt`).
It covers Latin, Greek and Cyrillic, and the light and double box-drawing lines.
The file mirrors gr4-present's `assets/liberation/` exactly, so a block description reads the same in both:
the release's own, unmodified (a subset would be a Modified Version, which the OFL forbids to carry the reserved name),
gzipped once, by hand, so the binary carries 179 kB rather than 320 kB:

```sh
gzip -9 -n -c LiberationMono-Regular.ttf > src/ui/assets/liberation/LiberationMono-Regular.ttf.gz
```

`-n` leaves out the name and time stamp, so the output is reproducible.
The UI inflates it once at start with GR4's `gr::compression::decompress`.

OFL 1.1 is compatible with this project's LGPL-3.0.
