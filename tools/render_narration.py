#!/usr/bin/env python3
"""Dev-time generator: pre-render every line the game can speak.

The web build doesn't synthesize speech on the player's device for
anything it can know in advance. Adventure's text is fixed, so this
script renders all of it once, offline, and the web io_speak() plays
the clip whose name is the hash of the exact string it was handed.
Lines with no clip (anything new, or composed at runtime) fall back to
live synthesis in the browser with the same voice, so they sound the
same, just with a moment's delay.

Where the strings come from:
  1. tools/dump_speech (C): loads the real World via the same loader
     main.c uses and prints every room/object/message/verb string, so
     the keys match what the engine passes to io_speak() byte for byte.
  2. String literals passed straight to io_speak() in the C sources
     (engine.c's "Taken.", the hooks, main.c's "Goodbye.", ...),
     scraped here with a regex.

Clip names are FNV-1a 64-bit hashes of the UTF-8 bytes, as 16 lowercase
hex digits. The web I/O layer must use the identical hash: see
narration_key() below and its C twin.

Not part of the build. Needs a Python env with `kokoro`, `soundfile`
and the spaCy `en_core_web_sm` model, plus espeak-ng and ffmpeg on PATH.
Re-run after content changes; existing clips are kept (pass --force to
re-render), and clips no longer referenced are reported, not deleted.

Usage: render_narration.py [--out narration] [--voice bm_george]
                           [--force] [--list] [--missing]
"""
import argparse, glob, json, os, re, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FNV_OFFSET, FNV_PRIME = 0xcbf29ce484222325, 0x100000001b3


def narration_key(text: str) -> str:
    h = FNV_OFFSET
    for b in text.encode("utf-8"):
        h = ((h ^ b) * FNV_PRIME) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


def dump_speech(*args):
    """Run tools/dump_speech (built by the Makefile, which knows its
    sources: the engine, Lua and the embedded scripts) and return its
    NUL-separated records."""
    subprocess.run(["make", "-s", "build/dump_speech"], cwd=ROOT, check=True)
    out = subprocess.run([os.path.join(ROOT, "build", "dump_speech"), *args],
                         cwd=ROOT, check=True, capture_output=True).stdout
    return [r.decode("utf-8") for r in out.split(b"\0") if r]


def world_strings():
    return dump_speech()


# io_speak("a" "b") - one or more adjacent C string literals as the
# only argument. Calls with a variable argument are covered by (1).
LITERAL_CALL = re.compile(r'io_speak\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)\)')
C_STRING = re.compile(r'"((?:[^"\\]|\\.)*)"')


# say("...") / ask("...") in Lua content scripts: a single literal,
# single- or double-quoted. Text built at runtime isn't caught (it's
# synthesized live), and messages passed by id (say(MSG_...)) are World
# strings already.
LUA_SAY = re.compile(r"""\b(?:say|ask)\(\s*(?:"((?:[^"\\]|\\.)*)"|'((?:[^'\\]|\\.)*)')\s*\)""")


def lua_strings():
    found = []
    for path in sorted(glob.glob(os.path.join(ROOT, "*.lua"))):
        for m in LUA_SAY.finditer(open(path, encoding="utf-8").read()):
            lit = m.group(1) if m.group(1) is not None else m.group(2)
            found.append(lit.encode().decode("unicode_escape"))
    return found


def literal_strings():
    found = lua_strings()
    for path in sorted(glob.glob(os.path.join(ROOT, "*.c"))):
        if os.path.basename(path) == "content.c":
            continue  # the 4-room sample world, not wired into main
        src = open(path, encoding="utf-8").read()
        for m in LITERAL_CALL.finditer(src):
            parts = C_STRING.findall(m.group(1))
            found.append("".join(p.encode().decode("unicode_escape")
                                 for p in parts))
    return found


# Spoken form only; the key is always computed on the original string.
def spoken_form(text: str) -> str:
    t = re.sub(r"(\w)-\n(\w)", r"\1\2", text)     # undo hard-wrap hyphens
    t = t.replace(">>", "").replace("<<", "")     # >>Foof!<<
    t = re.sub(r"\s+", " ", t).strip()
    for word, say in PRONOUNCE.items():
        t = re.sub(rf"\b{word}\b", say, t, flags=re.IGNORECASE)
    return t


# Words the voice gets wrong. Kept tiny and explicit: add an entry only
# after hearing a clip mispronounce it.
PRONOUNCE = {
    "xyzzy": "zizzy",
    "plugh": "plugh",
}


def render(items, out_dir, voice, spoken=None):
    """Render (key, text) pairs to out_dir/<key>.mp3 in one Kokoro voice.
    A voice id's first letter is its accent: b = British, a = American."""
    import numpy as np
    import soundfile as sf
    from kokoro import KPipeline

    spoken = spoken or spoken_form
    os.makedirs(out_dir, exist_ok=True)
    pipe = KPipeline(lang_code=voice[0], repo_id="hexgrad/Kokoro-82M")
    for n, (key, text) in enumerate(items, 1):
        said = spoken(text)
        audio = np.concatenate([a.numpy() for _, _, a in pipe(said, voice=voice)])
        with tempfile.NamedTemporaryFile(suffix=".wav") as wav:
            sf.write(wav.name, audio, 24000)
            subprocess.run(
                ["ffmpeg", "-y", "-loglevel", "error", "-i", wav.name,
                 "-af", "loudnorm=I=-18:TP=-1.5:LRA=11", "-ar", "24000",
                 "-ac", "1", "-c:a", "libmp3lame", "-b:a", "48k",
                 os.path.join(out_dir, f"{key}.mp3")], check=True)
        print(f"[{voice} {n}/{len(items)}] {key} {said[:60]!r}", flush=True)


