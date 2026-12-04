/* OpenLua - software PGF font decoder.
 *
 * PGF is the bitmap font container shipped by OneLua games (usually
 * `oneFont.pgf` beside the EBOOT).  OneLua rasterizes it in its own code
 * instead of using Sony's sceLibFont, which on real hardware is a per-game
 * user module (libfont.prx) and cannot be statically imported.  OpenLua
 * follows the same approach: this file decodes the container, expands the
 * printable ASCII glyphs and packs them into one <=512x512 RGBA atlas that
 * the regular gfx_blit path draws.
 *
 * The decoder understands revision 2 PGF files, which is what PSP-era
 * OneLua games ship.  Anything else - revision 3, truncated tables, absurd
 * sizes - makes pgf_load() return NULL so callers can fall back to an
 * SFont/PNG atlas.
 */

#include "engine/font/pgf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PGF_FIRST 32
#define PGF_LAST  126
#define PGF_COUNT (PGF_LAST - PGF_FIRST + 1)

#define PGF_ATLAS_W     512
#define PGF_ATLAS_MAX_H 512

/* Revision 2 header: 392 bytes, little endian. */
#define PGF_HDR_SIZE     392

#define PGF_O_MAGIC      4
#define PGF_O_REVISION   8
#define PGF_O_CHARMAP_LEN  16
#define PGF_O_CHARPTR_LEN  20
#define PGF_O_CHARMAP_BPE  24
#define PGF_O_CHARPTR_BPE  28
#define PGF_O_FIRST_GLYPH  182
#define PGF_O_LAST_GLYPH   184
#define PGF_O_MAX_ASCENDER  212
#define PGF_O_MAX_DESCENDER 216
#define PGF_O_MAX_BASE_Y    224
#define PGF_O_DIM_LEN    258
#define PGF_O_X_LEN      259
#define PGF_O_Y_LEN      260
#define PGF_O_ADV_LEN    261
#define PGF_O_SHADOW_LEN 364
#define PGF_O_SHADOW_BPE 368
#define PGF_O_SHADOW_SCALE 376

/* Glyph bitmap direction flags. */
#define PGF_BMP_H_ROWS 0x01
#define PGF_BMP_V_ROWS 0x02
#define PGF_BMP_MASK   0x03

/* Glyph metric flags. */
#define PGF_METRIC_DIM     0x04
#define PGF_METRIC_BEARING_X 0x08
#define PGF_METRIC_BEARING_Y 0x10
#define PGF_METRIC_ADVANCE 0x20

/* One decoded glyph record.  Metrics are in 26.6 fixed point unless noted. */
typedef struct {
    int w, h;                /* bitmap size in pixels                    */
    int left7;               /* 7-bit signed bearing, pixels (intraFont) */
    int xadj;                /* 26.6 bearing from pen to bitmap left     */
    int yadj;                /* 26.6 ascender metric (unused by drawing) */
    int topB;                /* bitmap top bearing above the baseline    */
    int adv;                 /* 26.6 horizontal advance                  */
    int hasBitmap;
    int vertical;
    int atlasX, atlasY;      /* packed into a line's row height          */
    unsigned long long recordOff;
    size_t bitmapByte;       /* bitmap start inside the record           */

    /* Shadow glyph bookkeeping (resolved in pass 1b). */
    unsigned int shadowID;
    unsigned int size14;     /* first field: shadow record byte offset   */
    int shadowW, shadowH;
    int shadowLeft7;
    int shadowTop7;
    int shadowHasBitmap;
    int shadowVertical;
    unsigned long long shadowBitmapOff;
    int shadowAtlasX, shadowAtlasY;
} PGFCell;

/* Interleaved [horizontal, vertical] pairs of the PGF metric tables. */
typedef struct {
    int  n;
    int *pair;
} PGFTable;

/* 26.6 table entry used by the horizontal text path. */
struct OL_PgfFont {
    OL_Surface *sheet;

    int atlasX[PGF_COUNT];
    int atlasY[PGF_COUNT];
    int glyphW[PGF_COUNT];
    int glyphH[PGF_COUNT];
    int shiftX[PGF_COUNT];   /* bearing from pen to bitmap left, pixels  */
    int shiftY[PGF_COUNT];   /* bitmap top bearing, pixels               */
    int advance[PGF_COUNT];  /* advance in 1/4 pixels (intraFont units)  */

