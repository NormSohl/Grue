#!/usr/bin/env python3
"""Dev-time generator: the speech recognizer's grammar for the web build.

Vosk can be told which words it is allowed to hear. For a game with a
fixed vocabulary that matters a lot: instead of guessing among 150,000
English words, the recognizer only has to pick among the few hundred
the parser understands, so "take lamp" stops coming back as "take
lamb". Anything outside the list comes back as "[unk]", which
web/app.js drops - so "take the lamp" reaches the parser as "take
lamp", which suits its two-word grammar.

Where the words come from:
  1. tools/dump_speech --vocab: every verb/object name and synonym the
     parser accepts. Open-adventure stores most of them truncated to 5
     letters ("lante", "spelu"), since its parser compares only the
     first 5, so each is expanded to the full words that start with it
     in the game's own text ("lantern", "spelunker"), falling back to
     the shortest such words the model knows.
  2. web/speech-aliases.json: spoken stand-ins for words the model can't
     hear because they aren't English ("xyzzy", "plugh"); web/app.js
     rewrites them back to the real command before the engine sees it.
Every word must be in the model's own vocabulary (read from the symbol
table inside its Gr.fst), or Vosk silently ignores it.

Usage: make_grammar.py <vosk model dir> <out.json>
"""
import json, os, re, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from render_narration import ROOT, world_strings, literal_strings  # noqa: E402

TRUNCATED_LEN = 5     # open-adventure's WORD_ABBREV_LEN


def model_words(model_dir):
    """Read the word symbol table OpenFst embeds in graph/Gr.fst."""
    data = open(os.path.join(model_dir, "graph", "Gr.fst"), "rb").read()
    pos = data.find(struct.pack("<i", 2125658996))  # SymbolTable magic
    if pos < 0:
        sys.exit("no symbol table in Gr.fst")
    pos += 4

    def read_str():
        nonlocal pos
        (n,) = struct.unpack_from("<i", data, pos)
        s = data[pos + 4: pos + 4 + n].decode("utf-8", "replace")
        pos += 4 + n
        return s

    def read_i64():
        nonlocal pos
        (v,) = struct.unpack_from("<q", data, pos)
        pos += 8
        return v

    read_str()                 # table name
    read_i64()                 # available key
    size = read_i64()
    words = set()
    for _ in range(size):
        words.add(read_str())
        read_i64()
    return words


def parser_words():
    import subprocess, tempfile
    exe = os.path.join(tempfile.mkdtemp(), "dump_speech")
    subprocess.run(["cc", "-std=c11", "-I.", "-o", exe, "tools/dump_speech.c",
                    "engine.c", "world.c", "content_adventure.c", "io_stdio.c"],
                   cwd=ROOT, check=True)
    out = subprocess.run([exe, "--vocab"], cwd=ROOT, check=True,
                         capture_output=True).stdout
    return {w.decode().lower() for w in out.split(b"\0") if w}


def game_text_words():
    # Sentences only: the bare object names (inventory lines) are the
    # truncated parser words themselves ("batte"), not English.
    lines = [t for t in world_strings() + literal_strings() if " " in t.strip()]
    text = " ".join(lines).lower()
    return set(re.findall(r"[a-z]+", text))


def expand(token, corpus, lexicon):
    """Spoken word(s) for one parser token, which may be truncated.

    Deliberately stingy: every extra word in the grammar is one more
    thing a misheard command can turn into. A token that is already a
    whole word in the game's text ("north", "where") is used as is; a
    truncated one ("lante") becomes every completion of it in the game's
    own text ("lantern", "lanterns") - all of them, because the web
    build's "what can I say?" list shows the word the player actually
    heard, and that word has to be recognizable - else the single
    shortest completion the model knows.
    """
    if not token.isalpha() or len(token) < 2:
        return set()  # "h2o", "y2", single letters: covered by real words/aliases
    if len(token) < TRUNCATED_LEN or token in corpus:
        return {token} if token in lexicon else set()
    heard = {w for w in corpus if w.startswith(token) and w in lexicon}
    if heard:
        return heard
    pool = sorted((w for w in lexicon if w.startswith(token) and w.isalpha()), key=len)
    return set(pool[:1])


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    model_dir, out = sys.argv[1], sys.argv[2]
    lexicon = model_words(model_dir)
    corpus = game_text_words()
    aliases = json.load(open(os.path.join(ROOT, "web", "speech-aliases.json")))["aliases"]

    words, unheard = set(), []
    for token in sorted(parser_words()):
        got = expand(token, corpus, lexicon)
        if got:
            words |= got
        elif token.isalpha() and len(token) > 1:
            unheard.append(token)
    # Articles: the engine skips them, but they must be in the grammar,
    # or Vosk forces each spoken "the" onto the nearest game word
    # ("take the emerald" -> "take gully emerald").
    words |= {"the", "a", "an"}
    # Front-end controls ("repeat", "sleep"): handled by web/app.js, not
    # the engine, but they still have to be hearable.
    extra = json.load(open(os.path.join(ROOT, "web", "speech-aliases.json")))
    controls = extra.get("controls", []) + extra.get("fillers", [])
    for w in controls:
        if w not in lexicon:
            sys.exit(f"control word {w!r} is not in the model's vocabulary")
        words.add(w)
    for spoken in aliases:
        for w in spoken.split():
            if w not in lexicon:
                sys.exit(f"alias word {w!r} is not in the model's vocabulary")
            words.add(w)

    covered = {c for s in aliases.values() for c in s.split()}
    missing = [t for t in unheard if t not in covered]
    if missing:
        print("warning: no spoken form for:", " ".join(missing), file=sys.stderr)

    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    with open(out, "w") as f:
        whole = json.load(open(os.path.join(ROOT, "web", "speech-aliases.json"))).get("whole", {})
        json.dump({"words": sorted(words) + ["[unk]"], "aliases": aliases, "whole": whole,
                   "fillers": extra.get("fillers", [])}, f, indent=0)
    print(f"{len(words)} words, {len(aliases)} aliases -> {out}")


if __name__ == "__main__":
    main()
