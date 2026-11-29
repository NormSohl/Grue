#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include "io.h"

void io_init(void) { /* nothing to set up for stdio */ }
void io_shutdown(void) { /* nothing to tear down for stdio */ }

void io_speak(const char *text) {
    /* TODO(audio): replace with a call into Piper, e.g.
     *   piper_synthesize(text, voice_model) -> wav buffer -> play
     * For now: print it, so we can read the "script" the engine
     * produces while we test content and turn logic. */
    printf("%s\n", text);
}

/* Nothing saved between runs: scripted smoke tests rely on every run
 * starting from the beginning. */
void io_save_state(const char *text) { (void)text; }
bool io_load_state(char *buf, int bufsize) { (void)buf; (void)bufsize; return false; }

/* No suggestion list in a terminal: the transcript is the interface. */
void io_suggest(const char *const *items, int n) { (void)items; (void)n; }

bool io_listen(char *buf, int bufsize) {
    /* TODO(audio): replace with a call into Vosk, e.g.
     *   vosk_recognizer_accept_waveform(...) streamed from mic
     *   until an endpoint, then return the final result text.
     * For now: read a line of typed input. */
    printf("> ");
    fflush(stdout);
    if (!fgets(buf, bufsize, stdin)) return false;

    /* trim trailing newline, lowercase in place */
    size_t len = strlen(buf);
    if (len > 0 && buf[len - 1] == '\n') buf[--len] = '\0';
    for (size_t i = 0; i < len; i++) buf[i] = (char)tolower((unsigned char)buf[i]);

    return true;
}
