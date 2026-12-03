/* OpenLua - font system (public API)
 *
 * `font.load(path)` / `font.setdefault(path)` load a PSP PGF font with the
 * built-in software decoder. `font.new(path, cellW, cellH)` loads the
 * fixed-cell PNG extension; `sfont.load(path)` loads classic variable-width
 * SFonts.
 *
 * Fonts are handled by numeric (1-based) font handles, OneLua-style:
 *
 *   local f = font.load("flash0:/font/ltn0.pgf")   -- PGF handle
 *   font.setdefault(f)                              -- screen.print uses f
 *   local g = font.new("assets/font.png", 8, 16)    -- fixed-cell PNG
 *   screen.print(10, 20, "Hello PSP", g)            -- or pass a handle
 *   font.textwidth(f, "Hello")                      -- measure string width
 */

#ifndef OL_FONT_H
#define OL_FONT_H

#include <lua.h>
#include <lauxlib.h>
#include "engine/gfx/gfx.h"

/* ---- C API (used from engine code and the Lua bindings) ---- */

/** Load a PNG spritesheet font. cellW x cellH = pixel size of each glyph.
 *  Returns a 1-based font handle, or 0 on error.
 *  The sheet is repacked into a <=512px texture atlas and uploaded lazily
 *  on first draw. */
int font_alloc(const char *path, int cellW, int cellH);

/** Load a PSP PGF font with the in-process software decoder. Printable ASCII
 *  is rasterized once into a <=512px RGBA atlas. Returns a 1-based handle, or
 *  0 on error (callers may fall back to a sibling PNG atlas). */
int font_alloc_pgf(const char *path);

/** Load a OneLua-style SFONT image without explicit cell dimensions.
 *  Classic SFonts use magenta separators on the top row and start at '!';
 *  fixed-grid sheets with 95 cells are accepted as a compatibility fallback.
 *  Returns a 1-based handle, or 0 on error. */
int font_alloc_sfont(const char *path);

/** Number of glyphs in the font (0 = invalid handle). */
int font_nchars(int h);

/** Glyph cell width/height in pixels. */
int font_cellw(int h);
int font_cellh(int h);

/** Text height for `screen.textheight(font)` (the value OneLua's loader
 *  computes, independent of the requested text size and of the visible ink). */
int font_textheight(int h);

/** Draw one glyph (ASCII 0x20..0x7E) at scene coords (dx,dy).
 *  tint = ABGR color to modulate glyph pixels (0xFFFFFFFF = no tint). */
void font_draw_glyph(int h, int dx, int dy, char c, unsigned int tint);

/** Same as font_draw_glyph, but scales the glyph by `scale` around its
 *  top-left corner (OneLua `screen.print` size argument). scale <= 0 is
 *  treated as 1. */
void font_draw_glyph_scaled(int h, int dx, int dy, char c, unsigned int tint,
                            float scale);

/** Draw a string starting at (x0,y0); advances cursor per glyph.
 *  Handles '\n' (wrap to x0, y += cellH) and '\t' (indent 4 cells).
 *  tint = ABGR color or 0xFFFFFFFF for no tint.
 *  Returns the final X cursor position. */
int font_draw_text(int h, int x0, int y0, const char *text, unsigned int tint);

/** Scaled variant of font_draw_text (advances and line height follow
 *  `scale`). Returns the final X cursor position. */
int font_draw_text_scaled(int h, int x0, int y0, const char *text,
                          unsigned int tint, float scale);

/** Float-origin variant of font_draw_text_scaled.  PGF fonts keep the
 *  sub-pixel origin (OneLua alignment uses the unfloored width); atlas
 *  fonts truncate to the legacy integer behaviour. */
float font_draw_text_scaled_f(int h, float x0, float y0, const char *text,
                              unsigned int tint, float scale);

/** 1 when the handle is a PGF font with baked shadow glyphs. */
int font_is_pgf(int h);

/** Draw the PGF font's baked shadow glyphs for a string.  Only PGF handles
 *  produce output; call before font_draw_text_scaled so all shadows stay
 *  behind the characters.  Non-PGF callers use the legacy offset copy. */
void font_draw_shadow_text_scaled(int h, int x0, int y0, const char *text,
                                  unsigned int tint, float scale);

/** Float-origin variant of font_draw_shadow_text_scaled. */
void font_draw_shadow_text_scaled_f(int h, float x0, float y0,
                                    const char *text, unsigned int tint,
                                    float scale);

/** Pixel width of a string (each cell advances by cellW). */
int font_textwidth(const char *text, int h);

/** Scaled variant of font_textwidth. */
int font_textwidth_scaled(const char *text, int h, float scale);

/** Unfloored scaled width.  PGF fonts return the exact float advance;
 *  atlas fonts keep the legacy truncated integer width. */
float font_textwidth_scaled_f(const char *text, int h, float scale);

/** Release a font handle and free its VRAM sheet. */
void font_free(int h);

/** Current default font + tint for screen.print (OneLua screen.font style). */
void font_set_default(int h);
int  font_default(void);
void font_set_tint(unsigned int abgr);
unsigned int font_tint(void);

/* ---- Lua bindings ---- */

/** Registers the `font` and `sfont` global tables and hooks `screen.print` /
 *  `screen.font` / `screen.textwidth` onto the existing `screen` table.
 *  Call after the `screen` table has been created in core init. */
void font_api_register(lua_State *L);

#endif /* OL_FONT_H */
