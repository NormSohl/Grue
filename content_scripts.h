#ifndef CONTENT_SCRIPTS_H
#define CONTENT_SCRIPTS_H

/* The game's Lua scripts, compiled in by tools/embed_scripts.py (see
 * the Makefile's SCRIPTS). Loaded in order by script_init(): the
 * generated names first, then the hand-written actions. */
extern const char *const content_script_names[];
extern const char *const content_scripts[];
extern const int content_script_count;

#endif /* CONTENT_SCRIPTS_H */
