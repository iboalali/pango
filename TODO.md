# To do: shaping cache and animated layouts

What's left for this fork's change and for the
[tile demo](shape-cache-demo/) it was made for. The goal behind both: animated layout
changes in GTK4 / libadwaita apps where text re-wraps every frame and stays smooth on
low-end hardware. The layout container (`AnimatedLayout`) is meant to become the base of
real desktop apps, so it has to match stock GTK widgets in functionality: no shortcuts
that drop features.

## Text reflow cost (in progress)

Background and numbers: [README.md](README.md).

- [x] Measure where Pango's re-layout at a new width goes
      ([pango_breakdown.rs](shape-cache-demo/examples/pango_breakdown.rs))
- [x] Check upstream: Pango `main` (unreleased 1.59) already halves plain wrapping
- [x] Ellipsized labels (what the tiles use) got none of that speed-up: allow glyph reuse
      when ellipsizing
- [x] Keep the itemized and shaped paragraph across width changes: ellipsized re-layout
      87 → 22 µs, demo frame ~7 → ~4.5 ms
- [x] Correctness check against fresh layouts
      ([pango_cache_check.rs](shape-cache-demo/examples/pango_cache_check.rs)) and Pango's
      tests
- [x] Extend the check: vertical text, `pango_layout_copy`, context and font map changes,
      each layout setter on its own, with negative controls
- [x] Re-measure the low-end setup: the machine was busy, so the bench now counts CPU time
      per frame; the change saves ~3 ms (20.5 → 17.8 ms), and text is no longer the limit
      there (`FastLabel` doesn't do better)
- [ ] Remaining cost: line breaking itself (17–22 µs vs a few µs in `FastLabel`)
- [ ] Check `GtkLabel`'s own work per new width (measure + allocate is still ~11 µs with
      this fork); see whether GTK needs a matching change

## Match stock widgets (`AnimatedLayout`)

- [ ] GObject properties (layout kind, columns, spring) usable from `.ui` files and
      bindings
- [ ] Accessibility: list/grid roles, item positions, keyboard reorder
- [ ] Scroll the focused tile into view
- [ ] Proper `measure` (min/natural for any width), so it works outside a scrolled window
- [ ] Test right-to-left and hidden children (handled in code, never tried)

## Animation features

- [ ] Animate removal (keep the widget drawn while it shrinks away)
- [ ] Per-tile size mode, and a crossfade option for content that changes
- [ ] **Shared element transitions**, like Android: an element (a card, an image, a
      title) moves and morphs from one screen or container into another, e.g. a tile
      opening into a detail page and back, instead of the old view cutting to the new one
  - [ ] Research the Android View system: the transition framework (`ChangeBounds`,
        `ChangeTransform`, `ChangeImageTransform`, `ChangeClipBounds`), shared element
        transitions between activities and fragments (`transitionName`,
        `postponeEnterTransition`), and how views are drawn in the overlay during the
        transition
  - [ ] Research Jetpack Compose: `SharedTransitionLayout`, `Modifier.sharedElement` and
        `sharedBounds`, `rememberSharedContentState`, `boundsTransform`, the resize modes
        (scale to bounds vs re-measure to bounds), overlay rendering, and how it builds on
        lookahead layout and `AnimatedVisibility` / `AnimatedContent`
  - [ ] Take the best ideas from both and design it for GTK4 / libadwaita: matching
        elements by key across widget trees, drawing the element above both views while it
        moves, interruption and retargeting with springs like the rest of the prototype,
        and how it fits `AnimatedLayout`, `AdwNavigationView` and relm4
  - [ ] Build it into the demo (a tile opening into a detail view and back)

## Performance

- [ ] **Next for low end.** ~13 of ~18 ms of CPU per frame is now outside text: layout
      plus rendering, most likely Cairo rendering. Measure the split, then cache a moving
      tile as a texture while it animates and keep the damaged area small
- [ ] Count presented frames, not drawn frames (the test display is 60 Hz)
- [ ] Retest on a real low-end device (Raspberry Pi or an old laptop)

## Housekeeping

- [ ] Record showcase videos of the demo on an idle machine

## Done

- [x] Tile demo, stock libadwaita vs `AnimatedLayout`, drag to reorder (400 ms, bounce
      0.05), text reflow, Grid/List/Masonry/Featured, relm4 version
- [x] Exact size mode as default: no jump when a tile settles
- [x] No clip on moving tiles unless needed: card and drag shadows no longer pop in
- [x] Pango shaping cache (this fork)

## Deferred

- [ ] Benchmark this fork on an idle machine (fps on the low-end setup; the 2026-12-01 runs
      had other builds and an emulator competing, so only CPU time per frame is usable
      from them). Publish the results in the README's "Numbers" section
- [ ] Let upstream know: once the open items above are done, post a short note on
      [GNOME/pango](https://gitlab.gnome.org/GNOME/pango) (an issue or a comment) that
      this fork exists, what it changes and the numbers, and that it was written with AI
      assistance. No merge request: GTK's rules, the closest Pango has, expect the author
      to explain every line and answer review personally, which isn't the case here.
      Upstream can take the idea or the code from the fork if they want it. Write the note
      by hand; GTK's rules also reject comments that read as AI-written

## Then

- [ ] Decide what goes into libadwaita (an animated layout container, a multi-value
      spring) and whether anything needs GTK itself
