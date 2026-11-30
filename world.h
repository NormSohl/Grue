#ifndef WORLD_H
#define WORLD_H

#include <stdbool.h>

/* ---- limits (bump later if content grows) ----
 * Sized for a full port of open-adventure's adventure.yaml: 185
 * locations, 69 objects, 130 motion/action words (max 10 synonyms
 * on one action, max 16 flattened exits in one room, max 1292-byte
 * long description), plus headroom. */
#define MAX_ROOMS     200
#define MAX_OBJECTS    96
#define MAX_EXITS      20   /* per room */
#define MAX_VERBS     150
#define MAX_INVENTORY  16
#define MAX_NAME_LEN   32
#define MAX_TEXT_LEN 1400
#define MAX_REPLY_LEN 2048  /* a verb's canned reply: the original's "help" runs to 1945 */
#define MAX_SYNONYMS   10
#define MAX_STATES      4
#define MAX_MESSAGES  320
#define MAX_TAGS       32   /* distinct tag names in one world (bits of Tags) */

#define NOWHERE      (-1)   /* object location: doesn't exist / destroyed */
#define INVENTORY    (-2)   /* object location: carried by player */

typedef int RoomId;
typedef int ObjectId;
typedef int VerbId;

/* ---------------------------------------------------------------
 * Tags: named yes/no properties the engine knows nothing about.
 * A game marks its rooms, objects and exit rules with whatever words
 * its own logic needs - Adventure's "deep" (dwarves roam here),
 * "noback", "treasure", "nodwarves" - and its hooks and scripts ask
 * for them by name. The engine only stores them: one bit per name,
 * the names numbered in World.tag_names in order of first use, so a
 * second game brings its own words without touching this file.
 * ------------------------------------------------------------- */
typedef unsigned int Tags;

/* Sentinel Exit.verb value: this rule fires no matter what the
 * player types (or without prompting at all - see Room.forced).
 * Ported from open-adventure's rooms with an empty travel-rule verb
 * list: pit falls, magic-word landing spots, and the like. */
#define VERB_FORCED  (-3)

/* ---------------------------------------------------------------
 * Verb: a player-facing action word ("take", "go", "look", "xyzzy")
 * Synonyms let "get" and "take" resolve to the same VerbId.
 * ------------------------------------------------------------- */
typedef struct {
    VerbId id;
    char   name[MAX_NAME_LEN];
    char   synonyms[MAX_SYNONYMS][MAX_NAME_LEN];
    int    n_synonyms;
    /* Canned reply for verbs the engine has no specific handling for
     * (e.g. "wave" or "rub" before any hook exists for them). Empty
     * string means fall back to the engine's generic "Nothing happens." */
    char   default_message[MAX_REPLY_LEN];
    /* A way of moving (a direction, a place's name, a magic word): set
     * by the world file, and by world_add_exit for any verb an exit
     * uses. A room without that exit says "you can't go that way";
     * and a second word after one is ignored ("north lamp" goes north,
     * "look road" looks). */
    bool   motion;
    /* Takes any second word, not only a thing's name ("say hello"). */
    bool   takes_text;
} Verb;

/* ---------------------------------------------------------------
 * Exit: one room-to-room edge, reached by a specific verb (a
 * direction verb like "north", or a special one like "enter").
 *
 * A room's exits are searched in order for the verb. If that exit's
 * condition fails, the engine moves on to the next exit that belongs
 * to a different rule - whatever its verb - and tries that one, and so
 * on: open-adventure's travel semantics, which say "go this way
 * normally, but if you're carrying the emerald go somewhere else
 * instead" as a plain ordered list rather than nested logic. See ExitAction below for what happens once a
 * verb+condition pair actually matches.
 * ------------------------------------------------------------- */
typedef enum {
    COND_NONE,      /* always passes */
    COND_FLAG,      /* world->flags[cond_arg1] must be nonzero */
    COND_CARRY,     /* object cond_arg1 must be in inventory */
    COND_WITH,      /* object cond_arg1 must be carried or in the room */
    COND_PCT,       /* passes cond_arg1 percent of the time */
    COND_NOT_STATE  /* object cond_arg1's current_state must != cond_arg2 */
} CondType;

typedef enum {
    ACTION_GOTO,    /* move to room `dest` */
    ACTION_SPEAK,   /* speak world->messages[message], stay put */
    ACTION_SPECIAL  /* dispatch to a hook registered for `special` */
} ExitAction;

