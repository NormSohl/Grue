#include <stdio.h>
#include <stdlib.h>
#include "world.h"
#include "engine.h"
#include "io.h"
#include "content_adventure.h"
#include "content_hooks_adventure.h"
#include "content_intro_adventure.h"
#include "script.h"

/* ---------------------------------------------------------------
 * Hand-written puzzle logic for the open-adventure content ported
 * by tools/port_adventure.py. Unlike the generated files, this file
 * is never regenerated - it's ordinary source, free to reference
 * the generated location, object, verb, and message ids (and
 * object state names) from content_adventure.h directly.
 *
 * Scope: this covers the three ACTION_SPECIAL travel rules (the
 * plover-alcove passage, plover-transport, the troll bridge) and
 * the dwarves'/pirate's per-turn movement, attacks, and robbery -
 * the "handful of puzzles that need real hook logic" from
 * CLAUDE.md's step 2. Deliberately simplified vs. the original:
 *   - Death (a dwarf's knife, the bear on the bridge, or any travel
 *     rule into LOC_NOWHERE - the falls) is handed to the Lua script's
 *     die() (content_adventure.lua), which asks whether to reincarnate
 *     you. Lives are unlimited, unlike the original's three.
 *   - A dwarf blocking your way (the original's DWARF_BLOCK) isn't
 *     ported, nor the knife a dwarf's throw leaves behind.
 * Throwing the axe at anything but a dwarf, and every other verb, is
 * the script's (content_adventure.lua).
 * ------------------------------------------------------------- */

#define N_DWARVES 6   /* indices 0-4 are ordinary dwarves, 5 is the pirate */
#define PIRATE    5

/* world->flags[] slots this file owns: death and dwarf-encounter state.
 * Picked from the top of the array (unused by the ported content - it
 * has no COND_FLAG travel rules at all yet) to stay clear of whatever
 * low indices a future content port assigns its own puzzle flags.
 * content_adventure.lua uses FLAG_KNIFE, FLAG_DEATHS and FLAG_LAST_SAFE
 * by the same numbers: keep them in step. */
#define FLAG_KNIFE       26  /* where a dwarf's knife last fell; -1 once they've vanished */
#define FLAG_DEATHS      28  /* times died so far (written by the script) */
#define FLAG_LAST_SAFE   29  /* last ordinary room you stood in: where you drop things on death */
#define FLAG_DWARF_LEVEL 30  /* 0 dormant, 1 armed, 2 just appeared, 3+ full swing */
#define FLAG_DWARF_KILLS 31  /* dwarves the player has axed to death so far */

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

/* Runs first every turn. Adventure's falls and other fatal moves are
 * travel rules into LOC_NOWHERE (via a room like "the bottom of the pit
 * with a broken neck"): arriving there is death. Otherwise remember the
 * room, if it's an ordinary one, as where your things would land. */
static void hook_death_turn(World *w) {
    if (script_waiting()) return;
    if (w->current_room == LOC_NOWHERE) { kill_player(w); return; }
    if (!world_get_room(w, w->current_room)->forced) w->flags[FLAG_LAST_SAFE] = w->current_room;
}

/* The world file's tags these hooks read (see Tags in world.h), looked
 * up by name once the world is loaded: "deep" - dwarves roam here;
 * "noarrr" - the pirate won't come; "noback" - no retreating, which
 * makes dwarves keener; "nodwarves" - a rule dwarves never take;
 * "treasure" - what the pirate steals and the troll takes as a toll. */
static int tag_deep = -1, tag_noarrr = -1, tag_noback = -1, tag_nodwarves = -1,
           tag_treasure = -1;

typedef struct { RoomId loc, oldloc; bool seen; } DwarfState;
static DwarfState dwarf[N_DWARVES];

static const RoomId dwarf_start[N_DWARVES] = {
    LOC_KINGHALL, LOC_WESTBANK, LOC_Y2, LOC_ALIKE3, LOC_COMPLEX, LOC_MAZEEND12
};

/* The engine's dice (open-adventure's LCG), for this one World. */
static World *game = NULL;
static bool pct(int n) { return engine_random(game, 100) < n; }
static int  randrange(int n) { return engine_random(game, n); }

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

