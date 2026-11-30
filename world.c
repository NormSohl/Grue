#include <string.h>
#include <strings.h>   /* strcasecmp */
#include "world.h"

Room *world_get_room(World *w, RoomId id) {
    if (id < 0 || id >= w->n_rooms) return NULL;
    return &w->rooms[id];
}

Object *world_get_object(World *w, ObjectId id) {
    if (id < 0 || id >= w->n_objects) return NULL;
    return &w->objects[id];
}

/* Words match whole (ignoring case): speech recognition hears whole
 * words, and the world file stores them whole ("lantern", "upstream").
 * open-adventure's own data cut every word to five letters and matched
 * only the first five of what was typed, which made "northeast" mean
 * "north"; tools/port_adventure.py writes the words out in full.
 *
 * Typing still gets abbreviations: a prefix of at least
 * MIN_ABBREV_LEN letters ("lant", "inv") stands for a word if it fits
 * only one verb, or one object in the place being searched. An
 * ambiguous prefix ("nor": north or northeast?) matches nothing. */
#define MIN_ABBREV_LEN 3

bool world_word_eq(const char *a, const char *b) {
    return strcasecmp(a, b) == 0;
}

static bool is_prefix(const char *typed, const char *word) {
    size_t n = strlen(typed);
    return n >= MIN_ABBREV_LEN && strncasecmp(typed, word, n) == 0;
}

/* A word that's exactly some verb is that, never an abbreviation of a
 * thing ("foo" is the magic word, not the food). */
static bool exact_verb(World *w, const char *word);

typedef bool (*WordTest)(const char *typed, const char *word);

static bool any_word(WordTest test, const char *typed, const char *name,
                     char synonyms[][MAX_NAME_LEN], int n_syn) {
    if (test(typed, name)) return true;
    for (int i = 0; i < n_syn; i++)
        if (test(typed, synonyms[i])) return true;
    return false;
}

static bool exact(const char *typed, const char *word) { return world_word_eq(typed, word); }

static bool exact_verb(World *w, const char *word) {
    for (int i = 0; i < w->n_verbs; i++) {
        Verb *v = &w->verbs[i];
        if (any_word(exact, word, v->name, v->synonyms, v->n_synonyms)) return true;
    }
    return false;
}

Verb *world_find_verb(World *w, const char *word) {
    for (int i = 0; i < w->n_verbs; i++) {
        Verb *v = &w->verbs[i];
        if (any_word(exact, word, v->name, v->synonyms, v->n_synonyms)) return v;
    }
    Verb *only = NULL;           /* no exact match: a unique abbreviation? */
    for (int i = 0; i < w->n_verbs; i++) {
        Verb *v = &w->verbs[i];
        if (!any_word(is_prefix, word, v->name, v->synonyms, v->n_synonyms)) continue;
        if (only) return NULL;   /* ambiguous */
        only = v;
    }
    return only;
}

/* Putting something down - even where it already is - makes it the
 * newest thing there, as the original's move() relinks it. */
void world_place(World *w, Object *o, int location) {
    if (location >= 0) o->placed = ++w->place_clock;
    o->location = location;
}

/* An object in `room` (also_at counts; INVENTORY searches what's
 * carried), by exact word, else by unique abbreviation. */
static bool in_place(const Object *o, RoomId room) {
    return room == INVENTORY ? o->location == INVENTORY : world_object_at(o, room);
}

Object *world_find_object_in_room(World *w, RoomId room, const char *word) {
    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if (in_place(o, room) && any_word(exact, word, o->name, o->synonyms, o->n_synonyms))
            return o;
    }
    if (exact_verb(w, word)) return NULL;
    Object *only = NULL;
    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if (!in_place(o, room) ||
            !any_word(is_prefix, word, o->name, o->synonyms, o->n_synonyms)) continue;
        if (only) return NULL;
        only = o;
    }
    return only;
}

/* Carried or in the room - the first object with the word, in the
 * world file's order (so of two black rods, the one the word names
 * first), else a unique abbreviation. */
