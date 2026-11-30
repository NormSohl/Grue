# Grue

![Grue: Colossal Cave Adventure, as radio theater](web/icons/card.png)

An audio-only text adventure engine — dialog instead of text, speech
instead of typing. Same underlying "source file" content model as
classic interactive fiction, modern local voice I/O on top.

- Fully offline, no paid services, no cloud APIs.
- Written in C, compiled; a game's logic is Lua, embedded and
  compiled into the same binary.
- Engine and content are separate: the engine knows nothing about
  any specific game; a game is a world file (rooms, objects, verbs as
  data) and a script.
- Initial content target: a port of *Colossal Cave Adventure*, via
  Eric S. Raymond's [open-adventure](https://gitlab.com/esr/open-adventure)
  (BSD-2-Clause, used with the original authors' blessing).

## How to play

Open **https://grue.sohl.com** (made for an iPad; any recent browser
works) and press **Begin**. Allow the microphone when asked. It's best
in a darkened, quiet room, with headphones, and paper and a pencil for
a map.

**Taking turns.** The game tells you where you are and what you can
see. When it has finished you hear a short rising chime: that's your
turn - say what you want to do. While it's talking, tap the screen (or
press the headset button) to skip ahead.

**Commands** are one or two words, the way the 1970s original reads
them:

| Say | To |
|---|---|
| north, south, east, west, up, down (also northeast and so on) | move |
| enter, out, or the name of a place you've heard of ("building") | move there |
| back | return the way you came |
| take lamp, drop keys, open grate, light lamp | do something with a thing |
| look | hear where you are again, in full |
| inventory | hear what you're carrying |
| repeat | hear the last thing said again |
| help | how to play; then say **details** for the original game's own advice |
| sleep | close the microphone (a tap or headset press wakes it) |
| restart (or start over) | begin a new game, after asking |
| quit | end the game, with your score |

The screen stays dark except for a lamp: warm while the game speaks,
bright while it listens. **What can I say?** lists commands that make
sense right now - only words you've already heard, so it never gives
anything away - and tapping one does it. The menu (⋯) has the
transcript and a box for typing, the voice your tapped commands are
spoken in, and **Pocket mode**: play with the phone in a pocket over a
Bluetooth headset. There the headset button does the rest: one press
skips ahead while the game talks, repeats the last turn while it
listens, or wakes the mic; two presses skip, three repeat. The phone
has to stay unlocked - a web page can't listen while it's locked.

**Your game saves itself** every turn: close the page and you pick up
where you left off. Dying isn't the end - you'll be asked whether to
try again, and can go back to just before it happened. If you're stuck
in one place for a while, the game may offer a hint (taking it costs a
few points).

Some tips from the original: the cave's passages twist, so leaving
north doesn't mean you'll arrive from the south; there's always a way
back unless you're warned otherwise; and you'll need light.

## Making your own game

The engine knows nothing about Colossal Cave: a game is Lua, a world
file describing the place (rooms, objects, words, travel rules) and a
script saying what happens in it. Here is a whole game, in
`examples/bell.lua`:

```lua
Verb { "VERB_NORTH", words = { "north" }, motion = true }
Verb { "VERB_SOUTH", words = { "south" }, motion = true }
Verb { "VERB_RING", words = { "ring" }, reply = "Ring what?" }

Room { "LOC_HALL", long = [[You are in a long hall. There is a door to the north.]],
       short = [[You're in the hall.]] }
Room { "LOC_GARDEN", long = [[You are in a quiet garden, behind the house.]] }

Object { "OBJ_BELL", words = { "bell" }, at = LOC_HALL, immovable = true,
         desc = [[A brass bell hangs by the door.]] }

Travel { LOC_HALL, { VERB_NORTH, go = LOC_GARDEN } }
Travel { LOC_GARDEN, { VERB_SOUTH, go = LOC_HALL } }
Start(LOC_HALL)

on(VERB_RING, OBJ_BELL, function()
  say("The bell rings out, and somewhere in the garden a bird answers.")
end)

function intro()
  say("Welcome to a very small game.")
end
```

