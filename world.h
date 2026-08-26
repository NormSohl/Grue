#ifndef WORLD_H
#define WORLD_H

#include <stdbool.h>

/* ---- limits (bump later if content grows) ---- */
#define MAX_ROOMS      64
#define MAX_OBJECTS    64
#define MAX_EXITS       8   /* per room */
#define MAX_VERBS      32
#define MAX_INVENTORY  16
#define MAX_NAME_LEN   32
#define MAX_TEXT_LEN  512
#define MAX_SYNONYMS    4

#define NOWHERE      (-1)   /* object location: doesn't exist / destroyed */
#define INVENTORY    (-2)   /* object location: carried by player */

typedef int RoomId;
typedef int ObjectId;
typedef int VerbId;

/* ---------------------------------------------------------------
 * Verb: a player-facing action word ("take", "go", "look", "xyzzy")
 * Synonyms let "get" and "take" resolve to the same VerbId.
 * ------------------------------------------------------------- */
typedef struct {
    VerbId id;
    char   name[MAX_NAME_LEN];
    char   synonyms[MAX_SYNONYMS][MAX_NAME_LEN];
    int    n_synonyms;
} Verb;

/* ---------------------------------------------------------------
 * Exit: one room-to-room edge, reached by a specific verb
 * (a direction verb like "north", or a special one like "enter").
 * condition_flag: -1 means always open; otherwise index into
 * world->flags that must be nonzero for this exit to be usable.
 * blocked_text: what's spoken if condition_flag is set but false.
 * ------------------------------------------------------------- */
typedef struct {
    VerbId  verb;
    RoomId  dest;
    int     condition_flag;
    char    blocked_text[MAX_TEXT_LEN];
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
    bool   visited;
} Room;

/* ---------------------------------------------------------------
 * Object: an item in the world. location is either a RoomId,
 * INVENTORY, or NOWHERE. states[] lets one object have named
 * states (e.g. lamp: "off"/"on") with per-state description text
 * chosen by current_state at describe-time.
 * ------------------------------------------------------------- */
typedef struct {
    ObjectId id;
    char     name[MAX_NAME_LEN];
    char     synonyms[MAX_SYNONYMS][MAX_NAME_LEN];
    int      n_synonyms;
    char     desc[MAX_TEXT_LEN];      /* spoken when room-scanned or examined */
    int      location;                /* RoomId, INVENTORY, or NOWHERE */
    bool     takeable;
    bool     scenery;                 /* mentioned in room desc, not a separate item */
} Object;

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

    RoomId   current_room;
    int      flags[32];
    int      turn_count;
    int      score;
    bool     game_over;
} World;

/* ---- lookups ---- */
Room   *world_get_room(World *w, RoomId id);
Object *world_get_object(World *w, ObjectId id);
Verb   *world_find_verb(World *w, const char *word);
Object *world_find_object_in_room(World *w, RoomId room, const char *word);
Object *world_find_object_in_inventory(World *w, const char *word);

#endif /* WORLD_H */
