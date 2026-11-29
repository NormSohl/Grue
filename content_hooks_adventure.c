#include <stdio.h>
#include <stdlib.h>
#include "world.h"
#include "engine.h"
#include "io.h"
#include "content_adventure.h"
#include "content_hooks_adventure.h"
#include "content_intro_adventure.h"

/* ---------------------------------------------------------------
 * Hand-written puzzle logic for the open-adventure content ported
 * by tools/port_adventure.py. Unlike content_adventure.c, this file
 * is never regenerated - it's ordinary source, free to reference
 * the generated location, object, verb, and message ids (and
 * object state names) from content_adventure.h directly.
 *
 * Scope: this covers the three ACTION_SPECIAL travel rules (the
 * plover-alcove passage, plover-transport, the troll bridge) and
 * the dwarves'/pirate's per-turn movement, attacks, and robbery -
 * the "handful of puzzles that need real hook logic" from
 * CLAUDE.md's step 2. Deliberately simplified vs. the original:
 *   - No resurrection/multiple lives or obituaries: a dwarf's knife
 *     or the bear-and-bridge death ends the game outright (game_over),
 *     matching engine_turn's existing "false = stop, e.g. on death"
 *     contract rather than adding a whole reincarnation system.
 *   - The pirate's robbery skips the tally-based "force the chest
 *     out before your last treasure" nudge and the pyramid/plover-
 *     room exception, both tied to the scoring system (out of scope
 *     - see CLAUDE.md's open items). Core steal-and-hide behavior
 *     is intact.
 *   - Paying the troll (by throwing him any treasure) sends him away
 *     for the rest of the game, rather than having him come back to
 *     demand payment again on a later crossing - and skips the
 *     cosmetic "phantom troll" swap (TROLL2/juggle) entirely. Both
 *     are flavor/friction details with no effect on solvability.
 *   - Throwing the axe only ever targets a dwarf; the original's
 *     axe-vs-dragon/ogre/bear special cases aren't ported.
 * ------------------------------------------------------------- */

#define N_DWARVES 6   /* indices 0-4 are ordinary dwarves, 5 is the pirate */
#define PIRATE    5

/* world->flags[] slots for dwarf-encounter state. Picked from the top
 * of the array (unused by the ported content - it has no COND_FLAG
 * travel rules at all yet) to stay clear of whatever low indices a
 * future content port assigns its own puzzle flags. */
#define FLAG_DWARF_LEVEL 30  /* 0 dormant, 1 armed, 2 just appeared, 3+ full swing */
#define FLAG_DWARF_KILLS 31  /* dwarves the player has axed to death so far */

typedef struct { RoomId loc, oldloc; bool seen; } DwarfState;
static DwarfState dwarf[N_DWARVES];

static const RoomId dwarf_start[N_DWARVES] = {
    LOC_KINGHALL, LOC_WESTBANK, LOC_Y2, LOC_ALIKE3, LOC_COMPLEX, LOC_MAZEEND12
};

static bool pct(int n) { return (rand() % 100) < n; }
static int  randrange(int n) { return rand() % n; }

static void speak1(World *w, int msg_id, int n) {
    char buf[MAX_TEXT_LEN];
    snprintf(buf, sizeof buf, world_get_message(w, msg_id), n);
    io_speak(buf);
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
        if (w->objects[i].location != INVENTORY) continue;
        holding++;
        if (i != OBJ_EMERALD) only_emerald = false;
    }
    if (holding > 1 || (holding == 1 && !only_emerald)) {
        io_speak(world_get_message(w, MSG_MUST_DROP));
        return true;
    }
    w->current_room = dest;
    engine_describe_room(w, dest);
    return true;
}

/* Special 2: saying "plover" while carrying the emerald - the magic
 * word won't carry it for you, so it's dropped right where you
 * stand and you're bounced back to the same room via the ">>Foof!<<"
 * detour, empty-handed. Forces the passage above for the emerald. */
static bool hook_plover_transport(World *w, int code) {
    (void)code;
    world_get_object(w, OBJ_EMERALD)->location = w->current_room;
    RoomId dest = (w->current_room == LOC_Y2) ? LOC_FOOF5 : LOC_FOOF6;
    w->current_room = dest;
    engine_describe_room(w, dest);
    return true;
}

