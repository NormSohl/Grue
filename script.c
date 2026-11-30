#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "script.h"
#include "script_world.h"
#include "engine.h"
#include "io.h"
#include "third_party/lua/lua.h"
#include "third_party/lua/lauxlib.h"
#include "third_party/lua/lualib.h"

/* One Lua state for the whole game; scripts are content for one World. */
static lua_State *L = NULL;
static World *world = NULL;

/* The words of the command a script is handling (noun(), verb_word()). */
static const char *cur_verb_word = "", *cur_noun_word = "";

#define MAX_SCRIPT_ACTIONS 128
static ScriptAction actions[MAX_SCRIPT_ACTIONS];
static int n_actions = 0;

/* A coroutine parked in ask(), waiting for the player's answer
 * (a registry reference, or LUA_NOREF). */
static int waiting_ref = LUA_NOREF;

static void report(void) {
    fprintf(stderr, "script error: %s\n", lua_tostring(L, -1));
    lua_pop(L, 1);
}

/* ---- argument helpers ---- */

static ObjectId arg_object(lua_State *s, int i) {
    lua_Integer o = luaL_checkinteger(s, i);
    luaL_argcheck(s, o >= 0 && o < world->n_objects, i, "no such object");
    return (ObjectId)o;
}

static RoomId arg_room(lua_State *s, int i) {
    lua_Integer r = luaL_checkinteger(s, i);
    luaL_argcheck(s, r == INVENTORY || r == NOWHERE || (r >= 0 && r < world->n_rooms),
                  i, "no such room");
    return (RoomId)r;
}

/* ---- the API scripts see ---- */

/* say(text) or say(message_id) */
static int l_say(lua_State *s) {
    if (lua_type(s, 1) == LUA_TNUMBER)
        io_speak(world_get_message(world, (int)luaL_checkinteger(s, 1)));
    else
        io_speak(luaL_checkstring(s, 1));
    return 0;
}

static int l_carrying(lua_State *s) {
    lua_pushboolean(s, world->objects[arg_object(s, 1)].location == INVENTORY);
    return 1;
}

/* at(obj): lying in the current room. here(obj): at, or carried -
 * open-adventure's HERE(), what most puzzles mean by "is it here". */
static int l_at(lua_State *s) {
    lua_pushboolean(s, world_object_at(&world->objects[arg_object(s, 1)], world->current_room));
    return 1;
}

static int l_here(lua_State *s) {
    const Object *o = &world->objects[arg_object(s, 1)];
    lua_pushboolean(s, world_object_at(o, world->current_room) || o->location == INVENTORY);
    return 1;
}

/* also_at(obj) / set_also_at(obj, room | NOWHERE): its second room. */
static int l_also_at(lua_State *s) {
    lua_pushinteger(s, world->objects[arg_object(s, 1)].also_at);
    return 1;
}

static int l_set_also_at(lua_State *s) {
    RoomId r = arg_room(s, 2);
    luaL_argcheck(s, r != INVENTORY, 2, "a second room, or NOWHERE");
    world->objects[arg_object(s, 1)].also_at = r;
    return 0;
}

/* seen(obj): described to the player yet (a treasure found). */
static int l_seen(lua_State *s) {
    lua_pushboolean(s, world->objects[arg_object(s, 1)].seen);
    return 1;
}

static int l_set_seen(lua_State *s) {
    world->objects[arg_object(s, 1)].seen = lua_toboolean(s, 2);
    return 0;
}

/* title(obj): how inventory names it ("Brass lantern"). */
static int l_title(lua_State *s) {
    const Object *o = &world->objects[arg_object(s, 1)];
    lua_pushstring(s, o->title[0] ? o->title : o->name);
    return 1;
}

/* message(id): a message's text, for one with blanks to fill in
 * ("I see no %s here.") - say(message(MSG_NO_SEE):format(word)). */
static int l_message(lua_State *s) {
    lua_pushstring(s, world_get_message(world, (int)luaL_checkinteger(s, 1)));
    return 1;
}

/* state_desc(obj, n): how the object looks in state n (the room line). */
static int l_state_desc(lua_State *s) {
    Object *o = &world->objects[arg_object(s, 1)];
    lua_Integer n = luaL_checkinteger(s, 2);
    luaL_argcheck(s, n >= 0 && n < o->n_states, 2, "no such state");
    lua_pushstring(s, o->state_desc[n]);
    return 1;
}

