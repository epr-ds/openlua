/* OpenLua - PGF container and bitmap decoder primitives.
 *
 * Bounds-checked little-endian/bit readers, metric-table decoding, glyph
 * record parsing, 4-bit RLE bitmap expansion and shared shadow-record
 * lookup.  pgf.c drives these helpers while loading a font; pgf_height.c
 * reuses the record readers for its layout simulation.
 */

#include "engine/font/pgf_internal.h"

#include <stdlib.h>
#include <string.h>

/* ----------------------------------------------------------------------
 * Little-endian / bit readers
 * ------------------------------------------------------------------- */

unsigned int pgf_u16(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
}

int pgf_i32(const unsigned char *p)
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

unsigned int pgf_bits(PGFBits *b, int n)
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
int pgf_seek(FILE *fp, unsigned long long off)
{
    if (off > 0x7FFFFFFFull)
        return 0;
    return fseek(fp, (long)off, SEEK_SET) == 0;
}

size_t pgf_read_some_at(FILE *fp, unsigned long long off, void *buf,
                               size_t n)
{
    if (!pgf_seek(fp, off))
        return 0;
    return fread(buf, 1, n, fp);
}

int pgf_read_bits_at(FILE *fp, unsigned long long base,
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

int pgf_table_read(FILE *fp, PGFTable *t, int n)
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

void pgf_table_free(PGFTable *t)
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

int pgf_parse_record(const unsigned char *rec, size_t recLen,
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
int pgf_decode_bitmap(const unsigned char *buf, size_t bufLen,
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

/* ----------------------------------------------------------------------
 * Shadow glyphs
 *
 * A character record's first 14 bits double as the byte offset from the
 * record start to its shadow glyph.  The shadow record starts with another
 * 14-bit size, followed by 7-bit w/h/left/top and 6 flags, then the same
 * nibble RLE stream as a normal bitmap.  `shadowMap[shadowID]` names the
 * character that owns the shared shadow bitmap.
 * ------------------------------------------------------------------- */

int pgf_lookup_v(FILE *fp, int code, int firstGlyph, int cmLen,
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
int pgf_read_shadow(FILE *fp, unsigned long long srcRecOff,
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
