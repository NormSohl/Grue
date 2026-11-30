#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "world.h"
#include "engine.h"
#include "content_scripts.h"
#include "script.h"
#include "io.h"

/* A new game, from nothing: the engine's state cleared, the scripts
 * loaded into a fresh Lua (which builds the world, content_adventure_
 * world.lua, and attaches its logic), the dice seeded from the clock
 * (the "seed" command resets them, as in the original), and the
 * script's new_game() rolls what a new game rolls for (the reservoir's
 * magic word). The same for the first game and a restart. main.c knows
 * no more of the game than the names of the script functions it calls -
 * new_game, intro, welcome_back - each optional. */
static bool new_game(World *w, long games) {
    engine_init(w);
    if (!script_init(w, content_script_names, content_scripts, content_script_count))
        return false;
    engine_seed(w, (long)time(NULL) + games);   /* + games: a quick restart still rolls anew */
    script_call(w, "new_game");
    return true;
}

int main(void) {
    static World w;
    static char saved[32768];
    io_init();

    for (long games = 0; ; games++) {
        if (!new_game(&w, games)) {
            fprintf(stderr, "advent: the game's scripts failed to load (see above)\n");
            return 1;
        }
        /* A game in progress (io_load_state: the browser keeps one, saved
         * at the start of every turn) picks up where it was, with a short
         * welcome instead of the whole introduction. Not after a restart:
         * that's a new game by request. */
        if (games == 0 && io_load_state(saved, sizeof saved) && engine_restore(&w, saved)) {
            script_call(&w, "welcome_back");
            w.rooms[w.current_room].visits = 0; /* the full description, not "You're in..." */
        } else {
            script_call(&w, "intro");
        }
        engine_describe_room(&w, w.current_room);
        while (engine_turn(&w)) { }

        io_save_state(""); /* the game is over (or quit): next time starts afresh */
        if (!w.restart) break;
    }
    io_speak("Goodbye.");
    io_shutdown();
    return 0;
}
