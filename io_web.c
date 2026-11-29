#include <ctype.h>
#include <string.h>
#include <emscripten.h>
#include "io.h"

/* ---------------------------------------------------------------
 * Browser implementation of io.h, compiled to WebAssembly with
 * Emscripten (`make web`).
 *
 * The engine's turn loop is written blocking-style: io_speak()
 * returns when the line has finished playing, io_listen() returns
 * when the player has said something. A browser can't block, so the
 * two calls below are EM_ASYNC_JS functions and the build uses
 * Asyncify: when C calls one, Asyncify unwinds the wasm stack back
 * to the browser's event loop, lets the JavaScript promise settle,
 * then rewinds and resumes C exactly where it was. engine.c and
 * main.c are unchanged; they never know they're in a browser.
 *
 * Everything audio-related (speech synthesis, playback, and later
 * the microphone) lives in JavaScript behind Module.grue, provided by
 * web/app.js when it instantiates this module. Keeping that side in
 * JS rather than C is deliberate: it's all browser APIs (Web Audio,
 * Workers, getUserMedia) with no portable C equivalent, and the
 * io.h boundary means none of it leaks into the engine.
 * ------------------------------------------------------------- */

EM_ASYNC_JS(void, web_speak, (const char *text), {
    await Module.grue.speak(UTF8ToString(text));
});

/* Resolves with the player's command, or null when the session ends
 * (page closing, "quit" pressed). Returns 1/0 for got-a-line/EOF. */
EM_ASYNC_JS(int, web_listen, (char *buf, int bufsize), {
    const line = await Module.grue.listen();
    if (line === null || line === undefined) return 0;
    stringToUTF8(line, buf, bufsize);
    return 1;
});

EM_JS(void, web_ended, (void), {
    Module.grue.ended();
});

/* Hand the engine's candidate commands to web/app.js, which decides
 * which of them the player may see (see io.h). */
EM_JS(void, web_suggest, (const char *const *items, int n), {
    const list = [];
    for (let i = 0; i < n; i++) list.push(UTF8ToString(HEAPU32[(items >> 2) + i]));
    Module.grue.suggest(list);
});

/* The saved game lives in the browser's localStorage, via web/app.js. */
EM_JS(void, web_save_state, (const char *text), {
    Module.grue.saveState(UTF8ToString(text));
});
EM_JS(int, web_load_state, (char *buf, int bufsize), {
    const s = Module.grue.loadState();
    if (!s) return 0;
    stringToUTF8(s, buf, bufsize);
    return 1;
});
void io_save_state(const char *text) { web_save_state(text); }
bool io_load_state(char *buf, int bufsize) { return web_load_state(buf, bufsize); }

void io_init(void) { /* JS side is set up before main() runs */ }
void io_suggest(const char *const *items, int n) { web_suggest(items, n); }
void io_shutdown(void) { web_ended(); }

void io_speak(const char *text) { web_speak(text); }

/* Same contract as io_stdio.c: lowercase, whitespace-trimmed. Trims
 * both ends here, since speech recognizers and on-screen keyboards
 * both like to add a stray leading or trailing space. */
bool io_listen(char *buf, int bufsize) {
    if (!web_listen(buf, bufsize)) return false;

    size_t start = 0, len = strlen(buf);
    while (start < len && isspace((unsigned char)buf[start])) start++;
    while (len > start && isspace((unsigned char)buf[len - 1])) len--;
    memmove(buf, buf + start, len - start);
    buf[len - start] = '\0';

    for (char *p = buf; *p; p++) *p = (char)tolower((unsigned char)*p);
    return true;
}
