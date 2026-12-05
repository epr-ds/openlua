/* OpenLua - PGF text rendering and metrics.
 *
 * Draws decoded glyphs and baked shadow glyphs through gfx_blit_text and
 * measures strings with intraFont-compatible quarter-pixel advances.
 */

#include "engine/font/pgf_internal.h"

/* ----------------------------------------------------------------------
 * Drawing
 * ------------------------------------------------------------------- */

/* intraFont works in quarter-pixel advances: `advance_raw / 16` truncated,
 * then multiplied by 0.25 on use.  The pen stays fractional; glyphs are
 * rasterized at their exact sub-pixel position with bilinear filtering,
 * which is what OneLua does (and what makes scaled text match its edge
 * antialiasing and one-pixel alignment). */
static int pgf_pen_floor(int pen)
{
    return pen >> 2;
}

static void pgf_blit_glyph(OL_PgfFont *f, float x, float y, int idx,
                           unsigned int tint, float scale)
{
    if (f->glyphW[idx] <= 0 || f->glyphH[idx] <= 0)
        return;
    gfx_blit_text(f->sheet, x, y,
                  f->atlasX[idx], f->atlasY[idx],
                  f->glyphW[idx], f->glyphH[idx],
                  scale, scale, tint);
}

/* One text run shares the sheet, tint and scale, so collect its glyphs and
 * submit them as a single batched array.  The fixed stack buffer keeps long
 * strings streaming in bounded chunks without per-frame allocation. */
#define PGF_RUN_MAX 64

typedef struct {
    OL_Surface *sheet;
    unsigned int tint;
    float scaleX, scaleY;
    int count;
    OL_TextGlyph glyphs[PGF_RUN_MAX];
} PgfTextRun;

static void pgf_run_flush(PgfTextRun *run)
{
    if (run->count <= 0)
        return;
    gfx_blit_text_run(run->sheet, run->glyphs, run->count,
                      run->scaleX, run->scaleY, run->tint);
    run->count = 0;
}

static void pgf_run_add(PgfTextRun *run, float x, float y,
                        int sx, int sy, int sw, int sh)
{
    if (sw <= 0 || sh <= 0)
        return;
    if (run->count >= PGF_RUN_MAX)
        pgf_run_flush(run);
    OL_TextGlyph *g = &run->glyphs[run->count++];
    g->x = x;
    g->y = y;
    g->sx = sx;
    g->sy = sy;
    g->sw = sw;
    g->sh = sh;
}

void pgf_draw_glyph(OL_PgfFont *font, int x, int y, unsigned char c,
                    unsigned int tint)
{
    pgf_draw_glyph_scaled(font, x, y, c, tint, 1.0f);
}

int pgf_draw_text(OL_PgfFont *font, int x, int y, const char *text,
                  unsigned int tint)
{
    return pgf_draw_text_scaled(font, x, y, text, tint, 1.0f);
}

/* intraFont stops measuring at the first newline. */
int pgf_textwidth(OL_PgfFont *font, const char *text)
{
    if (!font || !text)
        return 0;

    int pen = 0;
    for (size_t i = 0; text[i]; i++) {
        unsigned char ch = (unsigned char)text[i];
        if (ch == '\n')
            break;
        if (ch == '\t')
            pen += font->spaceAdv * 4;
        else if (ch >= PGF_FIRST && ch <= PGF_LAST)
            pen += font->advance[(int)ch - PGF_FIRST];
    }
    return pgf_pen_floor(pen);
}

void pgf_draw_glyph_scaled(OL_PgfFont *font, int x, int y, unsigned char c,
                           unsigned int tint, float scale)
{
    if (!font || !font->sheet || c < PGF_FIRST || c > PGF_LAST)
        return;
    if (!(scale > 0.0f))
        scale = 1.0f;
    int idx = (int)c - PGF_FIRST;
    float gx = (float)x + (float)font->shiftX[idx] * scale;
    float gy = (float)y + (float)font->baseline -
               (float)font->shiftY[idx] * scale;
    pgf_blit_glyph(font, gx, gy, idx, tint, scale);
}

/* Pen stays in float pixels; each glyph contributes its truncated quarter-
 * pixel advance scaled by `size`, exactly like intraFont. */