static int l_scenery(lua_State *s) {
    lua_pushboolean(s, world->objects[arg_object(s, 1)].scenery);
    return 1;
}

static int l_takeable(lua_State *s) {
    lua_pushboolean(s, world->objects[arg_object(s, 1)].takeable);
    return 1;
}

/* object_count(): objects are numbered 0 .. object_count() - 1. */
static int l_object_count(lua_State *s) {
    lua_pushinteger(s, world->n_objects);
    return 1;
}

/* exits(room): the room's travel rules, in order, one entry per verb as
 * the engine keeps them: { verb = V, go = room | say = message |
 * special = n, tags = { name = true, ... } } (no verb = forced). What a
 * character needs to find its own way around - the dwarves. */
static int l_exits(lua_State *s) {
    RoomId r = arg_room(s, 1);
    luaL_argcheck(s, r >= 0, 1, "not a room");
    const Room *room = &world->rooms[r];
    lua_createtable(s, room->n_exits, 0);
    for (int i = 0; i < room->n_exits; i++) {
        const Exit *e = &room->exits[i];
        lua_createtable(s, 0, 3);
        if (e->verb >= 0) { lua_pushinteger(s, e->verb); lua_setfield(s, -2, "verb"); }
        if (e->action == ACTION_GOTO) lua_pushinteger(s, e->dest);
        else lua_pushinteger(s, e->action == ACTION_SPEAK ? e->message : e->special);
        lua_setfield(s, -2, e->action == ACTION_GOTO ? "go" : e->action == ACTION_SPEAK ? "say" : "special");
        lua_newtable(s);
        for (int t = 0; t < world->n_tags; t++) {
            if (!world_has_tag(e->tags, t)) continue;
            lua_pushboolean(s, 1);
            lua_setfield(s, -2, world->tag_names[t]);
        }
        lua_setfield(s, -2, "tags");
        lua_rawseti(s, -2, i + 1);
    }
    return 1;
}

/* previous_rooms(): where you were before the last move, and the one
 * before that (World.previous_room/previous_room2; -1 if none). */
static int l_previous_rooms(lua_State *s) {
    lua_pushinteger(s, world->previous_room);
    lua_pushinteger(s, world->previous_room2);
    return 2;
}

/* turns(): commands so far. */
static int l_turns(lua_State *s) {
    lua_pushinteger(s, world->turn_count);
    return 1;
}

/* pct(n): true n percent of the time - the engine's own dice, the same
 * the travel rules roll (so a test that fixes rand() fixes these too). */
static int l_pct(lua_State *s) {
    lua_pushboolean(s, engine_random(world, 100) < luaL_checkinteger(s, 1));
    return 1;
}

/* random(n): 0..n-1, from the same dice as pct() (the original's
 * randrange). */
static int l_random(lua_State *s) {
    lua_Integer n = luaL_checkinteger(s, 1);
    luaL_argcheck(s, n > 0, 1, "needs a positive range");
    lua_pushinteger(s, engine_random(world, (int)n));
    return 1;
}

/* forced(room): a room you only pass through (Room.forced). */
static int l_forced(lua_State *s) {
    RoomId r = arg_room(s, 1);
    lua_pushboolean(s, r >= 0 && world->rooms[r].forced);
    return 1;
}

/* verb_reply(verb): the verb's own canned reply ("" if none) - what to
 * say when a script has nothing special for it. */
static int l_verb_reply(lua_State *s) {
    lua_Integer v = luaL_checkinteger(s, 1);
    luaL_argcheck(s, v >= 0 && v < world->n_verbs, 1, "no such verb");
    lua_pushstring(s, world->verbs[v].default_message);
    return 1;
}

/* look(): describe the room in full, as "look" does. */
static int l_look(lua_State *s) {
    (void)s;
    engine_look(world);
    return 0;
}

/* noun() / verb_word(): the words of the command being handled, as
 * said ("lantern", "light"), or nil - for a reply that names them, and
 * for nouns that aren't an object here (see the scripts' resolve()). */

static int l_noun(lua_State *s) {
    if (cur_noun_word[0]) lua_pushstring(s, cur_noun_word); else lua_pushnil(s);
    return 1;
}

static int l_verb_word(lua_State *s) {
    if (cur_verb_word[0]) lua_pushstring(s, cur_verb_word); else lua_pushnil(s);
    return 1;
}