    int height;              /* loader row height, pixels (OneLua text height) */
    int baseline;            /* OneLua text anchor, pixels below line top  */
    int lineH;               /* line height, pixels                       */
    int cellW;               /* widest advance, pixels                    */
    int spaceAdv;            /* space/tab advance, 1/4 pixels            */
    int shadowScale;         /* PGF shadow bitmap oversampling factor     */

    int shadowHas[PGF_COUNT];
    int shadowAtlasX[PGF_COUNT];
    int shadowAtlasY[PGF_COUNT];
    int shadowW[PGF_COUNT];
    int shadowH[PGF_COUNT];
    int shadowShiftX[PGF_COUNT]; /* shadow left bearing, pixels           */
    int shadowShiftY[PGF_COUNT]; /* shadow top bearing above baseline     */
};

/* ----------------------------------------------------------------------
 * Little-endian / bit readers
 * ------------------------------------------------------------------- */

static unsigned int pgf_u16(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
}

static int pgf_i32(const unsigned char *p)
{
    unsigned int u = (unsigned int)p[0] |
                     ((unsigned int)p[1] << 8) |
                     ((unsigned int)p[2] << 16) |
                     ((unsigned int)p[3] << 24);
    long long v = (long long)u;
    if (v & 0x80000000LL)
        v -= 0x100000000LL;
    return (int)v;
}

typedef struct {
    const unsigned char *data;
    size_t nbits;
    size_t pos;
    int    ok;
} PGFBits;

static unsigned int pgf_bits(PGFBits *b, int n)
{
    unsigned int v = 0;

    if (!b->ok || n < 0 || n > 32 || b->pos + (size_t)n > b->nbits) {
        b->ok = 0;
        return 0;
    }
    for (int i = 0; i < n; i++) {
        v |= (unsigned int)((b->data[b->pos >> 3] >> (b->pos & 7)) & 1u) << i;
        b->pos++;
    }
    return v;
}

static int pgf_sign7(unsigned int v)
{
    return v >= 64u ? (int)v - 128 : (int)v;
}

static int pgf_sign32(unsigned int v)
{
    long long s = (long long)v;
    if (s & 0x80000000LL)
        s -= 0x100000000LL;
    return (int)s;
}

/* File access helpers.  PSP-era PGFs are a few megabytes at most, so the
 * 32-bit `long` offsets of fseek() are plenty. */
static int pgf_seek(FILE *fp, unsigned long long off)
{
    if (off > 0x7FFFFFFFull)
        return 0;
    return fseek(fp, (long)off, SEEK_SET) == 0;
}

static size_t pgf_read_some_at(FILE *fp, unsigned long long off, void *buf,
                               size_t n)
{
    if (!pgf_seek(fp, off))
        return 0;
    return fread(buf, 1, n, fp);
}

static int pgf_read_bits_at(FILE *fp, unsigned long long base,
                            unsigned long long bitPos, int n,
                            unsigned int *out)
{
    unsigned char buf[8];
    int bitOff = (int)(bitPos & 7);
    int need = (bitOff + n + 7) / 8;
    unsigned int v = 0;

    if (n <= 0 || n > 32 || need > (int)sizeof(buf))
        return 0;
    if (pgf_read_some_at(fp, base + (bitPos >> 3), buf, (size_t)need) !=
        (size_t)need)
        return 0;
    for (int i = 0; i < n; i++) {
        int bit = bitOff + i;
        v |= (unsigned int)((buf[bit >> 3] >> (bit & 7)) & 1u) << i;
    }
    *out = v;
    return 1;
}

/* ----------------------------------------------------------------------
 * Metric tables
 * ------------------------------------------------------------------- */

static int pgf_table_read(FILE *fp, PGFTable *t, int n)
{
    unsigned char buf[255 * 8];

    t->n = 0;
    t->pair = NULL;
    if (n == 0)
        return 1;
    if (n < 0 || n > 255)
        return 0;
    if (fread(buf, 1, (size_t)n * 8, fp) != (size_t)n * 8)
        return 0;

    t->pair = (int *)malloc((size_t)n * 2u * sizeof(int));
    if (!t->pair)
        return 0;
    t->n = n;
    for (int i = 0; i < n; i++) {
        t->pair[i * 2]     = pgf_i32(buf + (size_t)i * 8);
        t->pair[i * 2 + 1] = pgf_i32(buf + (size_t)i * 8 + 4);
    }
    return 1;
}

static void pgf_table_free(PGFTable *t)
{
    free(t->pair);
    t->pair = NULL;
    t->n = 0;
}

