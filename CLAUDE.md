# CLAUDE.md

Context for Claude Code working in this repo.

## What this is

An audio-only interactive fiction engine in C. The player hears
narration (TTS) and speaks commands (STT) instead of reading/typing.
Initial content is a port of Colossal Cave Adventure.

Owner (Norm) is very technical, prefers C over higher-level languages
for this project specifically, wants to read and reason about the
code directly rather than have it abstracted away. Explain architecture
decisions, don't just produce code silently.

## Guiding constraints

- **Fully offline.** No cloud APIs, no paid services, no network
  dependency for gameplay. Voice processing (Piper for TTS, Vosk for
  STT) runs locally.
- **Compiled, not scripted.** C (C11). No Python/Node runtime for the
  engine itself. Rust is acceptable for a component if a library
  strongly favors it, but the core engine is C. Note: Piper's only
  actively maintained distribution is now a Python package (the old
  standalone C++ binaries are abandoned/broken on macOS), so
  `io_piper_vosk.c` forks a Python process for TTS — that's an
  external tool the engine never touches, same category as forking
  `afplay` to play the WAV, not a runtime the engine depends on. Worth
  knowing about since it's a real shift from the original plan of a
  native Piper binary; revisit if a native option resurfaces.
- **Free and unrestricted.** BSD-2-Clause license, matching
  open-adventure's own license. No paywalling, no usage restrictions,
  ever — this is a hard constraint on any contribution or dependency
  choice, not just a licensing preference.
- **Engine/content separation is load-bearing.** The engine
  (`engine.c`, `world.c`, `engine.h`, `world.h`) must not contain
  anything specific to Adventure or any other single game. Game-
  specific data goes in a content loader (see `content.c`,
  `content_adventure.c`). Game-specific *logic* that can't be
  expressed as data goes in hook functions registered with the
  engine — `ActionHook` for a verb+object+room combination (see
  `hook_unlock_grate` in `content.c`, or `hook_throw` in
  `content_hooks_adventure.c`), `SpecialHook` for a travel rule that
  branches into hand-written movement logic (`ACTION_SPECIAL` /
  `engine_register_special` in `engine.h`), or `TurnHook` for
  something that acts on a fixed per-turn cadence regardless of the
  player's verb (`engine_register_turn_hook`; the dwarves/pirate are
  the only user so far) — keep these to genuine special cases, not a
  dumping ground.
- **I/O boundary is sacred.** All player-facing output goes through
  `io_speak()`; all input comes through `io_listen()` (see `io.h`).
  Nothing in `engine.c`, `world.c`, or `content.c` should call
  printf/scanf or any audio library directly. This is what makes the
  stdio prototype (`io_stdio.c`) swappable for a real audio backend
  without touching engine or content code.

## Architecture

```
world.h / world.c        — data structures: Room, Object, Verb, Exit,
                            World + lookup helpers (find verb/object
                            by word) + the generic Exit condition
                            language (COND_FLAG/CARRY/WITH/PCT/
                            NOT_STATE) that content data is expressed in
engine.h / engine.c       — turn loop, generic verb handling (movement,
                            take/drop/look/inventory), ActionHook and
                            SpecialHook dispatch
io.h                      — io_speak() / io_listen() — the only I/O boundary
io_stdio.c                — plain stdio implementation of io.h (printf/scanf);
                            builds the `advent-text` target for fast iteration
io_piper_vosk.c           — real io_speak() via Piper (forked as a subprocess)
                            + afplay; io_listen() is still stdin until Vosk/
                            mic capture is built (see its TODO). Default build.
content.h / content.c     — small hand-written 4-room sample world
                            (kept for reference; not wired into main)
content_adventure.h/.c    — full open-adventure world data. GENERATED —
                            see tools/port_adventure.py, do not hand-edit
content_hooks_adventure.h/.c — hand-written puzzle logic for that data:
                            dwarves/pirate (TurnHook), plover passage,
                            plover transport, troll bridge (SpecialHook),
                            throwing the axe or a treasure (ActionHook).
                            Never regenerated; freely references the
                            LOC_/OBJ_/VERB_/MSG_ ids and object-state
                            names content_adventure.h exposes.
tools/port_adventure.py   — dev-time generator: adventure.yaml -> the
                            content_adventure.* pair above. Not part of
                            the build; re-run by hand if the YAML changes
third_party/open-adventure — vendored adventure.yaml + its BSD-2-Clause
                            COPYING, from https://gitlab.com/esr/open-adventure
main.c                    — wires io_init → engine_init → content load →
                            hook registration → turn loop
```

## Current state