typedef struct {
    VerbId     verb;
    CondType   cond_type;
    int        cond_arg1;
    int        cond_arg2;
    Tags       tags;      /* content's own marks (Adventure: "nodwarves") */
    ExitAction action;
    RoomId     dest;      /* ACTION_GOTO */
    int        message;   /* ACTION_SPEAK */
    int        special;   /* ACTION_SPECIAL */
} Exit;

/* ---------------------------------------------------------------
 * Room: a location. long_desc is spoken on first entry or "look";
 * short_desc on repeat entry, matching Adventure's brief-mode habit
 * (players who've heard a room don't want the full narration again).
 * ------------------------------------------------------------- */
typedef struct {
    RoomId id;
    char   name[MAX_NAME_LEN];
    char   long_desc[MAX_TEXT_LEN];
    char   short_desc[MAX_TEXT_LEN];
    Exit   exits[MAX_EXITS];
    int    n_exits;
    /* Times described with its objects listed (open-adventure's
     * "abbrev"): the long description is given on the first visit and
     * every World.brevity visits after that, the short one otherwise.
     * "look" resets it. */
    int    visits;
    /* True if this room has no real choice: engine_turn executes its
     * VERB_FORCED exit(s) without even prompting for input. Computed
     * by the content loader from open-adventure's empty-verb travel
     * rules, not typed by hand. */
    bool   forced;
    Tags   tags;   /* content's own marks (Adventure: "lit", "deep", "noback", ...) */
} Room;

/* ---------------------------------------------------------------
 * Object: an item in the world. location is either a RoomId,
 * INVENTORY, or NOWHERE. n_states lets one object have named states
 * (e.g. lamp: dark/bright) with per-state description text chosen
 * by current_state at describe-time; n_states == 0 means the plain
 * `desc` field is used instead. state_change_msg is what's spoken
 * when a (future) hook transitions the object to that state.
 * ------------------------------------------------------------- */
typedef struct {
    ObjectId id;
    char     key[MAX_NAME_LEN];       /* the content's id name ("OBJ_LAMP") */
    char     name[MAX_NAME_LEN];
    char     synonyms[MAX_SYNONYMS][MAX_NAME_LEN];
    int      n_synonyms;
    char     desc[MAX_TEXT_LEN];      /* used when n_states == 0 */
    int      n_states;
    char     state_desc[MAX_STATES][MAX_TEXT_LEN];
    char     state_change_msg[MAX_STATES][MAX_TEXT_LEN];
    int      current_state;
    int      location;                /* RoomId, INVENTORY, or NOWHERE */
    /* A second room the object can also be seen and used from - a
     * grate between the surface and the cave, a bridge with two ends.
     * NOWHERE for ordinary objects. It never moves with the object;
     * content changes it when the thing itself changes (a troll who
     * leaves both ends of his bridge). */
    RoomId   also_at;
    bool     seen;                    /* described to the player at least once */
    /* When it was last put down (World.place_clock): a room lists the
     * most recently placed thing first, as open-adventure does. */
    unsigned placed;
    char     title[64];               /* how inventory names it ("Brass lantern"); "" = name */
    bool     takeable;
    bool     scenery;                 /* mentioned in room desc, not a separate item */
    Tags     tags;                    /* content's own marks (Adventure: "treasure") */
} Object;

/* ---------------------------------------------------------------
 * Replies: the engine's own lines - what its built-in verbs and its
 * parser say ("Taken.", "I don't know that word."). Plain English
 * defaults, which a world file may reword (Reply { "taken", "OK." }):
 * the voice of the game is the content's, even for these.
 * ------------------------------------------------------------- */
typedef enum {
    REPLY_CARRYING_NOTHING,   /* "inventory", empty-handed */
    REPLY_NOT_HERE,           /* take: no such thing here */
    REPLY_CANT_TAKE,          /* take: it's fixed in place */
    REPLY_TAKEN,
    REPLY_NOT_CARRYING,       /* drop: you don't have it */
    REPLY_DROPPED,
    REPLY_NOTHING_HAPPENS,    /* a verb with nothing to do here */
    REPLY_NOT_HEARD,          /* an empty command */
    REPLY_UNKNOWN_WORD,
    REPLY_WHAT_DO,            /* an object's name alone ("lamp"); %s = the word */
    REPLY_NO_WAY,             /* a way of moving that leads nowhere from here */
    N_REPLIES
} ReplyId;

