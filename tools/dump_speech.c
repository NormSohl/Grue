/* Dev-time tool: print every line the game can speak, one per record.
 *
 * Why this exists: the web build plays pre-rendered narration clips
 * looked up by a hash of the exact string handed to io_speak(). The
 * safest way to know those strings byte-for-byte is to load the real
 * World through the same loader main.c uses and walk it, rather than
 * re-parsing adventure.yaml and hoping whitespace/escaping match what
 * port_adventure.py generated.
 *
 * This only covers strings that live in World data. String literals
 * passed straight to io_speak() in engine.c, the hooks, main.c and the
 * I/O backends are scraped from the C source by
 * tools/render_narration.py, which runs this tool too.
 *
 * Output: records separated by NUL bytes (strings contain newlines).
 * Not part of the game build; render_narration.py compiles and runs it.
 *
 * With --vocab it prints the words the parser accepts instead (verb
 * and object names and synonyms), for tools/make_grammar.py, which
 * turns them into the speech recognizer's grammar for the web build.
 *
 * With --commands it prints the raw material of every command the web
 * build's "What can I say?" list could ever show (see io_suggest in
 * io.h): "go:word|word..." for each verb some room's exit takes you
 * somewhere with, "obj:word|word..." for each takeable object. The
 * renderer turns these into the phrases a player can tap, and records
 * them in each player voice.
 */
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include "world.h"
#include "engine.h"
#include "content_adventure.h"
#include "content_scripts.h"
#include "script.h"

static void emit(const char *s) {
    if (s[0]) fwrite(s, 1, strlen(s) + 1, stdout);
}

/* Messages with a printf-style count (DWARF_PACK, THROWN_KNIVES, ...)
 * reach io_speak() already formatted by the hooks' speak1(), so emit
 * each count that can occur (bounded by the number of dwarves).
 *
 * Only a message whose sole conversion is one %d is safe to format
 * with a single int: others use %s/%S/%V (verb names, version
 * strings) that nothing formats yet, or several %d (scoring, not
 * ported). Those are emitted raw, which is how io_speak() would get
 * them today if anything spoke them at all. */
static bool single_int_format(const char *s) {
    int convs = 0;
    for (const char *p = strchr(s, '%'); p; p = strchr(p + 1, '%')) {
        if (p[1] != 'd') return false;
        convs++;
    }
    return convs == 1;
}

static void emit_formatted(const char *fmt) {
    if (!single_int_format(fmt)) { emit(fmt); return; }
    char buf[MAX_TEXT_LEN];
    for (int n = 1; n <= 6; n++) {
        snprintf(buf, sizeof buf, fmt, n);
        emit(buf);
    }
}

static void emit_vocab(World *w) {
    for (int i = 0; i < w->n_verbs; i++) {
        emit(w->verbs[i].name);
        for (int s = 0; s < w->verbs[i].n_synonyms; s++) emit(w->verbs[i].synonyms[s]);
    }
    for (int i = 0; i < w->n_objects; i++) {
        emit(w->objects[i].name);
        for (int s = 0; s < w->objects[i].n_synonyms; s++) emit(w->objects[i].synonyms[s]);
    }
}

static void emit_words(const char *kind, const char *name,
                       const char (*syns)[MAX_NAME_LEN], int n_syns) {
    char buf[MAX_TEXT_LEN];
    int len = snprintf(buf, sizeof buf, "%s:%s", kind, name);
    for (int i = 0; i < n_syns && len < (int)sizeof buf; i++)
        len += snprintf(buf + len, sizeof buf - len, "|%s", syns[i]);
    emit(buf);
}

static void emit_commands(World *w) {
    bool used[MAX_VERBS] = { false };
    for (int r = 0; r < w->n_rooms; r++)
        for (int i = 0; i < w->rooms[r].n_exits; i++) {
            Exit *e = &w->rooms[r].exits[i];
            if (e->verb >= 0 && e->verb < w->n_verbs && e->action != ACTION_SPEAK)
                used[e->verb] = true;
        }
    for (int v = 0; v < w->n_verbs; v++)
        if (used[v]) emit_words("go", w->verbs[v].name, w->verbs[v].synonyms, w->verbs[v].n_synonyms);
    for (int i = 0; i < w->n_objects; i++)
        if (w->objects[i].takeable)
            emit_words("obj", w->objects[i].name, w->objects[i].synonyms, w->objects[i].n_synonyms);

    /* Scripted actions on an object ("wave rod"): "use:verb|syn;object|syn",
     * the same shape io_suggest() offers them in. */
    int n;
    const ScriptAction *acts = script_actions(&n);
    for (int i = 0; i < n; i++) {
        if (acts[i].object < 0) continue;
        Verb *v = &w->verbs[acts[i].verb];
        Object *o = &w->objects[acts[i].object];
        char buf[MAX_TEXT_LEN];
        int len = snprintf(buf, sizeof buf, "use:%s", v->name);
        for (int k = 0; k < v->n_synonyms && len < (int)sizeof buf; k++)
            len += snprintf(buf + len, sizeof buf - len, "|%s", v->synonyms[k]);
        len += snprintf(buf + len, sizeof buf - len, ";%s", o->name);
        for (int k = 0; k < o->n_synonyms && len < (int)sizeof buf; k++)
            len += snprintf(buf + len, sizeof buf - len, "|%s", o->synonyms[k]);
        emit(buf);
    }
}

int main(int argc, char **argv) {
    static World w;  /* ~2MB: keep it off the stack */
    engine_init(&w);
    /* Failing here fails the build (make web runs this), so a broken
     * world or script is caught before it is ever deployed. */
    if (!script_init(&w, content_script_names, content_scripts, content_script_count))
        return 1;

    if (argc > 1 && strcmp(argv[1], "--vocab") == 0) {
        emit_vocab(&w);
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "--commands") == 0) {
        emit_commands(&w);
        return 0;
    }

    for (int i = 0; i < w.n_rooms; i++) {
        emit(w.rooms[i].long_desc);
        emit(w.rooms[i].short_desc);
    }
    for (int i = 0; i < w.n_objects; i++) {
        Object *o = &w.objects[i];
        emit(o->name);   /* inventory lists speak bare names */
        emit(o->desc);
        for (int s = 0; s < o->n_states; s++) {
            emit(o->state_desc[s]);
            emit(o->state_change_msg[s]);
        }
    }
    for (int i = 0; i < w.n_verbs; i++) emit(w.verbs[i].default_message);
    for (int i = 0; i < w.n_messages; i++) emit_formatted(w.messages[i]);
    /* The engine's own replies, as this world words them (world.h). */
    for (int i = 0; i < N_REPLIES; i++) emit(w.replies[i]);
    return 0;
}
