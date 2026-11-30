#ifndef SCRIPT_H
#define SCRIPT_H

#include <stdbool.h>
#include "world.h"

/* ---------------------------------------------------------------
 * Game logic, in Lua: the only way a game's logic is written.
 *
 * Why: most puzzles are "when the player does VERB to OBJECT here,
 * check a few things, change some state, say something". In C that
 * puts game content in compiled code and keeps the engine from being
 * authored by anyone but a C programmer. Lua (vendored, third_party/
 * lua) is the standard small language for exactly this; it's plain C,
 * so it builds for the native, web and (future) iOS targets alike, and
 * the scripts are compiled into the binary.
 *
 * What a script can do is a short, deliberate API onto the World -
 * say(), here(), carrying(), carried(), state()/set_state(), move(), travel(),
 * set_takeable()/set_scenery(), flags, room_has()/object_has() (tags),
 * game_over(), rewind(), go_back(),
 * each_turn(fn), special(n, fn) for a travel rule written `special = n`,
 * on(verb, object, fn) to register an action, ask() to ask the player
 * a question and wait for the answer - and nothing else: no file, OS
 * or module access (see script.c for which Lua libraries are opened).
 * Output goes through io_speak() like everything else.
 *
 * Like the rest of the engine this file knows no game: the scripts
 * themselves are content (content_adventure.lua), compiled into the
 * binary as strings (tools/embed_scripts.py) so every build loads them
 * the same way.
 * ------------------------------------------------------------- */

/* Start Lua and load each script in order. The world starts empty and
 * the scripts build it: first the world file (rooms, objects, exits -
 * see script_world.c), then the actions that play on it. A script that
 * fails to load is reported on stderr (file and line) and loading
 * stops there; false means the game can't be played, so don't. */
bool script_init(World *w, const char *const *names, const char *const *sources, int n);

/* Run the action registered for verb+object (or verb + any object), if
 * any. True if a script handled the command. */
bool script_try_action(World *w, VerbId verb, ObjectId obj,
                       const char *verb_word, const char *noun_word);

/* Run the script's global function fn (no arguments) the way actions
 * run, so it may ask() too: how main.c starts a game (new_game, intro,
 * welcome_back). False if no such function. */
bool script_call(World *w, const char *fn);

/* A script asked the player something (ask()) and is waiting: the next
 * line typed or said is its answer, not a command. */
bool script_waiting(void);
void script_answer(World *w, const char *line);

/* Registered actions, for io_suggest(): verb, and object or -1. */
typedef struct { VerbId verb; ObjectId object; } ScriptAction;
const ScriptAction *script_actions(int *count);

#endif /* SCRIPT_H */