static int pgf_metric(PGFBits *b, const PGFTable *t, int indexed)
{
    if (indexed) {
        unsigned int i = pgf_bits(b, 8);
        if (i < (unsigned int)t->n)
            return t->pair[i * 2];
        return 0;
    }

    unsigned int h = pgf_bits(b, 32);
    (void)pgf_bits(b, 32);            /* vertical value, unused */
    return pgf_sign32(h);
}

/* ----------------------------------------------------------------------
 * Glyph records and RLE bitmaps
 * ------------------------------------------------------------------- */

static int pgf_parse_record(const unsigned char *rec, size_t recLen,
                            const PGFTable *dimT, const PGFTable *xT,
                            const PGFTable *yT, const PGFTable *advT,
                            PGFCell *c)
{
    PGFBits b;
    int flags;

    b.data = rec;
    b.nbits = recLen * 8;
    b.pos = 0;
    b.ok = 1;

    c->size14 = pgf_bits(&b, 14);     /* char size / shadow record offset */
    c->w = (int)pgf_bits(&b, 7);
    c->h = (int)pgf_bits(&b, 7);
    c->left7 = pgf_sign7(pgf_bits(&b, 7)); /* left bearing */
    c->topB = pgf_sign7(pgf_bits(&b, 7)); /* top bearing */
    flags = (int)pgf_bits(&b, 6);
    (void)pgf_bits(&b, 2);            /* shadow flags  */
    (void)pgf_bits(&b, 2);
    (void)pgf_bits(&b, 3);
    c->shadowID = pgf_bits(&b, 9);    /* index into the shadow map */

    (void)pgf_metric(&b, dimT, flags & PGF_METRIC_DIM);
    c->xadj = pgf_metric(&b, xT, flags & PGF_METRIC_BEARING_X);
    c->yadj = pgf_metric(&b, yT, flags & PGF_METRIC_BEARING_Y);
    c->adv  = pgf_metric(&b, advT, flags & PGF_METRIC_ADVANCE);

    if (!b.ok)
        return 0;

    /* Metrics always end on a byte boundary: they are either four 8-bit
     * indexes or four 64-bit raw pairs after the fixed 64-bit prefix. */
    c->bitmapByte = b.pos / 8;
    c->vertical = ((flags & PGF_BMP_MASK) == PGF_BMP_V_ROWS);
    c->hasBitmap = ((flags & PGF_BMP_MASK) == PGF_BMP_H_ROWS ||
                    (flags & PGF_BMP_MASK) == PGF_BMP_V_ROWS) &&
                   c->w > 0 && c->h > 0;
    return 1;
}

static void pgf_store_pixel(unsigned char *px, const PGFCell *c, size_t i,
                            unsigned char v)
{
    if (c->vertical)
        px[(i % (size_t)c->h) * (size_t)c->w + i / (size_t)c->h] = v;
    else
        px[i] = v;
}

/* Expand the nibble RLE stream into c->w * c->h 4-bit samples. */
static int pgf_decode_bitmap(const unsigned char *buf, size_t bufLen,
                             const PGFCell *c, unsigned char *px)
{
    PGFBits b;
    size_t total = (size_t)c->w * (size_t)c->h;
    size_t i = 0;

    b.data = buf;
    b.nbits = bufLen * 8;
    b.pos = 0;
    b.ok = 1;

    while (i < total) {
        unsigned int nib = pgf_bits(&b, 4);

        if (!b.ok)
            return 0;

        if (nib < 8) {
            unsigned int v = pgf_bits(&b, 4);
            unsigned int run = nib + 1;
            if (!b.ok)
                return 0;
            while (run-- && i < total)
                pgf_store_pixel(px, c, i++, (unsigned char)v);
        } else {
            unsigned int run = 16 - nib;
            while (run-- && i < total) {
                unsigned int v = pgf_bits(&b, 4);
                if (!b.ok)
                    return 0;
                pgf_store_pixel(px, c, i++, (unsigned char)v);
            }
        }
    }
    return 1;
}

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
 * Shadow glyphs
 *
 * A character record's first 14 bits double as the byte offset from the
 * record start to its shadow glyph.  The shadow record starts with another
 * 14-bit size, followed by 7-bit w/h/left/top and 6 flags, then the same
 * nibble RLE stream as a normal bitmap.  `shadowMap[shadowID]` names the
 * character that owns the shared shadow bitmap.
 * ------------------------------------------------------------------- */

