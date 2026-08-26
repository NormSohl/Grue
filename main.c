#include "world.h"
#include "engine.h"
#include "content.h"
#include "io.h"

int main(void) {
    World w;
    io_init();
    engine_init(&w);
    world_load_sample(&w);

    engine_describe_room(&w, w.current_room);
    while (engine_turn(&w)) { }

    io_speak("Goodbye.");
    io_shutdown();
    return 0;
}
