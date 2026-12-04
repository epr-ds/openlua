/* OpenLua - internal PGF decoder interface.
 *
 * Shared constants, decoded-glyph structures and helper prototypes used by
 * the loader (pgf.c), the container/bitmap decoder (pgf_decode.c), the
 * OneLua text-height simulation (pgf_height.c) and the text renderer
 * (pgf_draw.c).  Nothing in this header is part of the public API.
 */

#ifndef OL_PGF_INTERNAL_H
#define OL_PGF_INTERNAL_H

#include "engine/font/pgf.h"

#include <stddef.h>
#include <stdio.h>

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

/* LSB-first bit reader over an in-memory record. */
typedef struct {
    const unsigned char *data;
    size_t nbits;
    size_t pos;
    int    ok;
} PGFBits;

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

/* ---- pgf_decode.c: little-endian, bit and record readers ---- */

unsigned int pgf_u16(const unsigned char *p);
int pgf_i32(const unsigned char *p);
unsigned int pgf_bits(PGFBits *b, int n);
int pgf_seek(FILE *fp, unsigned long long off);
size_t pgf_read_some_at(FILE *fp, unsigned long long off, void *buf,
                        size_t n);
int pgf_read_bits_at(FILE *fp, unsigned long long base,
                     unsigned long long bitPos, int n,
                     unsigned int *out);
int pgf_table_read(FILE *fp, PGFTable *t, int n);
void pgf_table_free(PGFTable *t);
int pgf_parse_record(const unsigned char *rec, size_t recLen,
                     const PGFTable *dimT, const PGFTable *xT,
                     const PGFTable *yT, const PGFTable *advT,
                     PGFCell *c);
int pgf_decode_bitmap(const unsigned char *buf, size_t bufLen,
                      const PGFCell *c, unsigned char *px);
int pgf_lookup_v(FILE *fp, int code, int firstGlyph, int cmLen,
                 unsigned long long cmOff, int cmBpe,
                 unsigned long long cpOff, int cpBpe, int cpLen,
                 unsigned long long glyphOff,
                 unsigned long long fileSize, unsigned int *v,
                 unsigned long long *recOffOut);
int pgf_read_shadow(FILE *fp, unsigned long long srcRecOff,
                    unsigned int v, PGFCell *sh);

/* ---- pgf_height.c: OneLua screen.textheight simulation ---- */

int pgf_sim_height(FILE *fp,
                   unsigned long long cmOff, int cmLen, int cmBpe,
                   unsigned long long cpOff, int cpLen, int cpBpe,
                   unsigned long long glyphOff,
                   unsigned long long fileSize, int firstGlyph,
                   const unsigned short *shadowMap, int shadowLen);

#endif /* OL_PGF_INTERNAL_H */