/* Special 3: crossing the troll bridge once the troll is out of the
 * way (see hook_throw below for how he gets paid off - by then, the
 * ported "with troll" travel rule has already stopped intercepting
 * OVER/CROSS, so all that's left is the crossing itself). Carrying
 * the bear across is fatal to both of you: the bridge can't take
 * the weight. */
static bool hook_troll_bridge(World *w, int code) {
    (void)code;
    Object *chasm = world_get_object(w, OBJ_CHASM);
    Object *bear  = world_get_object(w, OBJ_BEAR);
    RoomId other = (w->current_room == LOC_SWCHASM) ? LOC_NECHASM : LOC_SWCHASM;

    w->current_room = other;
    engine_describe_room(w, other);

    if (bear->location == INVENTORY) {
        chasm->current_state = BRIDGE_WRECKED;
        bear->location = other;
        bear->current_state = BEAR_DEAD;
        io_speak("The bridge, unable to bear the bear's weight, buckles and "
                 "collapses under you both. You and the bear tumble into the "
                 "chasm together.");
        w->game_over = true;
    }
    return true;
}

/* ---- dwarves and the pirate ---- */

static int atdwrf(RoomId loc) {
    for (int i = 0; i < N_DWARVES; i++)
        if (dwarf[i].loc == loc) return i;
    return -1;
}

/* Picks dwarf i's next room: any exit of its current room leading to
 * another deep, non-forced room it didn't just come from, weighted
 * evenly with "stay put" (via oldloc) only when there's no such exit
 * at all. Mirrors dwarfmove()'s tk[] candidate list in main.c. */
static RoomId dwarf_pick_move(World *w, int i) {
    Room *r = world_get_room(w, dwarf[i].loc);
    RoomId candidates[MAX_EXITS];
    int n = 0;
    RoomId last = dwarf[i].loc; /* never a legal candidate; harmless sentinel */

    for (int k = 0; k < r->n_exits; k++) {
        Exit *e = &r->exits[k];
        if (e->action != ACTION_GOTO) continue;
        RoomId dest = e->dest;
        Room *rd = world_get_room(w, dest);
        if (!rd->deep) continue;
        if (dest == dwarf[i].oldloc) continue;
        if (n > 0 && dest == last) continue;
        if (dest == dwarf[i].loc) continue;
        if (rd->forced) continue;
        if (i == PIRATE && rd->noarrr) continue;
        if (e->nodwarves) continue;
        candidates[n++] = dest;
        last = dest;
    }
    candidates[n] = dwarf[i].oldloc; /* fallback: bounce back if nowhere else to go */
    int choices = (n >= 1) ? n : 1;
    return candidates[randrange(choices)];
}

/* The pirate's turn: steal any treasure the player is carrying or
 * standing next to, hide it (and himself) in the maze, and vanish -
 * a one-time event per game, faithfully minus the scoring-tally
 * nudge described in this file's top comment. Returns true if this
 * counts as "the pirate did something" (so he never joins the
 * knife-attack tally below). */
static bool pirate_turn(World *w) {
    Object *chest = world_get_object(w, OBJ_CHEST);
    if (w->current_room == LOC_MAZEEND12 || chest->location != NOWHERE)
        return true; /* already robbed you once; he's done for this game */

    bool robbed = false;
    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if (!o->treasure) continue;
        if (o->location == INVENTORY || o->location == w->current_room) {
            o->location = LOC_MAZEEND12;
            robbed = true;
        }
    }
    if (robbed) {
        io_speak(world_get_message(w, MSG_PIRATE_POUNCES));
        chest->location = LOC_MAZEEND12;
        world_get_object(w, OBJ_MESSAG)->location = LOC_DEADEND13;
        dwarf[PIRATE].loc = LOC_MAZEEND12;
        dwarf[PIRATE].oldloc = LOC_MAZEEND12;
        dwarf[PIRATE].seen = false;
    } else if (dwarf[PIRATE].oldloc != dwarf[PIRATE].loc && pct(20)) {
        io_speak(world_get_message(w, MSG_PIRATE_RUSTLES));
    }
    return true;
}

