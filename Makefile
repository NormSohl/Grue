CC = cc
CFLAGS = -Wall -Wextra -std=c11 -g -Ithird_party/vosk

CORE_SRCS = main.c engine.c world.c content.c content_adventure.c content_hooks_adventure.c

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
	$(CC) $(CFLAGS) -o advent $(OBJS) $(AUDIO_LDFLAGS)

# Fast text-only build (no subprocess/audio dependency) for quick
# scripted smoke tests - see CLAUDE.md's Build & test section.
TEXT_SRCS = $(CORE_SRCS) io_stdio.c
TEXT_OBJS = $(TEXT_SRCS:.c=.o)

advent-text: $(TEXT_OBJS)
	$(CC) $(CFLAGS) -o advent-text $(TEXT_OBJS)

clean:
	rm -f advent advent-text *.o

.PHONY: clean