# ---- the player's own voice --------------------------------------------
# When a player taps a suggestion or types a command instead of saying
# it, the web build speaks the command in a voice the player chose
# before the narrator answers. Tappable commands are a finite set, so
# they're pre-rendered in every player voice, like the narration.

def player_voices():
    return json.load(open(os.path.join(ROOT, "web", "player-voices.json")))


def player_commands():
    """Every command the "What can I say?" list could ever show.

    Mirrors web/app.js: an exit shows as one of its words, an object as
    "take"/"drop" plus one of its words, and a word is shown the way it
    was heard - the parser's 5-letter truncation ("lante") becomes the
    whole word from the game's text ("lantern"). Commands typed freehand
    fall outside this set and are synthesized live instead.
    """
    records = dump_speech("--commands")
    text = " ".join(t for t in world_strings() + literal_strings() if " " in t.strip())
    corpus = set(re.findall(r"[a-z]+", text.lower()))

    def forms(token):
        token = token.lower()
        if not token.isalpha() or len(token) < 2:
            return set()
        longer = {w for w in corpus if len(w) > 5 and w.startswith(token)} \
            if len(token) == 5 else set()
        # A 5-letter stub ("acros") is shown only if it's a real word in
        # the game's text ("north"); otherwise web/app.js shows its whole
        # form ("across"), so that's what gets rendered.
        if token in corpus or len(token) < 5 or not longer:
            longer.add(token)
        return longer

    cmds = {"look", "inventory", "help", "repeat"}
    for item in records:
        kind, words = item.split(":", 1)
        if kind == "use":   # scripted action: "verb|syn;object|syn"
            verbs, objs = words.split(";")
            vforms = set().union(*(forms(w) for w in verbs.split("|")))
            oforms = set().union(*(forms(w) for w in objs.split("|")))
            cmds.update(f"{v} {o}" for v in vforms for o in oforms)
            continue
        for f in set().union(*(forms(w) for w in words.split("|"))):
            if kind == "go":
                cmds.add(f)
            else:
                cmds.update({f"take {f}", f"drop {f}"})
    return sorted(cmds)


def player_spoken_form(cmd):
    """A command as the player would say it: "take lamp" -> "Take lamp." """
    return spoken_form(cmd[:1].upper() + cmd[1:] + ".")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "narration"))
    ap.add_argument("--voice", default="bm_george")
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--list", action="store_true",
                    help="print the lines and exit without rendering")
    ap.add_argument("--missing", action="store_true",
                    help="print how many clips are missing from --out "
                         "(narration and player voices), and exit; needs no "
                         "speech libraries (used by CI to skip installing "
                         "them when nothing is new)")
    args = ap.parse_args()

    texts = sorted(set(world_strings()) | set(literal_strings()))
    manifest = {narration_key(t): t for t in texts}
    if len(manifest) != len(texts):
        sys.exit("hash collision: pick a wider hash")
    commands = player_commands()
    player = {narration_key(c): c for c in commands}
    if len(player) != len(commands):
        sys.exit("hash collision in player commands")
    voices = player_voices()

    if args.list:
        for k, t in manifest.items():
            print(k, json.dumps(t))
        for k, c in player.items():
            print(k, "player:", json.dumps(c))
        return

    def missing_in(directory, wanted):
        have = {os.path.basename(p)[:-4] for p in glob.glob(f"{directory}/*.mp3")}
        todo = [(k, t) for k, t in wanted.items() if args.force or k not in have]
        return todo, sorted(have - wanted.keys())

    todo, stale = missing_in(args.out, manifest)
    player_todo = {v: missing_in(os.path.join(args.out, "voices", v), player)[0]
                   for v in voices["voices"]}

    if args.missing:
        print(len(todo) + sum(len(t) for t in player_todo.values()))
        return

    os.makedirs(args.out, exist_ok=True)
    print(f"{len(manifest)} lines, {len(todo)} to render, {len(stale)} stale clips; "
          f"{len(player)} player commands x {len(voices['voices'])} voices, "
          f"{sum(len(t) for t in player_todo.values())} to render", flush=True)
    if todo:
        render(todo, args.out, args.voice)
    for v, items in player_todo.items():
        if items:
            render(items, os.path.join(args.out, "voices", v), v, player_spoken_form)

    with open(os.path.join(args.out, "manifest.json"), "w") as f:
        json.dump({"voice": f"kokoro-82m/{args.voice}",
                   "hash": "fnv1a64", "lines": manifest,
                   "player": {"default": voices["default"], "voices": voices["voices"],
                              "lines": player}},
                  f, indent=0, sort_keys=True)
    for k in stale:
        print("stale (not referenced any more):", k)


if __name__ == "__main__":
    main()
