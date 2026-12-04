/* OpenLua - software PGF font loader.
 *
 * Parses the revision-2 container, drives the decoder/height helpers,
 * packs printable ASCII glyphs and baked shadows into one <=512x512 RGBA
 * atlas, and exposes lifecycle/metric accessors.  Drawing lives in
 * pgf_draw.c; bitstream decoding in pgf_decode.c.
 *
 * PGF is the bitmap font container shipped by OneLua games (usually
 * `oneFont.pgf` beside the EBOOT).  OneLua rasterizes it in its own code
 * instead of using Sony's sceLibFont, which on real hardware is a per-game
 * user module (libfont.prx) and cannot be statically imported.  OpenLua
 * follows the same approach: the atlas is drawn through the regular
 * gfx_blit path.
 *
 * The decoder understands revision 2 PGF files, which is what PSP-era
 * OneLua games ship.  Anything else - revision 3, truncated tables, absurd
 * sizes - makes pgf_load() return NULL so callers can fall back to an
 * SFont/PNG atlas.
 */

#include "engine/font/pgf_internal.h"

#include <stdlib.h>
#include <string.h>

/* Write one decoded 4-bit coverage bitmap into the white-transparent atlas. */
static void pgf_atlas_put(OL_PgfFont *f, int ax, int ay, int w, int h,
                          const unsigned char *px)
{
    for (int y = 0; y < h; y++) {
        unsigned int *dst = f->sheet->pixels +
            (size_t)(ay + y) * (size_t)f->sheet->realW + (size_t)ax;
        const unsigned char *src = px + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++)
            dst[x] = ((unsigned int)src[x] * 17u) << 24 | 0x00FFFFFFu;
    }
}

/* ----------------------------------------------------------------------
 * Loading
 * ------------------------------------------------------------------- */