/* object_word(word): the object that word names, wherever it is, or nil. */
static int l_object_word(lua_State *s) {
    Object *o = world_find_object_anywhere(world, luaL_checkstring(s, 1));
    if (o) lua_pushinteger(s, o->id); else lua_pushnil(s);
    return 1;
}

static int l_location(lua_State *s) {
    lua_pushinteger(s, world->objects[arg_object(s, 1)].location);
    return 1;
}

/* move(obj, room) - room may be INVENTORY (carried) or NOWHERE (gone). */
static int l_move(lua_State *s) {
    world_place(world, &world->objects[arg_object(s, 1)], arg_room(s, 2));
    return 0;
}

static int l_state(lua_State *s) {
    lua_pushinteger(s, world->objects[arg_object(s, 1)].current_state);
    return 1;
}

/* set_state(obj, n) changes it silently; state_line(obj, n) is the line
 * the data gives for changing to it ("The grate is now unlocked."), for
 * say(). Kept apart because many puzzles say something else instead. */
static int l_set_state(lua_State *s) {
    Object *o = &world->objects[arg_object(s, 1)];
    lua_Integer n = luaL_checkinteger(s, 2);
    luaL_argcheck(s, n >= 0 && (n < o->n_states || (o->n_states == 0 && n == 0)), 2, "no such state");
    o->current_state = (int)n;
    return 0;
}

static int l_state_line(lua_State *s) {
    Object *o = &world->objects[arg_object(s, 1)];
    lua_Integer n = luaL_checkinteger(s, 2);
    luaL_argcheck(s, n >= 0 && n < o->n_states, 2, "no such state");
    lua_pushstring(s, o->state_change_msg[n]);
    return 1;
}

/* travel(room): put the player there; it counts as a move, so the
 * dwarves act and the room is described when the command is done. */
static int l_travel(lua_State *s) {
    RoomId r = arg_room(s, 1);
    luaL_argcheck(s, r >= 0, 1, "can't travel there");
    world->current_room = r;
    engine_moved();
    return 0;
}

/* moved(): this command counts as a move (dwarves act, the room is
 * described again). redescribe(): just describe the room again.
 * full_description(): ... and in full, next time it's described. */
static int l_moved(lua_State *s) { (void)s; engine_moved(); return 0; }
/* expect_object(verb): "Drop what?" - the next word may be the answer. */
static int l_expect_object(lua_State *s) {
    engine_expect_object((VerbId)luaL_checkinteger(s, 1));
    return 0;
}
static int l_redescribe(lua_State *s) { (void)s; engine_redescribe(); return 0; }
static int l_full_description(lua_State *s) {
    (void)s;
    world->rooms[world->current_room].visits = 0;
    return 0;
}

/* set_brevity(n): the long description every n visits. */
static int l_set_brevity(lua_State *s) {
    world->brevity = (int)luaL_checkinteger(s, 1);
    return 0;
}

/* seed(n): set the dice (the original's "seed" command). */
static int l_seed(lua_State *s) {
    engine_seed(world, (long)luaL_checkinteger(s, 1));
    return 0;
}

/* add_turns(n): correct the turn count (the original's "seed" doesn't
 * count as one). */
static int l_add_turns(lua_State *s) {
    world->turn_count += (int)luaL_checkinteger(s, 1);
    return 0;
}

/* cancel_command(): this turn's command is moot (the cave just closed). */
static int l_cancel_command(lua_State *s) { (void)s; engine_cancel_command(); return 0; }

/* Whether take can pick it up, and whether the room description
 * mentions it on its own line (scenery is part of the room's own text):
 * both can change in play, e.g. a treasure something was guarding. */
static int l_set_takeable(lua_State *s) {
    world->objects[arg_object(s, 1)].takeable = lua_toboolean(s, 2);
    return 0;
}

static int l_set_scenery(lua_State *s) {
    world->objects[arg_object(s, 1)].scenery = lua_toboolean(s, 2);
    return 0;
}

/* carried(): a list of the objects the player has, in id order. */
static int l_carried(lua_State *s) {
    lua_newtable(s);
    int n = 0;
    for (int i = 0; i < world->n_objects; i++) {
        if (world->objects[i].location != INVENTORY) continue;
        lua_pushinteger(s, i);
        lua_rawseti(s, -2, ++n);
    }
    return 1;
}

/* rewind(): back to the start of this turn (engine_rewind). True if it
 * did; the room isn't described - travel(room()) does that. */
static int l_rewind(lua_State *s) {
    lua_pushboolean(s, engine_rewind(world));
    return 1;
}