The engine loads a full mechanical port of open-adventure's world data
(185 locations, 69 objects, all motion/action vocabulary) by default
— see README.md's "Adventure content port" section for exactly what's
ported vs. deferred. The puzzle logic identified in step 2 is now
implemented in `content_hooks_adventure.c`: dwarves and the pirate
move, attack, and rob on their own per-turn cadence (a knife hit or
the bear/bridge combo ends the game outright — no resurrection/lives,
see that file's header comment for the full list of simplifications);
the plover-alcove passage, plover-transport magic word, and troll
bridge (pay him by throwing a treasure) all work. The maze needed no
hook at all — it's plain rooms with deliberately similar descriptions,
already fully covered by the ported travel data. Not implemented:
scoring, hints, and the endgame (all previously out of scope). The
original 4-room hand-built sample world still lives in `content.c`
for reference. Builds clean with `-Wall -Wextra -std=c11`, no
warnings.

Speech OUTPUT is real as of `io_piper_vosk.c`: `./advent` speaks its
narration aloud through a locally-installed Piper (see README's Voice
plan for setup — a project-local venv + a downloaded voice model,
neither checked in). Speech INPUT isn't yet: `io_listen()` still reads
typed commands from stdin, same as `io_stdio.c` did — that's the
`advent-text` build target's whole implementation, and also what
`io_piper_vosk.c` falls back to for input until Vosk/mic capture (step
3's other half) is built.

## Open items / do not forget

- App name "Grue" is a working name only. Preliminary web research
  found no evidence it was ever a registered trademark (only "Zork"
  was, and it lapsed), but this has NOT been confirmed via a live
  USPTO TESS search (tmsearch.uspto.gov, classes 9 and 41) or an app
  store name collision check. Resolve before any public launch or
  store listing — flag to Norm if this comes up in a launch-adjacent
  task and it's still unresolved.
- The Adventure content port deliberately left out hints, scoring
  classes, turn-count thresholds, obituaries, object `sounds`/`texts`
  flavor text, and the ALLDIFFERENT/ALLALIKE/FOREST/ABOVE/FLUID/OILY
  per-room condition bits (LIT/DEEP/NOARRR/NOBACK were ported and are
  used by the dwarf/pirate hooks; the rest are grapher-only or not
  yet needed). Dual-room object placement (e.g. the grate, visible
  from both sides) was simplified to the first listed room. Revisit
  if/when hints or scoring get implemented.
- The dwarf/pirate/troll-bridge hooks (`content_hooks_adventure.c`)
  simplify death to a single permanent game-over — no resurrection,
  obituaries, or multiple lives, since none of that infrastructure
  exists yet and it's tied to the still-out-of-scope scoring system.
  The pirate's robbery also skips the tally-based "force the chest
  out before your last treasure" nudge and the pyramid/plover-room
  exception (both scoring-tied). See that file's header comment for
  the full list.

## Next steps (in rough order)

1. ~~Port open-adventure's YAML room/object/motion data into~~
   ~~`content.c`-style loader calls~~ — done via
   `tools/port_adventure.py` -> `content_adventure.c`.
2. ~~Identify and implement the handful of Adventure puzzles that~~
   ~~need real hook logic~~ — done via `content_hooks_adventure.c`:
   dwarves' movement/attacks, the pirate's robbery, the plover
   passage/transport, and the troll bridge. The maze needed nothing
   (plain data). Not done, and not part of this step: scoring/hints/
   endgame, and the death simplifications noted in "Open items" above.
3. Write `io_piper_vosk.c`: Piper subprocess for `io_speak()` (done -
   see "Current state"), native Vosk C API + microphone capture for
   `io_listen()` (not done - no recording CLI tool is available on
   the dev Mac and no Homebrew either, so this needs native CoreAudio
   AudioQueue capture written in C, not a shelled-out recorder).
   `io_piper_vosk.c` replaces `io_stdio.c` as the default Makefile
   target; `make advent-text` keeps the old stdio build around for
   fast scripted smoke tests that don't want to pay for real audio.
4. Once audio round-trip feels good locally, revisit distribution
   (web frontend on Norm's VPS vs. native builds) — deferred until
   the core loop is proven.

## Build & test

```sh
make              # builds ./advent (real Piper speech output; see README's Audio setup)
make advent-text  # builds ./advent-text (plain stdio, no audio dependency)
make clean
```

No test suite yet. Use `advent-text` for scripted smoke tests —
`advent` really synthesizes and plays each line, so a scripted run
takes real wall-clock time (audio playback is synchronous) instead of
running instantly:
```sh
printf "look\nenter\ntake lamp\ntake keys\nwest\nsouth\nsouth\ninventory\nquit\n" | ./advent-text
```

## Style notes

- C11, `-Wall -Wextra` clean, no warnings tolerated.
- Keep functions small and single-purpose; this codebase is meant to
  stay readable by hand, not just by tooling.
- Comment *why*, not *what* — especially at architectural boundaries
  (see existing comments in `io.h`, `engine.h` for the intended tone).
