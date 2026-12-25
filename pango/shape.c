/* Pango
 * shape.c: Convert characters into glyphs.
 *
 * Copyright (C) 1999 Red Hat Software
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

#include "config.h"

#include <string.h>
#include <math.h>
#include <glib.h>

#include "pango-impl-utils.h"
#include "pango-glyph.h"

#include "pango-item-private.h"
#include "pango-font-private.h"
#include "pango-fontmap.h"

#include <hb-ot.h>

/* {{{ Harfbuzz shaping */
/* {{{ Buffer handling */

static hb_buffer_t *cached_buffer = NULL; /* MT-safe */
G_LOCK_DEFINE_STATIC (cached_buffer);

static hb_buffer_t *
acquire_buffer (gboolean *free_buffer)
{
  hb_buffer_t *buffer;

  if (G_LIKELY (G_TRYLOCK (cached_buffer)))
    {
      if (G_UNLIKELY (!cached_buffer))
        cached_buffer = hb_buffer_create ();

      buffer = cached_buffer;
      *free_buffer = FALSE;
    }
  else
    {
      buffer = hb_buffer_create ();
      *free_buffer = TRUE;
    }

  return buffer;
}

static void
release_buffer (hb_buffer_t *buffer,
                gboolean     free_buffer)
{
  if (G_LIKELY (!free_buffer))
    {
      hb_buffer_reset (buffer);
      G_UNLOCK (cached_buffer);
    }
  else
    hb_buffer_destroy (buffer);
}

/* }}} */
/* {{{ Use PangoFont with Harfbuzz */

typedef struct
{
  PangoFont *font;
  hb_font_t *parent;
  PangoShowFlags show_flags;
} PangoHbShapeContext;

static hb_bool_t
pango_hb_font_get_nominal_glyph (hb_font_t      *font,
                                 void           *font_data,
                                 hb_codepoint_t  unicode,
                                 hb_codepoint_t *glyph,
                                 void           *user_data G_GNUC_UNUSED)
{
  PangoHbShapeContext *context = (PangoHbShapeContext *) font_data;

  if (context->show_flags != 0)
    {
      if ((context->show_flags & PANGO_SHOW_SPACES) != 0 &&
          g_unichar_type (unicode) == G_UNICODE_SPACE_SEPARATOR)
        {
          /* Replace 0x20 by visible space, since we
           * don't draw a hex box for 0x20
           */
          if (unicode == 0x20)
            unicode = 0x2423;
          else
            {
              *glyph = PANGO_GET_UNKNOWN_GLYPH (unicode);
              return TRUE;
            }
        }

      if ((context->show_flags & PANGO_SHOW_IGNORABLES) != 0 &&
          pango_is_default_ignorable (unicode))
        {
          if (pango_get_ignorable (unicode))
            *glyph = PANGO_GET_UNKNOWN_GLYPH (unicode);
          else
            *glyph = PANGO_GLYPH_EMPTY;
          return TRUE;
        }

      if ((context->show_flags & PANGO_SHOW_LINE_BREAKS) != 0 &&
          unicode == 0x2028)
        {
          /* Always mark LS as unknown. If it ends up
           * at the line end, PangoLayout takes care of
           * hiding them, and if they end up in the middle
           * of a line, we are in single paragraph mode
           * and want to show the LS
           */
          *glyph = PANGO_GET_UNKNOWN_GLYPH (unicode);
          return TRUE;
        }
    }

  if (hb_font_get_nominal_glyph (context->parent, unicode, glyph))
    return TRUE;

  /* HarfBuzz knows how to synthesize other spaces from 0x20, so never
   * replace them with unknown glyphs, just tell HarfBuzz that we don't
   * have a glyph.
   *
   * For 0x20, on the other hand, we need to pretend that we have a glyph
   * and rely on our glyph extents code to provide a reasonable width for
   * PANGO_GET_UNKNOWN_WIDTH (0x20).
   */
  if (g_unichar_type (unicode) == G_UNICODE_SPACE_SEPARATOR)
    {
      if (unicode == 0x20)
        {
          *glyph = PANGO_GET_UNKNOWN_GLYPH (0x20);
          return TRUE;
        }

      return FALSE;
    }

  *glyph = PANGO_GET_UNKNOWN_GLYPH (unicode);

  /* We draw our own invalid-Unicode shape, so prevent HarfBuzz
   * from using REPLACEMENT CHARACTER.
   */
  if (unicode > 0x10FFFF)
    return TRUE;

  return FALSE;
}

static unsigned int
pango_hb_font_get_nominal_glyphs (hb_font_t            *font,
                                  void                 *font_data,
                                  unsigned int          count,
                                  const hb_codepoint_t *first_unicode,
                                  unsigned int          unicode_stride,
                                  hb_codepoint_t       *first_glyph,
                                  unsigned int          glyph_stride,
                                  void                 *user_data)
{
  PangoHbShapeContext *context = font_data;
  unsigned int done = 0;

  while (done < count)
    {
      unsigned int n = 0;

      if (context->show_flags == 0)
        n = hb_font_get_nominal_glyphs (context->parent, count - done,
                                        first_unicode, unicode_stride,
                                        first_glyph, glyph_stride);
      done += n;
      first_unicode = (const hb_codepoint_t *) ((const char *) first_unicode + n * unicode_stride);
      first_glyph = (hb_codepoint_t *) ((char *) first_glyph + n * glyph_stride);

      if (done == count ||
          !pango_hb_font_get_nominal_glyph (font, font_data, *first_unicode, first_glyph, user_data))
        break;

      done++;
      first_unicode = (const hb_codepoint_t *) ((const char *) first_unicode + unicode_stride);
      first_glyph = (hb_codepoint_t *) ((char *) first_glyph + glyph_stride);
    }

  return done;
}

static hb_position_t
pango_hb_font_get_glyph_h_advance (hb_font_t      *font,
                                   void           *font_data,
                                   hb_codepoint_t  glyph,
                                   void           *user_data G_GNUC_UNUSED)
{
  PangoHbShapeContext *context = (PangoHbShapeContext *) font_data;

  if (glyph & PANGO_GLYPH_UNKNOWN_FLAG)
    {
      PangoRectangle logical;

      pango_font_get_glyph_extents (context->font, glyph, NULL, &logical);
      return logical.width;
    }

  return hb_font_get_glyph_h_advance (context->parent, glyph);
}

