# Pango with a shaping cache (fork)

This is a fork of [GNOME Pango](https://gitlab.gnome.org/GNOME/pango) with one change:
a `PangoLayout` keeps its shaped text when only its width changes. The default branch,
`shape-cache`, is upstream `main` at
[9902da6](https://gitlab.gnome.org/GNOME/pango/-/commit/9902da6570a85ad8f2dae49798aebb9107d04985) plus that change
(one commit) and this section. `main` follows upstream unchanged.

Upstream Pango's own README follows below.

## Why the fork

I'm building animated layout changes for GTK4 / libadwaita apps: tiles that move and
resize with springs, where text re-wraps on every frame while a tile changes width, the
way it does on macOS and in Jetpack Compose. Every resizing `GtkLabel` gets a new width
every frame.

Pango throws away its work on every width change. `pango_layout_set_width()` clears the
layout, and the next query itemizes the paragraph and shapes it with HarfBuzz from
scratch, although only line breaking depends on the width. During an animation that is
most of the frame time for text. Android keeps shaped words in a cache, so a new width
only re-runs line breaking; Pango keeps nothing between widths.

Upstream `main` (unreleased 1.59 at the time of writing) already shapes each item only
once *within* one layout pass and cuts the lines out of that result (Christian Hergert's
work, [MR !933](https://gitlab.gnome.org/GNOME/pango/-/merge_requests/933) and the
follow-up "large layouts" changes, merged in October and November 2026). That halves
plain wrapping, but it doesn't help:

- **across width changes**: every new width still itemizes and shapes the whole paragraph
  again (about 45 µs for a 150-character paragraph), and
- **ellipsized text**: glyph reuse is switched off for ellipsized layouts, so the long last
  line is shaped again. Most labels that wrap in a fixed space are ellipsized.

## What this fork changes

All in `pango/pango-layout.c` and `pango/pango-layout-private.h`:

1. **Keep the shaped paragraph across width changes.** The layout keeps each paragraph's
   items (after post-processing) and the glyphs of each whole item. Setters that only
   affect line breaking (`width`, `height`, `wrap`, `indent`, `justify`,
   `justify_last_line`, `alignment`, `ellipsize`) clear the lines but keep this cache.
   Every other change (text, attributes, font, tabs, single-paragraph mode, auto-dir,
   context, font map) drops it, as before. Tabs, line fragments and items that need a
   hyphen are never cached, since their glyphs depend on their place in the line.
2. **Allow glyph reuse when ellipsizing**, so the last line of an ellipsized layout is cut
   from the already shaped item instead of being shaped again.

No public API or ABI change: only the private `PangoLayout` struct grows. A GTK built
against stock Pango runs against this build unchanged.

Two environment variables switch the parts off, for measuring and as an escape hatch:
`PANGO_SHAPE_CACHE=0` and `PANGO_ELLIPSIZE_REUSE=0`.

## Numbers

Measured on Ubuntu 26.04 (GTK 4.22, HarfBuzz 12.3), release builds, a 150-character
paragraph, µs per re-layout at a new width:

| | Pango 1.57 (Ubuntu) | upstream `main` | this fork |
|---|---|---|---|
| Wrapped | 114–126 | 56–58 | **17–21** |
| Ellipsized after 2 lines | 96–99 | 86–88 | **22** |

In a tile demo (34 tiles, stock `GtkLabel`, layouts animating with springs, GPU
renderer), per frame:

| ms per frame | Pango 1.57 | upstream `main` | this fork |
|---|---|---|---|
| Whole frame | 6.5–7.6 | 5.3–7.3 | **4.3–4.9** |
| Snapshotting the tiles (mostly text) | 4.2–4.9 | 3.4–4.7 | **2.3–2.6** |

With software rendering on half a CPU core it saves about 3 ms of CPU per frame (20.5 →
17.8 ms); there the rest is rendering, not text.

The programs behind these numbers, including the tile demo, are in
[gtk-smth](https://github.com/iboalali/gtk-smth), the animation and performance project this fork was made for
([`prototype/`](https://github.com/iboalali/gtk-smth/tree/main/prototype); its README explains each of them and how to run
them against this build).

## How it was checked

- Pango's test suite: same result as unmodified `main` (one font test, `test-font`, fails
  on both on this machine; it is unrelated to layout).
- A differential check re-uses one layout across 95 width steps per text and compares
  every line, run, font, position and glyph with a freshly made layout at each step. It
  mixes in wrap, ellipsize (start, middle, end), height, indent and justify changes; text,
  markup, font, tabs, auto-dir and single-paragraph changes (each setter on its own);
  vertical text; context changes (font, language, matrix, direction, glyph rounding)
  without telling the layout; `pango_layout_copy`; and `pango_font_map_changed`. Texts
  cover Latin with ligatures, long words, Arabic, Hebrew mixed with Latin, Devanagari,
  CJK, emoji sequences, tabs, several paragraphs, markup with letter spacing and fonts,
  and soft hyphens. 6840 of 6840 layouts match
  ([`pango_cache_check.rs`](https://github.com/iboalali/gtk-smth/blob/main/prototype/examples/pango_cache_check.rs) in gtk-smth).
- Negative controls: builds where a setter wrongly keeps the cache fail the check
  (context changes: 522 differences, font: 156, auto-dir: 6, single-paragraph mode: 3).

## Using it

Build it like upstream Pango:

```bash
meson setup build --buildtype=release
ninja -C build
```

To try it with an existing GTK app without installing anything:

```bash
LD_LIBRARY_PATH=$PWD/build/pango your-gtk-app
```

`pango_version_string()` reports 1.59.0, which shows whether the app picked it up. It
needs GLib 2.88 and HarfBuzz 11 or newer (Ubuntu 26.04 has both). For an AppImage built
with linuxdeploy's GTK plugin, install this build over the build system's Pango before
running linuxdeploy; the plugin then bundles it in place of the stock one.

## Status

- `main` here is an unreleased upstream snapshot. Use the `shape-cache` branch or a tag,
  not a moving upstream commit. When upstream releases 1.60 the change will be rebased
  onto it.
- This stays a fork: no merge request is planned. The change was written with AI
  assistance, and GNOME's rules for that (GTK's; Pango has none of its own) ask the
  author to explain every line and answer review personally. Once the open items are
  done, upstream gets a short note pointing here, and is welcome to take the idea or
  the code.
- What's left, for this change and the animation work around it: gtk-smth's
  [TODO.md](https://github.com/iboalali/gtk-smth/blob/main/TODO.md).
- License: unchanged, LGPL-2.1-or-later like upstream (see `COPYING`). If you ship this
  build inside an app, the source of this branch is what you point to.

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