float pgf_draw_text_scaled_f(OL_PgfFont *font, float x, float y,
                             const char *text, unsigned int tint,
                             float scale)
{
    if (!font || !font->sheet || !text)
        return x;
    if (!(scale > 0.0f))
        scale = 1.0f;

    float pen = x;
    float lineY = y;

    PgfTextRun run;
    run.sheet = font->sheet;
    run.tint = tint;
    run.scaleX = scale;
    run.scaleY = scale;
    run.count = 0;

    for (size_t i = 0; text[i]; i++) {
        unsigned char ch = (unsigned char)text[i];
        if (ch == '\n') {
            lineY += (float)font->lineH * scale;
            pen = x;
        } else if (ch == '\t') {
            pen += (float)font->spaceAdv * 0.25f * scale;
        } else if (ch >= PGF_FIRST && ch <= PGF_LAST) {
            int idx = (int)ch - PGF_FIRST;
            float gx = pen + (float)font->shiftX[idx] * scale;
            float gy = lineY + (float)font->baseline -
                       (float)font->shiftY[idx] * scale;
            pgf_run_add(&run, gx, gy,
                        font->atlasX[idx], font->atlasY[idx],
                        font->glyphW[idx], font->glyphH[idx]);
            pen += (float)font->advance[idx] * 0.25f * scale;
        }
    }
    pgf_run_flush(&run);
    return pen;
}

int pgf_draw_text_scaled(OL_PgfFont *font, int x, int y, const char *text,
                         unsigned int tint, float scale)
{
    return (int)pgf_draw_text_scaled_f(font, (float)x, (float)y, text, tint,
                                       scale);
}

float pgf_textwidth_scaled_f(OL_PgfFont *font, const char *text, float scale)
{
    if (!font || !text)
        return 0.0f;
    if (!(scale > 0.0f))
        scale = 1.0f;

    float pen = 0.0f;
    for (size_t i = 0; text[i]; i++) {
        unsigned char ch = (unsigned char)text[i];
        if (ch == '\n')
            break;
        if (ch == '\t')
            pen += (float)font->spaceAdv * 0.25f * scale;
        else if (ch >= PGF_FIRST && ch <= PGF_LAST)
            pen += (float)font->advance[(int)ch - PGF_FIRST] * 0.25f * scale;
    }
    return pen;
}

int pgf_textwidth_scaled(OL_PgfFont *font, const char *text, float scale)
{
    return (int)pgf_textwidth_scaled_f(font, text, scale);
}

/* Draw the PGF font's own soft shadow glyphs for a string.  intraFont
 * oversamples them by 64/shadowScale and draws every shadow before any
 * character, so one call is made as a separate pass before the glyphs. */
void pgf_draw_shadow_text_scaled_f(OL_PgfFont *font, float x, float y,
                                   const char *text, unsigned int tint,
                                   float scale)
{
    if (!font || !font->sheet || !text)
        return;
    if (!(scale > 0.0f))
        scale = 1.0f;

    float f = font->shadowScale > 0
                  ? 64.0f / (float)font->shadowScale
                  : 1.0f;
    float pen = x;
    float lineY = y;

    PgfTextRun run;
    run.sheet = font->sheet;
    run.tint = tint;
    run.scaleX = scale * f;
    run.scaleY = scale * f;
    run.count = 0;

    for (size_t i = 0; text[i]; i++) {
        unsigned char ch = (unsigned char)text[i];
        if (ch == '\n') {
            lineY += (float)font->lineH * scale;
            pen = x;
        } else if (ch == '\t') {
            pen += (float)font->spaceAdv * 0.25f * scale;
        } else if (ch >= PGF_FIRST && ch <= PGF_LAST) {
            int idx = (int)ch - PGF_FIRST;
            if (font->shadowHas[idx]) {
                float gx = pen + (float)font->shadowShiftX[idx] * scale * f;
                float gy = lineY + (float)font->baseline -
                           (float)font->shadowShiftY[idx] * scale * f;
                pgf_run_add(&run, gx, gy,
                            font->shadowAtlasX[idx],
                            font->shadowAtlasY[idx],
                            font->shadowW[idx], font->shadowH[idx]);
            }
            pen += (float)font->advance[idx] * 0.25f * scale;
        }
    }
    pgf_run_flush(&run);
}

void pgf_draw_shadow_text_scaled(OL_PgfFont *font, int x, int y,
                                 const char *text, unsigned int tint,
                                 float scale)
{
    pgf_draw_shadow_text_scaled_f(font, (float)x, (float)y, text, tint, scale);
}
