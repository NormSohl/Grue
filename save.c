#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"

/* ---------------------------------------------------------------
 * Saving and restoring a game in progress.
 *
 * The World splits into what never changes in play (room text, exits,
 * vocabulary - the content) and what does: where the player is, where
 * every object is and what state it's in, the flags, which rooms have
 * been visited. Only the second part is saved, as short readable text:
 *
 *   grue-save 1
 *   shape <fingerprint of the content>
 *   room 12
 *   back 11 12      the rooms before the last two moves ("back")
 *   turn 230
 *   flags 0 3 1 0 ...
 *   visits 1 0 3 ...   times each room has been described (long every few)
 *   rng <n>            the dice
 *   obj <id> <location> <state> <takeable> <scenery> <seen> <also_at>
 *   blob <name> <hex>
 *
 * "shape" is a hash of the counts and the rooms' and objects' id names
 * (LOC_HILL, OBJ_LAMP) - what the save's numbers refer to. If those
 * change (rooms or objects added, removed, reordered), an old save no
 * longer fits and is ignored rather than misread; new wording or
 * vocabulary doesn't touch it. "blob" lines carry state
 * that lives outside the World - content code registers it with
 * engine_register_saved() (the dwarves' positions, for one).
 *
 * Where the text goes is the front end's business (io_save_state() /
 * io_load_state() in io.h): a file, the browser's storage.
 * ------------------------------------------------------------- */

#define MAX_SAVED_BLOBS 8
typedef struct { const char *name; void *data; size_t size; } SavedBlob;
static SavedBlob blobs[MAX_SAVED_BLOBS];
static int n_blobs = 0;

void engine_register_saved(const char *name, void *data, size_t size) {
    if (n_blobs < MAX_SAVED_BLOBS) blobs[n_blobs++] = (SavedBlob){ name, data, size };
}

/* FNV-1a over the content's names and counts. */
static unsigned long long shape(const World *w) {
    unsigned long long h = 0xcbf29ce484222325ULL;
    const int counts[3] = { w->n_rooms, w->n_objects, w->n_verbs };
    for (int i = 0; i < 3; i++) { h ^= (unsigned)counts[i]; h *= 0x100000001b3ULL; }
    for (int i = 0; i < w->n_rooms; i++)
        for (const char *p = w->rooms[i].name; *p; p++) { h ^= (unsigned char)*p; h *= 0x100000001b3ULL; }
    for (int i = 0; i < w->n_objects; i++)
        for (const char *p = w->objects[i].key; *p; p++) { h ^= (unsigned char)*p; h *= 0x100000001b3ULL; }
    return h;
}

/* Append to buf without overflowing; returns false once full. */
static bool put(char *buf, size_t cap, size_t *len, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static bool put(char *buf, size_t cap, size_t *len, const char *fmt, ...) {
    if (*len >= cap) return false;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *len, cap - *len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *len) { *len = cap; return false; }
    *len += (size_t)n;
    return true;
}

bool engine_save(const World *w, char *buf, size_t cap) {
    size_t len = 0;
    bool ok = put(buf, cap, &len, "grue-save 1\nshape %llx\nroom %d\nback %d %d\nturn %d\nflags",
                  shape(w), w->current_room, w->previous_room, w->previous_room2, w->turn_count);
    for (size_t i = 0; i < sizeof w->flags / sizeof w->flags[0]; i++)
        ok = ok && put(buf, cap, &len, " %d", w->flags[i]);
    ok = ok && put(buf, cap, &len, "\nvisits");
    for (int i = 0; i < w->n_rooms; i++)
        ok = ok && put(buf, cap, &len, " %d", w->rooms[i].visits);
    ok = ok && put(buf, cap, &len, "\nrng %ld\nclock %u\n", w->rng, w->place_clock);
    for (int i = 0; i < w->n_objects; i++) {
        const Object *o = &w->objects[i];
        ok = ok && put(buf, cap, &len, "obj %d %d %d %d %d %d %d %u\n", i, o->location,
                       o->current_state, o->takeable, o->scenery, o->seen, o->also_at, o->placed);
    }
    for (int b = 0; b < n_blobs; b++) {
        ok = ok && put(buf, cap, &len, "blob %s ", blobs[b].name);
        for (size_t i = 0; i < blobs[b].size; i++)
            ok = ok && put(buf, cap, &len, "%02x", ((unsigned char *)blobs[b].data)[i]);
        ok = ok && put(buf, cap, &len, "\n");
    }
    return ok;
}