static int pgf_lookup_v(FILE *fp, int code, int firstGlyph, int cmLen,
                        unsigned long long cmOff, int cmBpe,
                        unsigned long long cpOff, int cpBpe, int cpLen,
                        unsigned long long glyphOff,
                        unsigned long long fileSize, unsigned int *v,
                        unsigned long long *recOffOut)
{
    unsigned int gi = 0, ptr = 0;
    unsigned long long recOff;
    long mi;

    if (code < firstGlyph)
        return 0;
    mi = (long)code - (long)firstGlyph;
    if (mi >= cmLen)
        return 0;
    if (!pgf_read_bits_at(fp, cmOff,
                          (unsigned long long)mi * (unsigned long long)cmBpe,
                          cmBpe, &gi))
        return 0;
    if (gi == 0xFFFFu || gi >= (unsigned int)cpLen)
        return 0;
    if (!pgf_read_bits_at(fp, cpOff,
                          (unsigned long long)gi * (unsigned long long)cpBpe,
                          cpBpe, &ptr))
        return 0;
    recOff = glyphOff + (unsigned long long)ptr * 4ull;
    if (recOff >= fileSize)
        return 0;
    if (!pgf_read_bits_at(fp, recOff, 0, 14, v))
        return 0;
    *recOffOut = recOff;
    return 1;
}

/* Read one shadow glyph header.  Returns 0 when the record is unusable. */
static int pgf_read_shadow(FILE *fp, unsigned long long srcRecOff,
                           unsigned int v, PGFCell *sh)
{
    unsigned long long bit;
    unsigned int w, h, left, top, flags;

    /* v == 0 would point back at the char header, not a shadow record. */
    if (v == 0)
        return 0;

    bit = srcRecOff * 8ull + (unsigned long long)v * 8ull + 14ull;
    if (!pgf_read_bits_at(fp, 0, bit, 7, &w) ||
        !pgf_read_bits_at(fp, 0, bit + 7, 7, &h) ||
        !pgf_read_bits_at(fp, 0, bit + 14, 7, &left) ||
        !pgf_read_bits_at(fp, 0, bit + 21, 7, &top) ||
        !pgf_read_bits_at(fp, 0, bit + 28, 6, &flags))
        return 0;

    sh->w = (int)w;
    sh->h = (int)h;
    sh->left7 = pgf_sign7(left);
    sh->topB = pgf_sign7(top);
    sh->vertical = ((flags & PGF_BMP_MASK) == PGF_BMP_V_ROWS);
    sh->hasBitmap = ((flags & PGF_BMP_MASK) == PGF_BMP_H_ROWS ||
                     (flags & PGF_BMP_MASK) == PGF_BMP_V_ROWS) &&
                    sh->w > 0 && sh->h > 0;
    /* The shadow header is 48 bits long and byte aligned. */
    sh->bitmapByte = 6u;
    sh->recordOff = srcRecOff + (unsigned long long)v;
    sh->shadowBitmapOff = sh->recordOff + 6ull;
    return 1;
}

/* ----------------------------------------------------------------------
 * OneLua text height
 *
 * OneLua's `screen.textheight` returns font+0x1c.  The PGF loader fills
 * that field while estimating the 512x512 atlas layout: it first runs a
 * rough placement pass, then, when the estimated height fits, runs the
 * real placement pass and keeps the last row height.  When the estimate
 * does not fit it leaves the tallest placed glyph instead.  Mirror both
 * branches over the whole char-pointer table, not just printable ASCII.
 * ------------------------------------------------------------------- */

typedef struct {
    unsigned char w;
    unsigned char h;
    unsigned char flags;
} PGFHeightGlyph;

typedef struct {
    FILE *fp;
    unsigned char *buf;
    unsigned long long off;
    size_t len;
} PGFHeightReader;

#define PGF_HEIGHT_CACHE (64u * 1024u)

static int pgf_height_dims(const unsigned char *rec, size_t recLen,
                           PGFHeightGlyph *g, unsigned int *shadowID)
{
    PGFBits b;

    if (recLen < 6)
        return 0;

    b.data = rec;
    b.nbits = recLen * 8u;
    b.pos = 14;
    b.ok = 1;

    g->w = (unsigned char)pgf_bits(&b, 7);
    g->h = (unsigned char)pgf_bits(&b, 7);
    (void)pgf_bits(&b, 7);            /* left bearing */
    (void)pgf_bits(&b, 7);            /* top bearing  */
    g->flags = (unsigned char)pgf_bits(&b, 6);

    if (shadowID) {
        /* The 9-bit shadow id only exists when the record carries the
         * advance metric flag.  Otherwise it is implicitly absent. */
        if (g->flags & PGF_METRIC_ADVANCE) {
            (void)pgf_bits(&b, 2);    /* shadow flags */
            (void)pgf_bits(&b, 2);
            (void)pgf_bits(&b, 3);
            *shadowID = pgf_bits(&b, 9);
        } else {
            *shadowID = 0xFFFFu;
        }
    }
    return b.ok;
}

