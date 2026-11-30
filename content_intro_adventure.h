#ifndef CONTENT_INTRO_ADVENTURE_H
#define CONTENT_INTRO_ADVENTURE_H

#include "world.h"

/* Spoken welcome, credits and dedication, then how to play. main.c
 * calls this once, before the first room is described. */
void adventure_intro(void);

/* Instead of the introduction when a saved game is picked up. */
void adventure_welcome_back(void);

/* Just the how-to-play part: also what "help" starts with (see
 * hook_help in content_hooks_adventure.c). */
void adventure_instructions(void);

#endif /* CONTENT_INTRO_ADVENTURE_H */
