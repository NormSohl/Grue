#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"
#include "io.h"
#include "script.h"

static HookEntry hooks[MAX_HOOKS];
static int n_hooks = 0;

typedef struct { int code; SpecialHook fn; } SpecialEntry;
static SpecialEntry specials[MAX_SPECIALS];
static int n_specials = 0;

static TurnHook turn_hooks[MAX_TURN_HOOKS];
static int n_turn_hooks = 0;

void engine_init(World *w) {
    (void)w;
    n_hooks = 0;
    n_specials = 0;
    n_turn_hooks = 0;
}

void engine_register_hook(VerbId verb, ObjectId object, RoomId room, ActionHook fn) {
    if (n_hooks >= MAX_HOOKS) return; /* silently drop; bump MAX_HOOKS if this fires */
    hooks[n_hooks++] = (HookEntry){ verb, object, room, fn };
}

void engine_register_special(int code, SpecialHook fn) {
    if (n_specials >= MAX_SPECIALS) return; /* silently drop; bump MAX_SPECIALS if this fires */
    specials[n_specials++] = (SpecialEntry){ code, fn };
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

static bool try_special(World *w, int code) {
    for (int i = 0; i < n_specials; i++)
        if (specials[i].code == code) return specials[i].fn(w, code);
    return false;
}

void engine_register_turn_hook(TurnHook fn) {
    if (n_turn_hooks >= MAX_TURN_HOOKS) return; /* silently drop; bump MAX_TURN_HOOKS if this fires */
    turn_hooks[n_turn_hooks++] = fn;
}

static DescribeHook describe_hook = NULL;
static MoveHook move_hook = NULL;
static NoExitHook no_exit_hook = NULL;

void engine_set_describe_hook(DescribeHook fn) { describe_hook = fn; }
void engine_set_move_hook(MoveHook fn) { move_hook = fn; }
void engine_set_no_exit_hook(NoExitHook fn) { no_exit_hook = fn; }

static void run_turn_hooks(World *w) {
    for (int i = 0; i < n_turn_hooks; i++) turn_hooks[i](w);
}

void engine_describe_room(World *w, RoomId id) {
    Room *r = world_get_room(w, id);
    if (!r) return;
    if (describe_hook && describe_hook(w, id)) return;  /* the content said it (darkness) */

    /* Forced-move rooms (Room.forced) can have no text at all: they're
     * just a branch point in the travel data. Say nothing for them. */
    const char *desc = r->visited ? r->short_desc : r->long_desc;
    if (desc[0]) io_speak(desc);
    r->visited = true;

    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if (!world_object_at(o, id) || o->scenery) continue;
        const char *desc = world_object_desc(o);
        if (desc[0]) io_speak(desc); /* some states are deliberately undescribed */
        o->seen = true;
    }
}

/* ---- generic (data-driven) verb handlers ---- */

void engine_look(World *w) {
    Room *r = world_get_room(w, w->current_room);
    r->visited = false; /* force long_desc on explicit "look" */
    engine_describe_room(w, w->current_room);
}

static void do_look(World *w) { engine_look(w); }

static void do_inventory(World *w) {
    bool any = false;
    for (int i = 0; i < w->n_objects; i++) {
        if (w->objects[i].location == INVENTORY) {
            const Object *o = &w->objects[i];
            io_speak(o->title[0] ? o->title : o->name);
            any = true;
        }
    }
    if (!any) io_speak(w->replies[REPLY_CARRYING_NOTHING]);
}

static void do_take(World *w, const char *noun) {
    Object *o = world_find_object_in_room(w, w->current_room, noun);
    if (!o) { io_speak(w->replies[REPLY_NOT_HERE]); return; }
    if (!o->takeable) { io_speak(w->replies[REPLY_CANT_TAKE]); return; }
    o->location = INVENTORY;
    io_speak(w->replies[REPLY_TAKEN]);
}

static void do_drop(World *w, const char *noun) {
    Object *o = world_find_object_in_inventory(w, noun);
    if (!o) { io_speak(w->replies[REPLY_NOT_CARRYING]); return; }
    o->location = w->current_room;
    io_speak(w->replies[REPLY_DROPPED]);
}

