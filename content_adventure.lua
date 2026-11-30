-- content_adventure.lua: Colossal Cave Adventure's game logic.
--
-- A port of open-adventure's actions.c (what each verb does) and the
-- parts of its main.c that act on their own each turn (darkness and
-- the pits, the lamp's batteries, the cave closing, scoring). The world
-- itself - rooms, objects, travel rules, messages - is data, in
-- content_adventure_world.lua, and the spoken introduction and help are
-- content_adventure_intro.lua. Nothing of the game is C any more.
--
-- Each verb is one function here, like the original's: verb(VERB_X,
-- fn) registers it for every object (and none), and fn(obj) gets the
-- object the player named - nil for "take" on its own. resolve() first
-- does what the original's action() does with a noun that isn't simply
-- here: water in the bottle, the dwarves, the second rod.
--
-- The engine side is script.c. The API, briefly:
--   say(text | MSG_x) / ask(question) -> answer / message(MSG_x) -> text
--   here(o) / at(o) / carrying(o) / location(o) / room() / move(o, room)
--   state(o) / set_state(o, n) / state_line(o, n) / state_desc(o, n)
--   also_at(o) / set_also_at(o, room) / seen(o) / set_seen(o, b) / title(o)
--   takeable(o) / set_takeable(o, b) / set_scenery(o, b)
--   room_has(r, tag) / object_has(o, tag) / forced(r)
--   flag(i) / set_flag(i, v) / turns() / pct(n) / carried()
--   travel(room) / moved() / redescribe() / full_description()
--   go_back() / rewind() / game_over() / restart() / random(n) / seed(n)
--   each_turn(fn) (before each command) / after_move(fn) (after each move)
--   noun() / verb_word() / object_word(word) / verb_reply(verb)
--   on(verb, obj, fn) / each_turn(fn) / on_describe / on_move / on_no_exit
--   special(n, fn) (a travel rule written `special = n`)
--   spoken "text"  (a line kept in a table, pre-rendered like say's)
--
-- Messages are said by id wherever the original has one, so the words
-- are open-adventure's and the narration clip already exists.
--
-- Left out, as in the rest of the port: hints, the "brief" setting
-- (descriptions are short after the first visit anyway), objects
-- "stashed" by the endgame, the knives a dwarf leaves behind, saving
-- and resuming by command (the game saves itself every turn). Changed
-- on purpose: lives are unlimited and a death can be undone (die()),
-- and the reservoir's magic word is a real word you can say (zzword()).

local INVENTORY, NOWHERE = INVENTORY, NOWHERE

------------------------------------------------------------------------
-- State the script keeps, in World.flags (saved with the game); 27 is the forest
-- hint's.

FLAG_LIMIT    = 1    -- turns of light left in the lamp (open-adventure's game.limit)
FLAG_LMWARN   = 2    -- warned the lamp is dimming
FLAG_WZDARK   = 3    -- was it dark before this turn's move
FLAG_CLOCK1   = 4    -- turns, once every treasure is found, until the cave starts closing
FLAG_CLOCK2   = 5    -- turns from then until it closes
FLAG_CLOSING  = 6
FLAG_CLOSED   = 7
FLAG_PANIC    = 8    -- tried to leave while it was closing
FLAG_BONUS    = 9    -- how the endgame went: 0 none, 1 splatter, 2 defeat, 3 victory
FLAG_FOOBAR   = 10   -- fee fie foe foo: how far along (negative: one command ago)
FLAG_DETAIL   = 11   -- times "look" has been asked
FLAG_BLOODED  = 12   -- drank the dragon's blood (the bird talks)
FLAG_BIGWORDS = 13   -- has seen the eggs (so a wrong magic word is "start over")
FLAG_ZZWORD   = 14   -- which reservoir word this game uses (1-based)
FLAG_TURNLOSS = 15   -- points lost to the long-game penalties
FLAG_CLUE     = 16   -- took the oyster's clue
FLAG_OBJ      = 17   -- the object of the last command, plus one (the bird hint)
FLAG_HINT_ASKED = 18 -- a hint question was just asked
FLAG_HINTS    = 32   -- 32-41: turns in each hint's rooms; 42-51: hints taken
FLAG_KNIFE    = 26   -- where a dwarf's knife last fell; -1 once they've vanished
FLAG_DWARF_KILLS = 31   -- dwarves axed so far
FLAG_DWARVES  = 64   -- 64-81: each dwarf's room, last room, and whether it's seen you
FLAG_DEATHS, FLAG_LAST_SAFE = 28, 29   -- deaths so far; where your things are left if you die
FLAG_DWARF_LEVEL = 30   -- 0 dormant, 1 armed, 2 just appeared, 3+ in full swing (the original's dflag)

local GAMELIMIT, WARNTIME, FLASHTIME, PANICTIME, BATTERYLIFE = 330, 30, 50, 15, 2500
local INVLIMIT, PIT_KILL_PROB = 7, 35

-- A new game (the World starts with every flag 0; a restored save
-- replaces these afterwards).
set_flag(FLAG_LIMIT, GAMELIMIT)
set_flag(FLAG_CLOCK1, WARNTIME)
set_flag(FLAG_CLOCK2, FLASHTIME)

local function closing() return flag(FLAG_CLOSING) ~= 0 end
local function closed() return flag(FLAG_CLOSED) ~= 0 end

local function set(...)
  local t = {}
  for _, v in ipairs({...}) do t[v] = true end
  return t
end

-- A state change with its line, as open-adventure's state_change().
local function change(o, n)
  set_state(o, n)
  local line = state_line(o, n)
  if line ~= "" then say(line) end
end

-- Fill in a message's blanks: %d and %s in order, and %S - an "s" when
-- the number before it isn't 1 (open-adventure's plural mark).
local function fmt(text, ...)
  local args, i, last = {...}, 0, nil
  return (text:gsub("%%([dsS])", function(c)
    if c == "S" then return last == 1 and "" or "s" end
    i = i + 1
    last = args[i]
    return tostring(args[i])
  end))
end

local function sayf(msg, ...) say(fmt(message(msg), ...)) end

------------------------------------------------------------------------
-- Things about the world the verbs keep asking.

local function liquid()      -- what's in the bottle
  local s = state(OBJ_BOTTLE)
  if s == WATER_BOTTLE then return OBJ_WATER end
  if s == OIL_BOTTLE then return OBJ_OIL end
  return nil
end

local function liquid_here()  -- what this room has to fill it with
  if not room_has(room(), "fluid") then return nil end
  return room_has(room(), "oily") and OBJ_OIL or OBJ_WATER
end

local function dark_here()
  return not room_has(room(), "lit") and (state(OBJ_LAMP) == LAMP_DARK or not here(OBJ_LAMP))
end

local function outside(r) return room_has(r, "above") or room_has(r, "forest") end

-- How many things you're carrying: the bird weighs nothing (it's in
-- the cage).
local function holding()
  local n = 0
  for _, o in ipairs(carried()) do if o ~= OBJ_BIRD then n = n + 1 end end
  return n
end

local GEMS = set(OBJ_EMERALD, OBJ_RUBY, OBJ_AMBER, OBJ_SAPPH)

-- Treasures not yet found: when none are left, the cave starts closing.
local function tally()
  local n = 0
  for o = 0, object_count() - 1 do
    if object_has(o, "treasure") and not seen(o) then n = n + 1 end
  end
  return n
end

-- The words for this game's reservoir magic (see the verb list in the
-- world file: VERB_PART), and the one that works.
local ZZWORDS = { "zephyr", "zircon", "zodiac", "zenith", "quasar", "nimbus", "zigzag", "vortex" }
local function zzword() return ZZWORDS[flag(FLAG_ZZWORD)] or ZZWORDS[1] end

