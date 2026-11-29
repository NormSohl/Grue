#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/select.h>
#include <termios.h>
#include <AudioToolbox/AudioToolbox.h>
#include "vosk_api.h"
#include "io.h"

/* ---------------------------------------------------------------
 * Real audio I/O boundary: io_speak() shells out to Piper for TTS
 * and plays the WAV it produces; io_listen() captures the mic via
 * CoreAudio and feeds it straight into Vosk's native recognizer.
 * Both fall back to plain stdio (never silent, never stuck) if
 * their model/tool isn't set up - see README's Audio setup.
 *
 * Piper's only actively-maintained distribution today is a Python
 * package (the old standalone C++ binary releases are abandoned and
 * broken on macOS), so "subprocess" here means a Python process, not
 * a native one. That's still outside the engine proper - engine.c
 * et al. never touch Python, only this file forks a process it
 * doesn't otherwise depend on - but it's a real dependency shift
 * from the original "native binary" assumption, worth knowing about.
 * Vosk, by contrast, really is the plain native C API this file
 * links against directly (third_party/vosk) - no subprocess.
 *
 * Paths default to this project's dev setup (see README's Voice
 * plan: a `.venv` with `pip install piper-tts` and a voice model
 * under `voices/`; a fetched `third_party/vosk/libvosk.dylib` and a
 * model under `models/`) and are overridable via PIPER_BIN,
 * PIPER_VOICE_MODEL, and VOSK_MODEL_PATH for anywhere else this runs.
 * GRUE_VOLUME scales playback (default 1.0; passed straight to
 * afplay's -v).
 *
 * While there's no real content-authoring story yet (see CLAUDE.md's
 * next steps - a generalized config interface is future work), this
 * prints two debug aids no config toggle exists for yet: a live mic
 * level meter while listening, and what Vosk actually recognized
 * each turn. Remove/gate them behind a flag once that config layer
 * exists; for now they're the only window into whether the voice
 * pipeline is working at all.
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

static float playback_volume(void) {
    const char *v = getenv("GRUE_VOLUME");
    if (!v) return 1.0f;
    char *end;
    float f = strtof(v, &end);
    return (end != v && f > 0.0f) ? f : 1.0f;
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

#define DEFAULT_VOSK_MODEL "models/vosk-model-small-en-us-0.15"
#define SAMPLE_RATE        16000.0
#define NUM_BUFFERS        3
#define BUFFER_MS          100
#define MAX_LISTEN_SECONDS 15.0

/* Gap between io_speak() finishing (afplay's process has exited) and
 * the mic actually opening. Without this, io_listen() would start
 * capturing the instant playback ends, on speakers-and-mic setups
 * that's a real risk of catching the tail of the game's own last
 * word (or its room echo) and mishearing it as a command. Cheap
 * insurance; doesn't help if the room itself echoes badly - use
 * headphones for that. */
#define LISTEN_COOLDOWN_US 300000

static VoskModel      *vosk_model = NULL;
static VoskRecognizer *vosk_rec   = NULL;

static const char *vosk_model_path(void) {
    const char *v = getenv("VOSK_MODEL_PATH");
    return v ? v : DEFAULT_VOSK_MODEL;
}

/* Falls back to typed input - used whenever the mic path isn't
 * available (model missing, CoreAudio setup failed) so the game is
 * always playable, and as the plain-text response path itself. */
static bool listen_stdin(char *buf, int bufsize) {
    printf("> ");
    fflush(stdout);
    if (!fgets(buf, bufsize, stdin)) return false;

    size_t len = strlen(buf);
    if (len > 0 && buf[len - 1] == '\n') buf[--len] = '\0';
    for (size_t i = 0; i < len; i++) buf[i] = (char)tolower((unsigned char)buf[i]);
    return true;
}

/* Vosk's result is a small JSON object, e.g. {"text" : "take lamp"}.
 * Rather than pull in a JSON library for one field, just find it -
 * recognized speech never contains quotes or backslashes. */
static void extract_text_field(const char *json, char *out, int outsize) {
    out[0] = '\0';
    if (!json) return;
    const char *key = strstr(json, "\"text\"");
    if (!key) return;
    const char *colon = strchr(key, ':');
    if (!colon) return;
    const char *open_quote = strchr(colon, '"');
    if (!open_quote) return;
    open_quote++;
    const char *close_quote = strchr(open_quote, '"');
    if (!close_quote) return;

    int len = (int)(close_quote - open_quote);
    if (len >= outsize) len = outsize - 1;
    memcpy(out, open_quote, (size_t)len);
    out[len] = '\0';
}

