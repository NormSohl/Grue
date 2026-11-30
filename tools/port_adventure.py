#!/usr/bin/env python3
"""Dev-time generator: reads third_party/open-adventure/adventure.yaml and
emits Grue's version of the game - a mechanical, 1:1 translation of
its locations/objects/motions/actions:

  content_adventure_world.lua   the world as data: Verb/Room/Object/
                                Message/Travel constructors (script_world.c)
  content_adventure_names.lua   the same ids for the Lua action scripts
  content_adventure.h           the same ids for the C hooks

This script is NOT part of the build (see Makefile) and is not run at
runtime. It exists because hand-transcribing 185 rooms and 70 objects
accurately isn't realistic; its output is checked in as plain,
readable text. Re-run it only if adventure.yaml itself is revised
upstream - and note that once someone edits the world file by hand,
re-running it would overwrite their edits.

Scope (see CLAUDE.md's "Open items" for what's deliberately deferred):
  - Ported: locations (long/short desc, every condition bit as a tag,
    forced-room detection, travel rules with open-adventure's full
    condition language), objects (words, per-state descriptions,
    state-change text, the treasure flag as a tag), motions and actions (as
    Verbs, with actions' default messages).
  - NOT ported (future work, not "room/object/motion data"): hints,
    scoring classes, turn-count thresholds, object
    'sounds'/'texts' (listen/read verb flavor text). Dual-room object
    placement is simplified to the first listed room. Puzzle logic
    itself (dwarves, the maze, magic words, the pirate, endgame) is
    implemented separately as hooks, not by this generator — travel
    rules that branch into hand-written movement are ported as
    ACTION_SPECIAL with open-adventure's original numeric code.

Usage: python3 tools/port_adventure.py > /dev/null   # writes the three files
"""
import sys
import yaml

YAML_PATH = "third_party/open-adventure/adventure.yaml"
OUT_WORLD = "content_adventure_world.lua"
OUT_H = "content_adventure.h"
OUT_LUA = "content_adventure_names.lua"

MAX_NAME_LEN = 32