-- What a new game rolls for, right after the dice are seeded (main.c,
-- and the "seed" command): the original draws five letters for its
-- word; Grue draws the same five times, so the dice stay in step with
-- the original's, and lets the first pick a word.
function new_game()
  local first = random(26)
  for _ = 2, 5 do random(26) end
  set_flag(FLAG_ZZWORD, first % #ZZWORDS + 1)
end

set_brevity(5)   -- the long description every fifth visit, as the original

-- The troll at his bridge or away from it, with the "phony troll"
-- (TROLL2, "The troll is nowhere to be seen.") standing in for him
-- while he's gone, as in the original.
local function troll_away()
  move(OBJ_TROLL, NOWHERE)
  set_also_at(OBJ_TROLL, NOWHERE)
  move(OBJ_TROLL2, LOC_SWCHASM)
  set_also_at(OBJ_TROLL2, LOC_NECHASM)
  move(OBJ_CHASM, location(OBJ_CHASM))    -- the original's juggle(): mentioned first
end

local function troll_back()
  move(OBJ_TROLL, LOC_SWCHASM)
  set_also_at(OBJ_TROLL, LOC_NECHASM)
  move(OBJ_TROLL2, NOWHERE)
  set_also_at(OBJ_TROLL2, NOWHERE)
  move(OBJ_CHASM, location(OBJ_CHASM))
end

------------------------------------------------------------------------
-- The three special travel rules (`special = n` in the world file):
-- open-adventure's own, too particular for exit conditions.

-- 1: the narrow passage between the plover room and the alcove. You can
-- take at most the emerald through it (the bird weighs nothing).
special(1, function()
  local n = holding()
  if n > 1 or (n == 1 and not carrying(OBJ_EMERALD)) then
    say(MSG_MUST_DROP)
    return
  end
  travel(room() == LOC_PLOVER and LOC_ALCOVE or LOC_PLOVER)
end)

-- 2: "plover" while carrying the emerald: the magic word won't carry it,
-- so it's dropped where you stand and you're bounced back to this room
-- by way of ">>Foof!<<", empty-handed.
special(2, function()
  move(OBJ_EMERALD, room())
  travel(room() == LOC_Y2 and LOC_FOOF5 or LOC_FOOF6)
end)

-- 3: crossing the troll bridge. Paying him (throwing a treasure) sends
-- him off under the bridge; the first crossing after that is free, but
-- cross back and he steps out and blocks the way until paid again. And
-- the bridge won't take the bear's weight.
special(3, function()
  if state(OBJ_TROLL) == TROLL_PAIDONCE then
    say(state_desc(OBJ_TROLL, TROLL_PAIDONCE))
    set_state(OBJ_TROLL, TROLL_UNPAID)
    troll_back()
    return
  end
  local other = room() == LOC_SWCHASM and LOC_NECHASM or LOC_SWCHASM
  if state(OBJ_TROLL) == TROLL_UNPAID then set_state(OBJ_TROLL, TROLL_PAIDONCE) end
  travel(other)
  if not carrying(OBJ_BEAR) then return end
  set_state(OBJ_CHASM, BRIDGE_WRECKED)
  say(state_line(OBJ_CHASM, BRIDGE_WRECKED))
  set_state(OBJ_TROLL, TROLL_GONE)
  move(OBJ_BEAR, other)
  set_takeable(OBJ_BEAR, false)
  set_state(OBJ_BEAR, BEAR_DEAD)
  set_flag(FLAG_LAST_SAFE, other)     -- your things are left on the far side
  die()
end)

------------------------------------------------------------------------
-- The end: score, rank, and the game is over.

local function score(mode)
  local points, max = 0, 0
  for o = 0, object_count() - 1 do
    if object_has(o, "treasure") then
      local k = 12
      if o == OBJ_CHEST then k = 14 elseif o > OBJ_CHEST then k = 16 end
      if seen(o) then points = points + 2 end
      if location(o) == LOC_BUILDING and seen(o) and state(o) == 0 then points = points + k - 2 end
      max = max + k
    end
  end
  -- The original's three lives are ten points each; lives are unlimited
  -- here, so each death costs ten until there's nothing left to lose.
  points = points + math.max(0, 3 - flag(FLAG_DEATHS)) * 10
  max = max + 30
  if mode == "endgame" then points = points + 4 end
  max = max + 4
  if flag(FLAG_DWARF_LEVEL) ~= 0 then points = points + 25 end
  max = max + 25
  if closing() then points = points + 25 end
  max = max + 25
  if closed() then
    points = points + ({ [0] = 10, 25, 30, 45 })[flag(FLAG_BONUS)]
  end
  max = max + 45
  if location(OBJ_MAGAZINE) == LOC_WITTSEND then points = points + 1 end
  max = max + 1
  points = points + 2
  max = max + 2
  if flag(FLAG_CLUE) ~= 0 then points = points - 10 end
  for i, h in ipairs(HINTS) do
    if flag(FLAG_HINTS + 10 + i - 1) ~= 0 then points = points - h[3] end
  end
  points = points - flag(FLAG_TURNLOSS)
  return points, max
end

-- The game is over: the score, the rank it earns, and goodbye.
function terminate(mode)
  local points, max = score(mode)
  if points + flag(FLAG_TURNLOSS) + 1 >= max and flag(FLAG_TURNLOSS) ~= 0 then say(MSG_TOOK_LONG) end
  sayf(MSG_TOTAL_SCORE, points, max, turns())
  local ranked = false
  for i, c in ipairs(CLASSES) do
    if c[1] >= points then
      say(c[2])
      if i < #CLASSES then
        local next = c[1] + 1 - points
        sayf(MSG_NEXT_HIGHER, next)
      else
        say(MSG_NO_HIGHER)
      end
      ranked = true
      break
    end
  end
  if not ranked then say(MSG_OFF_SCALE) end
  game_over()
end

-- Something woke the dwarves in the repository: the end.
local function dwarves_awaken()
  say(MSG_DWARVES_AWAKEN)
  terminate("endgame")
end

-- Ask until the answer is yes or no (the original takes y, yes, n or
-- no, and says "Please answer the question." to anything else).
local YES, NO = set("y", "yes"), set("n", "no")
function yes_or_no(question, silent)
  local answer = ask(question)
  while true do
    local word = answer:match("^%s*(%S*)"):lower()
    if YES[word] then return true end
    if NO[word] then return false end
    if silent then             -- the dragon's question isn't asked twice
      answer = ask(MSG_PLEASE_ANSWER)
    else
      say(MSG_PLEASE_ANSWER)
      answer = ask(question)
    end
  end
end

------------------------------------------------------------------------
-- Commands: resolving the object, and "what?" when there isn't one.

-- "drop" on its own: "Drop what?" (the word as said).
local current_verb = nil
local function unknown()
  local w = verb_word() or ""
  sayf(MSG_DO_WHAT, w:sub(1, 1):upper() .. w:sub(2))
  if current_verb then expect_object(current_verb) end
end

-- What a verb is about, given the object the engine found here (or
-- nil). A noun that isn't an object here may still mean something: the
-- water in your bottle or the stream, the dwarves, the other black rod,
-- the beanstalk's top. Otherwise "I see no lamp here." and false.
local function resolve(verb, obj)
  local word = noun()
  if word == nil then return nil end
  if obj ~= nil then
    if obj == OBJ_ROD and not here(OBJ_ROD) and here(OBJ_ROD2) then return OBJ_ROD2 end
    return obj
  end
  local o = object_word(word)
  if o == OBJ_DWARF and dwarves_here() > 0 then return o end
  if (o == OBJ_WATER or o == OBJ_OIL) and not closed() and
     ((liquid() == o and here(OBJ_BOTTLE)) or liquid_here() == o) then return o end
  if o == OBJ_OIL and here(OBJ_URN) and state(OBJ_URN) ~= URN_EMPTY then return OBJ_URN end
  if o == OBJ_PLANT and at(OBJ_PLANT2) and state(OBJ_PLANT2) ~= PLANT_THIRSTY then return OBJ_PLANT2 end
  if o == OBJ_ROD and here(OBJ_ROD2) then return OBJ_ROD2 end
  if o == OBJ_KNIFE and flag(FLAG_KNIFE) == room() then   -- a dwarf's knife
    set_flag(FLAG_KNIFE, -1)
    say(MSG_KNIVES_VANISH)
    return false
  end
  if o ~= nil and (verb == VERB_FIND or verb == VERB_INVENTORY) then return o end
  sayf(MSG_NO_SEE, word)
  return false
end

-- Register a verb's function for every object and none. `offers` are
-- objects to register it for by name too, which is what lets "What can
-- I say?" suggest "light lamp" once the lamp is here.
local function verb(verbs, fn, offers)
  local handler = function(v, obj)
    current_verb = v
    local o = resolve(v, obj)
    if o == false then return end
    set_flag(FLAG_OBJ, o and o + 1 or 0)
    return fn(o, v)
  end
  on(verbs, nil, handler)
  for _, o in ipairs(offers or {}) do on(verbs, o, handler) end
end

------------------------------------------------------------------------
-- Take and drop (open-adventure's vcarry and discard).

local FIXED_REPLY = {
  [OBJ_URN] = MSG_URN_NOBUDGE, [OBJ_CAVITY] = MSG_DOUGHNUT_HOLES,
  [OBJ_BLOOD] = MSG_FEW_DROPS, [OBJ_SIGN] = MSG_HAND_PASSTHROUGH,
}

local fill   -- (below; taking water with an empty bottle fills it)

local function carry(obj, v)
  if obj == nil then
    -- "take" on its own: fine if there's exactly one thing here.
    local only, n = nil, 0
    for o = 0, object_count() - 1 do
      if at(o) then only, n = o, n + 1 end
    end
    if n ~= 1 or dwarves_here() > 0 then return unknown() end
    obj = only
  end
  if carrying(obj) then return say(verb_reply(v)) end
  if obj == OBJ_MESSAG then
    say(MSG_REMOVE_MESSAGE)
    return move(OBJ_MESSAG, NOWHERE)
  end
  if not takeable(obj) then
    if obj == OBJ_PLANT then
      return say(state(OBJ_PLANT) == PLANT_THIRSTY and MSG_DEEP_ROOTS or MSG_YOU_JOKING)
    elseif obj == OBJ_BEAR then
      return say(state(OBJ_BEAR) == SITTING_BEAR and MSG_BEAR_CHAINED or MSG_YOU_JOKING)
    elseif obj == OBJ_CHAIN then
      return say(state(OBJ_BEAR) ~= UNTAMED_BEAR and MSG_STILL_LOCKED or MSG_YOU_JOKING)
    elseif obj == OBJ_RUG then
      return say(state(OBJ_RUG) == RUG_HOVER and MSG_RUG_HOVERS or MSG_YOU_JOKING)
    end
    return say(FIXED_REPLY[obj] or MSG_YOU_JOKING)
  end
  if obj == OBJ_WATER or obj == OBJ_OIL then
    if not here(OBJ_BOTTLE) or liquid() ~= obj then
      if not carrying(OBJ_BOTTLE) then return say(MSG_NO_CONTAINER) end
      if state(OBJ_BOTTLE) == EMPTY_BOTTLE then return fill(OBJ_BOTTLE, v) end
      return say(MSG_BOTTLE_FULL)
    end
    obj = OBJ_BOTTLE
  end
  if holding() >= INVLIMIT then return say(MSG_CARRY_LIMIT) end
  if obj == OBJ_BIRD and state(OBJ_BIRD) ~= BIRD_CAGED then
    if state(OBJ_BIRD) == BIRD_FOREST_UNCAGED then
      move(OBJ_BIRD, NOWHERE)
      return say(MSG_BIRD_CRAP)
    end
    if not carrying(OBJ_CAGE) then return say(MSG_CANNOT_CARRY) end
    if carrying(OBJ_ROD) then return say(MSG_BIRD_EVADES) end
    set_state(OBJ_BIRD, BIRD_CAGED)
  end
  if (obj == OBJ_BIRD or obj == OBJ_CAGE) and state(OBJ_BIRD) == BIRD_CAGED then
    move(OBJ_BIRD, INVENTORY)     -- the bird and its cage go together
    move(OBJ_CAGE, INVENTORY)
  end
  move(obj, INVENTORY)
  if GEMS[obj] and state(obj) ~= 0 then   -- out of the cavity
    set_state(obj, 0)
    set_state(OBJ_CAVITY, CAVITY_EMPTY)
  end
  say(MSG_OK_MAN)
end
verb(VERB_CARRY, carry)

-- A gem put in the cavity; the emerald (or ruby) raises (or lowers)
-- the rug that will fly you to the ledge.
local function gem_in_cavity(obj)
  say(MSG_GEM_FITS)
  set_state(obj, 1)
  set_state(OBJ_CAVITY, CAVITY_FULL)
  if here(OBJ_RUG) and ((obj == OBJ_EMERALD and state(OBJ_RUG) ~= RUG_HOVER) or
                        (obj == OBJ_RUBY and state(OBJ_RUG) == RUG_HOVER)) then
    if obj == OBJ_RUBY then say(MSG_RUG_SETTLES)
    elseif carrying(OBJ_RUG) then say(MSG_RUG_WIGGLES)
    else say(MSG_RUG_RISES) end
    if not carrying(OBJ_RUG) or obj == OBJ_RUBY then
      local hover = state(OBJ_RUG) ~= RUG_HOVER
      set_state(OBJ_RUG, hover and RUG_HOVER or RUG_FLOOR)
      set_also_at(OBJ_RUG, hover and LOC_LEDGE or NOWHERE)
      set_takeable(OBJ_RUG, not hover)
    end
  end
  move(obj, room())
end

local function discard(obj, v)
  if obj == nil then return unknown() end
  if obj == OBJ_ROD and not carrying(OBJ_ROD) and carrying(OBJ_ROD2) then obj = OBJ_ROD2 end
  if obj == liquid() then obj = OBJ_BOTTLE end      -- "drop water": the bottle
  if not carrying(obj) then return say(verb_reply(v)) end
  if GEMS[obj] and at(OBJ_CAVITY) and state(OBJ_CAVITY) ~= CAVITY_FULL then
    return gem_in_cavity(obj)
  end
  if obj == OBJ_COINS and here(OBJ_VEND) then
    move(OBJ_COINS, NOWHERE)
    move(OBJ_BATTERY, room())
    return say(state_desc(OBJ_BATTERY, FRESH_BATTERIES))
  end
  if obj == OBJ_BEAR and at(OBJ_TROLL) then
    change(OBJ_TROLL, TROLL_GONE)
    troll_away()
    return move(OBJ_BEAR, room())
  end
  if obj == OBJ_VASE and room() ~= LOC_SOFTROOM then
    change(OBJ_VASE, at(OBJ_PILLOW) and VASE_WHOLE or VASE_DROPPED)
    if state(OBJ_VASE) ~= VASE_WHOLE then set_takeable(OBJ_VASE, false) end
    return move(OBJ_VASE, room())
  end
  if obj == OBJ_CAGE and state(OBJ_BIRD) == BIRD_CAGED then move(OBJ_BIRD, room()) end
  if obj == OBJ_BIRD then
    if at(OBJ_DRAGON) and state(OBJ_DRAGON) == DRAGON_BARS then
      say(MSG_BIRD_BURNT)
      return move(OBJ_BIRD, NOWHERE)
    end
    if here(OBJ_SNAKE) then
      say(MSG_BIRD_ATTACKS)
      if closed() then return dwarves_awaken() end
      move(OBJ_SNAKE, NOWHERE)
      set_state(OBJ_SNAKE, SNAKE_CHASED)
    else
      say(MSG_OK_MAN)
    end
    set_state(OBJ_BIRD, room_has(room(), "forest") and BIRD_FOREST_UNCAGED or BIRD_UNCAGED)
    return move(OBJ_BIRD, room())
  end
  say(MSG_OK_MAN)
  move(obj, room())
end
verb(VERB_DROP, discard)

------------------------------------------------------------------------
-- Lock and unlock: the grate, the bear's chain, the clam and oyster.

local function chain(v)
  if v ~= VERB_LOCK then
    if state(OBJ_BEAR) == UNTAMED_BEAR then return say(MSG_BEAR_BLOCKS) end
    if state(OBJ_CHAIN) == CHAIN_HEAP then return say(MSG_ALREADY_UNLOCKED) end
    set_state(OBJ_CHAIN, CHAIN_HEAP)
    set_takeable(OBJ_CHAIN, true)
    if state(OBJ_BEAR) ~= BEAR_DEAD then
      set_state(OBJ_BEAR, CONTENTED_BEAR)
      set_takeable(OBJ_BEAR, true)     -- it follows you now
    end
    return say(MSG_CHAIN_UNLOCKED)
  end
  if state(OBJ_CHAIN) ~= CHAIN_HEAP then return say(MSG_ALREADY_LOCKED) end
  if room() ~= LOC_BARRENROOM then return say(MSG_NO_LOCKSITE) end
  set_state(OBJ_CHAIN, CHAIN_FIXED)
  if carrying(OBJ_CHAIN) then move(OBJ_CHAIN, room()) end
  set_takeable(OBJ_CHAIN, false)
  say(MSG_CHAIN_LOCKED)
end

local function panic()   -- trying to leave once the cave is closing
  say(MSG_EXIT_CLOSED)
  if flag(FLAG_PANIC) == 0 then set_flag(FLAG_CLOCK2, PANICTIME) end
  set_flag(FLAG_PANIC, 1)
end

local function lock(obj, v)
  if obj == nil then
    if here(OBJ_CLAM) then obj = OBJ_CLAM end
    if here(OBJ_OYSTER) then obj = OBJ_OYSTER end
    if at(OBJ_DOOR) then obj = OBJ_DOOR end
    if at(OBJ_GRATE) then obj = OBJ_GRATE end
    if here(OBJ_CHAIN) then obj = OBJ_CHAIN end
    if obj == nil then return say(MSG_NOTHING_LOCKED) end
  end
  if obj == OBJ_CHAIN then
    if here(OBJ_KEYS) then return chain(v) end
    return say(MSG_NO_KEYS)
  elseif obj == OBJ_GRATE then
    if not here(OBJ_KEYS) then return say(MSG_NO_KEYS) end
    if closing() then return panic() end
    change(OBJ_GRATE, v == VERB_LOCK and GRATE_CLOSED or GRATE_OPEN)
  elseif obj == OBJ_CLAM then
    if v == VERB_LOCK then return say(MSG_HUH_MAN) end
    if carrying(OBJ_CLAM) then return say(MSG_DROP_CLAM) end
    if not carrying(OBJ_TRIDENT) then return say(MSG_CLAM_OPENER) end
    move(OBJ_CLAM, NOWHERE)
    move(OBJ_OYSTER, room())
    move(OBJ_PEARL, LOC_CULDESAC)
    say(MSG_PEARL_FALLS)
  elseif obj == OBJ_OYSTER then
    if v == VERB_LOCK then return say(MSG_HUH_MAN) end
    if carrying(OBJ_OYSTER) then return say(MSG_DROP_OYSTER) end
    if not carrying(OBJ_TRIDENT) then return say(MSG_OYSTER_OPENER) end
    say(MSG_OYSTER_OPENS)
  elseif obj == OBJ_DOOR then
    say(state(OBJ_DOOR) == DOOR_UNRUSTED and MSG_OK_MAN or MSG_RUSTY_DOOR)
  elseif obj == OBJ_CAGE then
    say(MSG_NO_LOCK)
  elseif obj == OBJ_KEYS then
    say(MSG_CANNOT_UNLOCK)
  else
    say(verb_reply(v))
  end
end
verb({VERB_UNLOCK, VERB_LOCK}, lock, {OBJ_GRATE, OBJ_CHAIN, OBJ_CLAM, OBJ_OYSTER})

------------------------------------------------------------------------
-- Light: the lamp (with its batteries) and the urn.

verb(VERB_LIGHT, function(obj, v)
  if obj == nil then
    local n = 0
    if here(OBJ_LAMP) and state(OBJ_LAMP) == LAMP_DARK and flag(FLAG_LIMIT) >= 0 then obj, n = OBJ_LAMP, n + 1 end
    if here(OBJ_URN) and state(OBJ_URN) == URN_DARK then obj, n = OBJ_URN, n + 1 end
    if n ~= 1 then return unknown() end
  end
  if obj == OBJ_URN then
    change(OBJ_URN, state(OBJ_URN) == URN_EMPTY and URN_EMPTY or URN_LIT)
  elseif obj == OBJ_LAMP then
    if flag(FLAG_LIMIT) < 0 then return say(MSG_LAMP_OUT) end
    change(OBJ_LAMP, LAMP_BRIGHT)
    if flag(FLAG_WZDARK) ~= 0 then redescribe() end   -- you can see where you are now
  else
    say(verb_reply(v))
  end
end, {OBJ_LAMP, OBJ_URN})

verb(VERB_EXTINGUISH, function(obj, v)
  if obj == nil then
    if here(OBJ_LAMP) and state(OBJ_LAMP) == LAMP_BRIGHT then obj = OBJ_LAMP end
    if here(OBJ_URN) and state(OBJ_URN) == URN_LIT then obj = OBJ_URN end
    if obj == nil then return unknown() end
  end
  if obj == OBJ_URN then
    if state(OBJ_URN) ~= URN_EMPTY then change(OBJ_URN, URN_DARK)
    else say(state_line(OBJ_URN, URN_DARK)) end
  elseif obj == OBJ_LAMP then
    change(OBJ_LAMP, LAMP_DARK)
    if dark_here() then say(MSG_PITCH_DARK) end
  elseif obj == OBJ_DRAGON or obj == OBJ_VOLCANO then
    say(MSG_BEYOND_POWER)
  else
    say(verb_reply(v))
  end
end, {OBJ_LAMP, OBJ_URN})

------------------------------------------------------------------------
-- Wave: the black rod at the fissure (the crystal bridge), or at the
-- bird on the steps (the jade necklace).

verb(VERB_WAVE, function(obj, v)
  if obj == nil then return unknown() end
  if obj ~= OBJ_ROD or not carrying(obj) or
     (not here(OBJ_BIRD) and (closing() or not at(OBJ_FISSURE))) then
    if not carrying(obj) and (obj ~= OBJ_ROD or not carrying(OBJ_ROD2)) then
      return say(MSG_ARENT_CARRYING)
    end
    return say(verb_reply(v))
  end
  -- (In the repository the caged birds are "stashed", which the
  -- original's check doesn't count as caged.)
  local caged = state(OBJ_BIRD) == BIRD_CAGED and not (closed() and scenery(OBJ_BIRD))
  local fly = caged and MSG_CAGE_FLY or MSG_FREE_FLY
  if state(OBJ_BIRD) == BIRD_UNCAGED and room() == location(OBJ_STEPS) and not seen(OBJ_JADE) then
    move(OBJ_JADE, room())
    set_seen(OBJ_JADE, true)
    return say(MSG_NECKLACE_FLY)
  end
  if closed() then
    say(fly)
    return dwarves_awaken()
  end
  if closing() or not at(OBJ_FISSURE) then return say(fly) end
  if here(OBJ_BIRD) then say(fly) end
  change(OBJ_FISSURE, state(OBJ_FISSURE) == BRIDGED and UNBRIDGED or BRIDGED)
end, {OBJ_ROD})

------------------------------------------------------------------------
-- Fill, pour, drink: the bottle, the urn, the vase, the plant, the door.

fill = function(obj, v)
  if obj == OBJ_VASE then
    if liquid_here() == nil then return say(MSG_FILL_INVALID) end
    if not carrying(OBJ_VASE) then return say(MSG_ARENT_CARRYING) end
    say(MSG_SHATTER_VASE)
    set_state(OBJ_VASE, VASE_BROKEN)
    set_takeable(OBJ_VASE, false)
    return move(OBJ_VASE, room())
  end
  if obj == OBJ_URN then
    if state(OBJ_URN) ~= URN_EMPTY then return say(MSG_FULL_URN) end
    if not here(OBJ_BOTTLE) then return say(MSG_FILL_INVALID) end
    local l = liquid()
    if l == OBJ_WATER then
      set_state(OBJ_BOTTLE, EMPTY_BOTTLE)
      return say(MSG_WATER_URN)
    elseif l == OBJ_OIL then
      set_state(OBJ_URN, URN_DARK)
      set_state(OBJ_BOTTLE, EMPTY_BOTTLE)
      return say(MSG_OIL_URN)
    end
    return say(MSG_FILL_INVALID)
  end
  if obj ~= nil and obj ~= OBJ_BOTTLE then return say(verb_reply(v)) end
  if obj == nil and not here(OBJ_BOTTLE) then return unknown() end
  if here(OBJ_URN) and state(OBJ_URN) ~= URN_EMPTY then return say(MSG_URN_NOPOUR) end
  if liquid() then return say(MSG_BOTTLE_FULL) end
  local l = liquid_here()
  if l == nil then return say(MSG_NO_LIQUID) end
  change(OBJ_BOTTLE, l == OBJ_OIL and OIL_BOTTLE or WATER_BOTTLE)
end
verb(VERB_FILL, fill, {OBJ_BOTTLE})

verb(VERB_POUR, function(obj, v)
  local named = obj
  if obj == OBJ_BOTTLE or obj == nil then obj = liquid() end
  if obj == nil then
    -- An empty bottle: the original asks "Bottle what?" (its quirk).
    if named == OBJ_BOTTLE then
      local w = noun() or ""
      sayf(MSG_DO_WHAT, w:sub(1, 1):upper() .. w:sub(2))
      return
    end
    return unknown()
  end
  if not (carrying(OBJ_BOTTLE) and liquid() == obj) then return say(verb_reply(v)) end
  if obj ~= OBJ_OIL and obj ~= OBJ_WATER then return say(MSG_CANT_POUR) end
  if here(OBJ_URN) and state(OBJ_URN) == URN_EMPTY then return fill(OBJ_URN, v) end
  set_state(OBJ_BOTTLE, EMPTY_BOTTLE)
  if not (at(OBJ_PLANT) or at(OBJ_DOOR)) then return say(MSG_GROUND_WET) end
  if not at(OBJ_DOOR) then
    if obj == OBJ_WATER then
      -- thirsty, bellowing, grown - and over-watered, back to thirsty
      change(OBJ_PLANT, (state(OBJ_PLANT) + 1) % 3)
      set_state(OBJ_PLANT2, state(OBJ_PLANT))
      return moved()
    end
    return say(MSG_SHAKING_LEAVES)
  end
  change(OBJ_DOOR, obj == OBJ_OIL and DOOR_UNRUSTED or DOOR_RUSTED)
end, {OBJ_BOTTLE})

verb(VERB_DRINK, function(obj, v)
  if obj == nil and liquid_here() ~= OBJ_WATER and (liquid() ~= OBJ_WATER or not here(OBJ_BOTTLE)) then
    return unknown()
  end
  if obj == OBJ_BLOOD then
    move(OBJ_BLOOD, NOWHERE)
    change(OBJ_DRAGON, DRAGON_BLOODLESS)
    return set_flag(FLAG_BLOODED, 1)
  end
  if obj ~= nil and obj ~= OBJ_WATER then return say(MSG_RIDICULOUS_ATTEMPT) end
  if liquid() == OBJ_WATER and here(OBJ_BOTTLE) then
    return change(OBJ_BOTTLE, EMPTY_BOTTLE)
  end
  say(verb_reply(v))
end)

------------------------------------------------------------------------
-- Attack, and the dragon's question.

local function attack(obj, v)
  if obj == nil then
    local changes = 0
    if dwarves_here() > 0 then obj, changes = OBJ_DWARF, changes + 1 end
    if here(OBJ_SNAKE) then obj, changes = OBJ_SNAKE, changes + 1 end
    if at(OBJ_DRAGON) and state(OBJ_DRAGON) == DRAGON_BARS then obj, changes = OBJ_DRAGON, changes + 1 end
    if at(OBJ_TROLL) then obj, changes = OBJ_TROLL, changes + 1 end
    if at(OBJ_OGRE) then obj, changes = OBJ_OGRE, changes + 1 end
    if here(OBJ_BEAR) and state(OBJ_BEAR) == UNTAMED_BEAR then obj, changes = OBJ_BEAR, changes + 1 end
    if obj == nil then   -- lesser targets: not by throwing the axe
      if here(OBJ_BIRD) and v ~= VERB_THROW then obj, changes = OBJ_BIRD, changes + 1 end
      if here(OBJ_VEND) and v ~= VERB_THROW then obj, changes = OBJ_VEND, changes + 1 end
      if here(OBJ_CLAM) or here(OBJ_OYSTER) then obj, changes = OBJ_CLAM, changes + 1 end
    end
    if changes >= 2 then return unknown() end
  end

  if obj == OBJ_BIRD then
    if closed() then return say(MSG_UNHAPPY_BIRD) end
    move(OBJ_BIRD, NOWHERE)
    return say(MSG_BIRD_DEAD)
  elseif obj == OBJ_VEND then
    return change(OBJ_VEND, state(OBJ_VEND) == VEND_BLOCKS and VEND_UNBLOCKS or VEND_BLOCKS)
  elseif obj == OBJ_BEAR then
    local s = state(OBJ_BEAR)
    if s == UNTAMED_BEAR then return say(MSG_BEAR_HANDS) end
    if s == BEAR_DEAD then return say(MSG_ALREADY_DEAD) end
    return say(MSG_BEAR_CONFUSED)
  elseif obj == OBJ_DRAGON and state(OBJ_DRAGON) == DRAGON_BARS then
    -- "With what?  Your bare hands?" - and if you insist, you win.
    if not yes_or_no(MSG_BARE_HANDS_QUERY, true) then
      say(MSG_NASTY_DRAGON)
      return moved()
    end
    change(OBJ_DRAGON, DRAGON_DEAD)
    set_state(OBJ_RUG, RUG_FLOOR)
    set_also_at(OBJ_DRAGON, NOWHERE)
    set_also_at(OBJ_RUG, NOWHERE)
    set_takeable(OBJ_RUG, true)
    set_scenery(OBJ_RUG, false)
    move(OBJ_DRAGON, LOC_SECRET5)
    move(OBJ_RUG, LOC_SECRET5)
    move(OBJ_BLOOD, LOC_SECRET5)
    for o = 0, object_count() - 1 do    -- everything by the dragon ends up with it
      local l = location(o)
      if l == LOC_SECRET4 or l == LOC_SECRET6 then move(o, LOC_SECRET5) end
    end
    return travel(LOC_SECRET5)
  elseif obj == OBJ_OGRE then
    say(MSG_OGRE_DODGE)
    if dwarves_here() == 0 then return end
    say(MSG_KNIFE_THROWN)
    move(OBJ_OGRE, NOWHERE)
    return say(scatter_dwarves(LOC_LONGWEST) > 1 and MSG_OGRE_PANIC1 or MSG_OGRE_PANIC2)
  elseif obj == nil then
    return say(MSG_NO_TARGET)
  elseif obj == OBJ_CLAM or obj == OBJ_OYSTER then
    return say(MSG_SHELL_IMPERVIOUS)
  elseif obj == OBJ_SNAKE then
    return say(MSG_SNAKE_WARNING)
  elseif obj == OBJ_DWARF then
    if closed() then return dwarves_awaken() end
    return say(MSG_BARE_HANDS_QUERY)
  elseif obj == OBJ_DRAGON then
    return say(MSG_ALREADY_DEAD)
  elseif obj == OBJ_TROLL then
    return say(MSG_ROCKY_TROLL)
  end
  say(verb_reply(v))
end
verb(VERB_ATTACK, attack, {OBJ_DRAGON, OBJ_SNAKE, OBJ_BEAR, OBJ_TROLL, OBJ_OGRE})

------------------------------------------------------------------------
-- Throw: a treasure to the troll, food to the bear, the axe at a dwarf
-- (or the dragon, troll, ogre, bear); anything else is dropped.

verb(VERB_THROW, function(obj, v)
  if obj == nil then return unknown() end
  if not carrying(obj) and not (obj == liquid() and carrying(OBJ_BOTTLE)) then
    return say(verb_reply(v))
  end
  if object_has(obj, "treasure") and at(OBJ_TROLL) then   -- the toll
    move(obj, NOWHERE)
    troll_away()
    return say(MSG_TROLL_SATISFIED)
  end
  if obj == OBJ_FOOD and here(OBJ_BEAR) then return feed_bear() end
  if obj ~= OBJ_AXE then return discard(obj, VERB_DROP) end
  local function axe_lands(msg)
    say(msg)
    move(OBJ_AXE, room())
    moved()
  end
  if dwarf_here() then return axe_lands(axe_at_dwarf()) end
  if at(OBJ_DRAGON) and state(OBJ_DRAGON) == DRAGON_BARS then return axe_lands(MSG_DRAGON_SCALES) end
  if at(OBJ_TROLL) then return axe_lands(MSG_TROLL_RETURNS) end
  if at(OBJ_OGRE) then return axe_lands(MSG_OGRE_DODGE) end
  if here(OBJ_BEAR) and state(OBJ_BEAR) == UNTAMED_BEAR then
    -- This'll teach him to throw the axe at the bear!
    move(OBJ_AXE, room())
    set_takeable(OBJ_AXE, false)
    move(OBJ_BEAR, location(OBJ_BEAR))   -- the original's juggle(): the bear first
    return change(OBJ_AXE, AXE_LOST)
  end
  attack(nil, v)
end)

------------------------------------------------------------------------
-- Feed and eat: the bear's food, mostly.

function feed_bear()
  if state(OBJ_BEAR) == BEAR_DEAD then return say(MSG_RIDICULOUS_ATTEMPT) end
  if state(OBJ_BEAR) ~= UNTAMED_BEAR then return say(verb_reply(VERB_FEED)) end
  if not here(OBJ_FOOD) then return say(MSG_NOTHING_EDIBLE) end
  move(OBJ_FOOD, NOWHERE)
  set_takeable(OBJ_AXE, true)       -- the bear lets go of the axe
  set_state(OBJ_AXE, AXE_HERE)
  change(OBJ_BEAR, SITTING_BEAR)
end

verb(VERB_FEED, function(obj, v)
  if obj == nil then return unknown() end
  if obj == OBJ_BIRD then return say(MSG_BIRD_PINING) end
  if obj == OBJ_DRAGON then
    return say(state(OBJ_DRAGON) ~= DRAGON_BARS and MSG_RIDICULOUS_ATTEMPT or MSG_NOTHING_EDIBLE)
  end
  if obj == OBJ_SNAKE then
    if not closed() and here(OBJ_BIRD) then
      move(OBJ_BIRD, NOWHERE)
      return say(MSG_BIRD_DEVOURED)
    end
    return say(MSG_NOTHING_EDIBLE)
  end
  if obj == OBJ_TROLL then return say(MSG_TROLL_VICES) end
  if obj == OBJ_DWARF then
    if not here(OBJ_FOOD) then return say(verb_reply(v)) end
    set_flag(FLAG_DWARF_LEVEL, flag(FLAG_DWARF_LEVEL) + 2)
    return say(MSG_REALLY_MAD)
  end
  if obj == OBJ_BEAR then return feed_bear() end
  if obj == OBJ_OGRE then
    return say(here(OBJ_FOOD) and MSG_OGRE_FULL or verb_reply(v))
  end
  say(MSG_AM_GAME)
end, {OBJ_BEAR})

local INEDIBLE = set(OBJ_BIRD, OBJ_SNAKE, OBJ_CLAM, OBJ_OYSTER, OBJ_DWARF, OBJ_DRAGON,
                     OBJ_TROLL, OBJ_BEAR, OBJ_OGRE)

verb(VERB_EAT, function(obj, v)
  if obj == nil then
    if not here(OBJ_FOOD) then return unknown() end
    obj = OBJ_FOOD
  end
  if obj == OBJ_FOOD then
    move(OBJ_FOOD, NOWHERE)
    return say(MSG_THANKS_DELICIOUS)
  end
  if INEDIBLE[obj] then return say(MSG_LOST_APPETITE) end
  say(verb_reply(v))
end)

------------------------------------------------------------------------
-- Break, wake, rub, find, fly.

verb(VERB_BREAK, function(obj, v)
  if obj == nil then return unknown() end
  if obj == OBJ_MIRROR then
    if not closed() then return say(MSG_TOO_FAR) end
    change(OBJ_MIRROR, MIRROR_BROKEN)
    return dwarves_awaken()
  end
  if obj == OBJ_VASE and state(OBJ_VASE) == VASE_WHOLE then
    if carrying(OBJ_VASE) then move(OBJ_VASE, room()) end
    change(OBJ_VASE, VASE_BROKEN)
    return set_takeable(OBJ_VASE, false)
  end
  say(verb_reply(v))
end, {OBJ_VASE})

verb(VERB_WAKE, function(obj, v)
  if obj == nil then return unknown() end
  if obj ~= OBJ_DWARF or not closed() then return say(verb_reply(v)) end
  say(MSG_PROD_DWARF)
  dwarves_awaken()
end)

verb(VERB_RUB, function(obj, v)
  if obj == nil then return unknown() end
  if obj == OBJ_URN and state(OBJ_URN) == URN_LIT then
    move(OBJ_URN, NOWHERE)
    move(OBJ_AMBER, room())
    set_state(OBJ_AMBER, AMBER_IN_ROCK)
    set_seen(OBJ_AMBER, true)
    move(OBJ_CAVITY, room())
    return say(MSG_URN_GENIES)
  end
  if obj ~= OBJ_LAMP then return say(MSG_PECULIAR_NOTHING) end
  say(verb_reply(v))
end, {OBJ_URN})

local function find(obj, v)
  if obj == nil then return unknown() end
  if carrying(obj) then return say(MSG_ALREADY_CARRYING) end
  if closed() then return say(MSG_NEEDED_NEARBY) end
  if at(obj) or (liquid() == obj and at(OBJ_BOTTLE)) or obj == liquid_here() or
     (obj == OBJ_DWARF and dwarves_here() > 0) then
    return say(MSG_YOU_HAVEIT)
  end
  say(verb_reply(v))
end
verb(VERB_FIND, find)

verb(VERB_FLY, function(obj, v)
  if obj == nil then
    if not here(OBJ_RUG) then return say(MSG_FLAP_ARMS) end
    if state(OBJ_RUG) ~= RUG_HOVER then return say(MSG_RUG_NOTHING2) end
    obj = OBJ_RUG
  end
  if obj ~= OBJ_RUG then return say(verb_reply(v)) end
  if state(OBJ_RUG) ~= RUG_HOVER then return say(MSG_RUG_NOTHING1) end
  if room() == LOC_CLIFF then
    say(MSG_RUG_GOES)
    travel(LOC_LEDGE)
  elseif room() == LOC_LEDGE then
    say(MSG_RUG_RETURNS)
    travel(LOC_CLIFF)
  else
    say(MSG_NOTHING_HAPPENS)
  end
end, {OBJ_RUG})

------------------------------------------------------------------------
-- Inventory, read, listen.

verb(VERB_INVENTORY, function(obj, v)
  if obj ~= nil then return find(obj, v) end
  local empty = true
  for _, o in ipairs(carried()) do
    if o ~= OBJ_BEAR then
      if empty then say(MSG_NOW_HOLDING) end
      empty = false
      say(title(o))
      if o == OBJ_BOTTLE and liquid() then say(title(liquid())) end   -- "Water in the bottle"
    end
  end
  if carrying(OBJ_BEAR) then say(MSG_TAME_BEAR) end
  if empty then say(MSG_NO_CARRY) end
end)

verb(VERB_READ, function(obj, v)
  if obj == nil then
    local only, n = nil, 0
    for o = 0, object_count() - 1 do
      if here(o) and TEXTS[o] then only, n = o, n + 1 end
    end
    if n ~= 1 or dark_here() then return unknown() end
    obj = only
  end
  if dark_here() then return sayf(MSG_NO_SEE, noun() or "it") end
  if obj == OBJ_OYSTER then
    if not carrying(OBJ_OYSTER) or not closed() then return say(MSG_DONT_UNDERSTAND) end
    if flag(FLAG_CLUE) == 0 then
      local answer = ask(MSG_CLUE_QUERY)
      if answer:match("^%s*y") then
        set_flag(FLAG_CLUE, 1)
        return say(MSG_WAYOUT_CLUE)
      end
      return say(MSG_OK_MAN)
    end
    return say(SOUNDS[OBJ_OYSTER][1])
  end
  local text = TEXTS[obj] and TEXTS[obj][state(obj)]
  if not text or not seen(obj) then return say(verb_reply(v)) end
  say(text)
end, {OBJ_MAGAZINE, OBJ_13, OBJ_MESSAG})

verb(VERB_LISTEN, function(obj, v)
  if obj ~= nil then return say(verb_reply(v)) end
  local heard = false
  if ROOM_SOUNDS[room()] then
    say(ROOM_SOUNDS[room()])
    heard = true
  end
  if not LOUD[room()] then
    for o = 0, object_count() - 1 do
      if here(o) and SOUNDS[o] and seen(o) and not (closed() and scenery(o)) then
        local s = state(o)
        if o == OBJ_BIRD then s = s + 3 * flag(FLAG_BLOODED) end
        local msg = SOUNDS[o][s]
        if msg then
          say(fmt(message(msg), zzword():upper()))
          heard = true
          if o == OBJ_BIRD and s == 5 then move(OBJ_BIRD, NOWHERE) end  -- it flies home
        end
      end
    end
  end
  if not heard then say(MSG_ALL_SILENT) end
end)

------------------------------------------------------------------------
-- Magic words: fee fie foe foo (the eggs), and the reservoir's.

local BIG = { fee = 1, fie = 2, foe = 3, foo = 4, fum = 5 }

local function bigwords(word)
  local id, at_ = BIG[word], math.abs(flag(FLAG_FOOBAR))
  if at_ == 0 and id ~= 1 then return say(MSG_NOTHING_HAPPENS) end
  if id == at_ + 1 and id <= 4 then
    if id ~= 4 then
      set_flag(FLAG_FOOBAR, id)
      return say(MSG_OK_MAN)
    end
    set_flag(FLAG_FOOBAR, 0)
    if location(OBJ_EGGS) == LOC_GIANTROOM or (carrying(OBJ_EGGS) and room() == LOC_GIANTROOM) then
      return say(MSG_NOTHING_HAPPENS)
    end
    -- Stealing the eggs back from the troll means paying him again.
    if location(OBJ_EGGS) == NOWHERE and location(OBJ_TROLL) == NOWHERE and
       state(OBJ_TROLL) == TROLL_UNPAID then
      set_state(OBJ_TROLL, TROLL_PAIDONCE)
    end
    if here(OBJ_EGGS) then say(state_desc(OBJ_EGGS, EGGS_VANISHED))
    elseif room() == LOC_GIANTROOM then say(state_desc(OBJ_EGGS, EGGS_HERE))
    else say(state_desc(OBJ_EGGS, EGGS_DONE)) end
    return move(OBJ_EGGS, LOC_GIANTROOM)
  end
  say(flag(FLAG_BIGWORDS) ~= 0 and MSG_START_OVER or MSG_WELL_POINTLESS)
  set_flag(FLAG_FOOBAR, 0)
end

for word, _ in pairs(BIG) do
  verb(_G["VERB_" .. word:upper()], function() bigwords(word) end)
end

local function reservoir()
  if verb_word() ~= zzword() and noun() ~= zzword() then return say(MSG_NOTHING_HAPPENS) end
  if not at(OBJ_RESER) and room() ~= LOC_RESBOTTOM then return say(MSG_NOTHING_HAPPENS) end
  change(OBJ_RESER, state(OBJ_RESER) == WATERS_PARTED and WATERS_UNPARTED or WATERS_PARTED)
  if at(OBJ_RESER) then return end
  -- At the bottom when the waters close over you.
  say(MSG_NOT_BRIGHT)
  travel(LOC_NOWHERE)
end
on(VERB_PART, nil, reservoir)

-- "say xyzzy", "say fee": the engine carries out the second word
-- itself (a verb after a verb); anything else is just said.
on(VERB_SAY, nil, function()
  local word = noun()
  if word == nil then return unknown() end
  sayf(MSG_OKEY_DOKEY, word)
end)

-- "quit": are you sure? - and the score.
on(VERB_QUIT, nil, function()
  if noun() then return say(verb_reply(VERB_QUIT)) end
  local yes = yes_or_no(MSG_REALLY_QUIT)
  say(MSG_OK_MAN)
  if yes then terminate("quitgame") end
end)

-- "restart" (or "start over"): a new game, from the very beginning -
-- the intro, the end of the road, new dice. In the original "restart"
-- is another word for "resume" (a game saved to a file), which Grue
-- doesn't need: it saves itself as it goes. So "restart" starts over,
-- and "resume" keeps the original's reply.
on(VERB_RESUME, nil, function()
  if not (verb_word() or ""):match("^rest") then return false end
  if yes_or_no("Do you really want to start over?") then
    say("Starting over.")
    restart()
  else
    say(MSG_OK_MAN)
  end
end)

------------------------------------------------------------------------
-- The rest of the verbs.

verb(VERB_NOTHING, function() say(MSG_OK_MAN) end)

verb(VERB_TAME, function(obj, v)
  if obj == nil then return unknown() end
  say(verb_reply(v))
end)

-- "go north" moves (the engine does that when this declines); "go" on
-- its own is the verb's reply.
on(VERB_GO, nil, function()
  if noun() then return false end
  say(verb_reply(VERB_GO))
end)

verb(VERB_BLAST, function()
  if not seen(OBJ_ROD2) or not closed() then return say(MSG_REQUIRES_DYNAMITE) end
  if here(OBJ_ROD2) then
    set_flag(FLAG_BONUS, 1)
    say(MSG_SPLATTER_MESSAGE)
  elseif room() == LOC_NE then
    set_flag(FLAG_BONUS, 2)
    say(MSG_DEFEAT_MESSAGE)
  else
    set_flag(FLAG_BONUS, 3)
    say(MSG_VICTORY_MESSAGE)
  end
  terminate("endgame")
end)

verb(VERB_SCORE, function()
  local points, max = score("scoregame")
  sayf(MSG_GARNERED_POINTS, points, max, turns())
end)

verb(VERB_BRIEF, function()
  set_brevity(10000)
  set_flag(FLAG_DETAIL, 3)
  say(MSG_BRIEF_CONFIRM)
end)

-- "look": the original's apology for having nothing more to add, the
-- first few times, then the full description. Looking around also
-- means you won't stumble into a pit while staring into the gloom.
on(VERB_LOOK, nil, function()
  if flag(FLAG_DETAIL) < 3 then say(MSG_NO_MORE_DETAIL) end
  set_flag(FLAG_DETAIL, flag(FLAG_DETAIL) + 1)
  set_flag(FLAG_WZDARK, 0)
  full_description()
  moved()
end)

-- The original's "seed" (set the dice - how its tests replay a game)
-- and "waste" (burn lamp time).
on(VERB_SEED, nil, function()
  local n = tonumber(noun() or "")
  if not n then
    say(MSG_NUMERIC_REQUIRED)
    return redescribe()
  end
  say(fmt(verb_reply(VERB_SEED), n))
  seed(n)
  new_game()
  add_turns(-1)
  redescribe()
end)

on(VERB_WASTE, nil, function()
  local n = tonumber(noun() or "")
  if not n then
    say(MSG_NUMERIC_REQUIRED)
    return redescribe()
  end
  set_flag(FLAG_LIMIT, flag(FLAG_LIMIT) - n)
  say(fmt(verb_reply(VERB_WASTE), flag(FLAG_LIMIT)))
  redescribe()
end)

-- "enter stream", "enter water": not a way in.
on(VERB_ENTER, nil, function()
  local word = noun()
  if word ~= "stream" and word ~= "water" then return false end
  say(liquid_here() == OBJ_WATER and MSG_FEET_WET or MSG_WHERE_QUERY)
end)

------------------------------------------------------------------------
-- Commands the original reads differently (its preprocess_command):
-- "water plant" / "oil door" mean pouring it; "cage bird" is catching
-- it; "grate" on its own is the way to the grate.

local GRATE_ABOVE = set(LOC_START, LOC_VALLEY, LOC_SLIT)
local GRATE_BELOW = set(LOC_COBBLE, LOC_DEBRIS, LOC_AWKWARD, LOC_BIRDCHAMBER, LOC_PITTOP)

on_reword(function(w1, w2)
  if w1 == "start" and w2 == "over" then return "restart" end
  local o1, o2 = object_word(w1), w2 and object_word(w2)
  if (o1 == OBJ_WATER or o1 == OBJ_OIL) and (o2 == OBJ_PLANT or o2 == OBJ_DOOR) and at(o2) then
    return "pour " .. w1
  end
  if o1 == OBJ_CAGE and o2 == OBJ_BIRD and here(OBJ_CAGE) and here(OBJ_BIRD) then
    return "take bird"
  end
  if o1 == OBJ_GRATE and not w2 then
    if GRATE_ABOVE[room()] then return "depression" end
    if GRATE_BELOW[room()] then return "entrance" end
  end
  return nil
end)

------------------------------------------------------------------------
-- Ways of moving that go nowhere from here: the original's replies.

local COMPASS = set(VERB_EAST, VERB_WEST, VERB_NORTH, VERB_SOUTH, VERB_NE, VERB_NW,
                    VERB_SE, VERB_SW, VERB_UP, VERB_DOWN)

on_no_exit(function(v)
  if COMPASS[v] then say(MSG_BAD_DIRECTION)
  elseif v == VERB_FORWARD then say(MSG_UNSURE_FACING)
  elseif v == VERB_OUTSIDE or v == VERB_INSIDE then say(MSG_NO_INOUT_HERE)
  elseif v == VERB_XYZZY or v == VERB_PLUGH then say(MSG_NOTHING_HAPPENS)
  elseif v == VERB_CRAWL then say(MSG_WHICH_WAY)
  elseif v == VERB_CAVE then
    say((outside(room()) and room() ~= LOC_GRATE) and MSG_FOLLOW_STREAM or MSG_NEED_DETAIL)
  else say(MSG_CANT_APPLY) end
  return true
end)

------------------------------------------------------------------------
-- Describing a room: darkness, and things only the first sight does.

on_describe(function(r, stage)
  if stage == 1 then          -- after the room's own text
    if r == LOC_Y2 and pct(25) and not closing() then say(MSG_SAYS_PLUGH) end
    return false
  end
  if carrying(OBJ_BEAR) then say(MSG_TAME_BEAR) end
  if not forced(r) and r == room() and dark_here() then
    say(MSG_PITCH_DARK)
    if r == LOC_Y2 and pct(25) and not closing() then say(MSG_SAYS_PLUGH) end
    return true
  end
  -- The steps lead down from the pit's top and up from the Hall of
  -- Mists, and can't be seen at all while you carry the gold up them.
  set_state(OBJ_STEPS, r == also_at(OBJ_STEPS) and STEPS_UP or STEPS_DOWN)
  set_scenery(OBJ_STEPS, carrying(OBJ_NUGGET))
  -- First sights: the rug is under the dragon, the chain on the bear.
  if at(OBJ_RUG) and not seen(OBJ_RUG) and state(OBJ_DRAGON) == DRAGON_BARS then
    set_state(OBJ_RUG, RUG_DRAGON)
  end
  if at(OBJ_CHAIN) and not seen(OBJ_CHAIN) and state(OBJ_CHAIN) == CHAIN_HEAP then
    set_state(OBJ_CHAIN, CHAINING_BEAR)
  end
  if at(OBJ_EGGS) then set_flag(FLAG_BIGWORDS, 1) end
  return false
end)

------------------------------------------------------------------------
-- Things lie on the floor indoors and on the ground outside (the
-- original rewrites every "floor" it speaks out of doors).

local function indoors(r) return not outside(r) or r == LOC_BUILDING end

on_object_text(function(_, text)
  if indoors(room()) then return nil end
  local s, n = text:gsub("floor([ .])", "ground%1")
  return n > 0 and s or nil
end)

-- Every command: the original notices when you keep saying "go".
FLAG_IGO = 25
each_turn(function()
  if verb_word() == "go" and noun() then
    set_flag(FLAG_IGO, flag(FLAG_IGO) + 1)
    if flag(FLAG_IGO) == 10 then say(MSG_GO_UNNEEDED) end
  end
end)

------------------------------------------------------------------------
-- Moving: no way out of the cave once it's closing.

on_move(function(from, to)
  if closing() and to ~= LOC_NOWHERE and outside(to) then
    panic()
    return false
  end
  if dwarf_blocks(to) == 1 then        -- one who's seen you came from there
    say(MSG_DWARF_BLOCK)
    return false
  end
  return nil
end)

------------------------------------------------------------------------
-- The lamp's batteries (open-adventure's lampcheck).

local function lampcheck()
  local limit = flag(FLAG_LIMIT)
  if state(OBJ_LAMP) == LAMP_BRIGHT then limit = limit - 1 end
  if limit <= WARNTIME then
    if here(OBJ_BATTERY) and state(OBJ_BATTERY) == FRESH_BATTERIES and here(OBJ_LAMP) then
      say(MSG_REPLACE_BATTERIES)
      set_state(OBJ_BATTERY, DEAD_BATTERIES)
      limit = limit + BATTERYLIFE
      set_flag(FLAG_LMWARN, 0)
    elseif flag(FLAG_LMWARN) == 0 and here(OBJ_LAMP) then
      set_flag(FLAG_LMWARN, 1)
      if state(OBJ_BATTERY) == DEAD_BATTERIES then say(MSG_MISSING_BATTERIES)
      elseif location(OBJ_BATTERY) == NOWHERE then say(MSG_LAMP_DIM)
      else say(MSG_GET_BATTERIES) end
    end
  end
  if limit == 0 then
    limit = -1
    set_state(OBJ_LAMP, LAMP_DARK)
    if here(OBJ_LAMP) then say(MSG_LAMP_OUT) end
  end
  set_flag(FLAG_LIMIT, limit)
end

------------------------------------------------------------------------
-- The cave closing (open-adventure's closecheck): once every treasure
-- has been found, a countdown while you're deep in the cave; then the
-- warning, the dwarves gone and the way out locked; then the flash of
-- light and the repository, the final puzzle.

local function start_closing()
  set_state(OBJ_GRATE, GRATE_CLOSED)
  set_state(OBJ_FISSURE, UNBRIDGED)
  remove_dwarves()
  troll_away()
  if state(OBJ_BEAR) ~= BEAR_DEAD then move(OBJ_BEAR, NOWHERE) end
  set_state(OBJ_CHAIN, CHAIN_HEAP)
  set_takeable(OBJ_CHAIN, true)
  set_state(OBJ_AXE, AXE_HERE)
  set_takeable(OBJ_AXE, true)
  say(MSG_CAVE_CLOSING)
  set_flag(FLAG_CLOCK1, -1)
  set_flag(FLAG_CLOSING, 1)
end

-- The original's put(): placed and "stashed" - not listed on its own
-- (the room's text describes the rows of them) until you pick one up.
local function put(o, where, s)
  move(o, where)
  set_also_at(o, NOWHERE)
  if s then set_state(o, s) end
  set_seen(o, true)
  set_scenery(o, true)
end

-- The repository: its northeast end with empty bottles, plants,
-- oysters, lamps, rods with stars and sleeping dwarves - and you; its
-- southwest end with the grate, a snake pit, caged birds, more rods,
-- pillows; a mirror along one wall. Everything you carried is gone.
local function close_cave()
  for _, o in ipairs(carried()) do move(o, NOWHERE) end
  put(OBJ_BOTTLE, LOC_NE, EMPTY_BOTTLE)
  put(OBJ_PLANT, LOC_NE, PLANT_THIRSTY)
  put(OBJ_OYSTER, LOC_NE, 0)
  put(OBJ_LAMP, LOC_NE, LAMP_DARK)
  put(OBJ_ROD, LOC_NE)
  put(OBJ_DWARF, LOC_NE)
  move(OBJ_GRATE, LOC_SW)              -- moved, not stashed: the grate is listed
  set_also_at(OBJ_GRATE, NOWHERE)
  move(OBJ_SIGN, LOC_SW)
  set_state(OBJ_SIGN, ENDGAME_SIGN)
  put(OBJ_SNAKE, LOC_SW, SNAKE_CHASED)
  put(OBJ_BIRD, LOC_SW, BIRD_CAGED)
  put(OBJ_CAGE, LOC_SW)
  put(OBJ_ROD2, LOC_SW)
  put(OBJ_PILLOW, LOC_SW)
  put(OBJ_MIRROR, LOC_NE)
  set_also_at(OBJ_MIRROR, LOC_SW)
  say(MSG_CAVE_CLOSED)
  set_flag(FLAG_CLOSED, 1)
  travel(LOC_NE)
  cancel_command()     -- whatever was typed, the flash of light came first
end

local function closecheck()
  for i, t in ipairs(THRESHOLDS) do
    if turns() == t[1] + 1 then
      set_flag(FLAG_TURNLOSS, flag(FLAG_TURNLOSS) + t[2])
      say(t[3])
    end
  end
  if tally() == 0 and room_has(room(), "deep") and room() ~= LOC_Y2 then
    set_flag(FLAG_CLOCK1, flag(FLAG_CLOCK1) - 1)
  end
  if flag(FLAG_CLOCK1) == 0 then return start_closing() end
  if flag(FLAG_CLOCK1) < 0 then set_flag(FLAG_CLOCK2, flag(FLAG_CLOCK2) - 1) end
  if flag(FLAG_CLOCK2) == 0 and not closed() then return close_cave() end
  lampcheck()
end

------------------------------------------------------------------------
-- Every command, before it's carried out (the original's main loop):
-- note whether it's dark, let a half-said magic word lapse, and run
-- the clocks - the lamp, the cave closing.

each_turn(function()
  if closed() and flag(FLAG_BONUS) ~= 0 then return end
  set_flag(FLAG_OBJ, 0)
  local f = flag(FLAG_FOOBAR)          -- a magic word holds for one more command
  set_flag(FLAG_FOOBAR, f > 0 and -f or 0)
  closecheck()
end)

-- Just before you're asked for a command (the original's do_command):
-- whether it's dark now (for the pits), a dwarf's knife that's been left
-- behind, and the hints.

local function empty(r)          -- nothing at all in that room
  if r == nil or r < 0 then return true end
  for o = 0, object_count() - 1 do
    if location(o) == r or also_at(o) == r then return false end
  end
  return true
end

-- Whether each hint's moment has come (the original's checkhints): "show",
-- "not yet" (keep counting), or "reset" (start counting again).
local HINT_TEST = {
  function()   -- the cave: at the grate without the keys
    return (state(OBJ_GRATE) == GRATE_CLOSED and not here(OBJ_KEYS)) and "show" or "reset"
  end,
  function()   -- the bird, which won't be caught while you carry the rod
    return (location(OBJ_BIRD) == room() and carrying(OBJ_ROD) and flag(FLAG_OBJ) == OBJ_BIRD + 1)
      and "show" or "not yet"
  end,
  function() return (here(OBJ_SNAKE) and not here(OBJ_BIRD)) and "show" or "reset" end,
  function()   -- the maze: nothing dropped to mark the way
    local p1, p2 = previous_rooms()
    return (empty(room()) and empty(p1) and empty(p2) and holding() > 1) and "show" or "reset"
  end,
  function() return (seen(OBJ_EMERALD) and not seen(OBJ_PYRAMID)) and "show" or "reset" end,
  function() return "show" end,                                   -- Witt's End
  function() return flag(FLAG_DWARF_LEVEL) == 0 and "show" or "reset" end,   -- the cliff
  function()   -- the woods
    local p1, p2 = previous_rooms()
    return (empty(room()) and empty(p1) and empty(p2)) and "show" or "not yet"
  end,
  function()   -- the ogre
    if flag(FLAG_DWARF_LEVEL) < 2 then return "reset" end
    return (here(OBJ_OGRE) and dwarves_here() == 0) and "show" or "not yet"
  end,
  function() return (tally() == 1 and not seen(OBJ_JADE)) and "show" or "reset" end,
}

