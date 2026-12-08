/* OpenLua - graphic pipeline using PSP GE for sprite rendering.
 * Handles nearest-neighbor upscale, flip X/Y, rotation with pivot center,
 * color tint/modulation, and per-blit z-depth ordering. */

#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspge.h>
#include <psputils.h>

#include "gfx.h"
#include "gfx_internal.h"
#include "transform.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#define BUF_WIDTH 512
#define SCR_WIDTH 480
#define SCR_HEIGHT 272

#define GU_LIST_BYTES 0x40000u
#define GU_LIST_HEADROOM 4096u

/* Sprites sharing a texture are accumulated in a fixed CPU buffer and
 * submitted as one GU_TRIANGLES array.  A lone quad keeps the original
 * four-vertex fan; longer runs expand each quad to the same two triangles,
 * so coverage and blend order match the per-quad path. */
#define GFX_SPRITE_QUADS 64
#define GFX_SPRITE_STATE_BYTES 384u
#define GFX_SPRITE_SLACK 256u

typedef struct {
    float u, v;
    unsigned int color;
    short x, y, z;
} Vert;

static unsigned int __attribute__((aligned(16))) gu_list[GU_LIST_BYTES / 4];
static int gu_started = 0;
static int list_open = 0;
static size_t list_used = 0;
static int queued_draws = 0;         /* draws appended since the list opened */
static int tex_cache_clean = 0;      /* no CPU pixel writes pending writeback */
static OL_Surface *text_tex = NULL;  /* surface whose text state is current  */
static int sprite_pipeline = 0;      /* NEAREST sprite state is current      */
static OL_Surface *sprite_tex = NULL;/* texture image bound for sprites      */
static Vert sprite_verts[GFX_SPRITE_QUADS * 4];
static int sprite_quads = 0;
static OL_Surface *sprite_batch_tex = NULL; /* pending run's texture        */
static unsigned int clear_color = 0xFF000000;
static void *vram_fb[2] = { NULL, NULL };

/* Flat-coloured primitives share a second accumulator.  Each rect keeps its
 * own per-vertex colour, and the (0,1,2)+(0,2,3) split matches the old
 * four-vertex fan exactly, so coverage and blend order are unchanged.  Only
 * one of the two runs can be pending at a time; appending to one flushes the
 * other, which is what keeps interleaved rect/sprite order intact. */
#define GFX_PRIM_VERTS 2048
typedef struct {
    unsigned int color;
    short x, y, z;
} VertC;

static VertC prim_verts[GFX_PRIM_VERTS];
static int prim_verts_used = 0;
static int prim_pipeline = 0;   /* untextured flat state is current */

static void sprite_flush(void);
static void prim_flush(void);

/* Optional frame-timing counters for the on-device perf log.  Build with
 * PERF=1 to enable; the release build compiles them out. */
#if OPENLUA_PERF_LOG
static unsigned int perf_draws;      /* draws recorded since the last take */
static unsigned int perf_sync_us;
static unsigned int perf_vblank_us;
static unsigned int perf_finish_us;
static unsigned int perf_syncs;
static unsigned int perf_wb;
static unsigned int perf_notes;
static unsigned int perf_max_sync_us;

static unsigned long long perf_now(void)
{
    return (unsigned long long)sceKernelGetSystemTimeWide();
}
#endif

/*=========================================================================
 * Helpers
 *=========================================================================*/

static void *vram_alloc(int size)
{
    /* GU buffer pointers are offsets from the start of EDRAM.  Keep them
     * relative here; gfx_vram_fb() adds sceGeEdramGetAddr() for callers that
     * need a real display address.  GE frame buffers must be 8192-byte
     * aligned. */
    static unsigned int head = 0;
    void *p = (void *)head;
    head += ((unsigned int)size + 0x1FFF) & ~0x1FFFu;
    return p;
}

static int next_pow2(int v)
{
    int p = 1;
    while (p < v)
        p <<= 1;
    return p;
}

/* The GE reads swizzled textures in 16-byte x 8-row blocks.  Reordering is
 * local to each 8-row band of the texture, so a single band-sized scratch
 * buffer converts any surface in place. */
#define GFX_SWIZZLE_MAX_ROW_BYTES 2048u
static unsigned char swizzle_band[8u * GFX_SWIZZLE_MAX_ROW_BYTES];