/* Evaluates one exit's condition. False means "this rule doesn't
 * fire" - try_movement moves on to the next exit rather than
 * treating that as a blocked/failed move (see Exit's doc comment
 * in world.h for why). */
static bool eval_condition(World *w, Exit *e) {
    switch (e->cond_type) {
    case COND_NONE:
        return true;
    case COND_FLAG:
        return w->flags[e->cond_arg1] != 0;
    case COND_CARRY: {
        Object *o = world_get_object(w, e->cond_arg1);
        return o && o->location == INVENTORY;
    }
    case COND_WITH: {
        Object *o = world_get_object(w, e->cond_arg1);
        return o && (o->location == INVENTORY || o->location == w->current_room);
    }
    case COND_PCT:
        return (rand() % 100) < e->cond_arg1;
    case COND_NOT_STATE: {
        Object *o = world_get_object(w, e->cond_arg1);
        return o && o->current_state != e->cond_arg2;
    }
    }
    return true;
}

/* Executes an exit whose verb+condition already matched. Always
 * "succeeds" in the sense of consuming the command - what it does
 * (move, speak, dispatch to a hook) is not the caller's concern. */
static void fire_exit(World *w, Exit *e) {
    switch (e->action) {
    case ACTION_GOTO: {
        RoomId to = move_hook ? move_hook(w, w->current_room, e->dest) : e->dest;
        if (to < 0 || to >= w->n_rooms) return;   /* the content stopped it, and said why */
        w->current_room = to;
        engine_describe_room(w, w->current_room);
        return;
    }
    case ACTION_SPEAK:
        io_speak(world_get_message(w, e->message));
        return;
    case ACTION_SPECIAL:
        if (!try_special(w, e->special))
            io_speak(w->replies[REPLY_NOTHING_HAPPENS]);
        return;
    }
}

/* Two exits from one rule: same outcome, same condition (a rule with
 * several verbs is stored as one Exit per verb). */
static bool same_rule(const Exit *a, const Exit *b) {
    return a->action == b->action && a->dest == b->dest && a->message == b->message &&
           a->special == b->special && a->cond_type == b->cond_type &&
           a->cond_arg1 == b->cond_arg1 && a->cond_arg2 == b->cond_arg2;
}

/* Shared by try_movement (match == the parsed verb) and try_forced
 * (match == VERB_FORCED). open-adventure's rule, exactly: find the
 * first exit for the verb; if its condition fails, go on to the next
 * exit that is a different rule - whatever verb that one lists - and
 * so on. A list like "east: if carrying the gold, say you can't; then
 * (any verb) go up the steps" reads that way, and conditional and
 * random passages fall through to whatever follows them. */
static bool try_exits(World *w, VerbId match) {
    Room *r = world_get_room(w, w->current_room);
    int i = 0;
    while (i < r->n_exits && r->exits[i].verb != match) i++;
    while (i < r->n_exits) {
        Exit *e = &r->exits[i];
        if (eval_condition(w, e)) {
            fire_exit(w, e);
            return true;
        }
        int next = i + 1;
        while (next < r->n_exits && same_rule(&r->exits[next], e)) next++;
        i = next;
    }
    return false;
}

static bool try_movement(World *w, VerbId verb) {
    return try_exits(w, verb);
}

/* Does exit e lead to room `to` - directly, or through a forced room
 * (a ledge you slide down) that sends you on there? */
static bool leads_to(World *w, const Exit *e, RoomId to) {
    if (e->action != ACTION_GOTO) return false;
    if (e->dest == to) return true;
    Room *via = world_get_room(w, e->dest);
    if (!via || !via->forced) return false;
    for (int i = 0; i < via->n_exits; i++)
        if (via->exits[i].action == ACTION_GOTO && via->exits[i].dest == to) return true;
    return false;
}

/* "back", as open-adventure does it: find a verb that leads from here
 * to the previous room and make that move, conditions and all. Whether
 * a place allows it, and what to say when it can't, is the content's
 * business (see engine.h). */
