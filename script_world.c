#include <string.h>
#include "script_world.h"
#include "third_party/lua/lauxlib.h"

/* ---------------------------------------------------------------
 * The world as data: the Lua constructors a world file is written in.
 *
 * A world file (content_adventure_world.lua) is a list of calls like
 *
 *   Room { "LOC_START", long = [[You are standing at the end of a
 *          road ...]], short = [[You're in front of building.]], tags = { "lit" } }
 *
 *   Travel { LOC_START,
 *     { VERB_MOT_2, VERB_UP, go = LOC_HILL },
 *     { VERB_ENTER, go = LOC_BUILDING },
 *   }
 *
 * The constructors are capitalized (Room, not room) to keep them apart
 * from the action API's room() and travel() in script.c, which ask
 * and change where the player is during play.
 *
 * Lua's table constructor is the syntax - `f { ... }` is just a call
 * with one table argument - so a world file reads as a data file but
 * needs no parser of its own, and long [[ ]] strings carry room text
 * exactly as written. Each constructor checks its table and calls the
 * matching world_add_*() in world.c; anything malformed is an error
 * with the file and line.
 *
 * Ids are handed out in order (the third Room is room 2). The first
 * element of a constructor is the thing's name, and it becomes a Lua
 * global holding the id, so later lines say LOC_HILL rather than 3.
 * If that global already exists (content_adventure_names.lua defines
 * them all, matching content_adventure.h for the C hooks), the
 * constructor checks it agrees instead: C, Lua and the data can never
 * silently drift apart.
 *
 * Order matters only as far as names must exist before they are used:
 * verbs, rooms, objects, messages, then Travel.
 * ------------------------------------------------------------- */

static World *world = NULL;

/* Bind name -> id as described above. */
static void bind_name(lua_State *L, const char *name, int id) {
    lua_pushglobaltable(L);
    lua_pushstring(L, name);
    int t = lua_rawget(L, -2);   /* raw: an unknown name is fine here */
    lua_remove(L, -2);
    if (t == LUA_TNIL) {
        lua_pushinteger(L, id);
        lua_setglobal(L, name);
    } else if (!lua_isinteger(L, -1) || lua_tointeger(L, -1) != id) {
        luaL_error(L, "%s is %s in the names, but is number %d here",
                   name, luaL_tolstring(L, -1, NULL), id);
    }
    lua_pop(L, 1);
}

/* The constructor's name: element 1 of its table. */
static const char *first_name(lua_State *L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_rawgeti(L, 1, 1);
    const char *name = lua_tostring(L, -1);
    if (!name) luaL_error(L, "the first element must be the name, in quotes");
    return name;   /* stays on the stack while the constructor runs */
}

/* t.key as a string, or NULL if absent. The value stays on the stack. */
static const char *field_string(lua_State *L, int t, const char *key) {
    int type = lua_getfield(L, t, key);
    if (type == LUA_TNIL) return NULL;
    if (type != LUA_TSTRING) luaL_error(L, "'%s' must be text", key);
    return lua_tostring(L, -1);
}

static bool field_bool(lua_State *L, int t, const char *key) {
    lua_getfield(L, t, key);
    bool b = lua_toboolean(L, -1);
    lua_pop(L, 1);
    return b;
}

/* t.key as an integer, or `missing` if absent. */
static lua_Integer field_int(lua_State *L, int t, const char *key, lua_Integer missing) {
    int type = lua_getfield(L, t, key);
    lua_Integer v = missing;
    if (type != LUA_TNIL) {
        if (!lua_isinteger(L, -1)) luaL_error(L, "'%s' must be a name or a number", key);
        v = lua_tointeger(L, -1);
    }
    lua_pop(L, 1);
    return v;
}

/* t.words: a list of at least one word, pushed and pointed to by
 * out[] (they stay on the stack). Returns the count. */
