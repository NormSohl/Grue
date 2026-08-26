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
  strongly favors it, but the core engine is C.
- **Free and unrestricted.** BSD-2-Clause license, matching
  open-adventure's own license. No paywalling, no usage restrictions,
  ever — this is a hard constraint on any contribution or dependency
  choice, not just a licensing preference.
- **Engine/content separation is load-bearing.** The engine
  (`engine.c`, `world.c`, `engine.h`, `world.h`) must not contain
  anything specific to Adventure or any other single game. Game-
  specific data goes in a content loader (see `content.c`). Game-
  specific *logic* that can't be expressed as data goes in hook
  functions registered with the engine (see `hook_unlock_grate` in
  `content.c` for the pattern) — keep these to genuine special cases,
  not a dumping ground.
- **I/O boundary is sacred.** All player-facing output goes through
  `io_speak()`; all input comes through `io_listen()` (see `io.h`).
  Nothing in `engine.c`, `world.c`, or `content.c` should call
  printf/scanf or any audio library directly. This is what makes the
  stdio prototype (`io_stdio.c`) swappable for a real audio backend
  without touching engine or content code.

## Architecture

```
world.h / world.c    — data structures: Room, Object, Verb, Exit, World
                        + lookup helpers (find verb/object by word)
engine.h / engine.c   — turn loop, generic verb handling (movement,
                        take/drop/look/inventory), hook dispatch
io.h                  — io_speak() / io_listen() — the only I/O boundary
io_stdio.c            — current stub implementation of io.h (printf/scanf)
content.h / content.c — builds a specific game's world from data;
                        currently a small hand-written sample world
main.c                — wires io_init → engine_init → content load →
                        turn loop
```

## Current state

Proof-of-concept. Sample content is a 4-room hand-built world (forest
clearing → stream → cave mouth → dark cave) with one puzzle (locked
grate, needs a key) implemented as a hook. Builds clean with
`-Wall -Wextra -std=c11`, no warnings.

## Open items / do not forget

- App name "Grue" is a working name only. Preliminary web research
  found no evidence it was ever a registered trademark (only "Zork"
  was, and it lapsed), but this has NOT been confirmed via a live
  USPTO TESS search (tmsearch.uspto.gov, classes 9 and 41) or an app
  store name collision check. Resolve before any public launch or
  store listing — flag to Norm if this comes up in a launch-adjacent
  task and it's still unresolved.

## Next steps (in rough order)

1. Port open-adventure's YAML room/object/motion data into
   `content.c`-style loader calls (mechanical translation, not a
   rewrite — see their repo for the source data).
2. Identify and implement the handful of Adventure puzzles that need
   real hook logic (dwarves' random attacks, the maze, plugh/xyzzy
   teleport, the pirate) — keep hooks minimal and scoped.
3. Write `io_piper_vosk.c`: Piper subprocess or linked call for
   `io_speak()`, native Vosk C API for `io_listen()`. This replaces
   `io_stdio.c` in the Makefile; no other files should need changes.
4. Once audio round-trip feels good locally, revisit distribution
   (web frontend on Norm's VPS vs. native builds) — deferred until
   the core loop is proven.

## Build & test

```sh
make          # builds ./advent
./advent      # play via stdio (temporary, pre-audio)
make clean
```

No test suite yet. Smoke-test via scripted stdin, e.g.:
```sh
printf "look\ntake lamp\nnorth\nnorth\ntake key\nunlock grate\nnorth\nquit\n" | ./advent
```

## Style notes

- C11, `-Wall -Wextra` clean, no warnings tolerated.
- Keep functions small and single-purpose; this codebase is meant to
  stay readable by hand, not just by tooling.
- Comment *why*, not *what* — especially at architectural boundaries
  (see existing comments in `io.h`, `engine.h` for the intended tone).