BackResult engine_go_back(World *w) {
    RoomId to = w->previous_room;
    if (to < 0 || to == w->current_room) return BACK_FORGOTTEN;
    Room *r = world_get_room(w, w->current_room);
    for (int i = 0; i < r->n_exits; i++) {
        Exit *e = &r->exits[i];
        if (e->verb == VERB_FORCED || !leads_to(w, e, to)) continue;
        return try_movement(w, e->verb) ? BACK_MOVED : BACK_NO_ROUTE;
    }
    return BACK_NO_ROUTE;
}

/* A forced room (see Room.forced in world.h) has no real choice, so
 * this is called instead of reading input at all - see engine_turn. */
static bool try_forced(World *w) {
    return try_exits(w, VERB_FORCED);
}

/* A generic verb's canonical `name` isn't necessarily the word the
 * engine recognizes it by - open-adventure's data names the "look"
 * action group by its shortest synonym ("l"), for instance - so
 * builtin dispatch has to check the whole word/synonym list rather
 * than just vptr->name. */
static bool verb_is(Verb *v, const char *word) {
    if (world_word_eq(v->name, word)) return true;
    for (int i = 0; i < v->n_synonyms; i++)
        if (world_word_eq(v->synonyms[i], word)) return true;
    return false;
}

/* ---- parsing ---- */

static VerbId parse_verb(World *w, const char *word) {
    Verb *v = world_find_verb(w, word);
    return v ? v->id : -1;
}

/* The parser is two-word (verb, then optional noun), so an article
 * would take the noun's slot: "take the lamp" would look for an object
 * called "the". Skipping articles costs nothing for typed input and
 * matters for spoken input, where people say them without thinking.
 * English-only, like every message the engine prints itself. Input
 * arrives lowercased (io_listen's contract), so strcmp is enough. */
static bool is_article(const char *word) {
    return strcmp(word, "the") == 0 || strcmp(word, "a") == 0 ||
           strcmp(word, "an") == 0;
}

/* First two non-article words of `line` into verb_word/noun_word
 * (each MAX_NAME_LEN, left empty if absent). */
static void split_command(const char *line, char *verb_word, char *noun_word) {
    char *slots[2] = { verb_word, noun_word };
    int filled = 0;
    const char *p = line;
    while (filled < 2) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        int len = 0;
        while (p[len] && p[len] != ' ' && p[len] != '\t') len++;
        char word[MAX_NAME_LEN];
        snprintf(word, sizeof word, "%.*s", len, p);
        p += len;
        if (!is_article(word)) strcpy(slots[filled++], word);
    }
}

/* "go north", "walk south": a verb that moved nobody, followed by a
 * word that would. Tried only after hooks and the verb's own exits, so
 * content can still give "go" (or anything) a meaning of its own, and
 * never for the engine's built-in verbs: "take north" stays nonsense,
 * and "look road" (a misheard "look around") must not walk anywhere. */
static bool try_verb_then_direction(World *w, Verb *v, const char *noun_word) {
    if (!noun_word[0] || verb_is(v, "take") || verb_is(v, "drop") ||
        verb_is(v, "look") || verb_is(v, "inventory")) return false;
    VerbId dir = parse_verb(w, noun_word);
    return dir != -1 && try_movement(w, dir);
}

/* ---- suggestions (see io_suggest in io.h) ---- */

#define MAX_SUGGESTIONS  (MAX_OBJECTS + MAX_EXITS + 2)
#define SUGGESTION_LEN   1024   /* a few verbs' worth of synonyms */

/* Append "|name|syn|syn..." to out (SUGGESTION_LEN bytes), or start it
 * with "kind:" if empty. Silently stops at the buffer's end: a cut-off
 * synonym list only means fewer ways to say the same thing. */
static void append_words(char *out, const char *kind, const char *name,
                         const char (*syns)[MAX_NAME_LEN], int n_syns) {
    size_t len = strlen(out);
    if (len == 0) len = (size_t)snprintf(out, SUGGESTION_LEN, "%s:%s", kind, name);
    else len += (size_t)snprintf(out + len, SUGGESTION_LEN - len, "|%s", name);
    for (int i = 0; i < n_syns && len < SUGGESTION_LEN; i++)
        len += (size_t)snprintf(out + len, SUGGESTION_LEN - len, "|%s", syns[i]);
}