local function hint_flag(i) return FLAG_HINTS + i - 1 end
local function hint_used(i) return flag(FLAG_HINTS + 10 + i - 1) ~= 0 end

local function check_hints()
  local any = false
  for _, h in ipairs(HINTS) do any = any or room_has(room(), h[1]) end
  if not any then return end
  for i, h in ipairs(HINTS) do
    if not hint_used(i) then
      local count = room_has(room(), h[1]) and flag(hint_flag(i)) + 1 or 0
      set_flag(hint_flag(i), count)
      if count >= h[2] then
        local verdict = HINT_TEST[i]()
        if verdict == "reset" then return set_flag(hint_flag(i), 0) end
        if verdict == "not yet" then return end
        set_flag(hint_flag(i), 0)
        -- The original reads the next command straight after this
        -- exchange, without checking the hints again first.
        set_flag(FLAG_HINT_ASKED, 1)
        if not yes_or_no(h[4]) then return say(MSG_OK_MAN) end
        sayf(MSG_HINT_COST, h[3])
        if yes_or_no(MSG_WANT_HINT) then
          say(h[5])
          set_flag(FLAG_HINTS + 10 + i - 1, 1)
          if flag(FLAG_LIMIT) > WARNTIME then
            set_flag(FLAG_LIMIT, flag(FLAG_LIMIT) + WARNTIME * h[3])
          end
        else
          say(MSG_OK_MAN)
        end
      end
    end
  end