static void swizzle_in_place(OL_Surface *s)
{
    size_t row = (size_t)s->realW * 4u;
    unsigned char *base = (unsigned char *)s->pixels;

    for (int by = 0; by < s->realH; by += 8) {
        unsigned char *band = base + (size_t)by * row;
        memcpy(swizzle_band, band, 8u * row);

        unsigned char *dst = band;
        for (size_t bx = 0; bx < row; bx += 16u) {
            for (int y = 0; y < 8; y++) {
                memcpy(dst, swizzle_band + (size_t)y * row + bx, 16u);
                dst += 16u;
            }
        }
    }
}

/* Byte offset of logical row `y`, column `x` in a swizzled 32-bit surface. */
static size_t swizzled_byte_offset(const OL_Surface *s, int x, int y)
{
    size_t row_blocks = ((size_t)s->realW * 4u) / 16u;
    size_t bx = ((size_t)x * 4u) / 16u;
    size_t by = (size_t)y / 8u;

    return (bx + by * row_blocks) * 128u
         + (((size_t)x * 4u) & 15u)
         + ((size_t)y & 7u) * 16u;
}

static unsigned int *surface_pixel_addr(const OL_Surface *s, int x, int y)
{
    if (!s->swizzled)
        return s->pixels + (size_t)y * (size_t)s->realW + (size_t)x;
    return (unsigned int *)((unsigned char *)s->pixels
                            + swizzled_byte_offset(s, x, y));
}

int gfx_texture_prepare(OL_Surface *s)
{
    if (!s || !s->pixels)
        return 0;
    if (s->swizzled)
        return 1;
    if (s->swizzle_failed)
        return 0;

    /* Swizzling needs whole 16-byte blocks; the engine's power-of-two
     * padding normally guarantees this, but tiny surfaces fall back. */
    if (s->realW < 4 || s->realH < 8 ||
        (s->realW & 3) != 0 || (s->realH & 7) != 0 ||
        (size_t)s->realW * 4u > GFX_SWIZZLE_MAX_ROW_BYTES) {
        s->swizzle_failed = 1;
        return 0;
    }

    swizzle_in_place(s);
    s->swizzled = 1;

    /* list_reserve() has already drained draws that recorded the linear
     * image, so it is safe to publish the new layout now. */
    sceKernelDcacheWritebackAll();
    tex_cache_clean = 1;
#if OPENLUA_PERF_LOG
    perf_wb++;
#endif
    return 1;
}

/* Finish the pending display list and wait for the GE to drain.  Draws are
 * appended to one list per frame; only frame boundaries, raw GE users and
 * texture teardown need this sync. */
static void finish_list(void)
{
    if (!list_open)
        return;
#if OPENLUA_PERF_LOG
    {
        unsigned long long t0 = perf_now();
        sceGuFinish();
        perf_finish_us += (unsigned int)(perf_now() - t0);
    }
#else
    sceGuFinish();
#endif
#if OPENLUA_PERF_LOG
    {
        unsigned long long t0 = perf_now();
        sceGuSync(0, 0);
        {
            unsigned int us = (unsigned int)(perf_now() - t0);
            perf_sync_us += us;
            perf_syncs++;
            if (us > perf_max_sync_us)
                perf_max_sync_us = us;
        }
    }
    perf_draws += (unsigned int)queued_draws;
#else
    sceGuSync(0, 0);
#endif
    list_open = 0;
    list_used = 0;
    queued_draws = 0;
    text_tex = NULL;
    sprite_pipeline = 0;
    prim_pipeline = 0;
    sprite_tex = NULL;
}

void gfx_flush(void)
{
    sprite_flush();
    prim_flush();
    finish_list();
    text_tex = NULL;
}

/* Reserve room for `bytes` of batching commands.  If the CPU has changed
 * texture pixels since the last writeback, queued draws are drained first
 * so they keep the image the CPU had when they were recorded; the dirty
 * lines are then written back once for the new draw. */
static int list_reserve(size_t bytes)
{
    if (!gu_started)
        return 0;
    if (bytes + GU_LIST_HEADROOM > GU_LIST_BYTES)
        return 0;

    if (!tex_cache_clean) {
        finish_list();
        sceKernelDcacheWritebackAll();
        tex_cache_clean = 1;
#if OPENLUA_PERF_LOG
        perf_wb++;
#endif
    }
    if (list_open && list_used + bytes + GU_LIST_HEADROOM > GU_LIST_BYTES)
        finish_list();

    if (!list_open) {
        sceGuStart(GU_DIRECT, gu_list);
        list_open = 1;
        list_used = 0;
    }
    list_used += bytes;
    return 1;
}

