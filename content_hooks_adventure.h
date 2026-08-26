#ifndef CONTENT_HOOKS_ADVENTURE_H
#define CONTENT_HOOKS_ADVENTURE_H

#include "world.h"

/* Registers the puzzle-specific hooks (plover passage, troll bridge,
 * dwarves, pirate) for the world content_adventure.c just built.
 * Call once, right after world_load_adventure(). */
void register_adventure_hooks(World *w);

#endif /* CONTENT_HOOKS_ADVENTURE_H */
