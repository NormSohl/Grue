#!/usr/bin/env python3
"""Dev-time generator: reads third_party/open-adventure/adventure.yaml and
emits content_adventure.c / content_adventure.h — a mechanical, 1:1
translation of its locations/objects/motions/actions into the same
add_room()/add_object()/add_exit()-style calls content.c already uses
by hand for the sample world.

This script is NOT part of the build (see Makefile) and is not run at
runtime. It exists because hand-transcribing 185 rooms and 70 objects
accurately isn't realistic; its output is checked in as plain,
readable C and read/maintained like any other source file from then
on. Re-run it only if adventure.yaml itself is revised upstream.

Scope (see CLAUDE.md's "Open items" for what's deliberately deferred):
  - Ported: locations (long/short desc, LIT/DEEP/NOARRR/NOBACK flags,
    forced-room detection, travel rules with open-adventure's full
    condition language), objects (words, per-state descriptions,
    state-change text, the treasure flag), motions and actions (as
    Verbs, with actions' default messages).
  - NOT ported (future work, not "room/object/motion data"): hints,
    scoring classes, turn-count thresholds, obituaries, object
    'sounds'/'texts' (listen/read verb flavor text), and the
    ALLDIFFERENT/ALLALIKE/FOREST/ABOVE/FLUID/OILY condition bits
    (grapher-only or not yet needed by any hook). Dual-room object
    placement is simplified to the first listed room. Puzzle logic
    itself (dwarves, the maze, magic words, the pirate, endgame) is
    implemented separately as hooks, not by this generator — travel
    rules that branch into hand-written movement are ported as
    ACTION_SPECIAL with open-adventure's original numeric code.

Usage: python3 tools/port_adventure.py > /dev/null   # writes the two files
"""
import sys
import yaml

YAML_PATH = "third_party/open-adventure/adventure.yaml"
OUT_C = "content_adventure.c"
OUT_H = "content_adventure.h"
OUT_LUA = "content_adventure_names.lua"

MAX_NAME_LEN = 32


def c_escape(s):
    if s is None:
        s = ""
    # Some strings in adventure.yaml carry a literal two-character
    # "\n" (backslash, n) rather than a real newline - a holdover
    # from the original's C-string authoring that the upstream YAML
    # conversion never fully cleaned up. Treat it as the line break
    # it was clearly meant to be rather than escaping the backslash
    # and printing "\n" verbatim.
    s = s.replace("\\n", "\n")
    out = []
    for ch in s:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        else:
            out.append(ch)
    return "".join(out)


def c_str(s):
    return '"' + c_escape(s) + '"'


def ident(prefix, name):
    if name is False:
        name = "NO"
    if name is True:
        name = "YES"
    # Location tags already come prefixed ("LOC_START") straight from
    # the YAML; don't double it to "LOC_LOC_START".
    if name.startswith(prefix + "_"):
        return name
    return f"{prefix}_{name}"