/* room_has(room, "tag") / object_has(object, "tag"): the world file's
 * tags (Tags in world.h). A name nothing has is a typo, so an error. */
static int check_tag(lua_State *s, int i) {
    const char *name = luaL_checkstring(s, i);
    int tag = world_find_tag(world, name);
    if (tag < 0) luaL_error(s, "no room, object or rule has the tag '%s'", name);
    return tag;
}

static int l_room_has(lua_State *s) {
    RoomId r = arg_room(s, 1);
    luaL_argcheck(s, r >= 0, 1, "not a room");
    lua_pushboolean(s, world_has_tag(world->rooms[r].tags, check_tag(s, 2)));
    return 1;
}

static int l_object_has(lua_State *s) {
    lua_pushboolean(s, world_has_tag(world->objects[arg_object(s, 1)].tags, check_tag(s, 2)));
    return 1;
}

/* go_back(): "moved", "forgotten" or "no_route" (engine_go_back). */
/* go_back(refuse): refuse = this room forbids it (the content's call);
 * the rooms are noted either way. "moved", "forgotten", "no_route" or
 * "refused". Counts as a move. */
static int l_go_back(lua_State *s) {
    static const char *const names[] = { "moved", "forgotten", "no_route", "refused" };
    lua_pushstring(s, names[engine_go_back(world, lua_toboolean(s, 1))]);
    engine_moved();
    return 1;
}

/* each_turn(fn): fn runs once per command, before it's carried out
 * (engine.h's turn hooks): the lamp burning down, a clock ticking.
 * after_move(fn): fn runs after each move, before the room is described
 * (the move hooks): a fall in the dark. These run as actions do, so
 * they may ask() - a death's question. */
static int add_to(lua_State *s, const char *key) {
    luaL_checktype(s, 1, LUA_TFUNCTION);
    lua_getfield(s, LUA_REGISTRYINDEX, key);
    lua_pushvalue(s, 1);
    lua_rawseti(s, -2, (lua_Integer)luaL_len(s, -2) + 1);
    lua_pop(s, 1);
    return 0;
}
static int l_each_turn(lua_State *s) { return add_to(s, "grue_each_turn"); }
static int l_after_move(lua_State *s) { return add_to(s, "grue_after_move"); }
/* before_prompt(fn): just before the player is asked for a command. */
static int l_before_prompt(lua_State *s) { return add_to(s, "grue_before_prompt"); }

static bool run(lua_State *co, int nargs);

/* Run a list's functions in order, each as a coroutine; one that asks
 * something stops the rest (the answer comes next turn). */
static void run_list(World *w, const char *key) {
    if (!L || script_waiting()) return;
    world = w;
    lua_getfield(L, LUA_REGISTRYINDEX, key);
    for (lua_Integer i = 1; i <= luaL_len(L, -1) && !script_waiting() && !w->game_over; i++) {
        lua_State *co = lua_newthread(L);
        lua_rawgeti(L, -2, i);
        lua_xmove(L, co, 1);
        run(co, 0);
        lua_pop(L, 1);   /* the thread (a parked one is kept by run) */
    }
    lua_pop(L, 1);
}
static void script_turn(World *w) { run_list(w, "grue_each_turn"); }
static void script_after_move(World *w) { run_list(w, "grue_after_move"); }
static void script_before_prompt(World *w) { run_list(w, "grue_before_prompt"); }

/* game_over(): the game ends after this turn (and its save is cleared). */
static int l_game_over(lua_State *s) {
    (void)s;
    world->game_over = true;
    return 0;
}

static int l_room(lua_State *s) {
    lua_pushinteger(s, world->current_room);
    return 1;
}

static int l_flag(lua_State *s) {
    lua_Integer i = luaL_checkinteger(s, 1);
    luaL_argcheck(s, i >= 0 && i < (lua_Integer)(sizeof world->flags / sizeof world->flags[0]), 1, "no such flag");
    lua_pushinteger(s, world->flags[i]);
    return 1;
}

static int l_set_flag(lua_State *s) {
    lua_Integer i = luaL_checkinteger(s, 1);
    luaL_argcheck(s, i >= 0 && i < (lua_Integer)(sizeof world->flags / sizeof world->flags[0]), 1, "no such flag");
    world->flags[i] = (int)luaL_checkinteger(s, 2);
    return 0;
}