static int field_words(lua_State *L, int t, const char **out, int max) {
    if (lua_getfield(L, t, "words") != LUA_TTABLE) luaL_error(L, "'words' must be a list");
    int words = lua_gettop(L);
    int n = (int)luaL_len(L, words);
    if (n < 1 || n > max) luaL_error(L, "'words' needs 1 to %d words", max);
    luaL_checkstack(L, n, "words");
    for (int i = 0; i < n; i++) {
        lua_rawgeti(L, words, i + 1);
        out[i] = lua_tostring(L, -1);
        if (!out[i]) luaL_error(L, "each word must be text");
    }
    return n;
}

/* t.tags: a list of tag names (see Tags in world.h), as bits. Names are
 * numbered as they're first met; any word will do - they mean whatever
 * the game's hooks and scripts take them to mean. */
static Tags field_tags(lua_State *L, int t) {
    Tags tags = 0;
    if (lua_getfield(L, t, "tags") == LUA_TNIL) { lua_pop(L, 1); return 0; }
    if (!lua_istable(L, -1)) luaL_error(L, "'tags' must be a list of words");
    int list = lua_gettop(L);
    for (int i = 1; i <= (int)luaL_len(L, list); i++) {
        lua_rawgeti(L, list, i);
        const char *name = lua_tostring(L, -1);
        if (!name) luaL_error(L, "each tag must be a word in quotes");
        int bit = world_tag(world, name);
        if (bit < 0) luaL_error(L, "too many different tags (MAX_TAGS in world.h)");
        tags |= 1u << bit;
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return tags;
}

/* Verb { "VERB_X", words = { "take", "get" }, reply = "...", motion = true }
 * motion: a way of moving (see Verb.motion). */
static int l_verb(lua_State *L) {
    const char *name = first_name(L);
    const char *words[MAX_SYNONYMS + 1];
    int n = field_words(L, 1, words, MAX_SYNONYMS + 1);
    const char *reply = field_string(L, 1, "reply");
    VerbId id = world_add_verb(world, words[0], words + 1, n - 1, reply);
    if (id < 0) luaL_error(L, "too many verbs (MAX_VERBS in world.h)");
    world->verbs[id].motion = field_bool(L, 1, "motion");
    world->verbs[id].takes_text = field_bool(L, 1, "takes_text");
    bind_name(L, name, id);
    return 0;
}

/* Room { "LOC_X", long = [[...]], short = [[...]], tags = { "lit", "deep" } }
 * short defaults to long. */
static int l_room(lua_State *L) {
    const char *name = first_name(L);
    const char *long_d = field_string(L, 1, "long");
    const char *short_d = field_string(L, 1, "short");
    RoomId id = world_add_room(world, name, long_d, short_d ? short_d : long_d);
    if (id < 0) luaL_error(L, "too many rooms (MAX_ROOMS in world.h)");
    Room *r = &world->rooms[id];
    r->tags = field_tags(L, 1);
    bind_name(L, name, id);
    return 0;
}

/* states = { { "LAMP_DARK", desc = [[...]], change = [[...]] }, ... }
 * Each state's label becomes a global holding its number, like names. */
static void object_states(lua_State *L, Object *o) {
    if (lua_getfield(L, 1, "states") == LUA_TNIL) { lua_pop(L, 1); return; }
    luaL_checktype(L, -1, LUA_TTABLE);
    int states = lua_gettop(L);
    for (int i = 1; i <= (int)luaL_len(L, states); i++) {
        int top = lua_gettop(L);
        if (lua_rawgeti(L, states, i) != LUA_TTABLE) luaL_error(L, "each state must be a table");
        int st = lua_gettop(L);
        lua_rawgeti(L, st, 1);
        const char *label = lua_tostring(L, -1);
        if (!label) luaL_error(L, "a state needs its label first, in quotes");
        int n = world_add_object_state(o, field_string(L, st, "desc"),
                                       field_string(L, st, "change"));
        if (n < 0) luaL_error(L, "too many states (MAX_STATES in world.h)");
        bind_name(L, label, n);
        lua_settop(L, top);
    }
    lua_pop(L, 1);
}

/* Object { "OBJ_X", words = { "lamp", "lante" }, at = LOC_HOUSE,
 *          also = LOC_Y (a second room it's at), title = "Brass lantern",
 *          immovable = true, tags = { "treasure" },
 *          desc = [[...]]  or  states = { ... } }
 * No `at` means it starts nowhere (brought into play by a script). */
static int l_object(lua_State *L) {
    const char *name = first_name(L);
    const char *words[MAX_SYNONYMS + 1];
    int n = field_words(L, 1, words, MAX_SYNONYMS + 1);
    lua_Integer at = field_int(L, 1, "at", NOWHERE);
    if (at != NOWHERE && at != INVENTORY && (at < 0 || at >= world->n_rooms))
        luaL_error(L, "'at' is not a room");
    ObjectId id = world_add_object(world, name, words[0], words + 1, n - 1, (int)at,
                                   !field_bool(L, 1, "immovable"));
    if (id < 0) luaL_error(L, "too many objects (MAX_OBJECTS in world.h)");
    Object *o = &world->objects[id];
    o->tags = field_tags(L, 1);
    lua_Integer also = field_int(L, 1, "also", NOWHERE);
    if (also != NOWHERE && (also < 0 || also >= world->n_rooms))
        luaL_error(L, "'also' is not a room");
    o->also_at = (RoomId)also;
    const char *title = field_string(L, 1, "title");
    if (title) {
        strncpy(o->title, title, sizeof o->title - 1);
        o->title[sizeof o->title - 1] = '\0';
    }
    world_set_object_desc(o, field_string(L, 1, "desc"));
    object_states(L, o);
    bind_name(L, name, id);
    return 0;
}

/* Message { "MSG_X", [[...]] } */
static int l_message(lua_State *L) {
    const char *name = first_name(L);
    lua_rawgeti(L, 1, 2);
    const char *text = lua_tostring(L, -1);
    if (!text) luaL_error(L, "a message needs its text after the name");
    int id = world_add_message(world, text);
    if (id < 0) luaL_error(L, "too many messages (MAX_MESSAGES in world.h)");
    bind_name(L, name, id);
    return 0;
}

static lua_Integer check_id(lua_State *L, lua_Integer v, int limit, const char *what) {
    if (v < 0 || v >= limit) luaL_error(L, "no such %s (%d)", what, (int)v);
    return v;
}

/* One rule's condition: at most one of pct / carry / with / unless,
 * and the rule's tags (Adventure: "nodwarves"). Leaves e->cond_* set. */
static void rule_condition(lua_State *L, int rule, Exit *e) {
    e->tags = field_tags(L, rule);
    lua_Integer v;
    int conds = 0;
    if ((v = field_int(L, rule, "pct", -1)) >= 0) {
        e->cond_type = COND_PCT; e->cond_arg1 = (int)v; conds++;
    }
    if ((v = field_int(L, rule, "carry", -1)) >= 0) {
        e->cond_type = COND_CARRY;
        e->cond_arg1 = (int)check_id(L, v, world->n_objects, "object"); conds++;
    }
    if ((v = field_int(L, rule, "with", -1)) >= 0) {
        e->cond_type = COND_WITH;
        e->cond_arg1 = (int)check_id(L, v, world->n_objects, "object"); conds++;
    }
    if (lua_getfield(L, rule, "unless") != LUA_TNIL) {
        /* unless = { OBJ_X, STATE }: passes while the object is NOT in that state */
        luaL_checktype(L, -1, LUA_TTABLE);
        lua_rawgeti(L, -1, 1);
        lua_rawgeti(L, -2, 2);
        if (!lua_isinteger(L, -2) || !lua_isinteger(L, -1))
            luaL_error(L, "'unless' is { object, state }");
        e->cond_type = COND_NOT_STATE;
        e->cond_arg1 = (int)check_id(L, lua_tointeger(L, -2), world->n_objects, "object");
        e->cond_arg2 = (int)lua_tointeger(L, -1);
        lua_pop(L, 2);
        conds++;
    }
    lua_pop(L, 1);
    if (conds > 1) luaL_error(L, "a rule has one condition at most");
}

/* What a rule does: exactly one of go / say / special. */
static void rule_action(lua_State *L, int rule, Exit *e) {
    lua_Integer go = field_int(L, rule, "go", -1);
    lua_Integer say = field_int(L, rule, "say", -1);
    lua_Integer special = field_int(L, rule, "special", -1);
    if ((go >= 0) + (say >= 0) + (special >= 0) != 1)
        luaL_error(L, "a rule needs exactly one of go, say or special");
    if (go >= 0) {
        e->action = ACTION_GOTO;
        e->dest = (int)check_id(L, go, world->n_rooms, "room");
    } else if (say >= 0) {
        e->action = ACTION_SPEAK;
        e->message = (int)check_id(L, say, world->n_messages, "message");
    } else {
        e->action = ACTION_SPECIAL;
        e->special = (int)special;
    }
}

/* Travel { LOC_X, rule, rule, ... }
 * A rule lists the verbs it answers to, then what happens:
 *   { VERB_MOT_2, VERB_UP, go = LOC_HILL }
 *   { VERB_NORTH, say = MSG_NO_WAY, pct = 35 }
 * A rule with no verbs fires whatever the player says (and makes the
 * room forced). Rules are tried in order, first match wins, and a
 * rule whose condition fails falls through to the next - see Exit in
 * world.h. Several verbs on one rule become one Exit per verb. */
static int l_travel(lua_State *L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_rawgeti(L, 1, 1);
    if (!lua_isinteger(L, -1)) luaL_error(L, "travel starts with the room");
    RoomId from = (RoomId)check_id(L, lua_tointeger(L, -1), world->n_rooms, "room");
    lua_pop(L, 1);

    for (int i = 2; i <= (int)luaL_len(L, 1); i++) {
        if (lua_rawgeti(L, 1, i) != LUA_TTABLE) luaL_error(L, "rule %d is not a table", i - 1);
        int rule = lua_gettop(L);
        Exit e = { .verb = VERB_FORCED, .cond_type = COND_NONE };
        rule_condition(L, rule, &e);
        rule_action(L, rule, &e);
        int n_verbs = (int)luaL_len(L, rule);
        for (int k = 1; k <= n_verbs || (n_verbs == 0 && k == 1); k++) {
            if (n_verbs > 0) {
                lua_rawgeti(L, rule, k);
                if (!lua_isinteger(L, -1)) luaL_error(L, "rule %d: verbs must be verb names", i - 1);
                e.verb = (VerbId)check_id(L, lua_tointeger(L, -1), world->n_verbs, "verb");
                lua_pop(L, 1);
            }
            if (!world_add_exit(world, from, e))
                luaL_error(L, "too many exits from one room (MAX_EXITS in world.h)");
        }
        lua_pop(L, 1);
    }
    return 0;
}

/* Reply { "taken", "OK." }: reword one of the engine's own lines (the
 * names are in world.c; ReplyId in world.h). */
static int l_reply(lua_State *L) {
    const char *name = first_name(L);
    int id = world_find_reply(name);
    if (id < 0) luaL_error(L, "no engine reply called '%s' (see ReplyId in world.h)", name);
    lua_rawgeti(L, 1, 2);
    const char *text = lua_tostring(L, -1);
    if (!text) luaL_error(L, "a reply needs its text after the name");
    strncpy(world->replies[id], text, MAX_TEXT_LEN - 1);
    world->replies[id][MAX_TEXT_LEN - 1] = '\0';
    return 0;
}

/* Start(LOC_X): where the player begins. */
static int l_start(lua_State *L) {
    world->current_room = (RoomId)check_id(L, luaL_checkinteger(L, 1), world->n_rooms, "room");
    return 0;
}

void script_world_open(lua_State *L, World *w) {
    static const luaL_Reg API[] = {
        { "Verb", l_verb }, { "Room", l_room }, { "Object", l_object },
        { "Message", l_message }, { "Travel", l_travel }, { "Start", l_start },
        { "Reply", l_reply },
        { NULL, NULL },
    };
    world = w;
    lua_pushglobaltable(L);
    luaL_setfuncs(L, API, 0);
    lua_pop(L, 1);
}
