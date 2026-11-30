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

- **Playable with the phone in a pocket.** A goal from Norm: the whole
  game should work over a Bluetooth headset with the phone stowed - so
  every control must be reachable by voice or the headset's button,
  never only by the screen. The web build's "pocket mode" gets as close
  as a web page can (screen kept awake and touch-locked, headset button
  via Media Session, spoken "repeat"/"sleep"). It can't go further: iOS
  suspends a page's microphone when the phone locks. True locked-phone
  play needs a native iOS app - the same C engine and narration clips,
  a native io layer (AVAudioSession playAndRecord + Bluetooth, Vosk's
  native library), a thin Swift shell - deliberately deferred until the
  web version has been lived with; it means Xcode builds, an Apple
  developer account and App Store/TestFlight, and settling the "Grue"
  name first.
- **Fully offline.** No cloud APIs, no paid services, no network
  dependency for gameplay. Voice processing (Piper for TTS, Vosk for
  STT) runs locally.
- **Compiled, not scripted - except content actions, in Lua.** C (C11).
  No Python/Node runtime for the engine itself. Since 2026-11-29 (Norm's
  call) puzzle actions are written in Lua 5.4, embedded: Lua is plain C
  (vendored in third_party/lua, MIT, compiled with the same flags, no
  warnings), the engine side is `script.c`, and the scripts are compiled
  into the binary as strings, so every target (native, web, a future
  iOS app) is still one self-contained program. Rust is acceptable for a component if a library
  strongly favors it, but the core engine is C. Note: Piper's only
  actively maintained distribution is now a Python package (the old
  standalone C++ binaries are abandoned/broken on macOS), so
  `io_piper_vosk.c` forks a Python process for TTS — that's an
  external tool the engine never touches, same category as forking
  `afplay` to play the WAV, not a runtime the engine depends on. Worth
  knowing about since it's a real shift from the original plan of a
  native Piper binary; revisit if a native option resurfaces. Vosk,
  by contrast, really is what the plan called for: a native C library
  linked directly into `io_piper_vosk.c`, no subprocess.
- **Free and unrestricted.** BSD-2-Clause license, matching
  open-adventure's own license. No paywalling, no usage restrictions,
  ever — this is a hard constraint on any contribution or dependency
  choice, not just a licensing preference.
- **Engine/content separation is load-bearing.** The engine
  (`engine.c`, `world.c`, `engine.h`, `world.h`) must not contain
  anything specific to Adventure or any other single game. Game-
  specific data goes in a world file (`content_adventure_world.lua`,
  Lua table constructors read by the game-agnostic `script_world.c`).
  Game-specific *logic*
  that can't be expressed as data goes in the game's Lua script
  (`content_adventure.lua`, over the API in `script.h`): `on(verb, obj,
  fn)` for an action, `special(n, fn)` for a travel rule written
  `special = n`, `each_turn`/`after_move`/`before_prompt` for something
  that acts on its own. Since 2026-11-30 games are Lua only: there is
  no C content and no way to register C game code. The engine's hooks
  (`engine.h`) are single slots that only `script.c` installs, and
  main.c only calls the script's `new_game`, `intro` and
  `welcome_back`. Something a script can't yet do is a new, generic
  script API in `script.c`, not C game code.
- **I/O boundary is sacred.** All player-facing output goes through
  `io_speak()`; all input comes through `io_listen()` (see `io.h`).
  `io_suggest()` is the one addition: once per turn the engine hands
  the front end every command possible right now, with no notion of
  spoilers; the web build shows only words the player has already
  heard spoken. Keep the engine side spoiler-agnostic.
  Nothing in `engine.c`, `world.c`, or `script.c` should call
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
                            take/drop/look/inventory), and the hook slots
                            script.c fills (special rules, turn/move/prompt,
                            describe, move, no-exit, reword, object text)
io.h                      — io_speak() / io_listen() — the only I/O boundary;
                            plus optional io_suggest() (engine offers every
                            command possible this turn; front ends that
                            show a list decide what's revealed, the rest
                            no-op)
io_stdio.c                — plain stdio implementation of io.h (printf/scanf);
                            builds the `advent-text` target for fast iteration
io_piper_vosk.c           — real io_speak() via Piper (forked as a subprocess)
                            + afplay; real io_listen() via native CoreAudio
                            (AudioQueue) mic capture streamed straight into
                            Vosk's C API (linked, not forked). Default build.
