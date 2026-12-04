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
            pgf_blit_glyph(font, gx, gy, idx, tint, scale);
            pen += (float)font->advance[idx] * 0.25f * scale;
        }
    }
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
                gfx_blit_text(font->sheet, gx, gy,
                              font->shadowAtlasX[idx], font->shadowAtlasY[idx],
                              font->shadowW[idx], font->shadowH[idx],
                              scale * f, scale * f, tint);
            }
            pen += (float)font->advance[idx] * 0.25f * scale;
        }
    }
}

void pgf_draw_shadow_text_scaled(OL_PgfFont *font, int x, int y,
                                 const char *text, unsigned int tint,
                                 float scale)
{
    pgf_draw_shadow_text_scaled_f(font, (float)x, (float)y, text, tint, scale);
}
