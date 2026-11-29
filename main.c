#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "world.h"
#include "engine.h"
#include "content.h"
#include "content_hooks_adventure.h"
#include "content_intro_adventure.h"
#include "content_scripts.h"
#include "script.h"
#include "io.h"

int main(void) {
    World w;
    srand((unsigned)time(NULL)); /* travel rules can roll percentage chances */
    io_init();
    engine_init(&w);
    /* The world is data (content_adventure_world.lua): loading the
     * scripts builds it, then the C hooks attach to it. */
    if (!script_init(&w, content_script_names, content_scripts, content_script_count)) {
        fprintf(stderr, "advent: the game's scripts failed to load (see above)\n");
        return 1;
    }
    register_adventure_hooks(&w);

    /* A game in progress (io_load_state: the browser keeps one, saved at
     * the start of every turn) picks up where it was, with a short
     * welcome instead of the whole introduction. */
    static char saved[32768];
    if (io_load_state(saved, sizeof saved) && engine_restore(&w, saved)) {
        adventure_welcome_back();
        w.rooms[w.current_room].visited = false; /* the full description, not "You're in..." */
    } else {
        adventure_intro();
    }
    engine_describe_room(&w, w.current_room);
    while (engine_turn(&w)) { }

    io_save_state(""); /* the game is over (or quit): next time starts afresh */
    io_speak("Goodbye.");
    io_shutdown();
    return 0;
}
