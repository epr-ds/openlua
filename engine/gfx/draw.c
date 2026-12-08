/* OpenLua - 2D primitive drawing (lines, rects, circles) via PSP GE.
 *
 * All primitives use GU_DIRECT with flat shading for speed.
 */

#include "draw.h"
#include "gfx.h"
#include "gfx_internal.h"
#include "../core/olreg.h"
#include "../font/font.h"

#include <lauxlib.h>
#include <lualib.h>
#include <math.h>

typedef struct VertC {
    unsigned int color;
    short x, y, z;
} VertC;

static int v_begin(size_t bytes)
{
    if (!gfx_raw_begin(bytes))
        return 0;
    sceGuDisable(GU_TEXTURE_2D);
    return 1;
}

static VertC *alloc_verts(int n)
{
    return (VertC *)sceGuGetMemory(sizeof(VertC) * (size_t)n);
}

static void set_vert(VertC *v, int x, int y, unsigned int color)
{
    /* Preserve the caller's alpha so translucent fills/rects blend over the
     * scene (e.g. OneLua's `color.new(0, 0, 0, 140)` menu dimmer).  A value
     * with no alpha byte but a non-zero RGB component is an old-style opaque
     * color; a fully zero word stays fully transparent. */
    if ((color & 0xFF000000u) == 0 && (color & 0x00FFFFFFu) != 0)
        color |= 0xFF000000u;
    v->color = color;
    v->x = (short)x;
    v->y = (short)y;
    v->z = 0;
}

void ol_draw_line(int x1, int y1, int x2, int y2, unsigned int color)
{
    if (!v_begin(256))
        return;
    VertC *v = alloc_verts(2);
    if (!v)
        return;
    set_vert(&v[0], x1, y1, color);
    set_vert(&v[1], x2, y2, color);
    sceGuDrawArray(GU_LINES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, v);
}

void ol_draw_rect(int x, int y, int w, int h, unsigned int color)
{
    if (w <= 0 || h <= 0)
        return;
    if (!v_begin(256))
        return;
    VertC *v = alloc_verts(5);
    if (!v)
        return;
    set_vert(&v[0], x, y, color);
    set_vert(&v[1], x + w, y, color);
    set_vert(&v[2], x + w, y + h, color);
    set_vert(&v[3], x, y + h, color);
    set_vert(&v[4], x, y, color);
    sceGuDrawArray(GU_LINE_STRIP, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 5, 0, v);
}

void ol_fill_rect(int x, int y, int w, int h, unsigned int color)
{
    if (w <= 0 || h <= 0)
        return;
    /* Coalesced with neighbouring rects into one untextured triangle list;
     * gfx.c records any pending sprite run first, so this remains blend-
     * ordered with the surrounding textured draws. */
    gfx_prim_rect(x, y, w, h, color);
}

static void draw_circle_impl(int x, int y, int radius, unsigned int color,
                             int sections, int filled)
{
    if (radius <= 0 || sections < 3)
        return;
    /* Filled circles need the centre plus `sections + 1` arc vertices
     * (the closing vertex duplicates angle 0); outlines need one less. */
    int verts = filled ? sections + 2 : sections + 1;
    if (!v_begin(sizeof(VertC) * (size_t)verts + 256u))
        return;
    VertC *v = alloc_verts(verts);
    if (!v)
        return;
    int i;
    if (filled) {
        set_vert(&v[0], x, y, color);
        for (i = 0; i <= sections; i++) {
            float a = 2.0f * 3.14159265f * (float)i / (float)sections;
            set_vert(&v[i + 1], x + (int)(cosf(a) * radius),
                     y + (int)(sinf(a) * radius), color);
        }
        sceGuDrawArray(GU_TRIANGLE_FAN, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D,
                       sections + 2, 0, v);
    } else {
        for (i = 0; i <= sections; i++) {
            float a = 2.0f * 3.14159265f * (float)i / (float)sections;
            set_vert(&v[i], x + (int)(cosf(a) * radius),
                     y + (int)(sinf(a) * radius), color);
        }
        sceGuDrawArray(GU_LINE_STRIP, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D,
                       sections + 1, 0, v);
    }
}

void ol_draw_circle(int x, int y, int radius, unsigned int color, int sections)
{
    draw_circle_impl(x, y, radius, color, sections, 0);
}

void ol_fill_circle(int x, int y, int radius, unsigned int color, int sections)
{
    draw_circle_impl(x, y, radius, color, sections, 1);
}

/* Four-corner gradient quad (OneLua `draw.gradrect`). Colors are ABGR and
 * keep their alpha so an all-transparent call draws nothing. */
void ol_grad_rect(int x, int y, int w, int h,
                  unsigned int tl, unsigned int tr,
                  unsigned int br, unsigned int bl)
{
    if (w <= 0 || h <= 0)
        return;

    /* Treat an RGB value with a zero alpha byte as opaque, but leave a fully
     * transparent black (0) transparent. */
    if ((tl & 0xFF000000u) == 0 && (tl & 0x00FFFFFFu)) tl |= 0xFF000000u;
    if ((tr & 0xFF000000u) == 0 && (tr & 0x00FFFFFFu)) tr |= 0xFF000000u;
    if ((br & 0xFF000000u) == 0 && (br & 0x00FFFFFFu)) br |= 0xFF000000u;
    if ((bl & 0xFF000000u) == 0 && (bl & 0x00FFFFFFu)) bl |= 0xFF000000u;

    if (((tl | tr | br | bl) & 0xFF000000u) == 0)
        return; /* fully transparent */

    if (!gfx_raw_begin(256))
        return;

    sceGuDisable(GU_TEXTURE_2D);

    VertC *v = alloc_verts(4);
    if (!v)
        return;
    v[0].color = tl; v[0].x = (short)x;         v[0].y = (short)y;         v[0].z = 0;
    v[1].color = tr; v[1].x = (short)(x + w);   v[1].y = (short)y;         v[1].z = 0;
    v[2].color = br; v[2].x = (short)(x + w);   v[2].y = (short)(y + h);   v[2].z = 0;
    v[3].color = bl; v[3].x = (short)x;         v[3].y = (short)(y + h);   v[3].z = 0;

    sceGuDrawArray(GU_TRIANGLE_FAN,
                   GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 4, 0, v);
}