/* on(verb, object_or_nil, fn): run fn(verb, object) when the player
 * uses verb on object (nil: on anything or nothing). fn returning false
 * means "not mine after all" and the engine carries on as if no script
 * existed. Several verbs may share one fn: on({VERB_A, VERB_B}, ...). */
static void register_one(lua_State *s, lua_Integer verb, lua_Integer obj) {
    luaL_argcheck(s, verb >= 0 && verb < world->n_verbs, 1, "no such verb");
    luaL_argcheck(s, n_actions < MAX_SCRIPT_ACTIONS, 1, "too many scripted actions");
    actions[n_actions++] = (ScriptAction){ (VerbId)verb, (ObjectId)obj };
    lua_getfield(s, LUA_REGISTRYINDEX, "grue_actions");
    lua_pushfstring(s, "%d:%d", (int)verb, (int)obj);
    lua_pushvalue(s, 3);
    lua_settable(s, -3);
    lua_pop(s, 1);
}

static int l_on(lua_State *s) {
    lua_Integer obj = lua_isnil(s, 2) ? -1 : arg_object(s, 2);
    luaL_checktype(s, 3, LUA_TFUNCTION);
    if (lua_istable(s, 1)) {
        for (lua_Integer i = 1, n = (lua_Integer)luaL_len(s, 1); i <= n; i++) {
            lua_geti(s, 1, i);
            lua_Integer v = luaL_checkinteger(s, -1);
            lua_pop(s, 1);
            register_one(s, v, obj);
        }
    } else {
        register_one(s, luaL_checkinteger(s, 1), obj);
    }
    return 0;
}

/* Written in Lua because it's just a yield: the dispatcher below runs
 * every action as a coroutine, parks it when it yields, and resumes it
 * with the player's next line. */
static const char *PRELUDE =
    "function ask(question) say(question) return coroutine.yield() end\n"
    /* spoken "text": marks a line kept in a table rather than passed
     * straight to say(), so tools/render_narration.py still finds it
     * and the web build pre-renders it. Returns the text unchanged. */
    "function spoken(text) return text end\n"
    /* Names in capitals (LOC_HILL, OBJ_LAMP, LAMP_DARK) are ids. Reading
     * one that was never defined is a typo, so say so - otherwise it's
     * a silent nil and the error surfaces somewhere confusing. */
    "setmetatable(_G, { __index = function(_, k)\n"
    "  if type(k) == 'string' and k:match('^%u[%u%d_]*$') then\n"
    "    error('unknown name ' .. k, 2)\n"
    "  end\n"
    "end })\n";

static const luaL_Reg API[] = {
    { "say", l_say }, { "carrying", l_carrying }, { "at", l_at }, { "here", l_here },
    { "location", l_location }, { "move", l_move }, { "state", l_state },
    { "set_state", l_set_state }, { "state_line", l_state_line }, { "room", l_room },
    { "flag", l_flag }, { "set_flag", l_set_flag }, { "on", l_on }, { "travel", l_travel },
    { "set_takeable", l_set_takeable }, { "set_scenery", l_set_scenery },
    { "carried", l_carried }, { "game_over", l_game_over }, { "rewind", l_rewind },
    { "go_back", l_go_back }, { "each_turn", l_each_turn }, { "after_move", l_after_move },
    { "before_prompt", l_before_prompt },
    { "room_has", l_room_has }, { "object_has", l_object_has },
    { "also_at", l_also_at }, { "set_also_at", l_set_also_at }, { "seen", l_seen },
    { "set_seen", l_set_seen }, { "title", l_title }, { "object_count", l_object_count },
    { "turns", l_turns }, { "previous_rooms", l_previous_rooms }, { "exits", l_exits }, { "pct", l_pct }, { "random", l_random }, { "forced", l_forced }, { "verb_reply", l_verb_reply },
    { "look", l_look }, { "noun", l_noun }, { "verb_word", l_verb_word },
    { "moved", l_moved }, { "expect_object", l_expect_object }, { "redescribe", l_redescribe },
    { "full_description", l_full_description }, { "set_brevity", l_set_brevity },
    { "seed", l_seed }, { "add_turns", l_add_turns }, { "cancel_command", l_cancel_command },
    { "object_word", l_object_word }, { "message", l_message },
    { "state_desc", l_state_desc }, { "takeable", l_takeable }, { "scenery", l_scenery },
    { NULL, NULL },
};

/* Only these libraries: no io, os, package or debug, so a script can't
 * reach files, the OS or other code. (They aren't even compiled in -
 * see third_party/lua/README.) dofile/loadfile would read files, so
 * they go too. */
