# Pango with a shaping cache (fork)

A fork of [GNOME Pango](https://gitlab.gnome.org/GNOME/pango) with one change: a
`PangoLayout` keeps its shaped text when only its width changes. The default branch,
`shape-cache` (tag `shape-cache-3`; `shape-cache-2` is the version without point 4, `shape-cache-1` the first version), is upstream `main` at
[9902da6](https://gitlab.gnome.org/GNOME/pango/-/commit/9902da6570a85ad8f2dae49798aebb9107d04985)
plus that change and this section. `main` follows upstream unchanged. Upstream's own
README follows below.

## Why

It was made for [gtk-smth](https://github.com/iboalali/gtk-smth), animated layouts for
GTK4 apps, where text re-wraps on every frame while a card changes width. Stock Pango
itemizes and shapes the whole paragraph again at every new width, although only line
breaking depends on it. Upstream `main` (unreleased 1.59) already shapes each item once
per layout pass (Christian Hergert's work, [MR !933](https://gitlab.gnome.org/GNOME/pango/-/merge_requests/933) and
follow-ups), but still starts over at each new width, and doesn't reuse glyphs for
ellipsized text.

## What it changes

In `pango/pango-layout.c` and `pango/pango-layout-private.h`:

1. **The shaped paragraph is kept across width changes.** Setters that only affect line
   breaking (`width`, `height`, `wrap`, `indent`, `justify`, `justify_last_line`,
   `alignment`, `ellipsize`) keep the cached items and glyphs; every other change (text,
   attributes, font, tabs, single-paragraph mode, auto-dir, context, font map) drops them,
   as before. Tabs, line fragments and items that need a hyphen are never cached.
2. **Glyph reuse when ellipsizing**, so an ellipsized layout's last line is cut from the
   shaped item instead of being shaped again.
3. **More kept across widths** (since `shape-cache-2`, also in `pango/ellipsize.c`): each
   item's logical widths and glyph boundaries, and the shaped ellipsis "…" for each
   attribute range; byte offsets are followed while walking break opportunities instead
   of counted from the item start each time; and `pango_layout_copy` gives the copy the
   cache when the context hasn't changed. GtkLabel measures each new width on a copy of
   its layout, which before this started from scratch.
4. **Glyph extents kept** (since `shape-cache-3`): a layout that is laid out again at
   other widths keeps the extents of the glyphs it asked its fonts for (a small table per
   font, at most 1024 glyphs each), so the extents of every run at the end of a re-layout
   no longer ask the font for each glyph. Same arithmetic, same results; dropped with the
   rest of the cache, given to copies.

No public API or ABI change; a GTK built against stock Pango runs against this build
unchanged. `PANGO_SHAPE_CACHE=0` and `PANGO_ELLIPSIZE_REUSE=0` switch the two parts off (`PANGO_SHAPE_CACHE=0` also switches off points 3 and 4).

### Additional large-text optimizations (`large-text` branch)

Built on top of `shape-cache`, targeting windows with hundreds to thousands of live text fields and long documents at 120 Hz (8.33 ms frame budget). Each part has its own environment variable switch (`=0` disables it):

5. **Faster itemizing and $O(N)$ paragraph offsets (`PANGO_ITEMIZE_FAST=0`)** in `pango/itemize.c` and `pango/pango-layout.c`: passes the running character offset into itemization to avoid rescanning from the start of the text on every paragraph, uses binary search in `shape_cache_lookup()`, adds a pure-ASCII horizontal itemization fast path (skipping FriBidi, script, emoji, and width iterators), and uses a lock-free 128-entry ASCII array plus a mutex-protected hash table in `FontCache`.
6. **Bounded per-fontmap shaping cache and HarfBuzz sub-font reuse (`PANGO_GLOBAL_SHAPE_CACHE=0`)** in `pango/shape.c`: shares shaped `PangoGlyphString` results across layouts belonging to the same `PangoFontMap` via a sharded 4-way set-associative LRU cache (16 shards, 4096 slots, 4 MB hard cap per font map, freed with the font map, invalidated on font map serial changes). Keys include the item text, up to 8 codepoints of pre/post shaping context, font, language, script, bidi level, gravity, flags (including hyphenation flags), show flags, and normalized OpenType features. Also caches immutable `hb_font_t` sub-fonts and `font_has_color()` per `PangoFont`.
7. **Faster break computation (`PANGO_BREAK_FAST=0`)** in `pango/break.c`: uses a shifted 2-character lookahead in `default_break()` (halving UTF-8 decodes and `g_unichar_break_type()` lookups), a lazily populated 128-entry ASCII property table, inline ASCII decoding, and an exact fast path for consecutive ASCII letters inside Latin words.
8. **Per-font lock-free-read glyph extents cache and cached paragraph boundaries (`PANGO_FONT_EXTENTS_CACHE=0`)** in `pango/pango-layout.c`: replaces per-layout glyph extents tables with one lock-free-read open-addressed table (64 to 1024 entries, retired on growth until font finalization) stored on each `PangoFont`, speeding up first layout and rebinds as well as width changes while eliminating per-layout extents memory. Caches paragraph boundaries and resolved base directions in `item_cache`, and skips eager `item_cache`/`glyph_cache` copies when `layout->width < 0`.
9. **Direct layout drawing walk and clipped line skipping (`PANGO_DRAW_FAST=0`)** in `pango/pango-layout.c`, `pango/pango-renderer.c`, and `pango/pangocairo-render.c`: walks layout lines directly inside `pango_renderer_draw_layout()` without allocating a `PangoLayoutIter`, ref/unrefing every line, or scanning run widths when decorations are absent. In `_pango_cairo_do_layout()`, skips lines outside `cairo_clip_extents()` for horizontal layouts with more than 4 lines and no context matrix.
10. **Deferred logical widths and fast 1:1 width/paragraph scans (`PANGO_LAYOUT_FAST=0`)** in `pango/pango-layout.c`, `pango/pango-glyph-item.c`, and `pango/pango-utils.c`: defers `compute_log_widths()` on the last item of a line, adds a 1:1 LTR fast path in `pango_glyph_item_get_logical_widths()`, and scans raw bytes for `\n`, `\r`, and `0xE2` in `pango_find_paragraph_boundary()`.

## Numbers

### Ryzen AI 7 PRO 350 laptop, `large-text` at 120 Hz

Measured on 2026-12-25 on AMD Ryzen AI 7 PRO 350 with Radeon 860M (8 cores / 16 threads), Ubuntu 26.04, GTK 4.22.4, libadwaita 1.9.1, GLib 2.88.0, HarfBuzz 12.3.2, Cairo 1.18.4, GCC 15.2.0. Release builds (`meson setup _build-large-text --buildtype=release`) of `large-text` and `shape-cache` (`adc7353c`) loaded via `LD_LIBRARY_PATH` without installing, compared against system Pango 1.57.0. Every GTK run verified `/proc/<pid>/maps` to confirm the expected `libpango-1.0.so` was mapped.

#### Real GTK4 at 120 Hz (`headless.sh -s 2560x1600@120`, Vulkan renderer, 3 interleaved rounds)

`expensive`, `tiles-prototype`, and `long-list` ran for 10 s per run (`SMTH_SEED=7 SMTH_BENCH=10`) with load average 0.77-3.12 (idle). The standalone 600-label + 16-`GtkEntry` + 4-`GtkTextView` window (`many-fields`, load 3.24-3.80) measured first appearance, 20 full rebinds of all widgets, 120 frames of scrolling, and 120 frames of animating a `GtkPaned` divider width. Medians (min-max across 3 rounds), wall time in ms per frame:

| Benchmark | Pango | fps | p50 | p95 | p99 | max | > 8.33 ms | > 16.7 ms |
|---|---|---|---|---|---|---|---|---|
| `expensive` Exact (~600 labels) | 1.57 | 79.1 | 1.07 | 20.91 | 27.80 | 34.30 | 281 (281-281) | 225 (221-241) |
| `expensive` Exact (~600 labels) | `shape-cache` | 118.5 | 1.24 | 8.89 | 10.66 | 13.63 | 84 (64-89) | 0 |
| `expensive` Exact (~600 labels) | `large-text` | **119.4** | **1.17** | **7.99** | **10.02** | 14.07 | **42 (39-51)** | **0** |
| `tiles-prototype` Exact (34 cards) | 1.57 | 119.1 | 1.31 | 3.21 | 3.98 | 6.76 | 0 | 0 |
| `tiles-prototype` Exact (34 cards) | `shape-cache` | 119.1 | 1.11 | 2.40 | 3.05 | 4.00 | 0 | 0 |
| `tiles-prototype` Exact (34 cards) | `large-text` | 119.1 | **1.06** | **2.39** | **2.85** | 4.62 | **0** | **0** |
| `long-list` list (5000 items) | 1.57 | 116.8 | 0.89 | 2.61 | 11.07 | 27.31 | 31 (30-33) | 5 (4-6) |
| `long-list` list (5000 items) | `shape-cache` | 116.7 | 1.02 | 2.24 | 12.01 | 24.38 | 32 (28-32) | 5 (3-6) |
| `long-list` list (5000 items) | `large-text` | 116.9 | 1.03 | 2.32 | **10.95** | 25.05 | **28 (27-32)** | 5 (4-5) |
| `long-list` grid (5000 items) | 1.57 | 106.0 | 1.75 | 7.25 | 37.57 | 74.46 | 35 (35-36) | 30 (28-31) |
| `long-list` grid (5000 items) | `shape-cache` | 107.9 | 1.67 | 6.36 | 33.04 | 62.72 | 32 (31-33) | 29 (28-30) |
| `long-list` grid (5000 items) | `large-text` | **108.1** | 1.77 | **5.89** | **31.45** | **59.97** | 33 (29-41) | 29 (28-31) |
| `many-fields` appear (first frame) | 1.57 | - | 0.54 | 2.35 | 2.35 | 181.91 | 1 | 1 |
| `many-fields` appear (first frame) | `shape-cache` | - | 0.33 | 2.80 | 2.80 | 130.43 | 1 | 1 |
| `many-fields` appear (first frame) | `large-text` | - | 0.37 | **1.75** | **1.75** | **70.44** | 1 | 1 |
| `many-fields` rebind (20x all 620 widgets) | 1.57 | - | 2.32 | 169.57 | 170.38 | 171.93 | 20 | 20 |
| `many-fields` rebind (20x all 620 widgets) | `shape-cache` | - | 1.79 | 118.39 | 120.94 | 121.82 | 20 | 20 |
| `many-fields` rebind (20x all 620 widgets) | `large-text` | - | **1.16** | **56.09** | **56.68** | **60.09** | 20 | 20 |
| `many-fields` width resize (120 frames) | 1.57 | - | 20.15 | 29.88 | 32.10 | 34.36 | 119 (119-119) | 115 (115-115) |
| `many-fields` width resize (120 frames) | `shape-cache` | - | 9.46 | 12.02 | 12.88 | 15.53 | 109 (102-112) | 0 |
| `many-fields` width resize (120 frames) | `large-text` | - | **7.02** | **10.50** | **11.25** | **13.36** | **19 (14-23)** | **0** |

Settled frames of `many-fields` (1500x1000, 6,000,000 RGBA bytes, overlay scrolling disabled) and all five non-3D settled layouts of `tiles-prototype` (Grid, List, Masonry, Featured, Flow, excluding the bottom 40 px live FPS bar) are byte-for-byte identical across Pango 1.57, `shape-cache`, and `large-text`.

#### Many live `PangoLayout`s and long documents (C benchmarks, load 2.91)

Clean idle round comparing 100 to 2000 simultaneous live `PangoLayout`s (50% short labels, 25% ellipsized titles, 25% wrapped 100-500 char paragraphs, half with markup, mixed fonts/sizes/weights), `pango_breakdown`, and single long documents up to 100k chars:

| Workload | Pango 1.57 | `shape-cache` | `large-text` |
|---|---|---|---|
| `pango_breakdown`: wrapped relayout (µs) | 41.0 | 3.8 | **3.5** |
| `pango_breakdown`: ellipsized 2L relayout (µs) | 33.3 | 4.0 | **3.8** |
| `pango_breakdown`: single-line no width (µs) | 15.5 | 15.1 | **2.2** |
| `pango_breakdown`: `GtkLabel` wrapped new width (µs) | 79.5 | 7.9 | **7.1** |
| 500 live layouts (distinct): first layout / rebind (ms) | 13.05 / 14.17 | 10.27 / 9.97 | **5.48 / 5.88** |
| 500 live layouts (repeat): first layout / rebind (ms) | 12.53 / 13.17 | 8.86 / 9.68 | **4.59 / 5.00** |
| 2000 live layouts (distinct): first layout / rebind (ms) | 51.57 / 52.58 | 37.59 / 39.18 | **25.02 / 28.65** |
| 2000 live layouts (repeat): first layout / rebind (ms) | 49.44 / 52.78 | 40.81 / 40.45 | **18.44 / 20.94** |
| 2000 live layouts (distinct): width change / draw walk (ms) | 43.55 / 2.29 | 9.80 / 3.05 | **8.49 / 1.42** |
| 500 distinct short labels: first layout (ms) | 7.49 | 5.31 | **1.87** (3.7 µs/label) |
| 200 repeating `set_text` rebinds (ms) | 2.62 | 1.86 | **0.62** (3.1 µs/rebind) |
| `latin_100k` (100k chars): first layout / 1-char edit (ms) | 55.46 / 59.04 | 52.21 / 47.55 | **6.76 / 6.88** |
| `code_100k` (100k syntax-highlighted): first layout (ms) | 365.53 | 217.99 | **26.90** |
| `code_100k` (2299 lines): Cairo clipped 480 px viewport (µs) | 6567.2 | 4644.4 | **463.5** |
| `GtkLabel` measure `latin_150` / `latin_1k` (µs) | 694.5 / 4496.3 | 379.6 / 2934.0 | **174.1 / 1425.8** |

Heap delta (`mallinfo2`) at 2000 live layouts after reflow: Pango 1.57 uses 9.25 MB, `shape-cache` uses 20.79 MB (repeat) / 21.31 MB (distinct), and `large-text` uses 18.18 MB (repeat, -2.61 MB vs `shape-cache`) / 24.83 MB (distinct, including ~3.1 MB of the shared 4 MB-capped per-fontmap shaping cache).

### Ryzen AI 7 PRO 350 laptop, `shape-cache-3` at 120 Hz

Measured on 2026-12-19 on the laptop below, `shape-cache-3` (`bb1ac70c`) against the system's Pango 1.57 and the fork with `PANGO_SHAPE_CACHE=0 PANGO_ELLIPSIZE_REUSE=0`, release builds side by side without installing. gtk-smth's benches at 120 Hz in a headless session, GSK's default renderer, scale 1, 10 s runs alternating between builds, 3-6 runs each, ranges over the runs; the machine idle. ms of wall time per frame:

| | Pango 1.57 | this fork, cache off | this fork |
|---|---|---|---|
| `tiles` (34 cards, `GtkLabel`), µs per label re-layout | 14.5-15.4 | 13.3-13.9 | **3.0-3.4** |
| `tiles`, frames re-laying out all 68 labels (median) | 2.2 | 2.1-2.2 | **1.4-1.5** |
| `tiles`, frames over 8.33 ms per run | 0 | 0 | 0 |
| `expensive` (~600 labels re-laid out a frame), µs per re-layout | 21.0-21.3 | 12.5-12.8 | **4.0-4.1** |
| `expensive`, frames of a column switch (median) | 16.8-17.0 | 11.2-11.4 | **6.0-6.2** |
| `expensive`, frames over 8.33 ms per run | 291-297 | 371-381 | **54-61** |
| `expensive`, fps on screen | 82 | 99-100 | **119** |

On this machine `tiles` fits 120 Hz with either Pango, at scale 1 and 2; with more text the fork makes the difference. (The cache-off build draws more frames than 1.57, so more of them land over 8.33 ms.) Settled frames are byte-identical with all three, at scale 1 and 2. Method, scale 2, Cairo and `long-list`: gtk-smth's [findings](https://github.com/iboalali/gtk-smth/blob/main/findings.md#the-pango-fork-at-120-hz-2026-12-19).

### Core i7-7700HQ laptop (2017), glyph extents (point 4)

Measured on 2026-12-11 on the same 2017 laptop as below, `shape-cache-2` against the
`shape-cache` branch with point 4, release builds side by side; five interleaved rounds,
min-max (median). The machine wasn't idle: an Android emulator, a JVM and clamd used
about 1.2 cores throughout (load 0.9-2.0 on 8 threads). µs per re-layout of the
150-character paragraph:

| | `shape-cache-2` | with glyph extents |
|---|---|---|
| Wrapped | 11.4-12.2 (11.7) | **10.1-10.8 (10.3)** |
| Ellipsized after 2 lines | 10.9-11.9 (11.1) | 10.1-11.2 (10.4) |
| `GtkLabel`, wrapped, a width it measured before | 10.3-11.3 (11.1) | **9.3-10.5 (10.0)** |
| `GtkLabel`, wrapped, a new width | 23.5-26.2 (25.7) | **21.9-23.8 (23.1)** |
| `GtkLabel`, ellipsized, a width it measured before | 11.5-12.9 (12.3) | 11.2-12.9 (11.3) |
| `GtkLabel`, ellipsized, a new width | 34.9-40.6 (37.6) | 33.7-38.9 (36.0) |

The glyph loop of the run extents (one font call per glyph) was about a quarter of a
wrapped re-layout: 2.2 of 8.1 µs in a C loop over the same text in Ubuntu Sans 11. With
the tables it takes 1.3 µs; the rest of it is the arithmetic, which stays the same. In gtk-smth's tile demo the difference is inside the
spread between rounds (GPU: 5.22-5.39 against 5.21-5.55 ms of CPU per frame; with
Cairo on half and a quarter core as well): text is small next to rendering there.

### Core i7-7700HQ laptop (2017), `shape-cache-2`

Measured on 2026-12-10 on a 2017 laptop (Intel Core i7-7700HQ, 4 cores / 8 threads,
`powersave` governor; Ubuntu 26.04, GTK 4.22.4, HarfBuzz 12.3). Release builds of
upstream `main` at 9902da6, `shape-cache-1` and `break-cache` (now `shape-cache-2`), side by side without
installing; five interleaved rounds, min-max (median). µs per re-layout of a
150-character paragraph at a new width:

| | upstream `main` | `shape-cache-1` | `break-cache` |
|---|---|---|---|
| Wrapped | 56.0-61.2 (57.1) | 16.7-17.7 (16.8) | **10.8-11.7 (11.2)** |
| Ellipsized after 2 lines | 87-104 (94) | 20.8-22.4 (21.8) | **10.5-12.1 (11.1)** |
| `GtkLabel`, wrapped, a width it measured before | 55.0-63.9 (60.4) | 15.7-16.7 (16.0) | **10.2-10.9 (10.6)** |
| `GtkLabel`, wrapped, a new width | 137-159 (149) | 100-108 (104) | **23.1-26.9 (24.6)** |
| `GtkLabel`, ellipsized, a width it measured before | 88-102 (97) | 22.6-24.9 (23.9) | **11.7-12.6 (11.9)** |
| `GtkLabel`, ellipsized, a new width | 207-237 (229) | 115-122 (117) | **34.3-36.0 (34.7)** |

The `GtkLabel` lines are measure + allocate + the label's layout at that width. GTK
answers `measure` from its size request cache for widths it has seen; a new width is
measured on a copy of the label's layout.

gtk-smth's tile demo (34 tiles of stock `GtkLabel`s animating with springs, 10 s each),
CPU time per frame of the GTK thread:

| | upstream `main` | `shape-cache-1` | `break-cache` |
|---|---|---|---|
| GPU renderer (Vulkan), ms per frame | 6.36-6.78 (6.64) | 5.38-5.81 (5.58) | **5.21-5.61 (5.34)** |
| of which layout (where `GtkLabel` measures) | 0.84-0.90 (0.88) | 0.88-0.94 (0.89) | **0.73-0.80 (0.76)** |
| of which snapshot (mostly text) | 4.12-4.37 (4.29) | 2.91-3.15 (2.99) | 2.79-3.06 (2.95) |
| Software rendering, half a core, ms per frame | 20.7-22.0 (21.2) | 18.4-19.4 (18.8) | 17.4-20.6 (18.1) |
| Software rendering, half a core, fps | 22.2-23.6 (23.2) | 25.3-26.5 (26.0) | 23.8-28.1 (26.8) |

On the GPU every build holds 58-59 fps. On half a core the frame doesn't fit the quota
on this machine; there the spread between rounds is as large as the gain of
`break-cache` over `shape-cache-1`.

### Ryzen AI 7 PRO 350 laptop, `shape-cache-1`

Measured on 2026-12-09 on a laptop (AMD Ryzen AI 7 PRO 350 with Radeon 860M, 16 threads, performance profile; Ubuntu 26.04, GTK 4.22, HarfBuzz 12.3). Release builds of this fork, upstream `main` at 9902da6 and Ubuntu's Pango 1.57, side by side without installing; five interleaved rounds, min-max (median). µs per re-layout of a 150-character paragraph at a new width:

| | Pango 1.57 (Ubuntu) | upstream `main` | this fork |
|---|---|---|---|
| Wrapped | 34.6-35.5 (35.2) | 17.7-18.7 (18.0) | **5.8-6.3 (5.9)** |
| Ellipsized after 2 lines | 28.9-30.8 (29.3) | 26.8-29.4 (27.5) | **6.6-7.1 (6.8)** |
| `GtkLabel` measure + allocate | 7.9-8.1 (8.0) | 4.4-5.0 (4.6) | **3.2-3.5 (3.4)** |

gtk-smth's tile demo (34 tiles of stock `GtkLabel`s animating with springs, 10 s each), CPU time per frame and frames a second on screen:

| | Pango 1.57 | upstream `main` | this fork |
|---|---|---|---|
| GPU renderer, ms per frame | 2.17-2.20 (2.19) | 2.07-2.14 (2.12) | **1.77-1.88 (1.82)** |
| of which snapshotting the tiles (mostly text) | 1.12-1.16 (1.14) | 1.06-1.09 (1.08) | **0.74-0.78 (0.76)** |
| Software rendering, half a core, ms per frame | 5.93-6.18 (6.07) | 5.89-6.31 (6.02) | **5.60-5.93 (5.75)** |
| Software rendering, a quarter core, ms per frame | 6.17-6.61 (6.32) | 6.26-6.44 (6.40) | **5.72-6.03 (5.79)** |
| Software rendering, a quarter core, fps | 35.9-38.2 (37.6) | 36.7-37.8 (37.2) | **39.1-41.0 (40.5)** |

On the GPU and on half a core every build holds 59-60 fps; on a quarter core the fork draws about 3 frames a second more. The benchmarks are in gtk-smth's [demos](https://github.com/iboalali/gtk-smth/tree/main/demos#the-pango-programs), the method in its [shaping-cache.md](https://github.com/iboalali/gtk-smth/blob/main/shaping-cache.md).

## How it was checked

- Pango's test suite: the same result as unmodified `main` (`test-font` fails on both on
  this machine, unrelated to layout).
- A differential check
  ([`pango_cache_check.rs`](https://github.com/iboalali/gtk-smth/blob/main/demos/examples/pango_cache_check.rs))
  re-uses one layout across 95 widths per text, mixed with every setter, vertical text,
  context and font map changes and `pango_layout_copy`, and compares every line, run and
  glyph with a fresh layout. Over 12 texts (Latin, Arabic, Hebrew, Devanagari, CJK, emoji,
  tabs, markup, soft hyphens): 6840 of 6840 layouts match. `shape-cache-2` adds a scenario
  with copies under layout and context changes: 9120 of 9120.
- Negative controls: builds where a setter wrongly keeps the cache fail the check, and
  so do builds where `shape-cache-2`'s ellipsis cache ignores the attributes or a copy
  takes a stale cache.
- Glyph extents (point 4): `tests/test-extents-cache.c` sweeps re-used layouts across
  widths and line breaking settings (copies, font changes, vertical text, markup with
  underlines and rises, shape attributes, missing glyphs, 1100 distinct CJK glyphs) and
  compares every layout, line, run, cluster and character extent with a new layout and,
  byte for byte, with the same sweep in a child process with `PANGO_SHAPE_CACHE=0`.
  `pango_cache_check` now compares the ink and logical extents of the layout and every
  line, run and cluster too: 9120 of 9120 (also on `shape-cache-2` and Pango 1.57). Both
  fail on builds with one table for all fonts or a table that doesn't check the glyph;
  the test also on wrong ink offsets, a wrong logical height and a wrong fallback when a
  table is full. AddressSanitizer: clean.
- Large-text caches (`large-text` branch): `tests/test-large-text-caches.c` compares layouts across scripts (Latin, German umlauts, Arabic/Hebrew RTL, Devanagari, CJK, emoji, syntax-highlighted code, markup, tabs, soft hyphens, vertical text, font-option/DPI/fontmap invalidation) byte for byte against a child process with all caches disabled (`PANGO_SHAPE_CACHE=0 PANGO_ELLIPSIZE_REUSE=0 PANGO_ITEMIZE_FAST=0 PANGO_GLOBAL_SHAPE_CACHE=0 PANGO_BREAK_FAST=0 PANGO_FONT_EXTENTS_CACHE=0 PANGO_DRAW_FAST=0 PANGO_LAYOUT_FAST=0`), runs a 4-thread concurrent sweep, and checks Cairo clipped rendering SHA-256 parity. `pango_cache_check`: 9120 of 9120 match. Dynamic symbol exports (`nm -D --defined-only`) for `libpango-1.0.so` and `libpangocairo-1.0.so` are identical to `shape-cache`. AddressSanitizer on `test-large-text-caches`, `test-extents-cache`, `test-break`, `test-layout`, `test-layout2`, and `test-pangocairo-threads`: clean.

## Using it

```bash
meson setup build --buildtype=release
ninja -C build
LD_LIBRARY_PATH=$PWD/build/pango your-gtk-app   # try it without installing
```

`pango_version_string()` reports 1.59.0 when the app picked it up. It needs GLib 2.88 and
HarfBuzz 11 or newer. To ship it, build it into the app: as a Flatpak module, or for an
AppImage made with linuxdeploy's GTK plugin, installed over the build system's Pango
before running linuxdeploy.

## Status

- `main` is an unreleased upstream snapshot: use the `shape-cache` branch or its tag. The
  change will be rebased onto upstream 1.60 when it is released.
- No merge request is planned. The change was written with AI assistance, and GNOME's
  rules for that ask the author to explain every line and answer review personally.
  Upstream will get a short note pointing here and is welcome to take the idea or the
  code.
- What's left: gtk-smth's [TODO.md](https://github.com/iboalali/gtk-smth/blob/main/TODO.md).
- License: LGPL-2.1-or-later like upstream (see `COPYING`). If you ship this build in an
  app, point to this branch for the source.

---

Pango
=====

Pango is a library for layout and rendering of text, with an emphasis
on internationalization. Pango can be used anywhere that text layout
is needed; however, most of the work on Pango so far has been done using
the GTK widget toolkit as a test platform. Pango forms the core of text
and font handling for GTK.

Pango is designed to be modular; the core Pango layout can be used
with different font backends. There are three basic backends, with
multiple options for rendering with each.

- Client-side fonts using the FreeType and FontConfig libraries.
  Rendering can be with with Cairo or Xft libraries, or directly
  to an in-memory buffer with no additional libraries.
- Native fonts on Microsoft Windows. Rendering can be done via Cairo
  or directly using the native Win32 API.
- Native fonts on MacOS X with the CoreText framework, rendering via
  Cairo.

The integration of Pango with [Cairo](https://cairographics.org)
provides a complete solution with high quality text handling and
graphics rendering.

As well as the low level layout rendering routines, Pango includes
PangoLayout, a high level driver for laying out entire blocks of text,
and routines to assist in editing internationalized text.

For more information about Pango, see:

 https://www.pango.org/

Dependencies
------------
Pango depends on the GLib library; more information about GLib can
be found at https://www.gtk.org/.

To use the Free Software stack backend, Pango depends on the following
libraries:

- [FontConfig](https://www.fontconfig.org) for font discovery,
- [FreeType](https://www.freetype.org) for font access,
- [HarfBuzz](http://www.harfbuzz.org) for complex text shaping
- [fribidi](http://fribidi.org) for bidirectional text handling

Cairo support depends on the [Cairo](https://cairographics.org) library.
The Cairo backend is the preferred backend to use Pango with and is
subject of most of the development in the future.  It has the
advantage that the same code can be used for display and printing.

We suggest using Pango with Cairo as described above, but you can also
do X-specific rendering using the Xft library. The Xft backend uses
version 2 of the Xft library to manage client side fonts. Version 2 of
Xft is available from https://xlibs.freedesktop.org/release/.  You'll
need the libXft package, and possibly the libXrender and renderext
packages as well.  You'll also need FontConfig.

Installation of Pango on Win32 is possible, see README.win32.

License
-------
Most of the code of Pango is licensed under the terms of the
GNU Lesser Public License (LGPL) - see the file COPYING for details.

Versioning
----------

Historically, Pango was following the traditionally even/odd library
versioning scheme where stable releases are marked by even minor
and development releases by an odd minor.

In recent years, Pango development has slowed down so much that it
no longer makes sense to have unstable cycles, or even unstable releases.
Going forward, pango versions will simply be increasing triples, with
no particular significance to the parity of the minor version.
