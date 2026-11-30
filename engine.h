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

/* Runs once at the end of every turn - movement, forced-room, or any
 * other verb - regardless of what the player did. For roaming NPCs
 * like open-adventure's dwarves, who act on a fixed per-turn cadence
 * independent of the player's own command; not for anything that
 * should only fire on a specific verb/object/room (use ActionHook)
 * or travel rule (use SpecialHook) instead. */
typedef void (*TurnHook)(World *w);
#define MAX_TURN_HOOKS 8
void engine_register_turn_hook(TurnHook fn);

/* Runs one full turn: listen, parse, dispatch, speak result.
 * Returns false when the game should stop (quit, win, death). */
bool engine_turn(World *w);

/* Speaks a room's description (long or short form depending on
 * whether it's been visited) and any non-scenery objects in it. */
void engine_describe_room(World *w, RoomId id);

/* ---- content hooks (one of each; script.c installs them for Lua) ----
 * DescribeHook: before a room is described; true = the content has
 *   described it itself (in the dark, Adventure says only "It is now
 *   pitch dark"), so the engine says nothing more.
 * MoveHook: before a travel rule moves the player from `from` to `to`;
 *   returns where to go instead, or -1 to stay put (having said why).
 * NoExitHook: a way of moving (Verb.motion) with no exit here; true =
 *   the content answered ("There is no way to go that direction"). */
typedef bool   (*DescribeHook)(World *w, RoomId room);
typedef RoomId (*MoveHook)(World *w, RoomId from, RoomId to);
typedef bool   (*NoExitHook)(World *w, VerbId verb);
void engine_set_describe_hook(DescribeHook fn);
void engine_set_move_hook(MoveHook fn);
void engine_set_no_exit_hook(NoExitHook fn);

/* "look": describe the current room in full. */
void engine_look(World *w);

/* "back": move to the previous room by whichever of this room's exits
 * leads there. BACK_FORGOTTEN: there's no previous room to go to (the
 * start, or you've only just arrived by magic). BACK_NO_ROUTE: no exit
 * from here leads there. The content decides which rooms forbid it and
 * what each result sounds like (a script's go_back(), for Adventure). */
typedef enum { BACK_MOVED, BACK_FORGOTTEN, BACK_NO_ROUTE } BackResult;
BackResult engine_go_back(World *w);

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
