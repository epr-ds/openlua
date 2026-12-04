/* OpenLua - Lua bindings for `font`, `sfont` and the screen text hooks.
 *
 * Keeps the OneLua-compatible signatures (font-first and text-first
 * screen.print, alignment constants, textwidth/textheight) while the C
 * API lives in font.c, font_atlas.c and font_draw.c.
 */

#include "engine/font/font_internal.h"
#include "engine/font/pgf.h"
#include "engine/gfx/gfx.h"
#include "engine/core/olreg.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

/* OneLua ships a built-in default font: `oneFont.pgf` beside the EBOOT,
 * loaded before the first script runs.  OpenLua follows the same convention
 * so `screen.print`/`draw.print` have a font without an explicit handle.
 *
 * `font_alloc_pgf` decodes the PGF in-process; if that fails it falls back to
 * the sibling `oneFont.png` atlas baked from the font.  Loading is only
 * attempted when the file actually exists, which keeps host tests and
 * non-OneLua apps at a nil default until they call `font.setdefault`. */
static void load_default_font(void)
{
    static const char *pgf = "oneFont.pgf";
    static const char *png = "oneFont.png";

    FILE *f = fopen(pgf, "rb");
    if (f) {
        fclose(f);
        int h = font_alloc_pgf(pgf);
        if (h > 0) {
            font_set_default(h);
            return;
        }
    }

    f = fopen(png, "rb");
    if (f) {
        fclose(f);
        int h = font_alloc_sfont(png);
        if (h > 0)
            font_set_default(h);
    }
}

/* =====================================================================
 * Lua bindings
 *
 * Font API (global table `font`):
 *   font.load(path)                      -> PGF handle (int) or nil
 *   font.load(path, cellW, cellH)       -> fixed-cell PNG handle (legacy)
 *   font.new(path, cellW, cellH)        -> fixed-cell PNG handle
 *   font.setdefault(handle_or_path)     -> select screen.print font
 *   font.setdefault()                   -> current default handle (or nil)
 *   font.nchars(h)                      -> number of glyphs
 *   font.cellw(h) / font.cellh(h)       -> glyph pixel size
 *   font.draw(h, x, y, code, [tint])    -> draw single glyph
 *   font.print(h, x, y, text [, tint])  -> draw string
 *   font.textwidth(h or text, ...)      -> width in px
 *   font.free(h)                        -> release handle
 *
 * Screen hooks (added to global `screen` table):
 *   screen.font([h])                    -> set/get default font
 *   screen.setcolor([ABGR])             -> set/get text tint
 *   screen.print(x, y, text [, h, [tint]])
 *   screen.textwidth(text [, h])        -> measure string
 * ===================================================================*/

static int l_font_new(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    int cw = (int)luaL_checkinteger(L, 2);
    int ch = (int)luaL_checkinteger(L, 3);
    int h  = font_alloc(path, cw, ch);
    if (h <= 0) {
        lua_pushnil(L);
    } else {
        lua_pushinteger(L, h);
    }
    return 1;
}

static int l_font_load(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    int h;
    if (lua_gettop(L) >= 3) {
        /* Backwards-compatible alias for the old fixed-cell loader. */
        int cw = (int)luaL_checkinteger(L, 2);
        int ch = (int)luaL_checkinteger(L, 3);
        h = font_alloc(path, cw, ch);
    } else {
        h = font_alloc_pgf(path);
    }
    if (h <= 0)
        lua_pushnil(L);
    else {
        lua_pushinteger(L, h);
    }
    return 1;
}

static int l_font_setdefault(lua_State *L)
{
    if (lua_isnoneornil(L, 1)) {
        if (g_defaultFont > 0)
            lua_pushinteger(L, g_defaultFont);
        else
            lua_pushnil(L);
        return 1;
    }

    if (lua_isnumber(L, 1)) {
        int h = (int)luaL_checkinteger(L, 1);
        if (h >= 1 && h <= FONT_MAX && g_fonts[h - 1].used)
            font_set_default(h);
        return 0;
    }

    const char *path = luaL_checkstring(L, 1);
    int h = font_alloc_pgf(path);
    if (h > 0)
        font_set_default(h);
    return 0;
}

static int l_font_nchars(lua_State *L)
{
    lua_pushinteger(L, font_nchars((int)luaL_checkinteger(L, 1)));
    return 1;
}

static int l_font_cell(lua_State *L)
{
    int h = (int)luaL_checkinteger(L, 1);
    lua_pushinteger(L, font_cellw(h));
    lua_pushinteger(L, font_cellh(h));
    return 2;
}