Build and play it in place of Adventure (`make clean` first: the
compiled-in scripts are rebuilt only when their own files change):

```sh
make clean && make advent-text SCRIPTS=examples/bell.lua
./advent-text
```

```
Welcome to a very small game.
You are in a long hall. There is a door to the north.
A brass bell hangs by the door.
> ring bell
The bell rings out, and somewhere in the garden a bird answers.
> north
You are in a quiet garden, behind the house.
```

A game declares every word it understands: here "look" or "quit" would
get "I don't know that word." The engine does the generic work -
parsing, moving by the travel rules, describing rooms and what's in
them, the dice, saving every turn. The script does the rest through a
small API (`script.h`): `on(verb, object, fn)` for an action, `ask()`
for a question that waits for the answer, `each_turn` / `after_move`
for things that act on their own, `special(n, fn)` for travel too odd
for a rule. The constructors and their fields are documented at the
top of each one in `script_world.c`; `content_adventure_world.lua` and
`content_adventure.lua` are the full-size example. `make web
SCRIPTS=...` builds the same game for the browser, with a speech grammar
made from its own words; its lines are spoken live, or instantly once
`tools/render_narration.py` has recorded them.

## Status

The engine now loads a full mechanical port of open-adventure's world
data (185 locations, 69 objects, all motion/action vocabulary) — see
`content_adventure_world.lua` (the world as a data file - rooms,
objects, exits; generated, see `tools/port_adventure.py`) and "Adventure content port" below for
what is and isn't covered yet.

Speech is real in both directions: `./advent` speaks its narration
aloud through Piper, and listens for your spoken commands through the
microphone via Vosk (see "Voice plan" below for setup). Either side
falls back to plain text (never silent, never stuck waiting) if its
model isn't set up.

### Adventure content port

