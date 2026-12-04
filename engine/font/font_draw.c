/* OpenLua - font drawing, measurement and shadow passes.
 *
 * Dispatches PGF handles to the software decoder and draws PNG/SFont
 * atlases through the shared gfx_blit path.
 */

#include "engine/font/font_internal.h"
#include "engine/font/pgf.h"
#include "engine/gfx/gfx.h"

/* =====================================================================
 * Drawing (goes directly into the GE scene list, like image.blit)
 * ===================================================================*/

void font_draw_glyph(int h, int dx, int dy, char c, unsigned int tint)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used)
        return;

    int i = h - 1;
    if (g_fonts[i].kind == FONT_KIND_PGF) {
        pgf_draw_glyph(g_fonts[i].pgf, dx, dy, (unsigned char)c, tint);
        return;
    }
    if (g_fonts[i].kind == FONT_KIND_SFONT) {
        int idx = (int)(unsigned char)c - 33;
        if (idx < 0 || idx >= g_fonts[i].nChars)
            return;
        if (!font_ensure_sheet(h))
            return;
        gfx_blit(g_fonts[i].sheet,
                 dx, dy,
                 g_fonts[i].glyphAtlasX[idx], g_fonts[i].glyphAtlasY[idx],
                 g_fonts[i].glyphW[idx], g_fonts[i].cellH,
                 255, 0, 0, 0.0f, 1.0f, 1.0f, 0, tint);
        return;
    }

    if ((unsigned int)(c - ' ') >= (unsigned int)g_fonts[h - 1].nChars)
        return;
    if (!font_ensure_sheet(h))
        return;

    int cellW = g_fonts[i].cellW;
    int cellH = g_fonts[i].cellH;

    /* Grid math uses the packed atlas, whose width is capped at 512px
     * (the PSP GE texture limit). */
    int sheetCols = g_fonts[i].atlasCols;
    if (sheetCols < 1) sheetCols = 1;
    int idx = (int)(unsigned char)(c - ' ');
    int col = idx % sheetCols;
    int row = idx / sheetCols;

    gfx_blit(g_fonts[i].sheet,
             dx, dy,                     /* dest position on screen       */
             col * cellW, row * cellH,   /* source rect (glyph cell)      */
             cellW, cellH,               /* source size                   */
             255,                        /* alpha                         */
             0, 0,                       /* no UV flips for text          */
             0.0f,                       /* no rotation                   */
             1.0f, 1.0f,                 /* no scaling                    */
             0,                          /* no z-ordering                 */
             tint);                      /* ABGR tint or 0xFFFFFFFF       */
}

int font_draw_text(int h, int x0, int y0, const char *text, unsigned int tint)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used || !text)
        return x0;

    if (g_fonts[h - 1].kind == FONT_KIND_PGF)
        return pgf_draw_text(g_fonts[h - 1].pgf, x0, y0, text, tint);

    int cellW = g_fonts[h - 1].cellW;
    int cellH = g_fonts[h - 1].cellH;
    int x = x0, y = y0;

    if (g_fonts[h - 1].kind == FONT_KIND_SFONT) {
        for (size_t i = 0; text[i]; i++) {
            unsigned char ch = (unsigned char)text[i];
            if (ch == '\n') {
                y += cellH;
                x = x0;
            } else if (ch == '\t') {
                x += g_fonts[h - 1].spaceW * 4;
            } else if (ch == ' ') {
                x += g_fonts[h - 1].spaceW;
            } else if (ch >= 33 &&
                       (unsigned int)(ch - 33) < (unsigned int)g_fonts[h - 1].nChars) {
                int idx = (int)ch - 33;
                font_draw_glyph(h, x, y, (char)ch, tint);
                x += g_fonts[h - 1].glyphAdv[idx];
            }
        }
        return x;
    }

    for (size_t i = 0; text[i]; i++) {
        unsigned char ch = (unsigned char)text[i];
        if (ch >= 32 && (unsigned int)(ch - 32) < (unsigned int)g_fonts[h - 1].nChars) {
            font_draw_glyph(h, x, y, (char)ch, tint);
            x += cellW;
        } else if (ch == '\n') {
            y += cellH;
            x = x0;
        } else if (ch == '\t') {
            x += cellW * 4;
        }
    }
    return x;
}