static void
pango_hb_font_get_glyph_h_advances (hb_font_t            *font,
                                    void                 *font_data,
                                    unsigned int          count,
                                    const hb_codepoint_t *first_glyph,
                                    unsigned int          glyph_stride,
                                    hb_position_t        *first_advance,
                                    unsigned int          advance_stride,
                                    void                 *user_data)
{
  PangoHbShapeContext *context = font_data;

  while (count > 0)
    {
      const hb_codepoint_t *glyph = first_glyph;
      unsigned int n = 0;

      while (n < count && !(*glyph & PANGO_GLYPH_UNKNOWN_FLAG))
        {
          n++;
          glyph = (const hb_codepoint_t *) ((const char *) glyph + glyph_stride);
        }

      if (n > 0)
        hb_font_get_glyph_h_advances (context->parent, n, first_glyph, glyph_stride,
                                      first_advance, advance_stride);
      else
        {
          *first_advance = pango_hb_font_get_glyph_h_advance (font, font_data, *glyph, user_data);
          n = 1;
        }

      first_glyph = (const hb_codepoint_t *) ((const char *) first_glyph + n * glyph_stride);
      first_advance = (hb_position_t *) ((char *) first_advance + n * advance_stride);
      count -= n;
    }
}

static hb_position_t
pango_hb_font_get_glyph_v_advance (hb_font_t      *font,
                                   void           *font_data,
                                   hb_codepoint_t  glyph,
                                   void           *user_data G_GNUC_UNUSED)
{
  PangoHbShapeContext *context = (PangoHbShapeContext *) font_data;

  if (glyph & PANGO_GLYPH_UNKNOWN_FLAG)
    {
      PangoRectangle logical;

      pango_font_get_glyph_extents (context->font, glyph, NULL, &logical);
      return logical.height;
    }

  return hb_font_get_glyph_v_advance (context->parent, glyph);
}

static hb_bool_t
pango_hb_font_get_glyph_extents (hb_font_t          *font,
                                 void               *font_data,
                                 hb_codepoint_t      glyph,
                                 hb_glyph_extents_t *extents,
                                 void               *user_data G_GNUC_UNUSED)
{
  PangoHbShapeContext *context = (PangoHbShapeContext *) font_data;

  if (glyph & PANGO_GLYPH_UNKNOWN_FLAG)
    {
      PangoRectangle ink;

      pango_font_get_glyph_extents (context->font, glyph, &ink, NULL);

      extents->x_bearing = ink.x;
      extents->y_bearing = ink.y;
      extents->width     = ink.width;
      extents->height    = ink.height;

      return TRUE;
    }

  return hb_font_get_glyph_extents (context->parent, glyph, extents);
}

static hb_font_funcs_t *
pango_hb_get_font_funcs (void)
{
  static hb_font_funcs_t *funcs;

  if (G_UNLIKELY (g_once_init_enter (&funcs)))
    {
      hb_font_funcs_t *f = hb_font_funcs_create ();

      hb_font_funcs_set_nominal_glyph_func (f, pango_hb_font_get_nominal_glyph, NULL, NULL);
      hb_font_funcs_set_nominal_glyphs_func (f, pango_hb_font_get_nominal_glyphs, NULL, NULL);
      hb_font_funcs_set_glyph_h_advance_func (f, pango_hb_font_get_glyph_h_advance, NULL, NULL);
      hb_font_funcs_set_glyph_h_advances_func (f, pango_hb_font_get_glyph_h_advances, NULL, NULL);
      hb_font_funcs_set_glyph_v_advance_func (f, pango_hb_font_get_glyph_v_advance, NULL, NULL);
      hb_font_funcs_set_glyph_extents_func (f, pango_hb_font_get_glyph_extents, NULL, NULL);

      hb_font_funcs_make_immutable (f);
      g_once_init_leave (&funcs, f);
    }

  return funcs;
}

static hb_font_t *
pango_font_get_hb_font_for_context (PangoFont           *font,
                                    PangoHbShapeContext *context)
{
  hb_font_t *hb_font = pango_font_get_hb_font (font);

  context->font = font;
  context->parent = hb_font;

  hb_font = hb_font_create_sub_font (hb_font);
  hb_font_set_funcs (hb_font, pango_hb_get_font_funcs (), context, NULL);

  return hb_font;
}

/* }}} */
/* {{{ Utilities */

static PangoShowFlags
find_show_flags (const PangoAnalysis *analysis)
{
  GSList *l;
  PangoShowFlags flags = 0;

  for (l = analysis->extra_attrs; l; l = l->next)
    {
      PangoAttribute *attr = l->data;

      if (attr->klass->type == PANGO_ATTR_SHOW)
        flags |= ((PangoAttrInt*)attr)->value;
    }

  return flags;
}

static PangoTextTransform
find_text_transform (const PangoAnalysis *analysis)
{
  GSList *l;
  PangoTextTransform transform = PANGO_TEXT_TRANSFORM_NONE;

  for (l = analysis->extra_attrs; l; l = l->next)
    {
      PangoAttribute *attr = l->data;

      if (attr->klass->type == PANGO_ATTR_TEXT_TRANSFORM)
        transform = (PangoTextTransform) ((PangoAttrInt*)attr)->value;
    }

  return transform;
}

static gboolean
font_has_color (hb_font_t *font)
{
  hb_face_t *face;

  face = hb_font_get_face (font);

#if HB_VERSION_ATLEAST (7, 0, 0)
  if (hb_ot_color_has_paint (face))
    return TRUE;
#endif

  return hb_ot_color_has_layers (face) ||
         hb_ot_color_has_png (face) ||
         hb_ot_color_has_svg (face);
}

static gboolean
glyph_has_color (hb_font_t      *font,
                 hb_codepoint_t  glyph)
{
  hb_face_t *face;
  hb_blob_t *blob;

  face = hb_font_get_face (font);

#if HB_VERSION_ATLEAST (7, 0, 0)
  if (hb_ot_color_glyph_has_paint (face, glyph))
    return TRUE;
#endif

  if (hb_ot_color_glyph_get_layers (face, glyph, 0, NULL, NULL) > 0)
    return TRUE;

  if (hb_ot_color_has_png (face))
    {
      blob = hb_ot_color_glyph_reference_png (font, glyph);
      if (blob)
        {
          guint length = hb_blob_get_length (blob);
          hb_blob_destroy (blob);
          if (length > 0)
            return TRUE;
        }
    }

  if (hb_ot_color_has_svg (face))
    {
      blob = hb_ot_color_glyph_reference_svg (face, glyph);
      if (blob)
        {
          guint length = hb_blob_get_length (blob);
          hb_blob_destroy (blob);
          if (length > 0)
            return TRUE;
        }
    }

  return FALSE;
}

/* }}} */
/* {{{ Per-font cached HarfBuzz sub-font and per-fontmap shared shaping cache */

static gboolean
global_shape_cache_enabled (void)
{
  static gint enabled = -1;
  gint val = g_atomic_int_get (&enabled);

  if (G_UNLIKELY (val < 0))
    {
      val = g_strcmp0 (g_getenv ("PANGO_GLOBAL_SHAPE_CACHE"), "0") != 0 ? 1 : 0;
      g_atomic_int_set (&enabled, val);
    }

  return val != 0;
}

typedef struct {
  PangoHbShapeContext ctx;
  hb_font_t *hb_font;
  gboolean is_color;
} FontShapeData;

