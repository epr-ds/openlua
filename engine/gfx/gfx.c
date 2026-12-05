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

static void sprite_flush(void);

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

/* Finish the pending display list and wait for the GE to drain.  Draws are
 * appended to one list per frame; only frame boundaries, raw GE users and
 * texture teardown need this sync. */
static void finish_list(void)
{
    if (!list_open)
        return;
    sceGuFinish();
    sceGuSync(0, 0);
    list_open = 0;
    list_used = 0;
    queued_draws = 0;
    text_tex = NULL;
    sprite_pipeline = 0;
    sprite_tex = NULL;
}

void gfx_flush(void)
{
    sprite_flush();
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
        sceGuTexMode(GU_PSM_8888, 0, 0, 0);
        sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
        sceGuTexFilter(GU_NEAREST, GU_NEAREST);
        sceGuTexWrap(GU_CLAMP, GU_CLAMP);
        sceGuTexScale(1.0f, 1.0f);
        sceGuEnable(GU_BLEND);
        sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
        sprite_pipeline = 1;
        text_tex = NULL;
        sprite_tex = NULL;
    }
    if (sprite_tex != s) {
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
    if (!list_reserve(bytes))
        return 0;
    queued_draws++;
    text_tex = NULL;
    sprite_pipeline = 0;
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

    /* Reserve before testing text_tex: a dirty texture writeback or a full
     * list drains the queued draws, and that invalidates the cached state. */
    if (!list_reserve(GFX_TEXT_STATE_BYTES + vertex_bytes + GFX_TEXT_SLACK))
        return 0;
    if (text_tex == s)
        return 1;

    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexScale(1.0f, 1.0f);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuTexImage(0, s->realW, s->realH, s->realW, s->pixels);
    text_tex = s;
    sprite_pipeline = 0;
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
    sprite_flush();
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
    finish_list();
    sceGuSwapBuffers();
    sceDisplayWaitVblankStart();
    if (!list_reserve(256))
        return;
    sceGuClearColor(clear_color);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);
}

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
    finish_list();
    free(s->pixels);
    free(s);
}

void gfx_surface_fill(OL_Surface *s, unsigned int color)
{
    int n = s->realW * s->realH;
    note_pixels_written();
    for (int i = 0; i < n; i++)
        s->pixels[i] = color;
}

unsigned int gfx_surface_pixel_get(OL_Surface *s, int x, int y)
{
    if (x < 0 || y < 0 || x >= s->w || y >= s->h)
        return 0;
    return s->pixels[y * s->realW + x];
}

void gfx_surface_pixel_set(OL_Surface *s, int x, int y, unsigned int c)
{
    if (x < 0 || y < 0 || x >= s->w || y >= s->h)
        return;
    note_pixels_written();
    s->pixels[y * s->realW + x] = c;
}

void gfx_surface_hflip(OL_Surface *s)
{
    note_pixels_written();
    for (int y = 0; y < s->h; y++) {
        for (int x = 0; x < s->w / 2; x++) {
            unsigned int *a = &s->pixels[y * s->realW + x];
            unsigned int *b = &s->pixels[y * s->realW + (s->w - 1 - x)];
            unsigned int t = *a;
            *a = *b; *b = t;
        }
    }
}

void gfx_surface_vflip(OL_Surface *s)
{
    note_pixels_written();
    for (int y = 0; y < s->h / 2; y++) {
        unsigned int *a = &s->pixels[y * s->realW];
        unsigned int *b = &s->pixels[(s->h - 1 - y) * s->realW];
        for (int x = 0; x < s->w; x++) {
            unsigned int t = a[x];
            a[x] = b[x];
            b[x] = t;
        }
    }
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
