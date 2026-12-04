/* OpenLua - font handle registry and loaders.
 *
 * Keeps up to eight 1-based font handles and dispatches the PGF,
 * fixed-cell PNG and classic SFont loaders.  Drawing, atlas packing and
 * Lua bindings live in font_draw.c, font_atlas.c and font_lua.c.
 */

#include "engine/font/font_internal.h"

#include <string.h>
#include <stdlib.h>

/* stb_image implementation lives in engine/core/stb_impl.o */
#include "third_party/stb/stb_image.h"

OL_FontSlot     g_fonts[FONT_MAX];
int             g_defaultFont = 0;             /* for screen.print */
unsigned int    g_defaultTint = 0xFFFFFFFFu;   /* ABGR, FFFFFF = none */

/* =====================================================================
 * Allocation
 * ===================================================================*/

static int font_claim(const char *path)
{
    for (int i = 0; i < FONT_MAX; i++) {
        if (!g_fonts[i].used) {
            memset(&g_fonts[i], 0, sizeof(g_fonts[i]));
            g_fonts[i].used = 1;
            strncpy(g_fonts[i].path, path, sizeof(g_fonts[i].path) - 1);
            g_fonts[i].path[sizeof(g_fonts[i].path) - 1] = '\0';
            return i + 1;                    /* 1-based handle */
        }
    }
    return 0;                               /* all slots full */
}

int font_alloc(const char *path, int cellW, int cellH)
{
    if (cellW <= 0 || cellH <= 0 || cellW > 256 || cellH > 256)
        return 0;

    int w = 0, h = 0, comp = 0;
    unsigned char *probe = stbi_load(path, &w, &h, &comp, 4);
    if (!probe)
        return 0;
    int nChars = (w / cellW) * (h / cellH);
    stbi_image_free(probe);
    if (nChars <= 0)
        return 0;

    int handle = font_claim(path);
    if (handle <= 0)
        return 0;

    g_fonts[handle - 1].kind   = FONT_KIND_FIXED;
    g_fonts[handle - 1].cellW  = cellW;
    g_fonts[handle - 1].cellH  = cellH;
    g_fonts[handle - 1].nChars = nChars;
    return handle;
}

static int has_pgf_ext(const char *p)
{
    size_t n = strlen(p);
    if (n < 4)
        return 0;
    p += n - 4;
    return p[0] == '.' &&
           (p[1] == 'p' || p[1] == 'P') &&
           (p[2] == 'g' || p[2] == 'G') &&
           (p[3] == 'f' || p[3] == 'F');
}

int font_alloc_pgf(const char *path)
{
    OL_PgfFont *pgf = pgf_load(path);

    if (!pgf) {
        /* Atlas fallback: a PGF the decoder cannot handle (for example a
         * revision-3 or truncated file) falls back to a sibling PNG atlas,
         * e.g. assets/font/halo-ltn0.pgf -> halo-ltn0.png.
         * font_alloc_sfont handles both classic SFont sheets and
         * 95-cell fixed grids. */
        if (path && has_pgf_ext(path)) {
            char alt[256];
            size_t n = strlen(path);
            if (n < sizeof(alt)) {
                memcpy(alt, path, n + 1);
                alt[n - 3] = 'p';
                alt[n - 2] = 'n';
                alt[n - 1] = 'g';
                int h = font_alloc_sfont(alt);
                if (h > 0)
                    return h;
            }
        }
        return 0;
    }

    int handle = font_claim(path);
    if (handle <= 0) {
        pgf_free(pgf);
        return 0;
    }

    int i = handle - 1;
    g_fonts[i].kind   = FONT_KIND_PGF;
    g_fonts[i].cellW  = pgf_cellw(pgf);
    g_fonts[i].cellH  = pgf_cellh(pgf);
    g_fonts[i].nChars = pgf_nchars(pgf);
    g_fonts[i].pgf    = pgf;
    return handle;
}

static int pixel_is_pink(const unsigned char *p)
{
    return p[0] > 200 && p[1] < 64 && p[2] > 200 && p[3] > 0;
}

