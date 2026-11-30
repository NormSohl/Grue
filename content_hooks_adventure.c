#include <stdio.h>
#include "world.h"
#include "engine.h"
#include "io.h"
#include "content_adventure.h"
#include "content_hooks_adventure.h"
#include "content_intro_adventure.h"
#include "script.h"

/* ---------------------------------------------------------------
 * The part of Adventure's logic that is C: the three special travel
 * rules (ACTION_SPECIAL) - the plover-alcove passage, the plover
 * transport, the troll bridge - and "help". Everything else, the
 * dwarves and the pirate included, is the script's
 * (content_adventure.lua). Never regenerated: free to use the ids
 * content_adventure.h gives.
 * ------------------------------------------------------------- */

/* A World.flags slot shared with content_adventure.lua, by number. */
#define FLAG_LAST_SAFE   29  /* where your things are left if you die */

/* Death: the script decides what happens (die() in
 * content_adventure.lua - the reincarnation question). Without one,
 * death simply ends the game. */
static void kill_player(World *w) {
    if (script_waiting()) return;   /* already dying (being asked about it) */
    /* Your things are left where it happened (the original's oldlc2),
     * unless that's the void or a room you were only falling through. */
    if (w->current_room != LOC_NOWHERE && !world_get_room(w, w->current_room)->forced)
        w->flags[FLAG_LAST_SAFE] = w->current_room;
    if (!script_call(w, "die")) w->game_over = true;
}

/* ---- special travel rules (see ACTION_SPECIAL in world.h) ---- */

/* Special 1: the narrow passage between the plover room and the
 * alcove. You can carry at most the emerald through it - anything
 * else, and you have to drop it first. */
static bool hook_plover_passage(World *w, int code) {
    (void)code;
    RoomId dest = (w->current_room == LOC_PLOVER) ? LOC_ALCOVE : LOC_PLOVER;

    int holding = 0;
    bool only_emerald = true;
    for (int i = 0; i < w->n_objects; i++) {
        if (w->objects[i].location != INVENTORY || i == OBJ_BIRD) continue;  /* the bird weighs nothing */
        holding++;
        if (i != OBJ_EMERALD) only_emerald = false;
    }
    if (holding > 1 || (holding == 1 && !only_emerald)) {
        io_speak(world_get_message(w, MSG_MUST_DROP));
        return true;
    }
    w->current_room = dest;
    return true;
}

/* Special 2: saying "plover" while carrying the emerald - the magic
 * word won't carry it for you, so it's dropped right where you
 * stand and you're bounced back to the same room via the ">>Foof!<<"
 * detour, empty-handed. Forces the passage above for the emerald. */
static bool hook_plover_transport(World *w, int code) {
    (void)code;
    world_place(w, world_get_object(w, OBJ_EMERALD), w->current_room);
    RoomId dest = (w->current_room == LOC_Y2) ? LOC_FOOF5 : LOC_FOOF6;
    w->current_room = dest;
    return true;
}

/* The troll at both ends of his bridge, or away from it - with the
 * "phony troll" (TROLL2, "The troll is nowhere to be seen.") standing
 * in for him while he's gone, as in the original. */
static void troll_to_bridge(World *w, bool present) {
    Object *troll = world_get_object(w, OBJ_TROLL), *phony = world_get_object(w, OBJ_TROLL2);
    Object *here = present ? troll : phony, *away = present ? phony : troll;
    world_place(w, here, LOC_SWCHASM);
    here->also_at = LOC_NECHASM;
    world_place(w, away, NOWHERE);
    away->also_at = NOWHERE;
    world_get_object(w, OBJ_CHASM)->placed = ++w->place_clock;  /* the original's juggle() */
}

/* Special travel 3: crossing the troll bridge (open-adventure's own
 * rule). Paying him (throwing a treasure - the script's "throw") sends him off
 * under the bridge; the first crossing after that is free, but cross
 * back and he steps out and blocks the way until paid again. And the
 * bridge won't take the bear's weight. */
static bool hook_troll_bridge(World *w, int code) {
    (void)code;
    Object *troll = world_get_object(w, OBJ_TROLL);
    Object *bear  = world_get_object(w, OBJ_BEAR);
    if (troll->current_state == TROLL_PAIDONCE) {
        io_speak(troll->state_desc[TROLL_PAIDONCE]);
        troll->current_state = TROLL_UNPAID;
        troll_to_bridge(w, true);
        return true;
    }
    RoomId other = (w->current_room == LOC_SWCHASM) ? LOC_NECHASM : LOC_SWCHASM;
    if (troll->current_state == TROLL_UNPAID) troll->current_state = TROLL_PAIDONCE;
    w->current_room = other;
    if (bear->location != INVENTORY) return true;
    Object *chasm = world_get_object(w, OBJ_CHASM);
    chasm->current_state = BRIDGE_WRECKED;
    io_speak(chasm->state_change_msg[BRIDGE_WRECKED]);
    troll->current_state = TROLL_GONE;
    world_place(w, bear, other);
    bear->takeable = false;
    bear->current_state = BEAR_DEAD;
    kill_player(w);
    return true;
}

/* "help": Grue's how-to-play (the spoken controls) first, then the
 * original game's own advice on exploring, which is the help verb's
 * canned reply. Both matter to a new player; the original alone says
 * nothing about chimes or speaking. */
static bool hook_help(World *w, VerbId verb, ObjectId obj) {
    (void)obj;
    adventure_instructions();
    io_speak("And here is the original game's advice on exploring.");
    io_speak(w->verbs[verb].default_message);
    return true;
}

void register_adventure_hooks(World *w) {
    (void)w;
    engine_register_special(1, hook_plover_passage);
    engine_register_special(2, hook_plover_transport);
    engine_register_special(3, hook_troll_bridge);
    engine_register_hook(VERB_HELP, -1, -1, hook_help);
}