/* While listening, any keypress restarts the timeout window instead
 * of letting it lapse - a way to say "still here, give me a moment"
 * without having to actually say anything. Needs non-canonical mode
 * so a single key registers without waiting for Enter; restored
 * immediately after so listen_stdin()'s fgets() isn't affected. */
static struct termios saved_termios;

static void enable_raw_stdin(void) {
    struct termios raw;
    if (tcgetattr(STDIN_FILENO, &saved_termios) != 0) return;
    raw = saved_termios;
    raw.c_lflag &= ~(unsigned)(ICANON | ECHO);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
}

static void restore_stdin(void) {
    tcsetattr(STDIN_FILENO, TCSANOW, &saved_termios);
}

/* True if a real key arrived. Careful to say false on EOF (stdin not
 * a real terminal, e.g. /dev/null): select() reports a closed input
 * as permanently "readable", so without checking read()'s return
 * value here this would misfire as an eternal keypress and jam the
 * timeouts below open forever in a non-interactive run. */
static bool key_pressed(void) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);
    struct timeval tv = {0, 0}; /* poll, don't block */
    if (select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv) <= 0) return false;

    char discard[64];
    ssize_t n = read(STDIN_FILENO, discard, sizeof discard);
    if (n <= 0) return false; /* 0 = EOF, <0 = error: not a keypress */
    while (n == (ssize_t)sizeof discard) n = read(STDIN_FILENO, discard, sizeof discard);
    return true;
}

typedef struct {
    atomic_bool done;
    atomic_bool got_final;
    atomic_int  level; /* 0-100 peak amplitude of the most recent buffer */
} CaptureState;

#define METER_WIDTH 20

/* Debug aid: a live "is the mic hearing anything" bar, redrawn in
 * place on the same terminal line each poll. No config toggle for
 * this exists yet - see this file's header comment. */
static void render_mic_meter(int level) {
    if (level > 100) level = 100;
    if (level < 0) level = 0;
    int filled = level * METER_WIDTH / 100;
    char bar[METER_WIDTH + 1];
    for (int i = 0; i < METER_WIDTH; i++) bar[i] = i < filled ? '#' : '.';
    bar[METER_WIDTH] = '\0';
    printf("\r[mic %s]", bar);
    fflush(stdout);
}

/* Runs on CoreAudio's own capture thread. Feeds each buffer straight
 * into the recognizer; once it reports an utterance boundary (or
 * we're told to stop - see the timeout path in io_listen), stops
 * touching the recognizer and lets the queue wind down. */
static void capture_callback(void *user_data, AudioQueueRef queue, AudioQueueBufferRef buffer,
                              const AudioTimeStamp *start_time, UInt32 num_packets,
                              const AudioStreamPacketDescription *packet_desc) {
    (void)start_time; (void)num_packets; (void)packet_desc;
    CaptureState *state = (CaptureState *)user_data;
    if (atomic_load(&state->done)) return;

    int n_samples = (int)(buffer->mAudioDataByteSize / sizeof(int16_t));
    const int16_t *samples = (const int16_t *)buffer->mAudioData;
    int32_t peak = 0; /* widened past int16_t range to avoid overflow negating INT16_MIN */
    for (int i = 0; i < n_samples; i++) {
        int32_t v = samples[i] < 0 ? -(int32_t)samples[i] : samples[i];
        if (v > peak) peak = v;
    }
    atomic_store(&state->level, (int)(peak * 100 / 32767));

    int is_final = vosk_recognizer_accept_waveform_s(vosk_rec, samples, n_samples);
    if (is_final) {
        atomic_store(&state->got_final, true);
        atomic_store(&state->done, true);
        AudioQueueStop(queue, true);
        return;
    }
    AudioQueueEnqueueBuffer(queue, buffer, 0, NULL);
}

/* One capture attempt: opens the mic, waits for Vosk to finalize an
 * utterance or for MAX_LISTEN_SECONDS to pass (any keypress resets
 * that countdown - "still here, give me a moment"), and fills buf
 * with whatever text came out. Returns false only if the mic itself
 * couldn't be opened (caller should fall back to stdin entirely);
 * *timed_out distinguishes "gave up waiting" from "heard you". */