Object *world_find_object_here(World *w, RoomId room, const char *word) {
    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if ((o->location == INVENTORY || world_object_at(o, room)) &&
            any_word(exact, word, o->name, o->synonyms, o->n_synonyms)) return o;
    }
    if (exact_verb(w, word)) return NULL;
    Object *only = NULL;
    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if (!(o->location == INVENTORY || world_object_at(o, room)) ||
            !any_word(is_prefix, word, o->name, o->synonyms, o->n_synonyms)) continue;
        if (only) return NULL;
        only = o;
    }
    return only;
}

/* Any object at all with this word, wherever it is: exact, else a
 * unique abbreviation. */
Object *world_find_object_anywhere(World *w, const char *word) {
    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if (any_word(exact, word, o->name, o->synonyms, o->n_synonyms)) return o;
    }
    if (exact_verb(w, word)) return NULL;
    Object *only = NULL;
    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if (!any_word(is_prefix, word, o->name, o->synonyms, o->n_synonyms)) continue;
        if (only && strcmp(only->name, o->name) != 0) return NULL;   /* two different things */
        if (!only) only = o;
    }
    return only;
}

Object *world_find_object_in_inventory(World *w, const char *word) {
    return world_find_object_in_room(w, INVENTORY, word);
}

const char *world_object_desc(Object *o) {
    if (o->n_states > 0) return o->state_desc[o->current_state];
    return o->desc;
}

const char *world_get_message(World *w, int id) {
    if (id < 0 || id >= w->n_messages) return "";
    return w->messages[id];
}

/* ---------------------------------------------------------------
 * Building a world. Content (a data file - see script_world.c) calls
 * these in order: verbs, rooms, objects, messages, then each room's
 * exits. Ids are handed out in the order things are added, so a data
 * file's order is its numbering. Each returns -1 when a table is full
 * (raise the limit at the top of world.h).
 * ------------------------------------------------------------- */

/* strncpy that always terminates, even when the text is cut short. */
static void copy_text(char *dst, const char *src, size_t cap) {
    strncpy(dst, src ? src : "", cap - 1);
    dst[cap - 1] = '\0';
}

/* The engine's replies as it says them unless a world file rewords
 * them, and the names a world file uses to do that. */
static const struct { const char *name, *text; } REPLY_DEFAULTS[N_REPLIES] = {
    [REPLY_CARRYING_NOTHING] = { "carrying_nothing", "You are carrying nothing." },
    [REPLY_NOT_HERE]         = { "not_here",         "I don't see that here." },
    [REPLY_CANT_TAKE]        = { "cant_take",        "You can't take that." },
    [REPLY_TAKEN]            = { "taken",            "Taken." },
    [REPLY_NOT_CARRYING]     = { "not_carrying",     "You aren't carrying that." },
    [REPLY_DROPPED]          = { "dropped",          "Dropped." },
    [REPLY_NOTHING_HAPPENS]  = { "nothing_happens",  "Nothing happens." },
    [REPLY_NOT_HEARD]        = { "not_heard",        "I didn't catch that." },
    [REPLY_UNKNOWN_WORD]     = { "unknown_word",     "I don't know that word." },
    [REPLY_WHAT_DO]          = { "what_do",          "What do you want to do with the %s?" },
    [REPLY_NO_WAY]           = { "no_way",           "You can't go that way." },
};

int world_find_reply(const char *name) {
    for (int i = 0; i < N_REPLIES; i++)
        if (strcmp(REPLY_DEFAULTS[i].name, name) == 0) return i;
    return -1;
}

int world_find_tag(const World *w, const char *name) {
    for (int i = 0; i < w->n_tags; i++)
        if (strcmp(w->tag_names[i], name) == 0) return i;
    return -1;
}

int world_tag(World *w, const char *name) {
    int t = world_find_tag(w, name);
    if (t >= 0 || w->n_tags >= MAX_TAGS) return t;
    copy_text(w->tag_names[w->n_tags], name, MAX_NAME_LEN);
    return w->n_tags++;
}

/* A freshly loaded world lists what's in a room in the order the world
 * file defines it, and things seen from two rooms (a grate, a bridge)
 * after the rest - as the original sets up its rooms' object lists. */
