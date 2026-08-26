#include <string.h>
#include "world.h"
#include "engine.h"
#include "io.h"
#include "content.h"

/* room/object/verb ids, assigned as we add them below */
enum { R_CLEARING, R_STREAM, R_CAVE_MOUTH, R_DARK_CAVE };
enum { O_KEY, O_GRATE, O_LAMP };
enum { V_NORTH, V_SOUTH, V_EAST, V_WEST, V_LOOK, V_TAKE, V_DROP, V_INVENTORY,
       V_UNLOCK };

static VerbId add_verb(World *w, const char *name, const char *syn1) {
    Verb *v = &w->verbs[w->n_verbs];
    v->id = w->n_verbs;
    strncpy(v->name, name, MAX_NAME_LEN - 1);
    v->n_synonyms = 0;
    v->default_message[0] = '\0';
    if (syn1) {
        strncpy(v->synonyms[0], syn1, MAX_NAME_LEN - 1);
        v->n_synonyms = 1;
    }
    return w->n_verbs++;
}

static int add_message(World *w, const char *text) {
    strncpy(w->messages[w->n_messages], text, MAX_TEXT_LEN - 1);
    return w->n_messages++;
}

static RoomId add_room(World *w, const char *name, const char *long_d, const char *short_d) {
    Room *r = &w->rooms[w->n_rooms];
    r->id = w->n_rooms;
    strncpy(r->name, name, MAX_NAME_LEN - 1);
    strncpy(r->long_desc, long_d, MAX_TEXT_LEN - 1);
    strncpy(r->short_desc, short_d, MAX_TEXT_LEN - 1);
    r->n_exits = 0;
    r->visited = false;
    r->lit = true;
    r->forced = false;
    r->deep = false;
    r->noarrr = false;
    r->noback = false;
    return w->n_rooms++;
}

static void add_exit_goto(World *w, RoomId from, VerbId verb, RoomId to) {
    Room *r = &w->rooms[from];
    Exit *e = &r->exits[r->n_exits++];
    *e = (Exit){ .verb = verb, .cond_type = COND_NONE, .action = ACTION_GOTO, .dest = to };
}

static void add_exit_goto_if_flag(World *w, RoomId from, VerbId verb, RoomId to, int flag) {
    Room *r = &w->rooms[from];
    Exit *e = &r->exits[r->n_exits++];
    *e = (Exit){ .verb = verb, .cond_type = COND_FLAG, .cond_arg1 = flag,
                 .action = ACTION_GOTO, .dest = to };
}

static void add_exit_speak(World *w, RoomId from, VerbId verb, int message) {
    Room *r = &w->rooms[from];
    Exit *e = &r->exits[r->n_exits++];
    *e = (Exit){ .verb = verb, .cond_type = COND_NONE, .action = ACTION_SPEAK, .message = message };
}

static ObjectId add_object(World *w, const char *name, const char *desc,
                            RoomId location, bool takeable, bool scenery) {
    Object *o = &w->objects[w->n_objects];
    o->id = w->n_objects;
    strncpy(o->name, name, MAX_NAME_LEN - 1);
    o->n_synonyms = 0;
    strncpy(o->desc, desc, MAX_TEXT_LEN - 1);
    o->n_states = 0;
    o->current_state = 0;
    o->location = location;
    o->takeable = takeable;
    o->scenery = scenery;
    o->treasure = false;
    return w->n_objects++;
}

/* ---- special-case puzzle hook: unlock the grate with the key ----
 * This is exactly the kind of thing that stays as engine-called
 * code rather than generic data: it checks inventory contents and
 * flips a flag other rooms' exits depend on. Everything else about
 * this room (the room text, the exit, the blocked message) is data. */
static bool hook_unlock_grate(World *w, VerbId verb, ObjectId obj) {
    (void)verb;
    if (obj != O_GRATE) return false;

    if (!world_find_object_in_inventory(w, "key")) {
        io_speak("You have nothing to unlock it with.");
        return true;
    }
    w->flags[0] = 1;
    io_speak("You unlock the grate. The way north now stands open.");
    return true;
}

void world_load_sample(World *w) {
    w->n_rooms = w->n_objects = w->n_verbs = w->n_messages = 0;
    w->current_room = R_CLEARING;
    w->turn_count = 0;
    w->score = 0;
    w->game_over = false;
    memset(w->flags, 0, sizeof w->flags);

    add_verb(w, "north", "n");
    add_verb(w, "south", "s");
    add_verb(w, "east", "e");
    add_verb(w, "west", "w");
    add_verb(w, "look", "l");
    add_verb(w, "take", "get");
    add_verb(w, "drop", NULL);
    add_verb(w, "inventory", "i");
    add_verb(w, "unlock", NULL);

    RoomId clearing = add_room(w, "Forest Clearing",
        "You are standing in a sunlit clearing in a dense forest. "
        "A well-worn path leads north toward the sound of running water.",
        "You are in the forest clearing.");

    RoomId stream = add_room(w, "Woodland Stream",
        "A clear stream cuts through the forest here, running east to west. "
        "The clearing lies to the south, and the ground rises toward a rocky "
        "cave mouth to the north.",
        "You are at the woodland stream.");

    RoomId cave_mouth = add_room(w, "Cave Mouth",
        "Weathered stone forms a low archway into darkness here. A rusted "
        "iron grate blocks the passage north, and something glints on the "
        "ground nearby.",
        "You are at the cave mouth. The grate blocks the way north.");

    RoomId dark_cave = add_room(w, "Dark Cave",
        "You've passed beyond the grate into a cave so dark you can feel "
        "the weight of it. You should not have come here without a light.",
        "You are in the dark cave.");

    int grate_locked_msg = add_message(w,
        "The iron grate is locked. You'll need to unlock it first.");

    add_exit_goto(w, clearing, V_NORTH, stream);
    add_exit_goto(w, stream, V_SOUTH, clearing);
    add_exit_goto(w, stream, V_NORTH, cave_mouth);
    add_exit_goto(w, cave_mouth, V_SOUTH, stream);
    /* Tried in order: goes through if the grate's unlocked (flag 0),
     * otherwise falls through to the unconditional rule below that
     * just explains why not - see Exit's doc comment in world.h. */
    add_exit_goto_if_flag(w, cave_mouth, V_NORTH, dark_cave, 0);
    add_exit_speak(w, cave_mouth, V_NORTH, grate_locked_msg);
    add_exit_goto(w, dark_cave, V_SOUTH, cave_mouth);

    add_object(w, "key", "A small rusted key lies here.", cave_mouth, true, false);
    add_object(w, "grate", "An iron grate, currently locked.", cave_mouth, false, true);
    add_object(w, "lamp", "A brass lamp lies here, unlit.", clearing, true, false);

    engine_register_hook(V_UNLOCK, O_GRATE, -1, hook_unlock_grate);
}
