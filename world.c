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

/* open-adventure's dictionary words are pre-truncated to 5 letters
 * (a holdover from the original FORTRAN's fixed-width word storage);
 * matching only the first 5 characters of the player's word against
 * them reproduces that "abbreviations are fine" behavior without
 * needing to truncate input separately - strncasecmp naturally
 * treats "in" vs "inside" as a mismatch (one hits its NUL early)
 * while "northward" vs "north" matches on their shared first 5. */
#define WORD_ABBREV_LEN 5

bool world_word_eq(const char *a, const char *b) {
    return strncasecmp(a, b, WORD_ABBREV_LEN) == 0;
}

static bool word_matches(const char *word, const char *name,
                          char synonyms[][MAX_NAME_LEN], int n_syn) {
    if (world_word_eq(word, name)) return true;
    for (int i = 0; i < n_syn; i++)
        if (world_word_eq(word, synonyms[i])) return true;
    return false;
}

Verb *world_find_verb(World *w, const char *word) {
    for (int i = 0; i < w->n_verbs; i++) {
        Verb *v = &w->verbs[i];
        if (word_matches(word, v->name, v->synonyms, v->n_synonyms))
            return v;
    }
    return NULL;
}

Object *world_find_object_in_room(World *w, RoomId room, const char *word) {
    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if (o->location == room &&
            word_matches(word, o->name, o->synonyms, o->n_synonyms))
            return o;
    }
    return NULL;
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

void world_reset(World *w) {
    w->n_rooms = w->n_objects = w->n_verbs = w->n_messages = 0;
    w->current_room = 0;
    w->turn_count = 0;
    w->score = 0;
    w->game_over = false;
    memset(w->flags, 0, sizeof w->flags);
}

VerbId world_add_verb(World *w, const char *name, const char *const *syns, int n_syn,
                      const char *default_msg) {
    if (w->n_verbs >= MAX_VERBS || n_syn > MAX_SYNONYMS) return -1;
    Verb *v = &w->verbs[w->n_verbs];
    v->id = w->n_verbs;
    copy_text(v->name, name, MAX_NAME_LEN);
    v->n_synonyms = n_syn;
    for (int i = 0; i < n_syn; i++) copy_text(v->synonyms[i], syns[i], MAX_NAME_LEN);
    copy_text(v->default_message, default_msg, MAX_TEXT_LEN);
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

ObjectId world_add_object(World *w, const char *name, const char *const *syns, int n_syn,
                          int location, bool takeable, bool treasure) {
    if (w->n_objects >= MAX_OBJECTS || n_syn > MAX_SYNONYMS) return -1;
    Object *o = &w->objects[w->n_objects];
    memset(o, 0, sizeof *o);
    o->id = w->n_objects;
    copy_text(o->name, name, MAX_NAME_LEN);
    o->n_synonyms = n_syn;
    for (int i = 0; i < n_syn; i++) copy_text(o->synonyms[i], syns[i], MAX_NAME_LEN);
    o->location = location;
    o->takeable = takeable;
    o->treasure = treasure;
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
    return true;
}