# open-adventure names only the motions its C code refers to (FORWARD,
# BACK, ENTER, ...); the rest keep a placeholder, MOT_<n>, from the
# original FORTRAN's motion-word number. Here they're named after
# their first word, written out in full (the stored words are cut to
# five letters: "upstr", "cobbl"), so travel rules read
# { VERB_ROAD, VERB_WEST, VERB_UP, go = LOC_HILL }.
# open-adventure's words are cut to five letters (the original stored
# each in a five-character field), and the parser used to match only
# the first five letters of what you typed. Grue matches whole words -
# speech recognition hears whole words, and five-letter matching made
# "northeast" mean "north" - so each truncated word is written out in
# full here, by hand: several stubs are real words that mean something
# else ("downs" is downstream, "table" the tablet, "resta" restart).
# A stub may become more than one word ("stair" -> stairs, staircase).
# Words not listed are whole already. See also COMPASS_WORDS below.
FULL_WORDS = {
    # motions
    "upstr": ["upstream"], "downs": ["downstream"], "fores": ["forest"],
    "forwa": ["forward"], "conti": ["continue"], "onwar": ["onward"],
    "retur": ["return"], "retre": ["retreat"], "valle": ["valley"],
    "stair": ["stairs", "stair", "staircase"], "outsi": ["outside"],
    "build": ["building"], "strea": ["stream"], "cobbl": ["cobble"],
    "inwar": ["inward"], "insid": ["inside"], "surfa": ["surface"],
    "nowhe": ["nowhere"], "passa": ["passage"], "tunne": ["tunnel"],
    "canyo": ["canyon"], "awkwa": ["awkward"], "upwar": ["upward"],
    "ascen": ["ascend"], "downw": ["downward"], "desce": ["descend"],
    "outdo": ["outdoors"], "barre": ["barren"], "acros": ["across"],
    "debri": ["debris"], "broke": ["broken"], "slabr": ["slabroom"],
    "secre": ["secret"], "bedqu": ["bedquilt"], "caver": ["cavern"],
    "exami": ["examine"], "descr": ["describe"], "depre": ["depression"],
    "entra": ["entrance"], "fissu": ["fissure"], "orien": ["oriental"],
    "reser": ["reservoir"],
    # actions
    "captu": ["capture"], "relea": ["release"], "disca": ["discard"],
    "mumbl": ["mumble"], "nothi": ["nothing"], "unloc": ["unlock"],
    "extin": ["extinguish"], "placa": ["placate"], "trave": ["travel"],
    "proce": ["proceed"], "explo": ["explore"], "follo": ["follow"],
    "attac": ["attack"], "strik": ["strike"], "devou": ["devour"],
    "deton": ["detonate"], "ignit": ["ignite"], "blowu": ["blowup"],
    "inven": ["inventory"], "perus": ["peruse"], "shatt": ["shatter"],
    "distu": ["disturb"], "suspe": ["suspend"], "resum": ["resume"],
    "resta": ["restart"], "liste": ["listen"], "sesam": ["sesame"],
    "abrac": ["abracadabra"], "shaza": ["shazam"], "excav": ["excavate"],
    "infor": ["information"], "wizar": ["wizard"], "versi": ["version"],
    # objects
    "lante": ["lantern"], "batte": ["batteries", "battery"],
    "bottl": ["bottle"], "carpe": ["carpet"], "cavit": ["cavity"],
    "diamo": ["diamonds"], "drawi": ["drawings"], "dwarv": ["dwarves"],
    "emera": ["emerald"], "gemst": ["gemstone"], "geyse": ["geyser"],
    "knive": ["knives"], "machi": ["machine"], "magaz": ["magazine"],
    "messa": ["message"], "mirro": ["mirror"], "neckl": ["necklace"],
    "nugge": ["nugget"], "offic": ["office"], "oyste": ["oyster"],
    "persi": ["persian"], "pillo": ["pillow"], "pirat": ["pirate"],
    "plati": ["platinum"], "plove": ["plover"], "potte": ["pottery"],
    "pyram": ["pyramid"], "sapph": ["sapphire"], "silve": ["silver"],
    "stala": ["stalactite"], "statu": ["statuette"], "tride": ["trident"],
    "velve": ["velvet"], "vendi": ["vending"], "volca": ["volcano"],
    "treas": ["treasure"], "drago": ["dragon"], "table": ["tablet"],
    "ratio": ["rations"], "spelu": ["spelunker"], "shado": ["shadow"],
    "figur": ["figure"], "windo": ["window"], "appen": ["appendage"],
    "lepor": ["leporine"], "spice": ["spices"],
    # real words that are also the stub of a longer one
    "jewel": ["jewelry", "jewel", "jewels"], "beans": ["beans", "beanstalk"],
    # The reservoir's magic word: open-adventure makes up a random
    # "Z'ZZZ"-like string each game, which can't be said aloud. Grue picks
    # one of these real words instead (content_adventure.lua, zzword()).
    "z'zzz": ["zephyr", "zircon", "zodiac", "zenith", "quasar", "nimbus", "zigzag", "vortex"],
}

# The diagonals were only ever "ne", "nw", ...: with five-letter matching
# "northeast" would have meant "north". Whole-word matching lets the
# full words in.
COMPASS_WORDS = {"ne": ["northeast"], "nw": ["northwest"], "se": ["southeast"],
                 "sw": ["southwest"]}


def full_words(words):
    """A word list with truncations written out (FULL_WORDS) and the
    compass diagonals spelled in full, in order, without repeats."""
    out = []
    for w in words:
        for x in FULL_WORDS.get(w, [w]) + COMPASS_WORDS.get(w, []):
            if x not in out:
                out.append(x)
    return out


MOTION_NAMES = {
    "MOT_2": "ROAD", "MOT_4": "UPSTREAM", "MOT_5": "DOWNSTREAM", "MOT_6": "FOREST",
    "MOT_9": "VALLEY", "MOT_10": "STAIRS", "MOT_12": "BUILDING", "MOT_13": "GULLY",
    "MOT_15": "FORK", "MOT_16": "BED", "MOT_18": "COBBLE", "MOT_20": "SURFACE",
    "MOT_22": "DARK", "MOT_23": "PASSAGE", "MOT_24": "LOW", "MOT_25": "CANYON",
    "MOT_26": "AWKWARD", "MOT_27": "GIANT", "MOT_28": "VIEW", "MOT_31": "PIT",
    "MOT_32": "OUTDOORS", "MOT_33": "CRACK", "MOT_34": "STEPS", "MOT_35": "DOME",
    "MOT_38": "HALL", "MOT_39": "JUMP", "MOT_40": "BARREN", "MOT_41": "OVER",
    "MOT_42": "ACROSS", "MOT_51": "DEBRIS", "MOT_52": "HOLE", "MOT_53": "WALL",
    "MOT_54": "BROKEN", "MOT_55": "Y2", "MOT_56": "CLIMB", "MOT_58": "FLOOR",
    "MOT_59": "ROOM", "MOT_60": "SLIT", "MOT_61": "SLAB", "MOT_66": "SECRET",
}


