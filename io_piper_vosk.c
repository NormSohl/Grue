#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdbool.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include "io.h"

/* ---------------------------------------------------------------
 * Real audio I/O boundary: io_speak() shells out to Piper for TTS
 * and plays the WAV it produces; io_listen() is STILL stdin for now
 * (typed input) - Vosk mic capture is a follow-up (see CLAUDE.md).
 *
 * Piper's only actively-maintained distribution today is a Python
 * package (the old standalone C++ binary releases are abandoned and
 * broken on macOS), so "subprocess" here means a Python process, not
 * a native one. That's still outside the engine proper - engine.c
 * et al. never touch Python, only this file forks a process it
 * doesn't otherwise depend on - but it's a real dependency shift
 * from the original "native binary" assumption, worth knowing about.
 *
 * Paths default to this project's dev setup (see README's Voice
 * plan: a `.venv` with `pip install piper-tts`, and a voice model
 * under `voices/`) and are overridable via PIPER_BIN and
 * PIPER_VOICE_MODEL for anywhere else this runs.
 * ------------------------------------------------------------- */

#define DEFAULT_PIPER_BIN   ".venv/bin/piper"
#define DEFAULT_PIPER_MODEL "voices/en_GB-alan-medium.onnx"

static const char *piper_bin(void) {
    const char *v = getenv("PIPER_BIN");
    return v ? v : DEFAULT_PIPER_BIN;
}

static const char *piper_model(void) {
    const char *v = getenv("PIPER_VOICE_MODEL");
    return v ? v : DEFAULT_PIPER_MODEL;
}

/* Runs argv[0], feeding it `input` on stdin (if non-NULL) and
 * discarding its own stdout/stderr so subprocess chatter doesn't
 * land in the middle of the game's narration. Returns true if it
 * ran and exited cleanly. */
static bool run(char *const argv[], const char *input) {
    int inpipe[2] = {-1, -1};
    if (input && pipe(inpipe) != 0) return false;

    pid_t pid = fork();
    if (pid < 0) return false;

    if (pid == 0) {
        if (input) {
            dup2(inpipe[0], STDIN_FILENO);
            close(inpipe[0]);
            close(inpipe[1]);
        }
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execvp(argv[0], argv);
        _exit(127); /* only reached if execvp failed */
    }

    if (input) {
        close(inpipe[0]);
        write(inpipe[1], input, strlen(input));
        close(inpipe[1]);
    }
    int status;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

void io_init(void) { /* nothing to set up yet - see io_listen's TODO */ }
void io_shutdown(void) { /* nothing to tear down yet */ }

void io_speak(const char *text) {
    if (!text || !text[0]) return;

    char wav_path[] = "/tmp/grue-speak-XXXXXX";
    int fd = mkstemp(wav_path);
    if (fd < 0) { printf("%s\n", text); return; } /* never go silent on error */
    close(fd);

    char *piper_argv[] = {
        (char *)piper_bin(), "-m", (char *)piper_model(), "-f", wav_path, NULL
    };
    bool synthesized = run(piper_argv, text);

    if (synthesized) {
        char *play_argv[] = { "afplay", wav_path, NULL };
        run(play_argv, NULL);
    } else {
        printf("%s\n", text); /* Piper missing/misconfigured: fall back to print */
    }
    unlink(wav_path);
}

/* TODO(vosk): replace with native Vosk C API + microphone capture
 * (CoreAudio AudioQueue on macOS). Until then, typed input keeps the
 * rest of the engine/content testable while that piece is built. */
bool io_listen(char *buf, int bufsize) {
    printf("> ");
    fflush(stdout);
    if (!fgets(buf, bufsize, stdin)) return false;

    size_t len = strlen(buf);
    if (len > 0 && buf[len - 1] == '\n') buf[--len] = '\0';
    for (size_t i = 0; i < len; i++) buf[i] = (char)tolower((unsigned char)buf[i]);

    return true;
}