static void script_open_hooks(lua_State *s);

static void open_safe_libs(lua_State *s) {
    static const luaL_Reg libs[] = {
        { LUA_GNAME, luaopen_base }, { LUA_COLIBNAME, luaopen_coroutine },
        { LUA_STRLIBNAME, luaopen_string }, { LUA_TABLIBNAME, luaopen_table },
        { LUA_MATHLIBNAME, luaopen_math }, { LUA_UTF8LIBNAME, luaopen_utf8 },
        { NULL, NULL },
    };
    for (const luaL_Reg *lib = libs; lib->func; lib++) {
        luaL_requiref(s, lib->name, lib->func, 1);
        lua_pop(s, 1);
    }
    lua_pushnil(s); lua_setglobal(s, "dofile");
    lua_pushnil(s); lua_setglobal(s, "loadfile");
}


bool script_init(World *w, const char *const *names, const char *const *sources, int n) {
    world = w;
    world_reset(w);
    L = luaL_newstate();
    open_safe_libs(L);
    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "grue_actions");
    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "grue_each_turn");
    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "grue_after_move");
    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "grue_before_prompt");
    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "grue_specials");
    engine_set_script_hooks(script_turn, script_after_move, script_before_prompt);
    lua_pushinteger(L, INVENTORY); lua_setglobal(L, "INVENTORY");
    lua_pushinteger(L, NOWHERE);   lua_setglobal(L, "NOWHERE");
    lua_pushglobaltable(L);
    luaL_setfuncs(L, API, 0);
    lua_pop(L, 1);
    script_world_open(L, w);
    script_open_hooks(L);
    bool ok = luaL_dostring(L, PRELUDE) == LUA_OK;
    if (!ok) report();
    /* Stop at the first script that fails: the ones after it build on
     * it (the actions need the world), so carrying on only buries the
     * real error under consequences of it. */
    for (int i = 0; i < n && ok; i++) {
        char chunk[128];
        snprintf(chunk, sizeof chunk, "@%s", names[i]);  /* "@": errors say file:line */
        ok = luaL_loadbuffer(L, sources[i], strlen(sources[i]), chunk) == LUA_OK &&
             lua_pcall(L, 0, 0, 0) == LUA_OK;
        if (!ok) report();
    }
    if (ok) world_finish_load(w);
    return ok;
}

/* Resume co with nargs values on its stack. A yield parks it for
 * script_answer(); an error is reported. Returns what the action said
 * about handling the command: false only for an explicit `return false`. */
static bool run(lua_State *co, int nargs) {
    int nres = 0;
    int status = lua_resume(co, L, nargs, &nres);
    if (status == LUA_YIELD) {
        lua_pop(co, nres);
        lua_pushthread(co);
        lua_xmove(co, L, 1);
        waiting_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        return true;
    }
    if (status != LUA_OK) {
        fprintf(stderr, "script error: %s\n", lua_tostring(co, -1));
        return true; /* swallowed: a broken script shouldn't also run the default */
    }
    bool handled = !(nres > 0 && lua_isboolean(co, -nres) && !lua_toboolean(co, -nres));
    lua_pop(co, nres);
    return handled;
}

/* The command's words as said, kept for the turn hooks (each_turn) as
 * well as the actions. Copied: the engine's buffers are its own. */
static char cmd_verb[64], cmd_noun[64];
void script_set_command(const char *verb_word, const char *noun_word) {
    snprintf(cmd_verb, sizeof cmd_verb, "%s", verb_word ? verb_word : "");
    snprintf(cmd_noun, sizeof cmd_noun, "%s", noun_word ? noun_word : "");
    cur_verb_word = cmd_verb;
    cur_noun_word = cmd_noun;
}

bool script_try_action(World *w, VerbId verb, ObjectId obj,
                       const char *verb_word, const char *noun_word) {
    if (!L) return false;
    world = w;
    cur_verb_word = verb_word ? verb_word : "";
    cur_noun_word = noun_word ? noun_word : "";
    lua_getfield(L, LUA_REGISTRYINDEX, "grue_actions");
    lua_pushfstring(L, "%d:%d", (int)verb, (int)obj);
    lua_gettable(L, -2);
    if (lua_isnil(L, -1) && obj != -1) {          /* fall back to verb + any object */
        lua_pop(L, 1);
        lua_pushfstring(L, "%d:%d", (int)verb, -1);
        lua_gettable(L, -2);
    }
    if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return false; }

    lua_State *co = lua_newthread(L);   /* keep the thread alive while it runs */
    lua_pushvalue(L, -2);               /* the function */
    lua_xmove(L, co, 1);
    lua_pushinteger(co, verb);
    if (obj == -1) lua_pushnil(co); else lua_pushinteger(co, obj);
    bool handled = run(co, 2);
    lua_pop(L, 3);                      /* thread, function, actions table */
    return handled;
}

