-- examples/bell.lua: a whole game in one file - the smallest that shows
-- every part: verbs, rooms, an object, travel rules, a start, a scripted
-- action and an intro. Build and play it (see README, "Making your own
-- game"):
--
--   make clean && make advent-text SCRIPTS=examples/bell.lua
--   ./advent-text

Verb { "VERB_NORTH", words = { "north" }, motion = true }
Verb { "VERB_SOUTH", words = { "south" }, motion = true }
Verb { "VERB_RING", words = { "ring" }, reply = "Ring what?" }

Room { "LOC_HALL", long = [[You are in a long hall. There is a door to the north.]],
       short = [[You're in the hall.]] }
Room { "LOC_GARDEN", long = [[You are in a quiet garden, behind the house.]] }

Object { "OBJ_BELL", words = { "bell" }, at = LOC_HALL, immovable = true,
         desc = [[A brass bell hangs by the door.]] }

Travel { LOC_HALL, { VERB_NORTH, go = LOC_GARDEN } }
Travel { LOC_GARDEN, { VERB_SOUTH, go = LOC_HALL } }
Start(LOC_HALL)

on(VERB_RING, OBJ_BELL, function()
  say("The bell rings out, and somewhere in the garden a bird answers.")
end)

function intro()
  say("Welcome to a very small game.")
end
