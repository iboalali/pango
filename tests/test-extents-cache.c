/* Pango
 * test-extents-cache.c: the extents of a layout re-used across width
 * changes, against a layout that computes them fresh.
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
 * Free Software Foundation, Inc., 59 Temple Place - Suite 330,
 * Boston, MA 02111-1307, USA.
 */

/* A PangoLayout keeps its shaped text and the extents of its glyphs while
 * only its width (or another line breaking setting) changes. This test
 * sweeps one layout per text across widths and settings, with copies, font
 * changes and vertical text, and writes down every extent Pango reports:
 * the layout's, each line's, each run's, each cluster's and each
 * character's, ink and logical. It runs the same sweep in a child process
 * with PANGO_SHAPE_CACHE=0, where every extent is computed fresh from the
 * fonts, and the two must be the same, byte for byte. A second check
 * compares the re-used layout with a new layout at every step, in this
 * process.
 */

#include <string.h>
#include <glib.h>
#include <pango/pangocairo.h>

static const char *texts[] = {
  "A longer text. It wraps over several lines, so a taller tile shows more of it and a short tile cuts it off with an ellipsis at the end of the last line that fits.",
  "office affluent \xef\xac\x81nal waffle shuffle difficult ffi ffl \xe2\x80\x94 ligatures across breaks",
  "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 \xd8\xa8\xd8\xa7\xd9\x84\xd8\xb9\xd8\xa7\xd9\x84\xd9\x85\xd8\x8c \xd9\x87\xd8\xb0\xd8\xa7 \xd9\x86\xd8\xb5 \xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a mixed with English 123",
  "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xe3\x81\xae\xe3\x83\x86\xe3\x82\xad\xe3\x82\xb9\xe3\x83\x88\xe3\x81\xaf\xe5\x8d\x98\xe8\xaa\x9e\xe3\x81\xae\xe9\x96\x93\xe3\x81\xab\xe7\xa9\xba\xe7\x99\xbd\xe3\x81\x8c\xe3\x81\x82\xe3\x82\x8a\xe3\x81\xbe\xe3\x81\x9b\xe3\x82\x93\xe3\x80\x82\xe4\xb8\xad\xe6\x96\x87\xe4\xb9\x9f\xe6\x98\xaf\xe8\xbf\x99\xe6\xa0\xb7\xe3\x80\x82",
  "Emoji \xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7 family \xf0\x9f\x91\x8d\xf0\x9f\x8f\xbd and text that keeps going on",
  /* missing glyphs (hex boxes), a zero width joiner and space, controls */
  "Private \xee\x80\x80\xee\x80\x81 use and \xf4\x8f\xbf\xbd unassigned, zero\xe2\x80\x8bwidth\xe2\x80\x8d joiner, soft\xc2\xad" "hyphen and a\x01" "control",
  "First paragraph that wraps a little.\nSecond paragraph, also long enough to wrap twice.\n\nFourth after an empty one.",
  "Tabs\tbetween\twords\tand\tmore tabs\there",
};

static const char *markup =
  "<b>Bold</b> and <i>italic</i> and <span letter_spacing=\"2048\">spaced out</span> "
  "<span font_family=\"monospace\">mono text</span> <span size=\"x-large\">big</span> "
  "<u>underlined</u> <s>struck</s> <span overline=\"single\">over</span> "
  "<span underline=\"error\">error</span> <span underline=\"low\">low</span> "
  "<span rise=\"4000\">up</span> <sub>sub</sub> <span line_height=\"1.6\">tall lines</span> "
  "<span font_family=\"serif\" size=\"small\">small serif</span> words wrapping";

static void
append_rect (GString        *s,
             const char     *name,
             PangoRectangle *r)
{
  g_string_append_printf (s, "%s %d %d %d %d ", name, r->x, r->y, r->width, r->height);
}