/* Worst-case command bytes for the untextured pipeline plus the
 * sceGuGetMemory alignment header. */
#define GFX_PRIM_STATE_BYTES 384u

/* Append the pending flat-colour run.  The blend state is installed once per
 * run; a reserve that drains the list clears prim_pipeline so it is tested
 * after the reserve, not before. */
static void prim_flush(void)
{
    if (prim_verts_used <= 0 || !gu_started)
        return;

    size_t bytes = (size_t)prim_verts_used * sizeof(VertC);
    if (!list_reserve(GFX_PRIM_STATE_BYTES + bytes + GFX_SPRITE_SLACK)) {
        prim_verts_used = 0;
        return;
    }

    if (!prim_pipeline) {
        sceGuDisable(GU_TEXTURE_2D);
        sceGuEnable(GU_BLEND);
        sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
        prim_pipeline = 1;
        sprite_pipeline = 0;
        sprite_tex = NULL;
        text_tex = NULL;
    }

    VertC *v = (VertC *)sceGuGetMemory((unsigned int)bytes);
    if (!v) {
        prim_verts_used = 0;
        return;
    }
    memcpy(v, prim_verts, bytes);
    queued_draws++;
    sceGuDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D,
                   prim_verts_used, 0, v);
    prim_verts_used = 0;
}

/* Append one flat-colour rect.  Any pending textured run is recorded first so
 * the GE rasterises it ahead of this rect, exactly like the previous one-draw-
 * per-rect path. */
void gfx_prim_rect(int x, int y, int w, int h, unsigned int color)
{
    if (!gu_started || w <= 0 || h <= 0)
        return;

    /* Same alpha rule as set_vert(): an RGB value with a zero alpha byte is
     * an old-style opaque colour, while fully zero stays transparent. */
    if ((color & 0xFF000000u) == 0 && (color & 0x00FFFFFFu) != 0)
        color |= 0xFF000000u;

    if (sprite_quads > 0)
        sprite_flush();
    if (prim_verts_used + 6 > GFX_PRIM_VERTS)
        prim_flush();
    if (!gu_started)
        return;

    VertC *v = &prim_verts[prim_verts_used];
    v[0].color = color; v[0].x = (short)x;       v[0].y = (short)y;       v[0].z = 0;
    v[1].color = color; v[1].x = (short)(x + w); v[1].y = (short)y;       v[1].z = 0;
    v[2].color = color; v[2].x = (short)(x + w); v[2].y = (short)(y + h); v[2].z = 0;
    v[3] = v[0];
    v[4] = v[2];
    v[5].color = color; v[5].x = (short)x;       v[5].y = (short)(y + h); v[5].z = 0;
    prim_verts_used += 6;
}

/* Append the pending sprite run, re-applying the NEAREST pipeline and the
 * texture image only when an intervening draw invalidated them.  A reserve
 * that drains the list clears both caches, so they are tested afterwards. */
