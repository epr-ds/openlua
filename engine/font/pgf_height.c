/* OpenLua - OneLua `screen.textheight` simulation.
 *
 * OneLua stores a layout height computed while loading the PGF, not the
 * visible ink span.  This module reproduces its 512x512 placement passes
 * over the whole char-pointer table so pgf.c can report the same value.
 */

#include "engine/font/pgf_internal.h"

#include <stdlib.h>
#include <string.h>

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

int pgf_sim_height(FILE *fp,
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