int font_alloc_sfont(const char *path)
{
    int w = 0, h = 0, comp = 0;
    unsigned char *rgba = stbi_load(path, &w, &h, &comp, 4);
    if (!rgba || w <= 0 || h <= 1) {
        if (rgba)
            stbi_image_free(rgba);
        return 0;
    }

    /* Classic SFont: magenta separator runs on the top row.  The glyph
     * areas are the spaces between adjacent runs and characters start at
     * '!'.  The source rectangle uses separator midpoints, as in the
     * original SFont library, while the advance uses the clear gap. */
    struct { int start, end; } runs[FONT_SEP_RUNS];
    int nRuns = 0;
    for (int x = 0; x < w; ) {
        if (pixel_is_pink(rgba + (size_t)x * 4)) {
            int start = x;
            while (x < w && pixel_is_pink(rgba + (size_t)x * 4))
                x++;
            if (nRuns < FONT_SEP_RUNS) {
                runs[nRuns].start = start;
                runs[nRuns].end = x;
            }
            nRuns++;
        } else {
            x++;
        }
    }

    if (nRuns >= 2 && nRuns <= FONT_SEP_RUNS) {
        /* A missing trailing separator is legal: use the sheet edge. */
        if (runs[nRuns - 1].end < w && nRuns < FONT_SEP_RUNS) {
            runs[nRuns].start = w;
            runs[nRuns].end = w;
            nRuns++;
        }

        int letters = nRuns - 1;
        if (letters > 0 && letters <= FONT_MAX_CHARS) {
            int maxAdvance = 0;
            int glyphH = h - 1;

            for (int i = 0; i < letters; i++) {
                int advance = runs[i + 1].start - runs[i].end;
                if (advance < 1)
                    advance = 1;
                if (advance > maxAdvance)
                    maxAdvance = advance;
            }

            int handle = font_claim(path);
            if (handle > 0) {
                int i = handle - 1;
                /* Copy the parsed metrics into the claimed slot. */
                for (int g = 0; g < letters; g++) {
                    int midL = (runs[g].start + runs[g].end) / 2;
                    int midR = (runs[g + 1].start + runs[g + 1].end) / 2;
                    int srcW = midR - midL;
                    int advance = runs[g + 1].start - runs[g].end;

                    if (srcW < 1)
                        srcW = 1;
                    if (advance < 1)
                        advance = 1;
                    g_fonts[i].glyphX[g] = midL;
                    g_fonts[i].glyphW[g] = srcW;
                    g_fonts[i].glyphAdv[g] = advance;
                }
                g_fonts[i].kind   = FONT_KIND_SFONT;
                g_fonts[i].cellW  = maxAdvance;
                g_fonts[i].cellH  = glyphH;
                g_fonts[i].nChars = letters;
                g_fonts[i].spaceW = g_fonts[i].glyphAdv[0];
                stbi_image_free(rgba);
                return handle;
            }
        }
    }

    /* Fixed-grid fallback: a 95-cell ASCII sheet (0x20..0x7E) can be loaded
     * without cell dimensions by deriving the cell width from the image. */
    if (w % 95 == 0) {
        int cellW = w / 95;
        if (cellW > 0 && cellW <= 256 && h <= 256) {
            int handle = font_claim(path);
            if (handle > 0) {
                g_fonts[handle - 1].kind   = FONT_KIND_FIXED;
                g_fonts[handle - 1].cellW  = cellW;
                g_fonts[handle - 1].cellH  = h;
                g_fonts[handle - 1].nChars = 95;
                stbi_image_free(rgba);
                return handle;
            }
        }
    }

    stbi_image_free(rgba);
    return 0;
}

int font_nchars(int h)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used) return 0;
    return g_fonts[h - 1].nChars;
}

int font_cellw(int h)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used) return 0;
    return g_fonts[h - 1].cellW;
}

int font_cellh(int h)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used) return 0;
    return g_fonts[h - 1].cellH;
}

/* Height OneLua reports for `screen.textheight(font)`: PGF fonts use the
 * loader-computed line height (the same simulation OneLua runs while
 * finalizing the font); atlas fonts keep their cell height.  The value is
 * deliberately independent of the text `size` and is not the visible ink
 * span. */
int font_textheight(int h)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used) return 0;
    if (g_fonts[h - 1].kind == FONT_KIND_PGF)
        return pgf_textheight(g_fonts[h - 1].pgf);
    return g_fonts[h - 1].cellH;
}

void font_free(int h)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used)
        return;
    if (g_fonts[h - 1].kind == FONT_KIND_PGF) {
        pgf_free(g_fonts[h - 1].pgf);
    } else if (g_fonts[h - 1].sheet) {
        gfx_surface_free(g_fonts[h - 1].sheet);
    }
    memset(&g_fonts[h - 1], 0, sizeof(g_fonts[h - 1]));
    if (g_defaultFont == h)
        g_defaultFont = 0;
}

/* ---- default font / tint (screen.font semantics) ---- */

void font_set_default(int h) { g_defaultFont = h; }
int  font_default(void)      { return g_defaultFont; }
void font_set_tint(unsigned int abgr) { g_defaultTint = abgr; }
unsigned int font_tint(void)          { return g_defaultTint; }