static void sprite_flush(void)
{
    if (sprite_quads <= 0 || !sprite_batch_tex || !gu_started)
        return;

    OL_Surface *s = sprite_batch_tex;
    int batched = sprite_quads > 1;
    size_t bytes = batched
        ? (size_t)sprite_quads * 6u * sizeof(Vert)
        : 4u * sizeof(Vert);
    if (!list_reserve(GFX_SPRITE_STATE_BYTES + bytes + GFX_SPRITE_SLACK)) {
        sprite_quads = 0;
        sprite_batch_tex = NULL;
        return;
    }

    if (!sprite_pipeline) {
        sceGuEnable(GU_TEXTURE_2D);
        sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
        sceGuTexFilter(GU_NEAREST, GU_NEAREST);
        sceGuTexWrap(GU_CLAMP, GU_CLAMP);
        sceGuTexScale(1.0f, 1.0f);
        sceGuEnable(GU_BLEND);
        sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
        sprite_pipeline = 1;
        prim_pipeline = 0;
        text_tex = NULL;
        sprite_tex = NULL;
    }
    if (sprite_tex != s) {
        int swizzled = gfx_texture_prepare(s);
        sceGuTexMode(GU_PSM_8888, 0, 0, swizzled ? GU_TRUE : GU_FALSE);
        sceGuTexImage(0, s->realW, s->realH, s->realW, s->pixels);
        sprite_tex = s;
    }

    Vert *v = (Vert *)sceGuGetMemory((unsigned int)bytes);
    if (!v) {
        sprite_quads = 0;
        sprite_batch_tex = NULL;
        return;
    }
    queued_draws++;

    if (!batched) {
        /* One quad keeps the original four-vertex fan and avoids the extra
         * two vertices a triangle expansion would need.  This is the common
         * case when sprites alternate between textures. */
        memcpy(v, sprite_verts, bytes);
        sceGuDrawArray(GU_TRIANGLE_FAN, GU_TEXTURE_32BITF | GU_COLOR_8888 |
                       GU_VERTEX_16BIT | GU_TRANSFORM_2D, 4, 0, v);
    } else {
        /* Expand every quad to the fan's (0,1,2) + (0,2,3) triangle pair so
         * coverage and blend order stay identical. */
        Vert *d = v;
        for (int q = 0; q < sprite_quads; q++) {
            const Vert *src = &sprite_verts[q * 4];
            *d++ = src[0]; *d++ = src[1]; *d++ = src[2];
            *d++ = src[0]; *d++ = src[2]; *d++ = src[3];
        }
        sceGuDrawArray(GU_TRIANGLES, GU_TEXTURE_32BITF | GU_COLOR_8888 |
                       GU_VERTEX_16BIT | GU_TRANSFORM_2D, sprite_quads * 6, 0, v);
    }
    sprite_quads = 0;
    sprite_batch_tex = NULL;
}

/* Reserve room for a caller that appends its own sceGu commands to the
 * shared batching list.  The caller may change texture/shading state, so the
 * cached text and sprite state is dropped. */
int gfx_raw_begin(size_t bytes)
{
    sprite_flush();
    prim_flush();
    if (!list_reserve(bytes))
        return 0;
    queued_draws++;
    text_tex = NULL;
    sprite_pipeline = 0;
    prim_pipeline = 0;
    sprite_tex = NULL;
    return 1;
}

/* Worst-case bytes for the linear-texture state block plus the
 * sceGuGetMemory alignment header. */
#define GFX_TEXT_STATE_BYTES 384u
#define GFX_TEXT_SLACK       256u

int gfx_text_begin(OL_Surface *s, size_t vertex_bytes)
{
    if (!gu_started || !s || !s->pixels)
        return 0;
    if (vertex_bytes > GU_LIST_BYTES - GU_LIST_HEADROOM -
                       GFX_TEXT_STATE_BYTES - GFX_TEXT_SLACK)
        return 0;

    /* Text and sprites use different filters, so a pending sprite run must
     * be recorded before the text state is installed. */
    sprite_flush();
    prim_flush();

    /* Reserve before testing text_tex: a dirty texture writeback or a full
     * list drains the queued draws, and that invalidates the cached state. */
    if (!list_reserve(GFX_TEXT_STATE_BYTES + vertex_bytes + GFX_TEXT_SLACK))
        return 0;
    if (text_tex == s)
        return 1;

    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexScale(1.0f, 1.0f);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    int swizzled = gfx_texture_prepare(s);
    sceGuTexMode(GU_PSM_8888, 0, 0, swizzled ? GU_TRUE : GU_FALSE);
    sceGuTexImage(0, s->realW, s->realH, s->realW, s->pixels);
    text_tex = s;
    sprite_pipeline = 0;
    prim_pipeline = 0;
    sprite_tex = NULL;
    return 1;
}

void gfx_note_draw(void)
{
    queued_draws++;
}

/* Called before the CPU changes an existing surface.  Queued draws that were
 * recorded before the change must execute (and read the old texture) before
 * the change becomes visible; the writeback itself is still deferred. */
static void note_pixels_written(void)
{
#if OPENLUA_PERF_LOG
    perf_notes++;
#endif
    sprite_flush();
    prim_flush();
    if (queued_draws > 0)
        finish_list();
    tex_cache_clean = 0;
}

/* ---- GE initialization / scene management (must match main.c usage) ---- */

