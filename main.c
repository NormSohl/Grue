#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "world.h"
#include "engine.h"
#include "content_scripts.h"
#include "script.h"
#include "io.h"

int main(void) {
    World w;
    io_init();
    engine_init(&w);
    /* The game is its scripts, compiled in (Makefile's SCRIPTS): loading
     * them builds the world (content_adventure_world.lua) and attaches
     * its logic. main.c knows no more of the game than the names of the
     * script functions it calls - new_game, intro, welcome_back - each
     * optional. */
    if (!script_init(&w, content_script_names, content_scripts, content_script_count)) {
        fprintf(stderr, "advent: the game's scripts failed to load (see above)\n");
        return 1;
    }
    /* The dice, seeded from the clock (the "seed" command resets them, as
     * in the original); then the content sets up what a new game rolls
     * for - the reservoir's magic word. */
    engine_seed(&w, (long)time(NULL));
    script_call(&w, "new_game");

    /* A game in progress (io_load_state: the browser keeps one, saved at
     * the start of every turn) picks up where it was, with a short
     * welcome instead of the whole introduction. */
    static char saved[32768];
    if (io_load_state(saved, sizeof saved) && engine_restore(&w, saved)) {
        script_call(&w, "welcome_back");
        w.rooms[w.current_room].visits = 0; /* the full description, not "You're in..." */
    } else {
        script_call(&w, "intro");
    }
    engine_describe_room(&w, w.current_room);
    while (engine_turn(&w)) { }

    io_save_state(""); /* the game is over (or quit): next time starts afresh */
    io_speak("Goodbye.");
    io_shutdown();
    return 0;
}