static void hook_dwarves_turn(World *w) {
    Room *r = world_get_room(w, w->current_room);
    if (r->forced || r->noarrr) return;

    if (w->flags[FLAG_DWARF_LEVEL] == 0) {
        if (r->deep) w->flags[FLAG_DWARF_LEVEL] = 1;
        return;
    }

    if (w->flags[FLAG_DWARF_LEVEL] == 1) {
        if (!r->deep || (pct(95) && (!r->noback || pct(85)))) return;
        w->flags[FLAG_DWARF_LEVEL] = 2;
        for (int n = 0; n < 2; n++) {
            int j = randrange(N_DWARVES - 1); /* one of the 5 ordinary dwarves */
            if (pct(50)) dwarf[j].loc = LOC_NOWHERE;
        }
        for (int i = 0; i < N_DWARVES - 1; i++) {
            if (dwarf[i].loc == w->current_room) dwarf[i].loc = LOC_NUGGET;
            dwarf[i].oldloc = dwarf[i].loc;
        }
        io_speak(world_get_message(w, MSG_DWARF_RAN));
        Object *axe = world_get_object(w, OBJ_AXE);
        axe->location = w->current_room;
        axe->current_state = AXE_HERE;
        return;
    }

    int dtotal = 0, attack = 0, stick = 0;
    for (int i = 0; i < N_DWARVES; i++) {
        if (dwarf[i].loc == LOC_NOWHERE) continue;

        dwarf[i].oldloc = dwarf[i].loc;
        dwarf[i].loc = dwarf_pick_move(w, i);
        dwarf[i].seen = (dwarf[i].seen && r->deep) ||
                        (dwarf[i].loc == w->current_room || dwarf[i].oldloc == w->current_room);
        if (!dwarf[i].seen) continue;
        dwarf[i].loc = w->current_room;

        if (i == PIRATE) {
            if (pirate_turn(w)) continue;
        }
        dtotal++;
        if (dwarf[i].oldloc == dwarf[i].loc) {
            /* Didn't need to move - it was already on top of you. */
            attack++;
            if (randrange(1000) < 95 * (w->flags[FLAG_DWARF_LEVEL] - 2)) stick++;
        }
    }

    if (dtotal == 0) return;
    if (dtotal == 1) io_speak(world_get_message(w, MSG_DWARF_SINGLE));
    else speak1(w, MSG_DWARF_PACK, dtotal);
    if (attack == 0) return;
    if (w->flags[FLAG_DWARF_LEVEL] == 2) w->flags[FLAG_DWARF_LEVEL] = 3;

    if (attack > 1) {
        speak1(w, MSG_THROWN_KNIVES, attack);
        if (stick > 1) speak1(w, MSG_MULTIPLE_HITS, stick);
        else io_speak(world_get_message(w, stick == 1 ? MSG_ONE_HIT : MSG_NONE_HIT));
    } else {
        io_speak(world_get_message(w, MSG_KNIFE_THROWN));
        io_speak(world_get_message(w, stick ? MSG_GETS_YOU : MSG_MISSES_YOU));
    }
    if (stick > 0) w->game_over = true; /* no resurrection - see file header */
}

/* "throw axe" at a dwarf either kills it (message + axe left behind
 * for you to retrieve) or misses (axe still left behind). "throw
 * <any treasure>" while the troll blocks the bridge pays him off for
 * good - open-adventure's actual toll mechanic (there's no "give X
 * to Y" grammar; it really is thrown). Anything else falls through
 * to generic verb handling (an empty-handed throw, or nothing to
 * throw it at). */
/* ---- the grate and the lamp ----
 * open-adventure does these in its generic lock/light actions, which
 * this port doesn't have; the data (states, messages, exits gated on
 * the grate's state) was all ported, only the code that changes the
 * state was missing - so the whole cave was unreachable. */

static bool carrying(World *w, ObjectId o) { return w->objects[o].location == INVENTORY; }
static bool at_hand(World *w, ObjectId o) {
    return carrying(w, o) || w->objects[o].location == w->current_room;
}

/* Change an object's state and say its state-change line ("The grate
 * is now unlocked.", "Your lamp is now on."). */
static void set_state(World *w, ObjectId o, int state) {
    w->objects[o].current_state = state;
    io_speak(w->objects[o].state_change_msg[state]);
}

