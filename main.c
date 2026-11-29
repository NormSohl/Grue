#include <stdlib.h>
#include <time.h>
#include "world.h"
#include "engine.h"
#include "content.h"
#include "content_adventure.h"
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
    world_load_adventure(&w);
    register_adventure_hooks(&w);
    script_init(&w, content_script_names, content_scripts, content_script_count);

    adventure_intro();
    engine_describe_room(&w, w.current_room);
    while (engine_turn(&w)) { }

    io_speak("Goodbye.");
    io_shutdown();
    return 0;
}
