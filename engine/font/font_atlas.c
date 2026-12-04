/* OpenLua - lazy PNG/SFont atlas packing.
 *
 * Repacks fixed-grid and classic SFont sheets into textures no wider than
 * the PSP GE limit (512 px).  The atlas is built on first draw so unused
 * fonts never allocate VRAM.
 */

#include "engine/font/font_internal.h"
#include "engine/gfx/gfx.h"

#include <string.h>

/* stb_image implementation lives in engine/core/stb_impl.o */
#include "third_party/stb/stb_image.h"

/* Copy a w x h rectangle from a tightly packed RGBA source into a surface.
 * Source pixels use the same ABGR word order as gfx_surface_* on the PSP. */
static void copy_rect(OL_Surface *dst, int dx, int dy,
                      const unsigned int *src, int srcW, int sx, int sy,
                      int w, int h)
{
    for (int y = 0; y < h; y++) {
        const unsigned int *srow = src + (size_t)(sy + y) * (size_t)srcW + sx;
        unsigned int *drow = dst->pixels +
                             (size_t)(dy + y) * (size_t)dst->realW + dx;
        memcpy(drow, srow, (size_t)w * sizeof(unsigned int));
    }
}

/* Build a <=512px-wide texture atlas from the source sheet.  The PSP GE
 * cannot address textures wider than 512 pixels, so both the fixed-grid
 * sheets (95 x 8px = 760px wide) and the classic SFont strip are repacked
 * before upload.  Glyph metrics and public handles stay unchanged. */
int font_ensure_sheet(int h)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used)
        return 0;

    int i = h - 1;
    if (g_fonts[i].sheet)
        return 1;

    int w = 0, hh = 0, comp = 0;
    unsigned char *rgba = stbi_load(g_fonts[i].path, &w, &hh, &comp, 4);
    if (!rgba)
        return 0;

    const unsigned int *src = (const unsigned int *)rgba;
    OL_Surface *s = NULL;

    if (g_fonts[i].kind == FONT_KIND_FIXED) {
        int cellW = g_fonts[i].cellW;
        int cellH = g_fonts[i].cellH;
        int cols = w / cellW;
        int rows = hh / cellH;
        int n = g_fonts[i].nChars;
        int acols = 512 / cellW;

        if (cols < 1 || rows < 1 || acols < 1)
            goto fail;
        if (acols > cols)
            acols = cols;
        if (n > cols * rows)
            n = cols * rows;

        int arows = (n + acols - 1) / acols;
        int aw = acols * cellW;
        int ah = arows * cellH;
        if (n < 1 || aw > 512 || ah > 512)
            goto fail;

        s = gfx_surface_new(aw, ah);
        if (!s)
            goto fail;

        for (int idx = 0; idx < n; idx++) {
            int sc = idx % cols;
            int sr = idx / cols;
            int dc = idx % acols;
            int dr = idx / acols;
            copy_rect(s, dc * cellW, dr * cellH, src, w,
                      sc * cellW, sr * cellH, cellW, cellH);
        }
        g_fonts[i].atlasCols = acols;
    } else {
        int glyphH = g_fonts[i].cellH;
        int ax = 0, ay = 0, atlasH = glyphH;

        if (glyphH < 1 || glyphH > 512)
            goto fail;

        for (int g = 0; g < g_fonts[i].nChars; g++) {
            int gw = g_fonts[i].glyphW[g];
            if (gw < 1 || gw > 512)
                goto fail;
            if (ax + gw > 512) {
                ax = 0;
                ay += glyphH;
            }
            g_fonts[i].glyphAtlasX[g] = ax;
            g_fonts[i].glyphAtlasY[g] = ay;
            ax += gw;
            if (ay + glyphH > atlasH)
                atlasH = ay + glyphH;
        }
        if (atlasH > 512)
            goto fail;

        s = gfx_surface_new(512, atlasH);
        if (!s)
            goto fail;

        for (int g = 0; g < g_fonts[i].nChars; g++) {
            int gw = g_fonts[i].glyphW[g];
            int gx = g_fonts[i].glyphX[g];
            if (gx < 0) gx = 0;
            if (gx + gw > w) gw = w - gx;
            if (gw > 0)
                copy_rect(s, g_fonts[i].glyphAtlasX[g], g_fonts[i].glyphAtlasY[g],
                          src, w, gx, 1, gw, glyphH);
        }
    }

    g_fonts[i].sheet = s;
    stbi_image_free(rgba);
    gfx_cache_note();   /* defer the atlas writeback to the next draw */
    return 1;

fail:
    if (s)
        gfx_surface_free(s);
    stbi_image_free(rgba);
    return 0;
}
