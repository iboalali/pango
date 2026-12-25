/* Pango
 * test-large-text-caches.c: differential check for itemization, break,
 * shared shaping, font extents, and drawing optimizations.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this library; if not, write to the
 * Free Software Foundation; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330,
 * Boston, MA 02111-1307, USA.
 */

#include <string.h>
#include <glib.h>
#include <pango/pangocairo.h>

static const char *test_texts[] = {
  "",
  " ",
  "Active",
  "Ctrl+Shift+P",
  "2026-12-25 14:30",
  "1234567890 !@#$%^&*()-_=+[]{}|;:'\",.<>/?~`",
  "Hello, world! This is plain ASCII text with \"quotes\", 'apostrophes', numbers 3.14 and e.g. abbreviations.",
  "office affluent final waffle shuffle difficult ffi ffl fi fl ligatures and AVAWAY kerning pairs",
  "Überblick Größe Änderung Öffnung Straße Maßnahme Prüfung für über können müssen",
  "First paragraph.\nSecond paragraph with\ttabs\tand more text.\r\nThird line after CRLF.\n\nFifth after empty.",
  "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 \xd8\xa8\xd8\xa7\xd9\x84\xd8\xb9\xd8\xa7\xd9\x84\xd9\x85 12345 English mixed",
  "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d \xd7\xa2\xd7\x95\xd7\x9c\xd7\x9d Hello 42 \xd7\x91\xd7\x93\xd7\x99\xd7\xa7\xd7\x94",
  "\xe0\xa4\xa8\xe0\xa4\xae\xe0\xa4\xb8\xe0\xa5\x8d\xe0\xa4\xa4\xe0\xa5\x87 \xe0\xa4\xa6\xe0\xa5\x81\xe0\xa4\xa8\xe0\xa4\xbf\xe0\xa4\xaf\xe0\xa4\xbe Devanagari",
  "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xe3\x81\xae\xe3\x83\x86\xe3\x82\xad\xe3\x82\xb9\xe3\x83\x88\xe3\x80\x82\xe4\xb8\xad\xe6\x96\x87\xe6\xb5\x8b\xe8\xaf\x95\xe3\x80\x82",
  "Emoji \xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7 \xf0\x9f\x87\xa9\xf0\x9f\x87\xaa #\xef\xb8\x8f\xe2\x83\xa3 1\xef\xb8\x8f\xe2\x83\xa3 \xc2\xa9\xef\xb8\x8f \xc2\xa9\xef\xb8\x8e \xf0\x9f\x9a\x80",
  "Soft\xc2\xad" "hyphen\xc2\xad" "word and zero\xe2\x80\x8bwidth\xe2\x80\x8djoiner and \xee\x80\x80 hexbox \x01 ctrl",
};

static const char *test_markups[] = {
  "<b>Bold</b> and <i>italic</i> and <tt>mono</tt> and <span foreground=\"#3584e4\" underline=\"single\">link</span>",
  "<span font_features=\"liga=0, kern=0\">office AVAWAY</span> vs <span font_features=\"liga=1, kern=1\">office AVAWAY</span>",
  "<span variant=\"small-caps\">Small Caps Test</span> <span text_transform=\"uppercase\">upper</span> <span text_transform=\"capitalize\">cap words</span>",
  "<span letter_spacing=\"2048\">spaced</span> <span rise=\"3000\">raised</span> <span strikethrough=\"true\" overline=\"single\">decor</span>",
};

typedef struct {
  PangoRenderer parent_instance;
  GChecksum *checksum;
} HashRenderer;

typedef struct {
  PangoRendererClass parent_class;
} HashRendererClass;

static GType hash_renderer_get_type (void);
G_DEFINE_TYPE (HashRenderer, hash_renderer, PANGO_TYPE_RENDERER)