static void
font_shape_data_free (gpointer p)
{
  FontShapeData *d = p;
  hb_font_destroy (d->hb_font);
  g_slice_free (FontShapeData, d);
}

static FontShapeData *
get_font_shape_data (PangoFont *font)
{
  static GQuark quark = 0;
  FontShapeData *data;

  if (G_UNLIKELY (!quark))
    quark = g_quark_from_static_string ("pango-font-shape-data");

retry:
  data = g_object_get_qdata (G_OBJECT (font), quark);
  if (G_UNLIKELY (!data))
    {
      hb_font_t *parent = pango_font_get_hb_font (font);
      data = g_slice_new (FontShapeData);
      data->ctx.font = font;
      data->ctx.parent = parent;
      data->ctx.show_flags = 0;
      data->hb_font = hb_font_create_sub_font (parent);
      hb_font_set_funcs (data->hb_font, pango_hb_get_font_funcs (), &data->ctx, NULL);
      hb_font_make_immutable (data->hb_font);
      data->is_color = font_has_color (parent);

      if (!g_object_replace_qdata (G_OBJECT (font), quark, NULL,
                                   data, font_shape_data_free, NULL))
        {
          font_shape_data_free (data);
          goto retry;
        }
    }

  return data;
}

#define SHAPE_CACHE_SHARDS       16
#define SHAPE_CACHE_SETS         64
#define SHAPE_CACHE_WAYS         4
#define SHAPE_CACHE_SHARD_BYTES  (256 * 1024)
#define SHAPE_CACHE_MAX_ITEM_LEN 1024
#define SHAPE_CACHE_CTX_CHARS    8

typedef struct {
  PangoFont *font;
  PangoLanguage *language;
  guint64 hash;
  guint32 packed_flags;
  guint32 alloc_bytes;
  guint16 pre_len;
  guint16 item_len;
  guint16 post_len;
  guint16 num_features;
  int num_glyphs;
  /* Contiguous tail (8-byte aligned):
   *   PangoGlyphInfo glyphs[num_glyphs]
   *   int            log_clusters[num_glyphs]
   *   hb_feature_t   features[num_features]
   *   char           text[pre_len + item_len + post_len]
   */
} GlobalShapeEntry;

typedef struct {
  GlobalShapeEntry *ways[SHAPE_CACHE_WAYS];
  guint8 lru[SHAPE_CACHE_WAYS]; /* indices 0..WAYS-1, lru[0] = MRU */
} ShapeCacheSet;

typedef struct {
  GMutex lock;
  guint serial;
  gsize used_bytes;
  ShapeCacheSet sets[SHAPE_CACHE_SETS];
} ShapeCacheShard;

typedef struct {
  ShapeCacheShard shards[SHAPE_CACHE_SHARDS];
} GlobalShapeCache;

static inline PangoGlyphInfo *
entry_glyphs (GlobalShapeEntry *e)
{
  return (PangoGlyphInfo *) (void *) ((char *) e + ((sizeof (GlobalShapeEntry) + 7) & ~(gsize) 7));
}

static inline int *
entry_clusters (GlobalShapeEntry *e)
{
  return (int *) (void *) (entry_glyphs (e) + e->num_glyphs);
}

static inline hb_feature_t *
entry_features (GlobalShapeEntry *e)
{
  return (hb_feature_t *) (void *) (entry_clusters (e) + e->num_glyphs);
}

static inline char *
entry_text (GlobalShapeEntry *e)
{
  return (char *) (void *) (entry_features (e) + e->num_features);
}

static void
global_shape_entry_free (GlobalShapeEntry *e)
{
  if (!e)
    return;
  if (e->font)
    g_object_unref (e->font);
  g_free (e);
}

static void
shape_cache_shard_clear_locked (ShapeCacheShard *shard)
{
  for (guint s = 0; s < SHAPE_CACHE_SETS; s++)
    {
      for (guint w = 0; w < SHAPE_CACHE_WAYS; w++)
        {
          global_shape_entry_free (shard->sets[s].ways[w]);
          shard->sets[s].ways[w] = NULL;
          shard->sets[s].lru[w] = w;
        }
    }
  shard->used_bytes = 0;
}

static void
global_shape_cache_free (gpointer p)
{
  GlobalShapeCache *cache = p;
  for (guint i = 0; i < SHAPE_CACHE_SHARDS; i++)
    {
      shape_cache_shard_clear_locked (&cache->shards[i]);
      g_mutex_clear (&cache->shards[i].lock);
    }
  g_free (cache);
}

static GlobalShapeCache *
get_global_shape_cache (PangoFontMap *fontmap)
{
  static GQuark quark = 0;
  GlobalShapeCache *cache;

  if (G_UNLIKELY (!quark))
    quark = g_quark_from_static_string ("pango-global-shape-cache");

retry:
  cache = g_object_get_qdata (G_OBJECT (fontmap), quark);
  if (G_UNLIKELY (!cache))
    {
      guint serial = pango_font_map_get_serial (fontmap);
      cache = g_new0 (GlobalShapeCache, 1);
      for (guint i = 0; i < SHAPE_CACHE_SHARDS; i++)
        {
          g_mutex_init (&cache->shards[i].lock);
          cache->shards[i].serial = serial;
          for (guint s = 0; s < SHAPE_CACHE_SETS; s++)
            for (guint w = 0; w < SHAPE_CACHE_WAYS; w++)
              cache->shards[i].sets[s].lru[w] = w;
        }
      if (!g_object_replace_qdata (G_OBJECT (fontmap), quark, NULL,
                                   cache, global_shape_cache_free, NULL))
        {
          global_shape_cache_free (cache);
          goto retry;
        }
    }

  return cache;
}

static inline guint64
hash_mix64 (guint64 h)
{
  h ^= h >> 33;
  h *= 0xff51afd7ed558ccdULL;
  h ^= h >> 33;
  h *= 0xc4ceb9fe1a85ec53ULL;
  h ^= h >> 33;
  return h;
}

static inline guint64
hash_bytes (guint64 h, const void *data, gsize len)
{
  const guchar *p = data;
  while (len >= 8)
    {
      guint64 v;
      memcpy (&v, p, 8);
      h ^= v;
      h *= 0x100000001b3ULL;
      p += 8;
      len -= 8;
    }
  while (len > 0)
    {
      h ^= *p++;
      h *= 0x100000001b3ULL;
      len--;
    }
  return h;
}

typedef struct {
  PangoFontMap *fontmap;
  PangoFont *font;
  PangoLanguage *language;
  guint serial;
  guint64 hash;
  guint32 packed_flags;
  const char *ctx_start;
  guint16 pre_len;
  guint16 item_len;
  guint16 post_len;
  guint16 num_features;
  hb_feature_t norm_features[32];
} GlobalShapeKey;