bool script_call(World *w, const char *fn) {
    if (!L) return false;
    world = w;
    if (lua_getglobal(L, fn) != LUA_TFUNCTION) { lua_pop(L, 1); return false; }
    lua_State *co = lua_newthread(L);
    lua_pushvalue(L, -2);
    lua_xmove(L, co, 1);
    run(co, 0);
    lua_pop(L, 2);                      /* thread, function */
    return true;
}

bool script_waiting(void) { return waiting_ref != LUA_NOREF; }

void script_answer(World *w, const char *line) {
    world = w;
    lua_rawgeti(L, LUA_REGISTRYINDEX, waiting_ref);
    lua_State *co = lua_tothread(L, -1);
    luaL_unref(L, LUA_REGISTRYINDEX, waiting_ref);
    waiting_ref = LUA_NOREF;
    lua_pushstring(co, line);
    run(co, 1);
    lua_pop(L, 1);
}

const ScriptAction *script_actions(int *count) {
    *count = n_actions;
    return actions;
}

/* ---- content hooks, for scripts ----
 * on_describe(fn(room, stage)): stage 0 before a room is described - fn
 *   returns true if it described the room itself; stage 1 after the
 *   room's own text. on_move(fn(from, to)): before a
 *   travel rule moves the player; returns where to go instead, false to
 *   stay, nil for no change. on_no_exit(fn(verb)): a way of moving with
 *   no exit here; true if it answered. on_reword(fn(word1, word2)): a
 *   command with no verb; returns the command meant, as text, or nil.
 *   special(code, fn): see below.
 *   One of each (the last set wins);
 *   see the matching C hooks in engine.h. */
static int describe_ref = LUA_NOREF, move_ref = LUA_NOREF, no_exit_ref = LUA_NOREF,
           reword_ref = LUA_NOREF, object_text_ref = LUA_NOREF;

static bool call_hook(int ref, int nargs, int *result_type) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_insert(L, -1 - nargs);
    if (lua_pcall(L, nargs, 1, 0) != LUA_OK) { report(); *result_type = LUA_TNIL; return false; }
    *result_type = lua_type(L, -1);
    return true;
}

static bool lua_describe_hook(World *w, RoomId room, int stage) {
    if (describe_ref == LUA_NOREF) return false;
    world = w;
    int t;
    lua_pushinteger(L, room);
    lua_pushinteger(L, stage);
    if (!call_hook(describe_ref, 2, &t)) return false;
    bool handled = lua_toboolean(L, -1);
    lua_pop(L, 1);
    return handled;
}

static RoomId lua_move_hook(World *w, RoomId from, RoomId to) {
    if (move_ref == LUA_NOREF) return to;
    world = w;
    int t;
    lua_pushinteger(L, from);
    lua_pushinteger(L, to);
    if (!call_hook(move_ref, 2, &t)) return to;
    RoomId r = to;
    if (t == LUA_TNUMBER) r = (RoomId)lua_tointeger(L, -1);
    else if (t == LUA_TBOOLEAN && !lua_toboolean(L, -1)) r = -1;
    lua_pop(L, 1);
    return r;
}

static bool lua_no_exit_hook(World *w, VerbId verb) {
    if (no_exit_ref == LUA_NOREF) return false;
    world = w;
    int t;
    lua_pushinteger(L, verb);
    if (!call_hook(no_exit_ref, 1, &t)) return false;
    bool handled = lua_toboolean(L, -1);
    lua_pop(L, 1);
    return handled;
}

static bool lua_reword_hook(World *w, const char *word1, const char *word2,
                            char *out, size_t cap) {
    if (reword_ref == LUA_NOREF) return false;
    world = w;
    int t;
    lua_pushstring(L, word1);
    if (word2[0]) lua_pushstring(L, word2); else lua_pushnil(L);
    if (!call_hook(reword_ref, 2, &t)) return false;
    bool ok = t == LUA_TSTRING;
    if (ok) snprintf(out, cap, "%s", lua_tostring(L, -1));
    lua_pop(L, 1);
    return ok;
}