void gfx_init(void)
{
    int frame = BUF_WIDTH * SCR_HEIGHT * 4;
    void *fb0 = vram_alloc(frame);
    void *fb1 = vram_alloc(frame);
    void *zbd = vram_alloc(frame);

    if (gu_started)
        return;

    vram_fb[0] = fb0;
    vram_fb[1] = fb1;

    sceGuInit();
    sceGuStart(GU_DIRECT, gu_list);
    sceGuDrawBuffer(GU_PSM_8888, fb0, BUF_WIDTH);
    sceGuDispBuffer(SCR_WIDTH, SCR_HEIGHT, fb1, BUF_WIDTH);
    sceGuDepthBuffer(zbd, BUF_WIDTH);
    sceGuOffset(2048 - (SCR_WIDTH / 2), 2048 - (SCR_HEIGHT / 2));
    sceGuViewport(2048, 2048, SCR_WIDTH, SCR_HEIGHT);
    /* 2D depth ordering: z=0 is the default plane, larger z is nearer.
     * Clear depth to 0 so z=0 passes GEQUAL, and keep culling off because
     * flips/rotation can reverse a quad's winding. */
    sceGuDepthRange(0, 0xFFFF);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuScissor(0, 0, SCR_WIDTH, SCR_HEIGHT);
    sceGuDisable(GU_CULL_FACE);
    sceGuShadeModel(GU_SMOOTH);
    sceGuDepthFunc(GU_GEQUAL);
    sceGuClearDepth(0);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexScale(1.0f, 1.0f);
    sceGuAmbientColor(0xffffffff);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuClearColor(clear_color);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);
    sceGuFinish();
    sceGuSync(0, 0);
    list_open = 0;
    list_used = 0;
    text_tex = NULL;
    sprite_pipeline = 0;
    prim_pipeline = 0;
    prim_verts_used = 0;
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
    gu_started = 1;
}

int gfx_screen_width(void)
{
    return SCR_WIDTH;
}

int gfx_screen_height(void)
{
    return SCR_HEIGHT;
}

void gfx_set_clear_color(unsigned int c)
{
    clear_color = c;
}

unsigned int gfx_clear_color(void)
{
    return clear_color;
}

void gfx_clear_scene(void)
{
    if (!gu_started)
        return;
    sprite_flush();
    prim_flush();
    finish_list();
    if (!list_reserve(256))
        return;
    sceGuClearColor(clear_color);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);
}

void gfx_flip_scene(void)
{
    if (!gu_started) return;
    /* Present only after the frame's list has been consumed, then start the
     * next frame with a clear that the following draws can batch behind. */
    sprite_flush();
    prim_flush();
    finish_list();
    sceGuSwapBuffers();
#if OPENLUA_PERF_LOG
    {
        unsigned long long t0 = perf_now();
        sceDisplayWaitVblankStart();
        perf_vblank_us += (unsigned int)(perf_now() - t0);
    }
#else
    sceDisplayWaitVblankStart();
#endif
    if (!list_reserve(256))
        return;
    sceGuClearColor(clear_color);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);
}

#if OPENLUA_PERF_LOG
void gfx_perf_take(OL_PerfSample *out)
{
    if (!out)
        return;
    out->draws = perf_draws;
    out->sync_us = perf_sync_us;
    out->vblank_us = perf_vblank_us;
    out->finish_us = perf_finish_us;
    out->max_sync_us = perf_max_sync_us;
    out->syncs = perf_syncs;
    out->writebacks = perf_wb;
    out->pixel_notes = perf_notes;
    perf_draws = 0;
    perf_sync_us = 0;
    perf_vblank_us = 0;
    perf_finish_us = 0;
    perf_max_sync_us = 0;
    perf_syncs = 0;
    perf_wb = 0;
    perf_notes = 0;
}
#endif

int gfx_gu_started(void)
{
    return gu_started;
}

void *gfx_list(void)
{
    return gu_list;
}

void *gfx_vram_fb(int index)
{
    return (void *)((unsigned int)sceGeEdramGetAddr() +
                    (unsigned int)vram_fb[index ? 1 : 0]);
}

/*=========================================================================
 * Surface allocation / pixel ops (no transform)
 *=========================================================================*/

