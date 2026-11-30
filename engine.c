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

static TurnHook turn_hooks[MAX_TURN_HOOKS], move_hooks[MAX_TURN_HOOKS];
static int n_turn_hooks = 0, n_move_hooks = 0;
static TurnHook script_turn_hook = NULL, script_move_hook = NULL, script_prompt_hook = NULL;

/* What the command being carried out asked for afterwards. */
enum { PHASE_NONE, PHASE_TOP, PHASE_MOVE };
static int requested = PHASE_NONE;
static bool cancelled = false;

static VerbId pending_verb = -1;
static char pending_noun[MAX_NAME_LEN];   /* "food" - "What do you want to do with the food?" */
void engine_expect_object(VerbId verb) { pending_verb = verb; }
void engine_moved(void) { requested = PHASE_MOVE; }
void engine_redescribe(void) { if (requested == PHASE_NONE) requested = PHASE_TOP; }
void engine_cancel_command(void) { cancelled = true; }

void engine_init(World *w) {
    (void)w;
    n_hooks = 0;
    n_specials = 0;
    n_turn_hooks = n_move_hooks = 0;
}

/* open-adventure's linear congruential generator (misc.c), exactly. */
#define LCG_A 1093L
#define LCG_C 221587L
#define LCG_M 1048576L

void engine_seed(World *w, long seed) {
    w->rng = seed % LCG_M;
    if (w->rng < 0) w->rng += LCG_M;
}

int engine_random(World *w, int range) {
    long x = w->rng;
    w->rng = (LCG_A * w->rng + LCG_C) % LCG_M;
    return (int)(range * x / LCG_M);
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

void engine_register_move_hook(TurnHook fn) {
    if (n_move_hooks >= MAX_TURN_HOOKS) return;
    move_hooks[n_move_hooks++] = fn;
}

void engine_set_script_hooks(TurnHook turn, TurnHook move, TurnHook prompt) {
    script_turn_hook = turn;
    script_move_hook = move;
    script_prompt_hook = prompt;
}

static DescribeHook describe_hook = NULL;
static ObjectTextHook object_text_hook = NULL;
void engine_set_object_text_hook(ObjectTextHook fn) { object_text_hook = fn; }
static RewordHook reword_hook = NULL;
void engine_set_reword_hook(RewordHook fn) { reword_hook = fn; }
static MoveHook move_hook = NULL;
static NoExitHook no_exit_hook = NULL;

void engine_set_describe_hook(DescribeHook fn) { describe_hook = fn; }
void engine_set_move_hook(MoveHook fn) { move_hook = fn; }
void engine_set_no_exit_hook(NoExitHook fn) { no_exit_hook = fn; }

static void run_turn_hooks(World *w) {
    for (int i = 0; i < n_turn_hooks; i++) turn_hooks[i](w);
    if (script_turn_hook) script_turn_hook(w);
}

/* Stops at a death: while a script is asking about it, or the game is
 * over, nothing else should happen this turn. */
static bool run_move_hooks(World *w) {
    for (int i = 0; i < n_move_hooks; i++) {
        move_hooks[i](w);
        if (w->game_over || script_waiting()) return false;
    }
    if (script_move_hook) script_move_hook(w);
    return !w->game_over && !script_waiting();
}

void engine_describe_room(World *w, RoomId id) {
    Room *r = world_get_room(w, id);
    if (!r) return;
    if (describe_hook && describe_hook(w, id, 0)) return;  /* the content said it (darkness) */

    /* Forced-move rooms (Room.forced) can have no text at all: they're
     * just a branch point in the travel data. Say nothing for them. */
    bool full = w->brevity > 0 ? r->visits % w->brevity == 0 : r->visits == 0;
    const char *desc = full || !r->short_desc[0] ? r->long_desc : r->short_desc;
    if (desc[0]) io_speak(desc);
    if (describe_hook) describe_hook(w, id, 1);
    r->visits++;

    /* What's here, most recently put down first. */
    Object *list[MAX_OBJECTS];
    int n = 0;
    for (int i = 0; i < w->n_objects; i++) {
        Object *o = &w->objects[i];
        if (!world_object_at(o, id) || o->scenery) continue;
        int k = n++;
        while (k > 0 && list[k - 1]->placed < o->placed) { list[k] = list[k - 1]; k--; }
        list[k] = o;
    }
    for (int i = 0; i < n; i++) {
        const char *odesc = world_object_desc(list[i]);
        char line[MAX_TEXT_LEN];
        if (odesc[0] && object_text_hook && object_text_hook(w, list[i]->id, odesc, line, sizeof line))
            odesc = line;
        if (odesc[0]) io_speak(odesc); /* some states are deliberately undescribed */
        list[i]->seen = true;
    }
}

/* ---- generic (data-driven) verb handlers ---- */

void engine_look(World *w) {
    Room *r = world_get_room(w, w->current_room);
    r->visits = 0; /* the long description on an explicit "look" */
    engine_describe_room(w, w->current_room);
}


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
    world_place(w, o, INVENTORY);
    io_speak(w->replies[REPLY_TAKEN]);
}