static void
hash_draw_glyphs (PangoRenderer    *renderer,
                  PangoFont        *font G_GNUC_UNUSED,
                  PangoGlyphString *glyphs,
                  int               x,
                  int               y)
{
  HashRenderer *hr = (HashRenderer *) renderer;
  int buf[3] = { x, y, glyphs->num_glyphs };
  g_checksum_update (hr->checksum, (const guchar *) buf, sizeof (buf));
  for (int i = 0; i < glyphs->num_glyphs; i++)
    {
      int gbuf[5] = {
        (int) glyphs->glyphs[i].glyph,
        glyphs->glyphs[i].geometry.width,
        glyphs->glyphs[i].geometry.x_offset,
        glyphs->glyphs[i].geometry.y_offset,
        glyphs->log_clusters[i]
      };
      g_checksum_update (hr->checksum, (const guchar *) gbuf, sizeof (gbuf));
    }
}

static void
hash_draw_rectangle (PangoRenderer   *renderer,
                     PangoRenderPart  part,
                     int              x,
                     int              y,
                     int              width,
                     int              height)
{
  HashRenderer *hr = (HashRenderer *) renderer;
  int buf[5] = { (int) part, x, y, width, height };
  g_checksum_update (hr->checksum, (const guchar *) buf, sizeof (buf));
}

static void
hash_renderer_class_init (HashRendererClass *klass)
{
  PangoRendererClass *rc = PANGO_RENDERER_CLASS (klass);
  rc->draw_glyphs = hash_draw_glyphs;
  rc->draw_rectangle = hash_draw_rectangle;
}

static void
hash_renderer_init (HashRenderer *self)
{
  self->checksum = g_checksum_new (G_CHECKSUM_SHA256);
}

static void
dump_layout_full (GString     *s,
                  PangoLayout *layout)
{
  PangoRectangle ink, logical;
  const PangoLogAttr *attrs;
  int n_attrs = 0;
  int n_lines;

  pango_layout_get_extents (layout, &ink, &logical);
  g_string_append_printf (s, "L %d %d %d %d|%d %d %d %d|b=%d n=%d w=%d e=%d u=%d\n",
                          ink.x, ink.y, ink.width, ink.height,
                          logical.x, logical.y, logical.width, logical.height,
                          pango_layout_get_baseline (layout),
                          pango_layout_get_line_count (layout),
                          pango_layout_is_wrapped (layout),
                          pango_layout_is_ellipsized (layout),
                          pango_layout_get_unknown_glyphs_count (layout));

  attrs = pango_layout_get_log_attrs_readonly (layout, &n_attrs);
  g_string_append_printf (s, "A %d:", n_attrs);
  for (int i = 0; i < n_attrs; i++)
    {
      guint bits = (attrs[i].is_line_break << 0) |
                   (attrs[i].is_mandatory_break << 1) |
                   (attrs[i].is_char_break << 2) |
                   (attrs[i].is_white << 3) |
                   (attrs[i].is_cursor_position << 4) |
                   (attrs[i].is_word_start << 5) |
                   (attrs[i].is_word_end << 6) |
                   (attrs[i].is_sentence_boundary << 7) |
                   (attrs[i].is_sentence_start << 8) |
                   (attrs[i].is_sentence_end << 9) |
                   (attrs[i].backspace_deletes_character << 10) |
                   (attrs[i].is_expandable_space << 11) |
                   (attrs[i].is_word_boundary << 12) |
                   (attrs[i].break_inserts_hyphen << 13) |
                   (attrs[i].break_removes_preceding << 14);
      g_string_append_printf (s, " %x", bits);
    }
  g_string_append_c (s, '\n');

  n_lines = pango_layout_get_line_count (layout);
  for (int i = 0; i < n_lines; i++)
    {
      PangoLayoutLine *line = pango_layout_get_line_readonly (layout, i);
      pango_layout_line_get_extents (line, &ink, &logical);
      g_string_append_printf (s, " ln %d+%d p=%d d=%d %d %d %d %d|%d %d %d %d\n",
                              line->start_index, line->length,
                              line->is_paragraph_start, line->resolved_dir,
                              ink.x, ink.y, ink.width, ink.height,
                              logical.x, logical.y, logical.width, logical.height);
      for (GSList *rl = line->runs; rl; rl = rl->next)
        {
          PangoLayoutRun *run = rl->data;
          g_string_append_printf (s, "  r %d+%d(%d) lvl=%d g=%d sc=%d ng=%d:",
                                  run->item->offset, run->item->length, run->item->num_chars,
                                  run->item->analysis.level, run->item->analysis.gravity,
                                  run->item->analysis.script, run->glyphs->num_glyphs);
          for (int g = 0; g < run->glyphs->num_glyphs; g++)
            {
              PangoGlyphInfo *gi = &run->glyphs->glyphs[g];
              g_string_append_printf (s, " %u,%d,%d,%d,%d,%d,%d",
                                      gi->glyph, gi->geometry.width,
                                      gi->geometry.x_offset, gi->geometry.y_offset,
                                      gi->attr.is_cluster_start, gi->attr.is_color,
                                      run->glyphs->log_clusters[g]);
            }
          g_string_append_c (s, '\n');
        }
    }

  /* Cursor positions at start, middle, end */
  const char *text = pango_layout_get_text (layout);
  int len = (int) strlen (text);
  for (int pos = 0; pos <= len; )
    {
      PangoRectangle strong, weak;
      pango_layout_get_cursor_pos (layout, pos, &strong, &weak);
      g_string_append_printf (s, " c%d:%d,%d,%d,%d/%d,%d,%d,%d",
                              pos, strong.x, strong.y, strong.width, strong.height,
                              weak.x, weak.y, weak.width, weak.height);
      if (pos == len)
        break;
      pos = (int) (g_utf8_next_char (text + pos) - text);
    }
  g_string_append_c (s, '\n');

  /* Renderer draw walk hash */
  HashRenderer *hr = g_object_new (hash_renderer_get_type (), NULL);
  pango_renderer_draw_layout (PANGO_RENDERER (hr), layout, 1000, 2000);
  g_string_append_printf (s, " D %s\n", g_checksum_get_string (hr->checksum));
  g_checksum_free (hr->checksum);
  g_object_unref (hr);
}