static void format_suggestion(char *out, const char *kind, const char *name,
                              const char (*syns)[MAX_NAME_LEN], int n_syns) {
    out[0] = '\0';
    append_words(out, kind, name, syns, n_syns);
}

/* One "go:" item per place you can actually get to from here, carrying
 * every word that leads there ("west|road|up|hill..."), so a list can
 * show one word per destination rather than five synonyms for one walk.
 * A verb counts by its first exit rule (the usual outcome); verbs whose
 * rule only prints a message ("you can't go that way") are left out,
 * since they don't take you anywhere. */
static int offer_exits(World *w, char (*pool)[SUGGESTION_LEN], int n, int max) {
    Room *r = world_get_room(w, w->current_room);
    if (!r) return n;
    int first_n = n;
    RoomId group_dest[MAX_EXITS];
    bool seen[MAX_VERBS] = { false };
    for (int i = 0; i < r->n_exits && n < max; i++) {
        Exit *e = &r->exits[i];
        VerbId v = e->verb;
        if (v < 0 || v >= w->n_verbs || seen[v]) continue; /* forced, or decided already */
        seen[v] = true;
        if (e->action == ACTION_SPEAK) continue;
        RoomId dest = e->action == ACTION_GOTO ? e->dest : -100 - i; /* specials: own group */
        int g = first_n;
        while (g < n && group_dest[g - first_n] != dest) g++;
        if (g == n) { pool[n][0] = '\0'; group_dest[n - first_n] = dest; n++; }
        Verb *vp = &w->verbs[v];
        append_words(pool[g], "go", vp->name, vp->synonyms, vp->n_synonyms);
    }
    return n;
}

/* Everything the player could try here: take what's lying around, drop
 * what's carried, every way out, and the built-in look/inventory. No
 * judgement about what the player is supposed to know yet - io.h leaves
 * that to the front end. */
static void offer_suggestions(World *w) {
    static char pool[MAX_SUGGESTIONS][SUGGESTION_LEN];
    static const char *items[MAX_SUGGESTIONS];
    int n = 0;

    for (int i = 0; i < w->n_objects && n < MAX_SUGGESTIONS; i++) {
        Object *o = &w->objects[i];
        if (o->location == w->current_room && !o->scenery && o->takeable)
            format_suggestion(pool[n++], "take", o->name, o->synonyms, o->n_synonyms);
        else if (o->location == INVENTORY)
            format_suggestion(pool[n++], "drop", o->name, o->synonyms, o->n_synonyms);
    }

    n = offer_exits(w, pool, n, MAX_SUGGESTIONS);

    /* Scripted actions on something here or carried ("wave rod",
     * "unlock grate"): "use:verb|syn...;object|syn...". */
    int n_acts;
    const ScriptAction *acts = script_actions(&n_acts);
    for (int i = 0; i < n_acts && n < MAX_SUGGESTIONS; i++) {
        ObjectId o = acts[i].object;
        if (o < 0 || (w->objects[o].location != w->current_room &&
                      w->objects[o].location != INVENTORY)) continue;
        Verb *vp = &w->verbs[acts[i].verb];
        Object *op = &w->objects[o];
        pool[n][0] = '\0';
        append_words(pool[n], "use", vp->name, vp->synonyms, vp->n_synonyms);
        size_t len = strlen(pool[n]);
        len += (size_t)snprintf(pool[n] + len, SUGGESTION_LEN - len, ";%s", op->name);
        for (int k = 0; k < op->n_synonyms && len < SUGGESTION_LEN; k++)
            len += (size_t)snprintf(pool[n] + len, SUGGESTION_LEN - len, "|%s", op->synonyms[k]);
        n++;
    }

    if (n + 2 <= MAX_SUGGESTIONS) {
        snprintf(pool[n++], SUGGESTION_LEN, "say:look");
        snprintf(pool[n++], SUGGESTION_LEN, "say:inventory");
    }
    for (int i = 0; i < n; i++) items[i] = pool[i];
    io_suggest(items, n);
}

/* Save at the start of every turn, so closing the page (or a locked
 * phone, a call) loses at most the command being spoken. Not while a
 * script waits on an answer: a paused coroutine can't be saved, so the
 * save from the turn before stands. */