static int l_font_draw(lua_State *L)
{
    int h  = (int)luaL_checkinteger(L, 1);
    int x  = (int)luaL_checkinteger(L, 2);
    int y  = (int)luaL_checkinteger(L, 3);
    int c  = (int)luaL_checkinteger(L, 4);
    unsigned int tint = (lua_gettop(L) >= 5)
                         ? (unsigned int)luaL_checkinteger(L, 5)
                         : 0xFFFFFFFFu;
    font_draw_glyph(h, x, y, (char)c, tint);
    return 0;
}

static int l_font_print(lua_State *L)
{
    int h    = (int)luaL_checkinteger(L, 1);
    int x    = (int)luaL_checkinteger(L, 2);
    int y    = (int)luaL_checkinteger(L, 3);
    const char *text = luaL_checkstring(L, 4);
    unsigned int tint = (lua_gettop(L) >= 5)
                         ? (unsigned int)luaL_checkinteger(L, 5)
                         : 0xFFFFFFFFu;
    int endX = font_draw_text(h, x, y, text, tint);
    lua_pushinteger(L, endX);            /* final cursor X (OneLua print returns pos) */
    return 1;
}

static int l_font_textwidth(lua_State *L)
{
    /* one-arg form: font.textwidth(h, text)  /  two-arg: text, h */
    const char *a;
    int h;
    if (lua_isnumber(L, 1)) { h = (int)luaL_checkinteger(L, 1); a = luaL_checkstring(L, 2); }
    else                     { a = luaL_checkstring(L, 1);       h = (int)luaL_checkinteger(L, 2); }
    lua_pushinteger(L, font_textwidth(a, h));
    return 1;
}

static int l_font_free(lua_State *L)
{
    font_free((int)luaL_checkinteger(L, 1));
    return 0;
}

/* ---- OneLua SFONT compatibility table ---- */

static int l_sfont_load(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    int h = font_alloc_sfont(path);
    if (h <= 0)
        lua_pushnil(L);
    else {
        lua_pushinteger(L, h);
    }
    return 1;
}

static int l_sfont_print(lua_State *L)
{
    int h = (int)luaL_checkinteger(L, 1);
    int x = (int)luaL_checkinteger(L, 2);
    int y = (int)luaL_checkinteger(L, 3);
    const char *text = luaL_checkstring(L, 4);
    lua_pushinteger(L, font_draw_text(h, x, y, text, 0xFFFFFFFFu));
    return 1;
}

static int l_sfont_letters(lua_State *L)
{
    lua_pushinteger(L, font_nchars((int)luaL_checkinteger(L, 1)));
    return 1;
}

static int l_sfont_width(lua_State *L)
{
    int h = (int)luaL_checkinteger(L, 1);
    const char *text = luaL_checkstring(L, 2);
    lua_pushinteger(L, font_textwidth(text, h));
    return 1;
}

/* ---- screen table hooks ---- */

static int l_screen_font(lua_State *L)
{
    if (lua_isnoneornil(L, 1)) {
        lua_pushinteger(L, g_defaultFont);
        return 1;                        /* getter */
    }
    int h = (int)luaL_checkinteger(L, 1);
    font_set_default(h);
    return 0;
}

static int l_screen_setcolor(lua_State *L)
{
    if (lua_isnoneornil(L, 1)) {
        lua_pushinteger(L, (lua_Integer)g_defaultTint);
        return 1;
    }
    font_set_tint((unsigned int)luaL_checkinteger(L, 1));
    return 0;
}

/* OneLua alignment / shadow-style constants. */
enum {
    OL_ALIGN_LEFT   = 0,
    OL_ALIGN_CENTER = 1,
    OL_ALIGN_RIGHT  = 2,
    OL_ALIGN_FULL   = 3
};

static int ol_is_font_handle(lua_State *L, int idx)
{
    if (!lua_isnumber(L, idx))
        return 0;
    lua_Number n = lua_tonumber(L, idx);
    int h = (int)n;
    if ((lua_Number)h != n)
        return 0;
    return h >= 1 && h <= FONT_MAX && g_fonts[h - 1].used;
}

/* Draw a (possibly multi-line) string with per-line alignment.  `shadow`
 * selects the PGF shadow-glyph pass instead of the character glyphs.
 * x/y stay float: OneLua computes right/center offsets from the unfloored
 * width and rasterizes the first glyph on that sub-pixel boundary. */
