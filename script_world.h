#ifndef SCRIPT_WORLD_H
#define SCRIPT_WORLD_H

#include "world.h"
#include "third_party/lua/lua.h"

/* Register the world-definition constructors (Verb, Room, Object,
 * Message, Travel, Start, Reply - see script_world.c) in L, building into w.
 * script_init() calls this, so a world file is loaded like any other
 * script, before the scripts that act on it. */
void script_world_open(lua_State *L, World *w);

#endif /* SCRIPT_WORLD_H */