static void
dump_layout (GString     *s,
             PangoLayout *layout)
{
  PangoRectangle ink, logical;
  PangoLayoutIter *iter;
  int i;

  pango_layout_get_extents (layout, &ink, &logical);
  append_rect (s, "layout", &ink);
  append_rect (s, "", &logical);
  g_string_append_printf (s, "baseline %d lines %d ellipsized %d unknown %d\n",
                          pango_layout_get_baseline (layout),
                          pango_layout_get_line_count (layout),
                          pango_layout_is_ellipsized (layout),
                          pango_layout_get_unknown_glyphs_count (layout));

  for (i = 0; i < pango_layout_get_line_count (layout); i++)
    {
      PangoLayoutLine *line = pango_layout_get_line_readonly (layout, i);
      int height;

      pango_layout_line_get_extents (line, &ink, &logical);
      pango_layout_line_get_height (line, &height);
      g_string_append_printf (s, " line %d+%d ", line->start_index, line->length);
      append_rect (s, "", &ink);
      append_rect (s, "", &logical);
      g_string_append_printf (s, "h %d\n", height);
    }

  iter = pango_layout_get_iter (layout);
  do
    {
      PangoLayoutRun *run = pango_layout_iter_get_run_readonly (iter);

      pango_layout_iter_get_line_extents (iter, &ink, &logical);
      append_rect (s, " iline", &ink);
      append_rect (s, "", &logical);
      pango_layout_iter_get_run_extents (iter, &ink, &logical);
      append_rect (s, "run", &ink);
      append_rect (s, "", &logical);
      if (run)
        g_string_append_printf (s, "item %d+%d glyphs %d",
                                run->item->offset, run->item->length,
                                run->glyphs->num_glyphs);
      g_string_append_c (s, '\n');
    }
  while (pango_layout_iter_next_run (iter));
  pango_layout_iter_free (iter);

  iter = pango_layout_get_iter (layout);
  g_string_append (s, " clusters");
  do
    {
      pango_layout_iter_get_cluster_extents (iter, &ink, &logical);
      g_string_append_printf (s, " %d:", pango_layout_iter_get_index (iter));
      append_rect (s, "", &ink);
      append_rect (s, "", &logical);
    }
  while (pango_layout_iter_next_cluster (iter));
  pango_layout_iter_free (iter);

  iter = pango_layout_get_iter (layout);
  g_string_append (s, "\n chars");
  do
    {
      pango_layout_iter_get_char_extents (iter, &logical);
      append_rect (s, "", &logical);
    }
  while (pango_layout_iter_next_char (iter));
  pango_layout_iter_free (iter);
  g_string_append_c (s, '\n');
}

/* The text of layout @t at step @k: a few steps change the font or the
 * text, the rest only line breaking settings. */
static void
set_content (PangoLayout *layout,
             int          t,
             int          k)
{
  PangoFontDescription *desc;
  int n = G_N_ELEMENTS (texts);

  if (t < n)
    pango_layout_set_text (layout, texts[t], -1);
  else if (t == n + 2)
    {
      /* more distinct glyphs than a layout keeps extents for */
      GString *s = g_string_new ("");

      for (gunichar c = 0x4e00; c < 0x4e00 + 1100; c++)
        g_string_append_unichar (s, c);
      pango_layout_set_text (layout, s->str, -1);
      g_string_free (s, TRUE);
    }
  else if (t == n)
    pango_layout_set_markup (layout, markup, -1);
  else if (t == n + 1)
    {
      /* shape attributes, which have extents of their own */
      PangoAttrList *attrs = pango_attr_list_new ();
      PangoRectangle ink = { 0, -20 * PANGO_SCALE, 12 * PANGO_SCALE, 20 * PANGO_SCALE };
      PangoRectangle logical = { 0, -22 * PANGO_SCALE, 14 * PANGO_SCALE, 26 * PANGO_SCALE };
      PangoAttribute *attr = pango_attr_shape_new (&ink, &logical);

      pango_layout_set_text (layout, "Shaped \xef\xbf\xbc object and \xef\xbf\xbc two of them in a line that wraps", -1);
      attr->start_index = 7;
      attr->end_index = 10;
      pango_attr_list_insert (attrs, pango_attribute_copy (attr));
      attr->start_index = 22;
      attr->end_index = 25;
      pango_attr_list_insert (attrs, attr);
      pango_layout_set_attributes (layout, attrs);
      pango_attr_list_unref (attrs);
    }

  desc = pango_font_description_from_string ((k / 12) % 2 ? "Sans Bold 13" : "Sans 11");
  pango_layout_set_font_description (layout, desc);
  pango_font_description_free (desc);
}

static void
set_breaking (PangoLayout *layout,
              int          k,
              int          width)
{
  static const PangoEllipsizeMode ellipsize[] = {
    PANGO_ELLIPSIZE_NONE, PANGO_ELLIPSIZE_END, PANGO_ELLIPSIZE_NONE,
    PANGO_ELLIPSIZE_MIDDLE, PANGO_ELLIPSIZE_NONE, PANGO_ELLIPSIZE_START,
  };
  static const PangoWrapMode wrap[] = {
    PANGO_WRAP_WORD_CHAR, PANGO_WRAP_WORD, PANGO_WRAP_CHAR,
  };

  pango_layout_set_width (layout, width * PANGO_SCALE);
  pango_layout_set_wrap (layout, wrap[k % 3]);
  pango_layout_set_ellipsize (layout, ellipsize[(k / 2) % 6]);
  pango_layout_set_height (layout, (k / 5) % 2 ? -2 : -1);
  pango_layout_set_justify (layout, (k / 7) % 2);
  pango_layout_set_indent (layout, (k / 9) % 2 ? 10 * PANGO_SCALE : 0);
  pango_layout_set_alignment (layout, (PangoAlignment) ((k / 4) % 3));
}

