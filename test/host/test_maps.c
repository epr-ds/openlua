#include "engine/maps/maps.c"

#include <stdio.h>
#include <string.h>

static int checks;
static int fails;

static void check(int cond, const char *msg)
{
    checks++;
    if (!cond) {
        fails++;
        printf("  FAIL: %s\n", msg);
    }
}

static OL_Surface stub_sheet;
static int blit_count;
static OL_TileBlit last_tiles[128];
static int last_tile_count;

int gfx_screen_width(void)
{
    return 480;
}

int gfx_screen_height(void)
{
    return 272;
}

OL_Surface *image_as_surface(lua_State *L, int idx)
{
    (void)L;
    (void)idx;
    return &stub_sheet;
}

void gfx_blit_tiles(OL_Surface *s, const OL_TileBlit *tiles, int count,
                    int w, int h, int alpha, unsigned tint)
{
    (void)s; (void)w; (void)h; (void)alpha; (void)tint;
    last_tile_count = count;
    for (int i = 0; i < count && i < 128; i++)
        last_tiles[i] = tiles[i];
    blit_count += count;
}

static void expect_tile(int i, int x, int y, int sx, int sy, const char *msg)
{
    check(last_tile_count > i &&
          last_tiles[i].x == x && last_tiles[i].y == y &&
          last_tiles[i].sx == sx && last_tiles[i].sy == sy, msg);
}

static void expect_blits(lua_State *L, int handle, int x, int y,
                         int want, const char *msg)
{
    blit_count = 0;
    lua_settop(L, 0);
    lua_pushinteger(L, handle);
    lua_pushinteger(L, x);
    lua_pushinteger(L, y);
    l_map_blit(L);
    lua_pop(L, 3);
    check(blit_count == want, msg);
}