static int print_block_mode(int h, const char *text, float x, float y,
                            unsigned int tint, float scale, int align,
                            int shadow)
{
    int step = (int)((float)font_cellh(h) * scale + 0.5f);
    if (step < 1)
        step = 1;

    char stackbuf[256];
    const char *p = text;
    float lineY = y;
    float endX = x;

    for (;;) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);

        /* Keep the common short-line case allocation-free, but do not
         * truncate long lines: measure/draw the whole line. */
        char *buf = stackbuf;
        if (len >= sizeof(stackbuf)) {
            buf = (char *)malloc(len + 1);
            if (!buf) {
                /* Out of memory: draw the unaligned remainder rather than
                 * dropping text. */
                if (shadow) {
                    font_draw_shadow_text_scaled_f(h, x, lineY, p, tint,
                                                   scale);
                } else {
                    endX = font_draw_text_scaled_f(h, x, lineY, p, tint,
                                                   scale);
                }
                break;
            }
        }
        memcpy(buf, p, len);
        buf[len] = '\0';

        float lx = x;
        if (align == OL_ALIGN_CENTER || align == OL_ALIGN_RIGHT) {
            float w = font_textwidth_scaled_f(buf, h, scale);
            lx -= (align == OL_ALIGN_CENTER) ? w * 0.5f : w;
        }

        if (shadow) {
            font_draw_shadow_text_scaled_f(h, lx, lineY, buf, tint, scale);
        } else {
            float ex = font_draw_text_scaled_f(h, lx, lineY, buf, tint,
                                               scale);
            if (lx == x)
                endX = ex;
        }

        if (buf != stackbuf)
            free(buf);

        if (!nl)
            break;
        p = nl + 1;
        lineY += (float)step;
    }
    return (int)endX;
}

static int print_block(int h, const char *text, int x, int y,
                       unsigned int tint, float scale, int align)
{
    return print_block_mode(h, text, (float)x, (float)y, tint, scale, align,
                            0);
}

static int l_screen_print(lua_State *L)
{
    int top = lua_gettop(L);
    int h = 0, first;
    float x, y;
    const char *text;

    /* OneLua font-first form:
     *   screen.print(font, x, y, text [, size [, color [, shadow [, align]]]])
     * Legacy OpenLua form:
     *   screen.print(x, y, text [, handle [, tint]]) */
    if (top >= 4 && lua_type(L, 1) == LUA_TNUMBER &&
        lua_type(L, 4) == LUA_TSTRING) {
        h = (int)luaL_checkinteger(L, 1);
        x = (float)luaL_checknumber(L, 2);
        y = (float)luaL_checknumber(L, 3);
        text = luaL_checkstring(L, 4);
        first = 5;
    } else {
        x = (float)luaL_checknumber(L, 1);
        y = (float)luaL_checknumber(L, 2);
        text = luaL_checkstring(L, 3);
        first = 4;
    }

    float scale = 1.0f;
    unsigned int tint = g_defaultTint;
    unsigned int shadow = 0;
    int align = OL_ALIGN_LEFT;

    if (h <= 0 && top >= first && ol_is_font_handle(L, first) &&
        top <= first + 1) {
        /* Legacy: handle, optionally followed by a tint. */
        h = (int)luaL_checkinteger(L, first);
        if (top >= first + 1 && lua_isnumber(L, first + 1))
            tint = (unsigned int)luaL_checkinteger(L, first + 1);
    } else {
        if (top >= first && lua_isnumber(L, first))
            scale = (float)lua_tonumber(L, first);
        if (top >= first + 1 && lua_isnumber(L, first + 1))
            tint = (unsigned int)luaL_checkinteger(L, first + 1);
        if (top >= first + 2 && lua_isnumber(L, first + 2))
            shadow = (unsigned int)luaL_checkinteger(L, first + 2);
        if (top >= first + 3 && lua_isnumber(L, first + 3))
            align = (int)luaL_checkinteger(L, first + 3);
    }

    if (h <= 0)
        h = g_defaultFont;
    if (h <= 0)
        return luaL_error(L, "screen.print: no font set (call screen.font(h) or pass a font handle)");
    if (!(scale > 0.0f))
        scale = 1.0f;

    if (shadow != 0) {
        if (font_is_pgf(h)) {
            /* intraFont emits every PGF shadow vertex before the glyph
             * vertices, so overlapping shadows stay behind all text. */
            print_block_mode(h, text, x, y, shadow, scale, align, 1);
        } else {
            /* Legacy atlas fonts keep the offset-copy fallback. */
            int off = (int)(scale + 0.5f);
            if (off < 1)
                off = 1;
            print_block(h, text, (int)x + off, (int)y + off, shadow, scale,
                        align);
        }
    }

    int endX;
    if (font_is_pgf(h))
        endX = print_block_mode(h, text, x, y, tint, scale, align, 0);
    else
        endX = print_block(h, text, (int)x, (int)y, tint, scale, align);
    lua_pushinteger(L, endX);
    return 1;
}

