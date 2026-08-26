CC = cc
CFLAGS = -Wall -Wextra -std=c11 -g

SRCS = main.c engine.c world.c content.c io_stdio.c
OBJS = $(SRCS:.c=.o)

advent: $(OBJS)
	$(CC) $(CFLAGS) -o advent $(OBJS)

clean:
	rm -f advent $(OBJS)

.PHONY: clean
