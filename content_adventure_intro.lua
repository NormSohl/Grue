-- content_adventure_intro.lua: what Grue's Adventure says before the
-- game and about how to play it.
--
-- Content, not engine: it credits this particular game. main.c calls
-- intro() for a new game and welcome_back() for one picked up where it
-- was left; a game that defines neither just starts.
--
-- Written for the ear rather than the page. Each say() is one
-- breath-sized line, a single string literal on purpose: the web build
-- pre-renders every literal passed to say() (tools/render_narration.py
-- finds them), so these play instantly, and a listener can skip ahead
-- between lines. Dates are spelled out ("nineteen seventies") so the
-- voice doesn't have to guess how to read them.
--
-- The how-to-play lines describe the web build's controls (the chime,
-- tapping to skip), which is the version people play; the Mac build has
-- no chime and listens straight after speaking.

-- The introduction: what this is, who made it, and how to get help. The
-- instructions themselves are their own section below, heard on "help",
-- so a new game starts in the cave within a minute.
function intro()
  say("Welcome to Grue, an audio only video game.")
  say("It is based on Colossal Cave Adventure, the first adventure game, written by Will Crowther and Don Woods in the nineteen seventies, and kept alive today as Open Adventure by Eric Raymond.")
  say("Audio realization by Norm Sohl, dedicated to his mother, Dorothy Sohl, who loved radio theater, and to his grandmother, Marion Jansen, who was blind and listened to books on records with him when he was a child.")
  say("It is best played in a darkened, quiet room, with a reasonable supply of tea, or your beverage of choice.")
  say("A paper and pencil for map making might help.")
  say("When you hear a chime, it is your turn to speak.")
  say("Say help at any time to hear how to play.")
  say("Good luck. And mind the dwarves.")
end

function welcome_back()
  say("Welcome back to Grue. You are where you left off.")
  say("Say help to hear how to play again.")
end

------------------------------------------------------------------------
-- How to play: the spoken controls, on "help".

function how_to_play()
  say("Here is how to play.")
  say("I will tell you where you are and what you can see. When I have finished, you will hear a short chime. That is your turn: say what you want to do.")
  say("Say what to do in two words, like take lamp.")
  say("To move, say a direction: north, south, east, west, up, or down. You can also try enter, out, and the names of places you have heard of.")
  say("Say back to return the way you came.")
  say("Say look to hear where you are again, and inventory to hear what you are carrying.")
  say("If I am talking and you want to skip ahead, tap the screen, or press the button on your headset.")
  say("Say repeat to hear the last thing I said again.")
  say("Say restart to begin a new game from the start.")
  say("Say help at any time to hear these instructions again.")
end

-- "help": the how-to-play (the spoken controls), and where to find more.
-- The original game's own advice on exploring - the help verb's canned
-- reply - is long (well over a minute aloud) and partly repeats the
-- how-to-play, so it's offered rather than read every time: "details"
-- (or "help details") gives it whole.
Verb { "VERB_DETAILS", words = { "details", "detail" } }

on(VERB_HELP, nil, function()
  how_to_play()
  say("For the original game's detailed advice on exploring, say details.")
end)

on(VERB_DETAILS, nil, function()
  say("Here is the original game's advice on exploring.")
  say(verb_reply(VERB_HELP))
end)
