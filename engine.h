#ifndef ENGINE_H
#define ENGINE_H

#include "world.h"

/* ---------------------------------------------------------------
 * Special-case puzzle hooks. Most Adventure puzzles are NOT one
 * of these — "take lamp" or "go north" are handled generically
 * by the engine using world data alone. Hooks exist for the
 * handful of puzzles that need real code: the dwarves' attacks,
 * "plugh" teleporting you between two specific rooms, the grate
 * needing a key, etc.
 *
 * A hook returns true if it fully handled the command (engine
 * does nothing further) or false to let generic handling proceed.
 * verb/object/room of -1 in the registration means "any".
 * ------------------------------------------------------------- */
typedef bool (*ActionHook)(World *w, VerbId verb, ObjectId obj);

#define MAX_HOOKS 64

typedef struct {
    VerbId     verb;    /* -1 = any verb */
    ObjectId   object;  /* -1 = any object */
    RoomId     room;    /* -1 = any room (checked against w->current_room) */
    ActionHook fn;
} HookEntry;

void engine_init(World *w);
void engine_register_hook(VerbId verb, ObjectId object, RoomId room, ActionHook fn);

/* Dispatch for ACTION_SPECIAL exits (see world.h): open-adventure
 * travel rules that branch into hand-written movement logic (the
 * plover passage, the mirror room, ...) rather than a plain goto or
 * speak. `code` is the special's numeric id, ported as-is from the
 * YAML. Register a handler per code; an unhandled code just speaks
 * a generic fallback rather than doing nothing silently. */
typedef bool (*SpecialHook)(World *w, int code);
#define MAX_SPECIALS 16
void engine_register_special(int code, SpecialHook fn);

/* A turn, as open-adventure's main loop has it: the player's command
 * is read; turn hooks run (each command - a lamp burning down); the
 * command is carried out; and if it was a move - any way of moving,
 * even into a wall, or an action that says it moved (engine_moved) -
 * the move hooks run (roaming dwarves act only when you move), then
 * the room is described, then any forced rooms are passed through.
 * Hooks that shouldn't fire on every turn belong in ActionHook or
 * SpecialHook instead. Content's own hooks run first, a script's
 * after them (engine_set_script_hooks). */
typedef void (*TurnHook)(World *w);
#define MAX_TURN_HOOKS 8
void engine_register_turn_hook(TurnHook fn);
void engine_register_move_hook(TurnHook fn);
/* A script's hooks: per command and per move as above, and `prompt`,
 * just before the player is asked for a command (not for an answer) -
 * where the original offers its hints. */
void engine_set_script_hooks(TurnHook turn, TurnHook move, TurnHook prompt);

/* Called during a command: it counts as a move (dwarves act, the room
 * is described again); or just describe the room again afterwards
 * (open-adventure's GO_MOVE and GO_TOP); or drop this command - a
 * turn hook that has changed everything (the cave closing). */
void engine_moved(void);
/* The command lacked its object ("Get what?"): a thing's name alone, as
 * the next command, completes it. */
void engine_expect_object(VerbId verb);
void engine_redescribe(void);
void engine_cancel_command(void);

/* The dice (open-adventure's LCG, so its seeded tests replay): 0 ..
 * range-1, and setting the seed. */
int  engine_random(World *w, int range);
void engine_seed(World *w, long seed);

/* Runs one full turn: listen, parse, dispatch, speak result.
 * Returns false when the game should stop (quit, win, death). */
bool engine_turn(World *w);

/* Speaks a room's description (long or short form depending on
 * whether it's been visited) and any non-scenery objects in it. */
void engine_describe_room(World *w, RoomId id);

/* ---- content hooks (one of each; script.c installs them for Lua) ----
 * DescribeHook: stage 0, before a room is described - true = the
 *   content has described it itself (in the dark, Adventure says only
 *   "It is now pitch dark"), so the engine says nothing more; stage 1,
 *   after the room's own text, before what's in it.
 * MoveHook: before a travel rule moves the player from `from` to `to`;
 *   returns where to go instead, or -1 to stay put (having said why).
 * NoExitHook: a way of moving (Verb.motion) with no exit here; true =
 *   the content answered ("There is no way to go that direction"). */
typedef bool   (*DescribeHook)(World *w, RoomId room, int stage);
typedef RoomId (*MoveHook)(World *w, RoomId from, RoomId to);
typedef bool   (*NoExitHook)(World *w, VerbId verb);
/* RewordHook: a command the parser can't read (no verb); true = it
 * wrote the command meant into out ("water plant" -> "pour water"). */
typedef bool   (*RewordHook)(World *w, const char *word1, const char *word2,
                             char *out, size_t cap);
void engine_set_reword_hook(RewordHook fn);
/* ObjectTextHook: an object's line as a room description says it; true
 * = the content wrote it as it sounds here into out (Adventure's things
 * lie on the floor indoors, the ground outside). */
typedef bool   (*ObjectTextHook)(World *w, ObjectId obj, const char *text, char *out, size_t cap);
void engine_set_object_text_hook(ObjectTextHook fn);

/* The words of the command being carried out, for scripts (script.c). */
void script_set_command(const char *verb_word, const char *noun_word);
void engine_set_describe_hook(DescribeHook fn);
void engine_set_move_hook(MoveHook fn);
void engine_set_no_exit_hook(NoExitHook fn);

/* "look": describe the current room in full. */
void engine_look(World *w);

/* "back": move to the previous room by whichever of this room's exits
 * leads there (see engine.c). BACK_FORGOTTEN: you're already there.
 * BACK_NO_ROUTE: no exit from here leads there (or there's no previous
 * room yet). BACK_REFUSED: the content said this room forbids it. What
 * each sounds like is the content's (a script's go_back(), for
 * Adventure). Any of them counts as a move. */
typedef enum { BACK_MOVED, BACK_FORGOTTEN, BACK_NO_ROUTE, BACK_REFUSED } BackResult;
BackResult engine_go_back(World *w, bool refuse);

/* ---- saving a game in progress (save.c) ----
 * engine_save() writes the parts of the World that change in play as
 * short text; engine_restore() reads it back, or returns false and
 * leaves the World untouched if it doesn't fit this content. State a
 * content module keeps outside the World (static arrays in a hook
 * file) is registered once so it travels with the save. Lua scripts
 * should keep anything that must survive in object states and flags. */
void engine_register_saved(const char *name, void *data, size_t size);
bool engine_save(const World *w, char *buf, size_t cap);
bool engine_restore(World *w, const char *text);

/* Put the World back as it was at the start of this turn (the latest
 * autosave, kept in memory) - "restore in place" after a death. False
 * if there's nothing to go back to. */
bool engine_rewind(World *w);

#endif /* ENGINE_H */