static char *
run_sweep (void)
{
  GString *out = g_string_sized_new (64 * 1024);
  PangoFontMap *fm = pango_cairo_font_map_get_default ();
  PangoContext *ctx = pango_font_map_create_context (fm);
  PangoFontDescription *desc = pango_font_description_from_string ("Sans 11");
  pango_context_set_font_description (ctx, desc);
  pango_font_description_free (desc);

  const int widths[] = { -1, 0, 120 * PANGO_SCALE, 260 * PANGO_SCALE };
  const PangoDirection dirs[] = { PANGO_DIRECTION_LTR, PANGO_DIRECTION_RTL, PANGO_DIRECTION_WEAK_RTL };

  /* 1. Sweep all plain texts across directions, widths, wrap, ellipsize, repeated twice to exercise caches */
  for (int pass = 0; pass < 2; pass++)
    {
      for (gsize t = 0; t < G_N_ELEMENTS (test_texts); t++)
        {
          for (gsize d = 0; d < G_N_ELEMENTS (dirs); d++)
            {
              pango_context_set_base_dir (ctx, dirs[d]);
              PangoLayout *l = pango_layout_new (ctx);
              pango_layout_set_auto_dir (l, d == 0);
              pango_layout_set_text (l, test_texts[t], -1);
              for (gsize w = 0; w < G_N_ELEMENTS (widths); w++)
                {
                  pango_layout_set_width (l, widths[w]);
                  pango_layout_set_wrap (l, (w & 1) ? PANGO_WRAP_WORD_CHAR : PANGO_WRAP_WORD);
                  if (w == 2)
                    {
                      pango_layout_set_ellipsize (l, PANGO_ELLIPSIZE_END);
                      pango_layout_set_height (l, -2);
                    }
                  else
                    {
                      pango_layout_set_ellipsize (l, PANGO_ELLIPSIZE_NONE);
                      pango_layout_set_height (l, -1);
                    }
                  dump_layout_full (out, l);
                }
              g_object_unref (l);
            }
        }
    }

  pango_context_set_base_dir (ctx, PANGO_DIRECTION_LTR);

  /* 2. Markup texts */
  for (int pass = 0; pass < 2; pass++)
    {
      for (gsize m = 0; m < G_N_ELEMENTS (test_markups); m++)
        {
          PangoLayout *l = pango_layout_new (ctx);
          pango_layout_set_width (l, 200 * PANGO_SCALE);
          pango_layout_set_markup (l, test_markups[m], -1);
          dump_layout_full (out, l);
          PangoLayout *cp = pango_layout_copy (l);
          pango_layout_set_width (cp, 110 * PANGO_SCALE);
          dump_layout_full (out, cp);
          g_object_unref (cp);
          g_object_unref (l);
        }
    }

  /* 3. Vertical gravity */
  pango_context_set_base_gravity (ctx, PANGO_GRAVITY_EAST);
  for (gsize t = 0; t < 4; t++)
    {
      PangoLayout *l = pango_layout_new (ctx);
      pango_layout_set_width (l, 180 * PANGO_SCALE);
      pango_layout_set_text (l, test_texts[t * 4], -1);
      dump_layout_full (out, l);
      g_object_unref (l);
    }
  pango_context_set_base_gravity (ctx, PANGO_GRAVITY_SOUTH);

  /* 4. Font options, resolution, and font map changes */
  {
    cairo_font_options_t *fo = cairo_font_options_create ();
    cairo_font_options_set_hint_style (fo, CAIRO_HINT_STYLE_NONE);
    cairo_font_options_set_hint_metrics (fo, CAIRO_HINT_METRICS_OFF);
    pango_cairo_context_set_font_options (ctx, fo);
    pango_cairo_context_set_resolution (ctx, 144.0);
    PangoLayout *l = pango_layout_new (ctx);
    pango_layout_set_width (l, 220 * PANGO_SCALE);
    pango_layout_set_text (l, test_texts[6], -1);
    dump_layout_full (out, l);

    cairo_font_options_set_hint_style (fo, CAIRO_HINT_STYLE_FULL);
    cairo_font_options_set_hint_metrics (fo, CAIRO_HINT_METRICS_ON);
    pango_cairo_context_set_font_options (ctx, fo);
    pango_cairo_context_set_resolution (ctx, 96.0);
    dump_layout_full (out, l);

    pango_font_map_changed (fm);
    dump_layout_full (out, l);

    g_object_unref (l);
    cairo_font_options_destroy (fo);
  }

  /* 5. Multi-paragraph text (tests start_offset & paragraph boundaries) */
  {
    GString *mp = g_string_new (NULL);
    for (int i = 0; i < 40; i++)
      g_string_append_printf (mp, "Paragraph %d: office waffle %s.\n", i, (i % 5 == 0) ? "Überblick" : "simple");
    PangoLayout *l = pango_layout_new (ctx);
    pango_layout_set_width (l, 240 * PANGO_SCALE);
    pango_layout_set_text (l, mp->str, mp->len);
    dump_layout_full (out, l);
    pango_layout_set_width (l, 160 * PANGO_SCALE);
    dump_layout_full (out, l);
    g_object_unref (l);
    g_string_free (mp, TRUE);
  }

  /* 6. Clipped Cairo rendering pixel parity */
  {
    GString *big = g_string_new (NULL);
    for (int i = 0; i < 80; i++)
      g_string_append_printf (big, "Line %02d: The quick brown fox jumps over the lazy dog.\n", i);
    PangoLayout *l = pango_layout_new (ctx);
    pango_layout_set_width (l, 300 * PANGO_SCALE);
    pango_layout_set_text (l, big->str, big->len);

    cairo_surface_t *surf = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 320, 120);
    cairo_t *cr = cairo_create (surf);
    cairo_rectangle (cr, 0, 0, 320, 120);
    cairo_clip (cr);
    cairo_translate (cr, 0, -400);
    cairo_set_source_rgb (cr, 0, 0, 0);
    pango_cairo_show_layout (cr, l);
    cairo_surface_flush (surf);

    g_autoptr(GChecksum) csum = g_checksum_new (G_CHECKSUM_SHA256);
    g_checksum_update (csum, cairo_image_surface_get_data (surf),
                       (gsize) cairo_image_surface_get_stride (surf) * 120);
    g_string_append_printf (out, "CAIRO_CLIP %s\n", g_checksum_get_string (csum));

    cairo_destroy (cr);
    cairo_surface_destroy (surf);
    g_object_unref (l);
    g_string_free (big, TRUE);
  }

  g_object_unref (ctx);
  return g_string_free (out, FALSE);
}