/* =====================================================================
 * Scaled drawing (OneLua `size` argument)
 *
 * `scale` is a multiplier around each glyph's top-left corner, so
 * size 1.0 keeps the legacy pixel metrics, 0.5 halves them, etc.
 * ===================================================================*/

void font_draw_glyph_scaled(int h, int dx, int dy, char c, unsigned int tint,
                            float scale)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used)
        return;
    if (!(scale > 0.0f))
        scale = 1.0f;

    int i = h - 1;
    if (g_fonts[i].kind == FONT_KIND_PGF) {
        pgf_draw_glyph_scaled(g_fonts[i].pgf, dx, dy, (unsigned char)c, tint,
                              scale);
        return;
    }
    if (g_fonts[i].kind == FONT_KIND_SFONT) {
        int idx = (int)(unsigned char)c - 33;
        if (idx < 0 || idx >= g_fonts[i].nChars)
            return;
        if (!font_ensure_sheet(h))
            return;
        gfx_blit(g_fonts[i].sheet,
                 dx, dy,
                 g_fonts[i].glyphAtlasX[idx], g_fonts[i].glyphAtlasY[idx],
                 g_fonts[i].glyphW[idx], g_fonts[i].cellH,
                 255, 0, 0, 0.0f, scale, scale, 0, tint);
        return;
    }

    if ((unsigned int)(c - ' ') >= (unsigned int)g_fonts[i].nChars)
        return;
    if (!font_ensure_sheet(h))
        return;

    int cellW = g_fonts[i].cellW;
    int cellH = g_fonts[i].cellH;
    int sheetCols = g_fonts[i].atlasCols;
    if (sheetCols < 1) sheetCols = 1;
    int idx = (int)(unsigned char)(c - ' ');
    int col = idx % sheetCols;
    int row = idx / sheetCols;

    gfx_blit(g_fonts[i].sheet,
             dx, dy,
             col * cellW, row * cellH,
             cellW, cellH,
             255, 0, 0, 0.0f, scale, scale, 0, tint);
}

int font_draw_text_scaled(int h, int x0, int y0, const char *text,
                          unsigned int tint, float scale)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used || !text)
        return x0;
    if (!(scale > 0.0f))
        scale = 1.0f;

    int i = h - 1;
    if (g_fonts[i].kind == FONT_KIND_PGF)
        return pgf_draw_text_scaled(g_fonts[i].pgf, x0, y0, text, tint, scale);

    int cellH = g_fonts[i].cellH;
    int lineStep = (int)((float)cellH * scale + 0.5f);
    if (lineStep < 1) lineStep = 1;
    float x = (float)x0;
    int y = y0;

    if (g_fonts[i].kind == FONT_KIND_SFONT) {
        for (size_t n = 0; text[n]; n++) {
            unsigned char ch = (unsigned char)text[n];
            if (ch == '\n') {
                y += lineStep;
                x = (float)x0;
            } else if (ch == '\t') {
                x += (float)g_fonts[i].spaceW * 4.0f * scale;
            } else if (ch == ' ') {
                x += (float)g_fonts[i].spaceW * scale;
            } else if (ch >= 33 &&
                       (unsigned int)(ch - 33) < (unsigned int)g_fonts[i].nChars) {
                int idx = (int)ch - 33;
                font_draw_glyph_scaled(h, (int)(x + 0.5f), y, (char)ch, tint,
                                       scale);
                x += (float)g_fonts[i].glyphAdv[idx] * scale;
            }
        }
        return (int)(x + 0.5f);
    }

    int cellW = g_fonts[i].cellW;
    for (size_t n = 0; text[n]; n++) {
        unsigned char ch = (unsigned char)text[n];
        if (ch >= 32 && (unsigned int)(ch - 32) < (unsigned int)g_fonts[i].nChars) {
            font_draw_glyph_scaled(h, (int)(x + 0.5f), y, (char)ch, tint,
                                   scale);
            x += (float)cellW * scale;
        } else if (ch == '\n') {
            y += lineStep;
            x = (float)x0;
        } else if (ch == '\t') {
            x += (float)cellW * 4.0f * scale;
        }
    }
    return (int)(x + 0.5f);
}