/* "unlock grate", "lock grate" - or just "unlock" standing at it, as in
 * the original, which infers the only lockable thing here. */
static bool hook_lock_grate(World *w, VerbId verb, ObjectId obj) {
    if (obj != -1 && obj != OBJ_GRATE) return false; /* other objects: default reply */
    if (!at_hand(w, OBJ_GRATE)) return false;
    if (!carrying(w, OBJ_KEYS)) { io_speak(world_get_message(w, MSG_NO_KEYS)); return true; }
    int want = verb == VERB_UNLOCK ? 1 : 0; /* grate states: 0 locked, 1 open */
    if (w->objects[OBJ_GRATE].current_state == want) {
        io_speak(world_get_message(w, want ? MSG_ALREADY_UNLOCKED : MSG_ALREADY_LOCKED));
        return true;
    }
    set_state(w, OBJ_GRATE, want);
    return true;
}

/* "light lamp" / "lamp on", "extinguish lamp" / "off" - with or without
 * naming the lamp, as long as it's carried or here. Atmosphere for now:
 * world.h's Room.lit is ported but the engine doesn't enforce darkness
 * yet, so the cave doesn't require the light. */
static bool hook_lamp(World *w, VerbId verb, ObjectId obj) {
    if (obj != -1 && obj != OBJ_LAMP) return false;
    if (!at_hand(w, OBJ_LAMP)) return false;
    int want = verb == VERB_LIGHT ? 1 : 0; /* lamp states: 0 off, 1 on */
    if (w->objects[OBJ_LAMP].current_state == want) {
        /* Two literal calls, not a ?: inside one: render_narration.py
         * pre-renders only literals passed straight to io_speak(). */
        if (want) io_speak("Your lamp is already on.");
        else io_speak("Your lamp is already off.");
        return true;
    }
    set_state(w, OBJ_LAMP, want);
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

static bool hook_throw(World *w, VerbId verb, ObjectId obj) {
    (void)verb;
    Object *o = world_get_object(w, obj);
    if (!o) return false;

    if (o->treasure && world_get_object(w, OBJ_TROLL)->location == w->current_room) {
        o->location = NOWHERE; /* lost for good - that's the toll */
        world_get_object(w, OBJ_TROLL)->location = NOWHERE;
        io_speak(world_get_message(w, MSG_TROLL_SATISFIED));
        return true;
    }

    if (obj != OBJ_AXE) return false;
    int i = atdwrf(w->current_room);
    if (i < 0) return false;

    if (randrange(N_DWARVES + 1) < w->flags[FLAG_DWARF_LEVEL]) {
        io_speak(world_get_message(w, MSG_DWARF_DODGES));
    } else {
        dwarf[i].seen = false;
        dwarf[i].loc = LOC_NOWHERE;
        io_speak(world_get_message(w, (++w->flags[FLAG_DWARF_KILLS] == 1) ? MSG_DWARF_SMOKE : MSG_KILLED_DWARF));
    }
    Object *axe = world_get_object(w, OBJ_AXE);
    axe->location = w->current_room;
    axe->current_state = AXE_HERE;
    return true;
}

void register_adventure_hooks(World *w) {
    for (int i = 0; i < N_DWARVES; i++) {
        dwarf[i].loc = dwarf_start[i];
        dwarf[i].oldloc = dwarf_start[i];
        dwarf[i].seen = false;
    }
    w->flags[FLAG_DWARF_LEVEL] = 0;
    w->flags[FLAG_DWARF_KILLS] = 0;

    engine_register_special(1, hook_plover_passage);
    engine_register_special(2, hook_plover_transport);
    engine_register_special(3, hook_troll_bridge);
    engine_register_turn_hook(hook_dwarves_turn);
    engine_register_hook(VERB_THROW, -1, -1, hook_throw);
    engine_register_hook(VERB_HELP, -1, -1, hook_help);
    engine_register_hook(VERB_UNLOCK, -1, -1, hook_lock_grate);
    engine_register_hook(VERB_LOCK, -1, -1, hook_lock_grate);
    engine_register_hook(VERB_LIGHT, -1, -1, hook_lamp);
    engine_register_hook(VERB_EXTINGUISH, -1, -1, hook_lamp);
}