static void do_drop(World *w, const char *noun) {
    Object *o = world_find_object_in_inventory(w, noun);
    if (!o) { io_speak(w->replies[REPLY_NOT_CARRYING]); return; }
    world_place(w, o, w->current_room);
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
        return engine_random(w, 100) < e->cond_arg1;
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
        w->current_room = to;   /* described after the move hooks (engine_turn) */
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

/* The rooms "back" and a death look to, shifted on each move. */
static void note_move(World *w) {
    w->previous_room2 = w->previous_room;
    w->previous_room = w->current_room;
}

/* "back", as open-adventure's playermove() does it: to the room before
 * your last move (or the one before that, if the last was only passed
 * through), by the first exit from here leading straight there - or
 * else the last one that leads there through a room you'd only pass
 * through. Then that move, conditions and all. `refuse`: the content
 * says not here (a maze); the rooms are noted all the same. */
BackResult engine_go_back(World *w, bool refuse) {
    RoomId to = w->previous_room;
    Room *was = world_get_room(w, to);
    if (was && was->forced) to = w->previous_room2;
    note_move(w);
    if (refuse) return BACK_REFUSED;
    if (to == w->current_room) return BACK_FORGOTTEN;
    Room *r = world_get_room(w, w->current_room);
    VerbId direct = -1, via = -1;
    for (int i = 0; i < r->n_exits && direct < 0; i++) {
        Exit *e = &r->exits[i];
        if (e->verb == VERB_FORCED || e->action != ACTION_GOTO) continue;
        if (e->dest == to) direct = e->verb;
        else if (leads_to(w, e, to)) via = e->verb;
    }
    VerbId verb = direct >= 0 ? direct : via;
    if (verb < 0) return BACK_NO_ROUTE;
    try_exits(w, verb);
    return BACK_MOVED;
}

/* A forced room (see Room.forced in world.h) has no real choice, so
 * this is called instead of reading input at all - see engine_turn. */
static bool try_forced(World *w) {
    note_move(w);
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
static char last_save[32768];
static bool have_save = false;

static void autosave(World *w) {
    if (script_waiting()) return;
    have_save = engine_save(w, last_save, sizeof last_save);
    if (have_save) io_save_state(last_save);
}

/* The dice keep rolling across a rewind: put back after a death, the
 * same move shouldn't be bound to end the same way. */
bool engine_rewind(World *w) {
    long rng = w->rng;
    bool ok = have_save && engine_restore(w, last_save);
    w->rng = rng;
    return ok;
}

/* After a command: if it was a move, the move hooks (dwarves, death)
 * and then the room described; forced rooms are passed through the
 * same way (open-adventure's do_move / describe loop). A death being
 * asked about stops it. */
static void finish_command(World *w, int phase) {
    if (script_waiting()) return;   /* dead and being asked about it: nothing moves yet */
    if (phase == PHASE_MOVE && !run_move_hooks(w)) return;
    if (phase != PHASE_NONE) engine_describe_room(w, w->current_room);
    for (int guard = 0; guard < 16 && !w->game_over && !script_waiting() &&
                        world_get_room(w, w->current_room)->forced; guard++) {
        if (!try_forced(w)) break;
        if (!run_move_hooks(w)) return;
        engine_describe_room(w, w->current_room);
    }
}

/* A reply with the word said in place of its "%s" (if it has one). Not
 * printf: a reply is content, and only that one blank is meant. */
static void say_reply(World *w, ReplyId id, const char *word) {
    char out[MAX_TEXT_LEN];
    const char *r = w->replies[id], *blank = strstr(r, "%s");
    if (!blank) { io_speak(r); return; }
    snprintf(out, sizeof out, "%.*s%s%s", (int)(blank - r), r, word, blank + 2);
    io_speak(out);
}

/* The command, once its words are known: hooks and scripts first, then
 * moving, then the built-in verbs. Returns what should follow. */
static int carry_out(World *w, VerbId verb, const char *verb_word, char *noun_word) {
    /* Two words, as the original reads them. After another verb, a
     * second word that's a verb, not a thing, means the second ("take
     * north", "say xyzzy", "find foo"); one that's no word at all is
     * answered as such - unless the verb takes any word ("say hello").
     * (A way of moving ignores its second word - below, once scripts
     * have had a look: "enter water".) */
    Verb *v = &w->verbs[verb];
    if (noun_word[0] && !v->motion && !world_find_object_anywhere(w, noun_word)) {
        VerbId second = parse_verb(w, noun_word);
        if (second != -1) {
            char word[MAX_NAME_LEN];
            strcpy(word, noun_word);
            noun_word[0] = '\0';
            return carry_out(w, second, word, noun_word);
        }
        if (!v->takes_text) {
            say_reply(w, REPLY_UNKNOWN_WORD, noun_word);
            return PHASE_NONE;
        }
    }
    Object *obj = noun_word[0] ? world_find_object_here(w, w->current_room, noun_word) : NULL;
    ObjectId obj_id = obj ? obj->id : -1;

    /* special-case puzzle hooks get first refusal: C hooks, then
     * scripted actions (script.h), both ahead of movement and the
     * built-in verbs so either can take over "take bird" */
    requested = PHASE_NONE;
    if (try_hooks(w, verb, obj_id) ||
        script_try_action(w, verb, obj_id, verb_word, noun_word))
        return requested;

    /* Moving - whether or not there's a way that way. */
    if (w->verbs[verb].motion) {
        noun_word[0] = '\0';      /* "north lamp" goes north, "look road" looks */
        note_move(w);
        if (try_movement(w, verb)) return PHASE_MOVE;
        if (!no_exit_hook || !no_exit_hook(w, verb)) io_speak(w->replies[REPLY_NO_WAY]);
        return PHASE_MOVE;
    }

    /* generic built-in verbs */
    Verb *vptr = &w->verbs[verb];
    if (verb_is(vptr, "look")) {
        w->rooms[w->current_room].visits = 0;
        return PHASE_TOP;
    }
    if (verb_is(vptr, "quit")) {
        w->game_over = true;
        return PHASE_NONE;
    }
    if (verb_is(vptr, "inventory"))        do_inventory(w);
    else if (verb_is(vptr, "take"))        do_take(w, noun_word);
    else if (verb_is(vptr, "drop"))        do_drop(w, noun_word);
    else if (vptr->default_message[0])     io_speak(vptr->default_message);
    else io_speak(w->replies[REPLY_NOTHING_HAPPENS]);
    return PHASE_NONE;
}


/* Words to a verb: as said, the object first ("lamp light"), or as the
 * content rewords it ("water plant" -> "pour water"). -1 if none. */
static VerbId parse_words(World *w, char *verb_word, char *noun_word) {
    VerbId verb = parse_verb(w, verb_word);
    if (verb == -1 && noun_word[0] && world_find_object_anywhere(w, verb_word) &&
        parse_verb(w, noun_word) != -1) {
        char t[MAX_NAME_LEN];
        strcpy(t, verb_word);
        strcpy(verb_word, noun_word);
        strcpy(noun_word, t);
        verb = parse_verb(w, verb_word);
    }
    if (verb == -1 && reword_hook) {
        char line2[MAX_TEXT_LEN];
        if (reword_hook(w, verb_word, noun_word, line2, sizeof line2)) {
            verb_word[0] = noun_word[0] = '\0';
            split_command(line2, verb_word, noun_word);
            verb = parse_verb(w, verb_word);
        }
    }
    return verb;
}

bool engine_turn(World *w) {
    offer_suggestions(w);
    if (!script_waiting() && script_prompt_hook) script_prompt_hook(w);
    autosave(w);
    char line[MAX_TEXT_LEN];
    if (!io_listen(line, sizeof line)) return false;

    /* A script asked the player something (ask()): this line is its
     * answer ("yes"), not a new command. */
    if (script_waiting()) {
        requested = PHASE_NONE;
        script_answer(w, line);
        finish_command(w, requested);
        return !w->game_over;
    }

    char verb_word[MAX_NAME_LEN] = {0};
    char noun_word[MAX_NAME_LEN] = {0};
    split_command(line, verb_word, noun_word);
    if (verb_word[0] == '\0') {
        io_speak(w->replies[REPLY_NOT_HEARD]);
        return true;
    }
    /* Every command counts, understood or not; the turn hooks (the lamp
     * burning down, the cave closing) come before it's carried out, and
     * may make it moot. */
    w->turn_count++;
    script_set_command(verb_word, noun_word);
    cancelled = false;
    requested = PHASE_NONE;
    run_turn_hooks(w);
    if (w->game_over) return false;
    if (cancelled || script_waiting()) {
        finish_command(w, requested);
        return !w->game_over;
    }

    /* "Get what?" - "food": the word answers the question. */
    VerbId pending = pending_verb;
    pending_verb = -1;
    if (pending >= 0 && !noun_word[0] && world_find_object_anywhere(w, verb_word) &&
        parse_verb(w, verb_word) == -1) {
        strcpy(noun_word, verb_word);
        snprintf(verb_word, MAX_NAME_LEN, "%s", w->verbs[pending].name);
    }
    /* ...and the other way round: "food" - "What do you want to do with
     * the food?" - "get". */
    char held[MAX_NAME_LEN];
    snprintf(held, sizeof held, "%s", pending_noun);
    pending_noun[0] = '\0';
    if (held[0] && !noun_word[0] && parse_verb(w, verb_word) != -1)
        strcpy(noun_word, held);

    VerbId verb = parse_words(w, verb_word, noun_word);
    if (verb == -1) {
        /* An object's name, not a verb ("lamp"): ask what to do with it. */
        if (world_find_object_anywhere(w, verb_word)) {
            say_reply(w, REPLY_WHAT_DO, verb_word);
            if (!noun_word[0]) snprintf(pending_noun, sizeof pending_noun, "%s", verb_word);
        } else {
            say_reply(w, REPLY_UNKNOWN_WORD, verb_word);
        }
        return true;
    }

    finish_command(w, carry_out(w, verb, verb_word, noun_word));
    return !w->game_over;
}