/* ---------------------------------------------------------------
 * World: full mutable game state for one playthrough.
 * flags[] is generic puzzle-state storage (grate unlocked, dam
 * open, lamp lit, ...) so special-case puzzle hooks don't need
 * their own ad hoc globals.
 * ------------------------------------------------------------- */
typedef struct {
    Room     rooms[MAX_ROOMS];
    int      n_rooms;

    Object   objects[MAX_OBJECTS];
    int      n_objects;

    Verb     verbs[MAX_VERBS];
    int      n_verbs;

    /* Pool of narration strings referenced by index from ACTION_SPEAK
     * exits (open-adventure's arbitrary_messages), rather than
     * duplicating text inline at every Exit that speaks it. */
    char     messages[MAX_MESSAGES][MAX_TEXT_LEN];
    int      n_messages;

    char     tag_names[MAX_TAGS][MAX_NAME_LEN];
    int      n_tags;

    char     replies[N_REPLIES][MAX_TEXT_LEN];

    /* The long description every this many visits (0: only the first);
     * Adventure's is 5. */
    int      brevity;
    unsigned place_clock;
    /* The dice: open-adventure's linear congruential generator, its
     * state saved with the game (engine_random() / engine_seed()). */
    long     rng;

    RoomId   current_room;
    /* Where you were before your last move, and before the one before
     * that (open-adventure's oldloc and oldlc2): what "back" uses, and
     * where your things land if a move kills you. Updated on every way
     * of moving, as the original does - even one into a wall. */
    RoomId   previous_room;
    RoomId   previous_room2;
    int      flags[96];
    int      turn_count;
    bool     game_over;
    bool     restart;      /* ...and a new one begins (main.c) */
} World;

/* Whole-word, case-insensitive comparison. (The find functions also
 * accept a unique abbreviation - see MIN_ABBREV_LEN in world.c.) */
bool world_word_eq(const char *a, const char *b);

/* ---- lookups ---- */
Room   *world_get_room(World *w, RoomId id);
Object *world_get_object(World *w, ObjectId id);
Verb   *world_find_verb(World *w, const char *word);
Object *world_find_object_in_room(World *w, RoomId room, const char *word);
Object *world_find_object_in_inventory(World *w, const char *word);
Object *world_find_object_anywhere(World *w, const char *word);
Object *world_find_object_here(World *w, RoomId room, const char *word);   /* carried or in the room */

/* Text for an object's current state (or its plain desc, if it has
 * no states) - what engine_describe_room speaks. May be "". */
const char *world_object_desc(Object *o);

/* Move an object (a room, INVENTORY or NOWHERE): use this rather than
 * setting location, so rooms list things in the order they were put
 * down. */
void world_place(World *w, Object *o, int location);

/* In that room - lying there, or reachable from there (also_at). */
static inline bool world_object_at(const Object *o, RoomId room) {
    return room >= 0 && (o->location == room || o->also_at == room);
}

/* Message pool lookup for ACTION_SPEAK exits; "" if id is out of range. */
const char *world_get_message(World *w, int id);

/* ---- tags ----
 * world_tag: the bit for a tag name, numbering it on first use (-1 once
 * MAX_TAGS names are taken) - for loaders. world_find_tag: the same, but
 * -1 for a name no room, object or rule has - for hooks, which then
 * simply never match it. */
int  world_tag(World *w, const char *name);
int  world_find_tag(const World *w, const char *name);
static inline bool world_has_tag(Tags tags, int tag) {
    return tag >= 0 && ((tags >> tag) & 1u);
}

/* ---- replies ---- the id for a reply's name ("taken"), or -1. */
int  world_find_reply(const char *name);

/* ---- building a world (content loaders call these; see world.c) ----
 * world_reset empties it (and restores the default replies); then add
 * verbs, rooms, objects (and their description or states), messages,
 * and finally exits. Tags are set directly on the Room/Object/Exit. */
void     world_reset(World *w);
void     world_finish_load(World *w);   /* after the last object: initial listing order */
VerbId   world_add_verb(World *w, const char *name, const char *const *syns, int n_syn,
                        const char *default_msg);
RoomId   world_add_room(World *w, const char *name, const char *long_d, const char *short_d);
ObjectId world_add_object(World *w, const char *key, const char *name,
                          const char *const *syns, int n_syn,
                          int location, bool takeable);
void     world_set_object_desc(Object *o, const char *desc);
int      world_add_object_state(Object *o, const char *desc, const char *change_msg);
int      world_add_message(World *w, const char *text);
bool     world_add_exit(World *w, RoomId from, Exit e);

#endif /* WORLD_H */