void world_finish_load(World *w) {
    unsigned clock = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = w->n_objects - 1; i >= 0; i--) {
            Object *o = &w->objects[i];
            if ((o->also_at != NOWHERE) == (pass == 0)) o->placed = ++clock;
        }
    w->place_clock = clock;
}

void world_reset(World *w) {
    w->n_rooms = w->n_objects = w->n_verbs = w->n_messages = 0;
    w->n_tags = 0;
    w->brevity = 0;
    w->place_clock = 0;
    w->rng = 0;
    for (int i = 0; i < N_REPLIES; i++)
        copy_text(w->replies[i], REPLY_DEFAULTS[i].text, MAX_TEXT_LEN);
    w->current_room = 0;
    w->previous_room = w->previous_room2 = -1;
    w->turn_count = 0;
    w->game_over = false;
    w->restart = false;
    memset(w->flags, 0, sizeof w->flags);
}

VerbId world_add_verb(World *w, const char *name, const char *const *syns, int n_syn,
                      const char *default_msg) {
    if (w->n_verbs >= MAX_VERBS || n_syn > MAX_SYNONYMS) return -1;
    Verb *v = &w->verbs[w->n_verbs];
    memset(v, 0, sizeof *v);
    v->id = w->n_verbs;
    copy_text(v->name, name, MAX_NAME_LEN);
    v->n_synonyms = n_syn;
    for (int i = 0; i < n_syn; i++) copy_text(v->synonyms[i], syns[i], MAX_NAME_LEN);
    copy_text(v->default_message, default_msg, MAX_REPLY_LEN);
    return w->n_verbs++;
}

RoomId world_add_room(World *w, const char *name, const char *long_d, const char *short_d) {
    if (w->n_rooms >= MAX_ROOMS) return -1;
    Room *r = &w->rooms[w->n_rooms];
    memset(r, 0, sizeof *r);
    r->id = w->n_rooms;
    copy_text(r->name, name, MAX_NAME_LEN);
    copy_text(r->long_desc, long_d, MAX_TEXT_LEN);
    copy_text(r->short_desc, short_d, MAX_TEXT_LEN);
    return w->n_rooms++;
}

ObjectId world_add_object(World *w, const char *key, const char *name,
                          const char *const *syns, int n_syn,
                          int location, bool takeable) {
    if (w->n_objects >= MAX_OBJECTS || n_syn > MAX_SYNONYMS) return -1;
    Object *o = &w->objects[w->n_objects];
    memset(o, 0, sizeof *o);
    o->id = w->n_objects;
    copy_text(o->key, key, MAX_NAME_LEN);
    copy_text(o->name, name, MAX_NAME_LEN);
    o->n_synonyms = n_syn;
    for (int i = 0; i < n_syn; i++) copy_text(o->synonyms[i], syns[i], MAX_NAME_LEN);
    o->location = location;
    o->placed = ++w->place_clock;
    o->also_at = NOWHERE;
    o->takeable = takeable;
    return w->n_objects++;
}

void world_set_object_desc(Object *o, const char *desc) {
    copy_text(o->desc, desc, MAX_TEXT_LEN);
}

int world_add_object_state(Object *o, const char *desc, const char *change_msg) {
    if (o->n_states >= MAX_STATES) return -1;
    copy_text(o->state_desc[o->n_states], desc, MAX_TEXT_LEN);
    copy_text(o->state_change_msg[o->n_states], change_msg, MAX_TEXT_LEN);
    return o->n_states++;
}

int world_add_message(World *w, const char *text) {
    if (w->n_messages >= MAX_MESSAGES) return -1;
    copy_text(w->messages[w->n_messages], text, MAX_TEXT_LEN);
    return w->n_messages++;
}

/* A VERB_FORCED exit makes its room forced (see Room.forced): the
 * author writes the rule, the engine works out what it implies. */
bool world_add_exit(World *w, RoomId from, Exit e) {
    Room *r = world_get_room(w, from);
    if (!r || r->n_exits >= MAX_EXITS) return false;
    r->exits[r->n_exits++] = e;
    if (e.verb == VERB_FORCED) r->forced = true;
    else if (e.verb >= 0 && e.verb < w->n_verbs) w->verbs[e.verb].motion = true;
    return true;
}
