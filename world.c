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

static bool word_matches(const char *word, const char *name,
                          char synonyms[][MAX_NAME_LEN], int n_syn) {
    if (strcasecmp(word, name) == 0) return true;
    for (int i = 0; i < n_syn; i++)
        if (strcasecmp(word, synonyms[i]) == 0) return true;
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