/* Before each prompt: if you've moved since the last one, the room you
 * were in becomes where "back" leads. Not while a script is asking
 * something (dying in the void is not a room to go back to). */
static void note_room(World *w) {
    if (script_waiting() || w->current_room == w->prompt_room) return;
    w->previous_room = w->prompt_room;
    w->prompt_room = w->current_room;
}

static char last_save[32768];
static bool have_save = false;

static void autosave(World *w) {
    if (script_waiting()) return;
    have_save = engine_save(w, last_save, sizeof last_save);
    if (have_save) io_save_state(last_save);
}

bool engine_rewind(World *w) {
    return have_save && engine_restore(w, last_save);
}

bool engine_turn(World *w) {
    /* A forced room (pit falls, magic-word landing spots, ...) offers
     * no real choice, so - matching open-adventure - we don't even
     * prompt for input here; whatever's typed next is for the room
     * we land in. */
    if (world_get_room(w, w->current_room)->forced) {
        try_forced(w);
        w->turn_count++;
        run_turn_hooks(w);
        return !w->game_over;
    }

    offer_suggestions(w);
    note_room(w);
    autosave(w);
    char line[MAX_TEXT_LEN];
    if (!io_listen(line, sizeof line)) return false;

    /* A script asked the player something (ask()): this line is its
     * answer ("yes"), not a new command. */
    if (script_waiting()) {
        script_answer(w, line);
        w->turn_count++;
        run_turn_hooks(w);
        return !w->game_over;
    }

    char verb_word[MAX_NAME_LEN] = {0};
    char noun_word[MAX_NAME_LEN] = {0};
    split_command(line, verb_word, noun_word);

    if (verb_word[0] == '\0') {
        io_speak(w->replies[REPLY_NOT_HEARD]);
        return true;
    }

    if (strcmp(verb_word, "quit") == 0) return false;

    VerbId verb = parse_verb(w, verb_word);
    if (verb == -1) {
        /* An object's name on its own ("lamp"): ask what to do with it. */
        if (!noun_word[0] && world_find_object_anywhere(w, verb_word)) {
            char reply[MAX_TEXT_LEN];
            snprintf(reply, sizeof reply, w->replies[REPLY_WHAT_DO], verb_word);
            io_speak(reply);
        } else {
            io_speak(w->replies[REPLY_UNKNOWN_WORD]);
        }
        return true;
    }

    Object *obj = noun_word[0]
        ? world_find_object_in_room(w, w->current_room, noun_word)
        : NULL;
    if (!obj && noun_word[0])
        obj = world_find_object_in_inventory(w, noun_word);

    ObjectId obj_id = obj ? obj->id : -1;

    /* special-case puzzle hooks get first refusal: C hooks, then
     * scripted actions (script.h), both ahead of movement and the
     * built-in verbs so either can take over "take bird" */
    if (try_hooks(w, verb, obj_id) ||
        script_try_action(w, verb, obj_id, verb_word, noun_word)) {
        w->turn_count++;
        run_turn_hooks(w);
        return !w->game_over;
    }

    /* generic movement (direction verbs match room exits) */
    if (try_movement(w, verb) ||
        try_verb_then_direction(w, &w->verbs[verb], noun_word)) {
        w->turn_count++;
        run_turn_hooks(w);
        return !w->game_over;
    }

    /* A way of moving that doesn't lead anywhere from here. */
    if (w->verbs[verb].motion) {
        if (!no_exit_hook || !no_exit_hook(w, verb)) io_speak(w->replies[REPLY_NO_WAY]);
        w->turn_count++;
        run_turn_hooks(w);
        return !w->game_over;
    }

    /* generic built-in verbs */
    Verb *vptr = &w->verbs[verb];
    if (verb_is(vptr, "look"))             do_look(w);
    else if (verb_is(vptr, "inventory"))   do_inventory(w);
    else if (verb_is(vptr, "take"))        do_take(w, noun_word);
    else if (verb_is(vptr, "drop"))        do_drop(w, noun_word);
    else if (vptr->default_message[0])     io_speak(vptr->default_message);
    else io_speak(w->replies[REPLY_NOTHING_HAPPENS]);

    w->turn_count++;
    run_turn_hooks(w);
    return !w->game_over;
}
