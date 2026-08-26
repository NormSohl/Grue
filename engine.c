#include <stdio.h>
#include <string.h>
#include "engine.h"
#include "io.h"

static HookEntry hooks[MAX_HOOKS];
static int n_hooks = 0;

void engine_init(World *w) {
    (void)w;
    n_hooks = 0;
}

void engine_register_hook(VerbId verb, ObjectId object, RoomId room, ActionHook fn) {
    if (n_hooks >= MAX_HOOKS) return; /* silently drop; bump MAX_HOOKS if this fires */
    hooks[n_hooks++] = (HookEntry){ verb, object, room, fn };
}

static bool try_hooks(World *w, VerbId verb, ObjectId obj) {
    for (int i = 0; i < n_hooks; i++) {
        HookEntry *h = &hooks[i];
        if (h->verb   != -1 && h->verb   != verb) continue;
        if (h->object != -1 && h->object != obj)  continue;
        if (h->room   != -1 && h->room   != w->current_room) continue;
        if (h->fn(w, verb, obj)) return true;
    }
    return false;
}

void engine_describe_room(World *w, RoomId id) {
    Room *r = world_get_room(w, id);
    if (!r) return;

    io_speak(r->visited ? r->short_desc : r->long_desc);
    r->visited = true;

    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if (o->location == id && !o->scenery)
            io_speak(o->desc);
    }
}

/* ---- generic (data-driven) verb handlers ---- */

static void do_look(World *w) {
    Room *r = world_get_room(w, w->current_room);
    r->visited = false; /* force long_desc on explicit "look" */
    engine_describe_room(w, w->current_room);
}

static void do_inventory(World *w) {
    bool any = false;
    for (int i = 0; i < w->n_objects; i++) {
        if (w->objects[i].location == INVENTORY) {
            io_speak(w->objects[i].name);
            any = true;
        }
    }
    if (!any) io_speak("You are carrying nothing.");
}

static void do_take(World *w, const char *noun) {
    Object *o = world_find_object_in_room(w, w->current_room, noun);
    if (!o) { io_speak("I don't see that here."); return; }
    if (!o->takeable) { io_speak("You can't take that."); return; }
    o->location = INVENTORY;
    io_speak("Taken.");
}

static void do_drop(World *w, const char *noun) {
    Object *o = world_find_object_in_inventory(w, noun);
    if (!o) { io_speak("You aren't carrying that."); return; }
    o->location = w->current_room;
    io_speak("Dropped.");
}

static bool try_movement(World *w, VerbId verb) {
    Room *r = world_get_room(w, w->current_room);
    for (int i = 0; i < r->n_exits; i++) {
        Exit *e = &r->exits[i];
        if (e->verb != verb) continue;

        if (e->condition_flag >= 0 && !w->flags[e->condition_flag]) {
            io_speak(e->blocked_text);
            return true;
        }
        w->current_room = e->dest;
        engine_describe_room(w, w->current_room);
        return true;
    }
    return false;
}

/* ---- parsing ---- */

static VerbId parse_verb(World *w, const char *word) {
    Verb *v = world_find_verb(w, word);
    return v ? v->id : -1;
}

bool engine_turn(World *w) {
    char line[MAX_TEXT_LEN];
    if (!io_listen(line, sizeof line)) return false;

    char verb_word[MAX_NAME_LEN] = {0};
    char noun_word[MAX_NAME_LEN] = {0};
    sscanf(line, "%31s %31s", verb_word, noun_word);

    if (verb_word[0] == '\0') {
        io_speak("I didn't catch that.");
        return true;
    }

    if (strcmp(verb_word, "quit") == 0) return false;

    VerbId verb = parse_verb(w, verb_word);
    if (verb == -1) {
        io_speak("I don't know that word.");
        return true;
    }

    Object *obj = noun_word[0]
        ? world_find_object_in_room(w, w->current_room, noun_word)
        : NULL;
    if (!obj && noun_word[0])
        obj = world_find_object_in_inventory(w, noun_word);

    ObjectId obj_id = obj ? obj->id : -1;

    /* special-case puzzle hooks get first refusal */
    if (try_hooks(w, verb, obj_id)) {
        w->turn_count++;
        return !w->game_over;
    }

    /* generic movement (direction verbs match room exits) */
    if (try_movement(w, verb)) {
        w->turn_count++;
        return !w->game_over;
    }

    /* generic built-in verbs */
    Verb *vptr = &w->verbs[verb];
    if (strcmp(vptr->name, "look") == 0)        do_look(w);
    else if (strcmp(vptr->name, "inventory") == 0) do_inventory(w);
    else if (strcmp(vptr->name, "take") == 0)   do_take(w, noun_word);
    else if (strcmp(vptr->name, "drop") == 0)   do_drop(w, noun_word);
    else io_speak("Nothing happens.");

    w->turn_count++;
    return !w->game_over;
}
