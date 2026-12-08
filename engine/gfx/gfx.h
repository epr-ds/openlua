/* OpenLua - surface abstraction over PSP VRAM/RAM textures.
 * Surfaces are 32-bit ABGR pixel buffers padded to power-of-two dimensions
 * (realW/realH as PSP GE requires).  Loaded images are converted once to the
 * GE's 16x8-byte swizzle layout; CPU pixel helpers hide the permutation so
 * callers still see logical (x, y) coordinates.
 */

#ifndef OL_GFX_H
#define OL_GFX_H

#include <pspgu.h>
#include <stddef.h>

typedef struct OL_Surface {
    int w;              /* logical width  */
    int h;              /* logical height */
    int realW;          /* pow2-padded pitch (hardware requirement) */
    int realH;
    unsigned int *pixels;   /* ABGR 0xAABBGGRR; linear or GE-swizzled */
    unsigned char swizzled;       /* pixels use the GE 16x8 block layout */
    unsigned char swizzle_failed; /* too small/unaligned: always bind linear */
    int frameW;         /* > 0 when loaded as a spritesheet */
    int frameH;
    unsigned int flipX;
    unsigned int flipY;
    float angle;        /* rotation in degrees (centered on pivot) */
    float scaleX, scaleY;
    int pivotX, pivotY;       /* origin/anchor point for transform (0,0 = top-left of frame) */
    int pivotSet;           /* nonzero once image.pivot() has been called */
    int z;                  /* depth order 0..271 (PSP screen coords: y-down) */
    int centerOffX;
    int centerOffY;
    unsigned int tint;      /* color modulation (ABGR), 0xFFFFFFFF = no tint */
} OL_Surface;

void gfx_init(void);
/* Logical screen size in pixels.  Off-screen geometry can be dropped before
 * it reaches the display list; the GE scissor covers exactly this rectangle. */
int gfx_screen_width(void);
int gfx_screen_height(void);
void gfx_set_clear_color(unsigned int c);
unsigned int gfx_clear_color(void);
void gfx_clear_scene(void);
void gfx_flip_scene(void);

/* Submit and wait for all queued 2D/3D drawing.  Draws are normally batched
 * into one GE display list and only drained by gfx_flip_scene(); raw GE
 * users (draw.c, gfx3d.c) call this before starting their own list so the
 * frame order is preserved.  Texture teardown also drains the list. */
void gfx_flush(void);

/* Reserve room in the open display list for raw sceGu commands and drop the
 * cached text state.  Returns 0 when the GE is not available. */
int gfx_raw_begin(size_t bytes);
int gfx_gu_started(void);
void *gfx_list(void);
void *gfx_vram_fb(int index);   /* 0/1: GE display buffers, for PMF scanout */

OL_Surface *gfx_surface_new(int w, int h);
OL_Surface *gfx_surface_clone(OL_Surface *s);
void gfx_surface_free(OL_Surface *s);
void gfx_surface_fill(OL_Surface *s, unsigned int color);
unsigned int gfx_surface_pixel_get(OL_Surface *s, int x, int y);
void gfx_surface_pixel_set(OL_Surface *s, int x, int y, unsigned int c);
void gfx_surface_hflip(OL_Surface *s);
void gfx_surface_vflip(OL_Surface *s);

/* Copy `count` logical pixels from row `y` into `dst`.  Handles both linear
 * and swizzled storage; used by image/camera exporters. */
void gfx_surface_read_row(OL_Surface *s, int y, void *dst, int count);

/* Blit a frame of src at screen (x,y). sx/sy/sw/sh = source rect (frame).
 * alpha 0..255, angle in degrees (centered on pivot), z depth order.
 * scaleX/scaleY = uniform or per-axis scale (>0).
 * flipX/flipY swap texture coords at draw time.
 * tint = ABGR color to modulate pixels before applying alpha.
 * Consecutive calls for the same surface batch into one GE draw array. */
void gfx_blit(OL_Surface *s, int x, int y,
              int sx, int sy, int sw, int sh,
              int alpha, int flipX, int flipY, float angle,
              float scaleX, float scaleY, int z, unsigned tint);

/* One glyph in a batched text run.  x/y are the destination top-left in
 * screen pixels; sx/sy/sw/sh are the source rectangle in the atlas. */
typedef struct OL_TextGlyph {
    float x, y;
    int sx, sy, sw, sh;
} OL_TextGlyph;

/* Text blit with sub-pixel placement and bilinear filtering, matching how
 * intraFont (and therefore OneLua) rasterizes PGF glyphs.  The source
 * rectangle must have at least one transparent pixel of padding in the
 * atlas; UVs are expanded by a quarter texel so edges fade into that
 * padding instead of clamping. */
void gfx_blit_text(OL_Surface *s, float x, float y,
                   int sx, int sy, int sw, int sh,
                   float scaleX, float scaleY, unsigned tint);

/* Draw several glyphs from one atlas as a single GE draw array.  The whole
 * run shares `scaleX`/`scaleY` and `tint`; glyphs are appended in order, so
 * overlapping quads keep the same blend order as consecutive gfx_blit_text
 * calls. */
void gfx_blit_text_run(OL_Surface *s, const OL_TextGlyph *glyphs, int count,
                       float scaleX, float scaleY, unsigned tint);

/* Announce that a surface's pixels were changed outside gfx_surface_*.
 * The writeback is deferred to the next draw so bulk pixel writers are not
 * forced to flush the cache for every changed pixel. */
void gfx_cache_note(void);

#if OPENLUA_PERF_LOG
typedef struct OL_PerfSample {
    unsigned int draws;       /* draw calls recorded during the interval */
    unsigned int syncs;       /* sceGuSync calls (includes mid-frame drains) */
    unsigned int writebacks;  /* full D-cache writebacks */
    unsigned int pixel_notes; /* CPU texture writes announced */
    unsigned int sync_us;     /* total time blocked in sceGuSync */
    unsigned int finish_us;   /* total time spent in sceGuFinish */
    unsigned int vblank_us;   /* total time waiting for vblank */
    unsigned int max_sync_us; /* slowest single sceGuSync */
} OL_PerfSample;

/* Counters accumulated since the previous call (PERF=1 builds only). */
void gfx_perf_take(OL_PerfSample *out);
#endif

#endif