/* Special 3: crossing the troll bridge once the troll is out of the
 * way (see hook_throw below for how he gets paid off - by then, the
 * ported "with troll" travel rule has already stopped intercepting
 * OVER/CROSS, so all that's left is the crossing itself). Carrying
 * the bear across is fatal to both of you: the bridge can't take
 * the weight. */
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
 * rule). Paying him (throwing a treasure - hook_throw) sends him off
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
        if (!world_has_tag(rd->tags, tag_deep)) continue;
        if (dest == dwarf[i].oldloc) continue;
        if (n > 0 && dest == last) continue;
        if (dest == dwarf[i].loc) continue;
        if (rd->forced) continue;
        if (i == PIRATE && world_has_tag(rd->tags, tag_noarrr)) continue;
        if (world_has_tag(e->tags, tag_nodwarves)) continue;
        candidates[n++] = dest;
        last = dest;
    }
    candidates[n] = dwarf[i].oldloc; /* fallback: bounce back if nowhere else to go */
    int choices = (n >= 1) ? n : 1;
    return candidates[randrange(choices)];
}

/* Treasures not yet seen (open-adventure's tally): 1 with the chest
 * the only one left is when the pirate shows himself. */
static int tally(World *w) {
    int n = 0;
    for (int i = 0; i < w->n_objects; i++)
        n += world_has_tag(w->objects[i].tags, tag_treasure) && !w->objects[i].seen;
    return n;
}

/* The pyramid is safe from him in its own room and the plover room
 * (too easy otherwise). */
static bool pirate_spares(World *w, ObjectId o) {
    return o == OBJ_PYRAMID && (w->current_room == LOC_DARKROOM || w->current_room == LOC_PLOVER);
}

/* The pirate's turn, as open-adventure's spotted_by_pirate(): once he's
 * close, he grabs every treasure you carry (and any loose one here) and
 * hides it with his chest in the maze. He leaves you alone once you've
 * found the chest; and if it's the only treasure you haven't found, he
 * shows himself so you can follow him to it. Returns true: the pirate
 * never joins the knife-throwing below. */
static bool pirate_turn(World *w) {
    Object *chest = world_get_object(w, OBJ_CHEST);
    if (w->current_room == LOC_MAZEEND12 || chest->seen) return true;

    int snarfed = 0;
    bool movechest = false, robplayer = false;
    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if (!world_has_tag(o->tags, tag_treasure) || pirate_spares(w, i)) continue;
        if (o->location == INVENTORY || world_object_at(o, w->current_room)) snarfed++;
        if (o->location == INVENTORY) movechest = robplayer = true;
    }
    Object *lamp = world_get_object(w, OBJ_LAMP);
    bool lamp_here = lamp->location == INVENTORY || world_object_at(lamp, w->current_room);
    if (tally(w) == 1 && snarfed == 0 && chest->location == NOWHERE && lamp_here &&
        lamp->current_state == LAMP_BRIGHT) {
        io_speak(world_get_message(w, MSG_PIRATE_SPOTTED));
        movechest = true;
    }
    if (movechest) {
        world_place(w, chest, LOC_MAZEEND12);
        world_place(w, world_get_object(w, OBJ_MESSAG), LOC_DEADEND13);
        dwarf[PIRATE].loc = dwarf[PIRATE].oldloc = LOC_MAZEEND12;
        dwarf[PIRATE].seen = false;
    } else if (dwarf[PIRATE].oldloc != dwarf[PIRATE].loc && pct(20)) {
        io_speak(world_get_message(w, MSG_PIRATE_RUSTLES));
    }
    if (robplayer) {
        io_speak(world_get_message(w, MSG_PIRATE_POUNCES));
        for (int i = 0; i < w->n_objects; i++) {
            Object *o = &w->objects[i];
            if (!world_has_tag(o->tags, tag_treasure) || pirate_spares(w, i)) continue;
            if (o->location == INVENTORY || (o->location == w->current_room && o->takeable))
                world_place(w, o, LOC_MAZEEND12);
        }
    }
    return true;
}

