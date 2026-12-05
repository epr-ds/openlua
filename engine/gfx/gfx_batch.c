/* OpenLua - batched GE text submission.
 *
 * Every glyph in a run shares one atlas, one linear-filter state and one
 * scale, so the whole run can be appended as a single GU_SPRITES array
 * instead of one sceGuDrawArray per character.  The display-list and dirty
 * texture bookkeeping still lives in gfx.c.
 */

#include "engine/gfx/gfx.h"
#include "engine/gfx/gfx_internal.h"

#include <pspgu.h>
#include <string.h>

typedef struct {
    float u, v;
    unsigned int color;
    float x, y, z;
} TextVert;

/* Vertices are built on the stack; this keeps a typical text run to one draw
 * call while bounding stack use for very long strings. */
#define GFX_TEXT_CHUNK 64

/* Clip one glyph and build its two sprite vertices.  Returns 0 when the
 * source rectangle is completely outside the atlas. */
static int text_vertices(const OL_Surface *s, const OL_TextGlyph *g,
                         float scaleX, float scaleY, TextVert v[2])
{
    int sx = g->sx, sy = g->sy, sw = g->sw, sh = g->sh;

    if (sx < 0) { sw += sx; sx = 0; }
    if (sy < 0) { sh += sy; sy = 0; }
    if (sx >= s->w || sy >= s->h)
        return 0;
    if (sx + sw > s->w) sw = s->w - sx;
    if (sy + sh > s->h) sh = s->h - sy;
    if (sw <= 0 || sh <= 0)
        return 0;

    float u0 = (float)sx - 0.25f;
    float v0 = (float)sy - 0.25f;
    float u1 = (float)(sx + sw) + 0.25f;
    float v1 = (float)(sy + sh) + 0.25f;
    float x1 = g->x + (float)sw * scaleX;
    float y1 = g->y + (float)sh * scaleY;

    v[0].u = u0; v[0].v = v0; v[0].x = g->x; v[0].y = g->y; v[0].z = 0.0f;
    v[1].u = u1; v[1].v = v1; v[1].x = x1;   v[1].y = y1;   v[1].z = 0.0f;
    return 1;
}

void gfx_blit_text_run(OL_Surface *s, const OL_TextGlyph *glyphs, int count,
                       float scaleX, float scaleY, unsigned tint)
{
    if (!gfx_gu_started() || !s || !s->pixels || !glyphs || count <= 0)
        return;
    if (!(scaleX > 0.0f) || !(scaleY > 0.0f))
        return;

    TextVert verts[GFX_TEXT_CHUNK * 2];
    int base = 0;

    while (base < count) {
        int n = 0;
        int i = base;

        while (i < count && n < GFX_TEXT_CHUNK) {
            if (text_vertices(s, &glyphs[i], scaleX, scaleY, &verts[n * 2])) {
                verts[n * 2].color = tint;
                verts[n * 2 + 1].color = tint;
                n++;
            }
            i++;
        }
        base = i;

        if (n == 0)
            continue;

        size_t bytes = (size_t)n * 2u * sizeof(TextVert);
        if (!gfx_text_begin(s, bytes))
            return;

        TextVert *v = (TextVert *)sceGuGetMemory((unsigned int)bytes);
        if (!v)
            return;

        memcpy(v, verts, bytes);
        gfx_note_draw();

        /* GU_SPRITES matches intraFont's primitive and fill rule: a pixel
         * centre on the left/top edge belongs to the sprite, so a glyph whose
         * scaled origin lands exactly on .5 keeps its faint edge column/row. */
        sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_COLOR_8888 |
                       GU_VERTEX_32BITF | GU_TRANSFORM_2D, n * 2, 0, v);
    }
}

/* Single-glyph path kept for callers that do not batch.  It routes through
 * the run renderer so both paths share clipping, UV and vertex rules. */
void gfx_blit_text(OL_Surface *s, float x, float y,
                   int sx, int sy, int sw, int sh,
                   float scaleX, float scaleY, unsigned tint)
{
    OL_TextGlyph g = { x, y, sx, sy, sw, sh };
    gfx_blit_text_run(s, &g, 1, scaleX, scaleY, tint);
}