static int l_screen_textwidth(lua_State *L)
{
    int top = lua_gettop(L);
    const char *text;
    int h = g_defaultFont;
    float scale = 1.0f;

    if (lua_type(L, 1) == LUA_TNUMBER && top >= 2 &&
        lua_type(L, 2) == LUA_TSTRING) {
        /* OneLua: screen.textwidth(font, text [, size]) */
        h = (int)luaL_checkinteger(L, 1);
        text = luaL_checkstring(L, 2);
        if (top >= 3 && lua_isnumber(L, 3))
            scale = (float)lua_tonumber(L, 3);
    } else {
        text = luaL_checkstring(L, 1);
        if (top >= 2 && lua_isnumber(L, 2)) {
            if (ol_is_font_handle(L, 2))
                h = (int)luaL_checkinteger(L, 2);   /* legacy text, handle */
            else
                scale = (float)lua_tonumber(L, 2);  /* OneLua text, size */
        }
    }

    lua_pushinteger(L, font_textwidth_scaled(text, h, scale));
    return 1;
}

static int l_screen_textheight(lua_State *L)
{
    int top = lua_gettop(L);
    int h = g_defaultFont;

    if (top >= 2 && lua_type(L, 1) == LUA_TNUMBER && lua_isnumber(L, 2)) {
        /* OneLua: screen.textheight(font, size) - the size is ignored. */
        h = (int)luaL_checkinteger(L, 1);
    } else if (top >= 1 && lua_isnumber(L, 1)) {
        /* screen.textheight(font) or screen.textheight(size); only a real
         * font handle selects the font, a bare size still uses the default. */
        if (ol_is_font_handle(L, 1))
            h = (int)luaL_checkinteger(L, 1);
    }

    /* OneLua returns the same height for every `size`. */
    lua_pushinteger(L, font_textheight(h));
    return 1;
}

static const luaL_Reg font_funcs[] = {
    { "new",          l_font_new },
    { "load",         l_font_load },
    { "setdefault",   l_font_setdefault },
    { "nchars",       l_font_nchars },
    { "cell",         l_font_cell },
    { "draw",         l_font_draw },
    { "print",        l_font_print },
    { "textwidth",    l_font_textwidth },
    { "free",         l_font_free },
    { NULL,           NULL }
};

static const luaL_Reg sfont_funcs[] = {
    { "load",         l_sfont_load },
    { "print",        l_sfont_print },
    { "letters",      l_sfont_letters },
    { "width",        l_sfont_width },
    { NULL,           NULL }
};

static const luaL_Reg screen_font_funcs[] = {
    { "font",         l_screen_font },
    { "setcolor",     l_screen_setcolor },
    { "print",        l_screen_print },
    { "textwidth",    l_screen_textwidth },
    { "textheight",   l_screen_textheight },
    { NULL,           NULL }
};

void font_api_register(lua_State *L)
{
    /* ---- font table ---- */
    lua_newtable(L);
    ol_setfuncs(L, font_funcs);
    lua_setglobal(L, "font");

    /* ---- OneLua SFONT compatibility table ---- */
    lua_newtable(L);
    ol_setfuncs(L, sfont_funcs);
    lua_setglobal(L, "sfont");

    /* OneLua-style built-in default: oneFont.pgf beside the EBOOT. */
    load_default_font();

    /* ---- hooks onto existing `screen` table ---- */
    lua_getglobal(L, "screen");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;                           /* screen table not created yet */
    }
    ol_setfuncs(L, screen_font_funcs);
    lua_pop(L, 1);

    /* OneLua alignment constants (used as the last screen.print argument). */
    lua_pushinteger(L, OL_ALIGN_LEFT);   lua_setglobal(L, "__ALEFT");
    lua_pushinteger(L, OL_ALIGN_CENTER); lua_setglobal(L, "__ACENTER");
    lua_pushinteger(L, OL_ALIGN_RIGHT);  lua_setglobal(L, "__ARIGHT");
    lua_pushinteger(L, OL_ALIGN_FULL);   lua_setglobal(L, "__AFULL");

    /* OneLua shadow-style constants.  OpenLua treats the shadow argument
     * as a color, so these remain available for scripts that reference
     * them but have no geometric meaning here. */
    lua_pushinteger(L, 0); lua_setglobal(L, "__SLEFT");
    lua_pushinteger(L, 1); lua_setglobal(L, "__SRIGHT");
    lua_pushinteger(L, 2); lua_setglobal(L, "__STHROUGH");
    lua_pushinteger(L, 3); lua_setglobal(L, "__SSEESAW");
}