static gboolean
build_global_shape_key (const char          *item_text,
                        int                  item_length,
                        const char          *paragraph_text,
                        int                  paragraph_length,
                        const PangoAnalysis *analysis,
                        PangoLogAttr        *log_attrs,
                        int                  num_chars,
                        PangoShapeFlags      flags,
                        PangoShowFlags       show_flags,
                        PangoTextTransform   transform,
                        const hb_feature_t  *features,
                        guint                num_features,
                        GlobalShapeKey      *key)
{
  PangoFontMap *fontmap;
  const char *pre_start;
  const char *post_end;
  const char *item_end = item_text + item_length;
  const char *para_end = paragraph_text + paragraph_length;
  unsigned int pre_offset;
  unsigned int post_end_offset;
  gboolean need_hyphen;
  gboolean removes_preceding;

  if (item_length <= 0 || item_length > SHAPE_CACHE_MAX_ITEM_LEN)
    return FALSE;
  if (transform == PANGO_TEXT_TRANSFORM_CAPITALIZE)
    return FALSE;

  need_hyphen = (analysis->flags & PANGO_ANALYSIS_FLAG_NEED_HYPHEN) != 0;
  removes_preceding = need_hyphen && log_attrs && log_attrs[num_chars].break_removes_preceding;

  fontmap = pango_font_get_font_map (analysis->font);
  if (!fontmap)
    return FALSE;

  /* Collect up to SHAPE_CACHE_CTX_CHARS codepoints of pre/post context */
  pre_start = item_text;
  if (pre_start > paragraph_text)
    {
      int left = SHAPE_CACHE_CTX_CHARS;
      while (pre_start > paragraph_text && left-- > 0)
        pre_start = g_utf8_prev_char (pre_start);
    }

  post_end = item_end;
  if (post_end < para_end)
    {
      int right = SHAPE_CACHE_CTX_CHARS;
      while (post_end < para_end && right-- > 0)
        post_end = g_utf8_next_char (post_end);
      if (post_end > para_end)
        post_end = para_end;
    }

  pre_offset = (unsigned int) (pre_start - paragraph_text);
  post_end_offset = (unsigned int) (post_end - paragraph_text);

  key->fontmap = fontmap;
  key->font = analysis->font;
  key->language = analysis->language;
  key->serial = pango_font_map_get_serial (fontmap);
  key->ctx_start = pre_start;
  key->pre_len = (guint16) (item_text - pre_start);
  key->item_len = (guint16) item_length;
  key->post_len = (guint16) (post_end - item_end);

  /* Normalize feature ranges relative to pre_start */
  guint out_nf = 0;
  for (guint i = 0; i < num_features; i++)
    {
      hb_feature_t f = features[i];
      if (f.end <= pre_offset || f.start >= post_end_offset)
        continue;
      f.start = (f.start <= pre_offset) ? 0 : (f.start - pre_offset);
      f.end = (f.end >= post_end_offset) ? G_MAXUINT : (f.end - pre_offset);
      key->norm_features[out_nf++] = f;
    }
  key->num_features = (guint16) out_nf;

  key->packed_flags = ((guint32) (analysis->script & 0xff)) |
                      ((guint32) (analysis->gravity & 0x7) << 8) |
                      ((guint32) (analysis->level & 1) << 11) |
                      ((guint32) (flags & 0xf) << 12) |
                      ((guint32) (show_flags & 0xf) << 16) |
                      ((guint32) (transform & 0x7) << 20) |
                      ((guint32) (need_hyphen ? 1 : 0) << 23) |
                      ((guint32) (removes_preceding ? 1 : 0) << 24);

  guint64 h = 0xcbf29ce484222325ULL;
  h ^= (guint64) (guintptr) key->font;
  h *= 0x100000001b3ULL;
  h ^= (guint64) (guintptr) key->language;
  h *= 0x100000001b3ULL;
  h ^= ((guint64) key->packed_flags << 32) |
       ((guint64) key->pre_len << 20) |
       ((guint64) key->item_len << 8) |
       ((guint64) key->post_len);
  h *= 0x100000001b3ULL;
  h = hash_bytes (h, key->ctx_start, (gsize) key->pre_len + key->item_len + key->post_len);
  if (out_nf > 0)
    h = hash_bytes (h, key->norm_features, out_nf * sizeof (hb_feature_t));
  key->hash = hash_mix64 (h);
  return TRUE;
}

static gboolean
global_shape_cache_lookup (const GlobalShapeKey *key,
                           PangoGlyphString     *glyphs)
{
  GlobalShapeCache *cache = get_global_shape_cache (key->fontmap);
  ShapeCacheShard *shard = &cache->shards[key->hash & (SHAPE_CACHE_SHARDS - 1)];
  guint set_idx = (guint) ((key->hash >> 4) & (SHAPE_CACHE_SETS - 1));
  gsize total_text = (gsize) key->pre_len + key->item_len + key->post_len;

  g_mutex_lock (&shard->lock);
  if (G_UNLIKELY (shard->serial != key->serial))
    {
      shape_cache_shard_clear_locked (shard);
      shard->serial = key->serial;
      g_mutex_unlock (&shard->lock);
      return FALSE;
    }

  ShapeCacheSet *set = &shard->sets[set_idx];
  for (guint pos = 0; pos < SHAPE_CACHE_WAYS; pos++)
    {
      guint w = set->lru[pos];
      GlobalShapeEntry *e = set->ways[w];
      if (!e || e->hash != key->hash)
        continue;
      if (e->font == key->font &&
          e->language == key->language &&
          e->packed_flags == key->packed_flags &&
          e->pre_len == key->pre_len &&
          e->item_len == key->item_len &&
          e->post_len == key->post_len &&
          e->num_features == key->num_features &&
          memcmp (entry_text (e), key->ctx_start, total_text) == 0 &&
          (key->num_features == 0 ||
           memcmp (entry_features (e), key->norm_features,
                   key->num_features * sizeof (hb_feature_t)) == 0))
        {
          if (pos != 0)
            {
              memmove (&set->lru[1], &set->lru[0], pos);
              set->lru[0] = (guint8) w;
            }
          pango_glyph_string_set_size (glyphs, e->num_glyphs);
          memcpy (glyphs->glyphs, entry_glyphs (e),
                  (gsize) e->num_glyphs * sizeof (PangoGlyphInfo));
          memcpy (glyphs->log_clusters, entry_clusters (e),
                  (gsize) e->num_glyphs * sizeof (int));
          g_mutex_unlock (&shard->lock);
          return TRUE;
        }
    }

  g_mutex_unlock (&shard->lock);
  return FALSE;
}