OL_Surface *gfx_surface_new(int w, int h)
{
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024)
        return NULL;
    OL_Surface *s = (OL_Surface *)calloc(1, sizeof(OL_Surface));
    if (!s)
        return NULL;
    s->w = w;
    s->h = h;
    s->realW = next_pow2(w);
    s->realH = next_pow2(h);
    s->swizzled = 0;
    s->swizzle_failed = 0;
    s->frameW = 0;
    s->frameH = 0;
    s->flipX = 0;
    s->flipY = 0;
    s->scaleX = 1.0f;
    s->scaleY = 1.0f;
    s->angle = 0.0f;
    s->pivotX = 0;
    s->pivotY = 0;
    s->pivotSet = 0;
    s->z = 0;
    s->centerOffX = 0;
    s->centerOffY = 0;
    s->tint = 0xFFFFFFFFu;
    s->pixels = (unsigned int *)memalign(16, (size_t)s->realW * s->realH * 4);
    if (!s->pixels) {
        free(s);
        return NULL;
    }
    memset(s->pixels, 0, (size_t)s->realW * s->realH * 4);
    /* New pixels reach the GE through the deferred writeback. */
    tex_cache_clean = 0;
    return s;
}

OL_Surface *gfx_surface_clone(OL_Surface *s)
{
    if (!s)
        return NULL;
    OL_Surface *c = gfx_surface_new(s->w, s->h);
    if (!c)
        return NULL;
    c->frameW = s->frameW;
    c->frameH = s->frameH;
    c->flipX = s->flipX;
    c->flipY = s->flipY;
    c->scaleX = s->scaleX;
    c->scaleY = s->scaleY;
    c->angle = s->angle;
    c->pivotX = s->pivotX;
    c->pivotY = s->pivotY;
    c->pivotSet = s->pivotSet;
    c->z = s->z;
    c->centerOffX = s->centerOffX;
    c->centerOffY = s->centerOffY;
    c->tint = s->tint;
    memcpy(c->pixels, s->pixels, (size_t)s->realW * s->realH * 4);
    c->swizzled = s->swizzled;   /* raw copy keeps the block layout */
    c->swizzle_failed = s->swizzle_failed;
    tex_cache_clean = 0;
    return c;
}

void gfx_surface_free(OL_Surface *s)
{
    if (!s)
        return;
    /* A queued draw may still reference this texture; drain the list before
     * releasing the pixels. */
    sprite_flush();
    prim_flush();
    finish_list();
    free(s->pixels);
    free(s);
}

void gfx_surface_fill(OL_Surface *s, unsigned int color)
{
    if (!s || !s->pixels)
        return;
    note_pixels_written();
    if (!s->swizzled) {
        int n = s->realW * s->realH;
        for (int i = 0; i < n; i++)
            s->pixels[i] = color;
        return;
    }
    for (int y = 0; y < s->realH; y++)
        for (int x = 0; x < s->realW; x++)
            *surface_pixel_addr(s, x, y) = color;
}

unsigned int gfx_surface_pixel_get(OL_Surface *s, int x, int y)
{
    if (!s || !s->pixels || x < 0 || y < 0 || x >= s->w || y >= s->h)
        return 0;
    return *surface_pixel_addr(s, x, y);
}

void gfx_surface_pixel_set(OL_Surface *s, int x, int y, unsigned int c)
{
    if (!s || !s->pixels || x < 0 || y < 0 || x >= s->w || y >= s->h)
        return;
    note_pixels_written();
    *surface_pixel_addr(s, x, y) = c;
}

void gfx_surface_hflip(OL_Surface *s)
{
    if (!s || !s->pixels)
        return;
    note_pixels_written();
    for (int y = 0; y < s->h; y++) {
        for (int x = 0; x < s->w / 2; x++) {
            unsigned int *a = surface_pixel_addr(s, x, y);
            unsigned int *b = surface_pixel_addr(s, s->w - 1 - x, y);
            unsigned int t = *a;
            *a = *b; *b = t;
        }
    }
}

void gfx_surface_vflip(OL_Surface *s)
{
    if (!s || !s->pixels)
        return;
    note_pixels_written();
    for (int y = 0; y < s->h / 2; y++) {
        for (int x = 0; x < s->w; x++) {
            unsigned int *a = surface_pixel_addr(s, x, y);
            unsigned int *b = surface_pixel_addr(s, x, s->h - 1 - y);
            unsigned int t = *a;
            *a = *b; *b = t;
        }
    }
}

void gfx_surface_read_row(OL_Surface *s, int y, void *dst, int count)
{
    if (!s || !s->pixels || !dst || y < 0 || y >= s->h || count <= 0)
        return;
    if (count > s->w)
        count = s->w;

    unsigned int *d = (unsigned int *)dst;
    if (!s->swizzled) {
        memcpy(d, &s->pixels[(size_t)y * (size_t)s->realW],
               (size_t)count * 4u);
        return;
    }
    for (int x = 0; x < count; x++)
        d[x] = *surface_pixel_addr(s, x, y);
}