/* Read a glyph header through a small sliding window.  The char pointer
 * table is mostly ascending, so the main scan needs one file read per
 * cache window instead of one per glyph. */
static int pgf_height_read(PGFHeightReader *r, unsigned long long off,
                           PGFHeightGlyph *g, unsigned int *shadowID)
{
    unsigned char tmp[8];
    size_t need = shadowID ? 8u : 6u;

    if (off >= r->off && off + need <= r->off + r->len) {
        memcpy(tmp, r->buf + (size_t)(off - r->off), need);
    } else {
        if (!pgf_seek(r->fp, off))
            return 0;
        r->off = off;
        r->len = fread(r->buf, 1, PGF_HEIGHT_CACHE, r->fp);
        if (r->len < need)
            return 0;
        memcpy(tmp, r->buf, need);
    }
    memset(tmp + need, 0, sizeof(tmp) - need);
    return pgf_height_dims(tmp, need, g, shadowID);
}

static int pgf_height_placeable(unsigned int flags)
{
    return ((flags & 1u) != 0u) != (((flags >> 1) & 1u) != 0u);
}

static int pgf_sim_height(FILE *fp,
                          unsigned long long cmOff, int cmLen, int cmBpe,
                          unsigned long long cpOff, int cpLen, int cpBpe,
                          unsigned long long glyphOff,
                          unsigned long long fileSize, int firstGlyph,
                          const unsigned short *shadowMap, int shadowLen)
{
    PGFHeightGlyph *mainRecs = NULL;
    PGFHeightGlyph *shadowRecs = NULL;
    unsigned int *shadowIDs = NULL;
    unsigned char *shadowSeen = NULL;
    unsigned char *cpBuf = NULL;
    unsigned char *cache = NULL;
    PGFHeightReader reader;
    size_t cpBytes;
    int penX, rowY, rowH, preH, estimate;
    int result = 0;
    int i;

    if (cpLen <= 0 || cpLen > 65536 || shadowLen < 0 || shadowLen > 65536)
        return 0;

    cpBytes = (size_t)(((unsigned long long)cpLen *
                        (unsigned long long)cpBpe + 31ull) / 32ull) * 4u;

    mainRecs = (PGFHeightGlyph *)calloc((size_t)cpLen, sizeof(*mainRecs));
    shadowIDs = (unsigned int *)calloc((size_t)cpLen, sizeof(*shadowIDs));
    cpBuf = (unsigned char *)malloc(cpBytes);
    cache = (unsigned char *)malloc(PGF_HEIGHT_CACHE);
    if (shadowLen > 0) {
        shadowRecs = (PGFHeightGlyph *)calloc((size_t)shadowLen,
                                              sizeof(*shadowRecs));
        shadowSeen = (unsigned char *)calloc((size_t)shadowLen, 1);
    }
    if (!mainRecs || !shadowIDs || !cpBuf || !cache ||
        (shadowLen > 0 && (!shadowRecs || !shadowSeen)))
        goto done;

    if (pgf_read_some_at(fp, cpOff, cpBuf, cpBytes) != cpBytes)
        goto done;

    reader.fp = fp;
    reader.buf = cache;
    reader.off = 0;
    reader.len = 0;

    /* Read every glyph header once.  A failed header becomes an empty,
     * unplaceable record, matching the decoder's tolerant behaviour. */
    {
        PGFBits cp;
        cp.data = cpBuf;
        cp.nbits = cpBytes * 8u;
        cp.pos = 0;
        cp.ok = 1;

        for (i = 0; i < cpLen; i++) {
            unsigned int ptr = pgf_bits(&cp, cpBpe);
            unsigned long long recOff;

            shadowIDs[i] = 0xFFFFu;
            if (!cp.ok)
                break;
            recOff = glyphOff + (unsigned long long)ptr * 4ull;
            if (recOff >= fileSize)
                continue;
            (void)pgf_height_read(&reader, recOff, &mainRecs[i],
                                  &shadowIDs[i]);
        }
    }
    free(cpBuf);
    cpBuf = NULL;

    /* Rough pass, mirrors OneLua's loader.  The main scan refreshes its
     * row-start accumulator only when the running max glyph height grows
     * (a quirk of the original code); the shadow scan advances rows
     * normally.  Every reference to a shared shadow is placed again,
     * because OneLua's shadow records never receive the processed marker
     * it tests for. */
    penX = 1;
    rowY = 1;
    rowH = 0;
    preH = 0;

    {
        int rowBase = 0;

        for (i = 0; i < cpLen; i++) {
            const PGFHeightGlyph *g = &mainRecs[i];

            if (!pgf_height_placeable(g->flags))
                continue;
            if ((int)g->h > preH) {
                rowBase = rowY + rowH;
                preH = (int)g->h;
            }
            if (512 < penX + (int)g->w) {
                rowBase++;
                rowY = rowBase;
                penX = (int)g->w + 2;
                rowH = 0;
            } else {
                penX += (int)g->w + 1;
            }
            if ((int)g->h > rowH)
                rowH = (int)g->h;
        }
    }

    /* Parse each referenced shadow once; identical records are placed
     * once per referencing main record below. */
    for (i = 0; i < cpLen; i++) {
        unsigned int sid = shadowIDs[i];
        unsigned int code, v = 0;
        unsigned long long srcOff = 0;

        if (sid >= (unsigned int)shadowLen || shadowSeen[sid])
            continue;
        shadowSeen[sid] = 1;
        code = shadowMap ? shadowMap[sid] : 0xFFFFu;
        if (pgf_lookup_v(fp, (int)code, firstGlyph, cmLen, cmOff, cmBpe,
                         cpOff, cpBpe, cpLen, glyphOff, fileSize,
                         &v, &srcOff)) {
            (void)pgf_height_read(&reader,
                                  srcOff + (unsigned long long)v,
                                  &shadowRecs[sid], NULL);
        }
    }

    for (i = 0; i < cpLen; i++) {
        unsigned int sid = shadowIDs[i];
        const PGFHeightGlyph *g;

        if (sid >= (unsigned int)shadowLen)
            continue;
        g = &shadowRecs[sid];
        if (!pgf_height_placeable(g->flags))
            continue;
        if ((int)g->h > preH)
            preH = (int)g->h;
        if (512 < penX + (int)g->w) {
            rowY = rowY + rowH + 1;
            penX = (int)g->w + 2;
            rowH = 0;
        } else {
            penX += (int)g->w + 1;
        }
        if ((int)g->h > rowH)
            rowH = (int)g->h;
    }

    free(shadowIDs);
    shadowIDs = NULL;

    estimate = rowY + rowH + 1;
    result = preH;

    /* Real pass: only runs when the estimate fits in the 512x512 atlas.
     * Its row tracking is intentionally not identical to the rough pass;
     * skipped records still contribute their height, as in OneLua. */
    if (estimate <= 512) {
        int px = 1, py = 1, rh = 0;
        int aborted = 0;

        for (i = 0; i < cpLen && !aborted; i++) {
            const PGFHeightGlyph *g = &mainRecs[i];
            int oldY = py;

            if (g->w > 0 && g->h > 0 && pgf_height_placeable(g->flags)) {
                if (512 < px + (int)g->w + 1) {
                    px = 1;
                    py += rh + 1;
                }
                if (512 < py + (int)g->h + 1) {
                    px = 1;
                    py = 1;
                }
                px += (int)g->w + 1;
            }
            if (py < oldY) {
                aborted = 1;
                break;
            }
            if (py > oldY)
                rh = (int)g->h;
            else if (rh < (int)g->h)
                rh = (int)g->h;
        }

        for (i = 0; i < shadowLen && !aborted; i++) {
            const PGFHeightGlyph *g = &shadowRecs[i];
            int oldY = py;

            if (g->w > 0 && g->h > 0 && pgf_height_placeable(g->flags)) {
                if (512 < px + (int)g->w + 1) {
                    px = 1;
                    py += rh + 1;
                }
                if (512 < py + (int)g->h + 1) {
                    px = 1;
                    py = 1;
                }
                px += (int)g->w + 1;
            }
            if (py < oldY) {
                aborted = 1;
                break;
            }
            if (py > oldY)
                rh = (int)g->h;
            else if (rh < (int)g->h)
                rh = (int)g->h;
        }

        if (!aborted)
            result = rh;
    }

done:
    free(mainRecs);
    free(shadowIDs);
    free(shadowRecs);
    free(shadowSeen);
    free(cpBuf);
    free(cache);
    return result;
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