static bool restore_line(World *w, char *line) {
    char word[32];
    int at = 0;
    if (sscanf(line, "%31s %n", word, &at) != 1) return true;
    const char *rest = line + at;

    if (strcmp(word, "room") == 0) {
        int r = atoi(rest);
        if (r < 0 || r >= w->n_rooms) return false;
        w->current_room = r;
    } else if (strcmp(word, "back") == 0) {
        int prev, prompt;
        if (sscanf(rest, "%d %d", &prev, &prompt) != 2) return false;
        if (prev < -1 || prev >= w->n_rooms || prompt < -1 || prompt >= w->n_rooms) return false;
        w->previous_room = prev;
        w->previous_room2 = prompt;
    } else if (strcmp(word, "turn") == 0) {
        w->turn_count = atoi(rest);
    } else if (strcmp(word, "flags") == 0) {
        char *p = (char *)rest;
        for (size_t i = 0; i < sizeof w->flags / sizeof w->flags[0]; i++)
            w->flags[i] = (int)strtol(p, &p, 10);
    } else if (strcmp(word, "visited") == 0) {      /* older saves: been there or not */
        for (int i = 0; i < w->n_rooms && rest[i]; i++) w->rooms[i].visits = rest[i] == '1';
    } else if (strcmp(word, "visits") == 0) {
        char *p = (char *)rest;
        for (int i = 0; i < w->n_rooms; i++) w->rooms[i].visits = (int)strtol(p, &p, 10);
    } else if (strcmp(word, "rng") == 0) {
        w->rng = strtol(rest, NULL, 10);
    } else if (strcmp(word, "clock") == 0) {
        w->place_clock = (unsigned)strtoul(rest, NULL, 10);
    } else if (strcmp(word, "obj") == 0) {
        int id, loc, state, takeable, scenery, seen, also_at;
        unsigned placed;
        int n = sscanf(rest, "%d %d %d %d %d %d %d %u", &id, &loc, &state, &takeable, &scenery,
                       &seen, &also_at, &placed);
        if (n != 5 && n != 7 && n != 8) return false;   /* 5, 7: older saves */
        if (id < 0 || id >= w->n_objects) return false;
        Object *o = &w->objects[id];
        if (n >= 7) { o->seen = seen; o->also_at = also_at; }
        if (n == 8) o->placed = placed;
        o->location = loc;
        o->current_state = state;
        o->takeable = takeable;
        o->scenery = scenery;
    } else if (strcmp(word, "blob") == 0) {
        char name[32];
        int skip = 0;
        if (sscanf(rest, "%31s %n", name, &skip) != 1) return false;
        for (int b = 0; b < n_blobs; b++) {
            if (strcmp(blobs[b].name, name) != 0) continue;
            const char *hex = rest + skip;
            if (strlen(hex) < blobs[b].size * 2) return false;
            for (size_t i = 0; i < blobs[b].size; i++) {
                unsigned v;
                if (sscanf(hex + 2 * i, "%2x", &v) != 1) return false;
                ((unsigned char *)blobs[b].data)[i] = (unsigned char)v;
            }
        }
    }
    return true;
}

bool engine_restore(World *w, const char *text) {
    unsigned long long saved_shape = 0;
    if (strncmp(text, "grue-save 1\n", 12) != 0) return false;
    const char *s = strstr(text, "\nshape ");
    if (!s || sscanf(s + 7, "%llx", &saved_shape) != 1 || saved_shape != shape(w))
        return false; /* a different version of the content: start afresh */

    /* All or nothing: a save that turns out malformed halfway must not
     * leave a half-restored world behind. */
    static World before;
    before = *w;
    char *copy = malloc(strlen(text) + 1);
    if (!copy) return false;
    strcpy(copy, text);
    bool ok = true;
    for (char *line = strtok(copy, "\n"); line && ok; line = strtok(NULL, "\n"))
        ok = restore_line(w, line);
    free(copy);
    if (!ok) *w = before;
    return ok;
}
