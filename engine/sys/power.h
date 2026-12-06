#ifndef OL_POWER_H
#define OL_POWER_H

#include <lua.h>

/* Request the build's default CPU/bus clock at boot.  Compile with
 * OPENLUA_DEFAULT_CPU_MHZ=0 to leave the firmware/CFW clock untouched. */
void power_set_default_clock(void);

void power_api_register(lua_State *L);

#endif