float font_draw_text_scaled_f(int h, float x0, float y0, const char *text,
                              unsigned int tint, float scale)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used || !text)
        return x0;
    if (!(scale > 0.0f))
        scale = 1.0f;

    int i = h - 1;
    if (g_fonts[i].kind == FONT_KIND_PGF)
        return pgf_draw_text_scaled_f(g_fonts[i].pgf, x0, y0, text, tint,
                                      scale);

    /* Atlas fonts keep the historical integer origin. */
    return (float)font_draw_text_scaled(h, (int)x0, (int)y0, text, tint,
                                        scale);
}

int font_textwidth_scaled(const char *text, int h, float scale)
{
    if (!(scale > 0.0f))
        scale = 1.0f;

    /* PGF layout keeps quarter-pixel precision until the end, so let the
     * decoder scale it instead of scaling an already-truncated width. */
    if (h >= 1 && h <= FONT_MAX && g_fonts[h - 1].used &&
        g_fonts[h - 1].kind == FONT_KIND_PGF)
        return pgf_textwidth_scaled(g_fonts[h - 1].pgf, text, scale);

    /* OneLua truncates the scaled width (intraFontMeasureText result). */
    return (int)((float)font_textwidth(text, h) * scale);
}

float font_textwidth_scaled_f(const char *text, int h, float scale)
{
    if (!(scale > 0.0f))
        scale = 1.0f;

    if (h >= 1 && h <= FONT_MAX && g_fonts[h - 1].used &&
        g_fonts[h - 1].kind == FONT_KIND_PGF)
        return pgf_textwidth_scaled_f(g_fonts[h - 1].pgf, text, scale);

    return (float)font_textwidth_scaled(text, h, scale);
}

int font_is_pgf(int h)
{
    return h >= 1 && h <= FONT_MAX && g_fonts[h - 1].used &&
           g_fonts[h - 1].kind == FONT_KIND_PGF;
}

void font_draw_shadow_text_scaled(int h, int x0, int y0, const char *text,
                                  unsigned int tint, float scale)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used || !text)
        return;
    if (!(scale > 0.0f))
        scale = 1.0f;
    if (g_fonts[h - 1].kind == FONT_KIND_PGF)
        pgf_draw_shadow_text_scaled(g_fonts[h - 1].pgf, x0, y0, text, tint,
                                    scale);
}

void font_draw_shadow_text_scaled_f(int h, float x0, float y0,
                                    const char *text, unsigned int tint,
                                    float scale)
{
    if (h < 1 || h > FONT_MAX || !g_fonts[h - 1].used || !text)
        return;
    if (!(scale > 0.0f))
        scale = 1.0f;
    if (g_fonts[h - 1].kind == FONT_KIND_PGF)
        pgf_draw_shadow_text_scaled_f(g_fonts[h - 1].pgf, x0, y0, text, tint,
                                      scale);
}

int font_textwidth(const char *text, int h)
{
    if (!text || h < 1 || h > FONT_MAX || !g_fonts[h - 1].used)
        return 0;

    if (g_fonts[h - 1].kind == FONT_KIND_PGF)
        return pgf_textwidth(g_fonts[h - 1].pgf, text);

    int w = 0;
    if (g_fonts[h - 1].kind == FONT_KIND_SFONT) {
        for (size_t i = 0; text[i]; i++) {
            unsigned char ch = (unsigned char)text[i];
            if (ch == '\n')
                continue;
            if (ch == '\t')
                w += g_fonts[h - 1].spaceW * 4;
            else if (ch == ' ')
                w += g_fonts[h - 1].spaceW;
            else if (ch >= 33 &&
                     (unsigned int)(ch - 33) < (unsigned int)g_fonts[h - 1].nChars)
                w += g_fonts[h - 1].glyphAdv[ch - 33];
        }
        return w;
    }

    for (size_t i = 0; text[i]; i++) {
        unsigned char ch = (unsigned char)text[i];
        if (ch == '\n' || ch == '\t')
            continue;
        if (ch < 32 || (unsigned int)(ch - 32) >= (unsigned int)g_fonts[h - 1].nChars)
            continue;
        w += g_fonts[h - 1].cellW;
    }
    return w;
}