io_web.c                  — browser io.h (Emscripten + Asyncify): io_speak()/
                            io_listen() await JS promises from web/app.js,
                            so the engine's blocking loop runs unchanged.
                            Built by `make web` -> build/web
web/                      — browser front end: app.js (playback, input),
                            tts-worker.js (Kokoro-82M bm_george, live, in a
                            Worker), src/tts-lib.js (bundle entry; vendor/
                            and models/ are generated/fetched, gitignored)
content_adventure_intro.lua — spoken welcome, credits (Crowther, Woods,
                            Raymond's open-adventure), Norm's dedication,
                            the chime and "say help" (intro(),
                            welcome_back()). "help" is the how-to-play and
                            offers "details": the original game's long help,
                            whole (since 2026-11-30, Norm's call: the
                            intro and help were getting wordy)
content_adventure_world.lua — the world as data (since 2026-11-29): every
                            Verb, Room, Object (+ states), Message and Travel
                            rule, as Lua table constructors. GENERATED from
                            adventure.yaml by tools/port_adventure.py; the
                            format is what a hand-written game would use
tools/port_adventure.py   — dev-time generator: adventure.yaml -> the
                            world file and content_adventure_names.lua. Not part of the
                            build; re-run by hand if the YAML changes
tools/dump_speech.c, render_narration.py — pre-rendered clip bank
                            (every line io_speak() can say, keyed by FNV-1a
                            64 of the exact string; web/app.js hashes the
                            same way). Plays instead of live synthesis when
                            a clip exists; CI renders only new lines. Also
                            every tappable command in each player voice
                            (web/player-voices.json; dump_speech --commands)
tools/fetch_kokoro_model.sh, fetch_vosk_model.sh, serve_web.py — fetch
                            the pinned TTS / speech-recognition models;
                            serve build/web with the COOP/COEP headers
tools/render_art.js       — the icons and share card (web/icons/, committed):
                            the screen's own lamp, the same CSS gradient,
                            rendered in Chromium; re-run if the lamp changes
tools/make_grammar.py     — Vosk grammar for the web build: the parser's
                            words (dump_speech --vocab, whole words) that
                            the model can hear, + web/speech-aliases.json
tools/test_speech.py      — recognition check without a mic (TTS voices
                            speak commands into the same Vosk model)
third_party/open-adventure — vendored adventure.yaml, its BSD-2-Clause
                            COPYING, and tests/ (its seeded test games: .log
                            commands, .chk expected output), from
                            https://gitlab.com/esr/open-adventure
tools/check_adventure.py  — `make check`: replays those test games in
                            advent-text and compares word for word,
                            allowing only Grue's documented differences
third_party/vosk          — fetched (NOT vendored/committed - see .gitignore),
                            libvosk.dylib + vosk_api.h; see README's Audio setup
script.h / script.c       — engine side of Lua scripting (game-agnostic): the
                            world API scripts get (say/ask, here/carrying,
                            state/set_state, move/travel, on(verb, obj, fn), special(n, fn),
                            the dice, tags; hooks: each_turn, after_move,
                            before_prompt, on_describe, on_move, on_no_exit,
                            on_reword, on_object_text), coroutine-based ask()
                            for two-turn exchanges,
                            only safe Lua libs (no io/os/package/debug);
                            undefined ALL_CAPS names are errors (typos)
script_world.h / .c       — the world-definition constructors (Verb, Room,
                            Object, Message, Travel, Start), game-agnostic,
                            over world.c's world_add_*(); errors give
                            file:line, and a load failure stops the game
                            (and the web build, via dump_speech)
content_adventure.lua     — Adventure's game logic in Lua: a port of
                            open-adventure's actions.c (every verb) and its
                            main loop: the dwarves and pirate (dwarfmove,
                            spotted_by_pirate - they walk the map with
                            exits()), the plover passages and troll bridge
                            (special()), darkness, lamp, closing, endgame,
                            scoring, hints; plus Grue's own death question,
                            "back" policy and forest hint
content_adventure_names.lua — GENERATED with the world file by
                            port_adventure.py: the same LOC_/OBJ_/VERB_/MSG_
                            ids and state labels for Lua, + the reading
                            texts, sounds, hints, score classes as tables
tools/embed_scripts.py    — compiles the .lua files into build/content_scripts.c
third_party/lua           — vendored Lua 5.4.7 core + safe libs (MIT)
main.c                    — wires io_init → engine_init → script_init (loads
                            names, world, actions, intro) → the script's
                            new_game → restore (welcome_back) or intro →
                            turn loop; a script's restart() goes round
                            again from engine_init (a fresh Lua, a new
                            world); knows nothing else of the game
```

## Current state

The whole of Colossal Cave Adventure (open-adventure's 430-point
version) is playable start to finish, and **plays identically to the
original**: `make check` replays open-adventure's own ~100 seeded test
games (vendored in third_party/open-adventure/tests) and compares
Grue's output word for word - 87 pass, the rest differ only in
documented, deliberate ways (tools/check_adventure.py lists them) or
save/resume by file, which Grue doesn't have. Its 430-point winning
game ends "World Champion Adventurers" here too.

Where things live: the world (rooms, objects, exits, vocabulary,
messages, hints, scores) is data in content_adventure_world.lua; the
game's logic is a port of open-adventure's actions.c and main loop in
content_adventure.lua - every verb, darkness and the pits, the lamp's
batteries, the cave closing and the endgame (the repository, "blast"),
scoring and ranks, the ten hints, fee fie foe foo, the reservoir, the
rug, the urn and its gems, the bear and its chain, the clam and oyster,
the vase, the vending machine, reading and listening, and the dwarves
and the pirate, the plover passages and the troll bridge (special
travel rules, `special(n, fn)`); the intro and "help" are
content_adventure_intro.lua. None of the game is C: the binary is the
engine plus the embedded scripts. Every character is scriptable: an Object
with states, verb handlers, and after_move() for one that acts on its
own; exits(room) lets a script walk the map, as the dwarves do. Fidelity needs the same dice: the engine
uses open-adventure's LCG (engine_random, saved with the game), and
everything random goes through it in the original's order; "seed N"
sets it.

The engine follows the original's turn structure: per command, the
turn hooks (lamp, closing); then the command; if it was a move (any way
of moving, even into a wall, or an action that says so - engine_moved),
the move hooks (dwarves, death, pits) and then the room described -
long the first time and every fifth visit, objects most recently put
down first - and forced rooms passed through; before each prompt, the
prompt hook (hints). Parsing is the original's: two words, articles
skipped, whole words (FULL_WORDS in port_adventure.py writes out the
five-letter stubs) or a unique 3+-letter abbreviation for typing; a
way of moving ignores its second word; another verb whose second word
is a verb means the second ("say xyzzy", "take north"); "Get what?" is
answered by the next word; "lamp" alone asks what to do with it.

Deliberate differences from the original: unlimited lives (with
"Shall I put you back where you were, just before it happened?" after
a death, and "You are now on your third life."); a speakable reservoir
word; the forest hint; "help" is Grue's how-to-play, the original's
help is "details"; "restart" (or "start over") asks, then starts a new
game from the intro - the original's "restart" meant "resume";
no tip about typing "w"; the game saves itself every turn instead of
"save"/"resume". Builds clean with `-Wall -Wextra -std=c11`.

Speech is real in both directions as of `io_piper_vosk.c`: `./advent`
speaks its narration aloud through Piper, and listens for spoken
commands through the microphone via native CoreAudio capture streamed
into Vosk's C recognizer (see README's Audio setup for what needs
fetching — a Piper venv + voice model, a Vosk dylib + model, none
checked in). Each side falls back independently and silently to plain
text if its own model/tool isn't set up (`listen_stdin()` /
`printf("%s\n", text)`), so the game degrades gracefully rather than
hanging or crashing when audio deps are missing — that's also the
entirety of the `advent-text` build target's implementation. Verified
structurally (build links and loads correctly, the capture loop runs
for its full timeout and produces a result without crashing) but not
yet verified for actual speech-recognition accuracy with a live human
voice — that needs an interactive terminal session to grant the
macOS microphone permission prompt, which this environment doesn't
have. Try it and see how the accuracy/latency feels.

## Open items / do not forget

- App name "Grue": Norm's call (2026-11-30) - the game is open source
  and the name comes from the game, so no trademark worry until he
  decides to put it on the App Store; check then (USPTO, classes 9 and
  41, and an App Store name search). Don't raise it before that.
- Hints are the original's ten ("Are you trying to get into the
  cave?"), offered before the prompt after enough turns in their rooms;
  taking one costs points. They're probably the most useful thing for
  someone playing by ear - worth seeing whether they come often enough.
- Death (since 2026-11-30, Norm's call): unlimited lives. The script's
  `die()` (content_adventure.lua) runs on a knife hit, the
  bear on the bridge, a pit in the dark, or arriving in LOC_NOWHERE (where the falls'
  travel rules lead - previously a silent void you could never leave).
  It asks the original's obituary question (ask(), so a reload while
  it's pending returns you to before the fatal move); "no" ends the
  game. "Yes" then asks "Shall I put you back where you were, just
  before it happened?": yes rewinds to the turn's autosave
  (engine_rewind, kept in memory; the death count survives it, and the
  dice keep rolling so a retry isn't bound to repeat); no is the
  original's reincarnation - the building, lamp off at the end of the
  road, the rest dropped where you died. While the cave is closing
  only going back is offered. From the second death on: "You are now
  on your third life." World.flags are all the script's (content_adventure.
  lua lists them; the dwarves are 64-81).
- Tags and replies (since 2026-11-30): the engine has no Adventure
  fields left. Rooms, objects and travel rules carry `Tags` - named
  bits the world file declares (`tags = { "deep", "noback" }`) and the
  engine only stores; scripts ask room_has()/object_has(). Every
  open-adventure room condition is a tag (lit, deep, noarrr, noback,
  forest, fluid, oily, above, allalike, alldifferent), plus "treasure"
  on objects and "nodwarves" on rules. The engine's own lines
  ("Taken.", "I don't know that word.") are World.replies, defaults in
  world.c, reworded by `Reply { "taken", "OK." }` in a world file.
- "back" (since 2026-11-30): the engine keeps the original's oldloc and
  oldlc2 (World.previous_room/previous_room2, saved, shifted on every
  way of moving) and engine_go_back() finds the exit back as the
  original does; the script's
  on(VERB_BACK) decides policy - open-adventure's NOBACK rooms (the
  forest, the mazes) refuse with MSG_TWIST_TURN, as the original did.
  The forest (22 identical rooms, one-way paths) also gets a hint
  after 4 turns lost in it ("heading east usually gets you out" -
  true from 17 of 22 rooms), via the script's after_move(); delete that
  block in content_adventure.lua for the original's forest. Flag 27
  belongs to the script.
- Mic capture (`io_piper_vosk.c`) has a few known simplifications:
  JSON parsing is a hand-rolled `strstr` for the `"text"` field rather
  than a real parser (safe because recognized speech never contains
  quotes/backslashes, not safe as a general JSON reader); and the
  first launch needs the player to grant microphone access via the
  macOS permission prompt (tied to whatever terminal app is running
  `advent`) or `io_listen()` will just hear silence. Speak and listen
  never run concurrently (each blocks fully before the next starts -
  see io.h's boundary), and there's a 300ms `LISTEN_COOLDOWN_US` pause
  after speaking before the mic opens, so the game doesn't hear the
  tail of its own last word. That cooldown doesn't help against real
  room echo off speakers, though - headphones sidestep the whole
  feedback question if it ever becomes a problem in practice.
- Listening (`listen_vosk()`/`capture_once()` in `io_piper_vosk.c`)
  caps each attempt at `MAX_LISTEN_SECONDS` (15s); any keypress during
  that window resets the countdown ("still here, give me a moment")
  rather than requiring speech to do that. On an actual timeout, it
  speaks "Zzz... I've stopped listening." (mic's already closed by
  then, so this can't feed back into what it just heard) and gives
  one more `MAX_LISTEN_SECONDS` window for a keypress to wake it back
  up into a fresh capture attempt before finally giving up and
  returning empty-handed to the engine (which says "I didn't catch
  that."). This required getting `key_pressed()` right for
  non-interactive stdin (e.g. `/dev/null`): `select()` reports a
  closed input as permanently readable, so the read's return value
  has to be checked (0 = EOF, not a keypress) or this would misfire
  as an eternal keypress and jam the timeout open forever - verified
  with a small standalone harness before trusting it in the real
  build, since this exact class of bug is easy to introduce silently.

## Next steps (in rough order)

1. ~~Port open-adventure's YAML room/object/motion data into~~
   ~~`content.c`-style loader calls~~ — done via
   `tools/port_adventure.py` -> `content_adventure.c` (since
   2026-11-29, `content_adventure_world.lua`: the world is a data
   file; regression-checked byte-identical in everything it says).
2. ~~Identify and implement the handful of Adventure puzzles that~~
   ~~need real hook logic~~ — done, and since 2026-11-30 the whole game:
   every puzzle, darkness, the lamp, hints, scoring and the endgame,
   checked against the original's own test games (`make check`).
3. ~~Write `io_piper_vosk.c`~~ — done: Piper subprocess for
   `io_speak()`, native Vosk C API + hand-written CoreAudio AudioQueue
   mic capture for `io_listen()` (no recording CLI tool or Homebrew
   was available on the dev Mac, so capture couldn't just shell out
   to one). `io_piper_vosk.c` replaces `io_stdio.c` as the default
   Makefile target; `make advent-text` keeps the old stdio build
   around for fast scripted smoke tests that don't want to pay for
   real audio. Structurally verified (builds, links, runs its full
   capture/timeout cycle without crashing); recognition accuracy with
   a real voice still needs an interactive session to try - see
   "Current state".
4. Distribution: decided on a web app, iPad-first, hosted on Norm's
   VPS (its existing CI -> GHCR -> pull pipeline). In progress:
   `make web` builds the engine to WASM with live speech output
   (Kokoro bm_george, chosen by audition) - typed input for now. Live
   synthesis is the general path; a self-filling on-device cache,
   prefetching adjacent rooms while the player thinks, and the
   optional pre-rendered bank (tools/render_narration.py) layer on top
   once latency is measured on a real iPad. Deployed at
   https://grue.sohl.com (sohl-server scripts/08-grue.sh). iPad live
   synthesis measured at ~2 s to first sound, so the pre-rendered bank
   is now wired in front of it. Voice input: Vosk in wasm with a
   grammar of the game's vocabulary, chime-then-listen turn-taking,
   tested end to end in Chromium with a fake mic fed TTS audio; not yet
   on a real iPad or a real voice. Still to do: iPad verification of the
   mic path (iOS audio routing while the mic is open is the known
   risk - see `?mic=hold`), the self-filling on-device cache +
   adjacent-room prefetch for lines not in the bank.
5. A minimal configuration interface, if/when the engine needs to
   generalize beyond this one hard-coded content module for other
   authors to script their own games against it. Explicitly deferred
   by Norm - not started, no design yet. Until it exists, the debug
   mic meter / recognized-text echo in `io_piper_vosk.c` and the
   `GRUE_VOLUME` env var are the only "configuration" this project
   has; don't build more knobs than that without this step happening
   first.

## Build & test

```sh
make              # builds ./advent (real Piper speech output; see README's Audio setup)
make advent-text  # builds ./advent-text (plain stdio, no audio dependency)
make web          # builds build/web (WASM + browser speech; see README's Web build)
make clean
```

The web build is tested by driving build/web in headless Chromium
with Playwright (served by `tools/serve_web.py`): click Begin, type
commands, read the transcript and the first-sound latency readout.


`make check` is the test suite: open-adventure's seeded test games,
replayed and compared word for word (tools/check_adventure.py; a few
seconds). A change that alters what the game says or rolls shows up
there. Use `advent-text` for ad-hoc scripted runs too (its output
starts with the spoken intro, then the first room; "seed N" makes the
dice repeatable) —
`advent` really synthesizes and plays each line (real wall-clock time,
audio playback is synchronous) and, once a Vosk model is present,
listens to the *microphone* rather than stdin, so piping commands
into it the old way no longer works at all:
```sh
printf "look\nenter\ntake lamp\ntake keys\nwest\nsouth\nsouth\ninventory\nquit\n" | ./advent-text
```

## Style notes

- C11, `-Wall -Wextra` clean, no warnings tolerated.
- Keep functions small and single-purpose; this codebase is meant to
  stay readable by hand, not just by tooling.
- Comment *why*, not *what* — especially at architectural boundaries
  (see existing comments in `io.h`, `engine.h` for the intended tone).