end

before_prompt(function()
  if closed() and flag(FLAG_BONUS) ~= 0 then return end
  if closed() then
    -- Picked out of the repository's rows: now a thing of its own (and
    -- the oyster shows what's written underneath).
    if carrying(OBJ_OYSTER) and scenery(OBJ_OYSTER) then say(state_desc(OBJ_OYSTER, 1)) end
    for _, o in ipairs(carried()) do set_scenery(o, false) end
  end
  set_flag(FLAG_WZDARK, dark_here() and 1 or 0)
  if flag(FLAG_KNIFE) > LOC_NOWHERE and flag(FLAG_KNIFE) ~= room() then
    set_flag(FLAG_KNIFE, LOC_NOWHERE)
  end
  if flag(FLAG_HINT_ASKED) ~= 0 then return set_flag(FLAG_HINT_ASKED, 0) end
  check_hints()
end)

------------------------------------------------------------------------
-- The dwarves and the pirate (open-adventure's dwarfmove and
-- spotted_by_pirate). Five dwarves and the pirate, each a room, the room
-- before, and whether it has seen you, kept in flags so they're saved.
-- Dormant until you're deep in the cave; then, after each of your moves,
-- each picks a way on from where it is (never straight back), and one
-- that has seen you follows you and, if it was already there, throws a
-- knife. The pirate instead steals your treasures and hides them with
-- his chest. Every roll of the dice is the original's, in its order -
-- make check would show a slip at once.