static bool capture_once(char *buf, int bufsize, bool *timed_out) {
    vosk_recognizer_reset(vosk_rec);

    AudioStreamBasicDescription fmt = {0};
    fmt.mSampleRate = SAMPLE_RATE;
    fmt.mFormatID = kAudioFormatLinearPCM;
    fmt.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
    fmt.mBitsPerChannel = 16;
    fmt.mChannelsPerFrame = 1;
    fmt.mBytesPerFrame = 2;
    fmt.mBytesPerPacket = 2;
    fmt.mFramesPerPacket = 1;

    CaptureState state;
    atomic_init(&state.done, false);
    atomic_init(&state.got_final, false);
    atomic_init(&state.level, 0);

    AudioQueueRef queue;
    if (AudioQueueNewInput(&fmt, capture_callback, &state, NULL, NULL, 0, &queue) != noErr)
        return false;

    UInt32 buffer_bytes = (UInt32)(SAMPLE_RATE * sizeof(int16_t) * (BUFFER_MS / 1000.0));
    for (int i = 0; i < NUM_BUFFERS; i++) {
        AudioQueueBufferRef aq_buf;
        if (AudioQueueAllocateBuffer(queue, buffer_bytes, &aq_buf) == noErr)
            AudioQueueEnqueueBuffer(queue, aq_buf, 0, NULL);
    }

    printf("> \n");
    fflush(stdout);
    usleep(LISTEN_COOLDOWN_US); /* let the last of our own speech clear before we listen */
    if (AudioQueueStart(queue, NULL) != noErr) {
        AudioQueueDispose(queue, true);
        return false;
    }

    enable_raw_stdin();
    double waited = 0;
    while (!atomic_load(&state.done) && waited < MAX_LISTEN_SECONDS) {
        if (key_pressed()) waited = 0; /* any key: give it more time */
        render_mic_meter(atomic_load(&state.level));
        usleep(50000);
        waited += 0.05;
    }
    restore_stdin();
    printf("\n"); /* move past the meter line */
    *timed_out = !atomic_load(&state.done);
    /* Timed out (player never paused): tell the callback to back off
     * and force a stop so we can flush whatever it heard so far. */
    atomic_store(&state.done, true);
    AudioQueueStop(queue, true);
    AudioQueueDispose(queue, true); /* blocks until the capture thread is fully done */

    const char *json = atomic_load(&state.got_final)
                            ? vosk_recognizer_result(vosk_rec)
                            : vosk_recognizer_final_result(vosk_rec);
    extract_text_field(json, buf, bufsize);
    for (char *p = buf; *p; p++) *p = (char)tolower((unsigned char)*p);
    printf("[heard: \"%s\"]\n", buf); /* debug aid, see this file's header comment */
    return true;
}

/* Waits for a single keypress, up to `seconds`. */
static bool wait_for_keypress(double seconds) {
    double waited = 0;
    while (waited < seconds) {
        if (key_pressed()) return true;
        usleep(50000);
        waited += 0.05;
    }
    return false;
}

/* Mic's closed by the time capture_once() returns, so any io_speak()
 * here can't feed back into the capture that just finished. On a
 * timeout, gives the player one more chance to wake it back up with
 * a keypress before actually giving up and returning empty-handed. */
static bool listen_vosk(char *buf, int bufsize) {
    for (;;) {
        bool timed_out = false;
        if (!capture_once(buf, bufsize, &timed_out)) return listen_stdin(buf, bufsize);
        if (!timed_out) return true;

        io_speak("Zzz... I've stopped listening.");
        enable_raw_stdin();
        bool woken = wait_for_keypress(MAX_LISTEN_SECONDS);
        restore_stdin();
        if (!woken) { buf[0] = '\0'; return true; }
        /* else: loop back and open the mic again */
    }
}

void io_init(void) {
    vosk_set_log_level(-1); /* Vosk is very chatty on stderr by default */
    vosk_model = vosk_model_new(vosk_model_path());
    if (vosk_model) vosk_rec = vosk_recognizer_new(vosk_model, (float)SAMPLE_RATE);
}

void io_shutdown(void) {
    if (vosk_rec) vosk_recognizer_free(vosk_rec);
    if (vosk_model) vosk_model_free(vosk_model);
}

/* Saving between runs isn't wired up on the Mac build yet (the web
 * build is the one people play); every run starts afresh. */
void io_save_state(const char *text) { (void)text; }
bool io_load_state(char *buf, int bufsize) { (void)buf; (void)bufsize; return false; }

/* No suggestion list on the Mac build: it has no screen to show one. */
void io_suggest(const char *const *items, int n) { (void)items; (void)n; }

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
        char vol_str[32];
        snprintf(vol_str, sizeof vol_str, "%.2f", playback_volume());
        char *play_argv[] = { "afplay", "-v", vol_str, wav_path, NULL };
        run(play_argv, NULL);
    } else {
        printf("%s\n", text); /* Piper missing/misconfigured: fall back to print */
    }
    unlink(wav_path);
}

bool io_listen(char *buf, int bufsize) {
    if (!vosk_rec) return listen_stdin(buf, bufsize); /* no model loaded */
    return listen_vosk(buf, bufsize);
}