void gfx_cache_note(void)
{
    /* Defer the writeback to the next draw: the GE reads texture memory only
     * when it consumes the queued draw, and that path drains the list before
     * flushing, so no half-updated image can reach the rasterizer. */
    note_pixels_written();
}

/* Reserve the next quad slot.  A full buffer or a pending run from another
 * surface is submitted first, keeping blend order. */
static Vert *sprite_push(OL_Surface *s)
{
    prim_flush();
    if (sprite_quads >= GFX_SPRITE_QUADS ||
        (sprite_quads > 0 && sprite_batch_tex != s))
        sprite_flush();
    if (sprite_quads == 0)
        sprite_batch_tex = s;
    return &sprite_verts[sprite_quads++ * 4];
}

void gfx_blit(OL_Surface *s, int x, int y,
              int sx, int sy, int w, int h,
              int alpha, int flipX, int flipY, float angle,
              float scaleX, float scaleY, int depth, unsigned int tint)
{
    if (!gu_started || !s || !s->pixels) return;
    if (sx < 0) { w += sx; sx = 0; }
    if (sy < 0) { h += sy; sy = 0; }
    if (sx >= s->w || sy >= s->h) return;
    if (sx + w > s->w) w = s->w - sx;
    if (sy + h > s->h) h = s->h - sy;
    if (w <= 0 || h <= 0) return;
    if (scaleX <= 0.0f || scaleY <= 0.0f) return;
    if (alpha < 0) alpha = 0;
    if (alpha > 255) alpha = 255;

    /* At angle 0 the quad is exactly [x, x+w*scaleX) x [y, y+h*scaleY),
     * independent of the pivot, so a destination-rectangle test can drop
     * fully clipped sprites before the transform.  Rotated quads keep the
     * original path; the GE scissor handles them. */
    if (angle == 0.0f) {
        float dw = (float)w * scaleX;
        float dh = (float)h * scaleY;
        if ((float)x + dw <= 0.0f || (float)x >= (float)SCR_WIDTH ||
            (float)y + dh <= 0.0f || (float)y >= (float)SCR_HEIGHT)
            return;
    }

    unsigned int tintA = (tint >> 24) & 0xFFu;
    unsigned int outA = ((unsigned int)alpha * tintA + 127u) / 255u;
    unsigned int color = (outA << 24) | (tint & 0x00FFFFFFu);

    /* Unit-scale, unrotated quads are exactly [x, x+w) x [y, y+h): the
     * pivot cancels, and power-of-two padding makes the texel-space UVs
     * identical to the normalized transform's output.  Write them direct. */
    if (angle == 0.0f && scaleX == 1.0f && scaleY == 1.0f) {
        Vert *v = sprite_push(s);
        float u0 = (float)sx, u1 = (float)(sx + w);
        float v0 = (float)sy, v1 = (float)(sy + h);
        if (flipX) { float t = u0; u0 = u1; u1 = t; }
        if (flipY) { float t = v0; v0 = v1; v1 = t; }
        v[0].u = u0; v[0].v = v0;
        v[1].u = u1; v[1].v = v0;
        v[2].u = u1; v[2].v = v1;
        v[3].u = u0; v[3].v = v1;
        v[0].color = color; v[1].color = color;
        v[2].color = color; v[3].color = color;
        v[0].x = (short)x;         v[0].y = (short)y;
        v[1].x = (short)(x + w);   v[1].y = (short)y;
        v[2].x = (short)(x + w);   v[2].y = (short)(y + h);
        v[3].x = (short)x;         v[3].y = (short)(y + h);
        v[0].z = (short)depth; v[1].z = (short)depth;
        v[2].z = (short)depth; v[3].z = (short)depth;
        return;
    }

    /* Scaled but unrotated quads still cancel the pivot geometrically, but
     * keep the generic transform's float expressions so the rounded
     * positions match exactly. */
    if (angle == 0.0f) {
        Vert *v = sprite_push(s);
        float pvx = (s->pivotSet ? (float)s->pivotX : (float)w * 0.5f) * scaleX;
        float pvy = (s->pivotSet ? (float)s->pivotY : (float)h * 0.5f) * scaleY;
        float dw = (float)w * scaleX;
        float dh = (float)h * scaleY;
        float cx = (float)x + pvx;
        float cy = (float)y + pvy;
        float lx0 = -pvx, lx1 = dw - pvx;
        float ly0 = -pvy, ly1 = dh - pvy;
        float u0 = (float)sx, u1 = (float)(sx + w);
        float v0 = (float)sy, v1 = (float)(sy + h);
        if (flipX) { float t = u0; u0 = u1; u1 = t; }
        if (flipY) { float t = v0; v0 = v1; v1 = t; }
        v[0].u = u0; v[0].v = v0;
        v[1].u = u1; v[1].v = v0;
        v[2].u = u1; v[2].v = v1;
        v[3].u = u0; v[3].v = v1;
        v[0].color = color; v[1].color = color;
        v[2].color = color; v[3].color = color;
        v[0].x = (short)lrintf(cx + lx0);
        v[1].x = (short)lrintf(cx + lx1);
        v[2].x = v[1].x;
        v[3].x = v[0].x;
        v[0].y = (short)lrintf(cy + ly0);
        v[1].y = v[0].y;
        v[2].y = (short)lrintf(cy + ly1);
        v[3].y = v[2].y;
        v[0].z = (short)depth; v[1].z = (short)depth;
        v[2].z = (short)depth; v[3].z = (short)depth;
        return;
    }

    float px = s->pivotSet ? (float)s->pivotX : (float)w * 0.5f;
    float py = s->pivotSet ? (float)s->pivotY : (float)h * 0.5f;

    OL_BlitParams p;
    p.x = (float)x;
    p.y = (float)y;
    p.scaleX = scaleX;
    p.scaleY = scaleY;
    p.angle = angle;
    p.pivotX = px;
    p.pivotY = py;
    p.srcX = sx;
    p.srcY = sy;
    p.srcW = w;
    p.srcH = h;
    p.texW = s->realW;
    p.texH = s->realH;
    p.flipX = flipX;
    p.flipY = flipY;

    OL_BlitVertex q[4];
    ol_blit_quad(&p, q);

    /* The fan split (0,1,2) + (0,2,3) reproduced as triangles keeps the same
     * shared diagonal, so edge coverage and blending are unchanged. */
    Vert *v = sprite_push(s);
    for (int i = 0; i < 4; i++) {
        /* transform.c produces normalised UVs; the GE samples in texels. */
        v[i].u = q[i].u * (float)s->realW;
        v[i].v = q[i].v * (float)s->realH;
        v[i].color = color;
        v[i].x = (short)lrintf(q[i].x);
        v[i].y = (short)lrintf(q[i].y);
        v[i].z = (short)depth;
    }
}

