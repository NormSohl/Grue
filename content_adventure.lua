-- content_adventure.lua: Colossal Cave Adventure's puzzle actions.
--
-- Game logic that open-adventure keeps in its C action code (actions.c)
-- rather than in adventure.yaml: the travel data gates passages on an
-- object's state (the snake gone, the bridge up, the door oiled), and
-- these actions are what change those states.
--
-- The engine side is script.c; the API is small on purpose:
--   say(text | MSG_x)          speak (through io_speak, like everything)
--   ask(text | MSG_x)          speak, then wait: returns the player's
--                              next line instead of running it
--   here(o) / at(o) / carrying(o) / location(o) / room()
--   state(o) / set_state(o, n) / state_line(o, n)
--   move(o, room | INVENTORY | NOWHERE) / travel(room)
--   set_takeable(o, b) / set_scenery(o, b) / flag(i) / set_flag(i, v)
--   on(verb | {verbs}, object | nil, fn(verb, object))
-- fn returning false means "not mine": the engine carries on as if no
-- script existed (usually the verb's own canned reply).
--
-- Names (LOC_x, OBJ_x, VERB_x, MSG_x, state labels, LIQUID) come from
-- content_adventure_names.lua, generated from the same YAML as the C
-- content, so they mean exactly what they mean in a C hook.
--
-- Messages are said by id (say(MSG_BIRD_ATTACKS)) wherever the original
-- has one, so the words are open-adventure's and the narration clip
-- already exists. New lines are plain say("...") literals, which
-- tools/render_narration.py also pre-renders.
--
-- Simplifications, as elsewhere in this port: objects the original
-- keeps in two rooms at once (the fissure, the dragon, the rug) live in
-- the first only, so those puzzles check the room, not here(); there is
-- no scoring.

local INVENTORY, NOWHERE = INVENTORY, NOWHERE

-- Register fn for verb(s) both with no object ("unlock", which the
-- original infers) and with the object it's about ("unlock grate").
-- The second is also what lets "What can I say?" offer it, since the
-- engine suggests actions tied to an object that's here.
local function on_both(verbs, obj, fn)
  on(verbs, nil, fn)
  on(verbs, obj, fn)
end

local function set(...)
  local t = {}
  for _, v in ipairs({...}) do t[v] = true end
  return t
end

------------------------------------------------------------------------
-- The grate (moved here from a C hook). "unlock", "open", "lock",
-- "close": with or without naming the grate, as long as it's here.

on_both({VERB_UNLOCK, VERB_LOCK}, OBJ_GRATE, function(verb, obj)
  if obj ~= nil and obj ~= OBJ_GRATE then return false end
  if not here(OBJ_GRATE) then return false end
  if not carrying(OBJ_KEYS) then return say(MSG_NO_KEYS) end
  local want = verb == VERB_UNLOCK and GRATE_OPEN or GRATE_CLOSED
  if state(OBJ_GRATE) == want then
    return say(want == GRATE_OPEN and MSG_ALREADY_UNLOCKED or MSG_ALREADY_LOCKED)
  end
  set_state(OBJ_GRATE, want)
  say(state_line(OBJ_GRATE, want))
end)

------------------------------------------------------------------------
-- The lamp (moved here from a C hook). Atmosphere for now: the engine
-- doesn't enforce darkness yet.

on_both({VERB_LIGHT, VERB_EXTINGUISH}, OBJ_LAMP, function(verb, obj)
  if obj ~= nil and obj ~= OBJ_LAMP then return false end
  if not here(OBJ_LAMP) then return false end
  local want = verb == VERB_LIGHT and LAMP_BRIGHT or LAMP_DARK
  if state(OBJ_LAMP) == want then
    if want == LAMP_BRIGHT then say("Your lamp is already on.") else say("Your lamp is already off.") end
    return
  end
  set_state(OBJ_LAMP, want)
  say(state_line(OBJ_LAMP, want))
end)

------------------------------------------------------------------------
-- The bird and the snake. The snake blocks every way out of the Hall
-- of the Mountain King; the little bird drives it off. Catching the
-- bird takes the wicker cage, and it won't let you near carrying the
-- black rod.

on(VERB_CARRY, OBJ_BIRD, function()
  if carrying(OBJ_BIRD) then return false end
  if state(OBJ_BIRD) == BIRD_CAGED then        -- in its cage: take both
    move(OBJ_CAGE, INVENTORY)
    move(OBJ_BIRD, INVENTORY)
    return say("Taken.")
  end
  if carrying(OBJ_ROD) then return say(MSG_BIRD_EVADES) end
  if not carrying(OBJ_CAGE) then return say(MSG_CANNOT_CARRY) end
  set_state(OBJ_BIRD, BIRD_CAGED)
  move(OBJ_BIRD, INVENTORY)
  say("Taken.")
end)

-- Taking the cage with the bird in it takes the bird too.
on(VERB_CARRY, OBJ_CAGE, function()
  if not at(OBJ_CAGE) then return false end
  if location(OBJ_BIRD) == room() and state(OBJ_BIRD) == BIRD_CAGED then
    move(OBJ_BIRD, INVENTORY)
  end
  move(OBJ_CAGE, INVENTORY)
  say("Taken.")
end)

local DRAGON_ROOMS = set(LOC_SECRET4, LOC_SECRET6)

-- "drop bird", "release bird", "free bird": it leaves the cage.
on(VERB_DROP, OBJ_BIRD, function()
  if not carrying(OBJ_BIRD) then return false end
  set_state(OBJ_BIRD, BIRD_UNCAGED)
  if here(OBJ_SNAKE) and state(OBJ_SNAKE) == SNAKE_BLOCKS then
    say(MSG_BIRD_ATTACKS)
    set_state(OBJ_SNAKE, SNAKE_CHASED)
    move(OBJ_SNAKE, NOWHERE)
  elseif DRAGON_ROOMS[room()] and state(OBJ_DRAGON) == DRAGON_BARS then
    say(MSG_BIRD_BURNT)
    move(OBJ_BIRD, NOWHERE)
    return
  else
    say("Dropped.")
  end
  move(OBJ_BIRD, room())
end)

-- Dropping the cage with the bird in it drops the bird, still caged.
on(VERB_DROP, OBJ_CAGE, function()
  if not carrying(OBJ_CAGE) then return false end
  if carrying(OBJ_BIRD) then move(OBJ_BIRD, room()) end
  move(OBJ_CAGE, room())
  say("Dropped.")
end)

------------------------------------------------------------------------
-- The black rod and the fissure: waving the rod on either bank raises
-- (or dissolves) the crystal bridge.

local FISSURE_ROOMS = set(LOC_EASTBANK, LOC_WESTBANK)

on(VERB_WAVE, OBJ_ROD, function()
  if not carrying(OBJ_ROD) then return say(MSG_ARENT_CARRYING) end
  if not FISSURE_ROOMS[room()] then return false end   -- "Nothing happens."
  local now = state(OBJ_FISSURE) == BRIDGED and UNBRIDGED or BRIDGED
  set_state(OBJ_FISSURE, now)
  say(state_line(OBJ_FISSURE, now))
end)

------------------------------------------------------------------------
-- The bottle: fill it with water or oil where there is some, pour it
-- on the plant (water makes it grow - twice to climb it, a third time
-- is too much) or on the rusty door (oil frees the hinges), drink it.

local function bottle_liquid()
  if not carrying(OBJ_BOTTLE) then return nil end
  local s = state(OBJ_BOTTLE)
  if s == WATER_BOTTLE then return "water" end
  if s == OIL_BOTTLE then return "oil" end
  return nil
end

on_both(VERB_FILL, OBJ_BOTTLE, function(_, obj)
  if obj ~= nil and obj ~= OBJ_BOTTLE then return false end
  if not carrying(OBJ_BOTTLE) then return say(MSG_NO_CONTAINER) end
  local liquid = LIQUID[room()]
  if not liquid then return say(MSG_NO_LIQUID) end
  if bottle_liquid() then return say(MSG_BOTTLE_FULL) end
  local s = liquid == "oil" and OIL_BOTTLE or WATER_BOTTLE
  set_state(OBJ_BOTTLE, s)
  say(state_line(OBJ_BOTTLE, s))
end)

on_both(VERB_POUR, OBJ_BOTTLE, function(_, obj)
  if obj ~= nil and obj ~= OBJ_BOTTLE then return false end
  local liquid = bottle_liquid()
  if not liquid then
    if carrying(OBJ_BOTTLE) then return say("Your bottle is empty.") end
    return say(MSG_ARENT_CARRYING)
  end
  set_state(OBJ_BOTTLE, EMPTY_BOTTLE)
  if here(OBJ_PLANT) then
    if liquid == "oil" then return say(MSG_SHAKING_LEAVES) end
    local grown = (state(OBJ_PLANT) + 1) % 3   -- thirsty, bellowing, grown, (over-watered) thirsty
    set_state(OBJ_PLANT, grown)
    say(state_line(OBJ_PLANT, grown))
  elseif here(OBJ_DOOR) then
    local s = liquid == "oil" and DOOR_UNRUSTED or DOOR_RUSTED
    set_state(OBJ_DOOR, s)
    say(state_line(OBJ_DOOR, s))
  else
    say(MSG_GROUND_WET)
  end
end)

-- Drinking from the bottle empties it; at a stream the verb's own reply
-- ("You have taken a drink from the stream...") still applies.
on(VERB_DRINK, nil, function(_, obj)
  if LIQUID[room()] == "water" then return false end
  if obj ~= nil and obj ~= OBJ_BOTTLE then return false end
  if bottle_liquid() ~= "water" then return false end
  set_state(OBJ_BOTTLE, EMPTY_BOTTLE)
  say(state_line(OBJ_BOTTLE, EMPTY_BOTTLE))
end)

------------------------------------------------------------------------
-- The dragon: "attack dragon" - "With what? Your bare hands?" - "yes".
-- The one puzzle that needs ask(): the question and its answer are two
-- turns, and the script simply waits between them.

on_both(VERB_ATTACK, OBJ_DRAGON, function(_, obj)
  if not (DRAGON_ROOMS[room()] or at(OBJ_DRAGON)) then return false end  -- incl. its carcass
  if obj ~= nil and obj ~= OBJ_DRAGON then return false end
  if state(OBJ_DRAGON) ~= DRAGON_BARS then return say(MSG_ALREADY_DEAD) end
  local answer = ask(MSG_BARE_HANDS_QUERY)
  if not answer:match("^%s*y") then return say(MSG_OK_MAN) end
  set_state(OBJ_DRAGON, DRAGON_DEAD)
  say(state_line(OBJ_DRAGON, DRAGON_DEAD))
  -- The carcass and the rug end up in the middle of the canyon, and so
  -- do you; the rug, no longer under a dragon, is a treasure you can take.
  move(OBJ_DRAGON, LOC_SECRET5)
  move(OBJ_RUG, LOC_SECRET5)
  set_state(OBJ_RUG, RUG_FLOOR)
  set_takeable(OBJ_RUG, true)
  set_scenery(OBJ_RUG, false)
  travel(LOC_SECRET5)
end)