static void hook_dwarves_turn(World *w) {
    if (w->current_room == LOC_NOWHERE) return;  /* you're dead: hook_death_turn has it */
    Room *r = world_get_room(w, w->current_room);
    if (r->forced || world_has_tag(r->tags, tag_noarrr)) return;

    if (w->flags[FLAG_DWARF_LEVEL] == 0) {
        if (world_has_tag(r->tags, tag_deep)) w->flags[FLAG_DWARF_LEVEL] = 1;
        return;
    }

    if (w->flags[FLAG_DWARF_LEVEL] == 1) {
        if (!world_has_tag(r->tags, tag_deep) ||
            (pct(95) && (!world_has_tag(r->tags, tag_noback) || pct(85)))) return;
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
        world_place(w, axe, w->current_room);
        axe->current_state = AXE_HERE;
        return;
    }

    int dtotal = 0, attack = 0, stick = 0;
    for (int i = 0; i < N_DWARVES; i++) {
        if (dwarf[i].loc == LOC_NOWHERE) continue;

        /* Choose first (it mustn't double back to where it just was),
         * then remember where it came from. */
        RoomId next = dwarf_pick_move(w, i);
        dwarf[i].oldloc = dwarf[i].loc;
        dwarf[i].loc = next;
        dwarf[i].seen = (dwarf[i].seen && world_has_tag(r->tags, tag_deep)) ||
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
            if (w->flags[FLAG_KNIFE] >= LOC_NOWHERE) w->flags[FLAG_KNIFE] = w->current_room;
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
    if (stick > 0) kill_player(w);
}

/* "throw axe" at a dwarf either kills it (message + axe left behind
 * for you to retrieve) or misses (axe still left behind). "throw
 * <any treasure>" while the troll blocks the bridge pays him off for
 * good - open-adventure's actual toll mechanic (there's no "give X
 * to Y" grammar; it really is thrown). Anything else falls through
 * to generic verb handling (an empty-handed throw, or nothing to
 * throw it at). */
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

    if (o->location != INVENTORY) return false;  /* the script says "you aren't carrying it" */

    if (world_has_tag(o->tags, tag_treasure) &&
        world_object_at(world_get_object(w, OBJ_TROLL), w->current_room)) {
        world_place(w, o, NOWHERE); /* lost for good - that's the toll */
        troll_to_bridge(w, false);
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
    world_place(w, axe, w->current_room);
    axe->current_state = AXE_HERE;
    engine_moved();   /* the original's GO_MOVE: the dwarves react */
    return true;
}

/* ---- the dwarves, for the script (script_register_function) ---- */

/* dwarves_here(): how many dwarves (not the pirate) are in your room. */
static int fn_dwarves_here(World *w, int arg) {
    (void)arg;
    if (w->flags[FLAG_DWARF_LEVEL] < 2) return 0;   /* not awake yet (the original's atdwrf) */
    int n = 0;
    for (int i = 0; i < PIRATE; i++) n += dwarf[i].loc == w->current_room;
    return n;
}

/* scatter_dwarves(room): the dwarves here flee to room (the ogre's
 * doing); returns how many. */
static int fn_scatter_dwarves(World *w, int room) {
    int n = 0;
    for (int i = 0; i < PIRATE; i++) {
        if (dwarf[i].loc != w->current_room) continue;
        dwarf[i].loc = room;
        dwarf[i].seen = false;
        n++;
    }
    return n;
}

/* dwarf_blocks(room): a dwarf who has seen you came from there, so
 * won't let you past (the original's DWARF_BLOCK, checked before a move
 * from an ordinary room). 1 if so. */
static int fn_dwarf_blocks(World *w, int to) {
    Room *r = world_get_room(w, w->current_room);
    if (to == w->current_room || r->forced || world_has_tag(r->tags, tag_noarrr)) return 0;
    for (int i = 0; i < PIRATE; i++)
        if (dwarf[i].oldloc == to && dwarf[i].seen) return 1;
    return 0;
}

/* remove_dwarves(): all of them, pirate too, gone for good (the cave
 * closing). */
static int fn_remove_dwarves(World *w, int arg) {
    (void)w; (void)arg;
    for (int i = 0; i < N_DWARVES; i++) {
        dwarf[i].loc = LOC_NOWHERE;
        dwarf[i].seen = false;
    }
    return 0;
}

void register_adventure_hooks(World *w) {
    game = w;
    tag_deep = world_find_tag(w, "deep");
    tag_noarrr = world_find_tag(w, "noarrr");
    tag_noback = world_find_tag(w, "noback");
    tag_nodwarves = world_find_tag(w, "nodwarves");
    tag_treasure = world_find_tag(w, "treasure");

    /* The dwarves' positions live here rather than in the World, so
     * they're registered to travel with a saved game (save.c). */
    engine_register_saved("dwarves", dwarf, sizeof dwarf);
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
    /* After each move, as open-adventure's do_move: the dwarves, then
     * whether that (or the move itself) killed you. */
    engine_register_move_hook(hook_dwarves_turn);
    engine_register_move_hook(hook_death_turn);
    engine_register_hook(VERB_THROW, -1, -1, hook_throw);
    script_register_function("dwarves_here", fn_dwarves_here);
    script_register_function("scatter_dwarves", fn_scatter_dwarves);
    script_register_function("remove_dwarves", fn_remove_dwarves);
    script_register_function("dwarf_blocks", fn_dwarf_blocks);
    engine_register_hook(VERB_HELP, -1, -1, hook_help);
}