OL_PgfFont *pgf_load(const char *path)
{
    OL_PgfFont *f = NULL;
    FILE *fp = NULL;
    unsigned char hdr[PGF_HDR_SIZE];
    unsigned char tmp[64];
    PGFTable dimT = { 0, NULL }, xT = { 0, NULL };
    PGFTable yT = { 0, NULL }, advT = { 0, NULL };
    PGFCell *cells = NULL;
    unsigned char *raw = NULL;
    unsigned char *px = NULL;
    unsigned short *shadowMap = NULL;

    unsigned long long fileSize = 0, glyphOff;
    unsigned long long cmOff, cpOff;
    int cmLen, cpLen, cmBpe, cpBpe, shadowLen, shadowBpe;
    int dimLen, xLen, yLen, advLen;
    int firstGlyph, lastGlyph;
    int textHeight = 0;
    int maxH = 0, maxW = 0, maxAdv = 0;
    int maxShadowH = 0, maxShadowW = 0, shadowCount = 0;
    int shadowScale = 64;
    int inkTop = 0, inkBottom = 0;
    int atlasH = 0;

    if (!path || !*path)
        return NULL;

    fp = fopen(path, "rb");
    if (!fp)
        return NULL;

    /* Header. */
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr))
        goto fail;
    if (memcmp(hdr + PGF_O_MAGIC, "PGF0", 4) != 0)
        goto fail;
    if (pgf_i32(hdr + PGF_O_REVISION) != 2)
        goto fail;

    if (fseek(fp, 0, SEEK_END) != 0)
        goto fail;
    {
        long n = ftell(fp);
        if (n < 0)
            goto fail;
        fileSize = (unsigned long long)n;
    }

    cmLen = pgf_i32(hdr + PGF_O_CHARMAP_LEN);
    cpLen = pgf_i32(hdr + PGF_O_CHARPTR_LEN);
    cmBpe = pgf_i32(hdr + PGF_O_CHARMAP_BPE);
    cpBpe = pgf_i32(hdr + PGF_O_CHARPTR_BPE);
    shadowLen = pgf_i32(hdr + PGF_O_SHADOW_LEN);
    shadowBpe = pgf_i32(hdr + PGF_O_SHADOW_BPE);

    dimLen = hdr[PGF_O_DIM_LEN];
    xLen   = hdr[PGF_O_X_LEN];
    yLen   = hdr[PGF_O_Y_LEN];
    advLen = hdr[PGF_O_ADV_LEN];

    firstGlyph = (int)pgf_u16(hdr + PGF_O_FIRST_GLYPH);
    lastGlyph  = (int)pgf_u16(hdr + PGF_O_LAST_GLYPH);

    if (cmLen <= 0 || cmLen > 65536 || cpLen <= 0 || cpLen > 65536)
        goto fail;
    if (cmBpe <= 0 || cmBpe > 32 || cpBpe <= 0 || cpBpe > 32)
        goto fail;
    if (shadowLen < 0 || shadowLen > 65536 || shadowBpe < 0 || shadowBpe > 32)
        goto fail;

    /* Every table is 32-bit aligned, so the bitmap payload starts right
     * after the char pointer table. */
    {
        unsigned long long tablesBytes =
            ((unsigned long long)dimLen + (unsigned long long)xLen +
             (unsigned long long)yLen + (unsigned long long)advLen) * 8ull;
        unsigned long long shadowBytes =
            (((unsigned long long)shadowLen * (unsigned long long)shadowBpe +
              31ull) / 32ull) * 4ull;
        unsigned long long cmBytes =
            (((unsigned long long)cmLen * (unsigned long long)cmBpe +
              31ull) / 32ull) * 4ull;
        unsigned long long cpBytes =
            (((unsigned long long)cpLen * (unsigned long long)cpBpe +
              31ull) / 32ull) * 4ull;

        cmOff = (unsigned long long)PGF_HDR_SIZE + tablesBytes + shadowBytes;
        cpOff = cmOff + cmBytes;
        glyphOff = cpOff + cpBytes;
        if (glyphOff > fileSize)
            goto fail;
    }

    if (!pgf_seek(fp, PGF_HDR_SIZE))
        goto fail;
    if (!pgf_table_read(fp, &dimT, dimLen) ||
        !pgf_table_read(fp, &xT, xLen) ||
        !pgf_table_read(fp, &yT, yLen) ||
        !pgf_table_read(fp, &advT, advLen))
        goto fail;

    {
        int rawScale = pgf_i32(hdr + PGF_O_SHADOW_SCALE) & 0xFF;
        shadowScale = rawScale > 0 ? rawScale : 64;
    }

    if (shadowLen > 0 && shadowBpe > 0) {
        unsigned long long shadowOff =
            (unsigned long long)PGF_HDR_SIZE +
            ((unsigned long long)dimLen + (unsigned long long)xLen +
             (unsigned long long)yLen + (unsigned long long)advLen) * 8ull;

        shadowMap = (unsigned short *)calloc((size_t)shadowLen,
                                             sizeof(*shadowMap));
        if (!shadowMap)
            goto fail;
        for (int i = 0; i < shadowLen; i++) {
            unsigned int code = 0;
            if (!pgf_read_bits_at(fp, shadowOff,
                                  (unsigned long long)i *
                                      (unsigned long long)shadowBpe,
                                  shadowBpe, &code))
                goto fail;
            shadowMap[i] = (unsigned short)code;
        }
    }

    /* OneLua's screen.textheight reports a layout value computed while
     * loading, not the visible ink span.  Reproduce its 512x512 placement
     * passes over the whole glyph table. */
    textHeight = pgf_sim_height(fp, cmOff, cmLen, cmBpe, cpOff, cpLen, cpBpe,
                                glyphOff, fileSize, firstGlyph, shadowMap,
                                shadowLen);

    cells = (PGFCell *)calloc(PGF_COUNT, sizeof(*cells));
    if (!cells)
        goto fail;

    /* Pass 1: metrics and atlas layout. */
    for (int i = 0; i < PGF_COUNT; i++) {
        PGFCell *c = &cells[i];
        unsigned int gi = 0, ptr = 0;
        unsigned long long recOff;
        size_t got;
        int code = PGF_FIRST + i;
        long mi;

        if (code < firstGlyph || code > lastGlyph)
            continue;
        mi = (long)code - (long)firstGlyph;
        if (mi >= cmLen)
            continue;

        if (!pgf_read_bits_at(fp, cmOff,
                              (unsigned long long)mi * (unsigned long long)cmBpe,
                              cmBpe, &gi))
            continue;
        if (gi == 0xFFFFu || gi >= (unsigned int)cpLen)
            continue;

        if (!pgf_read_bits_at(fp, cpOff,
                              (unsigned long long)gi * (unsigned long long)cpBpe,
                              cpBpe, &ptr))
            continue;

        recOff = glyphOff + (unsigned long long)ptr * 4ull;
        if (recOff >= fileSize)
            continue;

        got = pgf_read_some_at(fp, recOff, tmp, sizeof(tmp));
        if (got == 0)
            continue;
        if (!pgf_parse_record(tmp, got, &dimT, &xT, &yT, &advT, c))
            continue;

        c->recordOff = recOff;

        if (c->hasBitmap) {
            if (c->h > maxH) maxH = c->h;
            if (c->w > maxW) maxW = c->w;
            if (c->topB > inkTop) inkTop = c->topB;
            if (c->topB - c->h < inkBottom) inkBottom = c->topB - c->h;
        }
        if (c->adv > maxAdv)
            maxAdv = c->adv;
    }

    /* Pass 1b: locate each character's shadow glyph.  Shadows are shared
     * through `shadowMap`; the owning character record stores the bitmap. */
    if (shadowMap) {
        for (int i = 0; i < PGF_COUNT; i++) {
            PGFCell *c = &cells[i];
            PGFCell sh;
            unsigned int sid, srcCode, v = 0;
            unsigned long long srcRecOff = 0;

            if (c->recordOff == 0)
                continue;
            sid = c->shadowID;
            if (sid >= (unsigned int)shadowLen)
                continue;
            srcCode = shadowMap[sid];
            if (srcCode >= PGF_FIRST && srcCode <= PGF_LAST &&
                cells[srcCode - PGF_FIRST].recordOff != 0) {
                srcRecOff = cells[srcCode - PGF_FIRST].recordOff;
                v = cells[srcCode - PGF_FIRST].size14;
            } else if (!pgf_lookup_v(fp, (int)srcCode, firstGlyph, cmLen,
                                     cmOff, cmBpe, cpOff, cpBpe, cpLen,
                                     glyphOff, fileSize, &v, &srcRecOff)) {
                continue;
            }

            memset(&sh, 0, sizeof(sh));
            if (!pgf_read_shadow(fp, srcRecOff, v, &sh))
                continue;

            c->shadowW = sh.w;
            c->shadowH = sh.h;
            c->shadowLeft7 = sh.left7;
            c->shadowTop7 = sh.topB;
            c->shadowVertical = sh.vertical;
            c->shadowHasBitmap = sh.hasBitmap;
            c->shadowBitmapOff = sh.shadowBitmapOff;
            c->shadowAtlasX = -1;
            c->shadowAtlasY = -1;
            if (sh.hasBitmap) {
                shadowCount++;
                if (sh.w > maxShadowW) maxShadowW = sh.w;
                if (sh.h > maxShadowH) maxShadowH = sh.h;
            }
        }
    }

    if (maxH < 1 || maxW < 1 || maxW + 2 > PGF_ATLAS_W)
        goto fail;

    /*
     * Pack cells into rows of maxH.  Packing against the tallest glyph
     * keeps the atlas small without breaking the per-glyph cell size.
     * Every bitmap gets a one-pixel transparent border so bilinear
     * sampling at a glyph edge never pulls in a neighbouring glyph.
     */
    {
        int ax = 1, ay = 1;

        for (int i = 0; i < PGF_COUNT; i++) {
            PGFCell *c = &cells[i];

            c->atlasX = -1;
            c->atlasY = -1;
            if (!c->hasBitmap)
                continue;
            if (ax + c->w + 1 > PGF_ATLAS_W) {
                ax = 1;
                ay += maxH + 2;
            }
            if (ay + c->h + 1 > PGF_ATLAS_MAX_H)
                goto fail;
            c->atlasX = ax;
            c->atlasY = ay;
            ax += c->w + 2;
            if (ay + c->h + 1 > atlasH)
                atlasH = ay + c->h + 1;
        }

        /* Shadow cells go into their own rows after the normal glyphs so
         * their larger (oversampled) bitmaps do not waste normal row space. */
        if (shadowCount > 0) {
            ax = 1;
            ay += maxH + 2;
            for (int i = 0; i < PGF_COUNT; i++) {
                PGFCell *c = &cells[i];

                if (!c->shadowHasBitmap)
                    continue;
                if (ax + c->shadowW + 1 > PGF_ATLAS_W) {
                    ax = 1;
                    ay += maxShadowH + 2;
                }
                if (ay + c->shadowH + 1 > PGF_ATLAS_MAX_H)
                    goto fail;
                c->shadowAtlasX = ax;
                c->shadowAtlasY = ay;
                ax += c->shadowW + 2;
                if (ay + c->shadowH + 1 > atlasH)
                    atlasH = ay + c->shadowH + 1;
            }
        }
    }
    if (atlasH < 1)
        goto fail;

    f = (OL_PgfFont *)calloc(1, sizeof(*f));
    if (!f)
        goto fail;

    f->sheet = gfx_surface_new(PGF_ATLAS_W, atlasH);
    if (!f->sheet)
        goto fail;

    /* intraFont's palette stores every coverage level as white with the
     * coverage in alpha, including the fully transparent entry.  That
     * matters because the GE interpolates RGB and alpha separately before
     * the blend: padding left black would darken filtered glyph edges by
     * an extra alpha factor.  Keep the whole atlas white-transparent so
     * bilinear samples bleed into white, exactly like the CLUT does. */
    for (size_t i = 0; i < (size_t)f->sheet->realW * (size_t)f->sheet->realH; i++)
        f->sheet->pixels[i] = 0x00FFFFFFu;

    raw = (unsigned char *)malloc((size_t)(maxW > maxShadowW ? maxW : maxShadowW) *
                                  (size_t)(maxH > maxShadowH ? maxH : maxShadowH) + 2u);
    px  = (unsigned char *)malloc((size_t)(maxW > maxShadowW ? maxW : maxShadowW) *
                                  (size_t)(maxH > maxShadowH ? maxH : maxShadowH));
    if (!raw || !px)
        goto fail;

    /* Pass 2: decode and expand the bitmaps into the atlas. */
    for (int i = 0; i < PGF_COUNT; i++) {
        PGFCell *c = &cells[i];
        size_t bytes, got;

        if (!c->hasBitmap)
            continue;
        bytes = (size_t)c->w * (size_t)c->h;

        got = pgf_read_some_at(fp, c->recordOff + c->bitmapByte, raw,
                               bytes + 1u);
        if (got == 0)
            continue;
        if (got < bytes + 1u)
            memset(raw + got, 0, bytes + 1u - got);
        memset(px, 0, bytes);

        if (!pgf_decode_bitmap(raw, bytes + 1u, c, px))
            continue;

        pgf_atlas_put(f, c->atlasX, c->atlasY, c->w, c->h, px);
    }

    /* Pass 3: decode shadow bitmaps into their own atlas cells. */
    for (int i = 0; i < PGF_COUNT; i++) {
        PGFCell *c = &cells[i];
        PGFCell sc;
        size_t bytes, got;

        if (!c->shadowHasBitmap)
            continue;
        memset(&sc, 0, sizeof(sc));
        sc.w = c->shadowW;
        sc.h = c->shadowH;
        sc.vertical = c->shadowVertical;
        bytes = (size_t)sc.w * (size_t)sc.h;

        got = pgf_read_some_at(fp, c->shadowBitmapOff, raw, bytes + 1u);
        if (got == 0)
            continue;
        if (got < bytes + 1u)
            memset(raw + got, 0, bytes + 1u - got);
        memset(px, 0, bytes);

        if (!pgf_decode_bitmap(raw, bytes + 1u, &sc, px))
            continue;
        pgf_atlas_put(f, c->shadowAtlasX, c->shadowAtlasY, sc.w, sc.h, px);
    }

    /* Vertical metrics.
     *
     * `screen.textheight` ignores the size argument and returns the value
     * OneLua's PGF loader leaves at font+0x1c (see pgf_sim_height).  Keep
     * the other vertical metrics independent: text drawing still anchors
     * on the ascender and the atlas cell height still comes from the
     * header. */
    {
        int baseY = pgf_i32(hdr + PGF_O_MAX_BASE_Y);
        int desc  = pgf_i32(hdr + PGF_O_MAX_DESCENDER);
        int lineH  = (baseY - desc + 63) >> 6;
        int cellW  = (maxAdv + 63) >> 6;
        int height = textHeight > 0 ? textHeight : inkTop - inkBottom;

        if (height < 1)
            height = maxH;
        if (lineH < maxH)
            lineH = maxH;
        if (lineH < 1)
            lineH = 1;
        if (cellW < maxW)
            cellW = maxW;
        if (cellW < 1)
            cellW = 1;

        f->height = height;
        /* OneLua anchors glyphs at 0.7 * maxAscender below the requested y
         * (0.7 is its default text size); the size argument scales the
         * glyphs but not the anchor. */
        int baseline = (int)((long)pgf_i32(hdr + PGF_O_MAX_ASCENDER) * 7 / 10);
        f->baseline = (baseline + 32) >> 6;
        if (f->baseline < 1)
            f->baseline = maxH;
        f->lineH = lineH;
        f->cellW = cellW;
    }

    for (int i = 0; i < PGF_COUNT; i++) {
        const PGFCell *c = &cells[i];

        f->atlasX[i] = c->atlasX;
        f->atlasY[i] = c->atlasY;
        f->glyphW[i] = c->hasBitmap ? c->w : 0;
        f->glyphH[i] = c->hasBitmap ? c->h : 0;
        /* intraFont positions glyphs with the record's 7-bit pixel
         * bearing, not the 26.6 x-adjust metric. */
        f->shiftX[i] = c->left7;
        f->shiftY[i] = c->topB;
        /* intraFont truncates the advance to 1/4 pixels before use, so
         * text layout accumulates quarter-pixel steps rather than the
         * raw 26.6 value. */
        f->advance[i] = c->adv / 16;

        f->shadowHas[i] = c->shadowHasBitmap;
        f->shadowAtlasX[i] = c->shadowAtlasX;
        f->shadowAtlasY[i] = c->shadowAtlasY;
        f->shadowW[i] = c->shadowHasBitmap ? c->shadowW : 0;
        f->shadowH[i] = c->shadowHasBitmap ? c->shadowH : 0;
        f->shadowShiftX[i] = c->shadowLeft7;
        f->shadowShiftY[i] = c->shadowTop7;
    }
    f->shadowScale = shadowScale;

    f->spaceAdv = cells[0].adv / 16;
    if (f->spaceAdv <= 0)
        f->spaceAdv = maxAdv > 0 ? maxAdv / 32 : 16;

    free(raw);
    free(px);
    free(cells);
    free(shadowMap);
    pgf_table_free(&dimT);
    pgf_table_free(&xT);
    pgf_table_free(&yT);
    pgf_table_free(&advT);
    fclose(fp);
    gfx_cache_note();   /* defer the atlas writeback to the next draw */
    return f;

fail:
    free(raw);
    free(px);
    free(cells);
    free(shadowMap);
    pgf_table_free(&dimT);
    pgf_table_free(&xT);
    pgf_table_free(&yT);
    pgf_table_free(&advT);
    if (f)
        pgf_free(f);
    if (fp)
        fclose(fp);
    return NULL;
}

void pgf_free(OL_PgfFont *font)
{
    if (!font)
        return;
    if (font->sheet)
        gfx_surface_free(font->sheet);
    free(font);
}

int pgf_nchars(const OL_PgfFont *font)
{
    return font ? PGF_COUNT : 0;
}

int pgf_cellw(const OL_PgfFont *font)
{
    return font ? font->cellW : 0;
}

int pgf_cellh(const OL_PgfFont *font)
{
    return font ? font->lineH : 0;
}

int pgf_textheight(const OL_PgfFont *font)
{
    return font ? font->height : 0;
}