/* Batched tile path for map.blit: tiles are axis-aligned and unscaled, so the
 * destination rectangle is x/x+w by y/y+h.  Surfaces are power-of-two padded,
 * which makes the texel-space UVs the exact same values the generic path
 * produces after normalising and multiplying back by realW/realH. */
void gfx_blit_tiles(OL_Surface *s, const OL_TileBlit *tiles, int count,
                    int w, int h, int alpha, unsigned tint)
{
    if (!gu_started || !s || !s->pixels || !tiles || count <= 0)
        return;
    if (w <= 0 || h <= 0)
        return;
    if (alpha < 0) alpha = 0;
    if (alpha > 255) alpha = 255;

    unsigned int tintA = (tint >> 24) & 0xFFu;
    unsigned int outA = ((unsigned int)alpha * tintA + 127u) / 255u;
    unsigned int color = (outA << 24) | (tint & 0x00FFFFFFu);

    for (int i = 0; i < count; i++) {
        Vert *v = sprite_push(s);

        short x = tiles[i].x;
        short y = tiles[i].y;
        float u0 = (float)tiles[i].sx;
        float u1 = (float)(tiles[i].sx + w);
        float v0 = (float)tiles[i].sy;
        float v1 = (float)(tiles[i].sy + h);

        v[0].u = u0; v[0].v = v0;
        v[1].u = u1; v[1].v = v0;
        v[2].u = u1; v[2].v = v1;
        v[3].u = u0; v[3].v = v1;
        v[0].color = color; v[1].color = color;
        v[2].color = color; v[3].color = color;
        v[0].x = x;         v[0].y = y;
        v[1].x = (short)(x + w); v[1].y = y;
        v[2].x = (short)(x + w); v[2].y = (short)(y + h);
        v[3].x = x;         v[3].y = (short)(y + h);
        v[0].z = 0; v[1].z = 0; v[2].z = 0; v[3].z = 0;
    }
}
