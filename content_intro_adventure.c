#include "content_intro_adventure.h"
#include "io.h"

/* ---------------------------------------------------------------
 * The spoken introduction to Grue's Adventure.
 *
 * Content, not engine: it credits this particular game, so it lives
 * beside the other Adventure content and is called from main.c, the
 * same way the content loader and hooks are.
 *
 * Written for the ear rather than the page. Each io_speak() call is
 * one breath-sized line: the web build pre-renders every string
 * literal passed to io_speak() (tools/render_narration.py scrapes
 * them), so these play instantly, and a listener can skip ahead
 * between lines. Dates are spelled out ("nineteen seventies") so the
 * voice doesn't have to guess how to read them.
 *
 * The how-to-play lines describe the web build's controls (the chime,
 * tapping to skip), which is the version people play; the Mac build
 * has no chime and listens straight after speaking.
 * ------------------------------------------------------------- */

void adventure_intro(void) {
    io_speak("Welcome to Grue, an audio only video game.");
    io_speak("It is based on Colossal Cave Adventure, the first adventure "
             "game, written by Will Crowther and Don Woods in the nineteen "
             "seventies, and kept alive today as Open Adventure by Eric "
             "Raymond.");
    io_speak("Audio realization by Norm Sohl, dedicated to his mother, "
             "Dorothy Sohl, who loved radio theater, and to his grandmother, "
             "Marion Jansen, who was blind and listened to books on records "
             "with him when he was a child.");
    io_speak("It is best played in a darkened, quiet room, with a "
             "reasonable supply of tea.");
    io_speak("A paper and pencil for map making might help.");
    adventure_instructions();
    io_speak("Good luck. And mind the dwarves.");
}

void adventure_welcome_back(void) {
    io_speak("Welcome back to Grue. You are where you left off.");
    io_speak("Say help to hear how to play again.");
}

void adventure_instructions(void) {
    io_speak("Here is how to play.");
    io_speak("I will tell you where you are and what you can see. When I "
             "have finished, you will hear a short chime. That is your "
             "turn: say what you want to do.");
    io_speak("Keep commands short, one or two words, such as: take lamp, "
             "open grate, or go north.");
    io_speak("To move, say a direction: north, south, east, west, up, or "
             "down. You can also try enter, out, and the names of places "
             "you have heard of.");
    io_speak("Say back to return the way you came.");
    io_speak("Say look to hear where you are again, and inventory to hear "
             "what you are carrying.");
    io_speak("If I am talking and you want to skip ahead, tap the screen, "
             "or press the button on your headset.");
    io_speak("Say repeat to hear the last thing I said again.");
    io_speak("Say help at any time to hear these instructions again.");
}