local NDWARVES, PIRATE = 6, 6
local DWARF_START = { LOC_KINGHALL, LOC_WESTBANK, LOC_Y2, LOC_ALIKE3, LOC_COMPLEX, LOC_MAZEEND12 }

local function dwarf_flag(i, k) return FLAG_DWARVES + 3 * (i - 1) + k end
local function dloc(i) return flag(dwarf_flag(i, 0)) end
local function dold(i) return flag(dwarf_flag(i, 1)) end
local function dseen(i) return flag(dwarf_flag(i, 2)) ~= 0 end
local function set_dloc(i, r) set_flag(dwarf_flag(i, 0), r) end
local function set_dold(i, r) set_flag(dwarf_flag(i, 1), r) end
local function set_dseen(i, b) set_flag(dwarf_flag(i, 2), b and 1 or 0) end

for i = 1, NDWARVES do      -- a new game (a restored one replaces these)
  set_dloc(i, DWARF_START[i])
  set_dold(i, DWARF_START[i])
end

-- The first dwarf (not the pirate) in your room, or nil - the original's
-- atdwrf, which only counts once they're awake.
function dwarf_here()
  if flag(FLAG_DWARF_LEVEL) < 2 then return nil end
  for i = 1, NDWARVES - 1 do if dloc(i) == room() then return i end end
  return nil