#define N_STEPS 60

static char *
dump_all (gboolean  check_fresh,
          int      *differ)
{
  GString *s = g_string_new ("");
  PangoFontMap *fontmap = pango_cairo_font_map_get_default ();

  for (int vertical = 0; vertical < 2; vertical++)
    for (int t = 0; t < (int) G_N_ELEMENTS (texts) + 3; t++)
      {
        PangoContext *context = pango_font_map_create_context (fontmap);
        PangoLayout *layout;

        if (vertical)
          {
            pango_context_set_base_gravity (context, PANGO_GRAVITY_EAST);
            pango_context_set_gravity_hint (context, PANGO_GRAVITY_HINT_NATURAL);
          }

        layout = pango_layout_new (context);
        set_content (layout, t, 0);

        for (int k = 0; k < N_STEPS; k++)
          {
            int width = k < N_STEPS / 2 ? 30 + 13 * k : 30 + 13 * (N_STEPS - k) + 5;
            GString *step;

            if (k > 0 && k % 12 == 0)
              set_content (layout, t, k);

            /* GtkLabel measures new widths on a copy */
            if (k % 7 == 3)
              {
                PangoLayout *copy;

                pango_layout_get_line_count (layout);
                copy = pango_layout_copy (layout);
                g_object_unref (layout);
                layout = copy;
              }

            set_breaking (layout, k, width);

            step = g_string_new ("");
            g_string_append_printf (step, "== vertical %d text %d step %d width %d\n",
                                    vertical, t, k, width);
            dump_layout (step, layout);

            if (check_fresh)
              {
                PangoLayout *fresh = pango_layout_new (context);
                GString *other = g_string_new ("");

                set_content (fresh, t, k);
                set_breaking (fresh, k, width);
                g_string_append_printf (other, "== vertical %d text %d step %d width %d\n",
                                        vertical, t, k, width);
                dump_layout (other, fresh);
                if (!g_string_equal (step, other))
                  {
                    if (*differ < 3)
                      g_test_message ("differs from a new layout: vertical %d text %d step %d",
                                      vertical, t, k);
                    (*differ)++;
                  }
                g_string_free (other, TRUE);
                g_object_unref (fresh);
              }

            g_string_append (s, step->str);
            g_string_free (step, TRUE);
          }

        g_object_unref (layout);
        g_object_unref (context);
      }

  return g_string_free (s, FALSE);
}

static char *self_path;

static void
test_extents_cache (void)
{
  char *cached, *fresh = NULL, *err = NULL;
  char *argv[] = { self_path, (char *) "--dump", NULL };
  char **envp;
  GError *error = NULL;
  int status;
  int differ = 0;

  cached = dump_all (TRUE, &differ);
  g_assert_cmpint (differ, ==, 0);

  envp = g_environ_setenv (g_get_environ (), "PANGO_SHAPE_CACHE", "0", TRUE);
  g_spawn_sync (NULL, argv, envp, G_SPAWN_DEFAULT, NULL, NULL,
                &fresh, &err, &status, &error);
  g_assert_no_error (error);
  g_spawn_check_wait_status (status, &error);
  g_assert_no_error (error);

  g_assert_cmpuint (strlen (cached), >, 100000);
  if (strcmp (cached, fresh) != 0)
    {
      char **a = g_strsplit (cached, "\n", -1);
      char **b = g_strsplit (fresh, "\n", -1);

      for (int i = 0; a[i] && b[i]; i++)
        if (strcmp (a[i], b[i]) != 0)
          {
            g_test_message ("first difference, line %d:\n  cached: %s\n  fresh:  %s", i, a[i], b[i]);
            break;
          }
      g_strfreev (a);
      g_strfreev (b);
    }
  g_assert_cmpstr (cached, ==, fresh);

  g_strfreev (envp);
  g_free (cached);
  g_free (fresh);
  g_free (err);
}

int
main (int argc, char *argv[])
{
  if (argc > 1 && strcmp (argv[1], "--dump") == 0)
    {
      int differ = 0;
      char *s = dump_all (FALSE, &differ);

      fputs (s, stdout);
      g_free (s);
      return 0;
    }

  /* this process lays out with the cache */
  g_unsetenv ("PANGO_SHAPE_CACHE");

  self_path = g_file_read_link ("/proc/self/exe", NULL);
  if (!self_path)
    self_path = g_strdup (argv[0]);

  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/layout/extents-cache", test_extents_cache);

  return g_test_run ();
}
