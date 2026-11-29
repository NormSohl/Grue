#ifndef IO_H
#define IO_H

#include <stdbool.h>

/* ---------------------------------------------------------------
 * This is the ONLY boundary the engine talks to for player-facing
 * I/O. Today it's stdio (so we can smoke-test the engine and
 * content without any audio dependencies wired up yet). Later:
 *
 *   io_speak()  -> hand text to Piper, play the resulting WAV
 *   io_listen() -> stream mic audio into Vosk, return recognized text
 *
 * Nothing in engine.c, world.c, or content.c should ever call
 * printf/scanf directly — that keeps the swap to real audio a
 * one-file change.
 * ------------------------------------------------------------- */

void io_init(void);
void io_shutdown(void);

/* Speak a line to the player. Engine calls this per "utterance" —
 * room descriptions, action results, etc. — rather than building
 * one giant string, since Piper/TTS wants sentence-sized chunks. */
void io_speak(const char *text);

/* Block until the player has said something, return it as a
 * lowercase, whitespace-trimmed C string in buf (caller-owned,
 * size bufsize). Returns false on EOF/quit signal. */
bool io_listen(char *buf, int bufsize);

/* Optional: what the player could say right now, for front ends that
 * offer a "what can I say?" list. The engine calls it once per turn,
 * just before io_listen(). Each item is "kind:word|word|...":
 *   "say:look"          a complete command
 *   "take:lamp|lante"   take the object known by any of these words
 *   "drop:keys"         drop a carried object
 *   "go:north|n"        move; any of these words is the direction
 * The engine offers everything possible here and knows nothing about
 * spoilers. Deciding what to reveal - the web build shows only words
 * the player has already heard spoken - is the front end's job.
 * Backends that show no such list implement this as a no-op. */
void io_suggest(const char *const *items, int n);

/* Optional: keep a saved game (engine_save()'s text) somewhere that
 * outlives this run - the browser's storage, a file - and give it back
 * next time. The engine saves at the start of every turn; an empty
 * text means "no game in progress" (it ended). io_load_state() returns
 * false if there's nothing saved. Backends with nowhere to keep it
 * implement both as no-ops. */
void io_save_state(const char *text);
bool io_load_state(char *buf, int bufsize);

#endif /* IO_H */