`tools/port_adventure.py` reads `third_party/open-adventure/adventure.yaml`
(vendored from [open-adventure](https://gitlab.com/esr/open-adventure),
BSD-2-Clause) and generates `content_adventure_world.lua` (the world),
`content_adventure_names.lua` (the same ids for the scripts). Re-run it if that YAML is ever updated; its output is
checked in (in practice: don't hand-edit, regenerate instead).

The world file is plain Lua table constructors, loaded at startup by
`script_world.c` and compiled into the binary like the other scripts:

```lua
Room { "LOC_START", long = [[You are standing at the end of a road ...]],
  short = "You're in front of building.", tags = { "fluid", "above", "lit" } }
Object { "OBJ_LAMP", words = { "lamp", "lantern" }, at = LOC_BUILDING,
  states = {
    { "LAMP_DARK", desc = "There is a shiny brass lamp nearby.", change = "Your lamp is now off." },
    { "LAMP_BRIGHT", desc = "There is a lamp shining nearby.", change = "Your lamp is now on." },
  } }
Travel { LOC_START,
  { VERB_ROAD, VERB_WEST, VERB_UP, go = LOC_HILL },
  { VERB_ENTER, VERB_BUILDING, VERB_INSIDE, VERB_EAST, go = LOC_BUILDING },
}
```

A rule's condition is one of `pct = 35`, `carry = OBJ_X`, `with = OBJ_X`,
`unless = { OBJ_X, STATE }`; its action one of `go = LOC_X`,
`say = MSG_X`, `special = n` (the script's `special(n, fn)`). A rule with no verbs
fires whatever is said, and makes the room forced.

`tags` (on a Room, an Object or a rule) are words the engine stores but
doesn't interpret: Adventure's scripts give them meaning
("deep": dwarves roam here; "treasure": the pirate steals it;
"nodwarves": a rule dwarves never take). A different game uses its own.
The engine's own replies can be reworded too: `Reply { "taken", "OK." }`
(the names are in `world.c`).

Ported: room descriptions, every room condition (as tags), full
travel rules (including open-adventure's `pct`/`carry`/`with`/
`not-state` conditions and speak/goto/special actions), objects with
per-state descriptions and the `treasure` tag, and all motion/action
vocabulary (with actions' canned default replies).

The game's logic is a port of open-adventure's own C: its actions.c
(what every verb does) and the parts of its main loop that act on their
own - darkness and the pits, the lamp's batteries, the cave closing and
the endgame, scoring and ranks, the ten hints - in
`content_adventure.lua`, along with the dwarves, the pirate, the plover
passages and the troll bridge; the spoken introduction and help are
`content_adventure_intro.lua`. None of the game is C. The
engine rolls the original's dice (its LCG) in the original's order and
follows its turn structure, so the game plays exactly as the original
does: `make check` replays open-adventure's own seeded test games and
compares the output word for word.

Grue differs on purpose in a few places: lives are unlimited, and after
a death it offers to put you back just before it happened ("no" gives
the original's reincarnation at the building); from the second death on
you're told which life you're on. The reservoir's magic word is a real
word you can say. Lost in the forest, you get a hint. "help" is
Grue's own how-to-play; "details" is the original's long help.
"restart" (or "start over") begins a new game, after asking. The game saves itself every turn, so
there's no "save" or "resume".

Working app name: **Grue**. "Grue" itself doesn't appear to be a
registered trademark (only "Zork" was, and that lapsed), but this
hasn't been confirmed via a USPTO search or an app store name check -
to be done before any App Store listing.

## Voice plan

- **TTS**: [Piper](https://github.com/OHF-Voice/piper1-gpl), UK
  English voice (`en_GB-alan-medium`). Piper's only actively
  maintained distribution is a Python package now — the old
  standalone C++ binary releases are abandoned and broken on macOS —
  so `io_speak()` shells out to a `piper` installed in a project-local
  venv, not a native binary. The engine itself still never touches
  Python; this is an external tool `io_piper_vosk.c` forks, same as
  it forks `afplay` to play the resulting WAV.
- **STT**: [Vosk](https://alphacephei.com/vosk/) (Apache-2.0), native
  C API - this one really is what the plan called for: `io_listen()`
  links directly against `libvosk.dylib`, no subprocess. Microphone
  capture is native CoreAudio (`AudioQueue`) in `io_piper_vosk.c`,
  written by hand since there's no recording CLI tool available (and
  no Homebrew) on the dev Mac.
- Both swap in behind the `io_speak()` / `io_listen()` boundary in
  `io.h` — nothing in the engine or content talks to stdio, a
  subprocess, or CoreAudio directly by design, so `io_stdio.c` could
  be replaced by `io_piper_vosk.c` (now the default) without touching
  engine or content code.

### Audio setup

```sh
# Piper (TTS): a project-local venv, since the only actively
# maintained distribution is a Python package (see below).
python3 -m venv .venv
.venv/bin/pip install piper-tts

mkdir -p voices
curl -L -o voices/en_GB-alan-medium.onnx \
  https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_GB/alan/medium/en_GB-alan-medium.onnx
curl -L -o voices/en_GB-alan-medium.onnx.json \
  https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_GB/alan/medium/en_GB-alan-medium.onnx.json

# Vosk (STT): a native macOS dylib + header, fetched straight from
# GitHub releases (no Homebrew needed). Its recorded install name is
# a bare "libvosk.dylib" with no path, so it needs retagging to
# @rpath before the linker's -rpath flag (already in the Makefile)
# can find it at runtime.
mkdir -p third_party/vosk
curl -L -o /tmp/vosk-osx.zip \
  https://github.com/alphacep/vosk-api/releases/download/v0.3.42/vosk-osx-0.3.42.zip
unzip -j /tmp/vosk-osx.zip -d third_party/vosk
install_name_tool -id @rpath/libvosk.dylib third_party/vosk/libvosk.dylib

mkdir -p models
curl -L -o /tmp/vosk-model.zip \
  https://alphacephei.com/vosk/models/vosk-model-small-en-us-0.15.zip
unzip -q /tmp/vosk-model.zip -d models
```

None of this is checked in (see `.gitignore`) — a venv, a ~60MB voice
model, a platform-specific native library, and a ~68MB STT model
don't belong in git. `io_piper_vosk.c` looks for them at
`.venv/bin/piper`, `voices/en_GB-alan-medium.onnx`, and
`models/vosk-model-small-en-us-0.15` relative to the working directory
by default; override with `PIPER_BIN`, `PIPER_VOICE_MODEL`, and
`VOSK_MODEL_PATH` for any other layout. If Piper isn't found or fails,
`io_speak()` falls back to printing the line; if the Vosk model isn't
found, `io_listen()` falls back to reading stdin — neither side ever
goes silent or gets the player stuck.

The first time `./advent` actually opens the microphone, macOS will
prompt for mic access (tied to whatever terminal app is running it,
under System Settings → Privacy & Security → Microphone) — grant it,
or `io_listen()` will just hear silence and fall through to "I didn't
catch that."

### Debug output and volume

There's no real configuration story yet (a generalized one is future
work — see CLAUDE.md), so two debug aids are just always on for now:
a live mic level meter while listening, and a `[heard: "..."]` line
showing exactly what Vosk recognized each turn — the fastest way to
tell "is my mic even picking anything up" from "it's picking things
up but mishearing me." Playback volume is a `GRUE_VOLUME` environment
variable (default `1.0`, passed straight to `afplay -v`).

## Build

```sh
make            # ./advent   - real speech output via Piper (see Audio setup)
make advent-text # ./advent-text - plain stdio, no audio dependency, for fast iteration
```

Try: `look`, `enter`, `take lamp`, `take keys`, `west`, `south`,
`south`, `inventory`, `quit`.

## Web build

The same C engine compiled to WebAssembly, with speech generated live
in the browser by Kokoro-82M (voice `bm_george`). Everything is served
from one origin: no CDN, no Hugging Face, no network needed once
loaded.

```sh
# once: Emscripten (https://emscripten.org/docs/getting_started/), then
(cd web && npm install --ignore-scripts && npm run bundle)
tools/fetch_kokoro_model.sh          # ~160MB, pinned revision
tools/fetch_vosk_model.sh            # ~40MB, pinned checksum

make web                             # -> build/web (static site)
tools/serve_web.py                   # http://localhost:8000/
```

How it fits together:

- `io_web.c` implements `io.h` by awaiting JavaScript promises.
  Emscripten's Asyncify suspends the C stack while a line plays or the
  player types, so `engine.c` keeps its blocking turn loop unchanged.
- `web/app.js` owns playback (Web Audio) and input. Each line is split
  into sentences: the first plays while later ones are generated.
  Typing a command while the game talks silences the rest of that turn.
- `web/tts-worker.js` runs Kokoro in a Web Worker. It uses a bundle of
  kokoro-js + transformers.js built from source (`npm run bundle`) so
  the ONNX runtime's thread count and local-only model loading can be
  set.
- The server must send `Cross-Origin-Opener-Policy: same-origin` and
  `Cross-Origin-Embedder-Policy: require-corp`, or the ONNX runtime
  falls back to one thread (about 3x slower). `tools/serve_web.py`
  does; the production server needs the same.

Live synthesis, measured: median ~1.6 s from a command to the first
sound in headless Chromium on a 4-core cloud VM, ~2 s on an iPad. The
fp16 model is the default because the runtime is slow at int8 math: q8
was 2.5x slower.

**Pre-rendered narration** sits in front of live synthesis. Every line
the game can speak is rendered once, offline, in the same voice
(`tools/render_narration.py --out web/narration`) and served as
`narration/<key>.mp3`, keyed by the FNV-1a 64 hash of the exact string
`io_speak()` receives. A line with a clip plays as soon as it downloads
(median ~15 ms locally), and the game starts talking before the speech
model has even loaded; anything without a clip is synthesized live.
CI keeps the clips in its cache and renders only new lines.

**Voice commands** use Vosk compiled to wasm (`vosk-browser`, the same
recognizer as the Mac build, Apache-2.0) with `vosk-model-small-en-us`
(~40MB, `tools/fetch_vosk_model.sh`), restricted to the game's own
vocabulary by `speech/grammar.json` from `tools/make_grammar.py`. The
restriction is what makes single-word commands work at all: open
dictation hears "enter" as "m too". Words outside the grammar come back
as `[unk]` and are dropped; `web/speech-aliases.json` maps spoken
stand-ins for Adventure's non-English words back ("zazi" -> xyzzy,
"plug" -> plugh, "northeast" -> ne), plus whole-utterance aliases (a
bare "lock" is a misheard "look") and fillers dropped before the engine
sees them ("look around", "north please"). The mic opens only after the game
stops talking, with a rising chime as the "your turn" cue.
`tools/test_speech.py` checks recognition without a microphone by
speaking commands with the TTS voices: 30-34 of 35 with the grammar.

**The screen is dark.** A single lamp shows whose turn it is: warm and
breathing while the game speaks, bright with a ring while it listens.
"What can I say?" lists commands that make sense right now, built from
`io_suggest()` (the engine offers everything possible: objects here,
things carried, one entry per reachable place) and filtered by one
rule: never show a word the game hasn't spoken to the player. The lamp
appears once it has been described; xyzzy only after it's been read out,
and only where it works. Tapping a suggestion issues it. The transcript
and a command box ("Show dialog"), the latency readout, voice and mic
are under the menu; the dialog turns itself on if there's no mic.
**The player's voice.** A command the player taps or types (rather than
says) is spoken aloud in a voice they choose from the menu - "Take
lamp." then the narrator's "Taken." - so the game stays a two-voice
radio play without the microphone. Six Kokoro voices that contrast with
the narrator (`web/player-voices.json`), or Silent. Every command the
list can show is pre-rendered in each voice (CI, like the narration);
anything else typed is synthesized live. Spoken commands aren't echoed.

**Pocket mode** is for playing over a Bluetooth headset with the phone
in a pocket ("Begin in pocket mode", or the menu). The screen stays
dark and awake (Screen Wake Lock), touches are ignored (hold ~1.5 s to
leave), and the headset's button works through the Media Session API
(a silent looping `<audio>` element makes iOS route it to the page):
one press skips ahead while the game talks, repeats the last turn while
it listens, or wakes it; double press skips, triple press repeats.
After the mic closes, speech waits ~0.45 s so the headset's switch back
from its call profile doesn't swallow the first word. A web page can't
listen while the phone is locked - that needs the native app sketched
in CLAUDE.md.

Anywhere, not just in pocket mode: say **repeat** to hear the last turn
again and **sleep** to close the mic; after 30 s of silence the mic
closes by itself with a falling chime (a headset press or a tap wakes
it), so a pocket's rustling doesn't turn into commands.

"Lamp only" hides everything but the glow; press and hold anywhere
(~1 s) to bring the controls back, since a plain tap means "skip
ahead". Settings are remembered on the device.

Page URL options, for testing on a device without a rebuild:
`?bank=0` (live synthesis only), `?threads=N`, `?device=webgpu`
(falls back to wasm, with a note on screen, if the browser can't run
the fp16 model on its GPU), `?log=1` (show the dialog), `?lamp=1` (lamp only), `?mic=0` (typing only) and `?mic=hold`
(keep the mic open between turns instead of releasing it).

## Feedback

Questions, bug reports and ideas: **[feedback@sohl.com](mailto:feedback@sohl.com?subject=Feedback%3A%20Grue)**, or open an issue here.

## License

BSD 2-Clause. See `LICENSE`. Free for anyone to use, modify, and
redistribute, with no restrictions — that's the intent, not just
the license default.

Third-party pieces, none of them vendored in this repo:

- Vosk (linked by the Mac build) and Kokoro-82M's weights, kokoro-js,
  transformers.js (the web build) are Apache-2.0; ONNX Runtime Web is
  MIT.
- **Copyleft:** the web build's speech bundle includes eSpeak NG
  (GPL-3.0-or-later), compiled into the `phonemizer` package that
  kokoro-js uses to turn words into phonemes. The package metadata says
  Apache-2.0, but the code inside it is GPL. Piper, forked by the Mac
  build, is GPL-3.0 as well (`piper1-gpl`). Neither restricts
  anyone's use of the game, and Grue's own code stays BSD, but a
  published web build has to offer the eSpeak NG source. Swapping in a
  dictionary-based phonemizer would remove it; not done yet.
