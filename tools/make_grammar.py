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
     parser accepts, as whole words ("lantern", "upstream" - the world
     file stores them whole; see FULL_WORDS in tools/port_adventure.py).
  2. web/speech-aliases.json: spoken stand-ins for words the model can't
     hear because they aren't English ("xyzzy", "plugh"); web/app.js
     rewrites them back to the real command before the engine sees it.
Every word must be in the model's own vocabulary (read from the symbol
table inside its Gr.fst), or Vosk silently ignores it.

Usage: make_grammar.py <vosk model dir> <out.json>
"""
import json, os, re, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from render_narration import ROOT  # noqa: E402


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
    from render_narration import dump_speech
    return {w.lower() for w in dump_speech("--vocab")}


def hearable(token, lexicon):
    """The token, if the recognizer can hear it. Not single letters
    ("n") or tokens with digits ("y2", "h2o"): those are said as real
    words or aliases instead."""
    return {token} if token.isalpha() and len(token) > 1 and token in lexicon else set()


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    model_dir, out = sys.argv[1], sys.argv[2]
    lexicon = model_words(model_dir)
    aliases = json.load(open(os.path.join(ROOT, "web", "speech-aliases.json")))["aliases"]

    words, unheard = set(), []
    for token in sorted(parser_words()):
        got = hearable(token, lexicon)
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
