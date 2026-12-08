/* OpenLua - internal graphics batching interface.
 *
 * gfx.c owns the shared GE display list and the texture-state cache;
 * gfx_batch.c appends batched text vertices to that list.  These helpers are
 * not part of the Lua-facing graphics API.
 */

#ifndef OL_GFX_INTERNAL_H
#define OL_GFX_INTERNAL_H

#include "engine/gfx/gfx.h"

#include <stddef.h>

/* Reserve `vertex_bytes` of display-list room for a text run and make the
 * linear-filtered atlas state for `s` current.  Returns 0 when the GE is
 * unavailable.  The reservation may drain and restart the list, which clears
 * all cached GE state, so callers must re-check any state after this call. */
int gfx_text_begin(OL_Surface *s, size_t vertex_bytes);

/* Account for one draw appended to the shared list. */
void gfx_note_draw(void);

/* Append one flat-colour, untextured rectangle to the shared primitive run.
 * Consecutive rects coalesce into a single GU_TRIANGLES draw; any pending
 * textured run is recorded first so blend order is preserved. */
void gfx_prim_rect(int x, int y, int w, int h, unsigned int color);

/* Convert a surface to the GE swizzle layout on first texture bind and make
 * the result visible to the GE.  Returns 1 when the texture is swizzled, 0
 * when it must be bound linearly (tiny or unaligned surfaces).  Queued draws
 * must already have been drained before calling this. */
int gfx_texture_prepare(OL_Surface *s);

/* One tile in a batched axis-aligned run: destination and source top-left in
 * pixels.  All tiles share the run's surface, size, alpha and tint.  Callers
 * must keep the source rectangle inside the surface; map.blit validates each
 * tile before adding it. */
typedef struct {
    short x, y;
    short sx, sy;
} OL_TileBlit;

/* Append axis-aligned, unscaled, unflipped tiles to the shared sprite run.
 * The run is split at the same batch boundaries as consecutive gfx_blit
 * calls, so blend order and GE draw arrays match the per-tile path. */
void gfx_blit_tiles(OL_Surface *s, const OL_TileBlit *tiles, int count,
                    int w, int h, int alpha, unsigned tint);

#endif /* OL_GFX_INTERNAL_H */