/* Forward declarations for luaL_Reg array */
static int l_line(lua_State *L);
static int l_rect(lua_State *L);
static int l_fillrect(lua_State *L);
static int l_fillrects(lua_State *L);
static int l_circle(lua_State *L);
static int l_gradrect(lua_State *L);
static int l_print(lua_State *L);

static int l_line(lua_State *L)
{
    ol_draw_line((int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2),
                 (int)luaL_checkinteger(L, 3), (int)luaL_checkinteger(L, 4),
                 (unsigned int)luaL_checkinteger(L, 5));
    return 0;
}

static int l_rect(lua_State *L)
{
    ol_draw_rect((int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2),
                 (int)luaL_checkinteger(L, 3), (int)luaL_checkinteger(L, 4),
                 (unsigned int)luaL_checkinteger(L, 5));
    return 0;
}

static int l_fillrect(lua_State *L)
{
    ol_fill_rect((int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2),
                 (int)luaL_checkinteger(L, 3), (int)luaL_checkinteger(L, 4),
                 (unsigned int)luaL_checkinteger(L, 5));
    return 0;
}

/* draw.fillrects(rects [, count]) - batch N flat rects in one Lua call.
 * `rects` is a flat array of x, y, w, h, colour (5 entries per rect) and
 * `count` limits how many to draw when the table is reused as a scratch
 * buffer. Filling the same triangle run as draw.fillrect keeps draw order
 * and blending identical; only the per-call Lua/C boundary cost vanishes.
 * A radar or scanline disc with a few hundred 1px strips drops from one
 * interpreted call per strip to one table walk in C. */
static int l_fillrects(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);

    lua_Integer rects = (lua_Integer)lua_objlen(L, 1) / 5;
    if (!lua_isnoneornil(L, 2)) {
        lua_Integer count = luaL_checkinteger(L, 2);
        if (count >= 0 && count < rects)
            rects = count;
    }

    for (lua_Integer i = 0; i < rects; i++) {
        int base = (int)(i * 5) + 1;
        lua_rawgeti(L, 1, base);
        lua_rawgeti(L, 1, base + 1);
        lua_rawgeti(L, 1, base + 2);
        lua_rawgeti(L, 1, base + 3);
        lua_rawgeti(L, 1, base + 4);
        int x = (int)lua_tointeger(L, -5);
        int y = (int)lua_tointeger(L, -4);
        int w = (int)lua_tointeger(L, -3);
        int h = (int)lua_tointeger(L, -2);
        unsigned int color = (unsigned int)lua_tointeger(L, -1);
        lua_pop(L, 5);
        ol_fill_rect(x, y, w, h, color);
    }
    return 0;
}

static int l_circle(lua_State *L)
{
    ol_draw_circle((int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2),
                   (int)luaL_checkinteger(L, 3),
                   (unsigned int)luaL_checkinteger(L, 4),
                   luaL_optinteger(L, 5, 30));
    return 0;
}

static int l_gradrect(lua_State *L)
{
    int x = (int)luaL_checkinteger(L, 1);
    int y = (int)luaL_checkinteger(L, 2);
    int w = (int)luaL_checkinteger(L, 3);
    int h = (int)luaL_checkinteger(L, 4);
    unsigned int tl = (unsigned int)luaL_checkinteger(L, 5);
    unsigned int tr = (unsigned int)luaL_optinteger(L, 6, (lua_Integer)tl);
    unsigned int br = (unsigned int)luaL_optinteger(L, 7, (lua_Integer)tr);
    unsigned int bl = (unsigned int)luaL_optinteger(L, 8, (lua_Integer)tl);
    ol_grad_rect(x, y, w, h, tl, tr, br, bl);
    return 0;
}

/* OneLua `draw.print(x, y, text [, color])` draws with the current default
 * font at 1.0 scale. Returns the final X cursor. */
static int l_print(lua_State *L)
{
    int x = (int)luaL_checkinteger(L, 1);
    int y = (int)luaL_checkinteger(L, 2);
    const char *text = luaL_checkstring(L, 3);
    unsigned int color = 0xFFFFFFFFu;
    if (!lua_isnoneornil(L, 4))
        color = (unsigned int)luaL_checkinteger(L, 4);
    lua_pushinteger(L, font_draw_text_scaled(font_default(), x, y, text,
                                             color, 1.0f));
    return 1;
}

static const luaL_Reg draw_funcs[] = {
    { "line",     l_line },
    { "rect",     l_rect },
    { "fillrect", l_fillrect },
    { "fillrects", l_fillrects },
    { "gradrect", l_gradrect },
    { "circle",   l_circle },
    { "print",    l_print },
    { NULL, NULL }
};

void draw_api_register(lua_State *L) {
    lua_newtable(L);
    ol_setfuncs(L, draw_funcs);
    lua_setglobal(L, "draw");
}
