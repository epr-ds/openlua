/* OpenLua - internal font-handle interface.
 *
 * The shared handle table and constants used by the loader/registry
 * (font.c), the lazy atlas packer (font_atlas.c), the drawing and metrics
 * implementation (font_draw.c) and the Lua bindings (font_lua.c).
 * Nothing in this header is part of the public API.
 */

#ifndef OL_FONT_INTERNAL_H
#define OL_FONT_INTERNAL_H

#include "engine/font/font.h"
#include "engine/font/pgf.h"

#define FONT_MAX 8
#define FONT_MAX_CHARS 96
#define FONT_SEP_RUNS  (FONT_MAX_CHARS + 2)

enum {
    FONT_KIND_FIXED = 0,
    FONT_KIND_SFONT = 1,
    FONT_KIND_PGF   = 2
};

typedef struct {
    int        used;
    int        kind;
    char       path[256];
    int        cellW, cellH;
    int        nChars;
    int        spaceW;                       /* classic SFont space advance */
    int        glyphX[FONT_MAX_CHARS];       /* classic SFont source x    */
    int        glyphW[FONT_MAX_CHARS];       /* classic SFont source width */
    int        glyphAdv[FONT_MAX_CHARS];     /* classic SFont advance      */
    int        glyphAtlasX[FONT_MAX_CHARS];  /* packed atlas x            */
    int        glyphAtlasY[FONT_MAX_CHARS];  /* packed atlas y            */
    int        atlasCols;                    /* fixed-grid atlas columns  */
    OL_Surface *sheet;        /* packed texture (lazy upload) */
    OL_PgfFont *pgf;          /* PGF system font (owned)       */
} OL_FontSlot;

extern OL_FontSlot     g_fonts[FONT_MAX];
extern int             g_defaultFont;   /* for screen.print */
extern unsigned int    g_defaultTint;   /* ABGR, FFFFFF = none */

/* Build the <=512px texture atlas for an atlas font on first use. */
int font_ensure_sheet(int h);

#endif /* OL_FONT_INTERNAL_H */
