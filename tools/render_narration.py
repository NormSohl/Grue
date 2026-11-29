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


def world_strings():
    exe = os.path.join(tempfile.mkdtemp(), "dump_speech")
    srcs = ["tools/dump_speech.c", "engine.c", "world.c",
            "content_adventure.c", "io_stdio.c"]
    subprocess.run(["cc", "-std=c11", "-I.", "-o", exe, *srcs],
                   cwd=ROOT, check=True)
    out = subprocess.run([exe], cwd=ROOT, check=True,
                         capture_output=True).stdout
    return [r.decode("utf-8") for r in out.split(b"\0") if r]


# io_speak("a" "b") - one or more adjacent C string literals as the
# only argument. Calls with a variable argument are covered by (1).
LITERAL_CALL = re.compile(r'io_speak\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)\)')
C_STRING = re.compile(r'"((?:[^"\\]|\\.)*)"')


def literal_strings():
    found = []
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


def render(items, out_dir, voice):
    import numpy as np
    import soundfile as sf
    from kokoro import KPipeline

    pipe = KPipeline(lang_code="b", repo_id="hexgrad/Kokoro-82M")
    for n, (key, text) in enumerate(items, 1):
        said = spoken_form(text)
        audio = np.concatenate([a.numpy() for _, _, a in pipe(said, voice=voice)])
        with tempfile.NamedTemporaryFile(suffix=".wav") as wav:
            sf.write(wav.name, audio, 24000)
            subprocess.run(
                ["ffmpeg", "-y", "-loglevel", "error", "-i", wav.name,
                 "-af", "loudnorm=I=-18:TP=-1.5:LRA=11", "-ar", "24000",
                 "-ac", "1", "-c:a", "libmp3lame", "-b:a", "48k",
                 os.path.join(out_dir, f"{key}.mp3")], check=True)
        print(f"[{n}/{len(items)}] {key} {said[:60]!r}", flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "narration"))
    ap.add_argument("--voice", default="bm_george")
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--list", action="store_true",
                    help="print the lines and exit without rendering")
    ap.add_argument("--missing", action="store_true",
                    help="print how many lines have no clip in --out, and "
                         "exit; needs no speech libraries (used by CI to "
                         "skip installing them when nothing is new)")
    args = ap.parse_args()

    texts = sorted(set(world_strings()) | set(literal_strings()))
    manifest = {narration_key(t): t for t in texts}
    if len(manifest) != len(texts):
        sys.exit("hash collision: pick a wider hash")

    if args.list:
        for k, t in manifest.items():
            print(k, json.dumps(t))
        return

    os.makedirs(args.out, exist_ok=True)
    have = {os.path.basename(p)[:-4] for p in glob.glob(f"{args.out}/*.mp3")}
    todo = [(k, t) for k, t in manifest.items() if args.force or k not in have]
    stale = sorted(have - manifest.keys())

    if args.missing:
        print(len(todo))
        return

    print(f"{len(manifest)} lines, {len(todo)} to render, "
          f"{len(stale)} stale clips", flush=True)
    if todo:
        render(todo, args.out, args.voice)

    with open(os.path.join(args.out, "manifest.json"), "w") as f:
        json.dump({"voice": f"kokoro-82m/{args.voice}",
                   "hash": "fnv1a64", "lines": manifest}, f, indent=0,
                  sort_keys=True)
    for k in stale:
        print("stale (not referenced any more):", k)


if __name__ == "__main__":
    main()
