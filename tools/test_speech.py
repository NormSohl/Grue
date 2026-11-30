#!/usr/bin/env python3
"""Dev-time check of voice-command recognition, without a microphone.

Synthesizes a list of typical commands with the game's own TTS voices,
feeds each to the same Vosk model the web build uses - once with the
game's grammar (tools/make_grammar.py) and once without - and reports
what came back after web/app.js's post-processing (drop "[unk]",
apply speech aliases). A rough proxy for a human voice, but it catches
grammar mistakes, missing aliases and words the model can't hear.

Usage: test_speech.py <vosk model dir> <grammar.json>
Needs: vosk, kokoro, numpy (see tools/narration-requirements.txt).
"""
import json, re, sys

import numpy as np
from kokoro import KPipeline
from vosk import KaldiRecognizer, Model, SetLogLevel

COMMANDS = [
    ("lock", "look"),
    # (what the player says, what the engine should receive)
    ("enter", "enter"), ("take lamp", "take lamp"), ("take the lamp", "take lamp"),
    ("get the keys", "get keys"), ("light the lantern", "light lantern"),
    ("go north", "go north"), ("north", "north"), ("south", "south"),
    ("east", "east"), ("west", "west"), ("up", "up"), ("down", "down"),
    ("northeast", "northeast"), ("southwest", "southwest"), ("inventory", "inventory"),
    ("look", "look"), ("look around", "look"), ("lock the grate", "lock grate"),
    ("drop the bottle", "drop bottle"), ("unlock the grate", "unlock grate"),
    ("open the grate", "open grate"), ("catch the bird", "catch bird"),
    ("throw axe", "throw axe"), ("kill the dwarf", "kill dwarf"),
    ("feed the bear", "feed bear"), ("wave the rod", "wave rod"),
    ("take the emerald", "take emerald"), ("take the pyramid", "take pyramid"),
    ("plugh", "plugh"), ("plover", "plover"), ("y two", "y2"),
    ("fee", "fee"), ("fie", "fie"), ("foe", "foe"), ("foo", "foo"),
    ("xyzzy", "xyzzy"), ("bed quilt", "bedquilt"), ("quit", "quit"),
]


def spoken_text(audio, rec_factory):
    rec = rec_factory()
    pcm = (np.clip(audio, -1, 1) * 32767).astype("<i2").tobytes()
    rec.AcceptWaveform(pcm)
    return json.loads(rec.FinalResult())["text"]


ARTICLES = {"the", "a", "an"}  # skipped by the engine's parser (engine.c)
WHOLE = {}  # whole-utterance aliases, filled from the grammar in main()
FILLERS = set()


def post_process(text, aliases):
    """Mirror of web/app.js commandFromSpeech(), plus the engine's
    article skipping, so results compare against what the parser uses."""
    t = " ".join(w for w in text.split() if w != "[unk]" and w not in ARTICLES and w not in FILLERS)
    for spoken, cmd in sorted(aliases.items(), key=lambda kv: -len(kv[0])):
        t = re.sub(rf"\b{re.escape(spoken)}\b", cmd, t)
    return WHOLE.get(t, t)


def resample_to_16k(audio, sr):
    n = int(len(audio) * 16000 / sr)
    return np.interp(np.linspace(0, len(audio), n, endpoint=False),
                     np.arange(len(audio)), audio).astype(np.float32)


def main():
    model_dir, grammar_path = sys.argv[1], sys.argv[2]
    SetLogLevel(-1)
    g = json.load(open(grammar_path))
    WHOLE.update(g.get("whole", {}))
    FILLERS.update(g.get("fillers", []))
    model = Model(model_dir)
    with_grammar = lambda: KaldiRecognizer(model, 16000, json.dumps(g["words"]))
    open_dict = lambda: KaldiRecognizer(model, 16000)

    voices = ["bm_george", "af_heart"]  # a second, different voice as a sanity check
    pipes = {"b": KPipeline(lang_code="b", repo_id="hexgrad/Kokoro-82M"),
             "a": KPipeline(lang_code="a", repo_id="hexgrad/Kokoro-82M")}
    ok = {v: [0, 0] for v in voices}
    for said, want in COMMANDS:
        row = [f"{said!r:24}"]
        for v in voices:
            audio = np.concatenate([a.numpy() for _, _, a in pipes[v[0]](said, voice=v)])
            audio16 = resample_to_16k(audio, 24000)
            got = post_process(spoken_text(audio16, with_grammar), g["aliases"])
            raw = spoken_text(audio16, open_dict)
            hit = got == want
            ok[v][0] += hit
            ok[v][1] += 1
            row.append(f"{'OK ' if hit else 'BAD'} {got!r:22} (open: {raw!r})")
        print("  ".join(row), flush=True)
    for v, (h, n) in ok.items():
        print(f"{v}: {h}/{n} with grammar")


if __name__ == "__main__":
    main()
