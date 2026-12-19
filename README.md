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

## Numbers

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
