CC = cc
CFLAGS = -Wall -Wextra -std=c11 -g

CORE_SRCS = main.c engine.c world.c content.c content_adventure.c content_hooks_adventure.c

# Default build: real audio I/O (Piper for speech out, stdin for now
# until Vosk mic capture is wired up - see io_piper_vosk.c's TODO).
SRCS = $(CORE_SRCS) io_piper_vosk.c
OBJS = $(SRCS:.c=.o)

advent: $(OBJS)
	$(CC) $(CFLAGS) -o advent $(OBJS)

# Fast text-only build (no subprocess/audio dependency) for quick
# scripted smoke tests - see CLAUDE.md's Build & test section.
TEXT_SRCS = $(CORE_SRCS) io_stdio.c
TEXT_OBJS = $(TEXT_SRCS:.c=.o)

advent-text: $(TEXT_OBJS)
	$(CC) $(CFLAGS) -o advent-text $(TEXT_OBJS)

clean:
	rm -f advent advent-text *.o

.PHONY: clean
