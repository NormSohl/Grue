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

/* object_count(): objects are numbered 0 .. object_count() - 1. */
static int l_object_count(lua_State *s) {
    lua_pushinteger(s, world->n_objects);
    return 1;
}

/* turns(): commands so far. */
static int l_turns(lua_State *s) {
    lua_pushinteger(s, world->turn_count);
    return 1;
}

/* pct(n): true n percent of the time - the engine's own dice, the same
 * the travel rules roll (so a test that fixes rand() fixes these too). */
static int l_pct(lua_State *s) {
    lua_pushboolean(s, (rand() % 100) < luaL_checkinteger(s, 1));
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
    world->objects[arg_object(s, 1)].location = arg_room(s, 2);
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

/* travel(room): put the player there and describe it, as moving does. */
static int l_travel(lua_State *s) {
    RoomId r = arg_room(s, 1);
    luaL_argcheck(s, r >= 0, 1, "can't travel there");
    world->current_room = r;
    engine_describe_room(world, r);
    return 0;
}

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
static int l_go_back(lua_State *s) {
    static const char *const names[] = { "moved", "forgotten", "no_route" };
    lua_pushstring(s, names[engine_go_back(world)]);
    return 1;
}

/* each_turn(fn): run fn after every turn, the way a C TurnHook runs.
 * For things that happen on their own - a hint, a timer - rather than
 * in answer to a command. */
static int l_each_turn(lua_State *s) {
    luaL_checktype(s, 1, LUA_TFUNCTION);
    lua_getfield(s, LUA_REGISTRYINDEX, "grue_each_turn");
    lua_pushvalue(s, 1);
    lua_rawseti(s, -2, (lua_Integer)luaL_len(s, -2) + 1);
    lua_pop(s, 1);
    return 0;
}

/* The TurnHook behind each_turn(). Plain calls, not coroutines: a
 * per-turn function can't stop to ask(). Skipped while one is asking. */
static void script_turn(World *w) {
    if (!L || script_waiting()) return;
    world = w;
    lua_getfield(L, LUA_REGISTRYINDEX, "grue_each_turn");
    for (lua_Integer i = 1; i <= luaL_len(L, -1); i++) {
        lua_rawgeti(L, -1, i);
        if (lua_pcall(L, 0, 0, 0) != LUA_OK) report();
    }
    lua_pop(L, 1);
}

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
    { "go_back", l_go_back }, { "each_turn", l_each_turn },
    { "room_has", l_room_has }, { "object_has", l_object_has },
    { "also_at", l_also_at }, { "set_also_at", l_set_also_at }, { "seen", l_seen },
    { "set_seen", l_set_seen }, { "title", l_title }, { "object_count", l_object_count },
    { "turns", l_turns }, { "pct", l_pct }, { "forced", l_forced }, { "verb_reply", l_verb_reply },
    { "look", l_look }, { "noun", l_noun }, { "verb_word", l_verb_word },
    { "object_word", l_object_word },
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
    engine_register_turn_hook(script_turn);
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
 * on_describe(fn(room)): before a room is described; fn returns true if
 *   it described the room itself. on_move(fn(from, to)): before a
 *   travel rule moves the player; returns where to go instead, false to
 *   stay, nil for no change. on_no_exit(fn(verb)): a way of moving with
 *   no exit here; true if it answered. One of each (the last set wins);
 *   see the matching C hooks in engine.h. */
static int describe_ref = LUA_NOREF, move_ref = LUA_NOREF, no_exit_ref = LUA_NOREF;

static bool call_hook(int ref, int nargs, int *result_type) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    lua_insert(L, -1 - nargs);
    if (lua_pcall(L, nargs, 1, 0) != LUA_OK) { report(); *result_type = LUA_TNIL; return false; }
    *result_type = lua_type(L, -1);
    return true;
}

static bool lua_describe_hook(World *w, RoomId room) {
    if (describe_ref == LUA_NOREF) return false;
    world = w;
    int t;
    lua_pushinteger(L, room);
    if (!call_hook(describe_ref, 1, &t)) return false;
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

static void script_open_hooks(lua_State *s) {
    static const luaL_Reg HOOKS[] = {
        { "on_describe", l_on_describe }, { "on_move", l_on_move },
        { "on_no_exit", l_on_no_exit }, { NULL, NULL },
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
