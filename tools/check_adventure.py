#!/usr/bin/env python3
"""Replay open-adventure's own test games in Grue and compare, word for word.

open-adventure (the C original this game is ported from) ships about a
hundred scripted games with the exact output they must produce, all
seeded so the dice fall the same way every time. Grue's engine uses the
same dice (open-adventure's LCG, engine_random) rolled in the same
order, so the same games produce the same text. That makes the
original's suite Grue's regression test: `make check`.

Vendored from open-adventure (BSD-2-Clause, see ../third_party/
open-adventure/COPYING) at commit e6160529e70a, 2026-07-08:
third_party/open-adventure/tests/*.log (the commands) and *.chk (the
expected transcript).

Grue differs on purpose in a few ways, and the comparison allows for
exactly those:
  - the reservoir's magic word is a real word you can say, picked by the
    same dice (the log's word is swapped for Grue's);
  - the forest hint; and "help" gives Grue's how-to-play, the original's
    help is "details" (the driver sends that for "help");
  - after a death, "Shall I put you back where you were?" (the driver
    answers no, so the original's reincarnation is what's checked), and
    "You are now on your third life." from the second death on;
  - "Goodbye." at the end;
  - no tip about typing "w" instead of "west" (a voice game).
Tests that save and resume through a file, or take command-line options,
are skipped: Grue saves itself every turn and has no options.

Usage: check_adventure.py <advent-text> [test...]   (exit 1 on a failure)
"""
import os, re, select, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TESTS = os.path.join(ROOT, "third_party", "open-adventure", "tests")

# Grue's reservoir words, in content_adventure.lua's order: the original
# draws five letters, Grue maps the first to a word.
ZZWORDS = ["zephyr", "zircon", "zodiac", "zenith", "quasar", "nimbus", "zigzag", "vortex"]
PUT_BACK = "Shall I put you back where you were, just before it happened?"
GRUE_ONLY = [
    r"You seem to be lost\. In this forest, heading east usually gets you out\.",
    r"You are now on (your \w+ life|life number \d+)\.",
    r"I didn't catch that\.",
]

# Tests whose difference is a known, deliberate one (or an artifact of
# the test format), with why.
EXPECTED = {
    "illformed": "a blank answer to the original's opening question, which Grue doesn't ask",
    "fail_hint_ogre": "a command that is only a space",
    "placeholder": "Grue reads commands in lower case, so echoes \"z'zzz\" not \"Z'ZZZ\"",
    "pitfall": "a third death: the original's last life; Grue's lives are unlimited",
    "goback": "a third death: the original's last life; Grue's lives are unlimited",
}


def norm(text):
    return " ".join(text.split())


def play(exe, commands):
    """Feed the commands one at a time; the response to each, as text."""
    p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
    buf = b""

    def until_prompt():
        nonlocal buf
        while not buf.endswith(b"> ") and p.poll() is None:
            ready, _, _ = select.select([p.stdout], [], [], 10)
            chunk = os.read(p.stdout.fileno(), 65536) if ready else b""
            if not chunk:
                break
            buf += chunk
        out, buf = buf.decode("latin-1"), b""
        return out[:-2] if out.endswith("> ") else out

    def send(line):
        try:
            p.stdin.write((line + "\n").encode("latin-1"))
            p.stdin.flush()
            return True
        except BrokenPipeError:
            return False

    until_prompt()                       # Grue's spoken introduction
    responses = []
    for c in commands:
        if not send(c):
            responses.append("")
            continue
        r = until_prompt()
        while PUT_BACK in r and send("no"):   # Grue's own question: no
            r = r.replace(PUT_BACK, "") + until_prompt()
        responses.append(r)
    try:
        p.stdin.close()
    except BrokenPipeError:
        pass
    rest = p.stdout.read().decode("latin-1")
    p.wait()
    if responses:
        responses[-1] += rest
    return responses


def check(exe, name):
    log = open(os.path.join(TESTS, name + ".log"), encoding="latin-1").read()
    chk = open(os.path.join(TESTS, name + ".chk"), encoding="latin-1").read()
    commands = [l for l in log.splitlines() if not l.startswith("#")][1:]  # 1st: "instructions?"
    if re.search(r"^#options:", log, re.M):
        return "skip", "takes command-line options"
    if any(re.match(r"\s*(save|resume|suspend|pause|restart)\b", c, re.I) for c in commands):
        return "skip", "saves and resumes through a file"
    m = (re.search(r"believes it is \"([A-Z]'[A-Z]{3})\"", chk) or
         re.search(r"^([A-Za-z]'[A-Za-z]{3})$", "\n".join(commands), re.M))
    word = m.group(1).lower() if m else None
    ours_word = ZZWORDS[(ord(word[0]) - ord("a")) % len(ZZWORDS)] if word else None
    if word:
        commands = [re.sub(re.escape(word), ours_word, c, flags=re.I) for c in commands]
    # The original's help is Grue's "details" ("help" is the how-to-play).
    commands = ["details" if c.strip().lower() in ("help", "?") else c for c in commands]
    responses = play(exe, commands)
    parts = re.split(r"^> (.*)$", chk, flags=re.M)
    expected = [(parts[i], parts[i + 1]) for i in range(1, len(parts) - 1, 2)][1:]
    expected = expected[:len(commands)]   # the last prompt meets end of input
    for i, (command, want) in enumerate(expected):
        got = responses[i] if i < len(responses) else ""
        got = re.sub(r"^.*Here is the original game's advice on exploring\.", "", norm(got))
        for pattern in GRUE_ONLY:
            got = re.sub(pattern, "", got)
        got = norm(re.sub(r"\s*Goodbye\.\s*$", "", got))
        want = norm(want).replace("If you prefer, simply type w rather than west. ", "")
        if word:
            want = want.replace(word.upper(), ours_word.upper())
        if got != want and not (i == len(expected) - 1 and want.startswith(got)):
            k = next((j for j in range(min(len(got), len(want))) if got[j] != want[j]),
                     min(len(got), len(want)))
            return "fail", (f"command {i + 1}, \"{command}\"\n"
                            f"    Grue:     ...{got[max(0, k - 60):k + 120]}\n"
                            f"    original: ...{want[max(0, k - 60):k + 120]}")
    return "pass", ""


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    exe = sys.argv[1]
    names = sys.argv[2:] or sorted(f[:-4] for f in os.listdir(TESTS) if f.endswith(".log"))
    counts = {"pass": 0, "fail": 0, "skip": 0, "expected": 0}
    for name in names:
        result, why = check(exe, name)
        if result == "fail" and name in EXPECTED:
            result, why = "expected", EXPECTED[name]
        counts[result] += 1
        if result == "fail":
            print(f"FAIL {name}: {why}")
    print(f"{counts['pass']} passed, {counts['fail']} failed, "
          f"{counts['expected']} differ as expected, {counts['skip']} skipped "
          f"(of {len(names)} open-adventure test games)")
    sys.exit(1 if counts["fail"] else 0)


if __name__ == "__main__":
    main()
