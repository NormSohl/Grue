# audio-adventure

An audio-only text adventure engine — dialog instead of text, speech
instead of typing. Same underlying "source file" content model as
classic interactive fiction, modern local voice I/O on top.

- Fully offline, no paid services, no cloud APIs.
- Written in C, compiled, no runtime interpreter.
- Engine and content are separate: the engine knows nothing about
  any specific game, `content.c` builds one game's rooms/objects/
  verbs from data.
- Initial content target: a port of *Colossal Cave Adventure*, via
  Eric S. Raymond's [open-adventure](https://gitlab.com/esr/open-adventure)
  (BSD-2-Clause, used with the original authors' blessing).

## Status

The engine now loads a full mechanical port of open-adventure's world
data (185 locations, 69 objects, all motion/action vocabulary) — see
`content_adventure.c` (generated; don't hand-edit, see
`tools/port_adventure.py`) and "Adventure content port" below for
what is and isn't covered yet. The original 4-room hand-written
sample world is still in `content.c` for reference but isn't wired
into `main` by default.

Speech output is real: `./advent` speaks its narration aloud through
Piper (see "Voice plan" below for setup). Speech input isn't yet —
`io_listen()` still reads typed commands from stdin while the Vosk/
microphone side gets built; see `io_piper_vosk.c`'s TODO.

### Adventure content port

`tools/port_adventure.py` reads `third_party/open-adventure/adventure.yaml`
(vendored from [open-adventure](https://gitlab.com/esr/open-adventure),
BSD-2-Clause) and generates `content_adventure.c`/`.h`. Re-run it if
that YAML is ever updated; its output is checked in and read/edited
like any other source file otherwise (in practice: don't hand-edit,
regenerate instead).

Ported: room descriptions, the LIT/DEEP/NOARRR/NOBACK flags, full
travel rules (including open-adventure's `pct`/`carry`/`with`/
`not-state` conditions and speak/goto/special actions), objects with
per-state descriptions and the `treasure` flag, and all motion/action
vocabulary (with actions' canned default replies).

The puzzle logic that needs real code lives in
`content_hooks_adventure.c` (hand-written, not generated): the
dwarves' and pirate's per-turn movement/attacks/robbery, the
plover-alcove passage, the plover-transport magic word, and the troll
bridge. The maze needed no hook at all - it's ordinary rooms with
deliberately similar descriptions. That file's header comment lists
the deliberate simplifications (mainly: death just ends the game, no
resurrection/lives, since scoring and obituaries are still out of
scope).

Not yet ported: hints, scoring classes, turn-count thresholds,
obituaries, object `sounds`/`texts` flavor text, and the endgame.

Working app name: **Grue**. "Grue" itself doesn't appear to be a
registered trademark (only "Zork" was, and that lapsed), but this
hasn't been confirmed via a live USPTO TESS search or an app store
name check — do both before any public launch or store listing.

## Voice plan

- **TTS**: [Piper](https://github.com/OHF-Voice/piper1-gpl), UK
  English voice (`en_GB-alan-medium`). Piper's only actively
  maintained distribution is a Python package now — the old
  standalone C++ binary releases are abandoned and broken on macOS —
  so `io_speak()` shells out to a `piper` installed in a project-local
  venv, not a native binary. The engine itself still never touches
  Python; this is an external tool `io_piper_vosk.c` forks, same as
  it forks `afplay` to play the resulting WAV.
- **STT**: [Vosk](https://alphacephei.com/vosk/), native C API - not
  built yet. `io_listen()` reads stdin in the meantime.
- Both swap in behind the `io_speak()` / `io_listen()` boundary in
  `io.h` — nothing in the engine or content talks to stdio or a
  subprocess directly by design, so `io_stdio.c` could be replaced by
  `io_piper_vosk.c` (now the default) without touching engine or
  content code.

### Audio setup

```sh
python3 -m venv .venv
.venv/bin/pip install piper-tts

mkdir -p voices
curl -L -o voices/en_GB-alan-medium.onnx \
  https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_GB/alan/medium/en_GB-alan-medium.onnx
curl -L -o voices/en_GB-alan-medium.onnx.json \
  https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_GB/alan/medium/en_GB-alan-medium.onnx.json
```

Neither is checked in (see `.gitignore`) — a venv and a ~60MB model
don't belong in git. `io_piper_vosk.c` looks for them at
`.venv/bin/piper` and `voices/en_GB-alan-medium.onnx` relative to the
working directory by default; override with the `PIPER_BIN` and
`PIPER_VOICE_MODEL` environment variables for any other layout. If
Piper isn't found or fails, `io_speak()` falls back to printing the
line instead of going silent.

## Build

```sh
make            # ./advent   - real speech output via Piper (see Audio setup)
make advent-text # ./advent-text - plain stdio, no audio dependency, for fast iteration
```

Try: `look`, `enter`, `take lamp`, `take keys`, `west`, `south`,
`south`, `inventory`, `quit`.

## License

BSD 2-Clause. See `LICENSE`. Free for anyone to use, modify, and
redistribute, with no restrictions — that's the intent, not just
the license default.
