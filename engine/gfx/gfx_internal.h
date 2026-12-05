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

#endif /* OL_GFX_INTERNAL_H */
