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
data (185 locations, 69 objects, all motion/action vocabulary) and
runs it over stdio — see `content_adventure.c` (generated; don't
hand-edit, see `tools/port_adventure.py`) and "Adventure content
port" below for what is and isn't covered yet. The original 4-room
hand-written sample world is still in `content.c` for reference but
isn't wired into `main` by default. No audio yet — see `io.h` /
`io_stdio.c`.

### Adventure content port

`tools/port_adventure.py` reads `third_party/open-adventure/adventure.yaml`
(vendored from [open-adventure](https://gitlab.com/esr/open-adventure),
BSD-2-Clause) and generates `content_adventure.c`/`.h`. Re-run it if
that YAML is ever updated; its output is checked in and read/edited
like any other source file otherwise (in practice: don't hand-edit,
regenerate instead).

Ported: room descriptions, the LIT flag, full travel rules (including
open-adventure's `pct`/`carry`/`with`/`not-state` conditions and
speak/goto/special actions), objects with per-state descriptions, and
all motion/action vocabulary (with actions' canned default replies).

Not yet ported (tracked in `CLAUDE.md`'s open items): hints, scoring
classes, turn-count thresholds, obituaries, object `sounds`/`texts`
flavor text, the `treasure` flag, and any puzzle logic that needs
real code — the dwarves, the maze, magic-word teleport, the pirate,
the endgame. Travel rules that branch into that logic are ported as
`ACTION_SPECIAL` with open-adventure's numeric code and currently
just say "Nothing happens." until a hook is registered for them.

Working app name: **Grue**. "Grue" itself doesn't appear to be a
registered trademark (only "Zork" was, and that lapsed), but this
hasn't been confirmed via a live USPTO TESS search or an app store
name check — do both before any public launch or store listing.

## Voice plan

- **TTS**: [Piper](https://github.com/rhasspy/piper), UK English voice.
- **STT**: [Vosk](https://alphacephei.com/vosk/), native C API.
- Both swap in behind the `io_speak()` / `io_listen()` boundary in
  `io.h` — nothing in the engine or content talks to stdio directly
  by design, so `io_stdio.c` can be replaced by an
  `io_piper_vosk.c` without touching engine or content code.

## Build

```sh
make
./advent
```

Try: `look`, `enter`, `take lamp`, `take keys`, `west`, `south`,
`south`, `inventory`, `quit`.

## License

BSD 2-Clause. See `LICENSE`. Free for anyone to use, modify, and
redistribute, with no restrictions — that's the intent, not just
the license default.
