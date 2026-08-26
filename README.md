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

Proof-of-concept stage. The engine skeleton builds and runs a small
hand-written sample world (4 rooms, a lock-and-key puzzle) over stdio.
No audio yet — see `io.h` / `io_stdio.c`.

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

Try: `look`, `take lamp`, `north`, `take key`, `unlock grate`,
`north`, `inventory`, `quit`.

## License

BSD 2-Clause. See `LICENSE`. Free for anyone to use, modify, and
redistribute, with no restrictions — that's the intent, not just
the license default.