def main():
    with open(YAML_PATH, encoding="ascii", errors="surrogateescape") as f:
        db = yaml.safe_load(f)

    locations = [(n, b) for n, b in db["locations"]]
    objects = [(n, b) for n, b in db["objects"] if n != "NO_OBJECT"]
    motions = [(n, b) for n, b in db["motions"] if (b or {}).get("words")]
    actions = [(n if n is not False else "NO", b) for n, b in db["actions"]
               if (b or {}).get("words")]
    messages = [(n, t) for n, t in db["arbitrary_messages"]]

    loc_enum = {name: i for i, (name, _) in enumerate(locations)}
    obj_enum = {name: i for i, (name, _) in enumerate(objects)}
    msg_enum = {name: i for i, (name, _) in enumerate(messages)}

    # Word -> verb tag, built from motions first so a colliding action
    # word (there's exactly one: "conti", shared with FORWARD) never
    # overrides the movement meaning.
    word_to_verb = {}
    for name, body in motions:
        for w in body["words"]:
            word_to_verb.setdefault(w, name)
    for name, body in actions:
        for w in body["words"]:
            word_to_verb.setdefault(w, name)

    verb_names = [name for name, _ in motions] + [name for name, _ in actions]
    verb_enum = {name: i for i, name in enumerate(verb_names)}

    for names, label in ((loc_enum, "location"), (obj_enum, "object"), (verb_enum, "verb")):
        for n in names:
            assert len(ident("X", n)) - 2 < MAX_NAME_LEN, f"{label} name too long: {n}"

    # Object state labels (LAMP_DARK, TROLL_PAIDONCE, ...) are unique
    # across the whole file, same as open-adventure's own advent.h, so
    # they're safe to emit as plain top-level #defines rather than
    # namespacing them under their object's name.
    state_label_value = {}
    for oname, obody in objects:
        for i, label in enumerate(obody.get("states") or []):
            assert label not in state_label_value, f"duplicate state label {label}"
            state_label_value[label] = i

    h_lines = [
        "#ifndef CONTENT_ADVENTURE_H",
        "#define CONTENT_ADVENTURE_H",
        "",
        '#include "world.h"',
        "",
        "/* Generated by tools/port_adventure.py from open-adventure's",
        " * adventure.yaml (BSD-2-Clause, Eric S. Raymond et al). Do not",
        " * hand-edit — re-run the generator instead.",
        " *",
        " * The enums/defines below are the symbolic IDs a hand-written",
        " * hook file (e.g. content_hooks_adventure.c) uses to refer to",
        " * specific rooms/objects/verbs/messages/states by their",
        " * original open-adventure name instead of a magic number -",
        " * exactly the id->name mapping content_adventure.c itself",
        " * uses when it calls add_room()/add_object()/etc. */",
        "",
        "void world_load_adventure(World *w);",
        "",
        "enum {",
    ] + [f"    {ident('LOC', name)}," for name in loc_enum] + [
        "};",
        "",
        "enum {",
    ] + [f"    {ident('OBJ', name)}," for name in obj_enum] + [
        "};",
        "",
        "enum {",
    ] + [f"    {ident('VERB', name)}," for name in verb_enum] + [
        "};",
        "",
        "enum {",
    ] + [f"    {ident('MSG', name)}," for name in msg_enum] + [
        "};",
        "",
    ] + [f"#define {label} {value}" for label, value in state_label_value.items()] + [
        "",
        "#endif /* CONTENT_ADVENTURE_H */",
        "",
    ]
    with open(OUT_H, "w") as f:
        f.write("\n".join(h_lines))

    c = []
    c.append("/* Generated by tools/port_adventure.py — do not hand-edit. */")
    c.append('#include <string.h>')
    c.append('#include "world.h"')
    c.append('#include "content_adventure.h"')
    c.append("")

    # ---- helpers (mirrors content.c's hand-written ones, extended
    # for the richer Exit/Object shape open-adventure's data needs) ----
    c.append("""\
static VerbId add_verb(World *w, const char *name, const char *const *syns, int n_syn,
                        const char *default_msg) {
    Verb *v = &w->verbs[w->n_verbs];
    v->id = w->n_verbs;
    strncpy(v->name, name, MAX_NAME_LEN - 1);
    v->n_synonyms = n_syn;
    for (int i = 0; i < n_syn; i++) strncpy(v->synonyms[i], syns[i], MAX_NAME_LEN - 1);
    strncpy(v->default_message, default_msg ? default_msg : "", MAX_TEXT_LEN - 1);
    return w->n_verbs++;
}

static RoomId add_room(World *w, const char *name, const char *long_d, const char *short_d,
                        bool lit, bool forced, bool deep, bool noarrr, bool noback) {
    Room *r = &w->rooms[w->n_rooms];
    r->id = w->n_rooms;
    strncpy(r->name, name, MAX_NAME_LEN - 1);
    strncpy(r->long_desc, long_d, MAX_TEXT_LEN - 1);
    strncpy(r->short_desc, short_d, MAX_TEXT_LEN - 1);
    r->n_exits = 0;
    r->visited = false;
    r->lit = lit;
    r->forced = forced;
    r->deep = deep;
    r->noarrr = noarrr;
    r->noback = noback;
    return w->n_rooms++;
}

static ObjectId add_object(World *w, const char *name, const char *const *syns, int n_syn,
                            const char *desc, int n_states,
                            const char *const *state_descs, const char *const *state_changes,
                            int location, bool takeable, bool treasure) {
    Object *o = &w->objects[w->n_objects];
    o->id = w->n_objects;
    strncpy(o->name, name, MAX_NAME_LEN - 1);
    o->n_synonyms = n_syn;
    for (int i = 0; i < n_syn; i++) strncpy(o->synonyms[i], syns[i], MAX_NAME_LEN - 1);
    strncpy(o->desc, desc ? desc : "", MAX_TEXT_LEN - 1);
    o->n_states = n_states;
    for (int i = 0; i < n_states; i++) {
        strncpy(o->state_desc[i], state_descs[i], MAX_TEXT_LEN - 1);
        strncpy(o->state_change_msg[i], state_changes[i], MAX_TEXT_LEN - 1);
    }
    o->current_state = 0;
    o->location = location;
    o->takeable = takeable;
    o->scenery = false;
    o->treasure = treasure;
    return w->n_objects++;
}

static int add_message(World *w, const char *text) {
    strncpy(w->messages[w->n_messages], text, MAX_TEXT_LEN - 1);
    return w->n_messages++;
}

static void add_exit(World *w, RoomId from, VerbId verb,
                      CondType ct, int a1, int a2, bool nodwarves,
                      ExitAction action, int arg) {
    Room *r = &w->rooms[from];
    Exit *e = &r->exits[r->n_exits++];
    e->verb = verb;
    e->cond_type = ct;
    e->cond_arg1 = a1;
    e->cond_arg2 = a2;
    e->nodwarves = nodwarves;
    e->action = action;
    e->dest = e->message = e->special = 0;
    switch (action) {
    case ACTION_GOTO:    e->dest = arg; break;
    case ACTION_SPEAK:   e->message = arg; break;
    case ACTION_SPECIAL: e->special = arg; break;
    }
}
""")

    c.append("void world_load_adventure(World *w) {")
    c.append("    w->n_rooms = w->n_objects = w->n_verbs = w->n_messages = 0;")
    c.append(f"    w->current_room = {ident('LOC', 'LOC_START')};")
    c.append("    w->turn_count = 0;")
    c.append("    w->score = 0;")
    c.append("    w->game_over = false;")
    c.append("    memset(w->flags, 0, sizeof w->flags);")
    c.append("")

    # ---- verbs ----
    for name, body in motions:
        words = body["words"]
        syns = ", ".join(c_str(x) for x in words[1:])
        arr = f"(const char *const[]){{{syns}}}" if len(words) > 1 else "NULL"
        c.append(f"    add_verb(w, {c_str(words[0])}, {arr}, {len(words)-1}, NULL);"
                  f" /* {ident('VERB', name)} */")
    for name, body in actions:
        words = body["words"]
        msg = body.get("message")
        if msg in (None, "NO_MESSAGE"):
            msg = None
        syns = ", ".join(c_str(x) for x in words[1:])
        arr = f"(const char *const[]){{{syns}}}" if len(words) > 1 else "NULL"
        c.append(f"    add_verb(w, {c_str(words[0])}, {arr}, {len(words)-1}, {c_str(msg) if msg else 'NULL'});"
                  f" /* {ident('VERB', name)} */")
    c.append("")

    # ---- rooms ----
    # A location is "forced" (see Room.forced in world.h) if any of its
    # travel rules has an empty verb list - open-adventure's encoding
    # for "whatever you type, you're moved/spoken to unconditionally".
    def cbool(body, key):
        return "true" if (body.get("conditions") or {}).get(key) else "false"

    for name, body in locations:
        desc = body.get("description") or {}
        long_d = desc.get("long") or ""
        short_d = desc.get("short")
        if short_d is None:
            short_d = long_d
        forced = "true" if any(not r.get("verbs") for r in (body.get("travel") or [])) else "false"
        c.append(
            f"    add_room(w, {c_str(name)}, {c_str(long_d)}, {c_str(short_d)}, "
            f"{cbool(body,'LIT')}, {forced}, {cbool(body,'DEEP')}, {cbool(body,'NOARRR')}, "
            f"{cbool(body,'NOBACK')}); /* {ident('LOC', name)} */"
        )
    c.append("")

    # ---- objects ----
    for name, body in objects:
        words = body.get("words") or [name.lower()]
        syns = ", ".join(c_str(x) for x in words[1:])
        syn_arr = f"(const char *const[]){{{syns}}}" if len(words) > 1 else "NULL"

        states = body.get("states") or []
        descs = body.get("descriptions") or []
        changes = body.get("changes") or []
        if states:
            desc_arr_items = ", ".join(c_str(descs[i] if i < len(descs) else "") for i in range(len(states)))
            chg_arr_items = ", ".join(c_str(changes[i] if i < len(changes) else "") for i in range(len(states)))
            desc_arr = f"(const char *const[]){{{desc_arr_items}}}"
            chg_arr = f"(const char *const[]){{{chg_arr_items}}}"
            plain_desc = "NULL"
        else:
            desc_arr = "NULL"
            chg_arr = "NULL"
            plain_desc = c_str(descs[0] if descs else "")

        loc = body.get("locations")
        if isinstance(loc, list):
            loc = loc[0]
        if loc is None or loc == "LOC_NOWHERE":
            loc_c = "NOWHERE"
        else:
            loc_c = ident("LOC", loc)

        takeable = "false" if body.get("immovable") else "true"
        treasure = "true" if body.get("treasure") else "false"

        c.append(
            f"    add_object(w, {c_str(words[0])}, {syn_arr}, {len(words)-1}, {plain_desc}, "
            f"{len(states)}, {desc_arr}, {chg_arr}, {loc_c}, {takeable}, {treasure});"
            f" /* {ident('OBJ', name)} */"
        )
    c.append("")

    # ---- messages ----
    for name, text in messages:
        c.append(f"    add_message(w, {c_str(text)}); /* {ident('MSG', name)} */")
    c.append("")

    # ---- exits (travel rules, flattened one-verb-per-Exit) ----
    cond_map = {
        "pct": "COND_PCT",
        "carry": "COND_CARRY",
        "with": "COND_WITH",
        "not": "COND_NOT_STATE",
    }
    unresolved = []
    for name, body in locations:
        travel = body.get("travel") or []
        for rule in travel:
            cond = rule.get("cond")
            nodwarves = False
            ct, a1, a2 = "COND_NONE", "0", "0"
            if cond:
                if cond[0] == "nodwarves":
                    nodwarves = True
                elif cond[0] == "pct":
                    ct, a1 = cond_map["pct"], str(cond[1])
                elif cond[0] == "carry":
                    ct, a1 = cond_map["carry"], ident("OBJ", cond[1])
                elif cond[0] == "with":
                    ct, a1 = cond_map["with"], ident("OBJ", cond[1])
                elif cond[0] == "not":
                    ct = cond_map["not"]
                    a1 = ident("OBJ", cond[1])
                    state = cond[2]
                    if isinstance(state, int):
                        a2 = str(state)
                    else:
                        obj_states = dict(db["objects"])[cond[1]].get("states") or []
                        a2 = str(obj_states.index(state))
                else:
                    raise ValueError(f"unknown cond {cond}")

            action = rule["action"]
            if action[0] == "goto":
                act_c, arg = "ACTION_GOTO", ident("LOC", action[1])
            elif action[0] == "speak":
                act_c, arg = "ACTION_SPEAK", ident("MSG", action[1])
            elif action[0] == "special":
                act_c, arg = "ACTION_SPECIAL", str(action[1])
            else:
                raise ValueError(f"unknown action {action}")

            verbs = rule["verbs"]
            if not verbs:
                # Empty verb list = fires on any command, without even
                # prompting (see Room.forced / VERB_FORCED in world.h).
                c.append(
                    f"    add_exit(w, {ident('LOC', name)}, VERB_FORCED, "
                    f"{ct}, {a1}, {a2}, {'true' if nodwarves else 'false'}, {act_c}, {arg});"
                )
                continue
            for v in verbs:
                key = v.lower()
                vname = word_to_verb.get(key)
                if vname is None:
                    unresolved.append((name, v))
                    continue
                c.append(
                    f"    add_exit(w, {ident('LOC', name)}, {ident('VERB', vname)}, "
                    f"{ct}, {a1}, {a2}, {'true' if nodwarves else 'false'}, {act_c}, {arg});"
                )
    c.append("}")
    c.append("")

    with open(OUT_C, "w") as f:
        f.write("\n".join(c))

    # The same names for Lua scripts (content_adventure.lua), so a script
    # says LOC_KINGHALL / OBJ_SNAKE / MSG_BIRD_ATTACKS / BIRD_CAGED exactly
    # as a C hook would, and logic can move between the two unrenamed.
    # Also the per-room liquid the bottle needs (open-adventure's FLUID /
    # OILY conditions, otherwise not ported).
    lua = [
        "-- Generated by tools/port_adventure.py from open-adventure's",
        "-- adventure.yaml. Do not hand-edit: re-run the generator.",
        "-- Ids match content_adventure.h, which is what the engine uses.",
        "",
    ]
    for prefix, names in (("LOC", loc_enum), ("OBJ", obj_enum), ("VERB", verb_enum), ("MSG", msg_enum)):
        lua += [f"{ident(prefix, n)} = {i}" for n, i in names.items()] + [""]
    lua += [f"{label} = {value}" for label, value in state_label_value.items()] + [""]
    lua.append("-- room id -> \"water\" | \"oil\" (rooms where a bottle can be filled)")
    lua.append("LIQUID = {")
    for name, body in locations:
        cond = body.get("conditions") or {}
        if cond.get("FLUID"):
            lua.append(f"  [{ident('LOC', name)}] = \"{'oil' if cond.get('OILY') else 'water'}\",")
    lua += ["}", ""]
    with open(OUT_LUA, "w") as f:
        f.write("\n".join(lua))

    print(f"locations={len(locations)} objects={len(objects)} verbs={len(verb_names)} "
          f"messages={len(messages)}", file=sys.stderr)
    if unresolved:
        print(f"UNRESOLVED verb words: {unresolved}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
