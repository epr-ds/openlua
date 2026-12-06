/* OpenLua - OneLua power management module
 *
 * The documented OneLua calls map to the public PSPSDK power API:
 *
 *   power.plugged()  scePowerIsPowerOnline()
 *   power.suspend()  scePowerRequestSuspend()
 *   power.lock()     scePowerLock(0)
 *   power.unlock()   scePowerUnlock(0)
 *   power.tick()     scePowerTick(PSP_POWER_TICK_ALL)
 *   power.off()      scePowerRequestStandby()
 *
 * PSPSDK has no user-mode software power-off call.  power.off() therefore
 * requests standby, the closest safe public operation; a true shutdown still
 * needs the PSP's hardware power switch.  The suspend/standby requests are
 * deliberately absent from the PPSSPP demo; host builds use no-op stubs.
 *
 * OpenLua also requests a deterministic boot clock.  Firmware defaults to
 * 222/111 MHz; the post-3.50 official maximum is 333/166, which is what this
 * engine uses unless OPENLUA_DEFAULT_CPU_MHZ overrides it.  Setting the macro
 * to 0 leaves the firmware/CFW GAME clock untouched.
 */

#include "engine/sys/power.h"
#include "engine/core/olreg.h"

#include <lauxlib.h>

#ifndef OPENLUA_DEFAULT_CPU_MHZ
#define OPENLUA_DEFAULT_CPU_MHZ 333
#endif

#if defined(__PSP__)
#include <psppower.h>
#else
/* Host mocks.  They only model a powered, unlocked console so the Lua module
 * can be registered and its safe calls exercised without a PSP. */
#define PSP_POWER_TICK_ALL 0

static int scePowerIsPowerOnline(void) { return 1; }
static int scePowerLock(int unknown)   { (void)unknown; return 0; }
static int scePowerUnlock(int unknown) { (void)unknown; return 0; }
static int scePowerTick(int type)      { (void)type; return 0; }
static int scePowerRequestSuspend(void) { return 0; }
static int scePowerRequestStandby(void) { return 0; }
#endif

void power_set_default_clock(void)
{
#if defined(__PSP__)
    int cpu = OPENLUA_DEFAULT_CPU_MHZ;
    int bus;

    if (cpu <= 0)
        return;                 /* 0 = respect the firmware/CFW clock */
    if (cpu > 333)
        cpu = 333;
    bus = cpu / 2;
    if (bus < 1)
        bus = 1;
    (void)scePowerSetClockFrequency(cpu, cpu, bus);
#endif
}

static int l_plugged(lua_State *L)
{
    lua_pushboolean(L, scePowerIsPowerOnline() > 0);
    return 1;
}

static int l_suspend(lua_State *L)
{
    (void)L;
    (void)scePowerRequestSuspend();
    return 0;
}

static int l_lock(lua_State *L)
{
    lua_pushboolean(L, scePowerLock(0) == 0);
    return 1;
}

static int l_unlock(lua_State *L)
{
    lua_pushboolean(L, scePowerUnlock(0) == 0);
    return 1;
}

static int l_tick(lua_State *L)
{
    (void)L;
    (void)scePowerTick(PSP_POWER_TICK_ALL);
    return 0;
}

static int l_off(lua_State *L)
{
    (void)L;
    (void)scePowerRequestStandby();
    return 0;
}

static const luaL_Reg power_funcs[] = {
    { "plugged", l_plugged },
    { "suspend", l_suspend },
    { "lock",    l_lock    },
    { "unlock",  l_unlock  },
    { "tick",    l_tick    },
    { "off",     l_off     },
    { NULL, NULL }
};

void power_api_register(lua_State *L)
{
    lua_newtable(L);
    ol_setfuncs(L, power_funcs);
    lua_setglobal(L, "power");
}