typedef struct {
  const char *expected;
  GMutex *init_mutex;
} ThreadData;

static gpointer
thread_worker (gpointer data)
{
  ThreadData *td = data;
  /* Warm per-thread fontmap metrics serialized to avoid upstream's static
   * in_get_metrics guard in pangocairo-font.c, then run the full sweep
   * concurrently across all threads. */
  g_mutex_lock (td->init_mutex);
  char *warm = run_sweep ();
  g_free (warm);
  g_mutex_unlock (td->init_mutex);

  char *res = run_sweep ();
  if (strcmp (res, td->expected) != 0)
    {
      const char *a = res, *b = td->expected;
      int line = 1;
      while (*a && *b && *a == *b)
        {
          if (*a == '\n') line++;
          a++; b++;
        }
      const char *la = a;
      while (la > res && la[-1] != '\n') la--;
      const char *lb = b;
      while (lb > td->expected && lb[-1] != '\n') lb--;
      g_printerr ("Thread mismatch at line %d:\n--- thr ---\n%.400s\n--- exp ---\n%.400s\n", line, la, lb);
      g_assert_not_reached ();
    }
  g_free (res);
  return NULL;
}

static char *argv0;

static void
test_differential (void)
{
  char *opt = run_sweep ();
  char *child_out = NULL;
  char *child_err = NULL;
  int status = 0;
  GError *error = NULL;
  char **envp = g_get_environ ();
  const char *child_argv[] = { argv0, "--dump", NULL };

  envp = g_environ_setenv (envp, "PANGO_SHAPE_CACHE", "0", TRUE);
  envp = g_environ_setenv (envp, "PANGO_ELLIPSIZE_REUSE", "0", TRUE);
  envp = g_environ_setenv (envp, "PANGO_ITEMIZE_FAST", "0", TRUE);
  envp = g_environ_setenv (envp, "PANGO_BREAK_FAST", "0", TRUE);
  envp = g_environ_setenv (envp, "PANGO_GLOBAL_SHAPE_CACHE", "0", TRUE);
  envp = g_environ_setenv (envp, "PANGO_FONT_EXTENTS_CACHE", "0", TRUE);
  envp = g_environ_setenv (envp, "PANGO_DRAW_FAST", "0", TRUE);
  envp = g_environ_setenv (envp, "PANGO_LAYOUT_FAST", "0", TRUE);

  g_assert_true (g_spawn_sync (NULL, (char **) child_argv, envp, 0, NULL, NULL,
                               &child_out, &child_err, &status, &error));
  g_assert_no_error (error);
  g_assert_cmpint (status, ==, 0);

  if (strcmp (opt, child_out) != 0)
    {
      /* Find first differing line for diagnostics */
      const char *a = opt, *b = child_out;
      int line = 1;
      while (*a && *b && *a == *b)
        {
          if (*a == '\n') line++;
          a++; b++;
        }
      g_test_message ("Mismatch at line %d:\n  opt: %.120s\n  ref: %.120s", line, a, b);
      g_test_fail ();
    }

  /* Thread safety check: 4 concurrent threads running the full sweep */
  GMutex init_mutex;
  g_mutex_init (&init_mutex);
  ThreadData td = { opt, &init_mutex };
  GThread *threads[4];
  for (int i = 0; i < 4; i++)
    threads[i] = g_thread_new ("pango-cache-thread", thread_worker, &td);
  for (int i = 0; i < 4; i++)
    g_thread_join (threads[i]);
  g_mutex_clear (&init_mutex);

  g_strfreev (envp);
  g_free (child_out);
  g_free (child_err);
  g_free (opt);
}

int
main (int argc, char *argv[])
{
  argv0 = argv[0];
  if (argc == 2 && strcmp (argv[1], "--dump") == 0)
    {
      char *s = run_sweep ();
      fputs (s, stdout);
      g_free (s);
      return 0;
    }

  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/pango/large-text-caches/differential", test_differential);
  return g_test_run ();
}
