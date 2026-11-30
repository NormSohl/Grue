CC = cc
CFLAGS = -Wall -Wextra -std=c11 -g -Ithird_party/vosk

CFLAGS += -Ibuild -I.

# Game logic in Lua (script.h): the engine side is script.c, the
# scripts are content, compiled into the binary as C strings so every
# build (native, web, a future iOS app) loads them the same way. Order
# matters: the generated names first, then the world itself (rooms,
# objects, exits - script_world.c), then the actions that play on it.
SCRIPTS = content_adventure_names.lua content_adventure_world.lua content_adventure.lua
SCRIPTS_C = build/content_scripts.c

# Lua 5.4 itself (third_party/lua, MIT): core + the safe libraries only.
# It compiles clean under the same -Wall -Wextra, so no special flags.
LUA_SRCS = $(wildcard third_party/lua/*.c)
LDLIBS = -lm   # Lua's math library (implicit on macOS, needed on Linux)

ENGINE_SRCS = engine.c world.c script.c script_world.c save.c $(LUA_SRCS)
CORE_SRCS = main.c $(ENGINE_SRCS) content.c content_hooks_adventure.c \
            content_intro_adventure.c $(SCRIPTS_C)

$(SCRIPTS_C): $(SCRIPTS) tools/embed_scripts.py
	python3 tools/embed_scripts.py $@ $(SCRIPTS)

# The speech/vocabulary dumper the narration and grammar tools run
# (tools/render_narration.py, tools/make_grammar.py): it loads the real
# World and its scripts, so it's built like the game.
build/dump_speech: tools/dump_speech.c $(ENGINE_SRCS) $(SCRIPTS_C) io_stdio.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

# Default build: real audio I/O - Piper (a subprocess) for speech
# out, Vosk (linked native library) + CoreAudio mic capture for
# speech in. See README's Audio setup for what needs fetching first.
SRCS = $(CORE_SRCS) io_piper_vosk.c
OBJS = $(SRCS:.c=.o)

# Vosk ships as a bare dylib with no path baked in (see README), so
# advent needs to be told where to find it at load time - relative to
# the binary itself, not the caller's cwd, so it works from anywhere.
AUDIO_LDFLAGS = -Lthird_party/vosk -lvosk -framework AudioToolbox \
                -Wl,-rpath,@loader_path/third_party/vosk

advent: $(OBJS)
	$(CC) $(CFLAGS) -o advent $(OBJS) $(AUDIO_LDFLAGS) $(LDLIBS)

# Fast text-only build (no subprocess/audio dependency) for quick
# scripted smoke tests - see CLAUDE.md's Build & test section.
TEXT_SRCS = $(CORE_SRCS) io_stdio.c
TEXT_OBJS = $(TEXT_SRCS:.c=.o)

advent-text: $(TEXT_OBJS)
	$(CC) $(CFLAGS) -o advent-text $(TEXT_OBJS) $(LDLIBS)

# The original's own test games, replayed in Grue and compared word for
# word (tools/check_adventure.py; the logs are open-adventure's).
check: advent-text
	python3 tools/check_adventure.py ./advent-text

# Every object depends on every header in the project root: crude, but
# the headers are few, and a changed struct (world.h) silently mixing
# old and new layouts in one binary is a miserable bug to chase.
# (Lua itself includes none of them.)
$(filter-out third_party/%,$(sort $(OBJS) $(TEXT_OBJS))): $(wildcard *.h)

# Browser build: the same engine compiled to WebAssembly with
# Emscripten, plus the page that speaks for it. Output is a static
# site in build/web; serve it with tools/serve_web.py to try locally.
# Needs emcc on PATH, `npm install --ignore-scripts && npm run bundle`
# run once in web/ (vendor/tts-lib.js: Kokoro + transformers.js),
# and tools/fetch_kokoro_model.sh + tools/fetch_vosk_model.sh run once
# (see README).
#
#   ASYNCIFY      lets io_web.c's io_speak()/io_listen() await JS
#                 promises while engine.c keeps its blocking loop
#   STACK_SIZE    main() keeps the ~2.5MB World on its stack; wasm's
#                 default 64KB stack would overflow immediately
#   EXPORTED_RUNTIME_METHODS  string helpers io_web.c's EM_ASYNC_JS
#                 bodies use; not linked in unless asked for
#   MODULARIZE    app.js instantiates the game and hands it the speak/
#                 listen functions before main() runs
EMCC = emcc
VOSK_MODEL = vosk-model-small-en-us-0.15
WEB_OUT = build/web
WEB_SRCS = $(CORE_SRCS) io_web.c
WEB_FLAGS = -O2 -std=c11 -Wall -Wextra -Ibuild -I. \
            -sASYNCIFY -sSTACK_SIZE=4MB -sALLOW_MEMORY_GROWTH=1 \
            -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createGrue \
            -sENVIRONMENT=web \
            -sEXPORTED_RUNTIME_METHODS=stringToUTF8,UTF8ToString
WEB_VENDOR = web/vendor/tts-lib.js \
             web/node_modules/vosk-browser/dist/vosk.js \
             web/node_modules/@huggingface/transformers/dist/ort-wasm-simd-threaded.jsep.mjs \
             web/node_modules/@huggingface/transformers/dist/ort-wasm-simd-threaded.jsep.wasm

web: $(WEB_SRCS) build/dump_speech web/index.html web/app.js web/tts-worker.js
	mkdir -p $(WEB_OUT)/vendor $(WEB_OUT)/models
	$(EMCC) $(WEB_FLAGS) -o $(WEB_OUT)/grue.js $(WEB_SRCS)
	cp web/index.html web/app.js web/tts-worker.js $(WEB_OUT)/
	cp $(WEB_VENDOR) $(WEB_OUT)/vendor/
	cp -R web/models/kokoro $(WEB_OUT)/models/
	# Speech input: vosk-browser loads its model as one .tar.gz, and
	# make_grammar.py limits it to the words this game's parser knows.
	mkdir -p $(WEB_OUT)/models/vosk $(WEB_OUT)/speech
	tar -C web/models -czf $(WEB_OUT)/models/vosk/model.tar.gz $(VOSK_MODEL)
	python3 tools/make_grammar.py web/models/$(VOSK_MODEL) $(WEB_OUT)/speech/grammar.json
	# Pre-rendered narration is optional: without it every line is
	# synthesized live (see tools/render_narration.py --out web/narration).
	rm -rf $(WEB_OUT)/narration
	if [ -d web/narration ]; then cp -R web/narration $(WEB_OUT)/narration; fi

clean:
	rm -f advent advent-text *.o third_party/lua/*.o
	rm -rf build

.PHONY: clean web check