static void
global_shape_cache_insert (const GlobalShapeKey   *key,
                           const PangoGlyphString *glyphs)
{
  if (glyphs->num_glyphs <= 0)
    return;

  gsize header_bytes = (sizeof (GlobalShapeEntry) + 7) & ~(gsize) 7;
  gsize glyphs_bytes = (gsize) glyphs->num_glyphs * (sizeof (PangoGlyphInfo) + sizeof (int));
  gsize feat_bytes = (gsize) key->num_features * sizeof (hb_feature_t);
  gsize text_bytes = (gsize) key->pre_len + key->item_len + key->post_len;
  gsize total_bytes = header_bytes + glyphs_bytes + feat_bytes + text_bytes;

  if (total_bytes > SHAPE_CACHE_SHARD_BYTES / 4)
    return;

  GlobalShapeEntry *e = g_malloc (total_bytes);
  e->font = g_object_ref (key->font);
  e->language = key->language;
  e->hash = key->hash;
  e->packed_flags = key->packed_flags;
  e->alloc_bytes = (guint32) total_bytes;
  e->pre_len = key->pre_len;
  e->item_len = key->item_len;
  e->post_len = key->post_len;
  e->num_features = key->num_features;
  e->num_glyphs = glyphs->num_glyphs;

  memcpy (entry_glyphs (e), glyphs->glyphs,
          (gsize) glyphs->num_glyphs * sizeof (PangoGlyphInfo));
  memcpy (entry_clusters (e), glyphs->log_clusters,
          (gsize) glyphs->num_glyphs * sizeof (int));
  if (key->num_features > 0)
    memcpy (entry_features (e), key->norm_features, feat_bytes);
  memcpy (entry_text (e), key->ctx_start, text_bytes);

  GlobalShapeCache *cache = get_global_shape_cache (key->fontmap);
  ShapeCacheShard *shard = &cache->shards[key->hash & (SHAPE_CACHE_SHARDS - 1)];
  guint set_idx = (guint) ((key->hash >> 4) & (SHAPE_CACHE_SETS - 1));

  g_mutex_lock (&shard->lock);
  if (G_UNLIKELY (shard->serial != key->serial))
    {
      shape_cache_shard_clear_locked (shard);
      shard->serial = key->serial;
    }

  /* Evict LRU slot in this set */
  ShapeCacheSet *set = &shard->sets[set_idx];
  guint victim_w = set->lru[SHAPE_CACHE_WAYS - 1];
  if (set->ways[victim_w])
    {
      shard->used_bytes -= set->ways[victim_w]->alloc_bytes;
      global_shape_entry_free (set->ways[victim_w]);
    }
  set->ways[victim_w] = e;
  shard->used_bytes += total_bytes;
  memmove (&set->lru[1], &set->lru[0], SHAPE_CACHE_WAYS - 1);
  set->lru[0] = (guint8) victim_w;

  /* Enforce strict per-shard byte budget */
  if (G_UNLIKELY (shard->used_bytes > SHAPE_CACHE_SHARD_BYTES))
    {
      for (guint s = 0; s < SHAPE_CACHE_SETS && shard->used_bytes > SHAPE_CACHE_SHARD_BYTES; s++)
        {
          if (s == set_idx)
            continue;
          ShapeCacheSet *es = &shard->sets[s];
          guint ew = es->lru[SHAPE_CACHE_WAYS - 1];
          if (es->ways[ew])
            {
              shard->used_bytes -= es->ways[ew]->alloc_bytes;
              global_shape_entry_free (es->ways[ew]);
              es->ways[ew] = NULL;
            }
        }
    }

  g_mutex_unlock (&shard->lock);
}

/* }}} */