def lua_str(s):
    """A Lua string literal whose value is exactly the text the engine
    used to get from the C literal: short text in quotes, longer or
    multi-line text in a long bracket [[ ]] (no escapes inside, so it
    reads as written). The bracket level grows until the text can't
    close it early; a leading newline is doubled because Lua drops the
    first one after an opening bracket."""
    if s is None:
        s = ""
    # Some strings in adventure.yaml carry a literal two-character "\\n"
    # (backslash, n) rather than a real newline - a holdover from the
    # original's C-string authoring. It was clearly meant as a break.
    s = s.replace("\\n", "\n")
    if "\n" not in s and len(s) <= 60:
        return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'
    level = 0
    while (s + "]" + "=" * level + "]").find("]" + "=" * level + "]") < len(s):
        level += 1
    eq = "=" * level
    lead = "\n" if s.startswith("\n") else ""
    return f"[{eq}[{lead}{s}]{eq}]"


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
    motions = [(MOTION_NAMES.get(n, n), b) for n, b in db["motions"] if (b or {}).get("words")]
    actions = [(n if n is not False else "NO", b) for n, b in db["actions"]
               if (b or {}).get("words")]
    messages = [(n, t) for n, t in db["arbitrary_messages"]]
    # Death and reincarnation (content_adventure.lua's die()): the
    # original's question and its "yes" reply for each death, appended
    # after the ordinary messages so their ids don't move.
    for i, ob in enumerate(db["obituaries"], 1):
        messages += [(f"DEATH_{i}_QUERY", ob["query"]), (f"DEATH_{i}_YES", ob["yes_response"])]
    # What reading or listening to an object says, per state (the
    # original's objects' "texts" and "sounds"), score classes and the
    # long-game penalties: messages too, so the narration bank has them,
    # and tables in the names file map objects/states to them.
    text_msgs, sound_msgs = {}, {}
    for oname, obody in db["objects"]:
        if oname == "NO_OBJECT":
            continue
        for kind, table, tag in (("texts", text_msgs, "TEXT"), ("sounds", sound_msgs, "SOUND")):
            for i, t in enumerate(obody.get(kind) or []):
                if t:
                    mname = f"{tag}_{ident('OBJ', oname)[4:]}_{i}"
                    messages.append((mname, t))
                    table.setdefault(oname, {})[i] = mname
    # Hints (the original's checkhints): a question and the hint itself
    # for each, offered after enough turns in the rooms tagged for it.
    hint_list = []
    for h in db["hints"]:
        h = h["hint"]
        messages.append((f"HINT_{h['name']}_QUERY", h["question"]))
        messages.append((f"HINT_{h['name']}", h["hint"]))
        hint_list.append(h)
    hint_rooms = {}
    for lname, lbody in db["locations"]:
        for h in lbody.get("hints") or []:
            hint_rooms.setdefault(lname, []).append("hint_" + h["name"].lower())
    class_msgs = []
    for i, c in enumerate(db["classes"]):
        mname = None
        if c.get("message"):
            mname = f"CLASS_{i}"
            messages.append((mname, c["message"]))
        class_msgs.append((c["threshold"], mname))
    threshold_msgs = []
    for i, t in enumerate(db["turn_thresholds"]):
        mname = f"THRESHOLD_{i}"
        messages.append((mname, t["message"]))
        threshold_msgs.append((t["threshold"], t["point_loss"], mname))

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
    assert len(set(verb_names)) == len(verb_names), "a motion name collides with another verb"
    left = [n for n, _ in motions if n.startswith("MOT_")]
    assert not left, f"unnamed motions (add to MOTION_NAMES): {left}"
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
        " * exactly the numbering content_adventure_world.lua defines",
        " * them in (it checks each one as it loads). */",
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

    w = [
        "-- Generated by tools/port_adventure.py from open-adventure's",
        "-- adventure.yaml (BSD-2-Clause, Eric S. Raymond et al). Do not",
        "-- hand-edit: re-run the generator. (A hand-written game would be",
        "-- written in exactly this form - see script_world.c for what each",
        "-- constructor takes.)",
        "--",
        "-- Ids are numbered in order of definition. Each name is checked",
        "-- against content_adventure_names.lua (= content_adventure.h), so",
        "-- the C hooks, the Lua actions and this file always agree.",
        "",
        "-- ---- verbs: motions first, then actions (with a default reply) ----",
    ]

    def words_list(words):
        return "{ " + ", ".join(lua_str(x) for x in full_words(words)) + " }"

    for name, body in motions:
        w.append(f"Verb {{ {lua_str(ident('VERB', name))}, words = {words_list(body['words'])}, motion = true }}")
    for name, body in actions:
        msg = body.get("message")
        reply = "" if msg in (None, "NO_MESSAGE") else f", reply = {lua_str(msg)}"
        # "say" takes any word; "seed" and "waste" take a number.
        text = ", takes_text = true" if name in ("SAY", "SEED", "WASTE") else ""
        w.append(f"Verb {{ {lua_str(ident('VERB', name))}, words = {words_list(body['words'])}{reply}{text} }}")
    w.append("")

    # ---- rooms ----
    # "forced" (Room.forced in world.h) isn't written: the engine works
    # it out from a Travel rule with no verbs.
    w.append("-- ---- rooms ----")
    for name, body in locations:
        desc = body.get("description") or {}
        long_d = desc.get("long") or ""
        short_d = desc.get("short")
        cond = body.get("conditions") or {}
        parts = [lua_str(name), f"long = {lua_str(long_d)}"]
        if short_d is not None and short_d != long_d:
            parts.append(f"short = {lua_str(short_d)}")
        # Every open-adventure room condition becomes a tag ("lit",
        # "deep", "noback", "forest", "fluid", "oily", ...): the engine
        # stores them without knowing them; hooks and scripts ask.
        tags = [k.lower() for k, v in cond.items() if v] + hint_rooms.get(name, [])
        if tags:
            parts.append("tags = { " + ", ".join(lua_str(t) for t in tags) + " }")
        w.append("Room { " + ",\n  ".join(parts) + " }")
    w.append("")

    # ---- objects ----
    w.append("-- ---- objects (no 'at': starts nowhere) ----")
    for name, body in objects:
        words = body.get("words") or [name.lower()]
        parts = [lua_str(ident("OBJ", name)), f"words = {words_list(words)}"]
        loc = body.get("locations")
        also = None
        if isinstance(loc, list):
            loc, also = loc[0], loc[1]
        if loc is not None and loc != "LOC_NOWHERE":
            parts.append(f"at = {ident('LOC', loc)}")
        if also is not None and also != "LOC_NOWHERE":
            # A second room it's also at: the grate from below, the
            # far end of a bridge, the dragon's other side.
            parts.append(f"also = {ident('LOC', also)}")
        if body.get("inventory"):
            parts.append(f"title = {lua_str(body['inventory'])}")
        if body.get("immovable"):
            parts.append("immovable = true")
        if body.get("treasure"):
            parts.append('tags = { "treasure" }')
        states = body.get("states") or []
        descs = body.get("descriptions") or []
        changes = body.get("changes") or []
        if not states and len(descs) > 1:
            # Several descriptions but no named states (a gem "resting
            # in a small cavity", the top of the beanstalk): the
            # original picks one by number, so give them numbered labels.
            states = [f"{ident('OBJ', name)[4:]}_STATE_{i}" for i in range(len(descs))]
        if states:
            st = []
            for i, label in enumerate(states):
                item = [lua_str(label)]
                d = descs[i] if i < len(descs) else None
                ch = changes[i] if i < len(changes) else None
                if d:
                    item.append(f"desc = {lua_str(d)}")
                if ch:
                    item.append(f"change = {lua_str(ch)}")
                st.append("    { " + ", ".join(item) + " },")
            parts.append("states = {\n" + "\n".join(st) + "\n  }")
        elif descs and descs[0]:
            parts.append(f"desc = {lua_str(descs[0])}")
        w.append("Object { " + ",\n  ".join(parts) + " }")
    w.append("")

    # ---- messages ----
    w.append("-- ---- messages (what travel rules and scripts say) ----")
    for name, text in messages:
        w.append(f"Message {{ {lua_str(ident('MSG', name))}, {lua_str(text)} }}")
    w.append("")

    # ---- travel rules, one Travel per room, in the YAML's order ----
    w.append("-- ---- travel: tried in order, first match wins; no verbs = forced ----")
    unresolved = []
    obj_bodies = dict(db["objects"])
    for name, body in locations:
        travel = body.get("travel") or []
        if not travel:
            continue
        rules = []
        for rule in travel:
            items = []
            for v in rule["verbs"]:
                vname = word_to_verb.get(v.lower())
                if vname is None:
                    unresolved.append((name, v))
                    continue
                items.append(ident("VERB", vname))
            action = rule["action"]
            if action[0] == "goto":
                items.append(f"go = {ident('LOC', action[1])}")
            elif action[0] == "speak":
                items.append(f"say = {ident('MSG', action[1])}")
            elif action[0] == "special":
                items.append(f"special = {action[1]}")
            else:
                raise ValueError(f"unknown action {action}")
            cond = rule.get("cond")
            if cond:
                if cond[0] == "nodwarves":
                    # The original compiles "nodwarves" as a 100% chance:
                    # always passes, but rolls the dice - and every later
                    # roll depends on that, so Grue rolls too.
                    items.append('pct = 100, tags = { "nodwarves" }')
                elif cond[0] == "pct":
                    items.append(f"pct = {cond[1]}")
                elif cond[0] in ("carry", "with"):
                    items.append(f"{cond[0]} = {ident('OBJ', cond[1])}")
                elif cond[0] == "not":
                    state = cond[2]
                    if not isinstance(state, int):
                        # Validate the label; the label itself is the
                        # global holding its number.
                        assert state in (obj_bodies[cond[1]].get("states") or []), cond
                    items.append(f"unless = {{ {ident('OBJ', cond[1])}, {state} }}")
                else:
                    raise ValueError(f"unknown cond {cond}")
            rules.append("  { " + ", ".join(items) + " },")
        w.append(f"Travel {{ {ident('LOC', name)},")
        w += rules
        w.append("}")
    w.append("")
    # The engine's "I don't know that word." in the original's words.
    dont_know = dict(db["arbitrary_messages"])["DONT_KNOW"]
    w.append(f"Reply {{ \"unknown_word\", {lua_str(dont_know)} }}")
    w.append("")
    w.append(f"Start({ident('LOC', 'LOC_START')})")
    w.append("")

    with open(OUT_WORLD, "w") as f:
        f.write("\n".join(w))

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
    def msg_table(name, comment, table):
        lua.append(f"-- {comment}")
        lua.append(f"{name} = {{")
        for oname, by_state in table.items():
            items = ", ".join(f"[{st}] = {ident('MSG', m)}" for st, m in by_state.items())
            lua.append(f"  [{ident('OBJ', oname)}] = {{ {items} }},")
        lua.extend(["}", ""])
    msg_table("TEXTS", "object -> { state -> MSG }: what reading it says", text_msgs)
    msg_table("SOUNDS", "object -> { state -> MSG }: what listening to it says", sound_msgs)
    lua.append("-- room -> MSG: what you hear there; LOUD rooms drown out everything else")
    lua.append("ROOM_SOUNDS = {")
    for name, body in locations:
        if body.get("sound") and body["sound"] != "SILENT":
            lua.append(f"  [{ident('LOC', name)}] = {ident('MSG', body['sound'])},")
    lua += ["}", "LOUD = {"]
    for name, body in locations:
        if body.get("loud"):
            lua.append(f"  [{ident('LOC', name)}] = true,")
    lua += ["}", ""]
    lua.append("-- hints, in the original's order: { room tag, turns there first, points, question, hint }")
    lua.append("HINTS = {")
    for h in hint_list:
        lua.append(f"  {{ \"hint_{h['name'].lower()}\", {h['turns']}, {h['penalty']}, "
                   f"{ident('MSG', 'HINT_' + h['name'] + '_QUERY')}, {ident('MSG', 'HINT_' + h['name'])} }},")
    lua += ["}", ""]
    lua.append("-- score classes: { highest score in the class, MSG }")
    lua.append("CLASSES = {")
    for thr, m in class_msgs:
        if m:
            lua.append(f"  {{ {thr}, {ident('MSG', m)} }},")
    lua += ["}", ""]
    lua.append("-- long-game penalties: { turns, points lost, MSG }")
    lua.append("THRESHOLDS = {")
    for thr, loss, m in threshold_msgs:
        lua.append(f"  {{ {thr}, {loss}, {ident('MSG', m)} }},")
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