end

function dwarves_here()
  if flag(FLAG_DWARF_LEVEL) < 2 then return 0 end
  local n = 0
  for i = 1, NDWARVES - 1 do if dloc(i) == room() then n = n + 1 end end
  return n
end

-- A dwarf who has seen you came from there, so won't let you past.
function dwarf_blocks(to)
  if to == room() or forced(room()) or room_has(room(), "noarrr") then return 0 end
  for i = 1, NDWARVES - 1 do
    if dold(i) == to and dseen(i) then return 1 end
  end
  return 0
end

-- The ogre's doing: the dwarves here flee to `to`.
function scatter_dwarves(to)
  local n = 0
  for i = 1, NDWARVES - 1 do
    if dloc(i) == room() then
      set_dloc(i, to)
      set_dseen(i, false)
      n = n + 1
    end
  end
  return n
end

-- The cave closing: all of them, pirate too, gone.
function remove_dwarves()
  for i = 1, NDWARVES do
    set_dloc(i, LOC_NOWHERE)
    set_dseen(i, false)
  end
end

-- "throw axe" with a dwarf here: it may dodge; otherwise it dies.
function axe_at_dwarf()
  if random(NDWARVES + 1) < flag(FLAG_DWARF_LEVEL) then return MSG_DWARF_DODGES end
  local i = dwarf_here()
  set_dseen(i, false)
  set_dloc(i, LOC_NOWHERE)
  set_flag(FLAG_DWARF_KILLS, flag(FLAG_DWARF_KILLS) + 1)
  return flag(FLAG_DWARF_KILLS) == 1 and MSG_DWARF_SMOKE or MSG_KILLED_DWARF