static void
pango_hb_shape (const char          *item_text,
                int                  item_length,
                const char          *paragraph_text,
                int                  paragraph_length,
                const PangoAnalysis *analysis,
                PangoLogAttr        *log_attrs,
                int                  num_chars,
                PangoGlyphString    *glyphs,
                PangoShapeFlags      flags,
                PangoShowFlags       show_flags,
                PangoTextTransform   transform,
                const hb_feature_t  *features,
                guint                num_features)
{
  PangoHbShapeContext context = { 0, };
  hb_buffer_flags_t hb_buffer_flags;
  hb_font_t *hb_font;
  gboolean destroy_hb_font = FALSE;
  hb_buffer_t *hb_buffer;
  hb_direction_t hb_direction;
  gboolean free_buffer;
  hb_glyph_info_t *hb_glyph;
  hb_glyph_position_t *hb_position;
  int last_cluster;
  guint i, num_glyphs;
  unsigned int item_offset = item_text - paragraph_text;
  PangoGlyphInfo *infos;
  int hyphen_index;
  gboolean font_is_color;

  g_return_if_fail (analysis != NULL);
  g_return_if_fail (analysis->font != NULL);

  if (show_flags == 0 && global_shape_cache_enabled ())
    {
      FontShapeData *fsd = get_font_shape_data (analysis->font);
      hb_font = fsd->hb_font;
      font_is_color = fsd->is_color;
    }
  else
    {
      context.show_flags = show_flags;
      hb_font = pango_font_get_hb_font_for_context (analysis->font, &context);
      destroy_hb_font = TRUE;
      font_is_color = font_has_color (hb_font);
    }

  hb_buffer = acquire_buffer (&free_buffer);

  hb_direction = PANGO_GRAVITY_IS_VERTICAL (analysis->gravity) ? HB_DIRECTION_TTB : HB_DIRECTION_LTR;
  if (analysis->level % 2)
    hb_direction = HB_DIRECTION_REVERSE (hb_direction);
  if (PANGO_GRAVITY_IS_IMPROPER (analysis->gravity))
    hb_direction = HB_DIRECTION_REVERSE (hb_direction);

  hb_buffer_flags = (HB_BUFFER_FLAG_BOT |
                     HB_BUFFER_FLAG_EOT |
                     HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT);

  if (flags & PANGO_SHAPE_NOT_START_OF_PARAGRAPH)
    hb_buffer_flags &= ~HB_BUFFER_FLAG_BOT;
  if (flags & PANGO_SHAPE_NOT_END_OF_PARAGRAPH)
    hb_buffer_flags &= ~HB_BUFFER_FLAG_EOT;

  if (show_flags & PANGO_SHOW_IGNORABLES)
    hb_buffer_flags |= HB_BUFFER_FLAG_PRESERVE_DEFAULT_IGNORABLES;

  /* setup buffer */

  hb_buffer_set_direction (hb_buffer, hb_direction);
  hb_buffer_set_script (hb_buffer, (hb_script_t) g_unicode_script_to_iso15924 (analysis->script));
  hb_buffer_set_language (hb_buffer, hb_language_from_string (pango_language_to_string (analysis->language), -1));
  hb_buffer_set_cluster_level (hb_buffer, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
  hb_buffer_set_flags (hb_buffer, hb_buffer_flags);
  hb_buffer_set_invisible_glyph (hb_buffer, PANGO_GLYPH_EMPTY);

  if (analysis->flags & PANGO_ANALYSIS_FLAG_NEED_HYPHEN)
    {
      const char *p = paragraph_text + item_offset + item_length;
      int last_char_len = p - g_utf8_prev_char (p);

      hyphen_index = item_offset + item_length - last_char_len;

      if (log_attrs && log_attrs[num_chars].break_removes_preceding)
        item_length -= last_char_len;
    }

  /* Add pre-context */
  hb_buffer_add_utf8 (hb_buffer, paragraph_text, item_offset, item_offset, 0);

  if (transform == PANGO_TEXT_TRANSFORM_NONE)
    {
      hb_buffer_add_utf8 (hb_buffer, paragraph_text, item_offset + item_length, item_offset, item_length);
    }
  else
    {
      const char *p;
      int i;

      /* Transform the item text according to text transform.
       * Note: we assume text transforms won't cross font boundaries
       */
      for (p = paragraph_text + item_offset, i = 0;
           p < paragraph_text + item_offset + item_length;
           p = g_utf8_next_char (p), i++)
        {
          int index = p - paragraph_text;
          gunichar ch = g_utf8_get_char (p);
          char *str = NULL;

          switch (transform)
            {
            case PANGO_TEXT_TRANSFORM_LOWERCASE:
              if (g_unichar_isalnum (ch))
                str = g_utf8_strdown (p, g_utf8_next_char (p) - p);
              break;

            case PANGO_TEXT_TRANSFORM_UPPERCASE:
              if (g_unichar_isalnum (ch))
                str = g_utf8_strup (p, g_utf8_next_char (p) - p);
              break;

            case PANGO_TEXT_TRANSFORM_CAPITALIZE:
              if (log_attrs && log_attrs[i].is_word_start)
                ch = g_unichar_totitle (ch);
              break;

            case PANGO_TEXT_TRANSFORM_NONE:
            default:
              g_assert_not_reached ();
            }

          if (str)
            {
              for (const char *q = str; *q; q = g_utf8_next_char (q))
                {
                  ch = g_utf8_get_char (q);
                  hb_buffer_add (hb_buffer, ch, index);
                }
              g_free (str);
            }
          else
            hb_buffer_add (hb_buffer, ch, index);
        }
    }

  /* Add post-context */
  hb_buffer_add_utf8 (hb_buffer, paragraph_text, paragraph_length, item_offset + item_length, 0);

  if (analysis->flags & PANGO_ANALYSIS_FLAG_NEED_HYPHEN)
    {
      /* Insert either a Unicode or ASCII hyphen. We may
       * want to look for script-specific hyphens here.
       */
      hb_codepoint_t glyph;

      /* Note: We rely on hb_buffer_add clearing existing post-context */
      if (hb_font_get_nominal_glyph (hb_font, 0x2010, &glyph))
        hb_buffer_add (hb_buffer, 0x2010, hyphen_index);
      else if (hb_font_get_nominal_glyph (hb_font, '-', &glyph))
        hb_buffer_add (hb_buffer, '-', hyphen_index);
    }

  hb_shape (hb_font, hb_buffer, features, num_features);

  if (PANGO_GRAVITY_IS_IMPROPER (analysis->gravity))
    hb_buffer_reverse (hb_buffer);

  /* buffer output */
  num_glyphs = hb_buffer_get_length (hb_buffer);
  hb_glyph = hb_buffer_get_glyph_infos (hb_buffer, NULL);
  pango_glyph_string_set_size (glyphs, num_glyphs);
  infos = glyphs->glyphs;
  last_cluster = -1;

  for (i = 0; i < num_glyphs; i++)
    {
      infos[i].glyph = hb_glyph->codepoint;
      glyphs->log_clusters[i] = hb_glyph->cluster - item_offset;
      infos[i].attr.is_cluster_start = glyphs->log_clusters[i] != last_cluster;
      infos[i].attr.is_color = font_is_color && glyph_has_color (hb_font, hb_glyph->codepoint);
      infos[i].attr.unsafe_to_break =
        (hb_glyph_info_get_glyph_flags (hb_glyph) & HB_GLYPH_FLAG_UNSAFE_TO_BREAK) != 0;
      infos[i].attr.unsafe_to_concat =
        (hb_glyph_info_get_glyph_flags (hb_glyph) & HB_GLYPH_FLAG_UNSAFE_TO_CONCAT) != 0;
      hb_glyph++;
      last_cluster = glyphs->log_clusters[i];
    }

  hb_position = hb_buffer_get_glyph_positions (hb_buffer, NULL);
  if (PANGO_GRAVITY_IS_VERTICAL (analysis->gravity))
    for (i = 0; i < num_glyphs; i++)
      {
        /* 90 degrees rotation counter-clockwise. */
        infos[i].geometry.width    = - hb_position->y_advance;
        infos[i].geometry.x_offset = - hb_position->y_offset;
        infos[i].geometry.y_offset = - hb_position->x_offset;
        hb_position++;
      }
  else /* horizontal */
    for (i = 0; i < num_glyphs; i++)
      {
        infos[i].geometry.width    =   hb_position->x_advance;
        infos[i].geometry.x_offset =   hb_position->x_offset;
        infos[i].geometry.y_offset = - hb_position->y_offset;
        hb_position++;
      }

  release_buffer (hb_buffer, free_buffer);
  if (destroy_hb_font)
    hb_font_destroy (hb_font);
}

/* }}} */
/* {{{ Fallback shaping */

/* This is not meant to produce reasonable results */

static void
fallback_shape (const char          *text,
                unsigned int         length,
                const PangoAnalysis *analysis,
                PangoGlyphString    *glyphs)
{
  int n_chars;
  const char *p;
  int cluster = 0;
  int i;

  n_chars = text ? pango_utf8_strlen (text, length) : 0;

  pango_glyph_string_set_size (glyphs, n_chars);

  p = text;
  for (i = 0; i < n_chars; i++)
    {
      gunichar wc;
      PangoGlyph glyph;
      PangoRectangle logical_rect;

      wc = g_utf8_get_char (p);

      if (g_unichar_type (wc) != G_UNICODE_NON_SPACING_MARK)
        cluster = p - text;

      if (pango_is_zero_width (wc))
        glyph = PANGO_GLYPH_EMPTY;
      else
        glyph = PANGO_GET_UNKNOWN_GLYPH (wc);

      pango_font_get_glyph_extents (analysis->font, glyph, NULL, &logical_rect);

      glyphs->glyphs[i].glyph = glyph;

      glyphs->glyphs[i].geometry.x_offset = 0;
      glyphs->glyphs[i].geometry.y_offset = 0;
      glyphs->glyphs[i].geometry.width = logical_rect.width;
      glyphs->glyphs[i].attr = (PangoGlyphVisAttr) { 0 };

      glyphs->log_clusters[i] = cluster;

      p = g_utf8_next_char (p);
    }

  if (analysis->level & 1)
    pango_glyph_string_reverse_range (glyphs, 0, glyphs->num_glyphs);
}

/*  }}} */
/* {{{ Shaping implementation */

static void
pango_shape_internal (const char          *item_text,
                      int                  item_length,
                      const char          *paragraph_text,
                      int                  paragraph_length,
                      const PangoAnalysis *analysis,
                      PangoLogAttr        *log_attrs,
                      int                  num_chars,
                      PangoGlyphString    *glyphs,
                      PangoShapeFlags      flags)
{
  int i;
  int last_cluster;

  glyphs->num_glyphs = 0;

  if (item_length == -1)
    item_length = strlen (item_text);

  if (!paragraph_text)
    {
      paragraph_text = item_text;
      paragraph_length = item_length;
    }
  if (paragraph_length == -1)
    paragraph_length = strlen (paragraph_text);

  g_return_if_fail (paragraph_text <= item_text);
  g_return_if_fail (paragraph_text + paragraph_length >= item_text + item_length);

  gboolean cache_key_valid = FALSE;
  GlobalShapeKey cache_key;

  if (analysis->font)
    {
      PangoShowFlags show_flags = find_show_flags (analysis);
      PangoTextTransform transform = find_text_transform (analysis);
      hb_feature_t features[32];
      guint num_features = 0;

      pango_analysis_collect_features (analysis, features, G_N_ELEMENTS (features), &num_features);

      if (global_shape_cache_enabled () &&
          build_global_shape_key (item_text, item_length,
                                  paragraph_text, paragraph_length,
                                  analysis, log_attrs, num_chars,
                                  flags, show_flags, transform,
                                  features, num_features, &cache_key))
        {
          cache_key_valid = TRUE;
          if (global_shape_cache_lookup (&cache_key, glyphs))
            return;
        }

      pango_hb_shape (item_text, item_length,
                      paragraph_text, paragraph_length,
                      analysis,
                      log_attrs, num_chars,
                      glyphs, flags,
                      show_flags, transform,
                      features, num_features);

      if (G_UNLIKELY (glyphs->num_glyphs == 0))
        {
          cache_key_valid = FALSE;
          /* If a font has been correctly chosen, but no glyphs are output,
           * there's probably something wrong with the font.
           *
           * Trying to be informative, we print out the font description,
           * and the text, but to not flood the terminal with
           * zillions of the message, we set a flag to only err once per
           * font.
           */
          GQuark warned_quark = g_quark_from_static_string ("pango-shape-fail-warned");

          if (!g_object_get_qdata (G_OBJECT (analysis->font), warned_quark))
            {
              PangoFontDescription *desc;
              char *font_name;

              desc = pango_font_describe (analysis->font);
              font_name = pango_font_description_to_string (desc);
              pango_font_description_free (desc);

              g_warning ("shaping failure, expect ugly output. font='%s', text='%.*s'",
                         font_name, item_length, item_text);

              g_free (font_name);

              g_object_set_qdata (G_OBJECT (analysis->font), warned_quark,
                                  GINT_TO_POINTER (1));
            }
        }
    }
  else
    glyphs->num_glyphs = 0;

  if (G_UNLIKELY (!glyphs->num_glyphs))
    {
      fallback_shape (item_text, item_length, analysis, glyphs);
      if (G_UNLIKELY (!glyphs->num_glyphs))
        return;
    }

  /* make sure last_cluster is invalid */
  last_cluster = glyphs->log_clusters[0] - 1;
  for (i = 0; i < glyphs->num_glyphs; i++)
    {
      /* Set glyphs[i].attr.is_cluster_start based on log_clusters[] */
      if (glyphs->log_clusters[i] != last_cluster)
        {
          glyphs->glyphs[i].attr.is_cluster_start = TRUE;
          last_cluster = glyphs->log_clusters[i];
        }
      else
        glyphs->glyphs[i].attr.is_cluster_start = FALSE;


      /* Shift glyph if width is negative, and negate width.
       * This is useful for rotated font matrices and shouldn't
       * harm in normal cases.
       */
      if (glyphs->glyphs[i].geometry.width < 0)
        {
          glyphs->glyphs[i].geometry.width = -glyphs->glyphs[i].geometry.width;
          glyphs->glyphs[i].geometry.x_offset += glyphs->glyphs[i].geometry.width;
        }
    }

  /* Make sure glyphstring direction conforms to analysis->level */
  if (G_UNLIKELY ((analysis->level & 1) &&
                  glyphs->log_clusters[0] < glyphs->log_clusters[glyphs->num_glyphs - 1]))
    {
      g_warning ("Expected RTL run but got LTR. Fixing.");

      /* *Fix* it so we don't crash later */
      pango_glyph_string_reverse_range (glyphs, 0, glyphs->num_glyphs);
    }

  if (flags & PANGO_SHAPE_ROUND_POSITIONS)
    {
      if (analysis->font && pango_font_is_hinted (analysis->font))
        {
          double x_scale_inv, y_scale_inv;
          double x_scale, y_scale;

          pango_font_get_scale_factors (analysis->font, &x_scale_inv, &y_scale_inv);

          if (PANGO_GRAVITY_IS_IMPROPER (analysis->gravity))
            {
              x_scale_inv = -x_scale_inv;
              y_scale_inv = -y_scale_inv;
            }

          x_scale = 1.0 / x_scale_inv;
          y_scale = 1.0 / y_scale_inv;

          if (x_scale == 1.0 && y_scale == 1.0)
            {
              for (i = 0; i < glyphs->num_glyphs; i++)
                glyphs->glyphs[i].geometry.width = PANGO_UNITS_ROUND (glyphs->glyphs[i].geometry.width);
            }
          else
            {
    #if 0
                  if (PANGO_GRAVITY_IS_VERTICAL (analysis->gravity))
                    {
                      /* XXX */
                      double tmp = x_scale;
                      x_scale = y_scale;
                      y_scale = -tmp;
                    }
    #endif
    #define HINT(value, scale_inv, scale) (PANGO_UNITS_ROUND ((int) ((value) * scale)) * scale_inv)
    #define HINT_X(value) HINT ((value), x_scale, x_scale_inv)
    #define HINT_Y(value) HINT ((value), y_scale, y_scale_inv)
              for (i = 0; i < glyphs->num_glyphs; i++)
                {
                  glyphs->glyphs[i].geometry.width    = HINT_X (glyphs->glyphs[i].geometry.width);
                  glyphs->glyphs[i].geometry.x_offset = HINT_X (glyphs->glyphs[i].geometry.x_offset);
                  glyphs->glyphs[i].geometry.y_offset = HINT_Y (glyphs->glyphs[i].geometry.y_offset);
                }
    #undef HINT_Y
    #undef HINT_X
    #undef HINT
            }
        }
      else
        {
          for (i = 0; i < glyphs->num_glyphs; i++)
            {
              glyphs->glyphs[i].geometry.width =
                PANGO_UNITS_ROUND (glyphs->glyphs[i].geometry.width);
              glyphs->glyphs[i].geometry.x_offset =
                PANGO_UNITS_ROUND (glyphs->glyphs[i].geometry.x_offset);
              glyphs->glyphs[i].geometry.y_offset =
                PANGO_UNITS_ROUND (glyphs->glyphs[i].geometry.y_offset);
            }
        }
    }

  if (cache_key_valid && glyphs->num_glyphs > 0)
    global_shape_cache_insert (&cache_key, glyphs);
}

/* }}} */
/* {{{ Public API */

/**
 * pango_shape:
 * @text: the text to process
 * @length: the length (in bytes) of @text
 * @analysis: `PangoAnalysis` structure from [func@Pango.itemize]
 * @glyphs: (out caller-allocates): glyph string in which to store results
 *
 * Convert the characters in @text into glyphs.
 *
 * Given a segment of text and the corresponding `PangoAnalysis` structure
 * returned from [func@Pango.itemize], convert the characters into glyphs. You
 * may also pass in only a substring of the item from [func@Pango.itemize].
 *
 * It is recommended that you use [func@Pango.shape_full] instead, since
 * that API allows for shaping interaction happening across text item
 * boundaries.
 *
 * Some aspects of hyphen insertion and text transformation (in particular,
 * capitalization) require log attrs, and thus can only be handled by
 * [func@Pango.shape_item].
 *
 * Note that the extra attributes in the @analyis that is returned from
 * [func@Pango.itemize] have indices that are relative to the entire paragraph,
 * so you need to subtract the item offset from their indices before
 * calling [func@Pango.shape].
 */
void
pango_shape (const char          *text,
             int                  length,
             const PangoAnalysis *analysis,
             PangoGlyphString    *glyphs)
{
  pango_shape_full (text, length, text, length, analysis, glyphs);
}

/**
 * pango_shape_full:
 * @item_text: valid UTF-8 text to shape.
 * @item_length: the length (in bytes) of @item_text. -1 means nul-terminated text.
 * @paragraph_text: (nullable): text of the paragraph (see details).
 * @paragraph_length: the length (in bytes) of @paragraph_text. -1 means nul-terminated text.
 * @analysis: `PangoAnalysis` structure from [func@Pango.itemize].
 * @glyphs: (out caller-allocates): glyph string in which to store results.
 *
 * Convert the characters in @text into glyphs.
 *
 * Given a segment of text and the corresponding `PangoAnalysis` structure
 * returned from [func@Pango.itemize], convert the characters into glyphs.
 * You may also pass in only a substring of the item from [func@Pango.itemize].
 *
 * This is similar to [func@Pango.shape], except it also can optionally take
 * the full paragraph text as input, which will then be used to perform
 * certain cross-item shaping interactions. If you have access to the broader
 * text of which @item_text is part of, provide the broader text as
 * @paragraph_text. If @paragraph_text is %NULL, item text is used instead.
 *
 * Some aspects of hyphen insertion and text transformation (in particular,
 * capitalization) require log attrs, and thus can only be handled by
 * [func@Pango.shape_item].
 *
 * Note that the extra attributes in the @analyis that is returned from
 * [func@Pango.itemize] have indices that are relative to the entire paragraph,
 * so you do not pass the full paragraph text as @paragraph_text, you need
 * to subtract the item offset from their indices before calling
 * [func@Pango.shape_full].
 *
 * Since: 1.32
 */
void
pango_shape_full (const char          *item_text,
                  int                  item_length,
                  const char          *paragraph_text,
                  int                  paragraph_length,
                  const PangoAnalysis *analysis,
                  PangoGlyphString    *glyphs)
{
  pango_shape_with_flags (item_text, item_length,
                          paragraph_text, paragraph_length,
                          analysis,
                          glyphs,
                          PANGO_SHAPE_NONE);
}

/**
 * pango_shape_with_flags:
 * @item_text: valid UTF-8 text to shape
 * @item_length: the length (in bytes) of @item_text.
 *     -1 means nul-terminated text.
 * @paragraph_text: (nullable): text of the paragraph (see details).
 * @paragraph_length: the length (in bytes) of @paragraph_text.
 *     -1 means nul-terminated text.
 * @analysis:  `PangoAnalysis` structure from [func@Pango.itemize]
 * @glyphs: (out caller-allocates): glyph string in which to store results
 * @flags: flags influencing the shaping process
 *
 * Convert the characters in @text into glyphs.
 *
 * Given a segment of text and the corresponding `PangoAnalysis` structure
 * returned from [func@Pango.itemize], convert the characters into glyphs.
 * You may also pass in only a substring of the item from [func@Pango.itemize].
 *
 * This is similar to [func@Pango.shape_full], except it also takes flags
 * that can influence the shaping process.
 *
 * Some aspects of hyphen insertion and text transformation (in particular,
 * capitalization) require log attrs, and thus can only be handled by
 * [func@Pango.shape_item].
 *
 * Note that the extra attributes in the @analyis that is returned from
 * [func@Pango.itemize] have indices that are relative to the entire paragraph,
 * so you do not pass the full paragraph text as @paragraph_text, you need
 * to subtract the item offset from their indices before calling
 * [func@Pango.shape_with_flags].
 *
 * Since: 1.44
 */
void
pango_shape_with_flags (const char          *item_text,
                        int                  item_length,
                        const char          *paragraph_text,
                        int                  paragraph_length,
                        const PangoAnalysis *analysis,
                        PangoGlyphString    *glyphs,
                        PangoShapeFlags      flags)
{
  pango_shape_internal (item_text, item_length,
                        paragraph_text, paragraph_length,
                        analysis, NULL, 0,
                        glyphs, flags);
}

/**
 * pango_shape_item:
 * @item: `PangoItem` to shape
 * @paragraph_text: (nullable): text of the paragraph (see details).
 * @paragraph_length: the length (in bytes) of @paragraph_text.
 *     -1 means nul-terminated text.
 * @log_attrs: (nullable): array of `PangoLogAttr` for @item
 * @glyphs: (out caller-allocates): glyph string in which to store results
 * @flags: flags influencing the shaping process
 *
 * Convert the characters in @item into glyphs.
 *
 * This is similar to [func@Pango.shape_with_flags], except it takes a
 * `PangoItem` instead of separate @item_text and @analysis arguments.
 *
 * It also takes @log_attrs, which are needed for implementing some aspects
 * of hyphen insertion and text transforms (in particular, capitalization).
 *
 * Note that the extra attributes in the @analyis that is returned from
 * [func@Pango.itemize] have indices that are relative to the entire paragraph,
 * so you do not pass the full paragraph text as @paragraph_text, you need
 * to subtract the item offset from their indices before calling
 * [func@Pango.shape_with_flags].
 *
 * Since: 1.50
 */
void
pango_shape_item (PangoItem        *item,
                  const char       *paragraph_text,
                  int               paragraph_length,
                  PangoLogAttr     *log_attrs,
                  PangoGlyphString *glyphs,
                  PangoShapeFlags   flags)
{
  pango_shape_internal (paragraph_text + item->offset, item->length,
                        paragraph_text, paragraph_length,
                        &item->analysis,
                        log_attrs, item->num_chars,
                        glyphs, flags);
}

/* }}} */

/* vim:set foldmethod=marker expandtab: */