static bool lua_object_text_hook(World *w, ObjectId obj, const char *text,
                                 char *out, size_t cap) {
    if (object_text_ref == LUA_NOREF) return false;
    world = w;
    int t;
    lua_pushinteger(L, obj);
    lua_pushstring(L, text);
    if (!call_hook(object_text_ref, 2, &t)) return false;
    bool ok = t == LUA_TSTRING;
    if (ok) snprintf(out, cap, "%s", lua_tostring(L, -1));
    lua_pop(L, 1);
    return ok;
}

static int set_hook(lua_State *s, int *ref) {
    luaL_checktype(s, 1, LUA_TFUNCTION);
    if (*ref != LUA_NOREF) luaL_unref(s, LUA_REGISTRYINDEX, *ref);
    lua_pushvalue(s, 1);
    *ref = luaL_ref(s, LUA_REGISTRYINDEX);
    return 0;
}
static int l_on_describe(lua_State *s) { engine_set_describe_hook(lua_describe_hook); return set_hook(s, &describe_ref); }
static int l_on_move(lua_State *s) { engine_set_move_hook(lua_move_hook); return set_hook(s, &move_ref); }
static int l_on_no_exit(lua_State *s) { engine_set_no_exit_hook(lua_no_exit_hook); return set_hook(s, &no_exit_ref); }
static int l_on_reword(lua_State *s) { engine_set_reword_hook(lua_reword_hook); return set_hook(s, &reword_ref); }
static int l_on_object_text(lua_State *s) {
    engine_set_object_text_hook(lua_object_text_hook);
    return set_hook(s, &object_text_ref);
}

/* special(code, fn): a travel rule the world file writes as
 * `special = code` runs fn() (the plover passage, a troll's bridge) -
 * movement too particular for the exit conditions. It runs as a
 * coroutine, as actions do, so it may ask() (or die, which asks).
 * `return false` means it had nothing to do: "Nothing happens." */
static bool lua_special_hook(World *w, int code) {
    world = w;
    lua_getfield(L, LUA_REGISTRYINDEX, "grue_specials");
    lua_rawgeti(L, -1, code);
    if (!lua_isfunction(L, -1)) { lua_pop(L, 2); return false; }
    lua_State *co = lua_newthread(L);
    lua_pushvalue(L, -2);
    lua_xmove(L, co, 1);
    bool handled = run(co, 0);
    lua_pop(L, 3);                      /* thread, function, specials table */
    return handled;
}

static int l_special(lua_State *s) {
    lua_Integer code = luaL_checkinteger(s, 1);
    luaL_checktype(s, 2, LUA_TFUNCTION);
    lua_getfield(s, LUA_REGISTRYINDEX, "grue_specials");
    bool first = lua_rawgeti(s, -1, code) == LUA_TNIL;
    lua_pop(s, 1);
    lua_pushvalue(s, 2);
    lua_rawseti(s, -2, code);           /* the last set wins */
    lua_pop(s, 1);
    if (first) engine_register_special((int)code, lua_special_hook);
    return 0;
}

static void script_open_hooks(lua_State *s) {
    static const luaL_Reg HOOKS[] = {
        { "special", l_special },
        { "on_describe", l_on_describe }, { "on_move", l_on_move },
        { "on_no_exit", l_on_no_exit }, { "on_reword", l_on_reword },
        { "on_object_text", l_on_object_text }, { NULL, NULL },
    };
    lua_pushglobaltable(s);
    luaL_setfuncs(s, HOOKS, 0);
    lua_pop(s, 1);
}

/* ---- functions C content offers to scripts (script.h) ---- */
#define MAX_SCRIPT_FNS 16
static ScriptFn script_fns[MAX_SCRIPT_FNS];
static int n_script_fns = 0;

static int call_registered(lua_State *s) {
    ScriptFn fn = script_fns[lua_tointeger(s, lua_upvalueindex(1))];
    lua_pushinteger(s, fn(world, (int)luaL_optinteger(s, 1, 0)));
    return 1;
}

void script_register_function(const char *name, ScriptFn fn) {
    if (!L || n_script_fns >= MAX_SCRIPT_FNS) return;
    script_fns[n_script_fns] = fn;
    lua_pushinteger(L, n_script_fns++);
    lua_pushcclosure(L, call_registered, 1);
    lua_setglobal(L, name);
}