end

-- Where dwarf i goes next: any way on from its room to another deep,
-- ordinary room it didn't just come from (the pirate shunning his
-- forbidden rooms), else back where it came from.
local function dwarf_way_on(i)
  local ways = {}
  for _, e in ipairs(exits(dloc(i))) do
    local d = e.go
    if d and room_has(d, "deep") and d ~= dold(i) and d ~= ways[#ways] and #ways < 19 and
       d ~= dloc(i) and not forced(d) and not (i == PIRATE and room_has(d, "noarrr")) and
       not e.tags.nodwarves then
      ways[#ways + 1] = d
    end
  end
  ways[#ways + 1] = dold(i)
  local n = #ways
  if n >= 2 then n = n - 1 end
  return ways[1 + random(n)]
end

-- The pirate, once close: he grabs every treasure you carry (and any
-- loose one here) and hides it with his chest in the maze. He leaves you
-- alone once you've found the chest, spares the pyramid in its own room
-- and the plover room, and shows himself if the chest is the only
-- treasure you haven't found.
local function pirate_spares(o)
  return o == OBJ_PYRAMID and (room() == LOC_DARKROOM or room() == LOC_PLOVER)
end

local function pirate()
  if room() == LOC_MAZEEND12 or seen(OBJ_CHEST) then return end
  local snarfed, movechest, robplayer = 0, false, false
  for o = 0, object_count() - 1 do
    if object_has(o, "treasure") and not pirate_spares(o) then
      if here(o) then snarfed = snarfed + 1 end
      if carrying(o) then movechest, robplayer = true, true end
    end
  end
  if tally() == 1 and snarfed == 0 and location(OBJ_CHEST) == NOWHERE and here(OBJ_LAMP) and
     state(OBJ_LAMP) == LAMP_BRIGHT then
    say(MSG_PIRATE_SPOTTED)
    movechest = true
  end
  if movechest then
    move(OBJ_CHEST, LOC_MAZEEND12)
    move(OBJ_MESSAG, LOC_DEADEND13)
    set_dloc(PIRATE, LOC_MAZEEND12)
    set_dold(PIRATE, LOC_MAZEEND12)
    set_dseen(PIRATE, false)
  elseif dold(PIRATE) ~= dloc(PIRATE) and pct(20) then
    say(MSG_PIRATE_RUSTLES)
  end
  if robplayer then
    say(MSG_PIRATE_POUNCES)
    for o = 0, object_count() - 1 do
      if object_has(o, "treasure") and not pirate_spares(o) and
         (carrying(o) or (location(o) == room() and takeable(o))) then
        move(o, LOC_MAZEEND12)
      end
    end
  end
end

-- After each move. Returns true if a knife got you.
local function dwarves_move()
  local here_ = room()
  if here_ == LOC_NOWHERE or forced(here_) or room_has(here_, "noarrr") then return false end
  local level = flag(FLAG_DWARF_LEVEL)
  if level == 0 then
    if room_has(here_, "deep") then set_flag(FLAG_DWARF_LEVEL, 1) end
    return false
  end
  if level == 1 then            -- the first one shows himself
    if not room_has(here_, "deep") or (pct(95) and (not room_has(here_, "noback") or pct(85))) then
      return false
    end
    set_flag(FLAG_DWARF_LEVEL, 2)
    for _ = 1, 2 do
      local j = 1 + random(NDWARVES - 1)
      if pct(50) then set_dloc(j, LOC_NOWHERE) end
    end
    for i = 1, NDWARVES - 1 do
      if dloc(i) == here_ then set_dloc(i, LOC_NUGGET) end
      set_dold(i, dloc(i))
    end
    say(MSG_DWARF_RAN)
    move(OBJ_AXE, here_)
    return false
  end
  local total, attack, stick = 0, 0, 0
  for i = 1, NDWARVES do
    if dloc(i) ~= LOC_NOWHERE then
      local to = dwarf_way_on(i)
      set_dold(i, dloc(i))
      set_dloc(i, to)
      local spotted = (dseen(i) and room_has(here_, "deep")) or dloc(i) == here_ or dold(i) == here_
      set_dseen(i, spotted)
      if spotted then
        set_dloc(i, here_)
        if i == PIRATE then
          pirate()
        else
          total = total + 1
          if dold(i) == here_ then          -- already here: it attacks
            attack = attack + 1
            if flag(FLAG_KNIFE) >= LOC_NOWHERE then set_flag(FLAG_KNIFE, here_) end
            if random(1000) < 95 * (level - 2) then stick = stick + 1 end
          end
        end
      end
    end
  end
  if total == 0 then return false end
  if total == 1 then say(MSG_DWARF_SINGLE) else sayf(MSG_DWARF_PACK, total) end
  if attack == 0 then return false end
  if level == 2 then set_flag(FLAG_DWARF_LEVEL, 3) end
  if attack > 1 then
    sayf(MSG_THROWN_KNIVES, attack)
    if stick > 1 then sayf(MSG_MULTIPLE_HITS, stick)
    else say(stick == 1 and MSG_ONE_HIT or MSG_NONE_HIT) end
  else
    say(MSG_KNIFE_THROWN)
    say(stick > 0 and MSG_GETS_YOU or MSG_MISSES_YOU)
  end
  return stick > 0
end

-- After each move, as the original's do_move: the dwarves; then whether
-- that, or the move itself (into LOC_NOWHERE - the falls), killed you;
-- otherwise note this room as where your things would be left.
after_move(function()
  if dwarves_move() then
    set_flag(FLAG_LAST_SAFE, room())
    return die()
  end
  if room() == LOC_NOWHERE then return die() end
  if not forced(room()) then set_flag(FLAG_LAST_SAFE, room()) end
end)

-- After each move (do_move): the easiest way to get killed is to fall
-- into a pit in pitch darkness - moving on when it was already dark.
after_move(function()
  if room() ~= LOC_NOWHERE and not forced(room()) and dark_here() and
     flag(FLAG_WZDARK) ~= 0 and pct(PIT_KILL_PROB) then
    say(MSG_PIT_FALL)
    set_flag(FLAG_LAST_SAFE, room())
    die()
  end
end)

------------------------------------------------------------------------
-- Death and reincarnation: die() is called when a dwarf's knife hits,
-- the bridge gives way under the bear, you fall into a pit in the dark,
-- or a fall lands you in LOC_NOWHERE.
--
-- Asked whether to try reincarnating you (the original's words), "no"
-- ends the game. "Yes" asks one more thing: whether to put you back
-- just before it happened - the turn's autosave, everything as it was
-- (Norm's idea, 2026-11-30: walking back by ear takes minutes). If not,
-- it's the original's reincarnation (open-adventure's croak()): back in
-- the building, the lamp off and left at the end of the road where it
-- can be found, everything else dropped where you last stood. While the cave is closing there's no reincarnating -
-- only going back, or the end.
--
-- Unlike the original, lives are unlimited (it allowed three; Norm's
-- call, 2026-11-30): the second question, "You clumsy oaf, you've done
-- it again!", keeps coming, and from the second death on you're told
-- which life you're on.

local LIFE = {
  [3] = spoken "You are now on your third life.",
  [4] = spoken "You are now on your fourth life.",
  [5] = spoken "You are now on your fifth life.",
  [6] = spoken "You are now on your sixth life.",
  [7] = spoken "You are now on your seventh life.",
  [8] = spoken "You are now on your eighth life.",
  [9] = spoken "You are now on your ninth life.",
  [10] = spoken "You are now on your tenth life.",
  [11] = spoken "You are now on your eleventh life.",
  [12] = spoken "You are now on your twelfth life.",
}

local function life_line(n)
  return LIFE[n] or ("You are now on life number " .. n .. ".")
end

local function reincarnate()
  local where = flag(FLAG_LAST_SAFE)
  local held = carried()
  for k = #held, 1, -1 do          -- the original drops them from the last
    local o = held[k]
    if o == OBJ_LAMP then
      set_state(OBJ_LAMP, LAMP_DARK)
      move(OBJ_LAMP, LOC_START)
    else
      move(o, where)
    end
  end
  travel(LOC_BUILDING)
end

local PUT_BACK = "Shall I put you back where you were, just before it happened?"

function die()
  local deaths = flag(FLAG_DEATHS) + 1
  set_flag(FLAG_DEATHS, deaths)
  if closing() then
    if yes_or_no(PUT_BACK) and rewind() then
      set_flag(FLAG_DEATHS, deaths)
      return travel(room())
    end
    say(MSG_DEATH_CLOSING)
    return terminate("endgame")
  end
  local first = deaths == 1
  if not yes_or_no(first and MSG_DEATH_1_QUERY or MSG_DEATH_2_QUERY) then
    say(MSG_OK_MAN)
    return terminate("endgame")
  end
  local back = yes_or_no(PUT_BACK)
  say(first and MSG_DEATH_1_YES or MSG_DEATH_2_YES)
  if back and rewind() then
    set_flag(FLAG_DEATHS, deaths)   -- the rewind took the count back too
    travel(room())
  else
    reincarnate()
  end
  if deaths >= 2 then say(life_line(deaths + 1)) end
end

------------------------------------------------------------------------
-- "back": retrace your last move (engine_go_back finds the way). As in
-- the original, not in the forest or the mazes - the paths there don't
-- run both ways, which is the point of them.

on(VERB_BACK, nil, function()
  local result = go_back(room_has(room(), "noback"))
  if result == "refused" then say(MSG_TWIST_TURN)
  elseif result == "forgotten" then say(MSG_FORGOT_PATH)
  elseif result == "no_route" then say(MSG_NOT_CONNECTED) end
end)

------------------------------------------------------------------------
-- The forest: 22 rooms that all sound the same ("You are wandering
-- aimlessly through the forest."), with paths that don't lead back the
-- way they came. On paper players mapped it; by ear there's nothing to
-- go on, so after a few moves lost in it, a hint. (Not in the cave's
-- mazes: those are a real puzzle, with a known way to solve them.)
-- Saying east repeatedly gets out from 17 of the 22 forest rooms.
-- Delete this block to play the forest as the original intended.

FLAG_FOREST_TURNS = 27   -- consecutive moves in the forest (this script's)

after_move(function()
  if not room_has(room(), "forest") then return set_flag(FLAG_FOREST_TURNS, 0) end
  local turns_lost = flag(FLAG_FOREST_TURNS) + 1
  set_flag(FLAG_FOREST_TURNS, turns_lost)
  if turns_lost == 4 then
    say("You seem to be lost. In this forest, heading east usually gets you out.")
  end
end)
