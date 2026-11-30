#ifndef ENGINE_H
#define ENGINE_H

#include "world.h"

/* ---------------------------------------------------------------
 * The engine plays any game whose world is data and whose logic is a
 * Lua script. It does everything generic itself - parsing, moving by
 * the world's travel rules, take/drop/look/inventory, describing
 * rooms, the dice, saving - and hands the rest to the script through
 * the hooks below. Each hook is a single slot, installed by script.c
 * (which turns it into a call into Lua); with none installed the
 * engine just does the generic thing. There is no C content: a game
 * is its scripts, compiled into the binary.
 *
 * Actions ("unlock grate") aren't a hook here: the engine asks the
 * script directly (script_try_action) before its own handling.
 * ------------------------------------------------------------- */

void engine_init(World *w);

/* ACTION_SPECIAL exits (see world.h): a travel rule written
 * `special = n` that branches into movement too particular for the
 * exit conditions (Adventure's plover passage and troll bridge). The
 * hook gets the rule's code; false (or no hook) says "Nothing
 * happens." rather than doing nothing silently. */
typedef bool (*SpecialHook)(World *w, int code);
void engine_set_special_hook(SpecialHook fn);

/* A turn, as open-adventure's main loop has it: the player's command
 * is read; the turn hook runs (each command - a lamp burning down);
 * the command is carried out; and if it was a move - any way of
 * moving, even into a wall, or an action that says it moved
 * (engine_moved) - the move hook runs (roaming dwarves act only when
 * you move), then the room is described, then any forced rooms are
 * passed through. `prompt` runs just before the player is asked for a
 * command (not for an answer) - where the original offers its hints. */
typedef void (*TurnHook)(World *w);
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

/* ---- the script's other hooks (one of each; script.c installs them) ----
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
 * leaves the World untouched if it doesn't fit this content. A script
 * keeps anything that must survive in object states and flags - its
 * own Lua variables aren't saved. */
bool engine_save(const World *w, char *buf, size_t cap);
bool engine_restore(World *w, const char *text);

/* Put the World back as it was at the start of this turn (the latest
 * autosave, kept in memory) - "restore in place" after a death. False
 * if there's nothing to go back to. */
bool engine_rewind(World *w);

#endif /* ENGINE_H */