int main(void)
{
    int data[6] = { 1, 2, 3, 4, 5, 6 };
    OL_Surface sheet;
    memset(&sheet, 0, sizeof(sheet));
    sheet.w = 64;
    sheet.h = 64;

    OLEmap m;
    memset(&m, 0, sizeof(m));
    m.used = 1;
    m.tileset = &sheet;
    m.rows = 2;
    m.cols = 3;
    m.tileW = 16;
    m.tileH = 16;
    m.tcols = 4;
    m.data = data;

    check(olmap_at(&m, 1, 1) == 1, "tile (1,1)");
    check(olmap_at(&m, 3, 2) == 6, "tile (3,2)");
    check(olmap_at(&m, 0, 1) == -1, "tile x below range");
    check(olmap_at(&m, 4, 1) == -1, "tile x above range");
    check(olmap_at(&m, 1, 3) == -1, "tile y above range");

    check(olmap_set(&m, 2, 1, 42) == 0 && olmap_at(&m, 2, 1) == 42,
          "tile set updates data");
    check(olmap_set(&m, 4, 1, 0) == -1, "tile set out of range");
    check(olmap_at(&m, 2, 1) == 42, "failed set leaves data intact");

    int sx = -1, sy = -1;
    check(olmap_tile_rect(&m, 0, &sx, &sy) == 0 && sx == 0 && sy == 0,
          "tile 0 rect");
    check(olmap_tile_rect(&m, 3, &sx, &sy) == 0 && sx == 48 && sy == 0,
          "tile 3 rect");
    check(olmap_tile_rect(&m, 4, &sx, &sy) == 0 && sx == 0 && sy == 16,
          "tile 4 wraps to next row");
    check(olmap_tile_rect(&m, 15, &sx, &sy) == 0 && sx == 48 && sy == 48,
          "tile 15 rect");
    check(olmap_tile_rect(&m, 16, &sx, &sy) == -1,
          "tile beyond sheet rejected");

    g_maps[0] = m;
    check(olmap_get(1) == &g_maps[0], "handle 1 resolves");
    check(olmap_get(0) == NULL, "handle 0 invalid");
    check(olmap_get(MAP_MAX + 1) == NULL, "handle above max invalid");
    memset(&g_maps[0], 0, sizeof(g_maps[0]));  /* geometry slot was borrowed */

    stub_sheet.w = 64;
    stub_sheet.h = 64;
    lua_State *L = luaL_newstate();
    check(L != NULL, "Lua state created");
    if (!L) {
        printf("maps: %d checks, %d failed\n", checks, fails);
        return fails ? 1 : 0;
    }

    lua_settop(L, 0);
    lua_newtable(L);                    /* tileset placeholder          */
    lua_newtable(L);                    /* mapData                      */
    lua_newtable(L);                    /* row 1                        */
    lua_pushinteger(L, 1); lua_rawseti(L, -2, 1);
    lua_pushinteger(L, 2); lua_rawseti(L, -2, 2);
    lua_rawseti(L, -2, 1);              /* mapData[1] = row 1           */
    lua_pushinteger(L, 16);
    lua_pushinteger(L, 16);
    check(l_map_new(L) == 1 && lua_tointeger(L, -1) == 1,
          "map.new creates a handle");
    int tileset_ref = g_maps[0].tileset_ref;
    check(tileset_ref != LUA_NOREF && tileset_ref != LUA_REFNIL,
          "tileset registry ref set");
    lua_rawgeti(L, LUA_REGISTRYINDEX, tileset_ref);
    check(lua_istable(L, -1), "tileset anchored in registry");
    lua_pop(L, 1);

    /* 1x2 map of 16px tiles: exercise the visible-range cull. */
    expect_blits(L, 1, 0, 0, 2, "all tiles on-screen draw");
    expect_tile(0, 0, 0, 16, 0, "first tile position and source");
    expect_tile(1, 16, 0, 32, 0, "second tile position and source");
    expect_blits(L, 1, -100, 0, 0, "fully left of screen draws nothing");
    expect_blits(L, 1, 480, 0, 0, "fully right of screen draws nothing");
    expect_blits(L, 1, 470, 0, 1, "right-edge overlap keeps one tile");
    expect_blits(L, 1, -16, 0, 1, "left edge touching 0 drops first tile");
    expect_tile(0, 0, 0, 32, 0, "clipped run starts at the second tile");
    expect_blits(L, 1, -17, 0, 1, "one-pixel overlap keeps one tile");
    expect_tile(0, -1, 0, 32, 0, "one-pixel overlap keeps its offset");
    expect_blits(L, 1, 0, 272, 0, "fully below screen draws nothing");
    expect_blits(L, 1, 0, 271, 2, "bottom-edge overlap keeps both tiles");
    expect_blits(L, 1, 0, -15, 2, "top-edge overlap keeps both tiles");

    lua_settop(L, 0);
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_rawgeti(L, LUA_REGISTRYINDEX, tileset_ref);
    check(lua_istable(L, -1), "tileset survives Lua GC");
    lua_pop(L, 1);

    lua_settop(L, 0);
    lua_pushinteger(L, 1);
    l_map_free(L);
    check(g_maps[0].used == 0 && g_maps[0].data == NULL &&
          g_maps[0].tileset_ref == LUA_NOREF,
          "map.free releases data and tileset ref");

    lua_settop(L, 0);
    lua_pushcfunction(L, l_map_new);
    lua_newtable(L);                    /* tileset placeholder          */
    lua_newtable(L);                    /* mapData                      */
    lua_newtable(L);                    /* row 1                        */
    lua_pushinteger(L, 1); lua_rawseti(L, -2, 1);
    lua_pushliteral(L, "bad"); lua_rawseti(L, -2, 2);
    lua_rawseti(L, -2, 1);
    lua_pushinteger(L, 16);
    lua_pushinteger(L, 16);
    check(lua_pcall(L, 4, 1, 0) != 0, "non-numeric tile rejected");
    check(g_maps[0].used == 0 && g_maps[0].data == NULL,
          "failed map.new leaves slot free");

    lua_settop(L, 0);
    lua_pushcfunction(L, l_map_new);
    lua_newtable(L);                    /* tileset placeholder          */
    lua_newtable(L);                    /* mapData                      */
    lua_newtable(L);                    /* row 1                        */
    lua_pushinteger(L, 1); lua_rawseti(L, -2, 1);
    lua_pushinteger(L, 2); lua_rawseti(L, -2, 2);
    lua_rawseti(L, -2, 1);
    lua_newtable(L);                    /* short row 2                  */
    lua_pushinteger(L, 3); lua_rawseti(L, -2, 1);
    lua_rawseti(L, -2, 2);
    lua_pushinteger(L, 16);
    lua_pushinteger(L, 16);
    check(lua_pcall(L, 4, 1, 0) != 0, "jagged map row rejected");
    check(g_maps[0].used == 0 && g_maps[0].data == NULL,
          "jagged map leaves slot free");
    lua_close(L);

    printf("maps: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
