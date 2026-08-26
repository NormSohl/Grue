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
