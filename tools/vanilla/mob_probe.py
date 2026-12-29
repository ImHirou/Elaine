#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a mob think? A server tells an operator who asks - record it, on vanilla and on ours, and diff.

    tools/vanilla/compare.py mob_probe                  # both servers, both recordings, the diff
    tools/vanilla/compare.py mob_probe -k paths         # only that part
    mob_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=...]
    mob_probe.py diff <vanilla.json> <ours.json>
    mob_probe.py emit <vanilla.json> [paths.bin]        # the recorded paths, for tests/unit/path_test.cpp
    mob_probe.py emit-walks <vanilla.json> [walks.bin]  # the recorded walks, for tests/unit/walk_test.cpp

`record` joins two bots (tests/integration/mcproto.py, offline mode). A is made an operator and subscribes to
`entity_paths` and `goal_selectors` (debug_subscription_request): a server then tells it, of every mob it is shown,
the path its navigation follows - with the open set of the search as the heap held it, the closed set and the
targets (Path.DEBUG_STREAM_CODEC) - and which of its goals run (debug_entity_value, whenever either changes). B
acts. The game stands still (pace.py) but for the ticks a step asks for.

  paths     a plot of sixteen blocks square beside A, built anew for every scenario: a fixture - a wall, a fence,
            water, a drop - a mob that is summoned at one end of it and something that leads it at once at the
            other: B with wheat in its hand (TemptGoal draws nothing), or a husk that does not think, for an iron
            golem. The game takes ticks until A is told the mob's path: the first search of a mob that stands
            where it was summoned. Who asked for it is read off the goals that run then (TemptGoal: a reach of
            one; MeleeAttackGoal: of nought; MoveTowardsTargetGoal: of one, to a place it drew) - a path of
            another goal is no recording, and the scenario is played again.

  walk      the same plot and the same lure: a cow (a pig, a camel, a strider over lava) that is led over a fixture, for as long as it takes it to
            come and stand - where it is, how fast, how turned, tick by tick, as `/data get entity` shows it (the
            shortest decimals that name the doubles: the state bit for bit). Which of two ticks a mob thinks in is
            the parity of its id: a mob that was given an odd one is put away and summoned again, so a walk is
            the same walk on either server.

  goals     what runs when: a cow with nobody about, with a player who holds wheat (TemptGoal: it comes, and stands),
            with the wheat put away, hit (PanicGoal), in deep water (FloatGoal), and one whose tag says NoAI (its
            goals are told, none runs, and it hangs where it was put). What nothing draws is compared as it is -
            the goals a mob has, whether it is tempted, where it stands; of what a draw gates, whether it happened.
  idle      a herd of forty cows for six hundred ticks: how often one begins a stroll, looks at a player, looks
            about, says something. Counts of what is drawn: they are the same when they are within a third.
  breed     love and what comes of it: B feeds two cows (the hearts, the six hundred ticks), they go to each other
            and a calf is there - the tick, the place to the bit, how old the three are, the orb; a parent fed
            again; a calf beside a cow (it follows); a calf led by wheat, tick by tick; a calf fed (a tenth of the
            way, forty ticks of sparkles); a golden dandelion; the egg of its kind on a cow.
  eggs      a spawn egg used on a mob of its kind that is no AgeableMob (SpawnEggItem.spawnOffspringFromSpawnEgg:
            EntityType.create, then setBaby): on a zombie, by a player in survival and in creative, with a name, on a
            husk, on a zoglin - a young one where the mob stands, and what it is; on a creeper and a skeleton, whose
            setBaby does nothing - nothing; another type's egg on a zombie - nothing, and nothing either of the
            use_item a client sends behind it. What is left in the hand. And what is heard as an egg on the grass
            hatches a cow, a zombie (young, silent) or a creeper (EntityType.spawn: Mob.playAmbientSound). What the stack's
            components and the egg's own tag make of what hatches: broods of zombies, skeletons, spiders, hoglins,
            vindicators and goats on hard, of whom each is as the tag says though finalizeSpawn drew it otherwise; and,
            one by one, how a tag turns a pig, which hand it gives it, the hits it has in store.
  farm      what the farm animals do of their own and to a hand: a sheep shorn and dyed, the lamb of a red and a
            yellow one, how often twelve lambs eat; a chicken's fall tick by tick, its egg in the tick it is due;
            a bucket on a cow, a bowl and shears on a mooshroom; what spawns in a plain; a name tag.
            (B's hand is empty again before a tick runs: nothing is tempted by what it fed.)
  brain     the mobs that think with a Brain, as `brains` tells an operator of them (DebugBrainDump: the active
            activities, the behaviours that run, a line a memory): an armadillo with nobody about, led by what it
            eats, with something undead beside it (it rolls up - rolling for eleven ticks, then scared -, peeks,
            and unrolls when the danger is gone), hit by a player, in fire, two of them fed, one brushed; a zoglin
            with nobody it may attack, with a player it may (it fights, and lets be one that is given everything),
            beside a creeper and a cow, a baby, and one that was hit. The name a debug screen shows of an entity is
            made of its UUID: the recording says whether that is the name it was told.
  camel     a camel (and a camel husk, for its body): what its Brain and its tag hold with nobody about; one that has lain
            down and is led (when it gets up, when it goes, and the way, tick by tick), the same under a ceiling;
            twelve that have stood for nearly twenty seconds (none lies down sooner, some do then); one that lies hurt, in
            water, in fire; what a hand does with a cactus and with nothing - whole, hurt, in love, young, grazing -; two
            in love, one of them hurt, then whole; for how long one that grazes wants nothing; a fall and a push, tick by
            tick. The tick a pose changed in is told from the step's first: the servers are not of one age.
            A hoglin (-k brain -k hoglin: its steps alone): what it is told to be; with a player it may attack, and the
            way it comes, tick by tick; warped fungus (passive, no fight, no love, how far it looks and which of two it
            finds, the ticks it stays passive); two fed; a young one that hits, and is hurt; one hurt beside another; a
            piglin, and two; the tick it becomes a zoglin in, and what that has of it; one that is immune, and one that does
            not think.
  sniffer   the sniffer's Brain, as the part before tells of one: with nobody about; one that digs - when it will: six are
            left to themselves in pens until one does - from the tick it begins to: the states that led there, the seed, the
            getting up, the block it remembers, its happiness and what its tag keeps; what it digs in (the block under its
            nose is changed while it does); one that remembers every block there is to dig in, of here or of the nether, and
            a young one, for as long as it takes others to sniff ten times; what ends its digging (fire, its death, food);
            led by what it eats, tick by tick, over the flat and over a block it jumps; its path out of a pond and round
            one; two of them fed (an egg, as an item), a young one fed and kept young, its egg used on it.
  frog      a frog's Brain: with nobody about; croaking; after a slime (the way it comes, tick by tick, its tongue, what
            that leaves), three kinds of frog and the froglight each makes of a magma cube, one too far off and one it
            finds no way to; out of a shallow pool and up from the bottom of a deep one, tick by tick, and about in open
            water; a leap onto a lily pad, tick by tick, what else it leaps onto and what not, and level ground, where it
            does not; pregnant, in a pond and on dry land; two that are fed; its egg used on it; what a fall does to it;
            led by a slime ball, tick by tick; hit. (Its paths are scenarios of `paths`: -k paths -k 'a frog'.)
  creaking  a creaking and its heart: with nobody about; looked at (it stands), through twenty kinds of block, past it by so many
            degrees, from under a pumpkin, by one that is given everything, from just within twelve blocks and just beyond; the way
            it comes when nobody looks, tick by tick, a look on its way, and the blow; hit with no heart; and one a heart holds:
            hit (the trails, the resin, what is heard for how long), what else hurts it and what not, in lava, what a comparator
            reads by how far it is, too far, by day, somebody in it, its heart broken by a player, a command, an explosion, a
            piston, a log of it gone, no heart at its home; what a heart makes, and when it makes nothing.
  horse     a horse and its kin (-k horse -k donkey: a donkey alone; -k horse -k the_horse: a horse): what each is told to be;
            forty of each, by what every draw of theirs has in common; a hand with nothing, a thing that is no food, a saddle,
            an armour, a carpet, a chest, each food - wild, tame, hurt, young -; who sits on a wild one of the worst and of
            the best temper; how long it stands, has its mouth open, grazes; a blow, a fall; who has a young one of whom, and
            what that is; its screen, what is put into it and what it leaves; what it follows; a skeleton horse that is a
            trap, with nobody near and then with somebody, and one that nobody came to in time; a trader's llama, which goes
            by itself; what the client of who steers one is told of it; three llamas in a row behind B, and with the last of
            them tied to a fence. (What a llama spits flies in shot_probe.py.)
  end       an enderman: what it is told to be with nobody about; stared at from nine blocks (after B three looks
            later, creepy and faster, standing turned to B, tick by tick), B looking away (it comes, tick by tick, and
            hits), B given everything (at ease, angry at nobody); one that B hurt, and B dead (forgiven); an endermite
            beside it (it is after it); stared at
            from three blocks, hit by an arrow, in water (elsewhere: the trail, the puff); the block it carries -
            shown, kept, left as silk touch takes it; twenty-five among dirt (how many take a block up) and by day
            (how many put one down, that none goes before its six-hundredth tick, and one under a roof not at all).
            Two shulkers, one in a piston's way and one in that of a stone it pushes: moved on by a block, tick by tick.
  golem     a snow golem: its goals; beside a cow (it is after none) and a zombie (the ticks of its snowballs from the
            start of its RangedAttackGoal, each heard); the snow it leaves where it stands; shears (the pumpkin that
            drops, shown and in its tag, once); what a tag's "Pumpkin" says; its health in water, tick by tick. An iron
            golem: its goals and tag; after a zombie, not a creeper; its blows (in ticks, within what they may take,
            heard) and how high an endermite it hits rises, tick by tick; hurt by B (after B and angry, unless a player
            built it); its cracks and an ingot (health, sounds); what a tag says of who built it and its anger; one of
            blocks (a player's); its air under water; where no village is, that it strolls and never goes back to one.
  doors     a zombie at a door that is all of the way to B: whose goals have a BreakDoorGoal; the tick its first crack
            shows in, the ticks of the others, what is told as the door gives way and what is left of it; no crack on
            normal, and the ticks in which it begins and ends when the game gets harder and easier again; none on a
            door of iron, nor of a zombie that does not break doors.
  vindicator  a vindicator: what one that is summoned without a tag holds and is saved with, its goals; a hit on B, in
            which tick and by how much; whom it goes for of who hit it, and once it is called Johnny - and whether
            it sees a calf and a cow behind a wall one block high; what an egg makes.
  pickup    what a mob that may (CanPickUpLoot) takes of what lies by it: tick by tick who is shown to take how many, what
            is heard, then what it holds and wears, the chances it drops that by, whether it is kept, what lies there -
            nothing of one that may not, of what is too far or too fresh, a better and a worse weapon, two that are
            worth the same (enchanted, worn, named), helmets, a stack; what a class leaves lying (a glow ink sac, a spear, a
            wither skeleton's bow), a skeleton's goals with the bow it takes; a saddle on a pig and on a camel, not on their
            young. And what a dispenser puts on who stands before it, what a blast leaves of an armor stand and of what it
            wears, and what comes of a player's blows at one: when it breaks, the chips that fly, what it is called as an item.
            What a mob had falls for certain or not at all (drop_chances): nothing is drawn.

  steps     what is heard of a mob as it goes, tick by tick - which sound, where, at which volume and pitch: every kind
            that thinks thrown along the grass, a camel on sand, a creeper on other blocks and on a carpet, one in water
            (which stroke and when: how loud is drawn), and a cow, a pig and a chicken led by their food over a row of
            blocks, a cow over amethyst (the chimes; their pitch is drawn). And all that is heard of a tick, in its order:
            a poison's hurt and the step, a fall and the step behind it, a fall and the fire that a cauldron puts out.
  goat      a goat: its Brain with nobody to ram (its head comes up, how long it waits), grown, young, screaming; a ram,
            by the tick - when its head goes down, to where it runs, its run tick by tick, what it takes and how whom it
            hits is thrown: B, B behind a shield, a cow, an armor stand, by one that is quick, slowed, young; from where it
            would run, with walls about; whoever it is for a step aside; a log (which horn, what drops, the instrument
            its UUID makes); a jump tick by tick, off a pillar to the one block it can land on, under a ceiling only the
            flattest of its arcs passes; on honey and on level ground (no jump, half the wait); two falls; milk, wheat, a
            young one of two that scream, one that grows up; one that a command makes; what a tag says of its horns; its head
            turned by a command, and once more when its body has come after it; fire; wheat, and the way it comes, tick by
            tick. (A tag gives it its waits, so that it begins in the same tick on either server.)

  leash     who is on a lead: a cow with no speed pulled to B from seven places, tick by tick - where it is, how fast, how turned -,
            one that hangs in the air (how far it fell), one that does not think, a calf, a pig, one behind B on its way, on ice, in
            water, a camel on the four leads of a happy ghast; one that walks after B; twelve blocks, a little less and a little
            more; which of fifty kinds a lead holds; a hand with a lead, with nothing, with shears; a fence - two tied, taken back,
            cut, the knot hit, blown up, and the tick it goes in when its fence is gone -; a tag that names nobody, a place, a place far
            off; a cow that leads a cow, and dies; a hoglin that becomes a zoglin on its lead.
  villager  a villager that is killed by a zombie, by a husk, by a player: what is there then - on hard a zombie villager, with what
            of the villager, and what is told of it; on normal of some of thirty, on easy of none - and what is heard and seen of it. A
            golden apple in the hand, on a zombie villager that is weak and on one that is not; and the end of its cure: in which
            tick, the villager that is there then, what it has of what it was, what lies there, whom it thinks well of.
  lightning a bolt on one of each class that has an answer of its own to it (Entity.thunderHit) and on some that have none: who is
            there after its first tick and after its second, how whole, whether it burns, what is heard - by the difficulty for a
            pig and a villager, and a second bolt on a mooshroom. (What it does to blocks: block_probe.py, the section of that name.)

  sizes     what asks how large a mob is now, of a young one, a camel that lies and a shulker that is open beside one of its
            kind that is not: how a blast throws it and what it takes, with a slab before it and without; how far a piston
            pushes it, under a ceiling and by an arm a block over the floor; which volumes of a selector hold it (a player that
            sneaks too) and how a stand turns to its eyes; the farmland it comes down on; whether it breathes a geyser's gas; how
            an open shulker on a wall pushes a pig, tick by tick; whether a spawner makes it under a hen; and whether water a
            third of a block deep lifts it off the floor (when is drawn; that it happens is not).
  ticks     what a mob knows by the count of its ticks, what a command makes of it, and whom peace takes: an iron golem that is
            hit before its first tick (it lets that be), after it, and whom it could go for only 100 and only 101 ticks behind
            the hit; seven cows turned to a place, turned by angles alone, and sent somewhere while they run (what most of
            them do: each may look about or set out in that tick); an open shulker sent to another block, before its first
            tick and after it; and, of monsters, of animals and of golems, who is left with
            the first tick of a peaceful world. (Not here: a chunk that is loaded and does not tick - which that is, is the
            simulation distance's to say there -, and the light of the end.)

  jockeys   a mob that sits on a mob, made with it (Passengers): a young zombie on a chicken, a zombie on a pig and on a
            spider, a skeleton on a spider, each after B - where it sits, the way what it sits on brings it, tick by tick from the
            one it sets out in, and what that does of its own meanwhile; a chicken and its seeds with a zombie on it and without; a
            spider that is after B with somebody on it; how far a zombie reaches on its feet, on a spider, on a chicken; whom
            water puts off; an enderman on a pig that is hit by an arrow. Spiders and zombies until one comes with another: who that
            is, what it holds. A chicken that somebody came on: that it lays nothing, is gone where nobody is near, what it is worth.
            A villager on a pig, with somebody on it, that a zombie kills. A saddle, a harness that a click puts on, and what shears
            take off: whom it fits, what is heard, where it falls, how the shears wear.

  placing   who is in whose way: a stone that B puts where each kind of body is - or its edge, or where it is dying -, what B is
            told of the two blocks it clicked and what stands there then; a slab that would become a block under a pig, a door
            and a bed with a pig where the half is that nobody asks for, sand as it falls, a dispenser's shulker box; a spawner
            whose mob a minecart, a boat or an item is in the way of, and one whose shulker a hen is, that stands in the next
            block or in its own; what B is told over the top of the world and under its bottom. Who is put on top of an eye that
            goes into its frame, and that a pig which looks at B looks there still. And in whose way a shulker is, tick by tick: a
            pig on one that opens, and as that dies; a stick that falls on one that is shut, one on a boat; a cow thrown at its
            side (at a boat it would get into that, which nothing here does); sand that comes down on one. Whether one that comes
            to stand in an item has it shot out (how fast is drawn), whether a shulker box opens against one, and how B holds
            itself under one's lid. And an armor stand without gravity beside one that has it: on a lid, before an arm with a wall
            behind it, in a fire, with a velocity.

What is compared, scenario by scenario: who asked, where to, whether that was reached, the nodes of the path in
order - each with its type, what it cost, how far it was walked to and its f - the open set in the heap's order,
the closed set as a set (it is a HashSet's order there), the targets.

`emit` writes the vanilla recording as vectors (the layout: tests/unit/path_test.cpp): the blocks of each plot
that are not a flat world's, the mob, where it stood, what was asked, and the answer. `emit-walks` likewise
(tests/unit/walk_test.cpp): the blocks, the mob and its id, where the lure stood, and the mob tick by tick.

Reading the diff:
  * Use names vanilla has not seen.
  * A summoned mob has a tag, so nothing of it is drawn (SummonCommand skips finalizeSpawn): no follow range of
    its own, nothing in a hand.
  * This server gives an entity the id of one that is gone; vanilla never does. What is new is what was shown
    since a mark (Watcher.added) - and what was put out of the world dies there and drops what it has: items
    are counted near the plot.
  * An iron golem takes its target one time in three it looks (NearestAttackableTargetGoal's interval), and what
    asks first for a path then is its attack (the tick it found the target in) or its walk towards it, to a place
    that is drawn: a scenario of a golem says who asked, and on two servers that may be two answers - "drawn".
"""
from __future__ import annotations

import json
import math
import re
import struct
import sys
import types
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from pace import Lockstep, console_of  # noqa: E402
from inventory_probe import Actor  # noqa: E402
import mob_steps  # noqa: E402

LOGGED = {"add_entity", "remove_entities", "block_update", "section_blocks_update", "level_chunk_with_light", "debug/entity_value",
          "system_chat", "sound", "disconnect", "set_health",
          # (the parts of what an animal is: hearts, what is shown of it, what it drops and gives)
          "entity_event", "set_entity_data", "level_particles", "sound_entity", "container_set_slot",
          # (...and of a monster: what its blow gives, what a level event says - a husk that became a zombie)
          "update_mob_effect", "level_event",
          # (...and where a shulker looks: its head is all of it that turns)
          "rotate_head",
          # (...and what a mob is made holding and wearing)
          "set_equipment", "take_item_entity",
          # (...and who sits on whom, and who holds whose lead)
          "set_passengers", "set_entity_link",
          # (...and the cracks of a door it breaks, and how a blow throws)
          "block_destruction", "set_entity_motion",
          # (...and whether a block that is clicked opened)
          "open_screen",
          # (...and who sits on whom, and the screen of what one rides)
          "set_passengers", "mount_screen_open", "container_close",
          # (...and what a merchant sells)
          "merchant_offers"}
PATHS, GOALS = mc.DEBUG_SUBSCRIPTION["kEntityPaths"], mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
BRAINS = mc.DEBUG_SUBSCRIPTION["kBrains"]
PATH_TYPE_NAME = {v: k[1:] for k, v in mc.PATH_TYPE.items() if k != "kTypeCount"}
FLOOR = -60             # where one stands in a flat world: the grass is the block below
MIN_Y = -64
SIZE = 16               # a plot: local x and z from 0 to 15 (and a margin of one around), y 0 the cell one stands in
BELOW, ABOVE = 3, 10    # how far down a fixture may dig (to the bedrock), how far up it may build

# What leads a mob, and what its goals make of its navigation (read from the 26.3 jar; from step 4 of
# docs/conventions/mob-ai.md on these are generated rows):
#   lure    what B holds: an item of the tag its TemptGoal asks for
#   prey    what stands at the target for it to attack
#   floats  it has a FloatGoal, whose constructor says setCanFloat(true) to its navigation
#   brain   it has no goals: what leads it is a behaviour of its Brain (FollowTemptation), once its TemptingSensor -
#           which looks once in twenty ticks - has seen the lure; and it may have set off for somewhere else by then
#   tag     what the summoned one's tag says besides (no `attributes`, for a fixture with `follow`: that says its own)
MOBS = {
    "cow": {"lure": "kWheat", "floats": True},                    # #cow_food
    "chicken": {"lure": "kWheatSeeds", "floats": True},           # #chicken_food
    "pig": {"lure": "kCarrot", "floats": True},                   # #pig_food
    "horse": {"lure": "kGoldenCarrot", "floats": True},           # #horse_tempt_items (AbstractHorse.addBehaviourGoals)
    # (Its Brain leads it: `follows`, the behaviour that does. What of that is drawn - `walk` waits until it is over.)
    "camel": {"lure": "kCactus", "floats": True, "follows": "FollowTemptation"},    # #camel_food
    # (#strider_food. It has no FloatGoal: lava is a floor to it, and water nothing it goes into.)
    "strider": {"lure": "kWarpedFungus", "floats": False},
    "iron_golem": {"prey": "husk", "floats": False},              # NearestAttackableTargetGoal: an Enemy that is no creeper
    # #frog_food; AmphibiousPathNavigation never floats. (One that remembers no leap is about one at once, and does not follow. And
    # with no speed it is where it was put when it is tempted, wherever it set off for before.)
    "frog": {"lure": "kSlimeBall", "floats": False, "brain": True,
             "tag": ',Brain:{memories:{"minecraft:long_jump_cooling_down":{value:100000}}}'
                    ',attributes:[{id:"minecraft:movement_speed",base:0d}]'},
    # (#axolotl_food. On land with water within six blocks it would be off to that: TryFindLiquid.)
    "axolotl": {"lure": "kTropicalFishBucket", "floats": False, "brain": True,
                "tag": ',attributes:[{id:"minecraft:movement_speed",base:0d}]'},
}
# Who asks for a path, by the goal that runs when it is there: the reach it asks with, and whether the mob has
# a target then (Mob.getMaxFallDistance: with one it takes falls it would not take without).
ASKERS = {
    "TemptGoal": {"reach": 1, "target": False},                 # navigation.moveTo(player, speed): createPath(entity, 1)
    "MeleeAttackGoal": {"reach": 0, "target": True},            # canUse: createPath(target, 0)
    "MoveTowardsTargetGoal": {"reach": 1, "target": True},      # moveTo(x, y, z, speed): createPath(x, y, z, 1)
    # (a behaviour, of a mob with a Brain) tryComputePath: createPath(walkTarget.currentBlockPosition(), 0)
    "MoveToTargetSink": {"reach": 0, "target": False},
}
START, GOAL = (2, 0, 8), (11, 0, 8)
PARTS = {"paths", "walk", "goals", "idle", "breed", "farm", "fight", "brain", "end", "golem", "eggs", "doors", "vindicator", "pickup",
         "camel", "sniffer", "goat", "frog"}
PARTS |= {part for module in mob_steps.modules() for part in module.PARTS}
MOB_DATA, CREEPER_DATA, ZOMBIE_DATA, SPIDER_DATA = mc.MOB_DATA, mc.CREEPER_DATA, mc.ZOMBIE_DATA, mc.SPIDER_DATA
ENDERMAN_DATA = mc.ENDERMAN_DATA
PARTS |= {"steps"}
PARTS |= {"sizes"}
PARTS |= {"villager"}
PARTS |= {"placing", "ticks"}
PARTS |= {"jockeys"}
PARTS |= {"creaking"}
PARTS |= {"lightning"}
PARTS |= {"horse"}
# (-k horse -k donkey: of a donkey alone; -k horse -k the_horse: of a horse)
KINDS_OF_HORSES = {"the_horse": "horse", **{kind: kind for kind in ("donkey", "mule", "skeleton_horse", "zombie_horse", "llama", "trader_llama")}}
PARTS |= {"leash"}
# DebugEntityNameGenerator (read from the 26.3 jar): the name a debug screen shows of an entity that has none -
# two words, drawn by a generator of its UUID's hash.
NAMES_FIRST = ["Slim", "Far", "River", "Silly", "Fat", "Thin", "Fish", "Bat", "Dark", "Oak", "Sly", "Bush", "Zen", "Bark", "Cry",
               "Slack", "Soup", "Grim", "Hook", "Dirt", "Mud", "Sad", "Hard", "Crook", "Sneak", "Stink", "Weird", "Fire", "Soot",
               "Soft", "Rough", "Cling", "Scar"]
NAMES_SECOND = ["Fox", "Tail", "Jaw", "Whisper", "Twig", "Root", "Finder", "Nose", "Brow", "Blade", "Fry", "Seek", "Wart", "Tooth",
                "Foot", "Leaf", "Stone", "Fall", "Face", "Tongue", "Voice", "Lip", "Mouth", "Snail", "Toe", "Ear", "Hair", "Beard",
                "Shirt", "Fist"]


def uuid_draws(uuid: bytes, shift: int = 0):
    """nextInt of "RandomSource.createThreadLocalInstance(uuid.hashCode() >> shift)" (java.util.Random's generator:
    LegacyRandomSource)."""
    hi, lo = struct.unpack(">QQ", uuid)
    hilo = hi ^ lo
    h = ((hilo >> 32) ^ hilo) & 0xFFFFFFFF
    seed = ((h - (1 << 32) if h >> 31 else h) >> shift) & ((1 << 64) - 1)
    state = [(seed ^ 0x5DEECE66D) & ((1 << 48) - 1)]

    def bits(n: int) -> int:
        state[0] = (state[0] * 0x5DEECE66D + 0xB) & ((1 << 48) - 1)
        return state[0] >> (48 - n)

    def next_int(bound: int) -> int:
        if bound & (bound - 1) == 0:
            return (bound * bits(31)) >> 31
        while True:
            sample = bits(31)
            if sample - sample % bound + (bound - 1) < 1 << 31:
                return sample % bound

    return next_int


def first_throw(bot, who: int, since: int) -> tuple | None:
    """How fast a player was first told to go behind the `since` velocities the bot had read, to a thousandth of a block a
    tick: what threw it, as a tick of its own body's travel on the server has left that (see "a goat rams B")."""
    return next((tuple(round(v, 3) + 0.0 for v in velocity) for whom, velocity in bot.thrown[since:] if whom == who), None)


def debug_name(uuid: bytes) -> str:
    """DebugEntityNameGenerator.getEntityName(uuid): "RandomSource.createThreadLocalInstance(uuid.hashCode() >> 2)",
    then Util.getRandom of each list."""
    next_int = uuid_draws(uuid, 2)
    return NAMES_FIRST[next_int(len(NAMES_FIRST))] + NAMES_SECOND[next_int(len(NAMES_SECOND))]
WALK_TICKS = 260        # the most a walk is recorded for; it ends ten ticks after the mob has come to stand


class Watcher(Actor):
    logged = LOGGED

    def __init__(self, port: int, name: str):
        super().__init__(port, name)
        self.chunks: dict = {}      # (cx, cz) -> the packet, parsed when a block of it is asked for
        self.changed: dict = {}     # (x, y, z) -> state, since the chunk was sent
        self.mobs: dict = {}        # entity id -> (type, (x, y, z))
        self.motion: dict = {}      # entity id -> how fast it was made moving (add_entity's LpVec3)
        self.values: dict = {}      # (entity id, subscription) -> its last value
        self.started: dict = {}     # (entity id, the goal's name) -> how often it was told to have begun running
        self.sounds: list = []      # the ids of the sounds heard
        self.heard: list = []       # ...and all of each that has a place: (id, source, (x, y, z), volume, pitch)
        self.events: list = []      # (entity id, event): entity_event
        self.data: dict = {}        # entity id -> {accessor: value}: set_entity_data
        self.particles: list = []   # the ids of the particles shown
        self.trails: list = []      # of each TRAIL: (from, to, its colour, the ticks it takes, overrideLimiter, alwaysShow)
        self.crumbs: list = []      # of each BLOCK_CRUMBLE: (state, its spread, its speed, how many)
        self.chips: list = []       # of each BLOCK particle among them: (state, (x, y, z), its spread and its speeds, how many)
        self.slots: dict = {}       # slot of the inventory menu -> (item id, count) or None, as last told
        self.added: list = []       # every entity that was shown, in order: its id (an id may come again, on a server that reuses them)
        self.kinds: list = []       # ...and its type
        self.health = None          # this bot's own, as it was last told (set_health)
        self.healths: list = []     # ...and each time it was
        self.effects: list = []     # (entity id, effect, amplifier, duration): update_mob_effect
        self.level_events: list = []    # (type, (x, y, z), data): level_event
        self.uuids: dict = {}       # entity id -> its UUID, sixteen bytes
        self.ran: dict = {}         # entity id -> every line `brains` told of a behaviour that runs
        self.cracks: list = []      # (entity id, (x, y, z), stage as a byte): block_destruction
        self.heads: dict = {}       # entity id -> where its head was last told to be turned: a byte, 256 to the circle
        self.swings: list = []      # (entity id, action): animate - 0 a swing of the main hand
        self.worn: dict = {}        # entity id -> {EquipmentSlot ordinal: (item id, count, components)}: set_equipment
        self.takes: list = []       # (the item's id, the entity that took it, how many): take_item_entity
        self.thrown: list = []      # (entity id, how fast): set_entity_motion
        self.links: dict = {}       # entity id -> the id of who holds its lead, as last told: set_entity_link
        self.sat: list = []         # (entity id, the ids of who sits on it now): set_passengers
        self.voices: list = []      # (the sound's id, the entity it goes with, how loud, at which pitch): sound_entity

    def absorb(self) -> None:
        """What was read since the last call, into what this bot knows of the world."""
        for name, h in self.log:
            r = mc.Reader(bytes.fromhex(h))
            if name == "level_chunk_with_light":
                pos = struct.unpack(">ii", r.d[:8])
                self.chunks[pos] = r.d
                self.changed = {p: s for p, s in self.changed.items() if (p[0] >> 4, p[2] >> 4) != pos}
            elif name == "block_update":
                pos, state = mc.parse_block_update(r)
                self.changed[pos] = state
            elif name == "section_blocks_update":
                self.changed.update(mc.parse_section_blocks_update(r))
            elif name == "add_entity":
                eid = r.varint()
                self.uuids[eid] = bytes(r.take(16))
                self.mobs[eid] = (r.varint(), (r.f64(), r.f64(), r.f64()))
                self.motion[eid] = mc.read_lp_vec3(r)
                self.added.append(eid)
                self.kinds.append(self.mobs[eid][0])
                self.data.pop(eid, None)
                self.worn.pop(eid, None)
                self.links.pop(eid, None)
            elif name == "remove_entities":
                for eid in [r.varint() for _ in range(r.varint())]:
                    self.mobs.pop(eid, None)
            elif name == "debug/entity_value":
                eid, sub, value = mc.read_debug_entity_value(r)
                if sub == GOALS and value:
                    before = {name for _, runs, name in self.values.get((eid, sub)) or [] if runs}
                    for _, runs, name in value:
                        if runs and name not in before:
                            self.started[(eid, name)] = self.started.get((eid, name), 0) + 1
                if sub == BRAINS and value:
                    self.ran.setdefault(eid, set()).update(value["behaviors"])
                self.values[(eid, sub)] = value
            elif name in ("sound", "sound_entity"):
                holder = r.varint()
                if name == "sound" and holder:
                    self.heard.append((holder - 1, r.varint(), (r.i32() / 8, r.i32() / 8, r.i32() / 8), r.f32(), r.f32()))
                if name == "sound_entity" and holder:
                    r.varint()          # (its SoundSource)
                    self.voices.append((holder - 1, r.varint(), r.f32(), r.f32()))
                self.sounds.append(holder - 1 if holder else r.str())
            elif name == "take_item_entity":
                eid, collector, count = r.varint(), r.varint(), r.varint()
                stack = self.data.get(eid, {}).get(mc.ITEM_DATA["kItem"])
                # (an orb of experience is taken too, and has a number there)
                self.takes.append((stack[0] if isinstance(stack, (tuple, list)) else None, collector, count))
            elif name == "set_health":
                self.health = r.f32()
                self.healths.append(self.health)
            elif name == "entity_event":
                self.events.append((r.i32(), r.u8()))
            elif name == "set_entity_link":
                led = r.i32()       # (who is led is told first - and Python reads what stands right of a "=" first)
                self.links[led] = r.i32()
            elif name == "animate":
                self.swings.append((r.varint(), r.u8()))
            elif name == "set_entity_data":
                eid = r.varint()
                self.data.setdefault(eid, {}).update({k: v[1] for k, v in mc.read_entity_data(r).items()})
            elif name == "level_particles":     # (the particle's id first; none of those an animal shows has options)
                self.particles.append(r.varint())
                if self.particles[-1] == mc.PARTICLE["kBlock"]:     # (...but a BLOCK's, the state it is a chip of)
                    state, _, _ = r.varint(), r.bool(), r.bool()
                    self.chips.append((state, (r.f64(), r.f64(), r.f64()), [r.f32() for _ in range(6)], r.varint()))
                elif self.particles[-1] == mc.PARTICLE["kBlockCrumble"]:
                    state, _, _, _ = r.varint(), r.bool(), r.bool(), r.take(24)
                    self.crumbs.append((state, [r.f32() for _ in range(6)], r.varint()))
                elif self.particles[-1] == mc.PARTICLE["kTrail"]:
                    to, colour, ticks = (r.f64(), r.f64(), r.f64()), r.i32(), r.varint()
                    loud = (r.bool(), r.bool())
                    self.trails.append(((r.f64(), r.f64(), r.f64()), to, colour, ticks, *loud))
            elif name == "update_mob_effect":   # entity, effect, amplifier, duration, flags
                self.effects.append((r.varint(), r.varint(), r.varint(), r.svarint()))
            elif name == "level_event":         # int type, BlockPos, int data, boolean globalEvent
                kind = r.i32()
                self.level_events.append((kind, mc.unpack_block_pos(r.u64()), r.i32()))
            elif name == "set_equipment":       # the entity, then (slot | 0x80 while more follow, stack)
                eid = r.varint()
                worn = self.worn.setdefault(eid, {})
                while True:
                    slot = r.u8()
                    stack = mc.read_item(r)
                    if stack:
                        worn[slot & 0x7F] = stack
                    else:
                        worn.pop(slot & 0x7F, None)
                    if not slot & 0x80:
                        break
            elif name == "block_destruction":   # who breaks it, BlockPos, the stage of its cracks as a byte
                eid = r.varint()
                self.cracks.append((eid, mc.unpack_block_pos(r.u64()), r.u8()))
            elif name == "set_entity_motion":
                self.thrown.append((r.varint(), mc.read_lp_vec3(r)))
            elif name == "set_passengers":
                eid = r.varint()
                self.sat.append((eid, tuple(r.varint() for _ in range(r.varint()))))
            elif name == "rotate_head":         # the entity, and its head's yaw as a byte
                eid = r.varint()
                self.heads[eid] = r.u8()
            elif name == "container_set_slot":
                window, _, slot = r.varint(), r.varint(), r.i16()
                if window == 0:
                    stack = mc.read_item(r)
                    self.slots[slot] = stack[:2] if stack else None
        del self.log[:]

    def block(self, x: int, y: int, z: int) -> int:
        if (x, y, z) in self.changed:
            return self.changed[(x, y, z)]
        chunk = self.chunks[(x >> 4, z >> 4)]
        if isinstance(chunk, (bytes, bytearray)):
            chunk = self.chunks[(x >> 4, z >> 4)] = mc.parse_chunk(mc.Reader(bytes(chunk)))
        return mc.chunk_block(chunk, x & 15, y, z & 15, MIN_Y)


def flat(y: int) -> int:
    """The state a flat world has at that height (FlatLevelGeneratorSettings.getDefault: bedrock, two of dirt, grass)."""
    return mc.BLOCK["kBedrock"] if y == MIN_Y else mc.BLOCK["kDirt"] if y < FLOOR - 1 else mc.BLOCK["kGrassBlock"] if y == FLOOR - 1 else 0


def scenarios() -> list[dict]:
    """The fixtures of `paths`. A place is local to the plot: x and z from 0 to 15, y 0 where one stands on the
    grass. `build`: fills (two corners and a block) and single blocks, in order."""
    out = []

    def add(name: str, *build, mob: str = "cow", start: tuple = START, goal: tuple = GOAL, attack: bool = False,
            off: tuple = (0.5, 0.5), wet: bool = False, follow: int = 0) -> None:
        """`off`: where in its cell the mob is summoned (the middle). `wet`: it is summoned in water - in a fluid
        a navigation asks at once, of a mob that does not stand. `follow`: with that FOLLOW_RANGE."""
        out.append({"name": name, "mob": mob, "build": build, "start": start, "goal": goal, "attack": attack, "off": off, "wet": wet,
                    "follow": follow})

    across = lambda x, y0, y1, block: ((x, y0, -1), (x, y1, SIZE), block)      # noqa: E731  a row from edge to edge
    air = "air"
    door = lambda block, more="": [((6, 0, 8), f"{block}[half=lower,facing=east{more}]"),      # noqa: E731
                                   ((6, 1, 8), f"{block}[half=upper,facing=east{more}]")]

    add("flat")
    add("flat, askew", start=(2, 0, 3), goal=(9, 0, 10))
    add("a slab to step on", across(6, 0, 0, "stone_slab"))
    add("a block to jump", across(6, 0, 0, "stone"))
    add("a wall of two with a gap", across(6, 0, 1, "stone"), ((6, 0, 10), (6, 1, 10), air))
    add("a wall of two with a gap too far", across(6, 0, 1, "stone"), ((6, 0, 13), (6, 1, 13), air))
    add("a wall of two: the search runs out", across(6, 0, 1, "stone"))
    add("stairs to a ledge", ((8, 0, 6), (12, 1, 10), "stone"), ((6, 0, 8), "oak_stairs[facing=east]"), ((7, 0, 8), "stone"),
        ((7, 1, 8), "oak_stairs[facing=east]"), goal=(10, 2, 8))
    add("a drop of three", ((1, 0, 7), (3, 2, 9), "stone"), start=(2, 3, 8))
    add("a drop of four: it stays", ((1, 0, 7), (3, 3, 9), "stone"), start=(2, 4, 8))
    add("a ditch", across(6, -1, -1, air))
    add("a ditch of two deep, two wide", ((6, -2, -1), (7, -1, SIZE), air))
    add("water to wade", ((6, -1, -1), (7, -1, SIZE), "water"))
    add("a pond to go round", ((5, -1, 7), (7, -1, 9), "water"))
    add("a fence with a gap", across(6, 0, 0, "oak_fence"), ((6, 0, 11), air))
    add("a gate that is open", across(6, 0, 0, "oak_fence"), ((6, 0, 8), "oak_fence_gate[facing=east,open=true]"))
    add("a gate that is shut, and a gap", across(6, 0, 0, "oak_fence"), ((6, 0, 8), "oak_fence_gate[facing=east]"), ((6, 0, 5), air))
    add("a wall of cobblestone with a gap", across(6, 0, 0, "cobblestone_wall"), ((6, 0, 10), air))
    add("a door that is shut, and a gap", across(6, 0, 1, "stone"), *door("oak_door"), ((6, 0, 10), (6, 1, 10), air))
    add("a door that is open", across(6, 0, 1, "stone"), *door("oak_door", ",open=true"))
    add("an iron door, and a gap", across(6, 0, 1, "stone"), *door("iron_door"), ((6, 0, 6), (6, 1, 6), air))
    add("trapdoors on the ground", ((6, 0, 6), (6, 0, 10), "oak_trapdoor"))
    add("a trapdoor over a hole", ((6, -1, 8), "oak_trapdoor[half=top]"), ((6, -2, 8), air))
    add("rails across, and a gap", across(6, 0, 0, "rail"), ((6, 0, 10), air))
    add("a cactus by the way", ((6, -1, 9), "sand"), ((6, 0, 9), "cactus"))
    add("a berry bush in the way", ((6, 0, 8), "sweet_berry_bush[age=2]"))
    add("magma in the floor", ((6, -1, 8), "magma_block"))
    add("magma under all the way", across(6, -1, -1, "magma_block"))
    add("a fire by the way", ((6, 0, 9), "fire"))
    add("honey to cross", ((6, -1, -1), (7, -1, SIZE), "honey_block"))
    add("powder snow in the floor", ((6, -1, 6), (7, -1, 10), "powder_snow"))
    add("powder snow in the way", ((6, 0, 6), (6, 0, 10), "powder_snow"))
    add("the target on a pillar: the search runs out", ((11, 0, 8), (11, 2, 8), "stone"), goal=(11, 3, 8))
    add("two ways round a block", ((6, 0, 8), (6, 1, 8), "stone"))
    add("two ways round a wall", ((6, 0, 6), (6, 1, 10), "stone"))
    add("leaves to climb", across(6, 0, 0, "oak_leaves[persistent=true]"))
    add("a wither rose in the way", ((6, 0, 8), "wither_rose"))
    add("a lava pool by the way", ((6, -1, 9), "lava"))
    add("grass and a flower in the way", ((5, 0, 8), "short_grass"), ((6, 0, 8), "dandelion"), ((7, 0, 8), "tall_grass"),
        ((7, 1, 8), "tall_grass[half=upper]"))
    add("a carpet and a layer of snow", ((5, 0, 7), (5, 0, 9), "white_carpet"), ((7, 0, 7), (7, 0, 9), "snow[layers=3]"))
    add("deep water", ((5, -2, -1), (7, -1, SIZE), "water"))
    # (Every cell of water costs eight, so a search looks at all there is on this side first.)
    add("a lake too wide", ((4, -1, -1), (9, -1, SIZE), "water"))
    # ...and with a follow range of 24 that is more than the 384 nodes it may look at: sixteen a block of the
    # range, from the tick after the attribute was set (Mob.onAttributeUpdated).
    add("a lake too wide, and a follow range of 24: the search stops at its count", ((4, -1, -1), (9, -1, SIZE), "water"), follow=24)
    add("the lure in the air", goal=(11, 4, 8))
    add("a maze", ((4, 0, 4), (4, 1, 11), "stone"), ((6, 0, 6), (6, 1, 13), "stone"), ((8, 0, 3), (8, 1, 10), "stone"),
        ((4, 0, 4), (8, 1, 4), "stone"), ((6, 0, 13), (9, 1, 13), "stone"))
    add("blocks to cut the corners of", ((4, 0, 5), "stone"), ((5, 0, 6), (5, 1, 6), "stone"), ((6, 0, 8), "stone_slab"),
        ((7, 0, 7), (7, 1, 7), "stone"), ((7, 0, 9), "stone"), ((8, 0, 10), (8, 1, 10), "stone"), ((4, 0, 3), "oak_fence"),
        ((6, -1, 5), air), ((8, -1, 8), (8, -2, 8), air), start=(2, 0, 3), goal=(9, 0, 10))
    add("a hill", ((5, 0, 5), (12, 0, 11), "stone_slab"), ((7, 0, 5), (12, 0, 11), "stone"), ((9, 1, 5), (12, 1, 11), "stone_slab"),
        ((10, 1, 6), (12, 1, 10), "stone"), ((11, 2, 7), (12, 2, 9), "stone"), goal=(11, 3, 8))
    # Where a search begins (WalkNodeEvaluator.getStart): over the water of what floats, at the bottom of what does
    # not (below), and - for a mob whose middle hangs over an edge - in the cell of a corner of its box.
    add("a cow in a pond: it begins on the water", ((1, -2, 6), (4, -1, 10), "water"), start=(2, -1, 8), wet=True)
    add("a cow on the edge of a ledge: it begins at a corner", ((1, 0, 7), (3, 2, 9), "stone"), start=(4, 3, 8), off=(0.3, 0.5))
    add("a low ceiling: no way for a cow", across(6, 1, 1, "stone"))
    add("a low ceiling: a pig goes under", across(6, 1, 1, "stone"), mob="pig")
    add("a chicken, flat", mob="chicken")
    add("a chicken wades: water costs it nothing", ((6, -1, -1), (7, -1, SIZE), "water"), mob="chicken")
    add("a chicken between two posts", ((6, 0, 8), (6, 0, SIZE), "oak_fence"), ((7, 0, -1), (7, 0, 7), "oak_fence"), mob="chicken")
    add("a horse, flat", mob="horse")
    add("a horse and a block", across(6, 0, 0, "stone"), mob="horse")
    add("a horse and a gap of one, a gap of two", across(6, 0, 1, "stone"), ((6, 0, 8), (6, 1, 8), air), ((6, 0, 10), (6, 1, 11), air),
        mob="horse")
    add("a horse by a cactus", ((6, -1, 10), "sand"), ((6, 0, 10), "cactus"), mob="horse")
    add("a horse by a pond", ((5, -1, 7), (7, -1, 9), "water"), mob="horse")
    add("a horse among blocks", ((5, 0, 5), "stone"), ((6, 0, 9), (6, 1, 9), "stone"), ((8, 0, 6), "stone_slab"), ((9, 0, 12), "stone"),
        ((7, -1, 3), air), mob="horse", start=(2, 0, 3), goal=(9, 0, 10))
    # A golem. `attack`: the path its attack asks for, to where its target stands - which it does in the tick it
    # finds the target in, one time in three, and only standing (it is summoned so: a mob that was just made
    # is in the air for a tick): played until it does. Without: whatever asks first, most often its walk
    # towards the target - to a place it draws.
    add("a golem walks towards its target", mob="iron_golem")
    add("a golem walks towards its target, by water", ((6, -1, -1), (7, -1, SIZE), "water"), mob="iron_golem")
    add("a golem attacks, flat", mob="iron_golem", attack=True)
    add("a golem and water: it does not float", ((6, -1, -1), (7, -1, SIZE), "water"), mob="iron_golem", attack=True)
    add("a golem and a drop of five: it has a target", ((1, 0, 7), (3, 4, 9), "stone"), mob="iron_golem", start=(2, 5, 8), attack=True)
    add("a golem and a gap of one, a gap of two", across(6, 0, 2, "stone"), ((6, 0, 8), (6, 2, 8), air), ((6, 0, 5), (6, 2, 6), air),
        mob="iron_golem", attack=True)
    add("a golem and a block: it steps up", across(6, 0, 0, "stone"), mob="iron_golem", attack=True)
    add("a golem in deep water: it begins at the bottom", ((1, -3, 6), (4, -1, 10), "water"), mob="iron_golem", start=(2, -1, 8),
        attack=True, wet=True)
    add("a golem among blocks", ((5, 0, 5), "stone"), ((6, 0, 9), (6, 2, 9), "stone"), ((8, 0, 6), "stone_slab"), ((9, 0, 12), "stone"),
        ((7, -1, 3), air), ((4, 0, 9), "cactus"), ((4, -1, 9), "sand"), mob="iron_golem", start=(2, 0, 3), goal=(9, 0, 10), attack=True)
    # A frog: what walks and swims (AmphibiousNodeEvaluator, with a frog's class of it). In water a cell is a node, and
    # the ones right over and under it; beside a solid block it is dearer; on land every step costs six; over a lily
    # pad and a big dripleaf there is nothing to stand on. `pool`: three deep, from edge to edge.
    pool = lambda x0, x1: ((x0, -3, -1), (x1, -1, SIZE), "water")       # noqa: E731
    # A strider: lava costs it nothing (PathType.LAVA), a cell in it is a place to stop at, and what stands in lava begins its
    # search at the top of that (WalkNodeEvaluator.getStart: canStandOnFluid). `melt`: two deep, from edge to edge.
    melt = lambda x0, x1: ((x0, -2, -1), (x1, -1, SIZE), "lava")        # noqa: E731
    add("a strider, flat", mob="strider")
    add("a strider and lava between", melt(5, 8), mob="strider")
    add("a strider in lava comes ashore", melt(0, 6), mob="strider", start=(2, -0.5, 8))
    add("a strider and a pond of lava to go straight over", ((5, -2, 5), (8, -1, 11), "lava"), mob="strider")
    add("a strider and a brook of water", ((6, -1, -1), (6, -1, SIZE), "water"), mob="strider")
    add("a frog, flat", mob="frog")
    add("a frog on land and a pond between", ((5, -2, -1), (8, -1, SIZE), "water"), mob="frog")
    add("a frog and a pond it may go round", ((5, -2, 6), (7, -1, 10), "water"), mob="frog")
    add("a frog and a block to jump, a gap beside it", across(6, 0, 0, "stone"), ((6, 0, 11), air), mob="frog")
    add("a frog in deep water", pool(1, 13), mob="frog", start=(2, -3, 8), goal=(10, -1, 8), wet=True)
    add("a frog in water, askew and down", pool(1, 13), mob="frog", start=(2, -1, 4), goal=(8, -3, 10), wet=True)
    add("a frog in water and a wall to swim over", pool(1, 13), ((6, -3, -1), (6, -2, SIZE), "stone"), mob="frog", start=(2, -3, 8),
        goal=(10, -3, 8), wet=True)
    add("a frog in water and a wall to dive under", pool(1, 13), ((6, -2, -1), (6, 1, SIZE), "stone"), mob="frog", start=(2, -1, 8),
        goal=(10, -1, 8), wet=True)
    add("a frog in water comes ashore", pool(1, 6), mob="frog", start=(2, -2, 8), wet=True)
    add("a frog on land after a lure in the water", pool(6, 13), mob="frog", goal=(10, -2, 8))
    add("a frog in water among pillars", pool(1, 13), ((4, -3, 8), (4, -1, 8), "stone"), ((6, -3, 6), (6, -1, 7), "stone"),
        ((7, -3, 9), (7, -1, 10), "stone"), ((8, -2, 8), "stone"), mob="frog", start=(2, -2, 8), goal=(10, -2, 8), wet=True)
    add("a frog in water under lily pads", pool(1, 13), ((3, 0, 5), (8, 0, 11), "lily_pad"), mob="frog", start=(2, -1, 8),
        goal=(10, 0, 8), wet=True)
    add("a frog on land and lily pads over a pond", ((5, -2, -1), (8, -1, SIZE), "water"), ((5, 0, 7), (8, 0, 9), "lily_pad"), mob="frog")
    add("a frog and a big dripleaf in the way", ((6, 0, 6), (6, 0, 10), "big_dripleaf"), mob="frog")
    add("a frog in water and trapdoors: it does not go in", pool(1, 13),
        ((6, -3, -1), (6, -1, SIZE), "oak_trapdoor[waterlogged=true,open=true]"), ((6, -3, 12), (6, -1, 12), "water"), mob="frog",
        start=(2, -2, 8), goal=(10, -2, 8), wet=True)
    add("a frog in water and slabs in it", pool(1, 13), ((5, -2, 6), (7, -2, 10), "stone_slab[waterlogged=true]"), mob="frog",
        start=(2, -2, 8), goal=(10, -2, 8), wet=True)
    add("a frog in a pit of water, the lure behind a wall: the search runs out", pool(1, 5), ((6, -3, -1), (6, 3, SIZE), "stone"),
        mob="frog", start=(2, -3, 8), goal=(9, 0, 8), wet=True)
    # An axolotl: AmphibiousNodeEvaluator as it is, with none of a frog's own of it.
    add("an axolotl, flat", mob="axolotl")
    add("an axolotl in deep water", pool(1, 13), mob="axolotl", start=(2, -3, 8), goal=(10, -1, 8), wet=True)
    add("an axolotl in water and a wall to swim over", pool(1, 13), ((6, -3, -1), (6, -2, SIZE), "stone"), mob="axolotl", start=(2, -3, 8),
        goal=(10, -3, 8), wet=True)
    add("an axolotl in water and a wall to dive under", pool(1, 13), ((6, -2, -1), (6, 1, SIZE), "stone"), mob="axolotl", start=(2, -1, 8),
        goal=(10, -1, 8), wet=True)
    add("an axolotl in water comes ashore", pool(1, 6), mob="axolotl", start=(2, -2, 8), wet=True)
    add("an axolotl in water among pillars", pool(1, 13), ((4, -3, 8), (4, -1, 8), "stone"), ((6, -3, 6), (6, -1, 7), "stone"),
        ((7, -3, 9), (7, -1, 10), "stone"), ((8, -2, 8), "stone"), mob="axolotl", start=(2, -2, 8), goal=(10, -2, 8), wet=True)
    return out


def walks() -> list[dict]:
    """The fixtures of `walk`: as those of `paths`, and what a walk over them shows - how a step, a jump, a
    fall and a floor that slides or holds go. No water: a mob that floats draws for every jump."""
    out = []

    def add(name: str, *build, mob: str = "cow", start: tuple = START, goal: tuple = GOAL) -> None:
        out.append({"name": name, "mob": mob, "build": build, "start": start, "goal": goal})

    across = lambda x, y0, y1, block: ((x, y0, -1), (x, y1, SIZE), block)      # noqa: E731
    air = "air"
    add("walk: flat")
    add("walk: flat, askew", start=(2, 0, 3), goal=(9, 0, 10))
    add("walk: a slab to step on", across(6, 0, 0, "stone_slab"))
    add("walk: a block to jump", across(6, 0, 0, "stone"))
    add("walk: a wall of two with a gap", across(6, 0, 1, "stone"), ((6, 0, 10), (6, 1, 10), air))
    add("walk: stairs to a ledge", ((8, 0, 6), (12, 1, 10), "stone"), ((6, 0, 8), "oak_stairs[facing=east]"), ((7, 0, 8), "stone"),
        ((7, 1, 8), "oak_stairs[facing=east]"), goal=(10, 2, 8))
    add("walk: a drop of three", ((1, 0, 7), (3, 2, 9), "stone"), start=(2, 3, 8))
    add("walk: a ditch", across(6, -1, -1, air))
    add("walk: a fence with a gap", across(6, 0, 0, "oak_fence"), ((6, 0, 11), air))
    add("walk: a carpet and a layer of snow", ((5, 0, 7), (5, 0, 9), "white_carpet"), ((7, 0, 7), (7, 0, 9), "snow[layers=3]"))
    add("walk: two ways round a block", ((6, 0, 8), (6, 1, 8), "stone"))
    add("walk: ice to cross", ((4, -1, -1), (8, -1, SIZE), "ice"))
    add("walk: soul sand to cross", ((5, -1, -1), (7, -1, SIZE), "soul_sand"))
    add("walk: honey to cross", ((6, -1, -1), (7, -1, SIZE), "honey_block"))
    add("walk: a block to jump from honey", ((4, -1, -1), (5, -1, SIZE), "honey_block"), across(6, 0, 0, "stone"))
    add("walk: slime to cross", ((5, -1, -1), (7, -1, SIZE), "slime_block"))
    add("walk: blocks to cut the corners of", ((4, 0, 5), "stone"), ((5, 0, 6), (5, 1, 6), "stone"), ((6, 0, 8), "stone_slab"),
        ((7, 0, 7), (7, 1, 7), "stone"), ((7, 0, 9), "stone"), ((8, 0, 10), (8, 1, 10), "stone"), ((4, 0, 3), "oak_fence"),
        ((6, -1, 5), air), ((8, -1, 8), (8, -2, 8), air), start=(2, 0, 3), goal=(9, 0, 10))
    add("walk: a hill", ((5, 0, 5), (12, 0, 11), "stone_slab"), ((7, 0, 5), (12, 0, 11), "stone"), ((9, 1, 5), (12, 1, 11), "stone_slab"),
        ((10, 1, 6), (12, 1, 10), "stone"), ((11, 2, 7), (12, 2, 9), "stone"), goal=(11, 3, 8))
    add("walk: a maze", ((4, 0, 4), (4, 1, 11), "stone"), ((6, 0, 6), (6, 1, 13), "stone"), ((8, 0, 3), (8, 1, 10), "stone"),
        ((4, 0, 4), (8, 1, 4), "stone"), ((6, 0, 13), (9, 1, 13), "stone"))
    add("walk: a pig, flat", mob="pig")
    add("walk: a pig and a block to jump", across(6, 0, 0, "stone"), mob="pig")
    add("walk: a pig under a low ceiling", across(6, 1, 1, "stone"), mob="pig")
    # A chicken: what is left of its fall is cut every tick it is in the air (Chicken.aiStep).
    add("walk: a chicken, flat", mob="chicken")
    add("walk: a chicken and a block to jump", across(6, 0, 0, "stone"), mob="chicken")
    add("walk: a chicken off a drop of three", ((1, 0, 7), (3, 2, 9), "stone"), start=(2, 3, 8), mob="chicken")
    add("walk: a chicken down stairs", ((1, 0, 6), (5, 1, 10), "stone"), ((6, 1, 8), "oak_stairs[facing=west]"), ((6, 0, 8), "stone"),
        ((7, 0, 8), "oak_stairs[facing=west]"), start=(3, 2, 8), mob="chicken")
    # A camel: two cells wide, a step of a block and a half, over fences too (setCanWalkOverFences). The floor it walks on
    # is stone: on grass it would graze, one tick in three hundred, and stand.
    floor = ((1, -1, 6), (13, -1, 12), "stone")
    add("walk: a camel, flat", floor, mob="camel")
    add("walk: a camel, flat, askew", ((1, -1, 2), (11, -1, 12), "stone"), start=(2, 0, 3), goal=(9, 0, 10), mob="camel")
    add("walk: a camel and a block to step on", floor, across(6, 0, 0, "stone"), mob="camel")
    add("walk: a camel and a fence to step over", floor, across(6, 0, 0, "oak_fence"), mob="camel")
    add("walk: a camel off a drop of three", floor, ((1, 0, 6), (4, 2, 11), "stone"), start=(2, 3, 8), mob="camel")
    add("walk: a camel and a gap of one, a gap of two", floor, across(6, 0, 2, "stone"), ((6, 0, 8), (6, 2, 8), air), ((6, 0, 10), (6, 2, 11), air),
        mob="camel")
    # A strider: over the grass, shivering; onto lava, over it and off it again. (Not among what emit-walks takes: its speed is
    # another off lava than on it, which is the game's to set.)
    add("walk: a strider, flat", mob="strider")
    add("walk: a strider over lava", ((5, -2, -1), (9, -1, SIZE), "lava"), mob="strider")
    add("walk: a strider over lava, askew", ((4, -2, -1), (8, -1, SIZE), "lava"), start=(2, 0, 3), goal=(9, 0, 9), mob="strider")
    add("walk: a strider and a step out of lava", ((3, -2, -1), (8, -1, SIZE), "lava"), across(9, 0, 0, "stone"), start=(1, 0, 8), mob="strider")
    return out


def _plain(v) -> str:
    """Component.getString of literal text: a text and its children."""
    if isinstance(v, str):
        return v
    return str(v.get("text", "")) + "".join(_plain(x) for x in v.get("extra", []))


_NUM = r"(-?[0-9.]+(?:[eE]-?[0-9]+)?)[dfb]?"


def _state(text: str) -> dict | None:
    """What `/data get entity` printed of a mob, of what a walk is: Pos, Motion, Rotation, OnGround, fall_distance."""
    def numbers(key: str, n: int):
        m = re.search(key + r": \[" + ", ".join([_NUM] * n) + r"\]", text)
        return [float(g) + 0.0 for g in m.groups()] if m else None     # (a tag has one zero: DoubleTag.valueOf)
    pos, vel, rot = numbers("Pos", 3), numbers("Motion", 3), numbers("Rotation", 2)
    ground = re.search(r"OnGround: " + _NUM, text)
    fall = re.search(r"fall_distance: " + _NUM, text)
    if not (pos and vel and rot and ground and fall):
        return None
    return {"pos": pos, "vel": vel, "rot": rot, "ground": int(float(ground.group(1))), "fall": float(fall.group(1))}


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: frozenset = frozenset()) -> None:
    lock = Lockstep(console_of(console))
    a = Watcher(port, name_a)
    a.begin(lock)
    lock.place((a,), "mob " + name_a + name_b)
    b = Watcher(port, name_b)
    b.begin(lock)
    lock.place((b,), "mob " + name_a + name_b)
    ox, oz = math.floor(a.pos[0]), math.floor(a.pos[2])

    def w(p: tuple) -> tuple:
        """A place of the plot, in the world: the plot lies east of A, which stands at its side."""
        return (ox + 3 + p[0], FLOOR + p[1], oz - SIZE // 2 + p[2])

    def at(p: tuple) -> str:
        return "%d %d %d" % w(p)

    lock.console("gamerule minecraft:spawn_mobs false")
    lock.console(f"op {name_a}")    # (after it joined: asked to op a name it has not seen, vanilla asks Mojang)
    lock.sync()
    a.c.send("debug_subscription_request", mc.debug_subscription_request("kEntityPaths", "kGoalSelectors", "kBrains"))
    lock.sync()
    park = (ox + 0.5, FLOOR, oz - 3.5)      # where B stands when it leads nobody

    def play(sc: dict) -> dict | None:
        """One scenario, once: the fixture, the mob, the ticks until its path is told. None: a path nobody asked
        for that this probe knows - or none at all."""
        mob = MOBS[sc["mob"]]
        lock.console("tp @e[tag=mp] %d -300 %d" % (ox, oz))    # (out of the world: what is left of the last scenario)
        lo, hi = (-1, -BELOW, -1), (SIZE, ABOVE, SIZE)
        lock.console(f"fill {at(lo)} {at((SIZE, -1, SIZE))} minecraft:dirt")
        lock.console(f"fill {at((-1, -1, -1))} {at((SIZE, -1, SIZE))} minecraft:grass_block")
        lock.console(f"fill {at((-1, 0, -1))} {at(hi)} minecraft:air")
        for step in sc["build"]:
            if len(step) == 3:
                lock.console(f"fill {at(step[0])} {at(step[1])} minecraft:{step[2]}")
            else:
                lock.console(f"setblock {at(step[0])} minecraft:{step[1]}")
        sx, sy, sz = w(sc["start"])
        sx, sz = sx + sc["off"][0], sz + sc["off"][1]
        gx, gy, gz = w(sc["goal"])
        if "lure" in mob:
            b.give(36, mob["lure"])
            b.select(0)
            lock.console(f"tp {name_b} {gx + 0.5!r} {gy} {gz + 0.5!r}")
        else:
            b.give(36, None)
            lock.console("tp %s %r %d %r" % (name_b, *park))
            lock.console(f'summon minecraft:{mob["prey"]} {gx + 0.5!r} {gy} {gz + 0.5!r} {{Tags:["mp"],NoAI:1b,PersistenceRequired:1b,Silent:1b}}')
        lock.sync()
        a.absorb()
        known = set(a.mobs)
        summoned[0] += 1
        tag = f"mw{summoned[0]}"
        lock.console(f'summon minecraft:{sc["mob"]} {sx!r} {sy} {sz!r} {{Tags:["mp","{tag}"],PersistenceRequired:1b'
                     + (",OnGround:1b" if sc["attack"] and not sc["wet"] else "") + mob.get("tag", "")
                     + (f',attributes:[{{id:"minecraft:follow_range",base:{sc["follow"]}d}}]' if sc["follow"] else "") + "}")
        lock.sync()
        a.absorb()
        kind = mc.ENTITY_TYPE["k" + "".join(part.capitalize() for part in sc["mob"].split("_"))]
        made = [eid for eid, (etype, _) in a.mobs.items() if eid not in known and etype == kind]
        out = {"name": sc["name"], "mob": "minecraft:" + sc["mob"], "floats": mob["floats"], "start": [sx, float(sy), sz], "wet": sc["wet"],
               "follow": sc["follow"], "attack": sc["attack"],
               "goal": [gx, gy, gz], "path": None, "asker": None, "ticks": 0, "blocks": []}
        if len(made) != 1 or list(a.mobs[made[0]][1]) != out["start"]:
            print(f"{sc['name']}: the mob was not shown where it was summoned ({[a.mobs[e] for e in made]})")
            return out
        eid = made[0]
        if mob.get("brain"):
            # The first way it is told to go *to the lure*. Its sensor looks once in twenty ticks - the nineteenth at the latest -
            # and until then it is about something else: one in water sets off for land in its first tick (TryFindLand), one on
            # land may stroll. In the tick it is tempted in the way it has is searched again (MoveToTargetSink.tick: its target is
            # more than two blocks from the last), or in the one after it gets its first. It has no speed, so that is from the cell
            # it was put in: in water it only floats up meanwhile, two thirds of a block in twenty-one ticks and still in the
            # water. Where it was as the tick began that it asked in is where its search began.
            stood = asked(tag)
            for tick in range(1, 22):
                lock.run(1)
                a.absorb()
                path = a.values.get((eid, PATHS))
                if path and tuple(path["target"]) == (gx, gy, gz):
                    out.update(ticks=tick, asker="MoveToTargetSink", path=path, start=list(stood["pos"]))
                    out["blocks"] = [[x, y, z, a.block(x, y, z)] for x in range(w(lo)[0], w(hi)[0] + 1)
                                     for y in range(w(lo)[1] - 1, w(hi)[1] + 1) for z in range(w(lo)[2], w(hi)[2] + 1) if a.block(x, y, z) != flat(y)]
                    return out
                stood = asked(tag) or stood
            return None
        # A golem looks for its target one time in three, and asks for no path before it has one.
        for tick in range(1, 2 if sc["attack"] else 60 if "prey" in mob else 10):
            lock.run(1)
            a.absorb()
            if a.values.get((eid, PATHS)):
                out["ticks"] = tick
                break
        else:
            if not sc["attack"]:
                print(f"{sc['name']}: no path while {[name for _, runs, name in a.values.get((eid, GOALS)) or [] if runs]} run")
            return None
        running = [name for _, runs, name in a.values.get((eid, GOALS)) or [] if runs]
        askers = [name for name in running if name in ASKERS]
        if len(askers) != 1 or (sc["attack"] and askers[0] != "MeleeAttackGoal"):
            print(f"{sc['name']}: a path while {running} run - played again")
            return None
        out["asker"] = askers[0]
        out["path"] = a.values[(eid, PATHS)]
        out["blocks"] = [[x, y, z, a.block(x, y, z)]
                         for x in range(w(lo)[0], w(hi)[0] + 1) for y in range(w(lo)[1] - 1, w(hi)[1] + 1) for z in range(w(lo)[2], w(hi)[2] + 1)
                         if a.block(x, y, z) != flat(y)]
        return out

    summoned = [0]

    def asked(tag: str) -> dict | None:
        """The mob of that tag as `/data get entity` shows it to an operator. (Waited for as `query` does: see there.)"""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(f"data get entity @e[tag={tag},limit=1]"))
        for _ in range(5):
            lock.sync()
            for kind, data in a.log[mark:]:
                if kind == "system_chat":
                    said = mc.Reader(bytes.fromhex(data)).nbt()
                    if isinstance(said, dict) and said.get("translate") == "commands.data.entity.query":
                        return _state(_plain(said["with"][-1]))
                    if isinstance(said, dict) and said.get("color") == "red":
                        return None
        return None

    def walk(sc: dict) -> dict:
        """One walk: the fixture, the lure, a mob of an even id, and its state after every tick until it has
        stood for ten."""
        mob = MOBS[sc["mob"]]
        lock.console("tp @e[tag=mp] %d -300 %d" % (ox, oz))
        lo, hi = (-1, -BELOW, -1), (SIZE, ABOVE, SIZE)
        lock.console(f"fill {at(lo)} {at((SIZE, -1, SIZE))} minecraft:dirt")
        lock.console(f"fill {at((-1, -1, -1))} {at((SIZE, -1, SIZE))} minecraft:grass_block")
        lock.console(f"fill {at((-1, 0, -1))} {at(hi)} minecraft:air")
        for step in sc["build"]:
            if len(step) == 3:
                lock.console(f"fill {at(step[0])} {at(step[1])} minecraft:{step[2]}")
            else:
                lock.console(f"setblock {at(step[0])} minecraft:{step[1]}")
        sx, sy, sz = w(sc["start"])
        sx, sz = sx + 0.5, sz + 0.5
        gx, gy, gz = w(sc["goal"])
        b.give(36, mob["lure"])
        b.select(0)
        lock.console(f"tp {name_b} {gx + 0.5!r} {gy} {gz + 0.5!r}")
        lock.sync()
        a.absorb()
        kind = mc.ENTITY_TYPE["k" + "".join(part.capitalize() for part in sc["mob"].split("_"))]
        out = {"name": sc["name"], "mob": "minecraft:" + sc["mob"], "lure": [gx + 0.5, float(gy), gz + 0.5], "id": None, "states": [],
               "blocks": []}
        # What thinks with a Brain is tempted when its sensor has its turn, and may stroll before that: it stands, its speed
        # nought, until it has the path to B. (And, a camel, on its feet for the fifty-two ticks that getting up takes: it may
        # go at once - before that it holds still, whatever its speed -, and does not lie down in the next 348.)
        follows = mob.get("follows")
        stands = "" if not follows else (',OnGround:1b,LastPoseTick:%dL,attributes:[{id:"minecraft:movement_speed",base:0d}]'
                                         % (game_time() - 52))
        for _ in range(8):      # (an id is the next one, or a slot that was free: until it is even)
            known = set(a.mobs)
            summoned[0] += 1
            tag = f"mw{summoned[0]}"
            lock.console(f'summon minecraft:{sc["mob"]} {sx!r} {sy} {sz!r} {{Tags:["mp","{tag}"],PersistenceRequired:1b{stands}}}')
            lock.sync()
            a.absorb()
            made = [eid for eid, (etype, _) in a.mobs.items() if eid not in known and etype == kind]
            if len(made) != 1:
                print(f"{sc['name']}: the mob was not shown ({made})")
                return out
            if made[0] % 2 == 0:
                break
            lock.console(f"tp @e[tag={tag}] {ox} -300 {oz}")
        else:
            print(f"{sc['name']}: no even id in eight")
            return out
        out["id"] = made[0]
        if follows:
            # (It looks at B - its pitch is recorded - only once the sensor that tells whom it sees has had its first turn too,
            # which is drawn as the other's is: EntityTracker.isVisibleBy. Until then LookAtTargetSink ends as it begins.)
            for _ in range(45):
                lock.run(1)
                a.absorb()
                path = a.values.get((made[0], PATHS))
                runs = " ".join((a.values.get((made[0], BRAINS)) or {}).get("behaviors", []))
                if path and tuple(path["target"]) == (gx, gy, gz) and follows in runs and "LookAtTargetSink" in runs:
                    break
            else:
                print(f"{sc['name']}: it never had the way to who leads it, or never looked there")
                return out
            lock.run(5)
            lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
            lock.sync()
        first = asked(tag)
        if first is None:
            print(f"{sc['name']}: /data get entity said nothing of the mob")
            return out
        out["states"].append(first)
        out["blocks"] = [[x, y, z, a.block(x, y, z)]
                         for x in range(w(lo)[0], w(hi)[0] + 1) for y in range(w(lo)[1] - 1, w(hi)[1] + 1) for z in range(w(lo)[2], w(hi)[2] + 1)
                         if a.block(x, y, z) != flat(y)]
        still = 0
        for _ in range(WALK_TICKS):
            lock.run(1)
            state = asked(tag)
            if state is None:
                break
            moved = state["pos"] != out["states"][-1]["pos"]
            out["states"].append(state)
            still = 0 if moved or len(out["states"]) < 20 else still + 1
            if still >= 10:
                break
        return out

    def clear_plot() -> None:
        lock.console("tp @e[tag=mp] %d -300 %d" % (ox, oz))
        lock.console(f"fill {at((-1, -BELOW, -1))} {at((SIZE, -1, SIZE))} minecraft:dirt")
        lock.console(f"fill {at((-1, -1, -1))} {at((SIZE, -1, SIZE))} minecraft:grass_block")
        lock.console(f"fill {at((-1, 0, -1))} {at((SIZE, ABOVE, SIZE))} minecraft:air")

    def summon_even(mob: str, x: float, y: float, z: float, more: str = "") -> tuple:
        """A mob of an even id (which of two ticks it thinks in is its id's parity): its id and its tag. (This
        server hands out the ids of what is gone again, the last one first - and what this throws away is odd.)"""
        kind = mc.ENTITY_TYPE["k" + "".join(part.capitalize() for part in mob.split("_"))]
        for _ in range(64):
            known = set(a.mobs)
            summoned[0] += 1
            tag = f"mw{summoned[0]}"
            lock.console(f'summon minecraft:{mob} {x!r} {y!r} {z!r} {{Tags:["mp","{tag}"],PersistenceRequired:1b{more}}}')
            lock.sync()
            a.absorb()
            made = [eid for eid, (etype, _) in a.mobs.items() if eid not in known and etype == kind]
            if len(made) == 1 and made[0] % 2 == 0:
                return made[0], tag
            lock.console(f"tp @e[tag={tag}] {ox} -300 {oz}")
            if more.count("Passengers") % 2:    # (who comes with one or three takes an even number of ids: one more, or the next is odd again)
                lock.console(f'summon minecraft:armor_stand {ox} -300 {oz} {{Tags:["mp"]}}')
        raise SystemExit(f"no {mob} of an even id in sixty-four")

    def running(eid: int) -> list:
        return sorted(name for _, runs, name in a.values.get((eid, GOALS)) or [] if runs)

    def steps_part() -> list:
        """What is heard of a mob as it goes, tick by tick: (name, {fact: value})."""
        out = []
        report = json.loads((ROOT / ".cache" / "mc" / mc.META["version"] / "reports" / "registries.json").read_text())
        sound_name = {v["protocol_id"]: k.split(":", 1)[1] for k, v in report["minecraft:sound_event"]["entries"].items()}
        chime = mc.SOUND["kBlockAmethystBlockChime"]
        origin = w((0, 0, 0))
        THROWN = ',attributes:[{id:"minecraft:movement_speed",base:0d}],Motion:[2.0d,0.0d,0.0d]'

        def listen(ticks: int, drawn: bool = False) -> list:
            """[tick, sound, source, place in the plot, volume, pitch] of every step, stroke and chime of so many ticks. A
            chime's pitch is drawn, and all of a stroke but which it is and when (`drawn`: it is kept up by jumps)."""
            got = []
            for tick in range(1, ticks + 1):
                mark = len(a.heard)
                lock.run(1)
                a.absorb()
                for sound, source, at, volume, pitch in a.heard[mark:]:
                    if sound not in mc.STEP_SOUNDS and sound != chime:
                        continue
                    if sound == chime:
                        pitch = 0.5 <= pitch <= 1.7
                    row = [tick, sound_name[sound], source]
                    got.append(row + ([0 < volume <= 1, 0.6 <= pitch <= 1.4] if drawn else [[v - o for v, o in zip(at, origin)], volume, pitch]))
            return got

        def thrown(name: str, mob: str, more: str = "", floor: str = "", y: float = 0.0, ticks: int = 8) -> None:
            clear_plot()
            for cell, block in (((-1, 0), floor), ((0, 1), "white_carpet" if y == 0.0625 else "")):
                if block:
                    lock.console(f"fill {at((0, cell[0], 8))} {at((SIZE, cell[0], 8))} minecraft:{block}")
            x, _, z = w((2, 0, 8))
            summon_even(mob, x + 0.5, FLOOR + y, z + 0.5, THROWN + more)
            out.append((name, {"heard": listen(ticks)}))

        lock.console("difficulty easy")
        lock.console("time set 18000")
        b.give(36, None)
        b.select(0)
        lock.console("tp %s %r %d %r" % (name_b, *park))
        lock.sync()
        # ---- every kind, thrown along the grass: three steps, in the ticks 2, 3 and 5
        for mob in ("creeper", "snow_golem", "vindicator", "sheep", "polar_bear", "armadillo", "iron_golem", "zombie", "husk",
                    "zombified_piglin", "skeleton", "stray", "wither_skeleton", "spider", "cave_spider", "piglin", "zoglin", "hoglin", "goat",
                    "sniffer", "frog", "silverfish", "endermite"):
            thrown(f"{mob} on grass", mob)
        for mob, more in (("cow", ',sound_variant:"minecraft:classic"'), ("cow", ',sound_variant:"minecraft:moody"'), ("pig", ""), ("chicken", "")):
            thrown(f"{mob}{more} on grass", mob, more)
            thrown(f"a young {mob}{more} on grass", mob, more + ",Age:-24000")
        thrown("a silent creeper", "creeper", ",Silent:1b")
        # ---- a camel, by what it is on (#camel_sand_step_sound_blocks)
        for floor in ("", "sand", "red_sand", "white_concrete_powder", "white_concrete", "sandstone"):
            thrown(f"camel on {floor or 'grass'}", "camel", "", floor)
        # ---- the block: its own sound, volume and pitch; what lies on it says nothing
        for floor in ("stone", "gold_block", "white_wool", "gravel", "amethyst_block", "oak_planks"):
            thrown(f"creeper on {floor}", "creeper", "", floor)
        thrown("creeper on a carpet on stone", "creeper", "", "stone", 0.0625)
        # ---- a tick in the order it is heard: what hurt it, where it fell, its step, the hiss of its fire
        def everything(ticks: int) -> list:
            """[tick, sound] of all that is heard in so many ticks, in the order it came."""
            got = []
            for tick in range(1, ticks + 1):
                mark = len(a.heard)
                lock.run(1)
                a.absorb()
                got += [[tick, sound_name[heard[0]]] for heard in a.heard[mark:]]
            return got

        STANDS = THROWN.split(",Motion")[0]
        for name, floor, up, more, ticks in (
                ("a poisoned creeper", "", 0.0, THROWN + ',active_effects:[{id:"minecraft:poison",duration:26}]', 8),
                ("a creeper thrown up onto amethyst", "amethyst_block", 0.0, STANDS + ",Motion:[0.2d,1.5d,0.0d]", 40),
                ("a burning creeper that falls into a cauldron", "", 5.85, STANDS + ",Fire:219s", 16)):
            clear_plot()
            if floor:
                lock.console(f"fill {at((0, -1, 8))} {at((SIZE, -1, 8))} minecraft:{floor}")
            if "Fire" in more:
                lock.console(f"setblock {at((2, 0, 8))} minecraft:water_cauldron[level=3]")
            x, _, z = w((2, 0, 8))
            summon_even("creeper", x + 0.5, FLOOR + up, z + 0.5, more)
            out.append((name, {"heard": everything(ticks)}))
        # ---- in the water, off its bottom: a stroke
        for mob in ("pig", "zombie", "polar_bear"):
            clear_plot()
            lock.console(f"fill {at((0, 0, 6))} {at((12, 4, 10))} minecraft:glass")
            lock.console(f"fill {at((1, 0, 7))} {at((11, 3, 9))} minecraft:water")
            x, _, z = w((2, 0, 8))
            summon_even(mob, x + 0.5, FLOOR + 1.5, z + 0.5, THROWN.replace("2.0d", "1.0d"))
            out.append((f"{mob} in water", {"heard": listen(8, drawn=True)}))
        # ---- led by its food over a row of blocks: which are heard, in which ticks (the walks are the same to the bit)
        lock.console("difficulty peaceful")
        for mob, row in (("cow", ("stone", "oak_planks", "sand", "gold_block", "white_wool", "gravel", "stone")),
                         ("pig", ("stone", "oak_planks", "sand", "gold_block", "white_wool", "gravel", "stone")),
                         ("chicken", ("stone",) * 7), ("cow", ("amethyst_block",) * 7)):
            clear_plot()
            for i, block in enumerate(row):
                lock.console(f"fill {at((3 + i, -1, 7))} {at((3 + i, -1, 9))} minecraft:{block}")
            (sx, sy, sz), (gx, gy, gz) = w(START), w(GOAL)
            b.give(36, MOBS[mob]["lure"])
            b.select(0)
            lock.console(f"tp {name_b} {gx + 0.5!r} {gy} {gz + 0.5!r}")
            lock.sync()
            summon_even(mob, sx + 0.5, float(sy), sz + 0.5, ',sound_variant:"minecraft:classic"')
            out.append((f"{mob} led over {', '.join(dict.fromkeys(row))}", {"heard": listen(100)}))
        b.give(36, None)
        clear_plot()
        lock.console("time set 1000")
        lock.sync()
        return out

    def sizes_part() -> list:
        """What asks how large a mob is now, step by step: (name, {fact: value}). None of them goes anywhere by itself: its speed
        is nought - and what would still jump, beside a block, or lie down does not think (NoAI)."""
        out = []
        X, Y, Z = w((0, 0, 0))
        HARDY = ',OnGround:1b,Health:100f,attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:max_health",base:100d}]'
        YOUNG, STILL = ",Age:-24000", ",NoAI:1b"
        # A camel that is made with a tag is as old in its pose as the game, if the tag does not say: from its four hundredth tick
        # on it may lie down in its first. One that stands has stood for sixty (as in `camel`), one that lies lies since now.
        STANDS, LIES = (lambda now: f",LastPoseTick:{now - 60}L"), (lambda now: f",LastPoseTick:{-now}L")     # noqa: E731
        BODIES = {"a cow": ("cow", ""), "a calf": ("cow", YOUNG), "a hen": ("chicken", ""), "a chick": ("chicken", YOUNG),
                  "a pig": ("pig", ""), "a piglet": ("pig", YOUNG), "a polar bear's cub": ("polar_bear", YOUNG),
                  "a zombie": ("zombie", ""), "a young zombie": ("zombie", ",IsBaby:1b"), "a camel": ("camel", STANDS),
                  "a camel that lies": ("camel", LIES), "a young camel that lies": ("camel", lambda now: LIES(now) + YOUNG),
                  "a shut shulker": ("shulker", ""), "an open shulker": ("shulker", ",Peek:100b")}

        def begin() -> None:
            away()
            clear_plot()

        def put(what: str, x: float, y: float, z: float, more: str = HARDY) -> str:
            """One of BODIES at a place of the plot: its tag."""
            mob, of_it = BODIES[what]
            summoned[0] += 1
            lock.console(f'summon minecraft:{mob} {X + x!r} {Y + y!r} {Z + z!r} {{Tags:["mp","mw{summoned[0]}"],PersistenceRequired:1b'
                         + (of_it(game_time()) if callable(of_it) else of_it) + more + "}")
            lock.sync()
            return f"mw{summoned[0]}"

        lock.console("difficulty easy")
        lock.console("time set 18000")
        lock.console(f"gamemode creative {name_b}")
        b.give(36, None)
        b.select(0)
        lock.console("tp %s %r %d %r" % (name_b, *park))
        lock.sync()
        lock.run(max(0, 100 - game_time()))     # (a camel that has stood for a while, in a game that is younger than that)

        # ---- a TNT that goes off in its first tick, three or four blocks from each of them: how fast each is then, and what is
        # left of its hundred points. (What the blast breaks is drawn, and is broken last.)
        def blast(name: str, slabs: bool, *around: tuple) -> None:
            begin()
            # (Two blocks of them each way, for it is on the corner of four: two blocks from their edge.)
            for one, two in (((5, 7), (5, 8)), ((10, 7), (10, 8)), ((7, 5), (8, 5)), ((7, 10), (8, 10))) if slabs else ():
                lock.console(f"fill {at((one[0], 0, one[1]))} {at((two[0], 0, two[1]))} minecraft:smooth_stone_slab")
            tags = {what: put(what, x, 0.0, z, HARDY + (STILL if "shulker" in what else "")) for what, x, z in around}
            lock.run(25)        # (a shulker opens by a twentieth a tick)
            lock.console(f"summon minecraft:tnt {X + 8.0!r} {float(Y)!r} {Z + 8.0!r} {{fuse:1s}}")
            lock.sync()
            lock.run(1)
            out.append((f"a blast {name}", {what: ((asked(tag) or {}).get("vel"), of_tag(tag, "Health")) for what, tag in tags.items()}))

        blast("beside a calf, a cow, a lying camel and an open shulker", False,
              ("a calf", 5.0, 8.0), ("a cow", 11.0, 8.0), ("a camel that lies", 8.0, 4.0), ("an open shulker", 8.5, 12.5))
        blast("beside a chick, a piglet, a cub and a young zombie", False,
              ("a chick", 5.0, 8.0), ("a piglet", 11.0, 8.0), ("a polar bear's cub", 8.0, 5.0), ("a young zombie", 8.0, 11.0))
        blast("behind slabs of a calf, a cow, a lying camel and a standing one", True,
              ("a calf", 4.0, 8.0), ("a cow", 12.0, 8.0), ("a camel that lies", 8.0, 3.5), ("a camel", 8.0, 12.5))

        # ---- a piston before each of them: how far it is from the piston's back when the arm is out. `ceiling`: how far from there
        # one begins, a block over the floor. (None of them thinks: beside a block one that begins a stroll jumps.)
        def pistons(name: str, up: int, ceiling: int, *before: tuple) -> None:
            begin()
            tags = {}
            for i, (what, x) in enumerate(before):
                z = 1 + 4 * i
                if ceiling:
                    lock.console(f"fill {at((2 + ceiling, 1, z))} {at((7, 1, z))} minecraft:stone")
                lock.console(f"setblock {at((2, up, z))} minecraft:piston[facing=east]")
                tags[what] = put(what, 2 + x, 0.0, z + 0.5, STILL)
            lock.run(2)
            for i in range(len(before)):
                lock.console(f"setblock {at((1, up, 1 + 4 * i))} minecraft:redstone_block")
            lock.sync()
            lock.run(5)
            out.append((f"a piston {name}", {what: (asked(tag) or {}).get("pos") for what, tag in tags.items()}))

        pistons("on the floor, a ceiling a block over it", 0, 2, ("a calf", 1.5), ("a cow", 1.5), ("a hen", 1.5), ("a young zombie", 1.5))
        pistons("on the floor, the ceiling a block further on", 0, 3, ("a camel that lies", 1.9), ("a camel", 1.9))
        pistons("a block over the floor", 1, 0, ("a calf", 1.5), ("a cow", 1.5))
        # ...and a shulker on the south side of a stone, which open is a block longer to the south, with a stone beside that block
        begin()
        lanes = ((3, "a shut shulker"), (10, "an open shulker"))
        for z, _ in lanes:
            lock.console(f"setblock {at((3, 0, z - 1))} minecraft:stone")
            lock.console(f"setblock {at((4, 0, z + 1))} minecraft:stone")
            lock.console(f"setblock {at((2, 0, z))} minecraft:piston[facing=east]")
        tags = {what: put(what, 3.5, 0.0, z + 0.5, STILL + ",AttachFace:2b") for z, what in lanes}
        lock.run(25)
        for z, _ in lanes:
            lock.console(f"setblock {at((1, 0, z))} minecraft:redstone_block")
        lock.sync()
        lock.run(5)
        out.append(("a piston before a shulker on a wall", {
            what: ((asked(tag) or {}).get("pos"), of_tag(tag, "AttachFace"), of_tag(tag, "Peek")) for what, tag in tags.items()}))

        # ---- which volumes hold it - from a hundredth inside its side and its back on, and from a hundredth outside - and how a
        # stand turns to its eyes
        def holds(selector: str, x: float, y: float, z: float) -> bool:
            return query(f"@e[{selector},x={x:.4f},y={y:.4f},z={z:.4f},dx=0,dy=0,dz=0,limit=1]", "Air") is not None

        def measured(name: str, selector: str, x: float, y: float, z: float, width: float, height: float) -> None:
            lock.console(f"rotate @e[tag=looks,limit=1] facing entity @e[{selector},limit=1] eyes")
            lock.sync()
            out.append((f"the size of {name}", {
                "its side": [holds(selector, x + width / 2 + off, y, z) for off in (-0.01, 0.01)],
                "its back": [holds(selector, x, y + height + off, z) for off in (-0.01, 0.01)],
                "looked at": of_tag("looks", "Rotation")}))

        begin()
        lock.console(f'summon minecraft:armor_stand {X + 13.5!r} {float(Y)!r} {Z + 8.5!r} {{Tags:["mp","looks"]}}')
        for what, width, height in (("a cow", 0.9, 1.4), ("a calf", 0.45, 0.7), ("a chick", 0.3, 0.4), ("a piglet", 0.45, 0.45),
                                    ("a polar bear's cub", 0.7, 0.7), ("a young zombie", 0.49, 0.98), ("a camel", 1.7, 2.375),
                                    ("a camel that lies", 1.7, 0.945), ("a young camel that lies", 0.95, 0.425),
                                    ("a shut shulker", 1.0, 1.0), ("an open shulker", 1.0, 2.0)):
            tag = put(what, 8.5, 0.0, 8.5, STILL)
            lock.run(25 if "shulker" in what else 1)
            measured(what, f"tag={tag}", X + 8.5, float(Y), Z + 8.5, width, height)
            lock.console(f"tp @e[tag={tag}] {ox} -300 {oz}")
        for name, keys, height in (("a player", 0x00, 1.8), ("a player that sneaks", 0x20, 1.5)):
            b.c.send("player_input", bytes([keys]))
            lock.sync()
            lock.sync()     # (its pose is its next tick's)
            measured(name, f"type=player,name={name_b}", park[0], float(park[1]), park[2], 0.6, height)
        b.c.send("player_input", bytes([0x00]))
        lock.sync()

        # ---- down on farmland from three blocks up: what is dirt then
        begin()
        fallen = ("a cow", "a calf", "a pig", "a piglet", "a hen", "a zombie", "a young zombie")
        for i, what in enumerate(fallen):
            lock.console(f"setblock {at((2 * i + 1, -1, 8))} minecraft:farmland[moisture=7]")
            put(what, 2 * i + 1.5, 3.0, 8.5, HARDY.replace("OnGround:1b", "OnGround:0b"))
        lock.run(45)        # (a hen flutters down, by 0.11 a tick at the most)
        a.absorb()
        DIRT = mc.BLOCK["kDirt"]
        out.append(("farmland under what comes down on it", {what: a.block(*w((2 * i + 1, -1, 8))) == DIRT for i, what in enumerate(fallen)}))

        # ---- in the water under a geyser's gas: who breathes it (every tenth tick of the game). Its eyes have to be over the water,
        # a block over what is water: a calf's are at 0.69 and a cow's at 1.3, a camel's at 0.845 and, standing, at 2.275.
        begin()
        lock.console(f"fill {at((7, 0, 7))} {at((9, 3, 9))} minecraft:glass")
        lock.console(f"fill {at((8, 0, 8))} {at((8, 3, 8))} minecraft:air")
        lock.console(f"setblock {at((8, 0, 8))} minecraft:potent_sulfur")
        lock.console(f"setblock {at((8, 1, 8))} minecraft:water")
        in_it = (("a calf", 1.0), ("a cow", 1.0), ("a calf", 1.75), ("a camel that lies", 1.75), ("a camel", 1.75))
        tags = {(what, y): put(what, 8.5, y, 8.5, STILL) for what, y in in_it}
        lock.run(10)
        out.append(("who breathes a geyser's gas", {f"{what} {y} up": "nausea" in (of_tag(tag, "active_effects") or "")
                                                    for (what, y), tag in tags.items()}))

        # ---- a pig before a shulker on a wall, tick by tick: it stands in one that is open, and before one that is shut. (It is put
        # there: by itself it would not get in, a shulker is a wall to whoever moves.)
        begin()
        for x, what in ((3, "an open shulker"), (9, "a shut shulker")):
            lock.console(f"setblock {at((x, 0, 4))} minecraft:stone")
            put(what, x + 0.5, 0.0, 5.5, STILL + ",AttachFace:2b")
        lock.run(30)
        pigs = {what: put("a pig", x + 0.5, 0.0, 7.2) for x, what in ((3, "an open shulker"), (9, "a shut shulker"))}
        facts = {}
        for tick in range(1, 13):
            lock.run(1)
            for what, tag in pigs.items():
                state = asked(tag) or {}
                facts[f"{what}, tick {tick:2d}"] = (state.get("pos"), state.get("vel"))
        out.append(("a pig before a shulker", facts))

        # ---- a spawner that is to make a calf, and one a cow, each where a hen hangs a block over the grass
        begin()
        lock.console("time set 1000")
        for x in (4.5, 11.5):
            put("a hen", x, 1.0, 8.5, STILL)
        known = len(a.added)
        for x, more in ((4, YOUNG), (11, "")):
            lock.console(f"setblock {at((x, -1, 12))} minecraft:spawner{{Delay:1s,MinSpawnDelay:400s,MaxSpawnDelay:400s,SpawnCount:1s,SpawnData:"
                         f'{{entity:{{id:"minecraft:cow",Pos:[{X + x + 0.5!r}d,{float(Y)!r}d,{Z + 8.5!r}d]{more}}}}}}}')
        lock.sync()
        lock.run(6)
        a.absorb()
        out.append(("spawners under hens", {"made at": [[v - o for v, o in zip(a.mobs[eid][1], (X, Y, Z))] for eid in new_of("kCow", known)]}))
        # ...a turtle and a young one under a hen a quarter of a block up, a camel that stands and one that lies under one a block up.
        # (Of rules of their own, that ask nothing: by themselves both come on sand alone.)
        for mob, kind, small, up in (("turtle", "kTurtle", YOUNG, 0.25), ("camel", "kCamel", ",LastPoseTick:-1L", 1.0)):
            begin()
            for x in (4.5, 11.5):
                put("a hen", x, up, 8.5, STILL)
            known = len(a.added)
            for x, more in ((4, small), (11, "")):
                lock.console(f"setblock {at((x, -1, 12))} minecraft:spawner{{Delay:1s,MinSpawnDelay:400s,MaxSpawnDelay:400s,SpawnCount:1s,SpawnData:"
                             f'{{entity:{{id:"minecraft:{mob}",Pos:[{X + x + 0.5!r}d,{float(Y)!r}d,{Z + 8.5!r}d]{more}}},custom_spawn_rules:{{}}}}}}')
            lock.sync()
            lock.run(6)
            a.absorb()
            out.append((f"spawners of a {mob} under hens", {"made at": [[v - o for v, o in zip(a.mobs[eid][1], (X, Y, Z))]
                                                                       for eid in new_of(kind, known)]}))

        # ---- a channel a block wide each, five blocks from its source: a third of a block of water. Who is lifted off the floor?
        begin()
        lock.console(f"fill {at((0, 0, 0))} {at((7, 1, 10))} minecraft:stone")
        waders = ("a chick", "a hen", "a polar bear's cub", "a piglet", "a calf")
        for i in range(len(waders)):
            lock.console(f"fill {at((1, 0, 2 * i + 1))} {at((6, 1, 2 * i + 1))} minecraft:air")
            lock.console(f"setblock {at((1, 0, 2 * i + 1))} minecraft:water")
        lock.sync()
        lock.run(40)
        tags = {what: put(what, 6.5, 0.0, 2 * i + 1.5) for i, what in enumerate(waders)}
        lifted = dict.fromkeys(waders, False)
        for _ in range(10):
            lock.run(3)
            for what, tag in tags.items():
                lifted[what] |= (asked(tag) or {"pos": (0, Y, 0)})["pos"][1] > Y
        out.append(("in a third of a block of water", {f"{what} is lifted": up for what, up in lifted.items()}))
        begin()
        lock.console("difficulty peaceful")
        lock.sync()
        return out

    def leash_part() -> list:
        """Who is on a lead, step by step: (name, {fact: value}). A cow that is led and has no speed goes nowhere but where the lead
        takes it; and B holds wheat, so that its TemptGoal runs - which draws nothing - and none of those that do."""
        out, sequence = [], [0]
        X, Y, Z = w((0, 0, 0))
        SLOW = ',OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'
        SOUND = {mc.SOUND[k]: k for k in ("kItemLeadTied", "kItemLeadUntied", "kItemLeadBreak", "kItemShearsSnip")}

        def stand(x: float, z: float, y: float = 0.0) -> None:
            lock.console(f"tp {name_b} {X + x!r} {Y + y!r} {Z + z!r} 0 0")
            lock.sync()

        def begin() -> None:
            lock.console("kill @e[type=leash_knot]")
            away()
            lock.run(1)     # (whoever was led is off its lead: that is heard now, and not in the step that begins)
            clear_plot()
            b.give(36, None)
            stand(2.5, 8.5)

        def put(mob: str, x: float, y: float, z: float, more: str = ",NoAI:1b") -> tuple:
            """One that does not think, so that its id may be any, at a place of the world: its id and its tag."""
            a.absorb()
            known = len(a.added)
            summoned[0] += 1
            tag = f"mw{summoned[0]}"
            lock.console(f'summon minecraft:{mob} {x!r} {float(y)!r} {z!r} {{Tags:["mp","{tag}"],PersistenceRequired:1b{more}}}')
            lock.sync()
            a.absorb()
            (eid,) = new_of("k" + "".join(part.capitalize() for part in mob.split("_")), known)
            return eid, tag

        def led(mob: str, x: float, y: float, z: float, more: str = SLOW, hand: str | None = "kWheat") -> tuple:
            """A mob two blocks from B, put on its lead there and then sent to a place of the plot: its id and its tag."""
            eid, tag = summon_even(mob, b_at[0] + 2.0, float(Y), b_at[1], more)
            use_on(eid, "kLead")
            b.give(36, hand)
            lock.sync()
            lock.run(4)     # (tempted: its goals look on every second tick)
            lock.console(f"tp @e[tag={tag}] {X + x!r} {Y + y!r} {Z + z!r} 90 0")
            lock.sync()
            a.absorb()
            return eid, tag

        def way(tag: str, eid: int, ticks: int, each=lambda tick: None) -> dict:
            """Where it is, how fast, how turned, how far it fell and who holds it, tick by tick."""
            facts = {}
            for tick in range(1, ticks + 1):
                each(tick)
                lock.run(1)
                a.absorb()
                state = asked(tag) or {}
                facts[f"tick {tick:2d}"] = [[v - o for v, o in zip(state.get("pos", ()), (X, Y, Z))], state.get("vel"), (state.get("rot") or [None])[0],
                                            state.get("ground"), state.get("fall"), a.links.get(eid, 0) != 0]
            return facts

        def heard(mark: int) -> list:
            a.absorb()
            return [[SOUND[h[0]], h[1], [v - o for v, o in zip(h[2], (X, Y, Z))], h[3], h[4]] for h in a.heard[mark:] if h[0] in SOUND]

        def click(cell: tuple, item: str | None) -> None:
            """B's right button on the north side of a block of the plot."""
            b.give(36, item)
            b.select(0)
            lock.sync()
            sequence[0] += 1
            b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*w(cell)) + mc.varint(2) + struct.pack(">fff", 0.5, 0.5, 0.0) +
                     b"\x00\x00" + mc.varint(sequence[0]))
            lock.sync()
            a.absorb()

        def knots() -> list:
            return sorted(e for e, (kind, _) in a.mobs.items() if kind == TYPE["kLeashKnot"])

        lock.console("difficulty easy")
        lock.console("time set 18000")
        lock.console(f"gamemode creative {name_b}")
        b_at = (X + 2.5, Z + 8.5)

        # ---- pulled, bit for bit: how far it is from B, along the plot and across it
        for x, z in ((7.9, 8.5), (8.6, 8.5), (9.5, 8.5), (10.5, 11.0), (11.0, 5.0), (12.0, 8.5), (12.2, 9.75)):
            begin()
            eid, tag = led("cow", x, 0.0, z)
            out.append((f"a cow at {x}, {z}", way(tag, eid, 16)))
        # ...one that hangs in the air beside B: how far it has fallen, too. (The higher one is pulled over B, and followed until it is
        # as low as B is tall: who comes down on a player is pushed by it, and how hard is a matter of how often the server went
        # round since the last step - a player's body has its tick in a game that is frozen, too.)
        for y, ticks in ((5.0, 24), (9.0, 10)):
            begin()
            eid, tag = led("cow", 4.5, y, 8.5)
            out.append((f"a cow {y} up", way(tag, eid, ticks)))
        # ...one that does not think (it stays, and is as fast and as turned as it is pulled), another body, a young one
        for name, mob, more in (("a cow without a mind", "cow", ",NoAI:1b"), ("a calf", "cow", SLOW + ",Age:-24000"), ("a pig", "pig", SLOW)):
            begin()
            eid, tag = led(mob, 10.5, 0.0, 9.75, more, "kCarrot" if mob == "pig" else "kWheat")
            out.append((f"{name} at 10.5, 9.75", way(tag, eid, 12)))
        # ...by B on its way: a quarter of a block a tick, which is its client's word
        begin()
        eid, tag = led("cow", 7.5, 0.0, 8.5)

        def steps_west(tick: int) -> None:
            b.c.send("move_player_pos", struct.pack(">dddB", b_at[0] - 0.25 * tick, float(Y), b_at[1], 1))
            lock.sync()
        out.append(("a cow behind B, who walks", way(tag, eid, 16, steps_west)))
        # ...on ice, which has other friction for its turning, and in water - no deeper than it wades in (seven eighteenths of a block,
        # over slabs): in more than two fifths its FloatGoal draws in every tick whether it swims up
        for name, floor, y in (("on ice", "ice", 0.0), ("in water", "stone_slab[type=bottom,waterlogged=true]", -0.5)):
            begin()
            lock.console(f"fill {at((3, -1, 6))} {at((14, -1, 11))} minecraft:{floor}")
            eid, tag = led("cow", 10.5, y, 9.75)
            out.append((f"a cow {name}", way(tag, eid, 12)))
        # ...and by four leads: a camel under a happy ghast, neither of which thinks
        begin()
        lock.console(f'summon minecraft:happy_ghast {X + 11.0!r} {Y + 5.0!r} {Z + 9.5!r} {{Tags:["mp"],NoAI:1b,UUID:[I;7,7,7,7]}}')
        lock.sync()
        eid, tag = put("camel", X + 5.0, Y, Z + 8.5, ",NoAI:1b,leash:{UUID:[I;7,7,7,7]}")
        out.append(("a camel on four leads", way(tag, eid, 10)))

        # ---- one that walks, led by B with wheat in the hand and without
        begin()
        eid, tag = led("cow", 7.9, 0.0, 9.5, ",OnGround:1b")
        out.append(("a cow follows", way(tag, eid, 50)))

        # ---- how far is too far
        for x in (14.4, 14.6):
            begin()
            eid, tag = led("cow", x, 0.0, 8.5)
            known, mark = len(a.added), len(a.heard)
            home = of_tag(tag, "home_radius"), of_tag(tag, "home_pos")
            lock.run(1)
            facts = {"heard": heard(mark), "held": a.links.get(eid), "home before": home, "home": of_tag(tag, "home_radius"),
                     "leash": of_tag(tag, "leash") is not None, "lies there": items_of(known)}
            facts["held"] = facts["held"] != 0
            out.append((f"a cow {x - 2.5:.1f} off", facts))

        # ---- who may be led, with a lead in the hand
        may = {}
        for mob in ("allay", "armadillo", "axolotl", "bat", "bee", "camel", "cat", "chicken", "cod", "cow", "creeper", "dolphin", "donkey",
                    "enderman", "fox", "frog", "glow_squid", "goat", "happy_ghast", "hoglin", "horse", "iron_golem", "llama", "mooshroom",
                    "ocelot", "panda", "parrot", "pig", "piglin", "polar_bear", "rabbit", "salmon", "sheep", "shulker", "skeleton_horse",
                    "slime", "sniffer", "snow_golem", "squid", "strider", "tadpole", "trader_llama", "turtle", "villager",
                    "wolf", "zoglin", "zombie", "zombie_horse", "zombified_piglin"):
            begin()
            eid, _ = put(mob, b_at[0] + 2.0, Y, b_at[1], ",NoAI:1b,Silent:1b")
            use_on(eid, "kLead")
            may[mob] = a.links.get(eid, 0) != 0
        out.append(("who may be led", may))

        # ---- a hand: on, off by who holds it, cut, and what is heard of each
        begin()
        eid, tag = put("cow", b_at[0] + 2.0, Y, b_at[1])
        facts = {}
        for name, item in (("a lead", "kLead"), ("nothing", None), ("a lead again", "kLead"), ("shears", "kShears"), ("shears again", "kShears")):
            known, mark = len(a.added), len(a.heard)
            use_on(eid, item)
            facts[name] = {"held": a.links.get(eid, 0) != 0, "heard": heard(mark), "lies there": items_of(known), "leash": of_tag(tag, "leash")}
        out.append(("a cow and a hand", facts))

        # ---- a fence: two of them tied by one click, the knot, both back in the hand, tied again, and the fence gone
        FENCE = (4, 0, 11)
        begin()
        lock.console(f"setblock {at(FENCE)} minecraft:oak_fence")
        cows = [put("cow", b_at[0] + dx, Y, b_at[1] + 1.0) for dx in (2.0, -1.5)]
        facts = {}

        def fact(name: str, mark: int, known: int) -> None:
            knot = knots()
            facts[name] = {"knots": [[v - o for v, o in zip(a.mobs[k][1], (X, Y, Z))] for k in knot], "data": [a.data.get(k) for k in knot],
                           "held by": ["the knot" if a.links.get(eid, 0) in knot else "B" if a.links.get(eid, 0) else None for eid, _ in cows],
                           "leash": [of_tag(tag, "leash") for _, tag in cows], "heard": heard(mark), "lies there": items_of(known)}

        def do(name: str, what) -> None:
            known, mark = len(a.added), len(a.heard)
            what()
            a.absorb()
            fact(name, mark, known)

        do("a click with nobody led", lambda: click(FENCE, None))
        for eid, _ in cows:
            use_on(eid, "kLead")
        do("a click with an empty hand", lambda: click(FENCE, None))
        do("the knot", lambda: use_on(knots()[0], None))
        do("a click with a lead", lambda: click(FENCE, "kLead"))
        lock.run(1)
        do("shears on the knot", lambda: use_on(knots()[0], "kShears"))
        for eid, _ in cows:
            use_on(eid, "kLead")
        do("tied again", lambda: click(FENCE, None))
        lock.console(f"setblock {at(FENCE)} minecraft:air")
        for tick in range(1, 111):
            known, mark = len(a.added), len(a.heard)
            lock.run(1)
            a.absorb()
            if not knots():
                fact(f"its fence gone, tick {tick}", mark, known)
                break
        out.append(("a fence", facts))
        # ...hit, and blown up
        for name in ("a blow at the knot", "a blast at the knot"):
            begin()
            lock.console(f"setblock {at(FENCE)} minecraft:oak_fence")
            cows = [put("cow", b_at[0] + dx, Y, b_at[1] + 1.0) for dx in (2.0, -1.5)]
            facts = {}
            for eid, _ in cows:
                use_on(eid, "kLead")
            click(FENCE, None)
            known, mark = len(a.added), len(a.heard)
            if "blow" in name:
                b.c.send("attack", mc.varint(knots()[0]))
                b.c.send("punch", b"")
                lock.sync()
                a.absorb()
                fact(name, mark, known)
            else:
                lock.console(f"summon minecraft:creeper {X + 4.5!r} {Y + 1.6!r} {Z + 11.5!r} "
                             '{Tags:["mp"],ExplosionRadius:1b,Fuse:1s,ignited:1b}')
                lock.sync()
            lock.run(2)
            a.absorb()
            fact("two ticks later", mark, known)
            out.append((name, facts))

        # ---- what a tag says: of nobody there is, for its hundred ticks; of a fence that is none, and one too far off
        for name, leash, ticks in (("a tag of nobody", "{UUID:[I;1,2,3,4]}", 110), ("a tag of a place", f"[I;{X + 6},{Y},{Z + 8}]", 110),
                                   ("a tag of a place far off", f"[I;{X + 60},{Y},{Z + 8}]", 3)):
            begin()
            known, mark = len(a.added), len(a.heard)
            eid, tag = put("cow", X + 8.5, Y, Z + 8.5, f",NoAI:1b,leash:{leash},home_radius:5,home_pos:[I;{X + 6},{Y},{Z + 8}]")
            told = [["made", of_tag(tag, "leash")]]
            for tick in range(1, ticks + 1):
                lock.run(1)
                a.absorb()
                now = [of_tag(tag, "leash"), len(knots()), a.links.get(eid, 0) != 0, of_tag(tag, "home_radius")]
                if now != told[-1][1:]:
                    told.append([tick, *now])
            out.append((name, {"told": told, "lies there": items_of(known), "heard": heard(mark)}))

        # ---- a cow leads a cow; who leads dies; a hoglin that becomes a zoglin
        begin()
        one, two = (put("cow", b_at[0] + dx, Y, b_at[1] + 1.0) for dx in (2.0, -1.5))
        use_on(one[0], "kLead")
        known, mark = len(a.added), len(a.heard)
        b.c.send("interact", mc.interact(two[0], 0, True))
        lock.sync()
        a.absorb()
        facts = {"handed on": a.links.get(one[0]) == two[0], "heard": heard(mark)}
        lock.console(f"kill @e[tag={two[1]}]")
        lock.run(1)
        a.absorb()
        facts["and it dies"] = [a.links.get(one[0], 0) != 0, "lead" in " ".join(map(str, items_of(known)))]
        out.append(("a cow leads a cow", facts))
        begin()
        eid, _ = led("hoglin", 6.5, 0.0, 8.5, SLOW + ",TimeInOverworld:290")
        lock.run(20)
        a.absorb()
        # (Those on the plot: a hoglin that summon_even threw away, for its id, lives for a while under the world, and becomes one too.)
        zoglins = [e for e, (kind, pos) in a.mobs.items() if kind == TYPE["kZoglin"] and pos[1] > Y - 8]
        out.append(("a hoglin on a lead", {"becomes": len(zoglins), "led": [a.links.get(e, 0) != 0 for e in zoglins]}))
        begin()
        lock.console("time set 1000")
        lock.sync()
        return out

    def placing_part() -> list:
        """Who is in whose way, step by step: (name, {fact: value}). Nobody here thinks (NoAI), and nothing is drawn."""
        out, sequence = [], [0]
        X, Y, Z = w((0, 0, 0))
        CELL = (11, 0, 8)       # where things are put, three blocks east of B

        def begin() -> None:
            away()
            clear_plot()

        def put(kind: str, x: float, y: float, z: float, more: str = ",NoAI:1b") -> str:
            """One of a kind at a place of the plot: its tag."""
            summoned[0] += 1
            lock.console(f'summon minecraft:{kind} {X + x!r} {Y + y!r} {Z + z!r} {{Tags:["mp","mw{summoned[0]}"]{more}}}')
            lock.sync()
            return f"mw{summoned[0]}"

        def click(cell: tuple, item: str, face: int = 1, cursor: tuple = (0.5, 1.0, 0.5)) -> list:
            """B's right button on a block of the plot, that in its hand: the first two blocks it is told of then - what it clicked,
            and what is beside that - and the states they have."""
            b.give(36, item)
            b.select(0)
            lock.sync()
            mark = len(b.log)
            sequence[0] += 1
            b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*w(cell)) + mc.varint(face) + struct.pack(">fff", *cursor) +
                     b"\x00\x00" + mc.varint(sequence[0]))
            lock.sync()
            told = [mc.parse_block_update(mc.Reader(bytes.fromhex(data))) for name, data in b.log[mark:] if name == "block_update"]
            return [[[v - o for v, o in zip(pos, (X, Y, Z))], state] for pos, state in told[:2]]

        def stands(*cells: tuple) -> list:
            lock.sync()
            a.absorb()
            return [a.block(*w(cell)) for cell in cells]

        lock.console("difficulty easy")
        lock.console("time set 18000")
        lock.console(f"gamemode creative {name_b}")
        lock.console(f"tp {name_b} {X + 8.5!r} {float(Y)!r} {Z + 8.5!r} 0 0")
        lock.sync()

        # ---- a stone where each of them is
        def stone_into() -> tuple:
            return click((CELL[0], -1, CELL[2]), "kStone"), stands(CELL)

        facts = {}
        BODIES = (("nobody", None, 0.0, ""), ("a cow", "cow", 0.0, ",NoAI:1b"), ("a calf's edge", "cow", 0.705, ",NoAI:1b,Age:-24000"),
                  ("a calf beside it", "cow", 0.745, ",NoAI:1b,Age:-24000"), ("an armor stand", "armor_stand", 0.0, ""),
                  ("a bat", "bat", 0.0, ",NoAI:1b"), ("a boat's edge", "oak_boat", 1.15, ""), ("a minecart", "minecart", 0.0, ""),
                  ("an end crystal's edge", "end_crystal", 1.45, ""), ("primed TNT", "tnt", 0.0, ",fuse:2000s,NoGravity:1b"),
                  ("a falling block that a command made", "falling_block", 0.0, ',Time:1,NoGravity:1b,BlockState:{Name:"minecraft:sand"}'),
                  ("an item", "item", 0.0, ',Item:{id:"minecraft:stick",count:1}'), ("an orb", "experience_orb", 0.0, ",Value:1s"),
                  ("an arrow", "arrow", 0.0, ",NoGravity:1b"), ("a cloud", "area_effect_cloud", 0.0, ",Duration:2000"))
        for what, kind, off, more in BODIES:
            begin()
            if kind:
                put(kind, CELL[0] + 0.5 + off, 0.0, CELL[2] + 0.5, more)
            facts[what] = stone_into()
        begin()
        tag = put("cow", CELL[0] + 0.5, 0.0, CELL[2] + 0.5)
        lock.console(f"kill @e[tag={tag}]")
        lock.sync()
        facts["a cow that is dying"] = stone_into()
        lock.run(21)
        facts["...twenty ticks later"] = stone_into()
        for what, peek in (("the lid of a shulker", 100), ("a shulker that is shut, beside it", 0)):
            begin()
            lock.console(f"setblock {at((CELL[0] - 2, 0, CELL[2]))} minecraft:stone")
            put("shulker", CELL[0] - 0.5, 0.0, CELL[2] + 0.5, f",NoAI:1b,AttachFace:4b,Peek:{peek}b")
            lock.run(25)        # (it opens by a twentieth a tick)
            facts[what] = stone_into()
        out.append(("a stone where somebody is", facts))

        # ---- of what is two blocks, or becomes one, what is asked for
        facts = {}
        begin()
        lock.console(f"setblock {at(CELL)} minecraft:stone_slab")
        tag = put("pig", CELL[0] + 0.5, 0.5, CELL[2] + 0.5)
        facts["a slab on the one a pig stands on"] = click(CELL, "kStoneSlab", 1, (0.5, 0.5, 0.5)), stands(CELL)
        lock.console(f"tp @e[tag={tag}] {ox} -300 {oz}")
        facts["...and no pig there"] = click(CELL, "kStoneSlab", 1, (0.5, 0.5, 0.5)), stands(CELL)
        for what, item, pig, other in (("a door, a pig where its upper half goes", "kOakDoor", (0, 1.2, 0), (0, 1, 0)),
                                       ("a bed, a pig where its head goes", "kRedBed", (0, 0.0, 1), (0, 0, 1)),
                                       ("a bed, a pig where its foot goes", "kRedBed", (0, 0.0, 0), (0, 0, 1))):
            begin()
            put("pig", CELL[0] + 0.5 + pig[0], pig[1], CELL[2] + 0.5 + pig[2])
            facts[what] = click((CELL[0], -1, CELL[2]), item), stands(CELL, tuple(c + o for c, o in zip(CELL, other)))
        begin()
        lock.console(f"setblock {at((CELL[0] + 1, 3, CELL[2]))} minecraft:stone")
        lock.console(f"setblock {at((CELL[0], 3, CELL[2]))} minecraft:sand")
        lock.sync()
        lock.run(3)
        facts["sand that has begun to fall"] = click((CELL[0] + 1, 3, CELL[2]), "kStone", 4, (0.0, 0.5, 0.5)), stands((CELL[0], 3, CELL[2]))
        begin()
        lock.console(f'setblock {at((CELL[0] - 1, 0, CELL[2]))} minecraft:dispenser[facing=east]'
                     '{Items:[{Slot:0b,id:"minecraft:shulker_box",count:1}]}')
        tag = put("pig", CELL[0] + 0.5, 0.0, CELL[2] + 0.5)
        for what in ("a dispenser's shulker box, a pig before it", "...and no pig there"):
            lock.console(f"setblock {at((CELL[0] - 1, 1, CELL[2]))} minecraft:redstone_block")
            lock.sync()
            lock.run(5)
            facts[what] = stands(CELL)
            lock.console(f"setblock {at((CELL[0] - 1, 1, CELL[2]))} minecraft:air")
            lock.console(f"tp @e[tag={tag}] {ox} -300 {oz}")
            lock.sync()
        out.append(("two halves, and what no hand places", facts))

        # ---- an eye goes into its frame: whatever is where it comes is put on top of it (Block.pushEntitiesUp)
        facts = {}
        for what, kind, more in (("a pig", "pig", ",NoAI:1b"), ("a minecart", "minecart", ""), ("primed TNT", "tnt", ",fuse:2000s"),
                                 ("a stick", "item", ',Item:{id:"minecraft:stick",count:1}'), ("an arrow", "arrow", ",NoGravity:1b")):
            begin()
            lock.console(f"setblock {at(CELL)} minecraft:end_portal_frame")
            tag = put(kind, CELL[0] + 0.5, 0.8125, CELL[2] + 0.5, more)
            click(CELL, "kEnderEye")
            state = asked(tag)
            facts[what] = state and [v - o for v, o in zip(state["pos"], (X, Y, Z))]
        # (One that looks at B for its carrot, a block and two from it: its head is turned as it was, whatever the rest of it is.)
        SLOW = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        begin()
        lock.console(f"setblock {at((10, 0, 9))} minecraft:end_portal_frame")
        b.give(45, "kCarrot")
        known = len(a.added)
        put("pig", 10.5, 0.8125, 9.5, SLOW + ",Rotation:[0f,0f]")
        lock.run(20)
        a.absorb()
        (pig,) = new_of("kPig", known)
        looked = a.heads.get(pig)
        click((10, 0, 9), "kEnderEye")
        lock.sync()
        a.absorb()
        facts["where a pig looks that B leads, before and behind it"] = looked, a.heads.get(pig)
        b.give(45, None)
        out.append(("an eye goes in under somebody", facts))

        # ---- past the top of the world, and past its bottom: what B reads over its hotbar
        def over_hotbar(cell: tuple, item: str | None, face: int) -> list:
            b.give(36, item)
            b.select(0)
            lock.sync()
            mark = len(b.log)
            sequence[0] += 1
            b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(X + cell[0], cell[1], Z + cell[2]) + mc.varint(face) +
                     struct.pack(">fff", 0.5, float(face), 0.5) + b"\x00\x00" + mc.varint(sequence[0]))
            lock.sync()
            told = []
            for name, data in b.log[mark:]:
                if name == "system_chat":
                    r = mc.Reader(bytes.fromhex(data))
                    text = r.nbt()
                    told += [text] if r.bool() else []
            return told

        begin()
        facts = {}
        HIGH, LOW = 319, MIN_Y
        lock.console(f"setblock {X + 11} {HIGH} {Z + 8} minecraft:stone")
        lock.console(f"tp {name_b} {X + 8.5!r} {float(HIGH + 1)!r} {Z + 8.5!r} 0 0")
        lock.sync()
        for what, item in (("a stone", "kStone"), ("water", "kWaterBucket"), ("powder snow", "kPowderSnowBucket"), ("an empty bucket", "kBucket"),
                           ("a stick", "kStick"), ("nothing", None)):
            facts[f"{what} on the highest block"] = over_hotbar((11, HIGH, 8), item, 1)
        facts["a stick on a block over that"] = over_hotbar((11, HIGH + 1, 8), "kStick", 1)
        lock.console(f"setblock {X + 11} {HIGH} {Z + 8} minecraft:air")
        lock.console(f"tp {name_b} {X + 8.5!r} {float(Y)!r} {Z + 8.5!r} 0 0")
        lock.sync()
        for what, item in (("a stone", "kStone"), ("a stick", "kStick")):
            facts[f"{what} under the lowest block"] = over_hotbar((9, LOW, 8), item, 0)
        facts["a stick on a block under that"] = over_hotbar((9, LOW - 1, 8), "kStick", 1)
        out.append(("where nobody builds", facts))

        # ---- who is a wall: a shulker while it lives, as far as it is open, and a boat
        def watched(name: str, ticks: int, lying: dict | None = None, **tags: str) -> None:
            """So many ticks, and where each of these is behind each, how it moves, whether it stands and how far it fell - of what
            is `lying`, where it is: which of four ticks an item tries the ground in goes by its id (ItemEntity.tick)."""
            facts = {}
            for tick in range(1, ticks + 1):
                lock.run(1)
                for who, tag in (tags | (lying or {})).items():
                    state = asked(tag)
                    at_ = state and [v - o for v, o in zip(state["pos"], (X, Y, Z))]
                    facts[f"{who}, tick {tick:2d}"] = at_ if not state or who not in tags else (at_, state["vel"], state["ground"], state["fall"])
            out.append((name, facts))

        STICK = ',Item:{id:"minecraft:stick",count:1}'
        begin()
        lifts = put("shulker", 4.5, 0.0, 3.5, ",NoAI:1b,AttachFace:0b,Peek:100b")
        pig = put("pig", 4.5, 1.0, 3.5, SLOW)
        put("shulker", 4.5, 0.0, 7.5, ",NoAI:1b,AttachFace:0b")
        stick = put("item", 4.5, 2.0, 7.5, STICK)
        put("oak_boat", 4.5, 0.0, 11.5, "")
        aboard = put("item", 4.5, 2.0, 11.5, STICK)
        watched("on a shulker that opens, on one that is shut, on a boat", 25, {"stick": stick, "stick aboard": aboard}, pig=pig)
        lock.console(f"kill @e[tag={lifts}]")
        lock.sync()
        watched("the shulker under the pig is dead", 12, pig=pig)
        begin()
        put("shulker", 8.5, 0.0, 3.5, ",NoAI:1b,AttachFace:0b")
        cow = put("cow", 5.5, 0.0, 3.5, SLOW + ",OnGround:1b,Motion:[1.0d,0.0d,0.0d]")
        sand_at = (12, 0, 5)
        put("shulker", sand_at[0] + 0.5, 0.0, sand_at[2] + 0.5, ",NoAI:1b,AttachFace:0b")
        put("falling_block", sand_at[0] + 0.5, 4.0, sand_at[2] + 0.5, ',Time:1,BlockState:{Name:"minecraft:sand"}')
        known = len(a.added)
        watched("a cow thrown at a shulker", 20, cow=cow)
        lock.run(10)
        a.absorb()
        out.append(("sand that comes down on a shulker", {"stands": stands((sand_at[0], 1, sand_at[2])), "lies about": items_of(known)}))
        begin()
        tag = put("item", 8.5, 0.0, 3.5, STICK)
        lock.run(50)            # (it lies still)
        put("shulker", 8.5, 0.0, 3.5, ",NoAI:1b,AttachFace:0b")
        lock.run(20)
        at_ = (asked(tag) or {"pos": (X + 8.5, Y, Z + 3.5)})["pos"]
        out.append(("a shulker comes to stand in a stick", {"it is out of it": not (X + 8 < at_[0] < X + 9 and Z + 3 < at_[2] < Z + 4 and at_[1] < Y + 1)}))
        facts = {}
        begin()
        lock.console(f"setblock {at(CELL)} minecraft:shulker_box")
        over = put("shulker", CELL[0] + 0.5, 1.0, CELL[2] + 0.5, ",NoAI:1b,AttachFace:0b")
        lock.run(2)
        for what in ("a shulker on its lid", "...that is dying"):
            mark = len(b.log)
            click(CELL, "kStick", 4, (0.0, 0.5, 0.5))
            screens = [mc.Reader(bytes.fromhex(data)).varint() for name, data in b.log[mark:] if name == "open_screen"]
            facts[what] = len(screens)
            for window in screens:
                b.c.send("container_close", mc.varint(window))
            lock.console(f"kill @e[tag={over}]")
            lock.sync()
        out.append(("a shulker box that is clicked opens", facts))
        facts = {}
        POSE_NAME = {ordinal: name[1:] for name, ordinal in mc.POSE.items()}
        (b_id,) = [eid for eid, (kind, _) in a.mobs.items() if kind == TYPE["kPlayer"]]
        for what, peek in (("shut", 0), ("a third open", 30), ("open", 100)):
            begin()
            lock.console(f"setblock {at((8, 3, 8))} minecraft:stone")
            tag = put("shulker", 8.5, 2.0, 8.5, f",NoAI:1b,AttachFace:1b,Peek:{peek}b")
            lock.run(25)
            lock.sync()
            a.absorb()
            facts[f"B under one that is {what}"] = POSE_NAME.get(a.data.get(b_id, {}).get(mc.DATA["kPose"], mc.POSE["kStanding"]))
        lock.console(f"kill @e[tag={tag}]")
        lock.sync()
        lock.sync()
        a.absorb()
        facts["...and that is dead"] = POSE_NAME.get(a.data.get(b_id, {}).get(mc.DATA["kPose"], mc.POSE["kStanding"]))
        # (...and one in the lowest layer of its section of the chunk, twelve blocks up: B is wholly in the section below.)
        begin()
        lock.console(f"setblock {at((8, 9, 8))} minecraft:stone")
        lock.console(f"setblock {at((8, 13, 8))} minecraft:stone")
        lock.console(f"tp {name_b} {X + 8.5!r} {float(Y + 10)!r} {Z + 8.5!r} 0 0")
        put("shulker", 8.5, 12.0, 8.5, ",NoAI:1b,AttachFace:1b,Peek:100b")
        lock.run(25)
        lock.sync()
        a.absorb()
        facts["B under one that is open, in the section below"] = POSE_NAME.get(a.data.get(b_id, {}).get(mc.DATA["kPose"], mc.POSE["kStanding"]))
        lock.console(f"setblock {at((8, 13, 8))} minecraft:air")
        lock.console(f"tp {name_b} {X + 8.5!r} {float(Y)!r} {Z + 8.5!r} 0 0")
        lock.sync()
        out.append(("how a player holds itself under a shulker", facts))

        # ---- an armor stand without gravity has no physics; any other has
        begin()
        facts, tags = {}, {}
        LANES = ((3, "without gravity", ",NoGravity:1b"), (12, "with it", ""))
        for z, what, more in LANES:
            for cell, block in (((2, 0, z), "piston[facing=east]"), ((4, 0, z), "stone"), ((4, 1, z), "stone"), ((13, -1, z), "netherrack"),
                                ((13, 0, z), "fire")):
                lock.console(f"setblock {at(cell)} minecraft:{block}")
            put("shulker", 8.5, 0.0, z + 0.5, ",NoAI:1b,AttachFace:0b,Peek:100b")
            for where, x, y, off, tag in (("before an arm", 3.5, 0.0, 0.5, ",OnGround:1b"), ("on a lid", 8.5, 1.0, 0.5, ""),
                                          ("in a fire", 13.5, 0.0, 0.5, ",OnGround:1b"), ("thrown", 6.5, 3.0, 2.5, ",Motion:[0.1d,0.0d,0.0d]")):
                tags[f"{where}, {what}"] = put("armor_stand", x, y, z + off, more + tag)
        lock.run(2)
        for z, _, _ in LANES:
            lock.console(f"setblock {at((1, 0, z))} minecraft:redstone_block")
        lock.sync()
        lock.run(25)
        for who, tag in tags.items():
            state = asked(tag)
            facts[who] = state and ([v - o for v, o in zip(state["pos"], (X, Y, Z))], state["vel"], query(f"@e[tag={tag},limit=1]", "Fire"))
        out.append(("an armor stand with gravity, and one without", facts))

        # ---- a spawner whose cow is to stand where that is
        begin()
        lock.console("time set 1000")
        lock.console(f"tp {name_b} {X + 8.5!r} {float(Y)!r} {Z + 13.5!r} 0 0")
        blockers = (("minecart", ""), ("oak_boat", ""), ("item", ',Item:{id:"minecraft:stick",count:1}'))
        for i, (kind, more) in enumerate(blockers):
            put(kind, 2.5 + 5 * i, 0.0, 8.5, more)
        known = len(a.added)
        for i in range(len(blockers)):
            lock.console(f"setblock {at((2 + 5 * i, -1, 4))} minecraft:spawner{{Delay:1s,MinSpawnDelay:400s,MaxSpawnDelay:400s,SpawnCount:1s,"
                         f'SpawnData:{{entity:{{id:"minecraft:cow",Pos:[{X + 2.5 + 5 * i!r}d,{float(Y)!r}d,{Z + 8.5!r}d]}}}}}}')
        lock.sync()
        lock.run(6)
        a.absorb()
        out.append(("a spawner's cow where a minecart, a boat, an item is", {
            "made at": [[v - o for v, o in zip(a.mobs[eid][1], (X, Y, Z))] for eid in new_of("kCow", known)]}))
        # (A shulker is asked about in the middle of its block, not where its tag puts it: the first of these hens stands where its
        # box would be and in the next block, the second in its block and not there.)
        begin()
        SHULKERS = ((4.9, 5.25), (10.9, 10.15))
        for _, hen in SHULKERS:
            put("chicken", hen, 0.0, 8.5)
        known = len(a.added)
        for x, _ in SHULKERS:
            lock.console(f"setblock {at((int(x), -1, 4))} minecraft:spawner{{Delay:1s,MinSpawnDelay:400s,MaxSpawnDelay:400s,SpawnCount:1s,"
                         f'SpawnData:{{entity:{{id:"minecraft:shulker",NoAI:1b,Pos:[{X + x!r}d,{float(Y)!r}d,{Z + 8.5!r}d]}},custom_spawn_rules:{{}}}}}}')
        lock.sync()
        lock.run(6)
        a.absorb()
        out.append(("a spawner's shulker with a hen beside it, and in its block", {
            "made at": [[v - o for v, o in zip(a.mobs[eid][1], (X, Y, Z))] for eid in new_of("kShulker", known)]}))
        begin()
        b.give(36, None)
        lock.console("tp %s %r %d %r" % (name_b, *park))
        lock.console("difficulty peaceful")
        lock.sync()
        return out

    def goals_part() -> list:
        """What runs when, step by step: (name, {fact: value})."""
        out = []
        clear_plot()
        b.give(36, None)
        b.select(0)
        lock.console("tp %s %r %d %r" % (name_b, *park))
        lock.sync()
        sx, sy, sz = w(START)
        gx, gy, gz = w(GOAL)
        eid, tag = summon_even("cow", sx + 0.5, float(sy), sz + 0.5)
        lock.run(6)
        a.absorb()
        listed = a.values.get((eid, GOALS)) or []
        out.append(("a cow and nobody with food", {"goals": [(priority, name) for priority, _, name in listed],
                                                  "tempted": "TemptGoal" in running(eid), "path": a.values.get((eid, PATHS)) is not None}))
        b.give(36, "kWheat")
        lock.console(f"tp {name_b} {gx + 0.5!r} {gy} {gz + 0.5!r}")
        lock.sync()
        lock.run(6)
        a.absorb()
        path = a.values.get((eid, PATHS))
        out.append(("wheat in a hand", {"tempted": "TemptGoal" in running(eid), "strolls": "WaterAvoidingRandomStrollGoal" in running(eid),
                                        "path": path and (path["reached"], tuple(path["target"]), len(path["nodes"]))}))
        lock.run(80)
        a.absorb()
        state = asked(tag)
        out.append(("it has come", {"tempted": "TemptGoal" in running(eid), "at": state and tuple(state["pos"]), "turned": state and state["rot"][0],
                                    "path": a.values.get((eid, PATHS)) is not None}))
        b.select(1)
        lock.sync()
        lock.run(4)
        a.absorb()
        out.append(("the wheat put away", {"tempted": "TemptGoal" in running(eid)}))
        # A hit: it panics within the forty ticks the hit is remembered - when, and where to, is drawn.
        mark = a.started.get((eid, "PanicGoal"), 0)
        b.c.send("attack", mc.varint(eid))
        b.c.send("punch", b"")
        lock.sync()
        lock.run(40)
        a.absorb()
        out.append(("a hit", {"panicked": a.started.get((eid, "PanicGoal"), 0) > mark}))
        # NoAI: its goals are there, none runs, and it is not moved - in the air it hangs.
        lock.console("tp @e[tag=mp] %d -300 %d" % (ox, oz))
        hx, hy, hz = w((5, 3, 5))
        eid, tag = summon_even("cow", hx + 0.5, float(hy), hz + 0.5, ",NoAI:1b")
        lock.run(10)
        a.absorb()
        state = asked(tag)
        out.append(("a cow that does not think", {"goals": len(a.values.get((eid, GOALS)) or []), "running": running(eid),
                                                  "at": state and tuple(state["pos"]), "moving": state and tuple(state["vel"])}))
        # Deep water: it keeps itself up.
        lock.console(f"fill {at((6, -3, 6))} {at((8, -1, 8))} minecraft:water")
        px, py, pz = w((7, -3, 7))
        eid, tag = summon_even("cow", px + 0.5, float(py), pz + 0.5, ',attributes:[{id:"minecraft:movement_speed",base:0d}]')
        lock.run(80)
        a.absorb()
        state = asked(tag)
        out.append(("a cow in deep water", {"floated": a.started.get((eid, "FloatGoal"), 0) > 0,
                                            "up": bool(state and state["pos"][1] > py + 1.5)}))
        clear_plot()
        return out

    def idle_part() -> dict:
        """A herd for six hundred ticks: how often each of what a cow does by itself begins."""
        clear_plot()
        b.give(36, None)
        lock.console("tp %s %r %d %r" % (name_b, *park))
        lock.sync()
        a.absorb()
        known = set(a.mobs)
        for i in range(40):
            x, _, z = w((1 + i % 8 * 2, 0, 1 + i // 8 * 3))
            lock.console(f'summon minecraft:cow {x + 0.5!r} {FLOOR} {z + 0.5!r} {{Tags:["mp"],PersistenceRequired:1b}}')
        lock.sync()
        a.absorb()
        herd = set(a.mobs) - known
        a.started.clear()
        del a.sounds[:]
        for _ in range(6):
            lock.run(100)
            a.absorb()
        count = lambda goal: sum(n for (eid, name), n in a.started.items() if eid in herd and name == goal)   # noqa: E731
        out = {"cows": len(herd), "strolls": count("WaterAvoidingRandomStrollGoal"), "looks at a player": count("LookAtPlayerGoal"),
               "looks about": count("RandomLookAroundGoal"), "sounds": sum(1 for sound in a.sounds if sound == mc.SOUND["kEntityCowAmbient"]),
               "others": sorted({name for (eid, name) in a.started if eid in herd}
                                - {"WaterAvoidingRandomStrollGoal", "LookAtPlayerGoal", "RandomLookAroundGoal"})}
        lock.console("tp @e[tag=mp] %d -300 %d" % (ox, oz))
        return out

    ITEM_NAME = {v: k for k, v in mc.ITEM.items()}
    TYPE = mc.ENTITY_TYPE
    TYPE_NAME = {v: k for k, v in TYPE.items()}

    def away() -> None:
        """Everything that is no player, out of the world - what was bred and dropped has no tag to find it by."""
        lock.console("tp @e[type=!player] %d -300 %d" % (ox, oz))
        lock.sync()
        a.absorb()
        b.absorb()
        # (Whom the step before has killed is nobody's target and tempts nothing, and all that comes behind it would be told of a body.)
        if b.health == 0.0:
            print("B had died: alive again")
            b.c.send("client_command", mc.varint(0))
            lock.sync()
            lock.chunks(b)
            b.absorb()

    def query(selector: str, path: str = "") -> str | None:
        """`/data get entity <selector> <path>` as an operator is answered: the tag, printed."""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(f"data get entity {selector} {path}".rstrip()))
        # (On a machine with much to do a vanilla server has answered later than that, once in some thousand times - and what was
        # asked next then read this answer for its own.)
        for _ in range(5):
            lock.sync()
            for kind, data in a.log[mark:]:
                if kind == "system_chat":
                    said = mc.Reader(bytes.fromhex(data)).nbt()
                    if isinstance(said, dict) and said.get("translate") == "commands.data.entity.query":
                        return _plain(said["with"][-1])
                    if isinstance(said, dict) and said.get("color") == "red":       # (CommandSourceStack.sendFailure: nobody, or nothing there)
                        return None
        return None

    def of_tag(tag: str, path: str) -> str | None:
        return query(f"@e[tag={tag},limit=1]", path)

    def use_on(eid: int, item: str | None) -> None:
        """B's right button on an entity, with the item in its hand - and the hand empty again before a tick is run:
        nothing is tempted by what it held."""
        b.give(36, item)
        b.select(0)
        lock.sync()
        b.c.send("interact", mc.interact(eid))
        b.c.send("punch", b"")      # (the swing a client sends with it)
        lock.sync()
        b.give(36, None)
        lock.sync()
        a.absorb()
        b.absorb()

    def new_of(kind: str, known: int) -> list:
        """The entities of a kind that were shown since `known` (a place in the list of those shown) and still are."""
        return sorted(eid for eid in set(a.added[known:]) if eid in a.mobs and a.mobs[eid][0] == TYPE[kind])

    def items_of(known: int) -> list:
        """What lies about that did not before: the names of the items, sorted."""
        out = []
        for eid in new_of("kItem", known):
            if a.mobs[eid][1][1] < FLOOR - 8:       # (what died out of the world left it there)
                continue
            stack = a.data.get(eid, {}).get(mc.ITEM_DATA["kItem"])
            out.append(ITEM_NAME.get(stack[0], stack[0]) if stack else None)
        return sorted(out, key=str)

    def breed_part() -> list:
        """Love and what comes of it, step by step: (name, {fact: value})."""
        out = []
        clear_plot()
        away()
        b.give(36, None)
        b.select(0)
        bx, by, bz = w((6, 0, 5))
        lock.console(f"tp {name_b} {bx + 0.5!r} {by} {bz + 0.5!r}")
        lock.sync()
        # ---- two cows five blocks apart, each fed: hearts, and six hundred ticks of love
        (x1, y1, z1), (x2, _, z2) = w((4, 0, 8)), w((9, 0, 8))
        one, tag1 = summon_even("cow", x1 + 0.5, float(y1), z1 + 0.5)
        two, tag2 = summon_even("cow", x2 + 0.5, float(y1), z2 + 0.5)
        del a.events[:]
        use_on(one, "kWheat")
        use_on(two, "kWheat")
        out.append(("two cows fed", {"hearts": sorted(eid in (one, two) and event for eid, event in a.events),
                                     "in love": [of_tag(tag1, "InLove"), of_tag(tag2, "InLove")]}))
        # ---- they go to each other, and a calf is there: where the one that had it stood, to the bit
        known = len(a.added)
        born = None
        for tick in range(1, 160):
            lock.run(1)
            a.absorb()
            if new_of("kCow", known):
                born = tick
                break
        calf = new_of("kCow", known)
        facts = {"born after": born, "calves": len(calf), "at": calf and tuple(a.mobs[calf[0]][1]),
                 "orbs": len(new_of("kExperienceOrb", known)),
                 "went": sorted(name for (eid, name), n in a.started.items() if eid in (one, two) and n and name == "BreedGoal"),
                 "parents": [of_tag(tag1, "Age"), of_tag(tag2, "Age"), of_tag(tag1, "InLove"), of_tag(tag2, "InLove")],
                 "calf": query("@e[type=cow,tag=!mp,limit=1]", "Age"), "small": calf and a.data.get(calf[0], {}).get(
                     mc.AGEABLE_DATA["kBaby"])}
        out.append(("a calf", facts))
        # ---- one that was bred is not fed into love again
        del a.events[:]
        use_on(one, "kWheat")
        out.append(("a parent fed again", {"hearts": len(a.events), "in love": of_tag(tag1, "InLove")}))
        away()
        # ---- a calf beside a cow that cannot walk: it follows (FollowParentGoal has no flag: it may stroll too)
        lock.console(f'summon minecraft:cow {x1 + 0.5!r} {y1} {z1 + 0.5!r} {{Tags:["mp"],PersistenceRequired:1b,'
                     'attributes:[{id:"minecraft:movement_speed",base:0d}]}')
        young, tag = summon_even("cow", x2 + 2.5, float(y1), z2 + 0.5, ",Age:-24000")
        lock.run(8)
        a.absorb()
        followed = a.started.get((young, "FollowParentGoal"), 0) > 0
        lock.run(100)
        a.absorb()
        state = asked(tag)
        out.append(("a calf and a cow", {"follows": followed, "near": bool(state and math.hypot(state["pos"][0] - x1 - 0.5,
                                                                                               state["pos"][2] - z1 - 0.5) < 4.5),
                                         "small": a.data.get(young, {}).get(mc.AGEABLE_DATA["kBaby"])}))
        away()
        # ---- a calf led by wheat: a smaller body, walked tick by tick
        young, tag = summon_even("cow", x1 + 0.5, float(y1), z1 + 0.5, ",Age:-24000")
        b.give(36, "kWheat")
        lock.console(f"tp {name_b} {x2 + 2.5!r} {y1} {z2 + 0.5!r}")
        lock.sync()
        states = []
        for _ in range(60):
            lock.run(1)
            states.append(asked(tag))
        out.append(("a calf led by wheat", {f"tick {i + 1}": st and (tuple(st["pos"]), tuple(st["vel"]), tuple(st["rot"]), st["ground"])
                                            for i, st in enumerate(states)}))
        b.give(36, None)
        lock.console(f"tp {name_b} {bx + 0.5!r} {by} {bz + 0.5!r}")
        lock.sync()
        away()
        # ---- a calf fed: a tenth of the way to grown, and it sparkles for forty ticks
        young, tag = summon_even("cow", x1 + 0.5, float(y1), z1 + 0.5, ',Age:-24000,attributes:[{id:"minecraft:movement_speed",base:0d}]')
        use_on(young, "kWheat")
        facts = {"age": of_tag(tag, "Age"), "forced": of_tag(tag, "ForcedAge")}
        del a.particles[:]
        lock.run(45)
        a.absorb()
        facts["sparkles"] = sum(1 for kind in a.particles if kind == mc.PARTICLE["kHappyVillager"])
        facts["older"] = of_tag(tag, "Age")
        out.append(("a calf fed", facts))
        # ---- a golden dandelion: it is kept young, and shows it; again, and it grows
        del a.particles[:]
        del a.sounds[:]
        use_on(young, "kGoldenDandelion")
        facts = {"locked": of_tag(tag, "AgeLocked"), "age": of_tag(tag, "Age"), "kept": of_tag(tag, "PersistenceRequired"),
                 "heard": sorted(set(a.sounds))}
        use_on(young, "kGoldenDandelion")       # (within its forty ticks: nothing)
        facts["at once again"] = of_tag(tag, "AgeLocked")
        lock.run(45)
        a.absorb()
        facts["shown"] = sum(1 for kind in a.particles if kind == mc.PARTICLE["kPauseMobGrowth"])
        facts["still"] = of_tag(tag, "Age")
        use_on(young, "kGoldenDandelion")
        facts["unlocked"] = of_tag(tag, "AgeLocked")
        out.append(("a golden dandelion", facts))
        away()
        # ---- the egg of its kind on a cow: a calf where it stands
        grown, tag = summon_even("cow", x1 + 0.5, float(y1), z1 + 0.5, ',attributes:[{id:"minecraft:movement_speed",base:0d}]')
        known = len(a.added)
        use_on(grown, "kCowSpawnEgg")
        calf = new_of("kCow", known)
        out.append(("its egg on a cow", {"calves": len(calf), "at": calf and tuple(a.mobs[calf[0]][1]),
                                         "age": query("@e[type=cow,tag=!mp,limit=1]", "Age")}))
        away()
        clear_plot()
        return out

    def eggs_part() -> list:
        """A spawn egg on a mob of its kind that is no AgeableMob, step by step: (name, {fact: value})."""
        out = []
        x1, y1, z1 = w((4, 0, 8))
        bx, by, bz = w((6, 0, 5))
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'

        def told(line: str) -> float | str | None:
            """What A is told of an attribute by `line` (/attribute ... get): the number, or the failure's key."""
            mark = len(a.log)
            a.c.send("chat_command", mc.mc_str(line))
            lock.sync()
            for kind, data in a.log[mark:]:
                if kind == "system_chat":
                    said = mc.Reader(bytes.fromhex(data)).nbt()
                    if isinstance(said, dict) and str(said.get("translate", "")).startswith("commands.attribute"):
                        return float(said["with"][-1]) if said["translate"].endswith(".success") else said["translate"]
            return None

        def egg_on(mob: str, egg: str, mode: str, count: int = 1, components: dict | None = None,
                   after_use: bool = False, given: str | None = None, ask: tuple = ()) -> dict:
            """B, in `mode`, holds `count` of `egg` (or what `/give` makes of `given`) and uses it on a `mob` that stands
            still (and, `after_use`, sends the use_item a client sends when the mob answered nothing: looking down at
            the grass). What is new where it stands - and of it the paths `ask` names -, how many are left in B's hand."""
            away()
            clear_plot()
            lock.console("time set 18000")
            lock.console(f"gamemode creative {name_b}")
            lock.console(f"tp {name_b} {bx + 0.5!r} {by} {bz + 0.5!r} 0 0")
            lock.sync()
            grown, _ = summon_even(mob, x1 + 0.5, float(y1), z1 + 0.5, STILL)
            hold(egg, count, components, given)
            lock.sync()
            lock.console(f"gamemode {mode} {name_b}")
            lock.sync()
            a.absorb()
            known = len(a.added)
            b.c.send("interact", mc.interact(grown))
            b.c.send("punch", b"")      # (the swing a client sends with it)
            if after_use:
                b.c.send("use_item", mc.varint(0) + mc.varint(4000) + struct.pack(">ff", 0.0, 90.0))
            lock.sync()
            a.absorb()
            b.absorb()
            facts = {"left": query(name_b, "SelectedItem.count")}
            new = sorted(eid for eid in set(a.added[known:]) if eid in a.mobs)
            facts["new"] = sorted(TYPE_NAME.get(a.mobs[eid][0], a.mobs[eid][0]) for eid in new)
            if len(new) == 1:
                eid = new[0]
                one = str(uuid.UUID(bytes=a.uuids[eid]))     # (what earlier steps made is still out of the world)
                facts.update({"at": tuple(a.mobs[eid][1]), "IsBaby": query(one, "IsBaby"), "Rotation": query(one, "Rotation"),
                              "CustomName": query(one, "CustomName"), "CanPickUpLoot": query(one, "CanPickUpLoot"),
                              "PersistenceRequired": query(one, "PersistenceRequired")})
                shown = a.data.get(eid, {})
                # What a finalizeSpawn would have left - it runs for no young one an egg makes of a mob - as /attribute
                # tells it: Mob's "random_spawn_bonus" on the follow range (its value would not be its base), and of a
                # zombie (handleAttributes) the reinforcements' chance drawn into its base, the knockback resistance's
                # bonus, a longer sight. (Whether a young zombie picks up loot - onOffspringSpawnedFromEgg's draw - is not
                # compared: 0.55 times a special multiplier of at most one is a chance under one on any difficulty,
                # and nought on easy, where this runs.)
                facts["follow range"] = (told(f"attribute {one} minecraft:follow_range get"),
                                         told(f"attribute {one} minecraft:follow_range base get"))
                facts.update({path: query(one, path) for path in ask})
                if mob == "zoglin":
                    facts["shown young"] = shown.get(mc.ZOGLIN_DATA["kBaby"])
                    facts["damage"] = query(one, 'attributes[{id:"minecraft:attack_damage"}].base')
                elif mob in ("zombie", "husk"):
                    facts["shown young"] = shown.get(ZOMBIE_DATA["kBaby"])
                    facts["speed"] = query(one, 'attributes[{id:"minecraft:movement_speed"}]')
                    # (...where a transient modifier is not written: the value, as `/attribute` tells it.)
                    facts["speed told"] = told(f"attribute {one} minecraft:movement_speed get")
                    facts["knockback resistance"] = told(f"attribute {one} minecraft:knockback_resistance get")
                    facts["reinforcements"] = told(f"attribute {one} minecraft:spawn_reinforcements base get")
            lock.console(f"gamemode creative {name_b}")
            b.give(36, None)
            lock.sync()
            return facts

        def hold(egg: str, count: int, components: dict | None, given: str | None) -> None:
            """B (in creative) holds `count` of `egg` with `components` - or, `given`, what `/give` makes of that line
            (a component a command spells by name: a variant)."""
            if given:
                b.give(36, None)
                lock.sync()
                lock.console(f"clear {name_b}")
                lock.console(f"give {name_b} {given} {count}")
            else:
                b.give(36, egg, count, components)
            b.select(0)
            lock.sync()

        def pitch_of(pitch: float) -> str:
            """LivingEntity.getVoicePitch: "(nextFloat() - nextFloat()) * 0.2f + (isBaby() ? 1.5f : 1.0f)" - a draw,
            compared as the range it is in."""
            return "1 +- 0.2" if 0.8 <= pitch <= 1.2 else "1.5 +- 0.2" if 1.3 <= pitch <= 1.7 else repr(pitch)

        hatch_seq = [3000]

        def hatched(egg: str, entity: dict | None = None, same_sound: bool = True, given: str | None = None,
                    ask: tuple = (), age_drawn: bool = False, colour_drawn: bool = False, shown: tuple = ()) -> dict:
            """B, in creative, uses `egg` (with an entity_data of `entity`: {"id": ..., ...}; or what `/give` makes of
            `given`) on top of the grass: what is new - and of it the paths `ask` names, and what A is `shown` of it (places
            in its data) -, and every sound B is told of then - which, at what place on the plot, how loud, how high.
            `same_sound`: whether which sound it is is compared (a cow's sound variant is drawn); `age_drawn`: whether it is
            young is drawn (Zombie.finalizeSpawn: one in twenty), and the sound's pitch is compared as fitting its age or
            not; `colour_drawn`: a sheep's colour is Sheep.finalizeSpawn's draw, compared as one of the colours a temperate
            biome's draw gives."""
            away()
            clear_plot()
            lock.console("time set 18000")
            lock.console(f"gamemode creative {name_b}")
            lock.console(f"tp {name_b} {bx + 0.5!r} {by} {bz + 0.5!r} 0 0")
            lock.sync()
            comps = None
            if entity:
                kind = TYPE["k" + "".join(p.capitalize() for p in entity["id"].split(":")[1].split("_"))]
                comps = {"kEntityData": mc.varint(kind) + mc.nbt({k: v for k, v in entity.items() if k != "id"})}
            hold(egg, 1, comps, given)
            a.absorb()
            b.absorb()
            known = len(a.added)
            hatch_seq[0] += 1
            b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(x1, y1 - 1, z1) + mc.varint(1) +
                     struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" + mc.varint(hatch_seq[0]))
            lock.sync()
            heard = []
            for name, data in b.log:
                if name != "sound":
                    continue
                r = mc.Reader(bytes.fromhex(data))
                holder = r.varint()
                sound = holder - 1 if holder else r.str()
                source = r.varint()
                at = (r.i32() / 8 - ox, r.i32() / 8, r.i32() / 8 - oz)
                volume, pitch = r.f32(), r.f32()
                heard.append({"sound": sound if same_sound else "drawn", "source": source, "at": at, "volume": volume,
                              "pitch": pitch_of(pitch)})
            a.absorb()
            b.absorb()
            new = sorted(eid for eid in set(a.added[known:]) if eid in a.mobs)
            facts = {"new": sorted(TYPE_NAME.get(a.mobs[eid][0], a.mobs[eid][0]) for eid in new), "heard": heard}
            if len(new) == 1:
                one = str(uuid.UUID(bytes=a.uuids[new[0]]))
                facts.update({path: query(one, path) for path in ask})
                facts.update({f"shown {place}": a.data.get(new[0], {}).get(place) for place in shown})
                if colour_drawn and facts.get("Color") in ("0b", "15b", "7b", "8b", "12b", "6b"):
                    facts["Color"] = "of the draw's set"
                if age_drawn:
                    young = query(one, "IsBaby") == "1b"
                    for h in heard:
                        h["pitch"] = "fits its age" if h["pitch"] == ("1.5 +- 0.2" if young else "1 +- 0.2") else h["pitch"]
            b.give(36, None)
            lock.sync()
            return facts

        out.append(("a cow hatches", hatched("kCowSpawnEgg", same_sound=False)))
        out.append(("a cow of the classic sound hatches", hatched("kCowSpawnEgg", {"id": "minecraft:cow",
                                                                                  "sound_variant": "minecraft:classic"})))
        out.append(("a zombie hatches", hatched("kZombieSpawnEgg", age_drawn=True)))
        out.append(("a baby zombie hatches", hatched("kZombieSpawnEgg", {"id": "minecraft:zombie", "IsBaby": mc.Byte(1)})))
        out.append(("a silent zombie hatches", hatched("kZombieSpawnEgg", {"id": "minecraft:zombie", "Silent": mc.Byte(1)})))
        out.append(("a creeper hatches", hatched("kCreeperSpawnEgg")))
        # What a mob takes of the components of the stack that made it (Entity.applyComponentsFromItemStack): on the
        # grass, after finalizeSpawn and under the egg's own tag; on a mob of its kind, over what its parents gave.
        out.append(("a warm cow of the moody sound hatches", hatched("", same_sound=False, ask=("variant", "sound_variant"),
                    given='cow_spawn_egg[cow/variant="warm",cow/sound_variant="moody"]')))
        out.append(("a cold cow's egg with a warm tag", hatched("", same_sound=False, ask=("variant",),
                    given='cow_spawn_egg[cow/variant="cold",entity_data={id:"minecraft:cow",variant:"minecraft:warm"}]')))
        out.append(("a cold pig hatches", hatched("", same_sound=False, ask=("variant",), given='pig_spawn_egg[pig/variant="cold"]')))
        out.append(("a warm chicken hatches", hatched("", same_sound=False, ask=("variant",),
                    given='chicken_spawn_egg[chicken/variant="warm"]')))
        out.append(("a white sheep hatches", hatched("", ask=("Color",), given='sheep_spawn_egg[sheep/color="white"]')))
        out.append(("a red sheep hatches", hatched("", ask=("Color",), given='sheep_spawn_egg[sheep/color="red"]')))
        out.append(("a white sheep's tag", hatched("kSheepSpawnEgg", {"id": "minecraft:sheep", "Color": mc.Byte(0)}, ask=("Color",))))
        # ...where the egg's tag says a key, what the class's reader makes of it: a shorn sheep's colour is still
        # finalizeSpawn's (the tag merged over what the sheep saved); a variant the registry has not leaves the
        # component's ("ifPresent"); a mooshroom's Type that is none is red ("orElse(DEFAULT)"); a sheep's Color that is
        # no number, or none of the sixteen as a byte, is white (DyeColor.LEGACY_ID_CODEC: Codec.BYTE, byId ZERO).
        out.append(("a shorn sheep's egg", hatched("kSheepSpawnEgg", {"id": "minecraft:sheep", "Sheared": mc.Byte(1)},
                                                    ask=("Sheared", "Color"), colour_drawn=True)))
        out.append(("a shorn lime sheep's egg", hatched("kSheepSpawnEgg", {"id": "minecraft:sheep", "Sheared": mc.Byte(1),
                                                                            "Color": mc.Byte(5)}, ask=("Sheared", "Color"))))
        out.append(("a warm cow's egg whose tag names no variant", hatched("", same_sound=False, ask=("variant", "sound_variant"),
                    given='cow_spawn_egg[cow/variant="warm",cow/sound_variant="moody",'
                          'entity_data={id:"minecraft:cow",variant:"minecraft:nope",sound_variant:"nope"}]')))
        out.append(("a brown mooshroom's egg whose tag names no Type", hatched("", ask=("Type",),
                    given='mooshroom_spawn_egg[mooshroom/variant="brown",entity_data={id:"minecraft:mooshroom",Type:"nope"}]')))
        out.append(("a red sheep's egg whose Color is a word", hatched("", ask=("Color",),
                    given='sheep_spawn_egg[sheep/color="red",entity_data={id:"minecraft:sheep",Color:"x"}]')))
        out.append(("a red sheep's egg whose Color is 20", hatched("", ask=("Color",),
                    given='sheep_spawn_egg[sheep/color="red",entity_data={id:"minecraft:sheep",Color:20b}]')))
        out.append(("a red sheep's egg whose Color is 261", hatched("", ask=("Color",),
                    given='sheep_spawn_egg[sheep/color="red",entity_data={id:"minecraft:sheep",Color:261}]')))
        out.append(("a red sheep's egg whose Color is -3", hatched("", ask=("Color",),
                    given='sheep_spawn_egg[sheep/color="red",entity_data={id:"minecraft:sheep",Color:-3b}]')))
        out.append(("a brown mooshroom hatches", hatched("", ask=("Type",), given='mooshroom_spawn_egg[mooshroom/variant="brown"]')))
        out.append(("a lime shulker hatches", hatched("", ask=("Color",), given='shulker_spawn_egg[shulker/color="lime"]')))
        out.append(("a shulker's egg with no colour", hatched("kShulkerSpawnEgg", ask=("Color",))))
        out.append(("a warm cow's egg on a cow", egg_on("cow", "", "creative", ask=("variant", "Age"),
                    given='cow_spawn_egg[cow/variant="warm"]')))
        out.append(("a red sheep's egg on a sheep", egg_on("sheep", "", "creative", ask=("Color", "Age"),
                    given='sheep_spawn_egg[sheep/color="red"]')))
        out.append(("an egg with custom data on a zombie", egg_on("zombie", "", "creative", ask=("data",),
                    given='zombie_spawn_egg[custom_data={a:1b}]')))
        out.append(("its egg on a zombie, in survival", egg_on("zombie", "kZombieSpawnEgg", "survival", 2)))
        out.append(("its egg on a zombie, in creative", egg_on("zombie", "kZombieSpawnEgg", "creative", 2)))
        out.append(("a named egg on a zombie", egg_on("zombie", "kZombieSpawnEgg", "survival", 1,
                                                       {"kCustomName": mc.nbt("Junior")})))
        out.append(("its egg on a husk", egg_on("husk", "kHuskSpawnEgg", "survival", 2)))
        out.append(("its egg on a zoglin", egg_on("zoglin", "kZoglinSpawnEgg", "survival", 2)))
        out.append(("its egg on a creeper", egg_on("creeper", "kCreeperSpawnEgg", "survival", 2)))
        out.append(("its egg on a skeleton", egg_on("skeleton", "kSkeletonSpawnEgg", "survival", 2)))
        out.append(("a creeper's egg on a zombie", egg_on("zombie", "kCreeperSpawnEgg", "survival", 2, after_use=True)))

        # ---- what an egg's tag says a zombie wears, on hard in an old world (special 0.875 here, up to 1 on vanilla):
        # EntityType.create runs finalizeSpawn first and puts the tag over what it made after (TypedEntityData.loadInto:
        # the save, the tag merged over it by CompoundTag.merge, loaded) - so finalizeSpawn finds the slots empty, a slot
        # the tag names is the tag's stack merged over what was drawn there (an enchanted iron weapon under {id:"stick"}
        # is an enchanted stick), and one it does not name keeps what was drawn. Hatched a hundred times each (on 28
        # blocks of the plot, three or four to one), compared as "within" mean +- 4 sd of its chance.
        def on_hard(n: int, egg: str, components: dict | None = None, given: str | None = None) -> int:
            """B uses `egg` (or what `/give` makes of `given`) `n` times on the grass about the plot, on hard in an old world:
            the place in A's list of what it has been shown, from which on it is new."""
            away()
            clear_plot()
            lock.console("difficulty hard")
            lock.console("time set 1554000")
            lock.console(f"gamemode creative {name_b}")
            lock.console(f"tp {name_b} {bx + 0.5!r} {by} {bz + 0.5!r} 0 0")
            lock.sync()
            hold(egg, 1, components, given)
            a.absorb()
            known = len(a.added)
            for i in range(n):
                hatch_seq[0] += 1
                bx_, bz_ = bx - 3 + i % 7, bz + 1 + i // 7 % 4
                b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(bx_, y1 - 1, bz_) + mc.varint(1) +
                         struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" + mc.varint(hatch_seq[0]))
                if i % 25 == 24:
                    lock.sync()
            lock.sync()
            a.absorb()
            return known

        def hatched_many(entity: dict, n: int) -> list:
            known = on_hard(n, "kZombieSpawnEgg", {"kEntityData": mc.varint(TYPE["kZombie"]) + mc.nbt(entity)})
            lock.run(1)
            a.absorb()
            got = [dict(a.worn.get(e, {})) for e in new_of("kZombie", known)]
            b.give(36, None)
            lock.console("difficulty easy")
            lock.console("time set 18000")
            away()
            return got

        def within(count: int, n: int, lo: float, hi: float) -> bool:
            return n * lo - 4 * math.sqrt(n * lo * (1 - lo)) <= count <= n * hi + 4 * math.sqrt(n * hi * (1 - hi))

        MAIN, HEAD = mc.EQUIPMENT_SLOT["kMainhand"], mc.EQUIPMENT_SLOT["kHead"]
        BELOW = {mc.EQUIPMENT_SLOT[k] for k in ("kChest", "kLegs", "kFeet")}

        def enchanted(stack) -> bool:
            return bool(stack and (stack[2].get("kEnchantments") or {}))

        # A stick in its hand: always a stick - enchanted only where finalizeSpawn drew a weapon ("nextFloat() < 0.05f"
        # on hard) and enchanted it ("nextFloat() < 0.25f * special"): 0.0109 to 0.0125 (of 100: 0 to 5; one that
        # enchants the tag's stick itself would be 0.22 - 22).
        sticks = hatched_many({"equipment": {"mainhand": {"id": "minecraft:stick"}}}, 100)
        out.append(("a zombie's egg with a stick in its tag, on hard", {
            "made": len(sticks), "a stick each": all(w.get(MAIN, (0,))[0] == mc.ITEM["kStick"] for w in sticks),
            "enchanted sticks within": within(sum(enchanted(w.get(MAIN)) for w in sticks), len(sticks), 0.05 * 0.25 * 0.875,
                                              0.05 * 0.25)}))
        # A leather helmet on its head: always that - enchanted where finalizeSpawn drew armour (0.15 * special) and
        # enchanted the head of it (0.5 * special): 0.0574 to 0.075 (of 100: 0 to 18; one that enchants the tag's
        # helmet itself: 0.44 - 44) -; below the head what was drawn, where it was ("from the head down": 0.9 of the
        # dressed have a chest piece - 0.118 to 0.135).
        heads = hatched_many({"equipment": {"head": {"id": "minecraft:leather_helmet"}}}, 100)
        out.append(("a zombie's egg with a helmet in its tag, on hard", {
            "made": len(heads), "the tag's helmet each": all(w.get(HEAD, (0,))[0] == mc.ITEM["kLeatherHelmet"] for w in heads),
            "enchanted helmets within": within(sum(enchanted(w.get(HEAD)) for w in heads), len(heads), 0.15 * 0.875 * 0.5 * 0.875,
                                               0.15 * 0.5),
            "a chest piece within": within(sum(mc.EQUIPMENT_SLOT["kChest"] in w for w in heads), len(heads),
                                           0.15 * 0.875 * 0.9, 0.15 * 0.9),
            "worn below the head, a chest piece first": all(not (BELOW & set(w)) or mc.EQUIPMENT_SLOT["kChest"] in w
                                                            for w in heads)}))

        # ---- what an egg's tag says of the rest that finalizeSpawn draws, on hard in an old world: it is loaded over what was
        # drawn, so a key it names is what it says of every one that hatches - all of them, or none, and compared so - and
        # what it does not name is as it was drawn: compared as what must hold of it whatever was. (Before a tick is run: an
        # age counts, and an effect.)
        broods = [0]

        def brood(kind: str, tag: str, n: int) -> list:
            """`n` of an egg of `kind` with `tag` in its entity_data, hatched: the ids of what is new. many() asks of them."""
            broods[0] += 1
            known = on_hard(n, "", given=f'{kind}_spawn_egg[entity_data={{id:"minecraft:{kind}",Tags:["egg{broods[0]}"]{tag}}}]')
            return new_of("k" + "".join(p.capitalize() for p in kind.split("_")), known)

        def many(nbt: str = "{}") -> int | None:
            """How many of the last brood are saved with what `nbt` says: as many as a /swing finds."""
            mark = len(a.log)
            a.c.send("chat_command", mc.mc_str(f"swing @e[tag=egg{broods[0]},nbt={nbt}]"))
            lock.sync()
            for name, data in a.log[mark:]:
                if name != "system_chat":
                    continue
                said = mc.Reader(bytes.fromhex(data)).nbt()
                if isinstance(said, dict) and str(said.get("translate", "")).startswith("commands.swing.success"):
                    return int(said["with"][0]) if said["translate"].endswith(".multiple") else 1
                if "argument.entity.notfound.entity" in str(said):
                    return 0
            return None

        def each(eids: list, what: str) -> list:
            """What `/attribute ... <what>` tells of each of them, a value once: of one that a tag fixes there is one."""
            return sorted({told(f"attribute {uuid.UUID(bytes=a.uuids[eid])} minecraft:{what}") for eid in eids}, key=str)

        # A zombie picks up loot (0.55 * special), breaks doors (0.1 * special) and is young (0.05), each by a draw.
        eids = brood("zombie", "", 40)
        out.append(("forty zombies of an egg that says nothing", {
            "there are": many(), "pick up loot within": within(many("{CanPickUpLoot:1b}") or 0, 40, 0.55 * 0.875, 0.55)}))
        eids = brood("zombie", ",CanPickUpLoot:0b,CanBreakDoors:0b,IsBaby:0b", 40)
        out.append(("forty zombies of an egg that says no", {
            "there are": many(), "pick up loot": many("{CanPickUpLoot:1b}"), "break doors": many("{CanBreakDoors:1b}"),
            "young": many("{IsBaby:1b}"), "speeds": each(eids, "movement_speed get"),
            "shown young": sum(bool(a.data.get(eid, {}).get(ZOMBIE_DATA["kBaby"])) for eid in eids)}))
        eids = brood("zombie", ",CanPickUpLoot:1b,CanBreakDoors:1b,IsBaby:1b", 10)
        out.append(("ten zombies of an egg that says yes", {
            "there are": many(), "pick up loot": many("{CanPickUpLoot:1b}"), "break doors": many("{CanBreakDoors:1b}"),
            "young": many("{IsBaby:1b}"), "speeds": each(eids, "movement_speed get"),
            "shown young": sum(bool(a.data.get(eid, {}).get(ZOMBIE_DATA["kBaby"])) for eid in eids)}))
        # Its attributes: handleAttributes draws a base for the reinforcements and three modifiers (a longer sight one time in
        # four). A base and a modifier of the tag's are put over those of that name (AttributeInstance.apply), and nothing is
        # taken off: the knockback resistance, which it does not name, is what was drawn - up to 0.05, and another of each.
        eids = brood("zombie", ',attributes:[{id:"minecraft:spawn_reinforcements",base:0.5d},{id:"minecraft:follow_range",base:20d,'
                     'modifiers:[{id:"minecraft:zombie_random_spawn_bonus",amount:0.5d,operation:"add_multiplied_total"}]}]', 12)
        drawn = each(eids, "knockback_resistance get")
        out.append(("twelve zombies of an egg with attributes", {
            "there are": many(), "reinforcements": each(eids, "spawn_reinforcements base get"),
            "sight, its base": each(eids, "follow_range base get"),
            "sight, more by": each(eids, "follow_range modifier value get minecraft:zombie_random_spawn_bonus"),
            "knockback resistance is as drawn": len(drawn) > 1 and all(isinstance(v, float) and 0 < v <= 0.0500001 for v in drawn)}))
        # A leader's bonuses (drawn of one in twenty-three: of some of sixty, but for one time in fourteen), said of each:
        # 20 * (1 + 2) at the most - and its health is what it was made with: 20, or of one that was drawn a leader what that made
        # it, held to 60.
        eids = brood("zombie", ',attributes:[{id:"minecraft:spawn_reinforcements",base:0.5d,modifiers:[{id:"minecraft:leader_zombie_bonus",'
                     'amount:0.25d,operation:"add_value"}]},{id:"minecraft:max_health",base:20d,modifiers:['
                     '{id:"minecraft:leader_zombie_bonus",amount:2d,operation:"add_multiplied_total"}]}]', 60)
        health = [float((query(str(uuid.UUID(bytes=a.uuids[eid])), "Health") or "-1f").rstrip("f")) for eid in eids]
        out.append(("sixty zombies of a leader's egg", {
            "there are": many(), "reinforcements": each(eids[:12], "spawn_reinforcements get"),
            "most health": each(eids[:12], "max_health get"),
            "health is what it was made with": all(v == 20 or 40 <= v <= 60 for v in health)}))
        # A skeleton is made with a bow, and has the goal for it; its tag's sword - merged over the bow - is no bow.
        eids = brood("skeleton", ',equipment:{mainhand:{id:"minecraft:iron_sword"}}', 10)
        lock.run(2)
        a.absorb()
        out.append(("ten skeletons of an egg with a sword", {
            "there are": many(), "hold it": many('{equipment:{mainhand:{id:"minecraft:iron_sword"}}}'),
            "weapon goals": sorted({(priority, name) for eid in eids for priority, _, name in a.values.get((eid, GOALS)) or []
                                    if priority == 4})}))    # (its melee goal is an anonymous class's, told by no name)
        # A spider draws an effect for good (0.1 * special): a tag's list is the whole of what it has.
        eids = brood("spider", ',active_effects:[{id:"minecraft:strength",amplifier:1b,duration:300}]', 40)
        out.append(("forty spiders of an egg with an effect", {
            "there are": many(), "have it": many('{active_effects:[{id:"minecraft:strength",amplifier:1b,duration:300}]}'),
            "have": sorted({str(query(str(uuid.UUID(bytes=a.uuids[eid])), "active_effects")) for eid in eids})}))
        eids = brood("spider", ",active_effects:[]", 40)
        out.append(("forty spiders of an egg with no effect", {"there are": many(), "have one": many("{active_effects:[{}]}")}))
        # A hoglin is young one time in five, and hits as hard as it is old (ageBoundaryReached, which a tag's Age crosses).
        for name, age, n in (("grown", 0, 40), ("young", -100, 10)):
            brood("hoglin", f",Age:{age}", n)
            out.append((f"hoglins of an egg that says {name}", {
                "there are": many(), "of that age": many(f"{{Age:{age}}}"),
                "hit as a young one": many('{attributes:[{id:"minecraft:attack_damage",base:0.5d}]}')}))
        # A vindicator leads (0.06), and has a banner for it: the tag says who leads, and gives nobody one.
        for name, leads, n in (("nobody leads", 0, 60), ("each leads", 1, 5)):
            brood("vindicator", f",PatrolLeader:{leads}b", n)
            out.append((f"vindicators of an egg that says {name}", {"there are": many(), "lead": many("{PatrolLeader:1b}")}))
        # A goat has lost a horn one time in ten, and waits 600 to 6000 ticks to ram: the memory of a tag's Brain is put over that
        # one, and the other - when it leaps - is as it was drawn (CompoundTag.merge goes into the compounds).
        ram = 'Brain:{memories:{"minecraft:ram_cooldown_ticks":{value:4321}}}'
        eids = brood("goat", ",HasLeftHorn:1b,HasRightHorn:1b," + ram, 40)
        leaps = [query(str(uuid.UUID(bytes=a.uuids[eid])), 'Brain.memories."minecraft:long_jump_cooling_down".value') for eid in eids[:12]]
        out.append(("forty goats of an egg with two horns", {
            "there are": many(), "have both": many("{HasLeftHorn:1b,HasRightHorn:1b}"), "ram": many("{" + ram + "}"),
            "leap is as drawn": all(v and 600 <= int(v) <= 1200 for v in leaps)}))
        away()
        lock.console("difficulty easy")
        lock.console("time set 18000")

        # ---- ...and what is fixed whatever is drawn. Johnny is who the stack names so (setCustomName), unless the tag says
        # that he is not - and not whom the tag names (it sets the name, and reads the flag after). A camel lies (LastPoseTick
        # below nought). The health is the one it was made with, whatever the most is now. The UUID is its own.
        out.append(("a vindicator's egg called Johnny", hatched("", ask=("CustomName", "Johnny"),
                    given='vindicator_spawn_egg[custom_name="Johnny"]')))
        out.append(("...whose tag says that it is not", hatched("", ask=("CustomName", "Johnny"),
                    given='vindicator_spawn_egg[custom_name="Johnny",entity_data={id:"minecraft:vindicator",Johnny:0b}]')))
        out.append(("a vindicator's egg whose tag calls it Johnny", hatched("", ask=("CustomName", "Johnny"),
                    given='vindicator_spawn_egg[entity_data={id:"minecraft:vindicator",CustomName:"Johnny"}]')))
        # (A camel says of itself that it is tame - Camel.isTamed -, and what is loaded with that shows it: the flag 2, which a
        # camel that was only made does not show.)
        flags, pose = mc.HORSE_DATA["kIdFlags"], mc.DATA["kPose"]
        out.append(("a camel's egg", hatched("", ask=("Tame",), shown=(flags, pose), given="camel_spawn_egg")))
        out.append(("a camel's egg that says it lies", hatched("", ask=("LastPoseTick", "Tame"), shown=(flags, pose),
                    given='camel_spawn_egg[entity_data={id:"minecraft:camel",LastPoseTick:-50L}]')))
        out.append(("a cow's egg with twice the health", hatched("", same_sound=False, ask=("Health",),
                    given='cow_spawn_egg[entity_data={id:"minecraft:cow",attributes:[{id:"minecraft:max_health",base:20d}]}]')))
        facts = hatched("", ask=("UUID",), given='pig_spawn_egg[entity_data={id:"minecraft:pig",UUID:[I;1,2,3,4]}]', same_sound=False)
        facts["UUID"] = "the tag's" if facts.get("UUID") == "[I; 1, 2, 3, 4]" else "its own"
        out.append(("a pig's egg that says who it is", facts))
        # Entity.load: "setRot(getYRot(), getXRot())" - what whole turns leave of the one, the other held to a quarter -, and an
        # angle too large to be one (1e300 as a float) turns it nowhere: the other is taken all the same.
        pigs = lambda tag, **more: hatched("", same_sound=False, given=f'pig_spawn_egg[entity_data={{id:"minecraft:pig",{tag}}}]',  # noqa: E731
                                           **more)
        out.append(("a pig's egg turned twice about", pigs("Rotation:[725f,100f]", ask=("Rotation",))))
        out.append(("a pig's egg turned by no angle", pigs("Rotation:[1e300d,30d]", ask=("Rotation[1]",))))
        out.append(("a left-handed pig's egg", pigs("LeftHanded:1b", ask=("LeftHanded",), shown=(mc.MOB_DATA["kMobFlags"],))))
        out.append(("a right-handed pig's egg", pigs("LeftHanded:0b", ask=("LeftHanded",))))
        out.append(("a chicken's egg whose egg is due", hatched("", same_sound=False, ask=("EggLayTime",),
                    given='chicken_spawn_egg[entity_data={id:"minecraft:chicken",EggLayTime:0}]')))
        out.append(("a frog's egg of the cold", hatched("", ask=("variant", 'Brain.memories."minecraft:long_jump_cooling_down".value'),
                    given='frog_spawn_egg[entity_data={id:"minecraft:frog",variant:"minecraft:cold",'
                    'Brain:{memories:{"minecraft:long_jump_cooling_down":{value:5000}}}}]')))
        # (Animal.inLove, of one that nobody can feed into it.)
        out.append(("a camel husk's egg in love", hatched("", ask=("InLove", "Tame"),
                    given='camel_husk_spawn_egg[entity_data={id:"minecraft:camel_husk",InLove:500}]')))
        # The hits in store are held to the most of them, which is none, by a blow, or where that changes - and not because its
        # finalizeSpawn changed how far it sees (onAttributeUpdated asks which attribute it was).
        known = len(a.added)
        facts = pigs("NoAI:1b,AbsorptionAmount:8f", ask=("AbsorptionAmount",))
        lock.run(2)
        facts["two ticks later"] = [query(str(uuid.UUID(bytes=a.uuids[eid])), "AbsorptionAmount") for eid in new_of("kPig", known)]
        out.append(("a pig's egg with hits in store", facts))
        away()
        clear_plot()
        return out

    def farm_part() -> list:
        """What the farm animals do of their own, and what a hand does to them."""
        out = []
        clear_plot()
        away()
        b.give(36, None)
        b.select(0)
        bx, by, bz = w((6, 0, 5))
        lock.console(f"tp {name_b} {bx + 0.5!r} {by} {bz + 0.5!r}")
        lock.sync()
        (x1, y1, z1), (x2, _, z2) = w((5, 0, 8)), w((8, 0, 8))
        still = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        wool = mc.SHEEP_DATA["kWool"]
        # ---- a sheep shorn: one to three of its wool, and it is shorn; again: nothing
        sheep, tag = summon_even("sheep", x1 + 0.5, float(y1), z1 + 0.5, still + ",Color:4b")
        known = len(a.added)
        del a.sounds[:]
        use_on(sheep, "kShears")
        lock.run(1)
        a.absorb()
        got = items_of(known)
        facts = {"wool": sorted(set(got)), "some": 1 <= len(got) <= 3, "shorn": of_tag(tag, "Sheared"), "shown": a.data.get(sheep, {}).get(wool),
                 "heard": mc.SOUND["kEntitySheepShear"] in a.sounds}
        known = len(a.added)
        use_on(sheep, "kShears")
        lock.run(1)
        a.absorb()
        facts["again"] = items_of(known)
        out.append(("a sheep shorn", facts))
        away()
        # ---- a sheep dyed; a shorn one is not
        sheep, tag = summon_even("sheep", x1 + 0.5, float(y1), z1 + 0.5, still)
        del a.sounds[:]
        use_on(sheep, "kRedDye")
        facts = {"color": of_tag(tag, "Color"), "shown": a.data.get(sheep, {}).get(wool), "heard": mc.SOUND["kItemDyeUse"] in a.sounds}
        use_on(sheep, "kRedDye")
        shorn, tag = summon_even("sheep", x2 + 0.5, float(y1), z2 + 0.5, still + ",Sheared:1b,Color:14b")
        use_on(shorn, "kBlueDye")
        facts["shorn, dyed"] = of_tag(tag, "Color")
        out.append(("a sheep dyed", facts))
        away()
        # ---- a red sheep and a yellow one: their lamb is orange (what the two dyes make in a crafting grid)
        one, tag1 = summon_even("sheep", x1 + 0.5, float(y1), z1 + 0.5, ",Color:14b")
        two, tag2 = summon_even("sheep", x2 + 0.5, float(y1), z2 + 0.5, ",Color:4b")
        use_on(one, "kWheat")
        use_on(two, "kWheat")
        known = len(a.added)
        for _ in range(160):
            lock.run(1)
            a.absorb()
            if new_of("kSheep", known):
                break
        out.append(("a lamb of red and yellow", {"lambs": len(new_of("kSheep", known)), "color": query("@e[type=sheep,tag=!mp,limit=1]", "Color")}))
        away()
        # ---- lambs on grass: now and then one eats it (a draw: counts)
        clear_plot()
        for i in range(12):
            x, _, z = w((2 + i % 4 * 3, 0, 3 + i // 4 * 4))
            lock.console(f'summon minecraft:sheep {x + 0.5!r} {FLOOR} {z + 0.5!r} {{Tags:["mp"],PersistenceRequired:1b,Age:-24000}}')
        lock.sync()
        a.absorb()
        del a.events[:]
        a.changed.clear()
        for _ in range(4):
            lock.run(100)
            a.absorb()
        out.append(("lambs on grass", {"eats": sum(1 for _, event in a.events if event == 10),
                                       "bare": sum(1 for state in a.changed.values() if state == mc.BLOCK["kDirt"])}))
        away()
        clear_plot()
        # ---- a chicken that falls: what is left of its fall is cut, tick by tick
        hen, tag = summon_even("chicken", x1 + 0.5, float(y1) + 6.0, z1 + 0.5, still)
        states = []
        for _ in range(45):
            lock.run(1)
            states.append(asked(tag))
        out.append(("a chicken falls", {f"tick {i + 1}": st and (tuple(st["pos"]), tuple(st["vel"]), st["ground"], st["fall"])
                                        for i, st in enumerate(states)}))
        away()
        # ---- a chicken lays: an egg, when its time has come
        hen, tag = summon_even("chicken", x1 + 0.5, float(y1), z1 + 0.5, still + ",EggLayTime:6")
        known = len(a.added)
        del a.sounds[:]
        laid = None
        for tick in range(1, 12):
            lock.run(1)
            a.absorb()
            if items_of(known):
                laid = tick
                break
        left = of_tag(tag, "EggLayTime")
        out.append(("a chicken lays", {"after": laid, "what": items_of(known), "heard": mc.SOUND["kEntityChickenEgg"] in a.sounds,
                                       "next": bool(left and 5990 <= int(left) < 12000)}))
        chick, tag = summon_even("chicken", x2 + 0.5, float(y1), z2 + 0.5, still + ",Age:-24000,EggLayTime:3")
        known = len(a.added)
        lock.run(8)
        a.absorb()
        out.append(("a chick does not lay", {"what": items_of(known), "left": of_tag(tag, "EggLayTime")}))
        away()
        # ---- a cow milked; a calf is not
        cow, tag = summon_even("cow", x1 + 0.5, float(y1), z1 + 0.5, still)
        b.slots.clear()
        use_on(cow, "kBucket")
        facts = {"milk": sorted(ITEM_NAME.get(s[0], s[0]) for s in b.slots.values() if s and s[0] == mc.ITEM["kMilkBucket"])}
        calf, tag = summon_even("cow", x2 + 0.5, float(y1), z2 + 0.5, still + ",Age:-24000")
        lock.console(f"clear {name_b}")
        lock.sync()
        b.absorb()
        b.slots.clear()
        use_on(calf, "kBucket")
        facts["of a calf"] = sorted(ITEM_NAME.get(s[0], s[0]) for s in b.slots.values() if s and s[0] == mc.ITEM["kMilkBucket"])
        out.append(("a cow milked", facts))
        away()
        lock.console(f"clear {name_b}")
        # ---- a mooshroom: a bowl of its stew; shears make a cow of it, and five mushrooms
        moo, tag = summon_even("mooshroom", x1 + 0.5, float(y1), z1 + 0.5, still)
        b.slots.clear()
        use_on(moo, "kBowl")
        facts = {"stew": sorted(ITEM_NAME.get(s[0], s[0]) for s in b.slots.values() if s and s[0] == mc.ITEM["kMushroomStew"])}
        known = len(a.added)
        del a.sounds[:]
        del a.particles[:]
        use_on(moo, "kShears")
        lock.run(1)
        a.absorb()
        cows = new_of("kCow", known)
        facts.update({"cows": len(cows), "at": cows and tuple(a.mobs[cows[0]][1]), "gone": a.mobs.get(moo, (None,))[0] != TYPE["kMooshroom"],
                      "dropped": items_of(known),
                      "puff": mc.PARTICLE["kExplosion"] in a.particles, "heard": mc.SOUND["kEntityMooshroomShear"] in a.sounds,
                      "its tag": '"mp"' in (query("@e[type=cow,limit=1]", "Tags") or "")})
        out.append(("a mooshroom", facts))
        away()
        lock.console(f"clear {name_b}")
        # ---- what a cow, a pig, a chicken and a sheep are one of where they spawn with nothing said (plains)
        kinds = {}
        for kind in ("cow", "pig", "chicken"):
            seen, sounds = set(), set()
            for i in range(6):
                lock.console(f"summon minecraft:{kind} {x1 + 0.5!r} {y1} {z1 + 0.5!r}")
                lock.sync()
                seen.add(query(f"@e[type={kind},limit=1,sort=nearest]", "variant"))
                sounds.add(query(f"@e[type={kind},limit=1,sort=nearest]", "sound_variant"))
                away()
            kinds[kind] = sorted(seen, key=str)
            kinds[kind + " sounds are of its registry"] = all(s and s.startswith('"minecraft:') for s in sounds)
        out.append(("what spawns in a plain", kinds))
        # ---- a name tag: its name, and the mob is kept
        known = len(a.added)
        lock.console(f'summon minecraft:cow {x1 + 0.5!r} {y1} {z1 + 0.5!r} {{Tags:["mp","named"]}}')
        lock.sync()
        a.absorb()
        cow, tag = new_of("kCow", known)[0], "named"
        b.give(36, "kNameTag", 1, {"kCustomName": mc.nbt("Elsie")})
        b.select(0)
        lock.sync()
        b.c.send("interact", mc.interact(cow))
        lock.sync()
        b.give(36, None)
        lock.sync()
        out.append(("a name tag", {"name": of_tag(tag, "CustomName"), "kept": of_tag(tag, "PersistenceRequired")}))
        away()
        clear_plot()
        return out

    def fight_part() -> list:
        """Whom a monster is after and how it fights, step by step: (name, {fact: value}). A monster that is to be
        after B at once is summoned as one B has hurt (LivingEntity's `last_hurt_by_mob`): its HurtByTargetGoal draws
        nothing, where NearestAttackableTargetGoal looks one time in five."""
        out = []
        ints = struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name_b)))
        # (...and as one that stands: in the air - a summoned mob's first tick - no path is asked for, and an attack
        # that found none looks again only twenty ticks on, in which it may as well stroll off.)
        HURT = ",OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % ints
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        (sx, sy, sz), (gx, gy, gz) = w(START), w(GOAL)

        def begin(mode: str, at: tuple = GOAL, time: int = 18000) -> None:
            """A plot with nothing on it, B whole again and where a step wants it, by night unless it says."""
            away()
            clear_plot()
            lock.console(f"time set {time}")
            lock.console(f"gamemode creative {name_b}")
            lock.console(f"effect clear {name_b}")
            x, y, z = w(at)
            lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
            lock.console(f"gamemode {mode} {name_b}")
            if mode == "survival":      # (whole and fed again: what it mends by itself in a step is the step's own)
                lock.console(f"effect give {name_b} minecraft:instant_health 1 20 true")
                lock.console(f"effect give {name_b} minecraft:saturation 1 20 true")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()

        def walked(tag: str, ticks: int, to_the_hit: bool = False) -> dict:
            """A monster tick by tick: where it is, how fast, which way its body is turned, whether it stands - and
            the ticks in which B was told it has less health, with what the first of them took. (What it mends by itself
            it mends in its own ticks, of which a game that stands still has as many as it loops. Not how the monster's
            head is tilted either: until its attack has its LOOK flag it
            looks at a player when a draw says so.) `to_the_hit`: no further than the tick B is first hurt in - what
            walks on into a player is pushed by it, from where the player's own body is as it travels, and that goes on with
            every loop of a game that stands still: from where the two touch, nothing is the same twice.
            And how B is thrown by the first hit, as B is told - if that came from a block off or more: what has touched B before
            has pushed it.)"""
            states, health = [], []
            b.absorb()
            had, told = b.health, len(b.thrown)
            for tick in range(1, ticks + 1):
                lock.run(1)
                states.append(asked(tag))
                b.absorb()
                if b.health is not None and had is not None and b.health < had:
                    health.append((tick, had - b.health) if not health else tick)
                    if to_the_hit:
                        break
                had = b.health
            facts = {f"tick {i + 1}": st and (tuple(st["pos"]), tuple(st["vel"]), st["rot"][0], st["ground"])
                     for i, st in enumerate(states)}
            facts["B is hit"] = health
            hit = states[health[0][0] - 1] if health else None
            if hit:
                place = [float(v) for v in re.findall(r"-?[0-9.]+(?:E-?[0-9]+)?(?=d)", query(name_b, "Pos") or "")]
                b.absorb()
                if len(place) == 3 and max(abs(hit["pos"][i] - place[i]) for i in (0, 2)) >= 1.0:
                    facts["B is thrown"] = first_throw(b, b.entity_id, told)
            return facts

        def flag(eid: int, ids: dict, key: str):
            return a.data.get(eid, {}).get(ids[key])

        def started(eid: int, goal: str) -> bool:
            return a.started.get((eid, goal), 0) > 0

        def goals(eid: int) -> list:
            return [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []]

        def answer(command: str, key: str) -> str | None:
            """What an operator is told of a command, as the last argument of the translation `key`."""
            mark = len(a.log)
            a.c.send("chat_command", mc.mc_str(command))
            lock.sync()
            for kind, data in a.log[mark:]:
                if kind == "system_chat":
                    said = mc.Reader(bytes.fromhex(data)).nbt()
                    if isinstance(said, dict) and said.get("translate") == key:
                        last = said["with"][-1]     # (a number is an argument of its own: a tag of its type)
                        return _plain(last) if isinstance(last, (str, dict)) else repr(float(last))
            return None

        def zombified_piglins() -> None:
            """A zombified piglin: it lets B be until B hurts it, and then it and its kind about it are after B. What
            a draw decides - when it is first heard to be angry, when it next calls the others - is asked as "within"."""
            uuid_b = "[I; %d, %d, %d, %d]" % ints     # (as a tag is printed)

            def speed(tag: str) -> str | None:
                return answer(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed get",
                              "commands.attribute.value.get.success")

            def anger(tag: str) -> dict:
                end = of_tag(tag, "anger_end_time")
                return {"angry at": of_tag(tag, "angry_at"), "angry until": end if end in (None, "0L", "-1L") else "later"}

            def kept(tag: str) -> dict:
                return {key: of_tag(tag, key) for key in ("IsBaby", "CanBreakDoors", "DrownedConversionTime", "InWaterTime",
                                                          "anger_end_time", "angry_at")}

            # ---- with nobody about: its goals as Zombie.registerGoals and its own addBehaviourGoals add them, and its tag
            begin("creative")
            eid, tag = summon_even("zombified_piglin", sx + 0.5, float(sy), sz + 0.5, STILL)
            lock.run(4)
            a.absorb()
            # (Not which goals run, nor the id it holds: the look goals begin on a draw, and so does a spear.)
            out.append(("a zombified piglin", {"goals": goals(eid), "attacks": "ZombieAttackGoal" in running(eid),
                                               "tag": kept(tag),
                                               "holds anything": of_tag(tag, "equipment.mainhand.id") is not None}))
            # ---- made with nothing said (finalizeSpawn): a golden sword - one time in twenty a golden spear -, a hit of
            # five, and no chance of reinforcements
            begin("creative")
            lock.console("kill @e[type=zombified_piglin]")
            lock.sync()
            known = len(a.added)
            lock.console(f"summon minecraft:zombified_piglin {sx + 0.5!r} {sy} {sz + 0.5!r}")
            lock.sync()
            lock.run(4)
            a.absorb()
            made = new_of("kZombifiedPiglin", known)
            selector = "@e[type=zombified_piglin,limit=1]"
            out.append(("a zombified piglin made by a command", {
                "made": len(made),
                "holds gold": (query(selector, "equipment.mainhand.id") or "").strip('"') in ("minecraft:golden_sword",
                                                                                              "minecraft:golden_spear"),
                "its hit": answer(f"attribute {selector} minecraft:attack_damage base get", "commands.attribute.base_value.get.success"),
                "reinforcements": answer(f"attribute {selector} minecraft:spawn_reinforcements base get",
                                         "commands.attribute.base_value.get.success"),
                # (SummonCommand.createEntity loads a tag of its id alone: no "anger_end_time" in it reads as -1)
                "angry until": query(selector, "anger_end_time")}))
            lock.console("kill @e[type=zombified_piglin]")
            # ---- ...and one of an egg (TypedEntityData.loadInto: what a fresh one saves, "anger_end_time" 0, loaded)
            begin("creative")
            lock.console("kill @e[type=zombified_piglin]")
            lock.sync()
            known = len(a.added)
            b.give(36, "kZombifiedPiglinSpawnEgg")
            b.select(0)
            lock.sync()
            b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*w((GOAL[0] + 1, -1, GOAL[2]))) + mc.varint(1) +
                     struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" + mc.varint(1))
            lock.sync()
            b.give(36, None)
            lock.run(2)
            a.absorb()
            out.append(("a zombified piglin of an egg", {"made": len(new_of("kZombifiedPiglin", known)),
                                                         "angry until": query(selector, "anger_end_time")}))
            lock.console("kill @e[type=zombified_piglin]")
            # ---- a survivor it sees: it lets B be (its NearestAttackableTargetGoal is of whom it is angry at)
            begin("survival")
            eid, tag = summon_even("zombified_piglin", sx + 0.5, float(sy), sz + 0.5, STILL)
            lock.run(100)
            a.absorb()
            # (not which goal runs: its two look goals begin on a draw of two in a hundred each tick)
            out.append(("a zombified piglin and a player in sight", {"attacks": "ZombieAttackGoal" in running(eid),
                                                                     "target": "ZombieAttackGoal" in running(eid) or
                                                                               "NearestAttackableTargetGoal" in running(eid),
                                                                     **anger(tag)}))
            # ---- one that B hurt: it comes - tick by tick, faster by 0.05 from the tick behind the one it is angry in -
            # and hits with its golden sword: five and three
            begin("survival")
            eid, tag = summon_even("zombified_piglin", sx + 0.5, float(sy), sz + 0.5,
                                   HURT + ',equipment:{mainhand:{id:"minecraft:golden_sword"}}')
            facts = walked(tag, 130, to_the_hit=True)
            a.absorb()
            facts.update(anger(tag))
            facts["angry at B"] = of_tag(tag, "angry_at") == uuid_b
            facts["speed"] = speed(tag)
            facts["running"] = running(eid)
            facts["arms"] = (flag(eid, MOB_DATA, "kMobFlags") or 0) & 4
            out.append(("a zombified piglin that was hurt", facts))
            # ---- ...and B has everything: at ease, angry at nobody, as fast as it was
            lock.console(f"gamemode creative {name_b}")
            lock.run(6)
            a.absorb()
            out.append(("its target has everything", {"attacks": "ZombieAttackGoal" in running(eid), **anger(tag),
                                                      "speed": speed(tag)}))
            # ---- a baby that B hurt: angry, and no faster for it than a baby is
            begin("survival")
            eid, tag = summon_even("zombified_piglin", sx + 0.5, float(sy), sz + 0.5, ",IsBaby:1b" + HURT)
            lock.run(6)
            a.absorb()
            out.append(("a baby zombified piglin that was hurt", {**anger(tag), "speed": speed(tag),
                                                                  "baby": flag(eid, ZOMBIE_DATA, "kBaby")}))
            # ---- B hits one: one beside it is after B at once (HurtByTargetGoal.setAlertOthers), one twelve blocks
            # above it - out of the box it calls within, ten up and down - is not, then or a hundred ticks on
            begin("survival", at=(4, 0, 4))
            lock.console(f"effect give {name_b} minecraft:resistance 1000 4 true")
            (x1, y1, z1), (x2, _, z2) = w((4, 0, 6)), w((9, 0, 6))
            lock.console(f"setblock {at((4, 11, 6))} minecraft:stone")
            hit, hit_tag = summon_even("zombified_piglin", x1 + 0.5, float(y1), z1 + 0.5, STILL)
            near, near_tag = summon_even("zombified_piglin", x2 + 0.5, float(y1), z2 + 0.5, STILL)
            far, far_tag = summon_even("zombified_piglin", x1 + 0.5, float(y1 + 12), z1 + 0.5, STILL)
            lock.run(2)
            b.c.send("attack", mc.varint(hit))
            b.c.send("punch", b"")
            lock.sync()
            lock.run(30)
            a.absorb()
            facts = {"the one hit": of_tag(hit_tag, "angry_at") == uuid_b, "the one beside it": of_tag(near_tag, "angry_at") == uuid_b,
                     "the one above": of_tag(far_tag, "angry_at")}
            lock.run(100)
            facts["the one above, later"] = of_tag(far_tag, "angry_at")
            out.append(("a zombified piglin is hit, and its kind hears of it", facts))
            lock.console(f"setblock {at((4, 11, 6))} minecraft:air")
            # ---- one that comes when the first is after B already is called by it in four to six seconds - eighty to a
            # hundred and twenty ticks from the tick the first had B for a target (maybeAlertOthers: while it sees B)
            begin("survival")
            lock.console(f"effect give {name_b} minecraft:resistance 1000 4 true")
            first, first_tag = summon_even("zombified_piglin", sx + 0.5, float(sy), sz + 0.5, HURT + STILL)
            lock.run(1)
            late, late_tag = summon_even("zombified_piglin", sx + 0.5, float(sy), sz + 2.5, STILL)
            called = None
            for tick in range(2, 140):
                lock.run(1)
                if of_tag(late_tag, "angry_at") == uuid_b:
                    called = tick
                    break
            out.append(("a zombified piglin that comes later", {"the first": of_tag(first_tag, "angry_at") == uuid_b,
                                                                "called at all": called is not None,
                                                                "called after 79": called is not None and called >= 80,
                                                                "called by 122": called is not None and called <= 122}))
            # ---- anger that runs out: forty ticks of it from its tag ("AngerTime"), at somebody who is not here - faster
            # by 0.05 while it lasts, and in the tick it ends at ease again
            begin("creative")
            eid, tag = summon_even("zombified_piglin", sx + 0.5, float(sy), sz + 0.5,
                                   STILL + ",AngerTime:40,angry_at:[I;1,2,3,4]")
            lock.run(2)
            facts = {"angry": anger(tag), "speed": speed(tag)}
            ends = None
            for tick in range(3, 60):
                lock.run(1)
                if of_tag(tag, "anger_end_time") == "-1L":
                    ends = tick
                    break
            facts.update({"ends in tick": ends, "then": anger(tag), "speed then": speed(tag)})
            out.append(("a zombified piglin whose anger runs out", facts))

        def charged_heads() -> None:
            """What a charged creeper's blast takes off what it kills (Creeper.killedEntity, the table charged_creeper/root):
            the heads that lie there afterwards, and whether what stood about it died. (Only heads are counted: what
            the dead give of their own tables, and the blocks the blast breaks, are drawn.)"""
            NOAI = ",NoAI:1b"
            CHARGED = ",powered:1b"

            def heads(known: int) -> list:
                return [n for n in items_of(known) if n and ("Head" in n or "Skull" in n)]

            def blast(victims: list, creeper: str = CHARGED) -> dict:
                """The victims about START, not thinking, and a creeper lit at START with a fuse of one tick."""
                begin("creative")
                mark = len(a.added)
                for i, (mob, more) in enumerate(victims):
                    dx, dz = ((2, 0), (-2, 0), (0, 2), (0, -2))[i]
                    lock.console(f'summon minecraft:{mob} {sx + 0.5 + dx!r} {sy} {sz + 0.5 + dz!r} '
                                 f'{{Tags:["mp"],PersistenceRequired:1b{NOAI}{more}}}')
                lock.sync()
                a.absorb()
                stood = [eid for eid in a.added[mark:] if eid in a.mobs]
                known = len(a.added)
                lock.console(f'summon minecraft:creeper {sx + 0.5!r} {sy} {sz + 0.5!r} '
                             f'{{Tags:["mp"],PersistenceRequired:1b,ignited:1b,Fuse:1s{creeper}{STILL}}}')
                lock.sync()
                lock.run(30)
                a.absorb()
                return {"heads": heads(known), "victims": len(stood), "still there": sum(1 for eid in stood if eid in a.mobs)}

            out.append(("a charged creeper's blast and a zombie", blast([("zombie", "")])))
            out.append(("a charged creeper's blast and a baby zombie", blast([("zombie", ",IsBaby:1b")])))
            out.append(("a charged creeper's blast and a skeleton", blast([("skeleton", "")])))
            out.append(("a charged creeper's blast and a wither skeleton", blast([("wither_skeleton", "")])))
            out.append(("a charged creeper's blast and a creeper", blast([("creeper", "")])))
            out.append(("a charged creeper's blast and a piglin", blast([("piglin", "")])))
            out.append(("a charged creeper's blast and a husk", blast([("husk", "")])))
            out.append(("a charged creeper's blast and two zombies", blast([("zombie", ""), ("zombie", "")])))
            # (Which of the three gives it is whom the blast hurts first, the order of ServerExplosion.hurtEntities' list -
            # not compared here: the count is, and that it is one of theirs.)
            facts = blast([("zombie", ""), ("skeleton", ""), ("creeper", "")])
            facts["heads"] = [len(facts["heads"]), all(n in ("kZombieHead", "kSkeletonSkull", "kCreeperHead") for n in facts["heads"])]
            out.append(("a charged creeper's blast, a zombie, a skeleton and a creeper", facts))
            # ---- a kill that gave nothing does not use the head up, whichever of the two is hurt first
            out.append(("a charged creeper's blast, two husks and a zombie", blast([("zombie", ""), ("husk", ""), ("husk", "")])))
            out.append(("a creeper's blast and a zombie", blast([("zombie", "")], creeper="")))
            # ---- a zombie that B kills beside a charged creeper which does not go off
            begin("survival")
            known = len(a.added)
            lock.console(f'summon minecraft:creeper {gx + 0.5!r} {gy} {gz + 2.5!r} {{Tags:["mp"],PersistenceRequired:1b{NOAI}{CHARGED}}}')
            eid, tag = summon_even("zombie", gx + 1.5, float(gy), gz + 0.5, NOAI + ",Health:0.1f")
            b.c.send("attack", mc.varint(eid))
            b.c.send("punch", b"")
            lock.sync()
            lock.run(30)
            a.absorb()
            out.append(("a zombie killed by B beside a charged creeper", {"heads": heads(known), "dead": eid not in a.mobs}))

        def polar_bears() -> None:
            """A polar bear: it lets B be - unless B comes near a cub of its kind -, a grown one that B hurt fights back,
            standing up and growling before its blow, and a cub that B hurt runs and calls the grown ones. What a draw
            decides - which tick a target goal first looks in, where a panic runs to - is asked as whether, or by when."""
            uuid_b = "[I; %d, %d, %d, %d]" % ints
            standing = mc.POLAR_BEAR_DATA["kStanding"]
            warning = mc.SOUND["kEntityPolarBearWarning"]

            def anger(tag: str) -> dict:
                end = of_tag(tag, "anger_end_time")
                return {"angry at B": of_tag(tag, "angry_at") == uuid_b,
                        "angry until": end if end in (None, "0L", "-1L") else "later"}

            def fights(eid: int) -> list:
                """Its target and attack goals that run (not the idle ones: they begin on a draw)."""
                return [name for name in running(eid) if "Target" in name or "Attack" in name]

            def attacks(eid: int, ticks: int) -> int | None:
                """The tick, within `ticks`, its attack is first seen to run. (MeleeAttackGoal.canUse asks once in twenty
                game ticks, whether or not it has a target: it begins within twenty-one ticks of its having one.)"""
                for tick in range(1, ticks + 1):
                    lock.run(1)
                    a.absorb()
                    if "PolarBearMeleeAttackGoal" in running(eid):
                        return tick
                return None

            def after_b(eid: int, tag: str, ticks: int = 400) -> dict:
                """Whether it comes to be after B - waited for, with a bound no draw meets (a target goal of
                PolarBearAttackPlayersGoal's draws one look in ten, and looks on every second tick) -, whether its
                attack begins within twenty-one ticks of that, and which of its goals run five ticks later. (Which
                tick it is after B in is the draw's, and so is the tick its attack begins in: neither is asked.)"""
                for _ in range(ticks):
                    lock.run(1)
                    if of_tag(tag, "angry_at") == uuid_b:
                        begins = attacks(eid, 21)
                        lock.run(5)
                        a.absorb()
                        return {"after B": True, "attacks": begins is not None, "running": fights(eid)}
                a.absorb()
                return {"after B": False, "running": fights(eid)}

            # ---- with nobody about: its goals as registerGoals adds them, and its tag
            begin("creative")
            eid, tag = summon_even("polar_bear", sx + 0.5, float(sy), sz + 0.5, STILL)
            lock.run(4)
            a.absorb()
            out.append(("a polar bear", {"goals": goals(eid), "standing": flag(eid, mc.POLAR_BEAR_DATA, "kStanding"),
                                         "tag": {key: of_tag(tag, key) for key in ("Age", "anger_end_time", "angry_at")}}))
            # ---- made with nothing said: grown (finalizeSpawn's group is its own, of which it is the first), and angry
            # until -1 (SummonCommand.createEntity loads a tag of its id alone)
            lock.console("kill @e[type=polar_bear]")
            lock.sync()
            known = len(a.added)
            lock.console(f"summon minecraft:polar_bear {sx + 0.5!r} {sy} {sz + 0.5!r}")
            lock.sync()
            lock.run(4)
            a.absorb()
            selector = "@e[type=polar_bear,limit=1]"
            made = new_of("kPolarBear", known)
            out.append(("a polar bear made by a command", {
                "made": len(made), "baby": made and a.data.get(made[0], {}).get(mc.AGEABLE_DATA["kBaby"]),
                "angry until": query(selector, "anger_end_time"),
                "its hit": answer(f"attribute {selector} minecraft:attack_damage base get", "commands.attribute.base_value.get.success"),
                "its follow range": answer(f"attribute {selector} minecraft:follow_range base get",
                                           "commands.attribute.base_value.get.success")}))
            # ---- ...one of an egg, angry until 0 (TypedEntityData.loadInto), and the egg on it: a cub
            # (SpawnEggItem.spawnOffspringFromSpawnEgg: its getBreedOffspring)
            lock.console("kill @e[type=polar_bear]")
            lock.sync()
            known = len(a.added)
            b.give(36, "kPolarBearSpawnEgg")
            b.select(0)
            lock.sync()
            b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*w((GOAL[0] + 1, -1, GOAL[2]))) + mc.varint(1) +
                     struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" + mc.varint(1))
            lock.sync()
            lock.run(2)
            a.absorb()
            hatched = new_of("kPolarBear", known)
            facts = {"made": len(hatched), "angry until": query(selector, "anger_end_time")}
            if hatched:
                b.c.send("interact", mc.interact(hatched[0]))
                lock.sync()
                lock.run(2)
                a.absorb()
                young = [eid for eid in new_of("kPolarBear", known) if eid != hatched[0]]
                facts["a cub of the egg on it"] = len(young)
                facts["it is small"] = young and a.data.get(young[0], {}).get(mc.AGEABLE_DATA["kBaby"])
            b.give(36, None)
            out.append(("a polar bear of an egg", facts))
            lock.console("kill @e[type=polar_bear]")
            # ---- a survivor nine blocks off: a grown one lets B be
            begin("survival")
            eid, tag = summon_even("polar_bear", sx + 0.5, float(sy), sz + 0.5, STILL)
            facts = after_b(eid, tag)
            out.append(("a polar bear and a player in sight", {**facts, **anger(tag)}))
            # ---- ...with a cub beside it: it is after B (PolarBearAttackPlayersGoal - B within half its follow range)
            begin("survival")
            lock.console(f"effect give {name_b} minecraft:resistance 1000 4 true")
            eid, tag = summon_even("polar_bear", sx + 0.5, float(sy), sz + 0.5, STILL)
            cub, cub_tag = summon_even("polar_bear", sx + 0.5, float(sy), sz - 3.5, STILL + ",Age:-24000")
            facts = after_b(eid, tag)
            facts["the cub"] = of_tag(cub_tag, "angry_at")
            out.append(("a polar bear with a cub, and a player near", facts))
            # ---- ...with B fifteen blocks off: out of half its follow range, it lets B be
            begin("survival", at=(15, 0, 8))
            eid, tag = summon_even("polar_bear", w((0, 0, 8))[0] + 0.5, float(sy), sz + 0.5, STILL)
            summon_even("polar_bear", w((0, 0, 8))[0] + 0.5, float(sy), sz - 3.5, STILL + ",Age:-24000")
            out.append(("a polar bear with a cub, and a player fifteen blocks off", after_b(eid, tag)))
            # ---- ...with the cub ten blocks from it: out of the box it looks in (8, 4, 8 wider than it), it lets B be
            begin("survival")
            eid, tag = summon_even("polar_bear", sx + 0.5, float(sy), sz + 0.5, STILL)
            summon_even("polar_bear", sx + 0.5, float(sy), w((0, 0, 0))[2] + 0.5 - 2, STILL + ",Age:-24000")
            out.append(("a polar bear with a cub ten blocks off", after_b(eid, tag)))
            # ---- one that B hurt: it comes - tick by tick -, stands up and is heard to warn in the ten ticks before its
            # blow, and hits B: six, with no swing of its arm
            begin("survival")
            eid, tag = summon_even("polar_bear", sx + 0.5, float(sy), sz + 0.5, HURT)
            states, stood, warned, hit, swung = [], [], [], [], []
            b.absorb()
            had, heard, was, swings = b.health, len(a.sounds), None, len(a.swings)
            touches = None
            for tick in range(1, 131):
                lock.run(1)
                st = asked(tag)
                # (Its path until it touches B - its box and B's, 0.7 and 0.3 to a side: from then on B and it push each
                # other, and a player's own body travels with every loop of a game that stands still - nothing is the same twice.)
                if st and touches is None and abs(st["pos"][0] - (gx + 0.5)) < 1.0 and abs(st["pos"][2] - (gz + 0.5)) < 1.0:
                    touches = tick
                if touches is None:
                    states.append(st and (tuple(st["pos"]), tuple(st["vel"]), st["rot"][0], st["ground"]))
                a.absorb()
                b.absorb()
                now = flag(eid, mc.POLAR_BEAR_DATA, "kStanding")
                if now != was:
                    stood.append((tick, now))
                    was = now
                if warning in a.sounds[heard:]:
                    warned.append(tick)
                heard = len(a.sounds)
                if b.health is not None and had is not None and b.health < had:
                    hit = [tick, had - b.health]
                    break
                had = b.health
            facts = {f"tick {i + 1}": st for i, st in enumerate(states)}
            facts.update({"touches B": touches, "stands": stood, "warns": warned, "B is hit": hit, **anger(tag), "running": fights(eid),
                          "swings": (eid, 0) in a.swings[swings:]})
            # (...and the tick behind its blow: down on all fours)
            lock.run(1)
            a.absorb()
            facts["standing behind the blow"] = flag(eid, mc.POLAR_BEAR_DATA, "kStanding")
            out.append(("a polar bear that was hurt", facts))
            # ---- ...and B has everything: it lets B be, and is down on all fours
            lock.console(f"gamemode creative {name_b}")
            lock.run(6)
            a.absorb()
            out.append(("a polar bear's target has everything", {"running": fights(eid), **anger(tag),
                                                      "standing": flag(eid, mc.POLAR_BEAR_DATA, "kStanding")}))
            # ---- B hits a grown one: it is after B, and does not run (a grown one's panic is of #panic_environmental_causes alone)
            begin("survival", at=(4, 0, 4))
            lock.console(f"effect give {name_b} minecraft:resistance 1000 4 true")
            (x1, y1, z1) = w((4, 0, 6))
            hit_one, hit_tag = summon_even("polar_bear", x1 + 0.5, float(y1), z1 + 0.5, STILL)
            near, near_tag = summon_even("polar_bear", x1 + 5.5, float(y1), z1 + 0.5, STILL)
            lock.run(2)
            b.c.send("attack", mc.varint(hit_one))
            b.c.send("punch", b"")
            lock.sync()
            lock.run(10)
            a.absorb()
            out.append(("B hits a grown polar bear", {"it": of_tag(hit_tag, "angry_at") == uuid_b,
                                                      "panics": started(hit_one, "PanicGoal"),
                                                      "the one beside it": of_tag(near_tag, "angry_at")}))
            # ---- B hits a cub: it runs, it is after nobody, and a grown one nine blocks from it is after B - one eleven
            # blocks from B, out of half its follow range: only the cub's call can be why -, not a cub beside it, nor a
            # grown one twelve blocks above (out of the box it calls within: ten up and down)
            begin("survival", at=(4, 0, 4))
            lock.console(f"effect give {name_b} minecraft:resistance 1000 4 true")
            lock.console(f"setblock {at((4, 11, 6))} minecraft:stone")
            hit_one, hit_tag = summon_even("polar_bear", x1 + 0.5, float(y1), z1 + 0.5, ",Age:-24000")
            near, near_tag = summon_even("polar_bear", x1 + 0.5, float(y1), z1 + 9.5, STILL)
            small, small_tag = summon_even("polar_bear", x1 + 0.5, float(y1), z1 + 5.5, STILL + ",Age:-24000")
            far, far_tag = summon_even("polar_bear", x1 + 0.5, float(y1 + 12), z1 + 0.5, STILL)
            lock.run(2)
            b.c.send("attack", mc.varint(hit_one))
            b.c.send("punch", b"")
            lock.sync()
            lock.run(10)
            a.absorb()
            out.append(("B hits a cub", {"it panics": started(hit_one, "PanicGoal"), "it": of_tag(hit_tag, "angry_at"),
                                         "the grown one it calls": of_tag(near_tag, "angry_at") == uuid_b,
                                         "the cub beside it": of_tag(small_tag, "angry_at"),
                                         "the one above": of_tag(far_tag, "angry_at")}))
            lock.console(f"setblock {at((4, 11, 6))} minecraft:air")
            # ---- a fox near a grown one: it is after the fox; near a cub, the cub is not
            begin("creative", at=(15, 0, 15))
            eid, tag = summon_even("polar_bear", sx + 0.5, float(sy), sz + 0.5, STILL)
            summon_even("fox", gx + 0.5, float(gy), gz + 0.5, ",NoAI:1b")
            # (A target goal is not shown to run - the goal selector alone is -: its attack is, which begins within
            # twenty-one ticks of its having a target; one look in five of every second tick finds the fox.)
            out.append(("a polar bear and a fox", {"after it": attacks(eid, 400) is not None}))
            begin("creative", at=(15, 0, 15))
            eid, tag = summon_even("polar_bear", sx + 0.5, float(sy), sz + 0.5, STILL + ",Age:-24000")
            summon_even("fox", gx + 0.5, float(gy), gz + 0.5, ",NoAI:1b")
            out.append(("a cub and a fox", {"after it": attacks(eid, 400) is not None}))
            # ---- anger that runs out: forty ticks of it from its tag ("AngerTime"), at somebody who is not here
            begin("creative")
            eid, tag = summon_even("polar_bear", sx + 0.5, float(sy), sz + 0.5, STILL + ",AngerTime:40,angry_at:[I;1,2,3,4]")
            lock.run(2)
            facts = {"angry": anger(tag), "at": of_tag(tag, "angry_at")}
            ends = None
            for tick in range(3, 60):
                lock.run(1)
                if of_tag(tag, "anger_end_time") == "-1L":
                    ends = tick
                    break
            facts.update({"ends in tick": ends, "then": anger(tag), "at then": of_tag(tag, "angry_at")})
            out.append(("a polar bear whose anger runs out", facts))
            # ---- ...and NoAI: it thinks nothing, and its anger runs out all the same (PolarBear.tick)
            begin("creative")
            eid, tag = summon_even("polar_bear", sx + 0.5, float(sy), sz + 0.5, ",NoAI:1b,AngerTime:20,angry_at:[I;1,2,3,4]")
            lock.run(40)
            out.append(("a polar bear that does not think, angry", {"angry until": of_tag(tag, "anger_end_time"),
                                                                     "at": of_tag(tag, "angry_at")}))
        def dressed() -> None:
            """What a monster is made holding and wearing where nothing is said (finalizeSpawn: Mob's armour and its
            enchantments, a zombie's weapon, a skeleton's bow, a wither skeleton's sword, a zombified piglin's gold), what
            a tag gives and keeps of it, what armour takes off a blow and what is left of it when it dies. What is drawn
            is asked over many made at once in a game that stands still, as "within" a bound of its chance (each step
            says it): four standard deviations either side of the binomial's mean, at the least and the most the chance
            can be. On hard at the time set here (1554000: the world sixty-four days old - the whole of the global part
            of DifficultyInstance - and a full moon) the special multiplier is 0.875 on this server, and on a vanilla one
            0.875 and more, up to 1, by how long its chunk has been inhabited, which this server does not count."""
            HEAD, CHEST, LEGS, FEET = (mc.EQUIPMENT_SLOT[k] for k in ("kHead", "kChest", "kLegs", "kFeet"))
            MAIN = mc.EQUIPMENT_SLOT["kMainhand"]
            TIERS = ("Leather", "Copper", "Golden", "Chainmail", "Iron", "Diamond")
            PIECE = {HEAD: "Helmet", CHEST: "Chestplate", LEGS: "Leggings", FEET: "Boots"}
            ARMOUR = {mc.ITEM[f"k{t}{p}"]: (slot, tier) for tier, t in enumerate(TIERS) for slot, p in PIECE.items()}
            ORDER = (HEAD, CHEST, LEGS, FEET)      # Mob.EQUIPMENT_POPULATION_ORDER
            SPECIAL = (0.875, 1.0)
            HALLOWEEN = {mc.ITEM["kCarvedPumpkin"], mc.ITEM["kJackOLantern"]}

            def within(count: int, n: int, lo: float, hi: float) -> bool:
                low = n * lo - 4 * math.sqrt(n * lo * (1 - lo))
                high = n * hi + 4 * math.sqrt(n * hi * (1 - hi))
                return low <= count <= high

            def made(mob: str, n: int, difficulty: str) -> list:
                """n of `mob` summoned with nothing said, a hundred at a time (three or so to a block of the plot): what
                each is shown holding and wearing."""
                lock.console(f"difficulty {difficulty}")
                got = []
                for batch in range(0, n, 100):
                    begin("creative", time=1554000)
                    known = len(a.added)
                    for i in range(min(100, n - batch)):
                        lock.console(f"summon minecraft:{mob} {sx + 0.5 + i % 6!r} {sy} {sz + 0.5 + i // 6 % 6!r}")
                    lock.sync()
                    lock.run(2)
                    a.absorb()
                    eids = new_of("k" + "".join(part.capitalize() for part in mob.split("_")), known)
                    got += [dict(a.worn.get(e, {})) for e in eids]
                    away()
                return got

            def armour(worn: dict) -> list:
                return [(slot, ARMOUR[stack[0]][1]) for slot, stack in sorted(worn.items()) if stack[0] in ARMOUR]

            def from_the_head(worn: dict) -> bool:
                """Of one tier, in the slots it was put on in, from the head down with none skipped (each after the head
                may stop the rest), and in no other slot - or none at all."""
                pieces = armour(worn)
                slots = {slot for slot, _ in pieces}
                return (len({tier for _, tier in pieces}) <= 1 and all(ARMOUR[s[0]][0] == slot for slot, s in worn.items()
                                                                       if s[0] in ARMOUR)
                        and slots == set(ORDER[:len(slots)]))

            def enchanted(stack) -> bool:
                return bool(stack and (stack[2].get("kEnchantments") or {}))

            def held(worn: list) -> list:
                return sorted({ITEM_NAME.get(w[MAIN][0], w[MAIN][0]) for w in worn if MAIN in w}, key=str)

            # ---- on easy the special multiplier is nought: nothing worn, nothing enchanted; a zombie's weapon is not of
            # the multiplier - "random.nextFloat() < (hard ? 0.05f : 0.01f)": one in a hundred (of 200: 0 to 8)
            zombies = made("zombie", 200, "easy")
            out.append(("zombies made on easy", {
                "made": len(zombies), "armour": sum(bool(armour(w)) for w in zombies),
                "weapons within": within(sum(MAIN in w for w in zombies), len(zombies), 0.01, 0.01),
                "weapons": [name for name in held(zombies) if name not in ("kIronSword", "kIronSpear", "kIronShovel")],
                "enchanted": sum(enchanted(stack) for w in zombies for stack in w.values())}))
            skeletons = made("skeleton", 50, "easy")
            out.append(("skeletons made on easy", {
                "made": len(skeletons), "a bow each": all(w.get(MAIN, (0,))[0] == mc.ITEM["kBow"] for w in skeletons),
                "armour": sum(bool(armour(w)) for w in skeletons),
                "enchanted": sum(enchanted(stack) for w in skeletons for stack in w.values())}))
            # ---- on hard: armour by "random.nextFloat() < 0.15f * special" - 0.13125 to 0.15 -, each from the head down
            # and of one tier; a weapon one in twenty (of 1200: 30 to 90); a piece enchanted by "nextFloat() < 0.5f *
            # special" - none in so many, never; a pumpkin only on the 31st of October. What is drawn of the armour is
            # counted over the zombies and the skeletons together (Mob's, the same in both), so many that the bounds
            # bite: of 1500, about 200 dressed.
            zombies = made("zombie", 1200, "hard")
            out.append(("zombies made on hard", {
                "made": len(zombies),
                "wearing within": within(sum(bool(armour(w)) for w in zombies), len(zombies), 0.15 * SPECIAL[0],
                                         0.15 * SPECIAL[1]),
                "from the head down, of one tier": all(from_the_head(w) for w in zombies),
                "weapons within": within(sum(MAIN in w for w in zombies), len(zombies), 0.05, 0.05),
                "weapons": [name for name in held(zombies) if name not in ("kIronSword", "kIronSpear", "kIronShovel")],
                "an enchanted piece seen": any(enchanted(w[s]) for w in zombies for s in ORDER if s in w),
                "pumpkins": sum(w.get(HEAD, (0,))[0] in HALLOWEEN for w in zombies)}))
            # ---- a skeleton: Mob's armour too, and always a bow - enchanted by "nextFloat() < 0.25f * special" (0.21875
            # and more: none of 300 never)
            skeletons = made("skeleton", 300, "hard")
            out.append(("skeletons made on hard", {
                "made": len(skeletons), "a bow each": all(w.get(MAIN, (0,))[0] == mc.ITEM["kBow"] for w in skeletons),
                "wearing within": within(sum(bool(armour(w)) for w in skeletons), len(skeletons), 0.15 * SPECIAL[0],
                                         0.15 * SPECIAL[1]),
                "from the head down, of one tier": all(from_the_head(w) for w in skeletons),
                "an enchanted bow seen": any(enchanted(w.get(MAIN)) for w in skeletons)}))
            # ---- of the dressed of both: a full set where none of the three "nextFloat() < 0.1f" after the head stopped
            # it - 0.9 ** 3 = 0.729 of them (a port without the stop would dress them all: past the bound from 44
            # dressed on). The tier: "random.nextInt(3)" and one more for each of three "random.nextFloat() < 0.1087f";
            # with B of 0, 1, 2, 3 bumps at 0.70807, 0.25907, 0.03159, 0.00128, a tier is leather 0.23602, copper
            # 0.32238, gold 0.33291, chainmail 0.09732, iron 0.01096 and diamond 0.00043 - of which chainmail and above
            # is 0.10871: a port without the bumps has none (out of the bound from 132 dressed on), one of
            # nextInt(6) half (from 11 on).
            dressed = [w for w in zombies + skeletons if armour(w)]
            tiers = [armour(w)[0][1] for w in dressed]
            p_tier = (0.23602, 0.32238, 0.33291)
            out.append(("what the dressed wear, on hard", {
                "full sets within": within(sum(len(armour(w)) == 4 for w in dressed), len(dressed), 0.729, 0.729),
                **{f"{TIERS[t].lower()} within": within(tiers.count(t), len(tiers), p_tier[t], p_tier[t]) for t in range(3)},
                "chainmail or better within": within(sum(t >= 3 for t in tiers), len(tiers), 0.10871, 0.10871),
                "132 dressed or more": len(dressed) >= 132}))
            # ---- a wither skeleton: a stone sword and nothing of Mob's, and nothing enchanted (its
            # populateDefaultEquipmentEnchantments is nothing)
            withers = made("wither_skeleton", 20, "hard")
            out.append(("wither skeletons made on hard", {
                "made": len(withers), "held": held(withers), "worn": sum(len(w) - (MAIN in w) for w in withers),
                "enchanted": sum(enchanted(stack) for w in withers for stack in w.values())}))
            # ---- a zombified piglin: gold in its hand, none of Mob's armour, its weapon enchanted as a zombie's is
            # ("nextFloat() < 0.25f * special": of 40, none would be one run in twenty thousand)
            piglins = made("zombified_piglin", 40, "hard")
            out.append(("zombified piglins made on hard", {
                "made": len(piglins), "all hold one": all(MAIN in w for w in piglins),
                "held": [name for name in held(piglins) if name not in ("kGoldenSword", "kGoldenSpear")],
                "worn": sum(len(w) - (MAIN in w) for w in piglins),
                "an enchanted one seen": any(enchanted(w.get(MAIN)) for w in piglins)}))
            lock.console("difficulty normal")

            # ---- what a tag says it wears is shown and kept as given, and its drop chances as their codec has them:
            # a chance below nought is passed over, one of 0.085 is the default's and not written
            begin("creative")
            eid, tag = summon_even("zombie", sx + 0.5, float(sy), sz + 0.5, STILL + (
                ',equipment:{head:{id:"minecraft:iron_helmet"},mainhand:{id:"minecraft:iron_sword"}},'
                'drop_chances:{head:0.0f,mainhand:2.0f,feet:-1.0f,legs:0.085f,chest:0.5d}'))
            lock.run(2)
            a.absorb()
            out.append(("a zombie of a tag", {
                "shown": {slot: ITEM_NAME.get(stack[0]) for slot, stack in sorted(a.worn.get(eid, {}).items())},
                "equipment": {key: of_tag(tag, f"equipment.{key}.id") for key in ("head", "mainhand", "feet")},
                "drop_chances": {key: of_tag(tag, f"drop_chances.{key}") for key in ("head", "mainhand", "feet", "legs", "chest")}}))
            # ---- a blow of ten of a kind that armour keeps off (mob_attack), on a zombie in diamond: its armour (two
            # of its own and twenty) and toughness, its health after - no draw
            begin("creative")
            diamond = ",".join(f'{key}:{{id:"minecraft:diamond_{piece}"}}' for key, piece in
                               (("head", "helmet"), ("chest", "chestplate"), ("legs", "leggings"), ("feet", "boots")))
            eid, tag = summon_even("zombie", sx + 0.5, float(sy), sz + 0.5, STILL + ",equipment:{" + diamond + "}")
            lock.run(2)
            selector = f"@e[tag={tag},limit=1]"
            facts = {"armor": answer(f"attribute {selector} minecraft:armor get", "commands.attribute.value.get.success"),
                     "toughness": answer(f"attribute {selector} minecraft:armor_toughness get",
                                         "commands.attribute.value.get.success")}
            lock.console(f"damage {selector} 10 minecraft:mob_attack")
            lock.run(1)
            facts["health"] = of_tag(tag, "Health")
            out.append(("a zombie in diamond hit for ten", facts))
            # ---- what it leaves when it dies: killed by B, a chance of 1 drops - damaged, "maxDamage -
            # nextInt(1 + nextInt(max(maxDamage - 3, 1)))": by 4 at the least - and a chance of 0 does not; killed by
            # nobody, a chance of 1 drops nothing and one over 1 (preserved) drops whole
            begin("survival")

            def dies(more: str, by_b: bool) -> list:
                eid, tag = summon_even("zombie", sx + 0.5, float(sy), sz + 0.5, STILL + more)
                lock.run(1)
                a.absorb()
                known = len(a.added)
                lock.console(f"damage @e[tag={tag},limit=1] 100 minecraft:player_attack by {name_b}" if by_b
                             else f"kill @e[tag={tag},limit=1]")
                lock.run(3)
                a.absorb()
                left = []
                for e in new_of("kItem", known):
                    stack = a.data.get(e, {}).get(mc.ITEM_DATA["kItem"])
                    if stack and stack[0] in ARMOUR:
                        damage = stack[2].get("kDamage")
                        left.append((ITEM_NAME.get(stack[0]), "whole" if damage is None else
                                     "worn by 4 or more" if damage >= 4 else damage))
                lock.console("kill @e[type=item]")
                return sorted(left)
            pieces = ',equipment:{head:{id:"minecraft:diamond_helmet"},chest:{id:"minecraft:diamond_chestplate"}}'
            out.append(("what a zombie leaves of what it wears", {
                "killed by B, 1 and 0": dies(pieces + ",drop_chances:{head:1.0f,chest:0.0f}", True),
                "killed by nobody, 1": dies(pieces + ",drop_chances:{head:1.0f,chest:0.0f}", False),
                "killed by nobody, 2": dies(pieces + ",drop_chances:{head:2.0f,chest:0.0f}", False)}))
            begin("creative")

        lock.console("difficulty normal")
        lock.console("weather clear")
        lock.run(40)        # (a MeleeAttackGoal looks for the first time when the game is twenty ticks old)
        # (-k fight -k heads: what a charged creeper's blast takes off what it kills, alone)
        if {word for word in only if word not in PARTS} & {"heads"}:
            charged_heads()
            begin("creative", time=1000)
            lock.console("difficulty peaceful")
            return out
        # (-k fight -k piglin: a zombified piglin's steps alone; -k fight -k polar: a polar bear's)
        if {word for word in only if word not in PARTS} & {"piglin", "polar"}:
            if "piglin" in only:
                zombified_piglins()
            if "polar" in only:
                polar_bears()
            begin("creative", time=1000)
            lock.console("difficulty peaceful")
            return out
        # (-k fight -k worn: what a monster is made holding and wearing, alone)
        if {word for word in only if word not in PARTS} & {"worn"}:
            dressed()
            begin("creative", time=1000)
            lock.console("difficulty peaceful")
            return out
        # ================================================================ a zombie
        begin("creative")
        eid, tag = summon_even("zombie", sx + 0.5, float(sy), sz + 0.5)
        lock.run(4)
        a.absorb()
        out.append(("a zombie", {"goals": goals(eid), "attacks": "ZombieAttackGoal" in running(eid), "baby": flag(eid, ZOMBIE_DATA, "kBaby")}))
        # ---- one that B hurt: it comes - tick by tick - and hits when it is there, its arms up
        begin("survival")
        eid, tag = summon_even("zombie", sx + 0.5, float(sy), sz + 0.5, HURT)
        told = of_tag(tag, "ticks_since_last_hurt_by_mob")
        facts = walked(tag, 130, to_the_hit=True)
        facts["hurt, ticks ago"] = told
        a.absorb()
        path = a.values.get((eid, PATHS))
        facts["path"] = path and (path["reached"], tuple(path["target"]), len(path["nodes"]))
        facts["running"] = running(eid)
        out.append(("a zombie that was hurt", facts))
        # ---- ...and lets be who has become somebody it may not attack
        lock.console(f"gamemode creative {name_b}")
        lock.run(6)
        a.absorb()
        out.append(("its target has everything", {"attacks": "ZombieAttackGoal" in running(eid),
                                                  "arms": (flag(eid, MOB_DATA, "kMobFlags") or 0) & 4}))
        # ---- a baby: smaller, and half as fast again
        begin("survival")
        eid, tag = summon_even("zombie", sx + 0.5, float(sy), sz + 0.5, ",IsBaby:1b" + HURT)
        facts = walked(tag, 60, to_the_hit=True)
        a.absorb()
        facts["baby"] = flag(eid, ZOMBIE_DATA, "kBaby")
        out.append(("a baby zombie that was hurt", facts))
        # ---- B on a fence post, and a zombie beside the post that cannot walk: it cannot get to B, and hits it from
        # where it stands - again and again, when its attack looks again (every twenty ticks of the game). The two
        # never touch, and whether it would like to stroll in between changes nothing: the same on any two runs.
        begin("survival", at=(8, 0, 8))
        lock.console(f"setblock {at((8, 0, 8))} minecraft:oak_fence")
        fx, fy, fz = w((8, 0, 8))
        lock.console(f"tp {name_b} {fx + 0.5!r} {fy + 1.5!r} {fz + 0.5!r}")
        lock.sync()
        eid, tag = summon_even("zombie", fx - 0.5, float(fy), fz + 0.5, HURT + STILL)
        facts = walked(tag, 90)
        out.append(("a zombie and a player on a fence post", {key: facts.get(key) for key in ("B is hit", "B is thrown")}))
        # ---- it finds who it sees by itself (one look in five: within a hundred ticks), and nobody behind a wall
        begin("survival")
        eid, tag = summon_even("zombie", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(100)
        a.absorb()
        out.append(("a zombie and a player in sight", {"attacks": "ZombieAttackGoal" in running(eid)}))
        begin("survival")
        lock.console(f"fill {at((6, 0, -1))} {at((6, 3, SIZE))} minecraft:stone")
        eid, tag = summon_even("zombie", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(100)
        a.absorb()
        out.append(("a zombie and a player behind a wall", {"attacks": "ZombieAttackGoal" in running(eid)}))
        # ---- one that is hit calls the others: one that cannot see B comes to be after it too
        begin("survival", at=(4, 0, 4))
        lock.console(f"fill {at((6, 0, -1))} {at((6, 3, SIZE))} minecraft:stone")
        (x1, y1, z1), (x2, _, z2) = w((4, 0, 6)), w((9, 0, 6))
        near, _ = summon_even("zombie", x1 + 0.5, float(y1), z1 + 0.5, STILL)
        far, far_tag = summon_even("zombie", x2 + 0.5, float(y1), z2 + 0.5, STILL)
        lock.run(2)
        b.c.send("attack", mc.varint(near))
        b.c.send("punch", b"")
        lock.sync()
        lock.run(30)
        a.absorb()
        out.append(("a zombie is hit, and another hears of it", {"the one hit": "ZombieAttackGoal" in running(near),
                                                                "the other": "ZombieAttackGoal" in running(far)}))
        # ---- the sun: by day it burns - bareheaded; by night it does not
        begin("creative", time=6000)
        eid, tag = summon_even("zombie", sx + 0.5, float(sy), sz + 0.5, STILL)
        hat, hat_tag = summon_even("zombie", sx + 3.5, float(sy), sz + 0.5, STILL + ',equipment:{head:{id:"minecraft:leather_helmet"}}')
        burnt = False
        for _ in range(40):
            lock.run(10)
            if (of_tag(tag, "Fire") or "-1s") not in ("-1s", "0s"):
                burnt = True
                break
        lock.run(200)
        worn = of_tag(hat_tag, "equipment.head.components")
        out.append(("two zombies under the sun", {"the bare one burns": burnt, "the other": of_tag(hat_tag, "Fire"),
                                                  "its helmet wears": worn is not None and "damage" in worn}))
        begin("creative")
        eid, tag = summon_even("zombie", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(200)
        out.append(("a zombie by night", {"fire": of_tag(tag, "Fire")}))

        # ================================================================ a husk
        begin("creative")
        eid, tag = summon_even("husk", sx + 0.5, float(sy), sz + 0.5)
        lock.run(4)
        a.absorb()
        out.append(("a husk", {"goals": goals(eid), "attacks": "ZombieAttackGoal" in running(eid)}))
        # ---- one that B hurt comes and hits - and with nothing in its hand it makes B hungry, for seven seconds a
        # whole step of how hard the place is (on normal, in a world this young: one)
        begin("survival")
        eid, tag = summon_even("husk", sx + 0.5, float(sy), sz + 0.5, HURT)
        b.absorb()
        del b.effects[:]
        facts = walked(tag, 130, to_the_hit=True)
        b.absorb()
        facts["B is made"] = [(effect, amplifier, duration) for _, effect, amplifier, duration in b.effects
                              if effect == mc.EFFECT["kHunger"]]
        out.append(("a husk that was hurt", facts))
        # ---- the sun does not burn it
        begin("creative", time=6000)
        eid, tag = summon_even("husk", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(200)
        out.append(("a husk under the sun", {"fire": of_tag(tag, "Fire")}))
        # ---- under water: six hundred ticks with its eyes in it, three hundred of shaking, and it is a zombie where
        # it stood - a young one of a young one, with its tags; one that does not think counts nothing
        begin("creative")
        lock.console(f"fill {at((4, -3, 4))} {at((10, -1, 10))} minecraft:water")
        px, py, pz = w((5, -3, 5))
        eid, tag = summon_even("husk", px + 0.5, float(py), pz + 0.5, STILL)
        young, young_tag = summon_even("husk", px + 4.5, float(py), pz + 0.5, STILL + ",IsBaby:1b")
        idle, idle_tag = summon_even("husk", px + 0.5, float(py), pz + 4.5, ",NoAI:1b")
        known = len(a.added)
        del a.level_events[:]
        shook, became, ticks = {}, {}, 0

        def watch(until: int) -> None:
            nonlocal ticks
            while ticks < until:
                lock.run(1)
                ticks += 1
                a.absorb()
                for who in (eid, young):
                    if who not in shook and a.data.get(who, {}).get(ZOMBIE_DATA["kDrownedConversion"]):
                        shook[who] = ticks
                    # (Gone, or another by the same id: this server hands the next one made the id of what went.)
                    if who not in became and a.mobs.get(who, (None,))[0] != TYPE["kHusk"]:
                        became[who] = ticks

        lock.run(590)
        ticks = 590
        facts = {"counted": of_tag(tag, "InWaterTime"), "the young one counted": of_tag(young_tag, "InWaterTime"),
                 "the idle one counted": of_tag(idle_tag, "InWaterTime")}
        watch(610)
        facts["left to convert"] = of_tag(tag, "DrownedConversionTime")
        lock.run(285)
        ticks += 285
        watch(930)
        zombies = new_of("kZombie", known)
        facts.update({"shakes from": [shook.get(eid), shook.get(young)], "is a zombie from": [became.get(eid), became.get(young)],
                      "zombies": sorted(a.mobs[z][1] for z in zombies), "young": of_tag(young_tag, "IsBaby"),
                      "health": of_tag(tag, "Health"), "heard": [(kind, pos) for kind, pos, _ in a.level_events],
                      "the idle one": idle in a.mobs, "it counted": of_tag(idle_tag, "InWaterTime")})
        out.append(("husks under water", facts))

        # ================================================================ a creeper
        begin("creative")
        eid, tag = summon_even("creeper", sx + 0.5, float(sy), sz + 0.5)
        lock.run(4)
        a.absorb()
        out.append(("a creeper", {"goals": goals(eid), "swelling": flag(eid, CREEPER_DATA, "kSwellDir")}))
        # ---- one that B hurt: it comes, stands within three blocks, swells for thirty ticks and is gone
        begin("survival")
        lock.console(f"effect give {name_b} minecraft:resistance 100 3 true")
        eid, tag = summon_even("creeper", sx + 0.5, float(sy), sz + 0.5, HURT)
        facts = walked(tag, 50)
        gone, told = None, len(b.thrown)
        for tick in range(51, 160):
            lock.run(1)
            a.absorb()
            if eid not in a.mobs:
                gone = tick
                break
        facts["swelled"] = started(eid, "SwellGoal")
        facts["gone after"] = gone
        facts["health"] = query(name_b, "Health")
        b.absorb()
        facts["B is thrown"] = first_throw(b, b.entity_id, told)
        out.append(("a creeper that was hurt", facts))
        # ---- B goes away while it swells: its fuse burns back
        begin("survival", at=(4, 0, 8))
        eid, tag = summon_even("creeper", sx + 0.5, float(sy), sz + 0.5, HURT + STILL)
        lock.run(15)
        a.absorb()
        facts = {"swells": flag(eid, CREEPER_DATA, "kSwellDir")}
        lock.console(f"tp {name_b} {gx + 3.5!r} {gy} {gz + 0.5!r}")
        lock.sync()
        lock.run(60)
        a.absorb()
        facts.update({"then": flag(eid, CREEPER_DATA, "kSwellDir"), "still there": eid in a.mobs})
        out.append(("a creeper whose target leaves", facts))
        # ---- lit by a hand: thirty ticks, whoever is about
        begin("creative", at=(4, 0, 8))
        eid, tag = summon_even("creeper", sx + 0.5, float(sy), sz + 0.5, STILL)
        use_on(eid, "kFlintAndSteel")
        gone = None
        for tick in range(1, 60):
            lock.run(1)
            a.absorb()
            if eid not in a.mobs:
                gone = tick
                break
        out.append(("a creeper and a flint and steel", {"gone after": gone}))
        # ---- a charged one: twice the blast
        begin("survival", at=(8, 0, 8))
        lock.console(f"effect give {name_b} minecraft:resistance 100 3 true")
        eid, tag = summon_even("creeper", sx + 0.5, float(sy), sz + 0.5, STILL + ",powered:1b,ignited:1b,Fuse:10s")
        a.absorb()
        b.absorb()
        told = len(b.thrown)
        facts = {"charged": flag(eid, CREEPER_DATA, "kIsPowered"), "lit": flag(eid, CREEPER_DATA, "kIsIgnited")}
        lock.run(20)
        a.absorb()
        facts.update({"gone": eid not in a.mobs, "health": query(name_b, "Health")})
        b.absorb()
        facts["B is thrown"] = first_throw(b, b.entity_id, told)
        out.append(("a charged creeper", facts))
        charged_heads()
        # ---- it keeps away from a cat
        begin("creative")
        cx, cy, cz = w((7, 0, 8))
        eid, tag = summon_even("creeper", cx + 0.5, float(cy), cz + 0.5)
        lock.console(f'summon minecraft:cat {cx + 3.5!r} {cy} {cz + 0.5!r} {{Tags:["mp"],NoAI:1b,PersistenceRequired:1b}}')
        lock.run(40)
        a.absorb()
        state = asked(tag)
        out.append(("a creeper and a cat", {"runs": started(eid, "AvoidEntityGoal"),
                                            "away": bool(state and math.hypot(state["pos"][0] - cx - 3.5, state["pos"][2] - cz - 0.5) > 4.5)}))

        # ================================================================ a spider
        begin("creative")
        eid, tag = summon_even("spider", sx + 0.5, float(sy), sz + 0.5)
        lock.run(4)
        a.absorb()
        out.append(("a spider", {"goals": goals(eid)}))
        # ---- by day it is after nobody it was not after already
        begin("survival", time=6000)
        eid, tag = summon_even("spider", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(100)
        a.absorb()
        out.append(("a spider by day", {"attacks": "SpiderAttackGoal" in running(eid), "fire": of_tag(tag, "Fire")}))
        # ---- one that B hurt comes: tick by tick, for as long as it is too far to leap
        begin("survival", at=(13, 0, 8))
        eid, tag = summon_even("spider", sx + 0.5, float(sy), sz + 0.5, HURT)
        facts = walked(tag, 30)
        a.absorb()
        facts["running"] = running(eid)
        out.append(("a spider that was hurt", facts))
        # ---- a wall in its way: it goes up it
        begin("survival", at=(14, 0, 8))
        lock.console(f"fill {at((7, 0, -1))} {at((7, 2, SIZE))} minecraft:stone")
        eid, tag = summon_even("spider", sx + 0.5, float(sy), sz + 0.5, HURT)
        # (Tick by tick for as long as it follows its path - which ends a block before the wall. From there it goes
        # straight for its target, and whether its attack asks for a path again in those ticks is a draw: what is
        # compared of the rest is the climb, from the tick it leaves the ground to the top, by its height.)
        facts = walked(tag, 14)
        rises, top, topped = {}, w((0, 3, 0))[1], False
        for _ in range(200):
            lock.run(1)
            state = asked(tag)
            if state is None:
                break
            if not state["ground"] and state["vel"][1] > 0.1:
                rises[state["vel"][1]] = rises.get(state["vel"][1], 0) + 1
            if state["pos"][1] >= top:
                topped = True
                break
        lock.run(60)
        a.absorb()
        state = asked(tag)
        # (How fast it goes up a wall: the speed most of its ticks off the ground had. One that asked for a path in
        # the tick it touched the wall comes down again, and goes up a tick later.)
        facts["it rises by"] = max(rises, key=rises.get) if rises else None
        facts["to the top"] = topped
        facts["at the wall"] = flag(eid, SPIDER_DATA, "kFlags") is not None
        facts["over it"] = bool(state and state["pos"][0] > w((8, 0, 0))[0])
        out.append(("a spider and a wall", facts))
        # ---- near enough, it leaps (one look in three)
        begin("survival")
        lock.console(f"effect give {name_b} minecraft:resistance 100 3 true")
        eid, tag = summon_even("spider", gx - 2.5, float(gy), gz + 0.5, HURT + STILL)
        lock.run(60)
        a.absorb()
        out.append(("a spider three blocks off", {"leapt": started(eid, "LeapAtTargetGoal")}))

        # ================================================================ a cave spider
        begin("creative")
        eid, tag = summon_even("cave_spider", sx + 0.5, float(sy), sz + 0.5)
        lock.run(4)
        a.absorb()
        out.append(("a cave spider", {"goals": goals(eid)}))
        # ---- one that B hurt comes, tick by tick while it is too far to leap; and its bite poisons - for seven seconds
        # on normal (when it gets there is a leap's draw)
        begin("survival", at=(13, 0, 8))
        eid, tag = summon_even("cave_spider", sx + 0.5, float(sy), sz + 0.5, HURT)
        b.absorb()
        del b.effects[:]
        facts = walked(tag, 30)
        poison = mc.EFFECT["kPoison"]
        for _ in range(200):
            if any(effect == poison for _, effect, _, _ in b.effects):
                break
            lock.run(1)
            b.absorb()
        facts["B is made"] = [(effect, amplifier, duration) for _, effect, amplifier, duration in b.effects if effect == poison]
        out.append(("a cave spider that was hurt", facts))
        # ---- a wall: a body of one cell finds another way to it than a spider's, and goes up it as fast
        begin("survival", at=(14, 0, 8))
        lock.console(f"fill {at((7, 0, -1))} {at((7, 2, SIZE))} minecraft:stone")
        eid, tag = summon_even("cave_spider", sx + 0.5, float(sy), sz + 0.5, HURT)
        facts = walked(tag, 10)
        rises, top, topped = {}, w((0, 3, 0))[1], False
        for _ in range(200):
            lock.run(1)
            state = asked(tag)
            if state is None:
                break
            if not state["ground"] and state["vel"][1] > 0.1:
                rises[state["vel"][1]] = rises.get(state["vel"][1], 0) + 1
            if state["pos"][1] >= top:
                topped = True
                break
        facts["it rises by"] = max(rises, key=rises.get) if rises else None
        facts["to the top"] = topped
        out.append(("a cave spider and a wall", facts))
        # ---- made with nothing said (no tag: finalizeSpawn): a spider has the bonus of its sight, a cave spider not
        begin("creative")
        lock.console(f"summon minecraft:spider {sx + 0.5!r} {sy} {sz + 0.5!r}")
        lock.console(f"summon minecraft:cave_spider {sx + 0.5!r} {sy} {sz + 4.5!r}")
        lock.sync()
        out.append(("a spider and a cave spider made by a command", {
            "the spider's bonus": "random_spawn_bonus" in (query("@e[type=spider,limit=1]", "attributes") or ""),
            "the cave spider's bonus": "random_spawn_bonus" in (query("@e[type=cave_spider,limit=1]", "attributes") or "")}))

        # ================================================================ a skeleton
        BOW = ',equipment:{mainhand:{id:"minecraft:bow"}}'
        begin("creative")
        eid, tag = summon_even("skeleton", sx + 0.5, float(sy), sz + 0.5, BOW)
        bare, bare_tag = summon_even("skeleton", sx + 0.5, float(sy), sz + 3.5)
        lock.run(4)
        a.absorb()
        out.append(("two skeletons", {"with a bow": goals(eid), "without": goals(bare)}))
        # ---- one with a bow that B hurt: it comes for twenty ticks, draws, and shoots
        begin("survival")
        lock.console(f"effect give {name_b} minecraft:resistance 100 3 true")
        eid, tag = summon_even("skeleton", sx + 0.5, float(sy), sz + 0.5, BOW + HURT)
        known = len(a.added)
        del a.sounds[:]
        facts = walked(tag, 19)
        shot = None
        drew = False
        for tick in range(20, 150):
            lock.run(1)
            a.absorb()
            drew = drew or bool((a.data.get(eid, {}).get(mc.DATA["kLivingEntityFlags"]) or 0) & 1)
            if shot is None and TYPE["kArrow"] in a.kinds[known:]:
                shot = tick
        facts.update({"draws": drew, "first arrow after": shot, "arrows": sum(1 for kind in a.kinds[known:] if kind == TYPE["kArrow"]),
                      "heard": sum(1 for sound in a.sounds if sound == mc.SOUND["kEntitySkeletonShoot"]),
                      "running": running(eid), "arms": (flag(eid, MOB_DATA, "kMobFlags") or 0) & 4})
        out.append(("a skeleton with a bow that was hurt", facts))
        # ---- one without: it comes and hits
        begin("survival")
        eid, tag = summon_even("skeleton", sx + 0.5, float(sy), sz + 0.5, HURT)
        facts = walked(tag, 100, to_the_hit=True)
        a.absorb()
        facts["running"] = running(eid)
        facts["arms"] = (flag(eid, MOB_DATA, "kMobFlags") or 0) & 4
        out.append(("a skeleton without a bow that was hurt", facts))
        # ---- the sun: alight, it runs for the shade there is. (Alight from the first: when the sun sets it on fire is drawn, and one that
        # has strolled into the shade before that has nothing to flee from.)
        begin("creative", time=6000)
        lock.console(f"fill {at((0, 3, 0))} {at((4, 3, 15))} minecraft:stone")
        eid, tag = summon_even("skeleton", gx - 2.5, float(gy), gz + 0.5, ",Fire:160s")
        lock.run(400)
        a.absorb()
        state = asked(tag)
        out.append(("a skeleton under the sun", {"fled": started(eid, "FleeSunGoal"),
                                                 "in the shade": state is None or state["pos"][0] < w((5, 0, 0))[0] + 0.5}))
        # ---- it keeps away from a wolf
        begin("creative")
        cx, cy, cz = w((7, 0, 8))
        eid, tag = summon_even("skeleton", cx + 0.5, float(cy), cz + 0.5)
        lock.console(f'summon minecraft:wolf {cx + 3.5!r} {cy} {cz + 0.5!r} {{Tags:["mp"],NoAI:1b,PersistenceRequired:1b}}')
        lock.run(40)
        a.absorb()
        out.append(("a skeleton and a wolf", {"runs": started(eid, "AvoidEntityGoal")}))

        def shooting(mob: str, more: str = "") -> dict:
            """One of the skeletons with a bow that B hurt, for a hundred and fifty ticks: the tick of its first arrow,
            how many it shot, and what the first was shown as - the colour of what it carries (Arrow.ID_EFFECT_COLOR),
            alight or not. (Whom an arrow hits is the spread's draw: not compared.)"""
            begin("survival")
            lock.console(f"effect give {name_b} minecraft:resistance 100 3 true")
            summon_even(mob, sx + 0.5, float(sy), sz + 0.5, BOW + HURT + more)
            known = len(a.added)
            first, arrows, shown, flying, burning = None, 0, {}, None, False
            for tick in range(1, 150):
                lock.run(1)
                a.absorb()
                new = [eid for eid, kind in zip(a.added[known:], a.kinds[known:]) if kind == TYPE["kArrow"]]
                known = len(a.added)
                # (What the first is shown as is read in the tick it is: this server gives the id of one that is gone to
                # the next one made, whose data is another's.)
                if new and first is None:
                    first, shown, flying = tick, dict(a.data.get(new[0], {})), new[0]
                # (Alight is shown from its first tick on - EntityTickList takes a new one from the next pass.)
                if first is not None and tick <= first + 3 and flying in a.mobs:
                    burning = burning or bool((a.data.get(flying, {}).get(mc.DATA["kSharedFlags"]) or 0) & 1)
                arrows += len(new)
            return {"first arrow after": first, "arrows": arrows, "colour": shown.get(mc.ARROW_DATA["kIdEffectColor"]),
                    "alight": burning}

        # ================================================================ a stray
        begin("creative")
        eid, tag = summon_even("stray", sx + 0.5, float(sy), sz + 0.5, BOW)
        lock.run(4)
        a.absorb()
        out.append(("a stray", {"goals": goals(eid)}))
        # ---- with a bow, as a skeleton - and what it shoots slows (an arrow of a colour)
        out.append(("a stray with a bow that was hurt", shooting("stray")))
        # ---- a skeleton in powder snow: a hundred and forty ticks in it, three hundred of shaking, and it is a stray
        # where it stood - with its bow, and the goal of it
        begin("creative")
        lock.console(f"fill {at((5, 0, 5))} {at((7, 1, 7))} minecraft:powder_snow")
        px, py, pz = w((6, 0, 6))
        eid, tag = summon_even("skeleton", px + 0.5, float(py), pz + 0.5, BOW + STILL)
        known = len(a.added)
        del a.level_events[:]
        froze_at, stray_at, ticks = None, None, 0

        def freeze(until: int) -> None:
            nonlocal ticks, froze_at, stray_at
            while ticks < until:
                lock.run(1)
                ticks += 1
                a.absorb()
                if froze_at is None and a.data.get(eid, {}).get(mc.SKELETON_DATA["kStrayConversion"]):
                    froze_at = ticks
                if stray_at is None and a.mobs.get(eid, (None,))[0] != TYPE["kSkeleton"]:
                    stray_at = ticks

        lock.run(130)
        ticks = 130
        facts = {"counted": of_tag(tag, "FreezingTime")}
        freeze(150)
        facts["left to convert"] = of_tag(tag, "StrayConversionTime")
        lock.run(280)
        ticks += 280
        freeze(460)
        strays = new_of("kStray", known)
        lock.run(4)
        a.absorb()
        facts.update({"shakes from": froze_at, "is a stray from": stray_at, "strays": [a.mobs[s][1] for s in strays],
                      "holds": of_tag(tag, "equipment.mainhand.id"), "goals": goals(strays[0]) if strays else None,
                      "heard": [(kind, pos) for kind, pos, _ in a.level_events]})
        out.append(("a skeleton in powder snow", facts))

        # ================================================================ a bogged
        begin("creative")
        eid, tag = summon_even("bogged", sx + 0.5, float(sy), sz + 0.5, BOW)
        lock.run(4)
        a.absorb()
        out.append(("a bogged", {"goals": goals(eid)}))
        # ---- it shoots more slowly, and what it shoots poisons
        out.append(("a bogged with a bow that was hurt", shooting("bogged")))
        # ---- shears take two mushrooms off it, once: it is shown shorn, and is so in its tag (B within reach of it)
        begin("creative")
        eid, tag = summon_even("bogged", gx - 1.5, float(gy), gz + 0.5, STILL)
        known = len(a.added)
        use_on(eid, "kShears")
        lock.run(2)
        a.absorb()
        shorn = items_of(known)
        facts = {"drops": len(shorn), "mushrooms": bool(shorn) and all(name in ("kBrownMushroom", "kRedMushroom") for name in shorn),
                 "shown": a.data.get(eid, {}).get(mc.BOGGED_DATA["kSheared"]), "its tag": of_tag(tag, "sheared")}
        known = len(a.added)
        use_on(eid, "kShears")
        lock.run(2)
        a.absorb()
        facts["again"] = items_of(known)
        out.append(("a bogged and shears", facts))

        # ================================================================ a wither skeleton
        begin("creative")
        eid, tag = summon_even("wither_skeleton", sx + 0.5, float(sy), sz + 0.5)
        lock.run(4)
        a.absorb()
        out.append(("a wither skeleton", {"goals": goals(eid)}))
        # ---- made with nothing said (finalizeSpawn): a stone sword, a hit of four, and the goal of the sword
        begin("creative")
        lock.console("kill @e[type=wither_skeleton]")      # (what went out of the world lives a while: no other is about)
        lock.sync()
        known = len(a.added)
        lock.console(f"summon minecraft:wither_skeleton {sx + 0.5!r} {sy} {sz + 0.5!r}")
        lock.sync()
        lock.run(4)
        a.absorb()
        made = new_of("kWitherSkeleton", known)
        selector = "@e[type=wither_skeleton,limit=1]"
        out.append(("a wither skeleton made by a command", {
            "holds": query(selector, "equipment.mainhand.id"), "goals": goals(made[0]) if made else None,
            "its hit": answer(f"attribute {selector} minecraft:attack_damage base get", "commands.attribute.base_value.get.success")}))
        # ---- one that B hurt comes and hits - and what it hits withers, for ten seconds
        begin("survival")
        eid, tag = summon_even("wither_skeleton", sx + 0.5, float(sy), sz + 0.5,
                               HURT + ',equipment:{mainhand:{id:"minecraft:stone_sword"}}')
        b.absorb()
        del b.effects[:]
        facts = walked(tag, 100, to_the_hit=True)
        b.absorb()
        facts["B is made"] = [(effect, amplifier, duration) for _, effect, amplifier, duration in b.effects
                              if effect == mc.EFFECT["kWither"]]
        facts["running"] = running(eid)
        out.append(("a wither skeleton that was hurt", facts))
        # ---- with a bow, what it shoots burns
        out.append(("a wither skeleton with a bow that was hurt", shooting("wither_skeleton")))
        # ---- it is after a piglin it sees
        begin("creative")
        cx, cy, cz = w((7, 0, 8))
        eid, tag = summon_even("wither_skeleton", cx + 0.5, float(cy), cz + 0.5, ',equipment:{mainhand:{id:"minecraft:stone_sword"}}')
        lock.console(f'summon minecraft:piglin {cx + 4.5!r} {cy} {cz + 0.5!r} {{Tags:["mp","pig"],NoAI:1b,PersistenceRequired:1b}}')
        lock.run(120)
        a.absorb()
        piglin = of_tag("pig", "Health")     # (none: it is dead)
        out.append(("a wither skeleton and a piglin", {"hit it": piglin is None or piglin != "16.0f",
                                                       "after it": started(eid, "")}))
        # ---- the sun sets it alight, and fire does nothing to it
        # (Its Fire is the sun's eight seconds in a tick the sun found it and nought from the next - a draw: what is
        # compared is that it is never shown alight, nor hurt.)
        begin("creative", time=6000)
        eid, tag = summon_even("wither_skeleton", sx + 0.5, float(sy), sz + 0.5, STILL)
        alight = False
        for _ in range(200):
            lock.run(1)
            a.absorb()
            alight = alight or bool((a.data.get(eid, {}).get(mc.DATA["kSharedFlags"]) or 0) & 1)
        out.append(("a wither skeleton under the sun", {"shown alight": alight, "health": of_tag(tag, "Health")}))

        # ================================================================ a parched
        begin("creative")
        eid, tag = summon_even("parched", sx + 0.5, float(sy), sz + 0.5, BOW)
        lock.run(4)
        a.absorb()
        out.append(("a parched", {"goals": goals(eid)}))
        # ---- it shoots more slowly, and what it shoots weakens
        out.append(("a parched with a bow that was hurt", shooting("parched")))

        # ================================================================ an endermite
        begin("creative")
        eid, tag = summon_even("endermite", sx + 0.5, float(sy), sz + 0.5)
        lock.run(4)
        a.absorb()
        out.append(("an endermite", {"goals": goals(eid), "lifetime": of_tag(tag, "Lifetime")}))
        # ---- one that B hurt comes and hits
        begin("survival")
        eid, tag = summon_even("endermite", sx + 0.5, float(sy), sz + 0.5, HURT)
        facts = walked(tag, 100, to_the_hit=True)
        a.absorb()
        facts["running"] = running(eid)
        out.append(("an endermite that was hurt", facts))
        # ---- one that is hit calls the others of its kind
        begin("survival", at=(4, 0, 4))
        lock.console(f"fill {at((6, 0, -1))} {at((6, 3, SIZE))} minecraft:stone")
        (x1, y1, z1), (x2, _, z2) = w((4, 0, 6)), w((9, 0, 6))
        near, _ = summon_even("endermite", x1 + 0.5, float(y1), z1 + 0.5, STILL)
        far, _ = summon_even("endermite", x2 + 0.5, float(y1), z2 + 0.5, STILL)
        lock.run(2)
        b.c.send("attack", mc.varint(near))
        b.c.send("punch", b"")
        lock.sync()
        lock.run(30)
        a.absorb()
        out.append(("an endermite is hit, and another hears of it", {"the one hit": running(near), "the other": running(far)}))
        # ---- two minutes, and it is gone - unless something keeps it; and one older than that goes in its first tick
        begin("creative")
        tag = "mite_lives"
        lock.console(f'summon minecraft:endermite {sx + 0.5!r} {sy} {sz + 0.5!r} {{Tags:["mp","{tag}"],Lifetime:2390}}')
        lock.sync()
        kept, kept_tag = summon_even("endermite", sx + 0.5, float(sy), sz + 3.5, ",Lifetime:2390")
        old, old_tag = summon_even("endermite", sx + 4.5, float(sy), sz + 0.5, ",Lifetime:2400")
        ages, kept_ages, old_ages = [], [], []
        for _ in range(12):
            lock.run(1)
            ages.append(of_tag(tag, "Lifetime"))
            kept_ages.append(of_tag(kept_tag, "Lifetime"))
            old_ages.append(of_tag(old_tag, "Lifetime"))
        out.append(("an endermite near the end of its life", {"its age": ages, "one that is kept": kept_ages, "one older": old_ages}))
        # ---- in powder snow it jumps until it is on top
        begin("creative")
        lock.console(f"fill {at((4, 0, 4))} {at((6, 1, 6))} minecraft:powder_snow")
        px, py, pz = w((5, 0, 5))
        eid, tag = summon_even("endermite", px + 0.5, float(py), pz + 0.5, STILL)
        facts = {}
        for tick in range(1, 31):
            lock.run(1)
            st = asked(tag)
            a.absorb()
            # (What else runs - a look about, at a player - is drawn.)
            facts[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), st["ground"],
                                            "ClimbOnTopOfPowderSnowGoal" in running(eid))
        out.append(("an endermite in powder snow", facts))
        # ---- ...and not with stone over its head
        begin("creative")
        lock.console(f"fill {at((4, 0, 4))} {at((6, 0, 6))} minecraft:powder_snow")
        lock.console(f"fill {at((4, 1, 4))} {at((6, 1, 6))} minecraft:stone")
        eid, tag = summon_even("endermite", px + 0.5, float(py), pz + 0.5, STILL)
        lock.run(10)
        st = asked(tag)
        a.absorb()
        out.append(("an endermite in powder snow under stone", {"climbs": started(eid, "ClimbOnTopOfPowderSnowGoal"),
                                                                "at": st and tuple(st["pos"])}))

        # ================================================================ a silverfish
        begin("creative")
        eid, tag = summon_even("silverfish", sx + 0.5, float(sy), sz + 0.5)
        lock.run(4)
        a.absorb()
        out.append(("a silverfish", {"goals": goals(eid)}))
        # ---- one that B hurt comes and hits
        begin("survival")
        eid, tag = summon_even("silverfish", sx + 0.5, float(sy), sz + 0.5, HURT)
        facts = walked(tag, 100, to_the_hit=True)
        a.absorb()
        facts["running"] = running(eid)
        out.append(("a silverfish that was hurt", facts))
        # ---- one that B hits wakes what is infested about it: twenty ticks on, the first it finds breaks and lets one
        # out - one a block west of it, which is looked at before one two blocks east and one up; that one breaks with
        # it or never (one time in two the looking is over: a draw).
        begin("survival", at=(6, 0, 6))
        first, other = (5, 0, 8), (8, 1, 8)
        lock.console(f"setblock {at(first)} minecraft:infested_stone")
        lock.console(f"setblock {at(other)} minecraft:infested_cobblestone")
        fx, fy, fz = w((6, 0, 8))
        eid, tag = summon_even("silverfish", fx + 0.5, float(fy), fz + 0.5, STILL)
        lock.run(2)
        a.absorb()
        known, heard, events = len(a.added), len(a.level_events), len(a.events)
        b.c.send("attack", mc.varint(eid))
        b.c.send("punch", b"")
        lock.sync()
        gone = {}
        for tick in range(1, 41):
            lock.run(1)
            a.absorb()
            for name, place in (("first", first), ("other", other)):
                if name not in gone and a.block(*w(place)) == 0:
                    gone[name] = tick
        out_of_it = new_of("kSilverfish", known)
        first_at = w(first)
        facts = {"the first is gone in tick": gone.get("first"),
                 "the other with it, or never": gone.get("other") in (None, gone.get("first")),
                 "as many come out as broke": len(out_of_it) == len(gone),
                 "where the first was": [tuple(a.mobs[e][1]) for e in out_of_it if tuple(a.mobs[e][1]) == (first_at[0] + 0.5, float(first_at[1]), first_at[2] + 0.5)],
                 "seen to break": [(kind, pos, data) for kind, pos, data in a.level_events[heard:] if pos == first_at],
                 "each in a puff": all((e, 20) in a.events[events:] for e in out_of_it),
                 "running": running(eid)}
        out.append(("a silverfish is hit, and what is infested about it wakes", facts))
        # ---- with nothing to do it goes into a stone beside it, which is infested then: one in a cell of stone. (When,
        # and into which of the six, is drawn: compared are that it went, in a puff, and that one of the six is.)
        begin("creative")
        lock.console(f"fill {at((7, -1, 7))} {at((9, 1, 9))} minecraft:stone")
        lock.console(f"setblock {at((8, 0, 8))} minecraft:air")
        cx, cy, cz = w((8, 0, 8))
        events = len(a.events)
        eid, tag = summon_even("silverfish", cx + 0.5, float(cy), cz + 0.5)
        for _ in range(400):
            lock.run(1)
            a.absorb()
            if eid not in a.mobs:
                break
        around = [a.block(cx + dx, cy + dy, cz + dz) for dx, dy, dz in ((0, -1, 0), (0, 1, 0), (0, 0, -1), (0, 0, 1), (-1, 0, 0), (1, 0, 0))]
        out.append(("a silverfish in a cell of stone", {"gone": eid not in a.mobs, "in a puff": (eid, 20) in a.events[events:],
                                                         "infested": around.count(mc.BLOCK["kInfestedStone"]),
                                                         "stone": around.count(mc.BLOCK["kStone"])}))
        # ---- what is infested and is broken lets one out, where it was, in a puff
        begin("creative")
        lock.console(f"setblock {at((8, 0, 8))} minecraft:infested_stone_bricks")
        lock.run(1)
        a.absorb()
        known, events = len(a.added), len(a.events)
        lock.console(f"setblock {at((8, 0, 8))} minecraft:air destroy")
        lock.sync()
        lock.run(2)
        a.absorb()
        made = new_of("kSilverfish", known)
        out.append(("an infested block is broken", {"out": len(made), "at": [tuple(a.mobs[e][1]) for e in made],
                                                    "in a puff": [(e, 20) in a.events[events:] for e in made]}))
        # ---- ...and in peace none comes out ("EntityTypes.SILVERFISH.create(level, TRIGGERED)": null), nothing is shown
        lock.console("difficulty peaceful")
        begin("creative")
        lock.console(f"setblock {at((8, 0, 8))} minecraft:infested_stone_bricks")
        lock.run(1)
        a.absorb()
        known = len(a.added)
        lock.console(f"setblock {at((8, 0, 8))} minecraft:air destroy")
        lock.sync()
        lock.run(2)
        a.absorb()
        out.append(("an infested block is broken in peace", {"shown": len(a.added) - known}))
        lock.console("difficulty normal")

        # ================================================================ a blaze
        begin("creative")
        eid, tag = summon_even("blaze", sx + 0.5, float(sy), sz + 0.5)
        lock.run(4)
        a.absorb()
        out.append(("a blaze", {"goals": goals(eid)}))
        # ---- one that B hurt burns, shoots three small fireballs a third of a second apart, rests, and burns again
        # (Blaze$BlazeAttackGoal). (Where they fly is the spread's draw, and how far below B it may stay is drawn too:
        # compared are the ticks, the count, and that a blaze's fireball shows no item of its own.)
        begin("survival")
        lock.console(f"effect give {name_b} minecraft:resistance 1000 4 true")
        lock.console(f"effect give {name_b} minecraft:fire_resistance 1000 0 true")
        lock.sync()
        eid, tag = summon_even("blaze", sx + 0.5, float(sy), sz + 0.5, HURT + STILL)
        known, heard = len(a.added), len(a.level_events)
        charged, was, shots, items = [], 0, [], []
        for tick in range(1, 200):
            lock.run(1)
            a.absorb()
            now = (flag(eid, mc.BLAZE_DATA, "kFlags") or 0) & 1
            if now != was:
                charged.append((tick, now))
                was = now
            for e, kind in zip(a.added[known:], a.kinds[known:]):
                if kind == TYPE["kSmallFireball"]:
                    shots.append(tick)
                    items.append(mc.FIREBALL_DATA["kItemStack"] in a.data.get(e, {}))
            known = len(a.added)
        out.append(("a blaze that was hurt", {"charged (tick, 1) and not (tick, 0)": charged, "fireballs in ticks": shots,
                                              "an item shown": items,
                                              "heard shooting": sum(1 for kind, _, _ in a.level_events[heard:] if kind == 1018)}))
        # ---- in the air it falls slowly: as each of its ticks begins it keeps six tenths of how fast it fell (Blaze.aiStep)
        begin("creative")
        eid, tag = summon_even("blaze", sx + 0.5, float(sy + 8), sz + 0.5, STILL)
        facts = {}
        for tick in range(1, 16):
            lock.run(1)
            st = asked(tag)
            a.absorb()
            facts[f"tick {tick}"] = st and (st["pos"][1], st["vel"][1], st["ground"])
        out.append(("a blaze in the air", facts))
        # ---- one below B rises towards B (Blaze.customServerAiStep: how far below it may stay is drawn - from half a
        # block to seven and a half; B's eyes are ten above its own, and twenty ticks of rising leave them eight)
        begin("survival")
        lock.console(f"effect give {name_b} minecraft:resistance 1000 4 true")
        lock.console(f"effect give {name_b} minecraft:fire_resistance 1000 0 true")
        lock.console(f"setblock {at((GOAL[0], 9, GOAL[2]))} minecraft:stone")
        lock.console(f"tp {name_b} {gx + 0.5!r} {gy + 10} {gz + 0.5!r}")
        lock.sync()
        eid, tag = summon_even("blaze", sx + 0.5, float(sy), sz + 0.5, HURT + STILL)
        facts = {}
        for tick in range(1, 21):
            lock.run(1)
            st = asked(tag)
            a.absorb()
            facts[f"tick {tick}"] = st and (st["pos"][1], st["vel"][1])
        out.append(("a blaze below B", facts))
        zombified_piglins()
        polar_bears()
        dressed()
        out.extend(zombies_call(begin, answer))
        out.extend(zombies_on_eggs(begin))

        begin("creative", time=1000)
        lock.console("difficulty peaceful")
        return out

    def zombies_call(begin, answer) -> list:
        """Reinforcements (Zombie.hurtServer), step by step: (name, {fact: value}). Where the one that is called stands is
        drawn: compared is that it is where one may be, and what both have paid. Mobs may spawn (the rules) for no longer
        than the hit takes - the game stands still, and nothing comes up by itself."""
        out = []
        cx, cy, cz = w(START)
        CHANCE = "minecraft:spawn_reinforcements"
        ROOTED = (',attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:knockback_resistance",base:1d},'
                  '{id:"%s",base:%sd}]')

        def paid(selector: str) -> dict:
            return {whose: answer(f"attribute {selector} {CHANCE} modifier value get minecraft:reinforcement_{whose}_charge",
                                  "commands.attribute.modifier.value.get.success") for whose in ("caller", "callee")}

        def calls(mob: str, by: str, hits: int, chance: float = 5.0, rule: str = "true", damage: int = 1) -> dict:
            """One of `mob` is hurt up to `hits` times, until another of its type is there: whether it came, where, and
            what the two have paid."""
            begin("creative")
            lock.console(f"kill @e[type={mob}]")
            lock.run(22)
            _, tag = summon_even(mob, cx + 0.5, float(cy), cz + 0.5, ROOTED % (CHANCE, chance))
            called = f"@e[type={mob},tag=!mp,limit=1]"
            for _ in range(hits):
                lock.console(f"gamerule minecraft:spawn_mobs {rule}")
                lock.console(f"damage @e[tag={tag},limit=1] {damage} minecraft:player_attack{by}")
                lock.console("gamerule minecraft:spawn_mobs false")
                lock.sync()
                told = query(called, "Pos")
                if told:
                    break
                lock.run(11)
            facts = {"came": told is not None}
            if told:
                off = [float(v.strip().rstrip("d")) - c for v, c in zip(told.strip("[]").split(","), (cx, cy, cz))]
                facts["where"] = all(d == 0 or d == int(d) and 7 <= abs(d) <= 40 for d in off)
                facts["the caller paid"] = paid(f"@e[tag={tag},limit=1]")
                facts["the called one paid"] = paid(called)
            lock.console(f"kill @e[type={mob}]")
            lock.run(22)
            return facts

        by = f" by {name_b}"
        lock.console("difficulty hard")
        for mob in ("zombie", "husk", "zombified_piglin"):
            out.append((f"a {mob} is hurt and calls another", calls(mob, by, 12)))
        out.append(("a zombified_piglin is killed and calls another", calls("zombified_piglin", by, 1, damage=100)))
        out.append(("a zombie is hurt by nobody", calls("zombie", "", 4)))
        out.append(("a zombie has no chance of another", calls("zombie", by, 4, chance=0.0)))
        out.append(("a zombie is hurt where no mobs spawn", calls("zombie", by, 4, rule="false")))
        lock.console("difficulty normal")
        out.append(("a zombie is hurt on normal", calls("zombie", by, 4)))
        return out

    def zombies_on_eggs(begin) -> list:
        """Zombie$ZombieAttackTurtleEggGoal, step by step: (name, {fact: value}). Which eggs it goes for, tick by tick how
        it comes and hops on them, and what is heard and seen of it. (An egg of the block may break under its step before -
        one time in a hundred of them -: how often one is heard to break is not compared, nor where its body is turned: it
        looks about while it stands.)"""
        out = []
        GOAL = "ZombieAttackTurtleEggGoal"
        (cx, cy, cz), eggs = w(START), "minecraft:turtle_egg[eggs=4]"
        SOUTH, NORTH, EAST = ((START[0], 0, START[2] + 4), (START[0], 0, START[2] - 4), (START[0] + 4, 0, START[2]))

        def comes(mob: str, *build, ticks: int = 220) -> dict:
            begin("creative")
            for place, block in build:
                lock.console(f"setblock {at(place)} {block}")
            lock.sync()
            eid, tag = summon_even(mob, cx + 0.5, float(cy), cz + 0.5, ",OnGround:1b")
            sounds, crumbs = len(a.sounds), len(a.particles)
            states, facts = [], {}
            for tick in range(1, ticks + 1):
                lock.run(1)
                a.absorb()
                if tick == 6:
                    facts["goes for them"] = GOAL in running(eid)
                    if not facts["goes for them"]:      # (it strolls when a draw says so: where to is nobody's)
                        break
                    path = a.values.get((eid, PATHS))
                    facts["to"] = tuple(v - o for v, o in zip(path["target"], w((0, 0, 0)))) if path else None
                st = asked(tag)
                states.append(st and (tuple(st["pos"]), tuple(st["vel"]), st["ground"]))
                gone = [place for place, block in build if block == eggs and a.block(*w(place)) == 0]
                if gone:
                    facts["gone"] = (tick, gone)
                    break
            facts.update({f"tick {i + 1}": st for i, st in enumerate(states)} if facts["goes for them"] else {})
            facts["heard"] = a.sounds[sounds:].count(mc.SOUND["kEntityZombieDestroyEgg"])
            facts["crumbs"] = a.particles[crumbs:].count(mc.PARTICLE["kItem"])
            facts["puffs"] = a.particles[crumbs:].count(mc.PARTICLE["kPoof"])
            facts["the last heard to break"] = mc.SOUND["kEntityTurtleEggBreak"] in a.sounds[sounds:]
            return facts

        # (B stands at GOAL, given everything: it is after nobody.)
        out.append(("a zombie and turtle eggs", comes("zombie", (SOUTH, eggs))))
        out.append(("a husk and turtle eggs", comes("husk", (EAST, eggs))))
        out.append(("a zombified piglin and turtle eggs", comes("zombified_piglin", (SOUTH, eggs))))
        out.append(("a zombie and eggs as far to the north, the south and the east",
                    comes("zombie", (EAST, eggs), (NORTH, eggs), (SOUTH, eggs))))
        out.append(("a zombie and eggs under a stone", comes("zombie", ((SOUTH[0], 2, SOUTH[2]), "minecraft:stone"), (SOUTH, eggs))))
        out.append(("a zombie and eggs two above its feet",
                    comes("zombie", ((SOUTH[0], 1, SOUTH[2]), "minecraft:stone"), ((SOUTH[0], 2, SOUTH[2]), eggs), ticks=6)))
        out.append(("a zombie and eggs three above its feet",
                    comes("zombie", ((SOUTH[0], 2, SOUTH[2]), "minecraft:stone"), ((SOUTH[0], 3, SOUTH[2]), eggs))))
        return out

    def iron_golems(begin, flag, goals) -> list:
        """An iron golem, step by step: (name, {fact: value}). What a draw decides - when it finds whom it is after,
        how much a blow takes - is compared as whether it happened, or as within what the draw may give."""
        out = []
        ints = struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name_b)))
        uuid_b = "[I; %d, %d, %d, %d]" % ints     # (as a tag is printed)
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        (sx, sy, sz), (gx, gy, gz) = w(START), w(GOAL)
        FLAGS = mc.IRON_GOLEM_DATA["kFlags"]

        def hurt_b(at: tuple) -> None:
            """B in survival where a step wants it, whole and fed, and nothing hurts it much."""
            begin("survival", at=at)
            lock.console(f"effect give {name_b} minecraft:instant_health 1 20 true")
            lock.console(f"effect give {name_b} minecraft:resistance 1000 4 true")
            lock.run(2)
            b.absorb()

        def victim(x: float, z: float, resists: float) -> tuple:
            """An endermite - an Enemy, after nobody but a player - that stands and has a thousand to lose."""
            return summon_even("endermite", x, float(sy), z,
                               ',Health:1000f,attributes:[{id:"minecraft:movement_speed",base:0d},'
                               '{id:"minecraft:max_health",base:1000d},'
                               f'{{id:"minecraft:knockback_resistance",base:{resists}d}}]')

        def health(tag: str) -> float | None:
            said = of_tag(tag, "Health")
            return float(said.rstrip("f")) if said else None

        # ---- its goals as IronGolem.registerGoals adds them, and its tag: not built by a player, angry at nobody
        begin("creative")
        eid, tag = summon_even("iron_golem", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(4)
        a.absorb()
        out.append(("an iron golem", {"goals": goals(eid), "shown": flag(eid, mc.IRON_GOLEM_DATA, "kFlags"),
                                      "PlayerCreated": of_tag(tag, "PlayerCreated"), "anger_end_time": of_tag(tag, "anger_end_time"),
                                      "Air": of_tag(tag, "Air")}))
        # ---- it is after what is an Enemy and no creeper: a creeper beside it it lets be, a zombie it goes for
        begin("creative")
        eid, tag = summon_even("iron_golem", sx + 0.5, float(sy), sz + 0.5, STILL)
        summon_even("creeper", sx + 4.5, float(sy), sz + 0.5, STILL)
        creeper = False
        for _ in range(60):
            lock.run(1)
            a.absorb()
            creeper = creeper or "MeleeAttackGoal" in running(eid)
        summon_even("zombie", sx + 0.5, float(sy), sz + 4.5, STILL)
        zombie = False
        for _ in range(60):
            lock.run(1)
            a.absorb()
            zombie = zombie or "MeleeAttackGoal" in running(eid)
        out.append(("an iron golem, a creeper and a zombie", {"after the creeper": creeper, "after the zombie": zombie}))
        # ---- its blows: one in twenty ticks, each heard and shown (event 4), each half its damage of fifteen and a
        # whole draw below fifteen more (7.5 to 21.5 - on what has no armor); what cannot be thrown stays in reach
        begin("creative")
        eid, tag = summon_even("iron_golem", sx + 0.5, float(sy), sz + 0.5, STILL)
        vid, vtag = victim(sx + 2.1, sz + 0.5, 1.0)
        blows, losses, heard, had = [], [], 0, 1000.0
        events, sounds = len(a.events), len(a.sounds)
        for tick in range(1, 200):
            lock.run(1)
            a.absorb()
            if any(e == (eid, 4) for e in a.events[events:]):
                blows.append(tick)
                now = health(vtag)
                losses.append(None if now is None else had - now)
                had = now if now is not None else had
            heard += sum(1 for sound in a.sounds[sounds:] if sound == mc.SOUND["kEntityIronGolemAttack"])
            events, sounds = len(a.events), len(a.sounds)
            if len(blows) == 6:
                break
        out.append(("an iron golem's blows", {
            "blows, in ticks from the first": [t - blows[0] for t in blows] if blows else None,
            "each 7.5 and a whole number below 15 more": all(l is not None and 7.5 <= l <= 21.5 and (l - 7.5) == int(l - 7.5)
                                                            for l in losses),
            "not all the same": len(set(losses)) > 1, "heard": heard}))
        # ---- what it hits it throws up - by 0.4 more than the hit does, as one that resists nothing: the height of the
        # endermite tick by tick from the first it rose until it stands again (the same, whichever ticks first)
        # (The endermite first, standing before the golem can hit it: one hit in the tick it was made, in the air,
        # is thrown by the 0.4 alone.)
        begin("creative")
        vid, vtag = victim(sx + 2.1, sz + 0.5, 0.0)
        lock.run(3)
        st = asked(vtag)
        before = st and (st["vel"][1], st["ground"])
        eid, tag = summon_even("iron_golem", sx + 0.5, float(sy), sz + 0.5, STILL)
        rise, events = [], len(a.events)
        for tick in range(1, 200):
            lock.run(1)
            a.absorb()
            st = asked(vtag)
            if st is None:
                break
            if rise or any(e == (eid, 4) for e in a.events[events:]):
                rise.append((st["pos"][1] - float(sy), st["vel"][1], st["ground"]))
                if len(rise) > 1 and st["ground"]:
                    break
            if len(rise) > 40:
                break
        out.append(("an iron golem throws an endermite up", {"its height, how fast it rises, whether it stands, tick by tick": rise,
                                                             "how fast it falls, whether it stands, before the golem": before}))
        # ---- hurt by B, one that no player built is after B, and angry at B; one a player built lets B be
        facts = {}
        for built in (False, True):
            hurt_b((4, 0, 4))
            x, y, z = w((4, 0, 7))
            eid, tag = summon_even("iron_golem", x + 0.5, float(y), z + 0.5, STILL + (",PlayerCreated:1b" if built else ""))
            lock.run(2)
            b.c.send("attack", mc.varint(eid))
            b.c.send("punch", b"")
            lock.sync()
            after = False
            for _ in range(30):
                lock.run(1)
                a.absorb()
                after = after or "MeleeAttackGoal" in running(eid)
            end = of_tag(tag, "anger_end_time")
            facts["built by a player" if built else "not built"] = {
                "shown": flag(eid, mc.IRON_GOLEM_DATA, "kFlags"), "after B": after, "angry at B": of_tag(tag, "angry_at") == uuid_b,
                "angry until": end if end in (None, "0L", "-1L") else "later"}
        out.append(("an iron golem hurt by B", facts))
        # ---- B hits a villager beside it (DefendVillageTargetGoal): it is after B by the fourth blow. And never lets go of whom it was
        # after so: the villager gone, B dead and come back, it is after nobody, nor after a zombie beside it - which another golem is
        facts = {}
        hurt_b((4, 0, 4))
        x, y, z = w((4, 0, 7))
        eid, tag = summon_even("iron_golem", x + 0.5, float(y), z + 0.5, STILL)
        x, y, z = w((7, 0, 6))
        _, villager = summon_even("villager", x + 0.5, float(y), z + 0.5, ",NoAI:1b")

        def is_after(who: int, ticks: int) -> bool:
            after = False
            for _ in range(ticks):
                lock.run(1)
                a.absorb()
                b.absorb()
                after = after or "MeleeAttackGoal" in running(who)
            return after
        for blow in range(1, 6):
            lock.console(f"damage @e[tag={villager},limit=1] 1 minecraft:player_attack by {name_b}")
            facts[f"after B by blow {blow}"] = is_after(eid, 45)
        lock.console(f"kill @e[tag={villager}]")
        lock.run(22)
        lock.console(f"kill {name_b}")
        lock.run(24)
        b.c.send("client_command", mc.varint(0))
        lock.sync()
        b.c.send("player_loaded")
        lock.sync()
        x, y, z = w((4, 0, 4))
        lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
        facts["after B, who was dead"] = is_after(eid, 45)
        lock.console(f"gamemode creative {name_b}")
        x, y, z = w((4, 0, 9))
        lock.console(f'summon minecraft:zombie {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp"],PersistenceRequired:1b,Health:20f{STILL}}}')
        facts["after a zombie"] = is_after(eid, 100)
        x, y, z = w((4, 0, 11))
        other, _ = summon_even("iron_golem", x + 0.5, float(y), z + 0.5, STILL)
        facts["another golem, after the zombie"] = is_after(other, 100)
        out.append(("an iron golem beside a villager that B hits", facts))
        # ---- its cracks: heard as its health falls below three quarters, a half, a quarter - not between; an iron
        # ingot mends it by 25, heard, and one that is whole takes none
        begin("creative", at=(4, 0, 4))
        x, y, z = w((4, 0, 6))
        eid, tag = summon_even("iron_golem", x + 0.5, float(y), z + 0.5, STILL)
        facts, sounds = {}, len(a.sounds)
        for i, blow in enumerate((20, 10, 25, 10, 15)):
            lock.console(f"damage @e[tag={tag},limit=1] {blow}")
            lock.run(12)
            a.absorb()
            facts[f"{i + 1}: {blow} more: health, heard"] = (health(tag), [s for s in a.sounds[sounds:]
                                                                 if s in (mc.SOUND["kEntityIronGolemDamage"], mc.SOUND["kEntityIronGolemRepair"])])
            sounds = len(a.sounds)
        use_on(eid, "kIronIngot")
        lock.run(2)
        a.absorb()
        facts["an ingot: health, heard"] = (health(tag), [s for s in a.sounds[sounds:] if s == mc.SOUND["kEntityIronGolemRepair"]])
        sounds = len(a.sounds)
        lock.console(f"effect give @e[tag={tag},limit=1] minecraft:instant_health 1 10 true")
        lock.run(1)
        use_on(eid, "kIronIngot")
        lock.run(2)
        a.absorb()
        facts["an ingot, whole: health, heard"] = (health(tag), [s for s in a.sounds[sounds:] if s == mc.SOUND["kEntityIronGolemRepair"]])
        out.append(("an iron golem cracks, and is mended", facts))
        # ---- what a tag says of who built it and of its anger, as it is read back
        hurt_b((4, 0, 4))
        facts = {}
        for i, said in enumerate(("PlayerCreated:1b", "PlayerCreated:256", "PlayerCreated:2.5f",
                                  "anger_end_time:99999999L,angry_at:[I;%d,%d,%d,%d]" % ints)):
            x, y, z = w((1 + 3 * i, 0, 9))
            eid, tag = summon_even("iron_golem", x + 0.5, float(y), z + 0.5, STILL + "," + said)
            lock.run(1)
            a.absorb()
            end = of_tag(tag, "anger_end_time")
            facts[said.split(",")[0]] = (flag(eid, mc.IRON_GOLEM_DATA, "kFlags"), of_tag(tag, "PlayerCreated"),
                                         of_tag(tag, "angry_at") == uuid_b, end if end in (None, "0L", "-1L") else "later")
        out.append(("an iron golem's tag", facts))
        # ---- built of blocks, it is a player's: shown so, and so in its tag
        begin("creative")
        lock.console(f"fill {at((3, 0, 5))} {at((3, 1, 5))} minecraft:iron_block")
        lock.console(f"setblock {at((2, 1, 5))} minecraft:iron_block")
        lock.console(f"setblock {at((4, 1, 5))} minecraft:iron_block")
        known = len(a.added)
        lock.console(f"setblock {at((3, 2, 5))} minecraft:carved_pumpkin")
        lock.run(2)
        a.absorb()
        made = new_of("kIronGolem", known)
        bx, by, bz = w((3, 0, 5))
        near = f"@e[type=minecraft:iron_golem,x={bx + 0.5!r},y={by},z={bz + 0.5!r},distance=..3,limit=1]"   # (it has no tag)
        out.append(("an iron golem of blocks", {"made": len(made), "shown": flag(made[0], mc.IRON_GOLEM_DATA, "kFlags") if made else None,
                                                "PlayerCreated": query(near, "PlayerCreated")}))
        # ---- under water it never runs out of air
        begin("creative")
        lock.console(f"fill {at((START[0] - 1, -1, START[2] - 1))} {at((START[0] + 1, -1, START[2] + 1))} minecraft:stone")
        lock.console(f"fill {at((START[0] - 1, 0, START[2] - 1))} {at((START[0] + 1, 3, START[2] + 1))} minecraft:water")
        eid, tag = summon_even("iron_golem", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(30)
        out.append(("an iron golem under water", {"Air": of_tag(tag, "Air"), "Health": of_tag(tag, "Health")}))
        # ---- where no village is, it strolls (GolemRandomStrollInVillageGoal: anywhere) and never goes back to one
        # (MoveBackToVillageGoal finds none to go to): in twelve hundred ticks it has walked (when is drawn)
        begin("creative", at=(1, 0, 1), time=6000)
        eid, tag = summon_even("iron_golem", gx - 3.5, float(gy), gz - 3.5)
        lock.run(1200)
        a.absorb()
        out.append(("an iron golem where no village is", {"strolled": a.started.get((eid, "GolemRandomStrollInVillageGoal"), 0) > 0,
                                                         "went back to a village": a.started.get((eid, "MoveBackToVillageGoal"), 0) > 0}))
        return out

    def golem_part() -> list:
        """A snow golem, step by step: (name, {fact: value}). When it looks for whom it is after is drawn: compared
        are the ticks from the start of its RangedAttackGoal."""
        out = []
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        ZOMBIE_EYES = struct.unpack(">f", struct.pack(">f", 1.74))[0]      # (EntityType.ZOMBIE's eyeHeight, a float)
        SPREAD = 0.0172275 * 12.0           # (each part of the way, at the most: Projectile.getMovementToShoot)

        def aimed(pos: tuple, vel: tuple, eyes: tuple) -> dict:
            """Whether a snowball made at `pos` moving `vel` was thrown as SnowGolem.performRangedAttack throws at
            `eyes`: at 1.6 off by the spread, along the way it aims (LpVec3 carries the velocity to 1/32767 of its
            largest part: a little more is allowed)."""
            xd, zd = eyes[0] - pos[0], eyes[2] - pos[2]
            yd = (eyes[1] - 1.100000023841858) + math.sqrt(xd * xd + zd * zd) * 0.20000000298023224 - pos[1]
            length = math.sqrt(xd * xd + yd * yd + zd * zd)
            aim = (xd / length, yd / length, zd / length)
            off = [v / 1.6 - u for v, u in zip(vel, aim)]
            return {"each part within the spread": all(abs(d) <= SPREAD + 1e-3 for d in off),
                    "speed": 1.6 * (1 - SPREAD * math.sqrt(3)) - 1e-3 <= math.sqrt(sum(v * v for v in vel)) <= 1.6 * (1 + SPREAD * math.sqrt(3)) + 1e-3}
        (sx, sy, sz), (gx, gy, gz) = w(START), w(GOAL)

        def begin(mode: str, at: tuple = GOAL, time: int = 18000) -> None:
            """A plot with nothing on it, B where a step wants it, by night unless it says."""
            away()
            clear_plot()
            lock.console(f"time set {time}")
            x, y, z = w(at)
            lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
            lock.console(f"gamemode {mode} {name_b}")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()

        def flag(eid: int, ids: dict, key: str):
            return a.data.get(eid, {}).get(ids[key])

        def goals(eid: int) -> list:
            return [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []]

        lock.console("difficulty normal")
        lock.console("weather clear")
        lock.run(40)
        PUMPKIN = mc.SNOW_GOLEM_DATA["kPumpkin"]
        begin("creative")
        eid, tag = summon_even("snow_golem", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(4)
        a.absorb()
        out.append(("a snow golem", {"goals": goals(eid), "shown": flag(eid, mc.SNOW_GOLEM_DATA, "kPumpkin"),
                                     "its tag": of_tag(tag, "Pumpkin")}))
        # ---- what it is after is an Enemy: a cow it lets be; a zombie it throws at - once in twenty ticks from the
        # twenty-first of its RangedAttackGoal, each snowball its own and heard (when it looks for one is drawn:
        # compared are the ticks from the goal's start)
        begin("creative")
        eid, tag = summon_even("snow_golem", sx + 0.5, float(sy), sz + 0.5, STILL)
        summon_even("cow", sx + 5.5, float(sy), sz + 0.5, STILL)
        cow_goal = False
        for _ in range(60):
            lock.run(1)
            a.absorb()
            cow_goal = cow_goal or "RangedAttackGoal" in running(eid)
        zx, zy, zz = sx + 6.5, float(sy), sz + 2.5
        summon_even("zombie", zx, zy, zz, STILL)
        known, heard = len(a.added), len(a.sounds)
        began, throws, first = None, [], None
        # (...for a hundred and five ticks of its goal: when that begins is drawn.)
        for tick in range(1, 300):
            lock.run(1)
            a.absorb()
            if began is None and "RangedAttackGoal" in running(eid):
                began = tick
            for e, kind in zip(a.added[known:], a.kinds[known:]):
                if kind == TYPE["kSnowball"]:
                    throws.append(tick - (began or tick))
                    if first is None and e in a.mobs:     # (as it was made: by the next look it may be gone)
                        first = (a.mobs[e][1], a.motion[e])
            known = len(a.added)
            if began is not None and tick - began >= 105:
                break
        out.append(("a snow golem, a cow and a zombie", {
            "after the cow": cow_goal, "after the zombie": began is not None, "throws, in ticks of its goal": throws,
            "heard": sum(1 for sound in a.sounds[heard:] if sound == mc.SOUND["kEntitySnowGolemShoot"])}))
        # ---- the first snowball: made a tenth below the golem's eyes, and thrown at 1.6 towards the zombie's eyes less
        # 1.1 and a fifth of the distance higher, off by as much as an uncertainty of twelve allows - each of the three
        # parts of the way by a triangle of 0.0172275 * 12 at the most (Projectile.getMovementToShoot): compared are
        # where it was made, to the bit, and whether its speed and its way are within that.
        facts = {"thrown": first is not None}
        if first is not None:
            pos, vel = first
            facts["made, from the golem"] = (pos[0] - (sx + 0.5), pos[1] - float(sy), pos[2] - (sz + 0.5))
            facts.update(aimed(pos, vel, (zx, zy + ZOMBIE_EYES, zz)))
        out.append(("a snow golem's first snowball", facts))
        # ---- a wall between it and the zombie when it has thrown: when its time comes it sees nothing and throws
        # nothing, and draws its next time anew; the wall gone, it throws then (the ticks from its first throw)
        begin("creative")
        eid, tag = summon_even("snow_golem", sx + 0.5, float(sy), sz + 0.5, STILL)
        summon_even("zombie", zx, zy, zz, STILL)
        known = len(a.added)
        throws, walled = [], None
        for tick in range(1, 400):
            lock.run(1)
            a.absorb()
            for e, kind in zip(a.added[known:], a.kinds[known:]):
                if kind == TYPE["kSnowball"]:
                    throws.append(tick)
            known = len(a.added)
            if throws and walled is None:
                walled = tick
                lock.console(f"fill {at((START[0] + 3, 0, START[2] - 1))} {at((START[0] + 3, 2, START[2] + 4))} minecraft:stone")
                lock.sync()
            if walled is not None and tick == walled + 25:
                lock.console(f"fill {at((START[0] + 3, 0, START[2] - 1))} {at((START[0] + 3, 2, START[2] + 4))} minecraft:air")
                lock.sync()
            if walled is not None and tick >= walled + 60:
                break
        out.append(("a snow golem and a wall", {"throws, in ticks from the first": [t - throws[0] for t in throws]}))
        # ---- where it stands it leaves snow: in the four cells a quarter of a block off its middle
        begin("creative")
        eid, tag = summon_even("snow_golem", float(sx), float(sy), float(sz), STILL)
        lock.run(3)
        a.absorb()
        out.append(("a snow golem leaves snow", {f"{dx} {dz}": a.block(sx + dx, sy, sz + dz) == mc.BLOCK["kSnow"]
                                                 for dx in (-1, 0, 1) for dz in (-1, 0, 1)}))
        # ---- shears take its pumpkin, once: a carved one drops, it is shown without, and is so in its tag
        begin("creative")
        eid, tag = summon_even("snow_golem", gx - 1.5, float(gy), gz + 0.5, STILL)
        known, heard = len(a.added), len(a.sounds)
        use_on(eid, "kShears")
        lock.run(2)
        a.absorb()
        facts = {"drops": items_of(known), "shown": flag(eid, mc.SNOW_GOLEM_DATA, "kPumpkin"), "its tag": of_tag(tag, "Pumpkin"),
                 "heard": mc.SOUND["kEntitySnowGolemShear"] in a.sounds[heard:]}
        known = len(a.added)
        use_on(eid, "kShears")
        lock.run(2)
        a.absorb()
        facts["again"] = items_of(known)
        out.append(("a snow golem and shears", facts))
        # ---- what a tag says of its pumpkin: a number whose low eight bits are nought is none (NumericTag.byteValue)
        begin("creative")
        facts = {}
        for i, said in enumerate(("0b", "1b", "256", "2.5f", "-0.5d", '"no"')):
            eid, tag = summon_even("snow_golem", sx + 0.5 + 2 * i, float(sy), sz + 0.5, STILL + f",Pumpkin:{said}")
            lock.run(1)
            a.absorb()
            facts[said] = (a.data.get(eid, {}).get(PUMPKIN), of_tag(tag, "Pumpkin"))
        out.append(("a snow golem's Pumpkin in a tag", facts))
        # ---- water hurts it: its health, tick by tick
        begin("creative")
        lock.console(f"fill {at((START[0] - 1, -1, START[2] - 1))} {at((START[0] + 1, -1, START[2] + 1))} minecraft:stone")
        lock.console(f"fill {at((START[0] - 1, 0, START[2] - 1))} {at((START[0] + 1, 1, START[2] + 1))} minecraft:water")
        eid, tag = summon_even("snow_golem", sx + 0.5, float(sy), sz + 0.5, STILL)
        facts = {}
        for tick in range(1, 25):
            lock.run(1)
            facts[f"tick {tick}"] = of_tag(tag, "Health")
        out.append(("a snow golem in water", facts))
        out += iron_golems(begin, flag, goals)
        begin("creative", time=1000)
        lock.console("difficulty peaceful")
        return out

    def creaking_part() -> list:
        """A creaking and its heart, step by step: (name, {fact: value}). When a sensor has its turn is drawn, and so is when a
        heart looks about (every 22 to 26 ticks): a step waits for what must come, and says whether it came. A creaking that is
        bound to the plot's heart is given to it by a tag, and it by one - each before a tick runs -: where a heart makes its own
        is drawn."""
        out = []
        STILL = ',OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'
        (sx, sy, sz), (gx, gy, gz) = w(START), w(GOAL)
        SOUND, KEY, HEALTH = mc.SOUND, mc.CREAKING_DATA, mc.DATA["kHealth"]
        HEART = (8, 1, 12)                  # upright, between two logs
        hx, hy, hz = w(HEART)
        FIRST = mc.BLOCK["kCreakingHeart"] - 7      # (its default: upright, uprooted, of no tree)
        CLUMP = mc.BLOCK["kResinClump"]
        KNOWS = {"attack_target", "attack_cooling_down", "cant_reach_walk_target_since", "look_target", "nearest_players",
                 "nearest_visible_player", "nearest_visible_targetable_player", "nearest_visible_targetable_players", "path", "walk_target"}

        def begin(mode: str = "creative", at: tuple = GOAL, yaw: float = -90.0, time: int = 18000) -> None:
            """A plot with nothing on it, B whole again and looking away from it, by night unless the step says."""
            away()
            clear_plot()
            x, y, z = w(at)
            lock.console(f"time set {time}")
            lock.console(f"gamemode creative {name_b}")
            lock.console(f"effect clear {name_b}")
            lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r} {yaw!r} 0")
            lock.console(f"gamemode {mode} {name_b}")
            if mode == "survival":
                lock.console(f"effect give {name_b} minecraft:instant_health 1 20 true")
                lock.console(f"effect give {name_b} minecraft:saturation 1 20 true")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()
            quiet()

        def quiet() -> None:
            for of in (a.sounds, a.events, a.particles, a.trails, a.crumbs):
                del of[:]

        def looks(yaw: float, at: tuple = GOAL) -> None:
            x, y, z = w(at)
            lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r} {yaw!r} 0")
            lock.sync()
            a.absorb()

        TO_IT, AWAY = 90.0, -90.0           # (it stands west of B)

        def dump(eid: int) -> dict:
            return a.values.get((eid, BRAINS)) or {}

        def memories(eid: int, keep=KNOWS) -> dict:
            found = {}
            for line in dump(eid).get("memories", []):
                key, _, text = line.partition(": ")
                text = re.sub(r" \(ttl: \d+\)", " (ttl)", text)
                for name, short in ((name_a, "A"), (name_b, "B")):
                    text = text.replace(name, short)
                if key in keep:
                    found[key] = text
            return found

        def shown(eid: int) -> dict:
            data = a.data.get(eid, {})
            home = data.get(KEY["kHomePos"])
            return {"moves": data.get(KEY["kCanMove"], True), "after somebody": data.get(KEY["kIsActive"], False),
                    "falls to pieces": data.get(KEY["kIsTearingDown"], False), "health": data.get(HEALTH),
                    "home": home and tuple(p - q for p, q in zip(home, (hx, hy, hz)))}

        def frozen(eid: int) -> bool:
            return a.data.get(eid, {}).get(KEY["kCanMove"]) is False

        def heard() -> dict:
            """How often each of a creaking's sounds and its heart's was heard since `quiet`. (Its ambient one is drawn.)"""
            names = {SOUND[key]: key for key in SOUND if ("Creaking" in key and "Ambient" not in key) or key == "kBlockResinPlace"}
            told = {}
            for sound in a.sounds:
                if sound in names:
                    told[names[sound]] = told.get(names[sound], 0) + 1
            return told

        def undrawn(told: dict) -> dict:
            """...with whether the clumps of resin are two or three, as they are to be, in the place of how many."""
            return {key: n in (2, 3) if key == "kBlockResinPlace" else n for key, n in told.items()}

        def wait(what, ticks: int) -> int | None:
            for tick in range(1, ticks + 1):
                lock.run(1)
                a.absorb()
                b.absorb()
                if what():
                    return tick
            return None

        def state() -> tuple | str:
            """The heart as its block shows it: (axis, what it is, whether a tree grew it)."""
            at = a.block(hx, hy, hz) - FIRST
            return ("xyz"[at // 6], ("uprooted", "dormant", "awake")[at // 2 % 3], at % 2 == 0) if 0 <= at < 18 else "gone"

        def answer(command: str) -> str | None:
            """What A is told of a command of its: the key it is said by - or, of what a tag holds or an attribute is, that."""
            mark = len(a.log)
            a.c.send("chat_command", mc.mc_str(command))
            lock.sync()
            for kind, data in a.log[mark:]:
                if kind == "system_chat":
                    said = mc.Reader(bytes.fromhex(data)).nbt()
                    while isinstance(said, dict) and not said.get("translate") and said.get("extra"):
                        said = said["extra"][0]
                    if isinstance(said, dict) and said.get("translate"):
                        last = (said.get("with") or [None])[-1]
                        if said["translate"].startswith("commands.data."):
                            return _plain(last)
                        return repr(float(last)) if said["translate"].startswith("commands.attribute.value") else said["translate"]
            return None

        def signal() -> str | None:
            return answer(f"data get block {hx} {hy} {hz + 1} OutputSignal")

        def heart(more: str = "", block: str = "", logs: str = "pale_oak_log") -> None:
            """The heart between its logs, and a comparator behind it."""
            for at, what in (((hx, hy - 1, hz), logs), ((hx, hy + 1, hz), logs), ((hx, hy - 1, hz + 1), "stone"),
                             ((hx, hy, hz + 1), "comparator[facing=north]"), ((hx, hy, hz), f"creaking_heart{block}{more}")):
                lock.console("setblock %d %d %d minecraft:%s" % (*at, what))
            lock.sync()
            a.absorb()

        def bound(x: float, z: float, more: str = STILL, block: str = "") -> tuple:
            """A creaking that is the heart's: its id and its tag."""
            eid, tag = summon_even("creaking", x, float(sy), z, more + f",home_pos:[I;{hx},{hy},{hz}]")
            heart("{creaking:[I;%d,%d,%d,%d]}" % struct.unpack(">iiii", a.uuids[eid]), block)
            return eid, tag

        def walked(tag: str, ticks: int, until=None) -> dict:
            """Its way, tick by tick, given its speed now: where it is, how fast, how its body is turned."""
            lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
            lock.sync()
            facts = {}
            for tick in range(1, ticks + 1):
                lock.run(1)
                st = asked(tag)
                a.absorb()
                b.absorb()
                facts[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), st["rot"][0], st["ground"])
                if until is not None and until():
                    facts["until"] = tick
                    break
            return facts

        def hits(eid: int) -> None:
            b.c.send("attack", mc.varint(eid))
            b.c.send("punch", b"")
            lock.sync()
            a.absorb()

        lock.console("difficulty normal")
        lock.console("weather clear")
        # (A player's food is ticked in a game that stands, too: what a blow took would be healed before it is read.)
        lock.console("gamerule minecraft:natural_health_regeneration false")
        # ================================================================ one that no heart made
        begin()
        eid, tag = summon_even("creaking", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(45)
        a.absorb()
        d = dump(eid)
        out.append(("a creaking", {"health": (d.get("health"), d.get("max_health")), "activities": d.get("activities"),
                                   "keys": [line.partition(": ")[0] for line in d.get("memories", [])],
                                   # (Whether it strolls, or looks at anybody, is drawn.)
                                   "memories": memories(eid, KNOWS - {"walk_target", "path", "look_target", "cant_reach_walk_target_since"}),
                                   "goals": a.values.get((eid, GOALS)), "shown": shown(eid), "home": of_tag(tag, "home_pos"),
                                   "attributes": {name: answer(f"attribute @e[tag={tag},limit=1] minecraft:{name} get") for name in (
                                       "attack_damage", "follow_range", "step_height", "max_health", "attack_knockback", "armor")},
                                   "heard": heard()}))
        # ---- a player it may attack looks at it: it is after them, and stands
        begin("survival")
        eid, tag = summon_even("creaking", sx + 0.5, float(sy), sz + 0.5, STILL)
        looks(TO_IT)
        quiet()
        stands = wait(lambda: frozen(eid), 24)
        facts = {"within 24": stands is not None, "shown": shown(eid), "heard": heard()}
        lock.run(2)
        a.absorb()
        facts.update({"activities": dump(eid).get("activities"), "memories": memories(eid, {"attack_target"})})
        # (Which way it had turned by then is drawn: that it does not turn any more is compared.)
        way = walked(tag, 6)
        facts.update({f"then {key}": value and (value[0], value[1], value[3]) for key, value in way.items()})
        facts["turns"] = len({value and value[2] for value in way.values()}) > 1
        out.append(("a creaking that is looked at", facts))
        # (Given its speed for that; from here on it is to stay where it is when it is not seen, too.)
        lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base set 0")
        lock.sync()
        # ---- what stands between them, and hides it or not
        facts = {}
        lo, hi = w((6, 0, -1)), w((6, 3, SIZE))
        for wall in ("glass", "tinted_glass", "white_stained_glass_pane[north=true,south=true]", "iron_bars[north=true,south=true]", "stone",
                     "oak_leaves[persistent=true]", "oak_fence[north=true,south=true]", "soul_sand", "cobweb", "water", "ice", "slime_block",
                     "honey_block", "snow[layers=8]", "powder_snow", "barrier", "short_grass", "chain[axis=x]", "copper_grate", "mangrove_roots"):
            lock.console("fill %d %d %d %d %d %d minecraft:%s" % (*lo, *hi, wall))
            lock.sync()
            lock.run(2)
            a.absorb()
            facts[wall] = "seen" if frozen(eid) else "hidden"
            lock.console("fill %d %d %d %d %d %d minecraft:air" % (*lo, *hi))
            lock.sync()
            lock.run(2)
            a.absorb()
            looks(TO_IT)
        st = asked(tag)
        facts["and stands at"] = st and tuple(st["pos"])
        out.append(("...through something", facts))
        # ---- turned from it by so much
        facts = {}
        for turned in (0, 30, 55, 58, 62, 90):
            looks(TO_IT + turned)
            lock.run(1)
            a.absorb()
            facts[str(turned)] = frozen(eid)
        out.append(("...and looked past it by so many degrees", facts))
        # ---- a pumpkin on
        looks(TO_IT)
        facts = {}
        for name, item in (("with a pumpkin on", "kCarvedPumpkin"), ("without", None)):
            # (Given everything for as long as a creative client takes to put it on: no tick passes.)
            lock.console(f"gamemode creative {name_b}")
            lock.sync()
            b.give(5, item)
            lock.sync()
            lock.console(f"gamemode survival {name_b}")
            lock.sync()
            lock.run(1)
            a.absorb()
            facts[name] = shown(eid)
        out.append(("...from under a pumpkin", facts))
        # ---- B given everything: it is after nobody
        quiet()
        lock.console(f"gamemode creative {name_b}")
        lock.sync()
        lock.run(2)
        a.absorb()
        out.append(("...by one that is given everything", {"shown": shown(eid), "heard": heard(), "memories": memories(eid, {"attack_target"}),
                                                          "activities": dump(eid).get("activities")}))
        # ---- how near one has to be to wake it
        for off in (12.5, 11.5):
            begin("survival")
            eid, tag = summon_even("creaking", gx + 0.5 - off, float(sy), sz + 0.5, STILL)
            looks(TO_IT)
            quiet()
            lock.run(45)
            a.absorb()
            out.append((f"a creaking looked at from {off} blocks", {"shown": shown(eid), "heard": heard()}))
        # ---- it comes when nobody looks, tick by tick, to the tick it hits in - and is held on its way by a look
        begin("survival")
        eid, tag = summon_even("creaking", sx + 0.5, float(sy), sz + 0.5, STILL)
        looks(TO_IT)
        wait(lambda: frozen(eid), 24)
        # (Until the sensors that see have had their turns: whom it may go for is what they found.)
        lock.run(45)
        looks(AWAY)
        quiet()
        facts = {"fights within 5": wait(lambda: "fight" in (dump(eid).get("activities") or []), 5) is not None}
        lock.run(5)
        a.absorb()
        facts["memories"] = memories(eid)
        facts.update(walked(tag, 14))
        looks(TO_IT)
        facts.update({f"looked at: {key}": value for key, value in walked(tag, 4).items()})
        out.append(("a creaking comes, and is looked at", facts))
        looks(AWAY)
        whole = b.health
        quiet()
        # (Idle for as long as it is looked at, it may have thought of a stroll - that is drawn - and turn about before it comes:
        # its way is not compared here, nor how long it takes.)
        facts = {"hits within 90": "until" in walked(tag, 90, lambda: b.health is not None and whole is not None and b.health < whole)}
        facts.update({"hits for": whole and b.health and whole - b.health, "heard": heard(), "shown": (eid, 4) in a.events,
                      "memories": memories(eid, {"attack_target", "attack_cooling_down"})})
        out.append(("...and comes on, and hits", facts))
        # ---- hit, with no heart that would bear it
        begin("survival", at=(4, 0, 8))
        eid, tag = summon_even("creaking", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(2)
        a.absorb()
        quiet()
        hits(eid)
        lock.run(1)
        a.absorb()
        facts = {"shown": shown(eid), "events": sorted(event for who, event in a.events if who == eid), "heard": heard()}
        facts["gone after"] = wait(lambda: eid not in a.mobs, 25)
        facts["orbs"] = len(new_of("kExperienceOrb", 0))
        out.append(("a creaking that is hit", facts))

        # ================================================================ one of the heart's
        begin("survival", at=(4, 0, 8))
        eid, tag = bound(sx + 0.5, sz + 0.5)
        lock.run(30)
        a.absorb()
        facts = {"heart": state(), "shown": shown(eid), "home": of_tag(tag, "home_pos") is not None, "signal": signal(),
                 "tells the heart": (answer(f"data get block {hx} {hy} {hz} creaking") or "")[:3]}
        out.append(("a creaking and its heart", facts))
        quiet()
        hits(eid)
        clumps = heard().get("kBlockResinPlace", 0)
        facts = {"events": sorted(event for who, event in a.events if who == eid), "trails": len(a.trails),
                 "of": sorted({(colour, *loud) for _, _, colour, ticks, *loud in a.trails}),
                 "take": all(10 <= ticks < 50 for _, _, _, ticks, *_ in a.trails), "clumps": clumps in (2, 3), "health": of_tag(tag, "Health"),
                 "sway": heard().get("kEntityCreakingSway")}
        grown = sum(CLUMP - 127 <= a.block(x, y, z) <= CLUMP for x in range(hx - 2, hx + 3) for y in range(hy - 2, hy + 3)
                    for z in range(hz - 2, hz + 3))
        facts["resin grows"] = 1 <= grown <= clumps
        quiet()
        hits(eid)
        facts["again at once"] = (sorted(event for who, event in a.events if who == eid), len(a.trails), heard())
        for ticks in (7, 1, 42, 60):
            lock.run(ticks)
            a.absorb()
            facts[f"{ticks} more"] = (len(a.trails), sorted((colour, sum(t[2] == colour for t in a.trails)) for colour in {t[2] for t in a.trails}),
                                      heard())
        out.append(("a creaking of a heart's is hit", facts))
        # ---- what else does it no harm, and what does
        facts = {}
        lock.run(110)       # (B is forgotten)
        for kind in ("generic", "fall", "in_fire", "lava", "drown", "cactus", "magic", "freeze", "starve", "sonic_boom", "explosion", "in_wall"):
            quiet()
            facts[kind] = (answer(f"damage @e[tag={tag},limit=1] 3 minecraft:{kind}"), len(a.events))
            a.absorb()
        lock.console(f'summon minecraft:zombie {sx + 0.5!r} {sy} {sz + 3.5!r} {{Tags:["mp","foe"],PersistenceRequired:1b,NoAI:1b}}')
        lock.run(1)
        for by in ("@e[tag=foe,limit=1]", name_b):
            quiet()
            said = answer(f"damage @e[tag={tag},limit=1] 3 minecraft:mob_attack by {by}")
            a.absorb()
            facts["by the zombie" if "foe" in by else "by B"] = (said, sorted(event for who, event in a.events if who == eid), len(a.trails),
                                                                 undrawn(heard()))
            lock.run(10)
            a.absorb()
        facts["health"] = of_tag(tag, "Health")
        quiet()
        facts["out of the world"] = (answer(f"damage @e[tag={tag},limit=1] 3 minecraft:out_of_world"), None)
        lock.run(1)
        a.absorb()
        facts["then"] = (shown(eid), heard())
        facts["gone after"] = wait(lambda: eid not in a.mobs, 25)
        out.append(("what hurts it, and what not", facts))
        # ---- in fire and in lava: it does not burn
        begin()
        eid, tag = bound(sx + 0.5, sz + 0.5)
        lock.console(f"setblock {sx} {sy} {sz} minecraft:lava")
        lock.run(25)
        a.absorb()
        out.append(("in lava", {"fire": of_tag(tag, "Fire"), "shown": shown(eid), "health": of_tag(tag, "Health")}))
        # ---- what a comparator reads, by how far it is
        begin()
        eid, tag = bound(hx + 1.5, hz + 0.5, more=",NoAI:1b,NoGravity:1b")
        facts = {}
        for off in (1.0, 2.0, 2.2, 6.0, 9.7, 16.0, 21.4, 28.0, 31.9, 32.1, 33.9):
            lock.console(f"tp @e[tag={tag}] {hx + 0.5 + off!r} {hy} {hz + 0.5!r}")
            lock.sync()
            lock.run(4)
            a.absorb()
            facts[str(off)] = signal()
        out.append(("a comparator by how far it is", facts))
        # ---- too far: it falls to pieces, though it is to stay
        lock.run(30)
        a.absorb()
        # (It is out of A's view by now: the heart is asked whether it still has it, and the game whether it is there.)
        holds = lambda: (answer(f"data get block {hx} {hy} {hz} creaking") or "")[:3]      # noqa: E731
        facts = {"at 33.9": (holds(), of_tag(tag, "home_pos") is not None)}
        lock.console(f"tp @e[tag={tag}] {hx + 0.5!r} {hy + 34.1!r} {hz + 0.5!r}")
        quiet()
        lock.sync()
        facts["let go within 27"] = wait(lambda: holds() != "[I;", 27) is not None
        facts["then"] = (answer(f"data get block {hx} {hy} {hz} creaking"), of_tag(tag, "home_pos"))
        out.append(("too far from its heart", facts))
        # ---- by day: one that is to stay stays (what goes is below: one that a heart has made)
        begin(time=6000)
        eid, tag = bound(sx + 0.5, sz + 0.5)
        lock.run(60)
        a.absorb()
        out.append(("by day", {"stays": eid in a.mobs, "heart": state(), "signal": signal()}))
        # ---- a player stands in it
        begin("creative", at=(4, 0, 4))
        eid, tag = bound(sx + 0.5, sz + 0.5, STILL)
        for dx, dz in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            lock.console(f"fill {sx + dx} {sy} {sz + dz} {sx + dx} {sy + 2} {sz + dz} minecraft:stone")
        lock.run(25)
        lock.console(f"tp {name_b} {sx + 0.5!r} {sy} {sz + 0.5!r} 0 0")
        lock.sync()
        lock.run(80)        # (four times it looks, at the most: 22 to 26 ticks each)
        a.absorb()
        facts = {"after 80": eid in a.mobs}
        facts["within 60 more"] = wait(lambda: eid not in a.mobs, 60) is not None
        out.append(("a player stands in it", facts))
        # ---- its heart broken by a player; by a command; blown up; a log of it gone
        for name, how, block in (("a player breaks its heart", None, ""), ("...one that a tree was grown with", None, "[natural=true]"),
                                 ("a command takes its heart", f"setblock {hx} {hy} {hz} minecraft:air", ""),
                                 ("a command destroys its heart", f"setblock {hx} {hy} {hz} minecraft:air destroy", "[natural=true]"),
                                 ("a command puts another there", f"setblock {hx} {hy} {hz} minecraft:creaking_heart[natural=true]", ""),
                                 ("an explosion takes its heart", f"summon tnt {hx + 1.5!r} {hy} {hz + 0.5!r} {{fuse:1s}}", "[natural=true]"),
                                 ("a piston pushes its heart", "piston", "")):
            begin("creative", at=(8, 0, 9))
            eid, tag = bound(sx + 0.5, sz + 0.5, block=block)
            lock.run(30)
            a.absorb()
            known = len(a.added)
            quiet()
            if how is None:
                b.c.send("player_action", mc.varint(0) + mc.pack_block_pos(hx, hy, hz) + bytes([1]) + mc.varint(1))
            elif how == "piston":
                lock.console(f"setblock {hx - 1} {hy} {hz} minecraft:piston[facing=east]")
                lock.console(f"setblock {hx - 2} {hy} {hz} minecraft:redstone_block")
            else:
                lock.console(how)
            lock.sync()
            lock.run(4)
            a.absorb()
            facts = {"heart": state(), "there": eid in a.mobs, "shown": shown(eid), "heard": heard(),
                     "events": sorted(event for who, event in a.events if who == eid), "orbs": len(new_of("kExperienceOrb", known))}
            facts["gone after"] = wait(lambda: eid not in a.mobs, 60) if eid in a.mobs else None
            facts.update({"crumbs": a.crumbs[:], "heard then": heard()})
            out.append((name, facts))
        begin()
        eid, tag = bound(sx + 0.5, sz + 0.5)
        lock.run(30)
        lock.console(f"setblock {hx} {hy + 1} {hz} minecraft:air")
        lock.run(60)
        a.absorb()
        out.append(("a log of its heart gone", {"heart": state(), "there": eid in a.mobs, "signal": signal()}))
        # ---- one whose home holds no heart, or another's
        begin()
        eid, tag = summon_even("creaking", sx + 0.5, float(sy), sz + 0.5, STILL + f",home_pos:[I;{hx},{hy},{hz}]")
        quiet()
        lock.run(1)
        a.absorb()
        facts = {"shown": shown(eid), "heard": heard()}
        facts["gone after"] = wait(lambda: eid not in a.mobs, 25)
        facts["events"] = sorted(event for who, event in a.events if who == eid)
        out.append(("a creaking with no heart at its home", facts))

        # ================================================================ the heart by itself
        # (It makes none where no monster spawns by itself: the rule this probe turns off is on for these steps.)
        lock.console("gamerule minecraft:spawn_mobs true")
        # ---- it makes one: near it, by night, for whoever is within thirty-two blocks
        begin()
        heart(block="[natural=true]")
        known = len(a.added)
        quiet()
        made = wait(lambda: bool(new_of("kCreaking", known)), 80)
        ones = new_of("kCreaking", known)
        facts = {"within 80": made is not None, "how many": len(ones), "heart": state()}
        if ones:
            (kind, (x, y, z)), one = a.mobs[ones[0]], "@e[type=creaking,tag=!mp,limit=1]"
            facts.update({"near": abs(x - hx - 0.5) <= 16 and abs(z - hz - 0.5) <= 16, "on the ground": y == sy, "shown": shown(ones[0]),
                          # (Its own sound is where it is, which is drawn: heard for sixteen blocks.)
                          "heard": {key: n for key, n in heard().items() if key != "kEntityCreakingSpawn"},
                          "is heard itself, if near": heard().get("kEntityCreakingSpawn", 0) == (math.dist((x, y, z), a.pos) < 16.0),
                          "events": sorted(event for who, event in a.events if who == ones[0]),
                          "stays": query(one, "PersistenceRequired")})
            ints = "[I; %d, %d, %d, %d]" % struct.unpack(">iiii", a.uuids[ones[0]])
            facts["the heart's"] = answer(f"data get block {hx} {hy} {hz} creaking") == ints
        lock.run(60)
        a.absorb()
        facts["and no more"] = len(new_of("kCreaking", known))
        out.append(("a heart makes a creaking", facts))
        lock.console("time set 6000")
        lock.console("tp @e[type=creaking] %r %d %r" % (hx + 0.5, sy, hz - 3.5))
        lock.sync()
        quiet()
        facts = {"within 27": wait(lambda: not new_of("kCreaking", known), 27) is not None}
        lock.run(1)
        a.absorb()
        facts.update({"heard": heard(), "crumbs": a.crumbs[:], "heart": state(), "signal": signal(),
                      "events": sorted(event for who, event in a.events if ones and who == ones[0]),
                      "the heart's": answer(f"data get block {hx} {hy} {hz} creaking")})
        out.append(("...and in the morning it goes", facts))
        for name, setup in (("...not on peaceful", "difficulty peaceful"), ("...not by day", "time set 6000")):
            begin()
            lock.console(setup)
            heart()
            known = len(a.added)
            lock.run(80)
            a.absorb()
            out.append((name, {"how many": len(new_of("kCreaking", known)), "heart": state(), "signal": signal()}))
            lock.console("difficulty normal")
        lock.console("gamerule minecraft:spawn_mobs false")
        lock.console("gamerule minecraft:natural_health_regeneration true")
        begin()
        heart()
        known = len(a.added)
        lock.run(80)
        a.absorb()
        out.append(("...not where nothing spawns by itself", {"how many": len(new_of("kCreaking", known)), "heart": state()}))
        begin()
        lock.console("time set 1000")
        lock.console("difficulty peaceful")
        return out

    def end_part() -> list:
        """An enderman, step by step: (name, {fact: value}). What a draw decides - where a teleport takes it, which
        block it takes up, when it puts one down - is compared as whether it happened, or counted."""
        out = []
        ints = struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name_b)))
        HURT = ",OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % ints
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        TRAIL = 2018        # the level event of an enderman's teleport, from where it stood
        (sx, sy, sz), (gx, gy, gz) = w(START), w(GOAL)

        def begin(mode: str, time: int = 18000) -> None:
            """A plot with nothing on it, B whole again at its end of it - its back to the other end -, by night
            unless the step says."""
            away()
            clear_plot()
            lock.console(f"time set {time}")
            lock.console(f"gamemode creative {name_b}")
            lock.console(f"effect clear {name_b}")
            lock.console(f"tp {name_b} {gx + 0.5!r} {gy} {gz + 0.5!r} -90 0")
            lock.console(f"gamemode {mode} {name_b}")
            if mode == "survival":
                lock.console(f"effect give {name_b} minecraft:instant_health 1 20 true")
                lock.console(f"effect give {name_b} minecraft:saturation 1 20 true")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()

        def flag(eid: int, key: str):
            return a.data.get(eid, {}).get(ENDERMAN_DATA[key])

        def stare(x: float, y: float, z: float) -> None:
            """B, at its end of the plot, looks at the eyes of an enderman that stands there (2.55 up; its own are
            1.62 up). By the console: what `facing` would do a client does for itself."""
            dx, dy, dz = x - (gx + 0.5), y + 2.55 - (gy + 1.62), z - (gz + 0.5)
            yaw = math.degrees(math.atan2(-dx, dz))
            pitch = -math.degrees(math.atan2(dy, math.hypot(dx, dz)))
            lock.console(f"tp {name_b} {gx + 0.5!r} {gy} {gz + 0.5!r} {yaw!r} {pitch!r}")
            lock.sync()

        def goals(eid: int) -> list:
            return [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []]

        def answer(command: str, key: str) -> str | None:
            mark = len(a.log)
            a.c.send("chat_command", mc.mc_str(command))
            lock.sync()
            for kind, data in a.log[mark:]:
                if kind == "system_chat":
                    said = mc.Reader(bytes.fromhex(data)).nbt()
                    if isinstance(said, dict) and said.get("translate") == key:
                        last = said["with"][-1]
                        return _plain(last) if isinstance(last, (str, dict)) else repr(float(last))
            return None

        def speed(tag: str) -> str | None:
            return answer(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed get", "commands.attribute.value.get.success")

        def shown(eid: int) -> dict:
            return {"creepy": flag(eid, "kCreepy"), "stared at": flag(eid, "kStaredAt"), "carries": flag(eid, "kCarryState")}

        def anger(tag: str) -> dict:
            end = of_tag(tag, "anger_end_time")
            return {"angry at": of_tag(tag, "angry_at"), "angry until": end if end in (None, "-1L") else "later"}

        def walked(tag: str, ticks: int, to_the_hit: bool = False) -> dict:
            """Tick by tick: where it is, how fast, how its body is turned, whether it stands - and the ticks B was
            told it has less health in, with what the first took (no further than that one, `to_the_hit`), and how that
            threw B - from a block off or more: what has touched B before has pushed it."""
            states, health = [], []
            b.absorb()
            had, told = b.health, len(b.thrown)
            for tick in range(1, ticks + 1):
                lock.run(1)
                states.append(asked(tag))
                b.absorb()
                if b.health is not None and had is not None and b.health < had:
                    health.append((tick, had - b.health) if not health else tick)
                    if to_the_hit:
                        break
                had = b.health
            facts = {f"tick {i + 1}": st and (tuple(st["pos"]), tuple(st["vel"]), tuple(st["rot"]), st["ground"])
                     for i, st in enumerate(states)}
            facts["B is hit"] = health
            hit = states[health[0][0] - 1] if health else None
            if hit:
                place = [float(v) for v in re.findall(r"-?[0-9.]+(?:E-?[0-9]+)?(?=d)", query(name_b, "Pos") or "")]
                b.absorb()
                if len(place) == 3 and max(abs(hit["pos"][i] - place[i]) for i in (0, 2)) >= 1.0:
                    facts["B is thrown"] = first_throw(b, b.entity_id, told)
            return facts

        def went(eid: int, tag: str, since: int, start: tuple) -> dict:
            """A teleport, as it was shown: the trail from where it stood - which says how far it went, in blocks, each
            within 127 -, the puff (entity event 46), and that it is elsewhere."""
            a.absorb()
            st = asked(tag)
            trails = [(pos, data) for kind, pos, data in a.level_events[since:] if kind == TRAIL]
            facts = {"trails": len(trails) > 0, "puffs": (eid, 46) in a.events, "elsewhere": bool(st) and tuple(st["pos"]) != start}
            if trails and st and len(trails) == 1:
                pos, data = trails[0]
                want = tuple(max(-127, min(127, math.floor(v) - p)) + 127 for v, p in zip(st["pos"], pos))
                facts["the trail leads to it"] = (data >> 16 & 255, data >> 8 & 255, data & 255) == want
            return facts

        lock.console("difficulty normal")
        lock.console("weather clear")
        lock.run(40)
        # ================================================================ an enderman, and nobody it may be after
        begin("creative")
        eid, tag = summon_even("enderman", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(4)
        a.absorb()
        out.append(("an enderman", {"goals": goals(eid), **shown(eid), **anger(tag), "speed": speed(tag),
                                    "its block": of_tag(tag, "carriedBlockState")}))
        # ---- B stares at it from nine blocks: it is after B three looks later - creepy, faster - and stands, turned
        # to B, for as long as B stares
        begin("survival")
        eid, tag = summon_even("enderman", sx + 0.5, float(sy), sz + 0.5, STILL)
        stare(sx + 0.5, float(sy), sz + 0.5)
        ticks = None
        for tick in range(1, 31):
            lock.run(1)
            a.absorb()
            if flag(eid, "kCreepy"):
                ticks = tick
                break
        facts = {"creepy in tick": ticks, **shown(eid), "speed": speed(tag),
                 "freezes": "EndermanFreezeWhenLookedAt" in running(eid), "looks for it": "EndermanLookForPlayerGoal" in running(eid)}
        # (Where it stands, tick by tick - not how it is turned: nothing of what runs has the LOOK flag, and a draw
        # has it look at A, or about.)
        facts.update({key: st and (st[0], st[1], st[3]) if key.startswith("tick") else st for key, st in walked(tag, 20).items()})
        facts.update(anger(tag))
        out.append(("an enderman that is stared at", facts))
        # ---- B looks away: it comes (as fast as the 0.15 of its anger make one that had no speed) and hits
        lock.console(f"tp {name_b} {gx + 0.5!r} {gy} {gz + 0.5!r} -90 0")
        lock.sync()
        facts = {key: st and (st[0], st[1], st[2][0], st[3]) if key.startswith("tick") else st
                 for key, st in walked(tag, 260, to_the_hit=True).items()}
        a.absorb()
        facts.update(shown(eid))
        out.append(("...and no more: it comes", facts))
        # ---- ...and lets be who has become somebody it may not be after: at ease, angry at nobody
        lock.console(f"gamemode creative {name_b}")
        lock.run(6)
        a.absorb()
        out.append(("its target has everything", {**shown(eid), **anger(tag), "speed": speed(tag),
                                                  "attacks": "MeleeAttackGoal" in running(eid)}))
        # ---- one that B hurt: it is after B at once, loses it to the goal that looks for players - which says it
        # was stared at -, has it again three looks later, and comes: tick by tick
        # (Its body's turn alone: while nothing of it has the LOOK flag, a draw has it look at B. And while it has
        # no target - twenty ticks, until its attack looks again - a draw may have it stroll off, one time in seven:
        # that is no recording, and the step is played again.)
        for _ in range(12):
            begin("survival")
            eid, tag = summon_even("enderman", sx + 0.5, float(sy), sz + 0.5, HURT)
            strolled = a.started.get((eid, "WaterAvoidingRandomStrollGoal"), 0)
            facts = {key: st and (st[0], st[1], st[2][0], st[3]) if key.startswith("tick") else st
                     for key, st in walked(tag, 120, to_the_hit=True).items()}
            a.absorb()
            if a.started.get((eid, "WaterAvoidingRandomStrollGoal"), 0) == strolled:
                break
        facts.update(shown(eid))
        facts.update(anger(tag))
        facts["speed"] = speed(tag)
        out.append(("an enderman that was hurt", facts))
        # ---- B dies: it is forgiven (the game rule forgive_dead_players, as it is made)
        lock.console(f"kill {name_b}")
        lock.run(4)
        a.absorb()
        out.append(("its target died", {**shown(eid), **anger(tag)}))
        b.c.send("client_command", mc.varint(0))
        lock.sync()
        lock.run(2)
        b.absorb()
        # ---- an endermite it sees: it is after it (one look in ten)
        begin("creative")
        eid, tag = summon_even("enderman", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.console(f'summon minecraft:endermite {sx + 4.5!r} {float(sy)!r} {sz + 0.5!r} {{Tags:["mp"],PersistenceRequired:1b,NoAI:1b}}')
        lock.sync()
        for _ in range(20):
            lock.run(10)
            a.absorb()
            if flag(eid, "kCreepy"):
                break
        # (Its anger is its next tick's: Enderman.aiStep asks whom it is after before its goals have their turn.)
        lock.run(2)
        angry = anger(tag)      # (at an endermite: a UUID of its own on either server)
        out.append(("an enderman and an endermite", {**shown(eid), "angry": angry["angry at"] is not None,
                                                     "angry until": angry["angry until"]}))
        # ---- stared at from three blocks: it is elsewhere
        begin("survival")
        x, z = gx - 3 + 0.5, gz + 0.5
        eid, tag = summon_even("enderman", x, float(gy), z, STILL)
        stare(x, float(gy), z)
        a.absorb()
        since = len(a.level_events)
        for _ in range(60):
            lock.run(1)
            a.absorb()
            if any(kind == TRAIL for kind, _, _ in a.level_events[since:]):
                break
        lock.console(f"gamemode creative {name_b}")     # (...and stays where it went)
        lock.run(1)
        out.append(("an enderman that is stared at from three blocks", went(eid, tag, since, (x, float(gy), z))))
        # ---- an arrow: it is not hit - elsewhere, unhurt
        begin("creative")
        x, z = sx + 0.5, sz + 0.5
        eid, tag = summon_even("enderman", x, float(sy), z, STILL)
        lock.run(2)
        a.absorb()
        since = len(a.level_events)
        lock.console(f"summon minecraft:arrow {x!r} {sy + 5.0!r} {z!r} {{Tags:[\"mp\"],Motion:[0.0d,-1.0d,0.0d]}}")
        lock.run(12)
        facts = went(eid, tag, since, (x, float(sy), z))
        facts["health"] = of_tag(tag, "Health")
        out.append(("an arrow at an enderman", facts))
        # ---- water: it hurts, and sends it elsewhere
        begin("creative")
        eid, tag = summon_even("enderman", x, float(sy), z, STILL)
        lock.run(2)
        a.absorb()
        since = len(a.level_events)
        lock.console(f"setblock {at(START)} minecraft:water")
        lock.run(16)
        facts = went(eid, tag, since, (x, float(sy), z))
        facts.pop("the trail leads to it", None)    # (it may have gone more than once)
        facts["health"] = of_tag(tag, "Health")
        out.append(("an enderman in water", facts))
        # ---- the block it carries: shown, kept, and what it leaves when it dies - as a silk touch takes it
        begin("creative")
        eid, tag = summon_even("enderman", x, float(sy), z, STILL + ',carriedBlockState:"minecraft:grass_block"')
        other, other_tag = summon_even("enderman", x, float(sy), z + 3.0,
                                       STILL + ',carriedBlockState:{id:"minecraft:oak_stairs",properties:{facing:"east",half:"top"}}')
        lock.run(2)
        a.absorb()
        facts = {"carries": flag(eid, "kCarryState"), "its block": of_tag(tag, "carriedBlockState"),
                 "the other carries": flag(other, "kCarryState"), "the other's block": of_tag(other_tag, "carriedBlockState")}
        known = len(a.added)
        lock.console(f"kill @e[tag={tag}]")
        lock.run(25)
        a.absorb()
        facts["leaves grass"] = "kGrassBlock" in items_of(known)
        out.append(("an enderman that carries a block", facts))
        # ---- twenty-five in holes of a floor of dirt: each takes up a block beside it (one look in ten, at one
        # block near it), and a block is gone for each that carries one
        begin("creative")
        lock.console(f"fill {at((0, 0, 0))} {at((SIZE - 1, 0, SIZE - 1))} minecraft:dirt")
        spots = [(1 + 3 * i, 0, 1 + 3 * j) for i in range(5) for j in range(5)]
        known = len(a.added)
        for i, spot in enumerate(spots):
            hx, hy, hz = w(spot)
            lock.console(f"setblock {at(spot)} minecraft:air")
            lock.console(f'summon minecraft:enderman {hx + 0.5!r} {float(hy)!r} {hz + 0.5!r} {{Tags:["mp","et{i}"],PersistenceRequired:1b{STILL}}}')
        lock.sync()
        a.absorb()
        herd = new_of("kEnderman", known)
        lock.run(300)
        a.absorb()
        carried = [flag(eid, "kCarryState") for eid in herd]
        air = sum(1 for lx in range(SIZE) for lz in range(SIZE) if a.block(*w((lx, 0, lz))) == 0)
        out.append(("twenty-five endermen among dirt", {"endermen": len(herd), "carry": sum(1 for c in carried if c),
                                                       "what": sorted({c for c in carried if c}), "blocks gone": air > len(spots)}))
        # ---- by day, twenty-five that carry stone: some put it down (one look in a thousand); none goes anywhere
        # until it has had six hundred ticks - then most do, but one under a roof
        begin("creative", time=6000)
        lock.console(f"fill {at((14, 4, 14))} {at((15, 4, 15))} minecraft:stone")
        rx, ry, rz = w((15, 0, 15))
        roofed, roofed_tag = summon_even("enderman", rx + 0.5, float(ry), rz + 0.5, STILL)
        for i, spot in enumerate(spots):
            hx, hy, hz = w(spot)
            lock.console(f'summon minecraft:enderman {hx + 0.5!r} {float(hy)!r} {hz + 0.5!r} '
                         f'{{Tags:["mp","es{i}"],PersistenceRequired:1b{STILL},carriedBlockState:"minecraft:stone"}}')
        lock.sync()
        a.absorb()
        since = len(a.level_events)
        lock.run(590)
        a.absorb()
        stone = mc.BLOCK["kStone"]
        facts = {"put down": sum(1 for lx in range(-1, SIZE + 1) for lz in range(-1, SIZE + 1) for ly in (0, 1)
                                 if a.block(*w((lx, ly, lz))) == stone),
                 "trails before": sum(1 for kind, _, _ in a.level_events[since:] if kind == TRAIL)}
        lock.run(200)
        a.absorb()
        st = asked(roofed_tag)
        facts["most went"] = len({pos for kind, pos, _ in a.level_events[since:] if kind == TRAIL}) >= 15
        facts["the one under a roof"] = st and tuple(st["pos"])
        out.append(("endermen by day", facts))
        # ================================================================ a shulker
        SD = mc.SHULKER_DATA
        MOVED = 2016        # the level event of a shulker that is elsewhere, from where it sat

        def armor(tag: str) -> str | None:
            return answer(f"attribute @e[tag={tag},limit=1] minecraft:armor get", "commands.attribute.value.get.success")

        def peek(eid: int):
            return a.data.get(eid, {}).get(SD["kPeek"]) or 0

        def until(what, ticks: int):
            """Tick by tick until `what` says so: the tick it did in, or None."""
            for tick in range(1, ticks + 1):
                lock.run(1)
                a.absorb()
                b.absorb()
                if what():
                    return tick
            return None

        def layers() -> None:
            """Two floors of glass over the plot: more places for a shulker to go to than the ground alone."""
            lock.console(f"fill {at((-1, 3, -1))} {at((SIZE, 3, SIZE))} minecraft:glass")
            lock.console(f"fill {at((-1, 6, -1))} {at((SIZE, 6, SIZE))} minecraft:glass")

        # ---- made off the middle of a block, it is in the middle of one; it has no armor until it has shut once
        begin("creative")
        hx, hy, hz = w((5, 0, 5))
        eid, tag = summon_even("shulker", hx + 0.3, hy + 0.2, hz + 0.9)
        lock.run(2)
        a.absorb()
        st = asked(tag)
        out.append(("a shulker is made", {
            "where": st and tuple(st["pos"]), "moves": st and tuple(st["vel"]), "turned": st and tuple(st["rot"]),
            "on the ground": st and st["ground"], "face": of_tag(tag, "AttachFace"), "color": of_tag(tag, "Color"),
            # (It may have begun to peek: one look in twenty.)
            "peek": of_tag(tag, "Peek") in ("0b", "30b"), "health": of_tag(tag, "Health"), "armor": armor(tag),
            "shown": (a.data.get(eid, {}).get(SD["kAttachFace"]), a.data.get(eid, {}).get(SD["kColor"]))}))
        # ---- in the air beside a block it sits on that block's face; with the block gone it is elsewhere - on the
        # ground, which is all there is - and seen to go
        begin("creative")
        hx, hy, hz = w((5, 3, 5))
        lock.console(f"setblock {at((5, 3, 4))} minecraft:stone")
        eid, tag = summon_even("shulker", hx + 0.5, float(hy), hz + 0.5, ",Color:3b")
        lock.run(3)
        a.absorb()
        st = asked(tag)
        facts = {"where": st and tuple(st["pos"]), "face": of_tag(tag, "AttachFace"), "color": of_tag(tag, "Color"),
                 "shown": (a.data.get(eid, {}).get(SD["kAttachFace"]), a.data.get(eid, {}).get(SD["kColor"]))}
        since, heard = len(a.level_events), len(a.sounds)
        lock.console(f"setblock {at((5, 3, 4))} minecraft:air")
        went_after = until(lambda: any(kind == MOVED for kind, _, _ in a.level_events[since:]), 200)
        st = asked(tag)
        trails = [(pos, data) for kind, pos, data in a.level_events[since:] if kind == MOVED]
        facts["goes"] = went_after is not None
        facts["heard to"] = mc.SOUND["kEntityShulkerTeleport"] in a.sounds[heard:]
        facts["on the ground"] = bool(st) and st["pos"][1] == float(sy)
        facts["face then"] = of_tag(tag, "AttachFace")
        if trails and st:
            pos, data = trails[0]
            facts["from where it sat"] = pos == (hx, hy, hz)
            facts["the trail leads to it"] = (data >> 16 & 255, data >> 8 & 255, data & 255) == tuple(
                int(math.floor(st["pos"][i])) - (hx, hy, hz)[i] + 8 for i in range(3))
        facts["shown then"] = a.data.get(eid, {}).get(SD["kAttachFace"]) or 0
        out.append(("a shulker by a wall, and with nothing to sit on", facts))
        # ---- a player it may be after: it opens wide, and shoots nineteen ticks after it last did (a look at the
        # player may shut it in between: a draw); what it shot finds the player - four points, and it floats - if
        # no turn it takes leads it elsewhere; with nobody to be after it shuts, and its shell is twenty points of armor
        begin("survival")
        eid, tag = summon_even("shulker", sx + 3.5, float(sy), sz + 0.5)
        a.absorb()
        heard, known = len(a.sounds), len(a.added)
        opened, shot, before = None, None, peek(eid)
        for tick in range(1, 601):
            lock.run(1)
            a.absorb()
            if peek(eid) == 100 and before != 100:
                opened = tick
            before = peek(eid)
            if new_of("kShulkerBullet", known):
                shot = tick
                break
        facts = {"opens": opened is not None, "heard to open": mc.SOUND["kEntityShulkerOpen"] in a.sounds[heard:],
                 "shoots": shot is not None, "after it opened": shot and opened and shot - opened,
                 "attacks": "ShulkerAttackGoal" in running(eid), "armor open": armor(tag),
                 "heard to shoot": mc.SOUND["kEntityShulkerShoot"] in a.sounds[heard:]}
        b.absorb()
        had = b.health
        hit = until(lambda: b.health is not None and had is not None and b.health < had, 1200)
        facts["B is hit"] = hit is not None and had - b.health
        facts["B floats"] = "minecraft:levitation" in (query(name_b, "active_effects") or "")
        until(lambda: peek(eid) == 100, 400)
        lock.console(f"gamemode creative {name_b}")
        heard = len(a.sounds)
        shut = until(lambda: peek(eid) == 0, 200)
        facts["shuts"] = shut is not None
        facts["heard to shut"] = mc.SOUND["kEntityShulkerClose"] in a.sounds[heard:]
        facts["armor shut"] = armor(tag)
        out.append(("a shulker and a player", facts))
        # ---- where it looks, by the face it sits on: its head turns about the line out of that face, towards whom
        # it is after (a floor, a ceiling, the four walls - from the east wall the player stands on its other side)
        facts = {}
        for face, off in enumerate(((0, -1, 0), (0, 1, 0), (0, 0, -1), (0, 0, 1), (-1, 0, 0), (1, 0, 0))):
            begin("survival")
            if face == 5:
                lock.console("tp %s %r %d %r 90 0" % (name_b, sx + 1.5, sy, sz - 3.5))
            hx, hy, hz = w((7, 3, 6))
            lock.console(f"setblock {at((7 + off[0], 3 + off[1], 6 + off[2]))} minecraft:stone")
            head = None
            for _ in range(6):
                eid, tag = summon_even("shulker", hx + 0.5, float(hy), hz + 0.5)
                if until(lambda: peek(eid) == 100, 300) is not None:
                    lock.run(2)
                    a.absorb()
                    if "ShulkerAttackGoal" in running(eid):
                        head = a.heads.get(eid)
                        break
                lock.console(f"tp @e[tag={tag}] {ox} -300 {oz}")
            facts[f"on face {face}"] = (of_tag(tag, "AttachFace"), head)
        out.append(("where a shulker looks", facts))
        # ---- ...and at whose eyes: on a wall its head turns by how high they are, a calf's lower than a cow's (one that
        # hit it; nobody else within its eight blocks, where it looks at a player now and then)
        facts = {}
        for name, age in (("a calf", -24000), ("a cow", 0)):
            begin("creative")
            lock.console("tp %s %r %d %r" % (name_b, *park))
            hx, hy, hz = w((10, 3, 6))
            lock.console(f"setblock {at((10, 3, 5))} minecraft:stone")
            _, by = summon_even("cow", hx + 3.5, float(hy), hz + 0.5, f",NoAI:1b,Age:{age}")
            who = [int(v) for v in re.findall(r"-?\d+", (of_tag(by, "UUID") or "").replace("I;", ""))]
            eid, tag = summon_even("shulker", hx + 0.5, float(hy), hz + 0.5, ",AttachFace:2b,ticks_since_last_hurt_by_mob:1,"
                                   "last_hurt_by_mob:[I;%d,%d,%d,%d]" % tuple(who))
            lock.run(10)
            a.absorb()
            facts[name] = (of_tag(tag, "AttachFace"), "ShulkerAttackGoal" in running(eid), a.heads.get(eid))
        out.append(("where a shulker looks at a young one", facts))
        # ---- shut, a blow takes little of it (its shell) and an arrow nothing; under half its health a blow sends
        # it elsewhere, one time in four
        begin("creative")
        layers()
        # (Made a little open: it has its shell from when it first shuts. And it opens a little now and then: a
        # blow as soon as it is shut.)
        eid, tag = summon_even("shulker", sx + 3.5, float(sy), sz + 0.5, ",Peek:30b")
        lock.console(f"tp {name_b} {sx + 5.5!r} {sy} {sz + 0.5!r} 90 0")
        lock.sync()
        lock.run(2)
        a.absorb()
        until(lambda: peek(eid) == 0, 600)
        heard = len(a.sounds)
        b.c.send("attack", mc.varint(eid))
        b.c.send("punch", b"")
        lock.sync()
        lock.run(1)
        a.absorb()
        facts = {"health after a blow": of_tag(tag, "Health"), "heard": mc.SOUND["kEntityShulkerHurtClosed"] in a.sounds[heard:],
                 "not as one that is open": mc.SOUND["kEntityShulkerHurt"] not in a.sounds[heard:]}
        until(lambda: peek(eid) == 0, 200)
        lock.console(f'summon minecraft:arrow {sx + 3.5!r} {sy + 1.4!r} {sz + 0.5!r} {{Tags:["mp"],Motion:[0.0d,-1.0d,0.0d]}}')
        lock.run(3)
        facts["health after an arrow"] = of_tag(tag, "Health")
        # (One of two hundred points that has ninety-nine: a blow is a point of one that never shut, and one blow in
        # four sends it off - it is not dead before that.)
        weak, weak_tag = summon_even("shulker", sx + 3.5, float(sy), sz + 2.5,
                                     ',attributes:[{id:"minecraft:max_health",base:200d}],Health:99.0f')
        lock.console(f"tp {name_b} {sx + 5.5!r} {sy} {sz + 2.5!r} 90 0")
        lock.sync()
        lock.run(12)
        a.absorb()
        since = len(a.level_events)
        blows = 0
        while blows < 45 and not any(kind == MOVED for kind, _, _ in a.level_events[since:]):
            b.c.send("attack", mc.varint(weak))
            b.c.send("punch", b"")
            lock.sync()
            lock.run(12)
            a.absorb()
            blows += 1
        facts["hurt badly, it goes"] = any(kind == MOVED for kind, _, _ in a.level_events[since:])
        facts["it lives"] = weak in a.mobs
        out.append(("a shulker that is hurt", facts))
        # ---- what it shoots: after a player it is drawn that way, a fifth of the difference a tick, faster and
        # faster - tick by tick - until it is there; after nobody it falls
        begin("survival")
        tx, ty, tz = sx + 0.5, sy + 1.0, sz + 0.5
        lock.console(f'summon minecraft:shulker_bullet {tx!r} {ty!r} {tz!r} '
                     '{Tags:["mp","sb1"],Target:[I;%d,%d,%d,%d],Steps:1000,TXD:0.15d,TYD:0.0d,TZD:0.0d}' % ints)
        lock.sync()
        a.absorb()
        b.absorb()
        had, known_fx, told = b.health, len(a.particles), len(b.thrown)
        facts = {}
        for tick in range(1, 13):
            lock.run(1)
            st = asked("sb1")
            facts[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), tuple(st["rot"]))
        hit = until(lambda: b.health is not None and had is not None and b.health < had, 120)
        facts["B is hit after"] = hit
        facts["by"] = hit is not None and had - b.health
        # (Thrown the way the bullet flew; and what lifts it from then on has had its first tick of that.)
        lock.sync()
        b.absorb()
        facts["B is thrown"] = first_throw(b, b.entity_id, told)
        facts["B floats"] = "minecraft:levitation" in (query(name_b, "active_effects") or "")
        facts["and it is gone"] = asked("sb1") is None
        out.append(("a bullet after a player", facts))
        begin("creative")
        heard, known_fx = len(a.sounds), len(a.particles)
        lock.console(f'summon minecraft:shulker_bullet {tx!r} {sy + 4.0!r} {tz!r} {{Tags:["mp","sb2"]}}')
        lock.sync()
        facts = {}
        gone = None
        for tick in range(1, 41):
            lock.run(1)
            st = asked("sb2")
            if st is None:
                gone = tick
                break
            facts[f"tick {tick}"] = (tuple(st["pos"]), tuple(st["vel"]), tuple(st["rot"]))
        a.absorb()
        facts["gone after"] = gone
        facts["puffs"] = sum(1 for p in a.particles[known_fx:] if p == mc.PARTICLE["kExplosion"])
        facts["heard"] = mc.SOUND["kEntityShulkerBulletHit"] in a.sounds[heard:]
        out.append(("a bullet after nobody", facts))
        # ---- a blow bursts one; in a peaceful game there is none
        begin("creative")
        known, heard, known_fx = len(a.added), len(a.sounds), len(a.particles)
        lock.console(f'summon minecraft:shulker_bullet {gx - 1.5!r} {gy + 1.0!r} {gz + 0.5!r} {{Tags:["mp","sb3"],NoGravity:1b}}')
        lock.sync()
        a.absorb()
        bullets = new_of("kShulkerBullet", known)
        facts = {"made": len(bullets)}
        if bullets:
            b.c.send("attack", mc.varint(bullets[0]))
            b.c.send("punch", b"")
            lock.sync()
            lock.run(2)
            a.absorb()
        facts["a blow bursts it"] = asked("sb3") is None
        facts["sparks"] = sum(1 for p in a.particles[known_fx:] if p == mc.PARTICLE["kCrit"])
        facts["heard"] = mc.SOUND["kEntityShulkerBulletHurt"] in a.sounds[heard:]
        lock.console(f'summon minecraft:shulker_bullet {tx!r} {sy + 4.0!r} {tz!r} {{Tags:["mp","sb4"]}}')
        lock.console("difficulty peaceful")
        lock.run(2)
        facts["none in peace"] = asked("sb4") is None
        lock.console("difficulty normal")
        out.append(("a bullet is hurt, and a peaceful game", facts))
        # ---- what flies can hit one: an arrow from above bursts it, and is gone with it
        begin("creative")
        heard, known_fx = len(a.sounds), len(a.particles)
        lock.console(f'summon minecraft:shulker_bullet {tx!r} {sy + 2.0!r} {tz!r} {{Tags:["mp","sb6"],NoGravity:1b}}')
        lock.console(f'summon minecraft:arrow {tx!r} {sy + 4.0!r} {tz!r} {{Tags:["mp","sa6"],Motion:[0.0d,-1.0d,0.0d]}}')
        lock.sync()
        facts = {}
        for tick in range(1, 5):
            lock.run(1)
            facts[f"tick {tick}"] = (asked("sb6") is not None, asked("sa6") is not None)
        a.absorb()
        facts["sparks"] = sum(1 for p in a.particles[known_fx:] if p == mc.PARTICLE["kCrit"])
        facts["heard"] = mc.SOUND["kEntityShulkerBulletHurt"] in a.sounds[heard:]
        out.append(("an arrow at a bullet", facts))
        # ---- a bullet turns: its steps up, not along the axis it flew - down, here, to its target's height - and
        # level with its target there, towards it
        begin("survival")
        lock.console(f'summon minecraft:shulker_bullet {gx + 4.5!r} {gy + 1.5!r} {gz + 0.5!r} '
                     '{Tags:["mp","sb5"],Target:[I;%d,%d,%d,%d],Dir:5b,Steps:1,TXD:0.15d,TYD:0.0d,TZD:0.0d}' % ints)
        lock.sync()
        facts = {}
        for tick in range(1, 17):
            lock.run(1)
            text = query("@e[tag=sb5,limit=1]")
            st = text and _state(text)
            way = text and re.search(r"Dir: (-?\d+)b", text)
            facts[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), tuple(st["rot"]), way and way.group(1))
        out.append(("a bullet turns", facts))
        # ---- an open shulker that a bullet hits is elsewhere - if it finds where - and leaves another of its colour
        # where it sat
        facts = {"another": False}
        for _ in range(8):
            begin("creative")
            layers()
            hx, hy, hz = w((7, 0, 7))
            eid, tag = summon_even("shulker", hx + 0.5, float(hy), hz + 0.5, ",Color:5b,Peek:100b")
            own = struct.unpack(">iiii", a.uuids[eid])
            known = len(a.added)
            # (From three blocks off: what flies has a margin about what it may hit that grows for its first eight
            # ticks, faster than a bullet gathers speed - one that begins beside its target is inside that margin
            # before it has crossed it, and flies through.)
            lock.console(f'summon minecraft:shulker_bullet {hx + 3.5!r} {hy + 0.5!r} {hz + 0.5!r} '
                         '{Tags:["mp"],Target:[I;%d,%d,%d,%d],Steps:1000,TXD:-0.15d,TYD:0.0d,TZD:0.0d}' % own)
            lock.run(24)
            a.absorb()
            young = new_of("kShulker", known)
            if young:
                st = asked(tag)
                facts = {"another": True, "of its colour": a.data.get(young[0], {}).get(SD["kColor"]),
                         "where it sat": a.mobs[young[0]][1] == (hx + 0.5, float(hy), hz + 0.5),
                         "the first is elsewhere": bool(st) and tuple(st["pos"]) != (hx + 0.5, float(hy), hz + 0.5),
                         "and was hurt": of_tag(tag, "Health")}
                break
        out.append(("a bullet hits an open shulker", facts))
        # ---- a piston that comes out into the block one is in, and one that pushes a stone there: a block of its own that a piston
        # is moving is not in its way. It is moved on by a block, and goes nowhere - among floors that would let it (a tick in
        # which it thinks its block is filled sends it off nine times in ten)
        begin("creative")
        for floor in (2, 5, 8):
            lock.console(f"fill {at((-1, floor, -1))} {at((SIZE, floor, SIZE))} minecraft:glass")
        lanes = ((5, 7), (10, 6))       # (z, and where the piston is: beside the shulker, or behind a stone)
        pushed = []
        for lz, lx in lanes:
            hx, hy, hz = w((8, 6, lz))
            pushed.append(summon_even("shulker", hx + 0.5, float(hy), hz + 0.5)[1])
            lock.console(f"setblock {at((lx, 6, lz))} minecraft:piston[facing=east]")
        lock.console(f"setblock {at((7, 6, 10))} minecraft:stone")
        lock.run(3)
        a.absorb()
        since, heard = len(a.level_events), len(a.sounds)
        for lz, lx in lanes:
            lock.console(f"setblock {at((lx - 1, 6, lz))} minecraft:redstone_block")
        facts = {}
        for tick in range(1, 6):
            lock.run(1)
            facts[f"tick {tick}"] = [st and tuple(st["pos"]) for st in map(asked, pushed)]
        a.absorb()
        facts.update({"their faces": [of_tag(tag, "AttachFace") for tag in pushed],
                      "what is where they were": [a.block(*w((8, 6, lz))) for lz, _ in lanes],
                      "gone from": [pos for kind, pos, _ in a.level_events[since:] if kind == MOVED],
                      "heard to go": a.sounds[heard:].count(mc.SOUND["kEntityShulkerTeleport"])})
        out.append(("a piston moves two shulkers", facts))
        away()
        return out

    def brain_part() -> list:
        """The mobs that think with a Brain, step by step: (name, {fact: value}). What a draw decides - when a
        sensor has its turn, where a stroll goes - is not compared: a step waits for what must come, and says
        whether it came."""
        out = []
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        (sx, sy, sz), (gx, gy, gz) = w(START), w(GOAL)
        SOUND, STATE = mc.SOUND, mc.ARMADILLO_DATA["kArmadilloState"]

        def begin(mode: str = "creative", at: tuple | None = None) -> None:
            """A plot with nothing on it, by night (nothing undead burns), B whole and where a step wants it."""
            away()
            clear_plot()
            lock.console("time set 18000")
            lock.console(f"gamemode creative {name_b}")
            if at is None:
                lock.console("tp %s %r %d %r" % (name_b, *park))
            else:
                x, y, z = w(at)
                lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
            b.give(36, None)
            b.select(0)
            lock.sync()
            if mode == "survival":
                lock.console(f"gamemode survival {name_b}")
                lock.console(f"effect give {name_b} minecraft:instant_health 1 20 true")
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()
            del a.sounds[:]
            del a.events[:]

        def dump(eid: int) -> dict:
            return a.values.get((eid, BRAINS)) or {}

        def memories(eid: int, who: dict, keep=None) -> dict:
            """The memories as they were last told: {key: what it holds} - the names of those a step knows put as
            what they are to it, and the time a memory that runs out is told with left out (it is the game's)."""
            names = {name_a: "A", name_b: "B", **who}
            found = {}
            for line in dump(eid).get("memories", []):
                key, _, text = line.partition(": ")
                text = re.sub(r" \(ttl: \d+\)", " (ttl)", text)
                for name in sorted(names, key=len, reverse=True):
                    text = text.replace(name, names[name])
                if keep is None or key in keep:
                    found[key] = text
            return found

        def named(eid: int) -> str:
            return debug_name(a.uuids[eid])

        def about(eid: int) -> dict:
            """What a dump says that is no list: is the name the one its UUID makes, and the rest as it is."""
            d = dump(eid)
            return {"named by its UUID": d.get("name") == named(eid), "health": (d.get("health"), d.get("max_health")),
                    "activities": d.get("activities"), "keys": [line.partition(": ")[0] for line in d.get("memories", [])],
                    "a villager's": (d.get("profession"), d.get("xp"), d.get("inventory"), d.get("wants_golem"), d.get("anger"),
                                     d.get("gossips"), d.get("pois"), d.get("potential_pois"))}

        def runs(eid: int, behavior: str) -> bool:
            return any(behavior in line for line in dump(eid).get("behaviors", []))

        def wait(what, ticks: int) -> int | None:
            """The tick - of at most so many - in which `what` is so; None: it never was."""
            for tick in range(1, ticks + 1):
                lock.run(1)
                a.absorb()
                b.absorb()
                if what():
                    return tick
            return None

        def state(eid: int):
            return a.data.get(eid, {}).get(STATE, 0)

        def heard(*sounds: str) -> list:
            return [SOUND[sound] in a.sounds for sound in sounds]

        def walked(tag: str, ticks: int, until=None) -> dict:
            """A mob that stood (its MOVEMENT_SPEED nought) and wants to walk, given its speed: where it is, how
            fast and which way its body is turned, tick by tick - until `until` says so. (It stood where it was
            summoned, whatever it wanted and whenever its sensors had their turn: the walk is the same walk.)"""
            lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
            lock.sync()
            facts = {}
            for tick in range(1, ticks + 1):
                lock.run(1)
                st = asked(tag)
                a.absorb()
                b.absorb()
                facts[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), st["rot"][0], st["ground"])
                if until is not None and until():
                    facts["until"] = tick
                    break
            return facts

        def far(eid: int, x: float, z: float) -> float:
            st = _state(query(f"@e[tag=mp,limit=1,sort=nearest,x={x},y={FLOOR},z={z}]") or "")
            return math.hypot(st["pos"][0] - x, st["pos"][2] - z) if st else -1.0

        def hoglin_steps() -> None:
            """A hoglin (HoglinAi, HoglinSpecificSensor), each step into `out`."""
            KNOWS = {"attack_target", "attack_cooling_down", "avoid_target", "breed_target", "is_panicking", "mobs", "visible_mobs",
                     "nearest_players", "nearest_repellent", "nearest_visible_adult", "nearest_visible_adult_hoglins",
                     "nearest_visible_adult_piglin", "nearest_visible_player", "nearest_visible_targetable_player",
                     "nearest_visible_targetable_players", "pacified", "visible_adult_hoglin_count", "visible_adult_piglin_count"}
            IMMUNE = ",OnGround:1b,IsImmuneToZombification:1b"
            FLAG = mc.HOGLIN_DATA["kImmuneToZombification"]
            # The ticks after which it knows who of its kind and of piglins is about, whenever its sensors had their first turns
            # (0 to 19, drawn): HOGLIN_SPECIFIC_SENSOR counts them in the list NEAREST_LIVING_ENTITIES makes.
            SETTLED = 40

            def does(eid: int) -> list | None:
                return dump(eid).get("activities")

            def arms_up(eid: int) -> bool:
                return bool((a.data.get(eid, {}).get(MOB_DATA["kMobFlags"]) or 0) & 4)

            def repellent(eid: int) -> tuple | None:
                """Where what repels it is, on the plot (the plots of two servers may lie elsewhere)."""
                m = re.fullmatch(r"BlockPos\{x=(-?\d+), y=(-?\d+), z=(-?\d+)\}", memories(eid, {}).get("nearest_repellent", "-"))
                return m and (int(m[1]) - ox, int(m[2]) - FLOOR, int(m[3]) - oz)

            begin()
            eid, tag = summon_even("hoglin", sx + 0.5, float(sy), sz + 0.5, STILL + IMMUNE)
            lock.run(25)
            a.absorb()
            out.append(("a hoglin", {**about(eid), "memories": memories(eid, {}, KNOWS), "arms up": arms_up(eid),
                                     "immune": a.data.get(eid, {}).get(FLAG),
                                     "tag": [of_tag(tag, key) for key in ("IsImmuneToZombification", "TimeInOverworld", "CannotBeHunted")],
                                     "speed": of_tag(tag, 'attributes[{id:"minecraft:movement_speed"}].base')}))
            # ---- a player it may attack: angry, its arms up, it comes and hits, and again when it has cooled down; one given
            # everything it lets be. (Thirteen blocks off, further than it strolls to: one that is on its way to within two blocks
            # of whom it takes to goes on at a stroll - MoveToTargetSink.tick -, from nine blocks in one run of sixty.)
            (nx, ny, nz), FAR = w((1, 0, 8)), (14, 0, 8)
            begin("survival", at=FAR)
            eid, tag = summon_even("hoglin", nx + 0.5, float(ny), nz + 0.5, IMMUNE)
            del a.sounds[:]
            del a.events[:]
            fights = wait(lambda: "fight" in (does(eid) or []), 30)
            facts = {"fights within 30": fights is not None, "activities": does(eid), "after": memories(eid, {}, {"attack_target"}),
                     "angry": heard("kEntityHoglinAngry", "kEntityHoglinRetreat"), "arms up": arms_up(eid)}
            b.absorb()
            whole = b.health
            hit = wait(lambda: b.health is not None and whole is not None and b.health < whole, 160)
            facts.update({"hits within 160": hit is not None, "heard": heard("kEntityHoglinAttack"), "shown": (eid, 4) in a.events,
                          "takes": hit is not None and 2.5 <= whole - b.health <= 5.0,     # (3 to 8, and easy: "min(damage / 2 + 1, damage)")
                          "cools down": memories(eid, {}, {"attack_cooling_down"})})
            # (By what is shown of it, not by B's health: B mends in between, by as much as a weak blow takes.)
            facts["hits again after"] = wait(lambda: a.events.count((eid, 4)) > 1, 60)
            out.append(("a hoglin and a player it may attack", facts))
            lock.console(f"gamemode creative {name_b}")
            lock.sync()
            lets = wait(lambda: "fight" not in (does(eid) or ["fight"]), 10)
            out.append(("the player of a hoglin given everything", {"lets be within 10": lets is not None, "activities": does(eid),
                                                                    "arms up": arms_up(eid)}))
            # ---- ...and the way it comes, tick by tick, to the tick it hits in
            begin("survival", at=FAR)
            eid, tag = summon_even("hoglin", nx + 0.5, float(ny), nz + 0.5, STILL + IMMUNE)
            wait(lambda: "fight" in (does(eid) or []), 30)
            lock.run(5)
            a.absorb()
            b.absorb()
            whole = b.health
            facts = {"memories": memories(eid, {}, {"attack_target", "walk_target", "look_target", "path", "cant_reach_walk_target_since"})}
            facts.update(walked(tag, 80, lambda: b.health is not None and whole is not None and b.health < whole))
            out.append(("a hoglin comes, tick by tick", facts))
            # ---- warped fungus: it is passive, and lets the player be; it is not fed into love; and how long it stays so
            begin("survival", at=GOAL)
            (fx, fy, fz) = w((5, 0, 8))
            eid, tag = summon_even("hoglin", sx + 0.5, float(sy), sz + 0.5, STILL + IMMUNE)
            wait(lambda: "fight" in (does(eid) or []), 30)
            lock.console(f"setblock {fx} {fy - 1} {fz} minecraft:warped_nylium")
            lock.console(f"setblock {fx} {fy} {fz} minecraft:warped_fungus")
            lock.sync()
            passive = wait(lambda: memories(eid, {}).get("pacified") == "true (ttl)", 25)
            facts = {"passive within 25": passive is not None, "it": repellent(eid), "activities": does(eid),
                     "after": memories(eid, {}, {"attack_target"})}
            seen = []
            for _ in range(30):
                lock.run(1)
                a.absorb()
                seen.append(memories(eid, {})["attack_target"])
            facts["after nobody"] = seen
            # (B beside it, in reach, and given everything while its hand is filled: no tick is run.) Then a blow, which
            # makes it forget that it is passive until it thinks again: the same hand, and it is fed.
            lock.console(f"gamemode creative {name_b}")
            lock.console(f"tp {name_b} {sx + 0.5!r} {sy} {sz + 3.5!r}")
            lock.sync()
            use_on(eid, "kCrimsonFungus")
            fed = lambda: [of_tag(tag, "InLove"), of_tag(tag, "PersistenceRequired"), (eid, 18) in a.events]
            facts["fed"] = fed()
            lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by {name_b}")
            use_on(eid, "kCrimsonFungus")
            facts["fed after a blow"] = fed()
            lock.console(f"gamemode survival {name_b}")
            lock.console(f"tp {name_b} {gx + 0.5!r} {gy} {gz + 0.5!r}")
            lock.sync()
            out.append(("a hoglin and warped fungus", facts))
            lock.console(f"setblock {fx} {fy} {fz} minecraft:air")
            lock.sync()
            wait(lambda: repellent(eid) is None, 21)
            fights = wait(lambda: "fight" in (does(eid) or []), 205)
            out.append(("the fungus gone", {"fights within 205": fights is not None, "memories": memories(eid, {}, {"pacified", "attack_target"})}))
            # ---- what it finds: a box of eight to a side and four up and down, and in it the nearest by steps - of two as
            # near, the one the walk of the box comes to first
            begin()
            eid, tag = summon_even("hoglin", w((7, 0, 7))[0] + 0.5, float(sy), w((7, 0, 7))[2] + 0.5, STILL + IMMUNE)
            facts = {}
            for name, cells in (("out of its reach", [(-2, 0, 7), (7, 5, 7), (9, 0, 9)]),        # (the last is a crimson fungus)
                                ("a corner of it", [(15, 0, 15)]), ("nearer, up", [(8, 4, 7)]), ("as near, west", [(3, 1, 7)]),
                                ("as near, to both sides", [(7, 0, 9), (7, 0, 5)]), ("nearer, east", [(8, 0, 7)])):
                for x, y, z in cells:
                    bx, by, bz = w((x, y, z))
                    kind = "crimson_fungus" if (x, z) == (9, 9) else "potted_warped_fungus" if y == 4 else "respawn_anchor"
                    if kind == "crimson_fungus":
                        lock.console(f"setblock {bx} {by - 1} {bz} minecraft:crimson_nylium")
                    lock.console(f"setblock {bx} {by} {bz} minecraft:{kind}")
                lock.run(21)
                a.absorb()
                facts[name] = repellent(eid)
            bx, by, bz = w((-2, 0, 7))
            lock.console(f"setblock {bx} {by} {bz} minecraft:air")      # (beyond what clear_plot clears)
            out.append(("what repels a hoglin", facts))
            # ---- ...and it goes from it: eight blocks, in a time a stroll takes it no four in. (It stands at first, for as long as
            # a stroll may last that it chose before its sensor first looked: 19 ticks and 250.)
            begin()
            lock.console(f"setblock {fx} {fy - 1} {fz} minecraft:warped_nylium")
            lock.console(f"setblock {fx} {fy} {fz} minecraft:warped_fungus")
            eid, tag = summon_even("hoglin", fx + 2.5, float(fy), fz + 0.5, STILL + IMMUNE)
            lock.run(272)
            lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
            lock.sync()
            farthest = 0.0
            for _ in range(12):
                lock.run(10)
                farthest = max(farthest, far(eid, fx + 0.5, fz + 0.5))
            out.append(("a hoglin goes from warped fungus", {"over 7 within 120": farthest > 7.0}))
            # ---- two of them, fed
            begin(at=(6, 0, 5))
            (x1, y1, z1), (x2, _, z2) = w((4, 0, 8)), w((9, 0, 8))
            one, tag1 = summon_even("hoglin", x1 + 0.5, float(y1), z1 + 0.5, IMMUNE)
            two, tag2 = summon_even("hoglin", x2 + 0.5, float(y1), z2 + 0.5, IMMUNE)
            del a.events[:]
            a.ran.clear()
            use_on(one, "kCrimsonFungus")
            use_on(two, "kCrimsonFungus")
            facts = {"hearts": sorted(e in (one, two) and event for e, event in a.events)}
            known = len(a.added)
            born = wait(lambda: bool(new_of("kHoglin", known)), 300)
            young = new_of("kHoglin", known)
            of_child = lambda path: query("@e[type=hoglin,tag=!mp,limit=1]", path)
            facts.update({"a young one within 300": born is not None, "young": len(young), "orbs": len(new_of("kExperienceOrb", known)),
                          "went": any("AnimalMakeLove" in line for mob in (one, two) for line in a.ran.get(mob, ())),
                          "small": bool(young) and a.data.get(young[0], {}).get(mc.AGEABLE_DATA["kBaby"]),
                          "its tag": [of_child(key) for key in ("Age", "PersistenceRequired", "IsImmuneToZombification", "TimeInOverworld",
                                                                'attributes[{id:"minecraft:attack_damage"}].base')],
                          "in love": [of_tag(tag1, "InLove"), of_tag(tag2, "InLove")]})
            out.append(("two hoglins fed", facts))
            # ---- a young one: it is after a player it may attack, and hits sooner again than a grown one; hurt, it lets them be
            # and flees from who did it - a block off, where it reaches them before the blow and not behind it
            begin("survival", at=(START[0] + 1, 0, START[2]))
            whole = b.health
            eid, tag = summon_even("hoglin", sx + 0.5, float(sy), sz + 0.5, STILL + IMMUNE + ",Age:-24000")
            hit = wait(lambda: b.health is not None and whole is not None and b.health < whole, 30)
            facts = {"its damage": of_tag(tag, 'attributes[{id:"minecraft:attack_damage"}].base'), "hits within 30": hit is not None,
                     "takes": hit is not None and whole - b.health}
            facts["hits again after"] = wait(lambda: a.events.count((eid, 4)) > 1, 40)
            facts["before the blow"] = (does(eid), memories(eid, {}, {"avoid_target", "attack_target"}))
            a.absorb()
            del a.sounds[:]
            lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by {name_b}")
            lock.run(1)
            a.absorb()
            # (Not whether it is still heard angry: what a mob says now and then is drawn every tick, and in this one it is that.)
            facts.update({"activities": does(eid), "memories": memories(eid, {}, {"avoid_target", "attack_target"}),
                          "heard": heard("kEntityHoglinRetreat")})
            lock.console(f"gamemode creative {name_b}")     # (it would be after them again, at ease)
            lock.sync()
            lock.run(98)
            a.absorb()
            facts["flees still"] = does(eid)
            idle = wait(lambda: does(eid) == ["core", "idle"], 310)
            facts["at ease within 310"] = idle is not None
            out.append(("a young hoglin a player hurts", facts))
            # ---- one hurt beside another and a young one: by one of its own, by a cow
            begin()
            one, tag1 = summon_even("hoglin", sx + 3.5, float(sy), sz + 0.5, STILL + IMMUNE)
            two, tag2 = summon_even("hoglin", sx + 3.5, float(sy), sz + 3.5, STILL + IMMUNE)
            three, tag3 = summon_even("hoglin", sx + 3.5, float(sy), sz - 2.5, STILL + IMMUNE + ",Age:-24000")
            known = len(a.added)
            lock.console(f'summon minecraft:cow {sx + 5.0!r} {sy} {sz + 0.5!r} {{Tags:["mp","prey"],PersistenceRequired:1b,NoAI:1b}}')
            lock.run(SETTLED)
            a.absorb()
            cows = new_of("kCow", known)
            who = {named(one): "one", named(two): "two", named(three): "the young one", **({named(cows[0]): "the cow"} if cows else {})}
            after = lambda: [memories(eid, who, {"attack_target"}) for eid in (one, two, three)]
            facts = {"sees": [memories(eid, who, {"nearest_visible_adult", "nearest_visible_adult_hoglins", "visible_adult_hoglin_count"})
                              for eid in (one, two, three)]}
            lock.console(f"damage @e[tag={tag1},limit=1] 1 minecraft:mob_attack by @e[tag={tag2},limit=1]")
            lock.run(25)
            a.absorb()
            facts["hurt by its own"] = after()
            lock.console(f"damage @e[tag={tag1},limit=1] 1 minecraft:mob_attack by @e[tag=prey,limit=1]")
            lock.run(1)
            a.absorb()
            facts["hurt by the cow"] = after()
            facts["activities"] = [does(eid) for eid in (one, two, three)]
            hurt = wait(lambda: (of_tag("prey", "Health") or "10.0f") != "10.0f", 60)
            facts["the cow is hit within 60"] = hurt is not None
            out.append(("a hoglin hurt beside others", facts))
            # ---- a piglin hurts it: it hits back; a second is there: it flees with its next blow, until they are gone. (The blow
            # throws it 0.6 of a block back, and it cannot come again: it reaches 1.83 from its middle to the piglin's.)
            begin()
            eid, tag = summon_even("hoglin", sx + 3.5, float(sy), sz + 0.5, STILL + IMMUNE)
            known = len(a.added)
            lock.console(f'summon minecraft:piglin {sx + 4.6!r} {sy} {sz + 0.5!r} {{Tags:["mp","p"],PersistenceRequired:1b,NoAI:1b,Health:1000f,'
                         'attributes:[{id:"minecraft:max_health",base:1000d}]}')
            lock.run(SETTLED)
            a.absorb()
            first = new_of("kPiglin", known)
            who = {named(first[0]): "the piglin"} if first else {}
            PIGLINS = {"nearest_visible_adult_piglin", "visible_adult_piglin_count", "attack_target", "avoid_target"}
            facts = {"sees": memories(eid, who, PIGLINS)}
            whole = of_tag("p", "Health")
            lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:mob_attack by @e[tag=p,limit=1]")
            hit = wait(lambda: of_tag("p", "Health") != whole, 10)
            facts.update({"hits back within 10": hit is not None, "after its blow": memories(eid, who, PIGLINS)})
            lock.console(f'summon minecraft:piglin {sx + 3.5!r} {sy} {sz + 3.5!r} {{Tags:["mp","p"],PersistenceRequired:1b,NoAI:1b}}')
            lock.sync()
            a.absorb()
            del a.sounds[:]
            flees = wait(lambda: memories(eid, who).get("avoid_target") != "-", 100)
            facts.update({"flees within 100": flees is not None, "of two": memories(eid, who, PIGLINS - {"nearest_visible_adult_piglin"}),
                          "activities": does(eid), "heard": heard("kEntityHoglinRetreat")})
            lock.console("tp @e[tag=p] %d -300 %d" % (ox, oz))
            lock.sync()
            idle = wait(lambda: does(eid) == ["core", "idle"], 45)
            facts["at ease within 45"] = idle is not None
            out.append(("a hoglin and piglins", facts))
            # ---- outside the nether: the tick it is a zoglin in, and what that has of it
            begin()
            known = len(a.added)
            HELD = ',CustomName:"Ham",CanPickUpLoot:1b,equipment:{mainhand:{id:"minecraft:stick"}}'
            made = {name: summon_even("hoglin", sx + 0.5 + dx, float(sy), sz + 0.5, STILL + ",OnGround:1b,TimeInOverworld:290" + more)
                    for name, dx, more in (("grown", 0, HELD), ("young", 4, ",Age:-24000"), ("immune", 8, ",IsImmuneToZombification:1b"),
                                           ("no mind", 12, ",NoAI:1b"))}
            lock.run(10)
            a.absorb()
            facts = {"counted": {name: of_tag(tag, "TimeInOverworld") for name, (_, tag) in made.items()}}
            del a.sounds[:]
            lock.run(1)
            a.absorb()
            # (Those of an odd id that summon_even threw out of the world live there for a hundred ticks, and turn too.)
            zoglins = [e for e in new_of("kZoglin", known) if a.mobs[e][1][1] > FLOOR - 8]
            facts.update({"zoglins": len(zoglins), "at": sorted(a.mobs[e][1][0] - ox for e in zoglins),
                          "small": sorted(bool(a.data.get(e, {}).get(mc.ZOGLIN_DATA["kBaby"])) for e in zoglins),
                          "heard": heard("kEntityHoglinConvertedToZombified"),
                          # (by its type too: this server gives the id of one that is gone to the next that is made)
                          "hoglins left": {name: a.mobs.get(made[name][0], (None,))[0] == TYPE["kHoglin"] for name in made}})
            tag = made["grown"][1]
            facts["the grown one"] = {key: of_tag(tag, key) for key in ("id", "CustomName", "IsBaby", "CanPickUpLoot", "PersistenceRequired",
                                                                        "equipment.mainhand.id", "active_effects", "Health")}
            facts["the young one"] = {key: of_tag(made["young"][1], key) for key in ("IsBaby", 'attributes[{id:"minecraft:attack_damage"}].base')}
            out.append(("a hoglin becomes a zoglin", facts))

        lock.console("difficulty easy")
        lock.console("weather clear")
        # (-k brain -k hoglin: a hoglin's steps alone)
        if "hoglin" in {word for word in only if word not in PARTS}:
            hoglin_steps()
            begin()
            lock.console("time set 1000")
            lock.console("difficulty peaceful")
            return out
        # ================================================================ an armadillo
        NOTHING_DRAWN = {"breed_target", "danger_detected_recently", "hurt_by", "hurt_by_entity", "is_panicking", "mobs",
                         "visible_mobs", "nearest_visible_adult", "tempting_player", "temptation_cooldown_ticks"}
        begin()
        eid, tag = summon_even("armadillo", sx + 0.5, float(sy), sz + 0.5, STILL)
        lock.run(25)
        a.absorb()
        out.append(("an armadillo", {**about(eid), "memories": memories(eid, {}, NOTHING_DRAWN), "state": (state(eid), of_tag(tag, "state")),
                                     "scute_time": of_tag(tag, "scute_time") is not None, "hides": runs(eid, "ArmadilloBallUp")}))
        # ---- what it eats in a hand: it follows, and comes; put away, it is not tempted again for a while
        begin(at=GOAL)
        eid, tag = summon_even("armadillo", sx + 0.5, float(sy), sz + 0.5, ",OnGround:1b")
        b.give(36, "kSpiderEye")
        lock.sync()
        came = wait(lambda: runs(eid, "FollowTemptation"), 30)
        facts = {"follows within 30": came is not None, "memories": memories(eid, {}, {"tempting_player", "walk_target", "look_target"}),
                 "the gate": [line for line in dump(eid).get("behaviors", []) if "FollowTemptation" in line]}
        lock.run(100)
        a.absorb()
        facts["came"] = 0.0 <= far(eid, gx + 0.5, gz + 0.5) < 3.5
        out.append(("an armadillo and what it eats", facts))
        b.select(1)
        lock.sync()
        gone = wait(lambda: not runs(eid, "FollowTemptation"), 30)
        lock.run(2)
        a.absorb()
        kept = memories(eid, {}, {"tempting_player", "temptation_cooldown_ticks"})
        out.append(("the food put away", {"follows no more within 30": gone is not None, "tempting": kept.get("tempting_player"),
                                          "cools down": (kept.get("temptation_cooldown_ticks") or "-").isdigit(),
                                          "kept": sorted(re.findall(r"minecraft:(\w+)", of_tag(tag, "Brain") or ""))}))
        # ---- ...and the way it comes, tick by tick: one that stood until it followed (FollowTemptation, the walk
        # target it sets every tick, MoveToTargetSink's path and where that lets go)
        begin(at=GOAL)
        eid, tag = summon_even("armadillo", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
        b.give(36, "kSpiderEye")
        lock.sync()
        wait(lambda: runs(eid, "FollowTemptation"), 30)
        lock.run(5)
        a.absorb()
        facts = {"memories": memories(eid, {}, {"tempting_player", "walk_target", "look_target", "path", "cant_reach_walk_target_since"})}
        facts.update(walked(tag, 90))
        facts["follows still"] = runs(eid, "FollowTemptation")
        facts["at the end"] = memories(eid, {}, {"walk_target", "path"})
        out.append(("an armadillo comes, tick by tick", facts))
        # ---- something undead beside it: it rolls up, is scared, peeks - and unrolls when that is gone
        begin()
        eid, tag = summon_even("armadillo", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
        lock.run(5)
        lock.console(f'summon minecraft:zombie {sx + 3.5!r} {sy} {sz + 0.5!r} {{Tags:["mp","undead"],PersistenceRequired:1b,NoAI:1b}}')
        lock.sync()
        a.absorb()
        del a.sounds[:]
        rolled = wait(lambda: state(eid) == 1, 40)
        facts = {"rolls up within 40": rolled is not None, "activities": dump(eid).get("activities"), "hides": runs(eid, "ArmadilloBallUp")}
        scared = wait(lambda: state(eid) == 2, 30)
        facts["rolling for"] = scared
        facts["heard"] = heard("kEntityArmadilloRoll", "kEntityArmadilloLand")
        facts["danger"] = memories(eid, {}, {"danger_detected_recently"})
        facts["tag"] = (of_tag(tag, "state"), sorted(re.findall(r"minecraft:(\w+)", of_tag(tag, "Brain") or "")))
        out.append(("an armadillo and something undead", facts))
        peeked = wait(lambda: (eid, 64) in a.events, 460)
        out.append(("it peeks", {"within 460": peeked is not None, "still scared": state(eid) == 2}))
        lock.console("tp @e[tag=undead] %d -300 %d" % (ox, oz))
        lock.sync()
        del a.sounds[:]
        unrolls = wait(lambda: state(eid) == 3, 70)
        idle = wait(lambda: state(eid) == 0, 60)
        out.append(("the danger gone", {"unrolls within 70": unrolls is not None, "unrolling for": idle,
                                        "heard": heard("kEntityArmadilloUnrollStart", "kEntityArmadilloUnrollFinish"),
                                        "activities": dump(eid).get("activities"), "hides": runs(eid, "ArmadilloBallUp")}))
        # ---- hit by a player: it rolls up at once, and takes less of the next hit
        begin(at=(START[0] + 2, 0, START[2]))
        eid, tag = summon_even("armadillo", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
        b.give(36, "kDiamondSword")
        lock.sync()         # (...while B is in creative still: the console's next line may be read ahead of B's packet)
        lock.console(f"gamemode survival {name_b}")
        lock.sync()
        lock.run(25)
        a.absorb()
        b.c.send("attack", mc.varint(eid))
        b.c.send("punch", b"")
        lock.sync()
        lock.run(1)
        a.absorb()
        facts = {"rolls up at once": state(eid), "health": of_tag(tag, "Health")}
        lock.run(25)
        a.absorb()
        facts["memories"] = memories(eid, {}, {"danger_detected_recently", "hurt_by", "hurt_by_entity", "is_panicking"})
        facts["scared"] = state(eid)
        b.c.send("attack", mc.varint(eid))
        b.c.send("punch", b"")
        lock.sync()
        lock.run(1)
        a.absorb()
        facts["health after another"] = of_tag(tag, "Health")
        facts["heard"] = heard("kEntityArmadilloHurtReduced")
        out.append(("an armadillo a player hits", facts))
        # ---- in fire: it panics (and one that panics does not hide)
        begin()
        eid, tag = summon_even("armadillo", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
        lock.console(f"setblock {sx} {sy} {sz} minecraft:fire")
        lock.sync()
        panics = wait(lambda: runs(eid, "ArmadilloPanic"), 40)
        out.append(("an armadillo in fire", {"panics within 40": panics is not None, "memories": memories(eid, {}, {"is_panicking"}),
                                             "state": state(eid)}))
        lock.console(f"setblock {sx} {sy} {sz} minecraft:air")
        # ---- two of them, fed: they go to each other, and there is a young one
        begin(at=(6, 0, 5))
        (x1, y1, z1), (x2, _, z2) = w((4, 0, 8)), w((9, 0, 8))
        one, tag1 = summon_even("armadillo", x1 + 0.5, float(y1), z1 + 0.5, ",OnGround:1b")
        two, tag2 = summon_even("armadillo", x2 + 0.5, float(y1), z2 + 0.5, ",OnGround:1b")
        del a.events[:]
        a.ran.clear()
        use_on(one, "kSpiderEye")
        use_on(two, "kSpiderEye")
        facts = {"hearts": sorted(eid in (one, two) and event for eid, event in a.events),
                 "heard": heard("kEntityArmadilloEat")}
        known = len(a.added)
        born = wait(lambda: bool(new_of("kArmadillo", known)), 260)
        young = new_of("kArmadillo", known)
        facts.update({"a young one within 260": born is not None, "young": len(young), "orbs": len(new_of("kExperienceOrb", known)),
                      "went": any("AnimalMakeLove" in line for mob in (one, two) for line in a.ran.get(mob, ())),
                      "its age": query("@e[type=armadillo,tag=!mp,limit=1]", "Age"),
                      "small": bool(young) and a.data.get(young[0], {}).get(mc.AGEABLE_DATA["kBaby"]),
                      "in love": [of_tag(tag1, "InLove"), of_tag(tag2, "InLove")]})
        # (Which of the two has the young one is drawn - "spawnChildAtTime = time + 60 + nextInt(50)", each its own -
        # and the other is a tick younger as a parent if it had its tick before: the two ages are 5999 and 5999, or
        # 6000 and 5999.)
        ages = sorted(int(age) for age in (of_tag(tag1, "Age"), of_tag(tag2, "Age")) if age and age.lstrip("-").isdigit())
        facts["parents"] = ages[:1] + [age in (5999, 6000) for age in ages[1:]]
        out.append(("two armadillos fed", facts))
        # ---- a brush: a scute
        begin(at=(START[0] + 2, 0, START[2]))
        eid, tag = summon_even("armadillo", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
        lock.run(2)
        a.absorb()
        known = len(a.added)
        del a.sounds[:]
        use_on(eid, "kBrush")
        lock.run(2)
        a.absorb()
        out.append(("an armadillo brushed", {"lies there": items_of(known), "heard": heard("kEntityArmadilloBrush")}))

        # ================================================================ a zoglin
        ZOGLIN = {"attack_target", "attack_cooling_down", "mobs", "visible_mobs", "nearest_players", "nearest_visible_player",
                  "nearest_visible_targetable_player", "nearest_visible_targetable_players"}
        begin()
        eid, tag = summon_even("zoglin", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
        lock.run(25)
        a.absorb()
        out.append(("a zoglin", {**about(eid), "memories": memories(eid, {}, ZOGLIN), "baby": a.data.get(eid, {}).get(mc.ZOGLIN_DATA["kBaby"]),
                                 "arms up": bool((a.data.get(eid, {}).get(MOB_DATA["kMobFlags"]) or 0) & 4),
                                 "tag": of_tag(tag, "IsBaby")}))
        # ---- a player it may attack: it fights - angry, its arms up -, comes and hits; one given everything it lets be.
        # (Thirteen blocks off, as the hoglin's further down: from nine it goes on at a stroll in one run of sixty.)
        (nx, ny, nz) = w((1, 0, 8))
        begin("survival", at=(14, 0, 8))
        eid, tag = summon_even("zoglin", nx + 0.5, float(ny), nz + 0.5, ",OnGround:1b")
        del a.sounds[:]
        del a.events[:]
        fights = wait(lambda: "fight" in (dump(eid).get("activities") or []), 30)
        facts = {"fights within 30": fights is not None, "activities": dump(eid).get("activities"),
                 "after": memories(eid, {}, {"attack_target"}), "angry": heard("kEntityZoglinAngry"),
                 "arms up": bool((a.data.get(eid, {}).get(MOB_DATA["kMobFlags"]) or 0) & 4)}
        b.absorb()
        whole = b.health
        hit = wait(lambda: b.health is not None and whole is not None and b.health < whole, 160)
        facts.update({"hits within 160": hit is not None, "heard": heard("kEntityZoglinAttack"), "shown": (eid, 4) in a.events,
                      "cools down": memories(eid, {}, {"attack_cooling_down"})})
        out.append(("a zoglin and a player it may attack", facts))
        lock.console(f"gamemode creative {name_b}")
        lock.sync()
        lets = wait(lambda: "fight" not in (dump(eid).get("activities") or ["fight"]), 10)
        out.append(("the player given everything", {"lets be within 10": lets is not None, "activities": dump(eid).get("activities"),
                                                    "after": memories(eid, {}, {"attack_target"}),
                                                    "arms up": bool((a.data.get(eid, {}).get(MOB_DATA["kMobFlags"]) or 0) & 4)}))
        # ---- ...and the way it comes, tick by tick, to the tick it hits in: one that stood until it fought
        # (SetWalkTargetFromAttackTargetIfTargetOutOfReach, MoveToTargetSink, MeleeAttack's reach)
        begin("survival", at=GOAL)
        eid, tag = summon_even("zoglin", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
        wait(lambda: "fight" in (dump(eid).get("activities") or []), 30)
        lock.run(5)
        a.absorb()
        b.absorb()
        whole = b.health
        facts = {"memories": memories(eid, {}, {"attack_target", "walk_target", "look_target", "path", "cant_reach_walk_target_since"})}
        facts.update(walked(tag, 80, lambda: b.health is not None and whole is not None and b.health < whole))
        out.append(("a zoglin comes, tick by tick", facts))
        lock.console(f"gamemode creative {name_b}")
        lock.sync()
        # ---- a creeper beside it is nothing to it; a cow is
        begin()
        eid, tag = summon_even("zoglin", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
        lock.console(f'summon minecraft:creeper {sx + 0.5!r} {sy} {sz + 3.5!r} {{Tags:["mp"],PersistenceRequired:1b,NoAI:1b}}')
        lock.run(25)
        a.absorb()
        facts = {"with a creeper": memories(eid, {}, {"attack_target"}), "activities": dump(eid).get("activities")}
        known = len(a.added)
        lock.console(f'summon minecraft:cow {sx + 2.0!r} {sy} {sz + 0.5!r} {{Tags:["mp","prey"],PersistenceRequired:1b,NoAI:1b}}')
        lock.sync()
        a.absorb()
        cows = new_of("kCow", known)
        after = wait(lambda: "fight" in (dump(eid).get("activities") or []), 30)
        facts.update({"after the cow within 30": after is not None,
                      "after": memories(eid, {named(cows[0]): "the cow"} if cows else {}, {"attack_target"})})
        hurt = wait(lambda: (of_tag("prey", "Health") or "10.0f") != "10.0f", 60)
        facts["the cow is hit within 60"] = hurt is not None
        out.append(("a zoglin, a creeper and a cow", facts))
        # ---- a baby: small, and it hits for half a point
        begin()
        eid, tag = summon_even("zoglin", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b,IsBaby:1b")
        lock.run(3)
        a.absorb()
        out.append(("a baby zoglin", {"baby": a.data.get(eid, {}).get(mc.ZOGLIN_DATA["kBaby"]), "tag": of_tag(tag, "IsBaby"),
                                      "hits for": of_tag(tag, 'attributes[{id:"minecraft:attack_damage"}].base')}))
        # ---- one that a player hit: after them, for two hundred ticks
        begin("survival", at=(START[0] + 2, 0, START[2]))
        eid, tag = summon_even("zoglin", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
        wait(lambda: "fight" in (dump(eid).get("activities") or []), 30)
        facts = {"before": memories(eid, {}, {"attack_target"})}
        b.c.send("attack", mc.varint(eid))
        b.c.send("punch", b"")
        lock.sync()
        lock.run(2)
        a.absorb()
        facts["after a hit"] = memories(eid, {}, {"attack_target"})
        out.append(("a zoglin a player hits", facts))
        # ================================================================ a hoglin
        hoglin_steps()
        begin()
        lock.console("time set 1000")
        lock.console("difficulty peaceful")
        return out

    def frog_part() -> list:
        """A frog, step by step: (name, {fact: value}). As in brain_part, what a draw decides - when a sensor has its turn,
        which of four things it idles with, where it strolls to - is not compared: a step waits for what must come, and
        says whether it came. What a command makes remembers no leap (FrogAi.initMemories is its finalizeSpawn's), and
        would be about one at once: these leapt just now."""
        out = []
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        PREGNANT = '"minecraft:is_pregnant":{value:{}}'
        (sx, sy, sz), (gx, gy, gz) = w(START), w(GOAL)
        SOUND, POSE, POSES, VARIANT, TONGUE = mc.SOUND, mc.POSE, mc.DATA["kPose"], mc.FROG_DATA["kVariant"], mc.FROG_DATA["kTongueTarget"]
        KNOWS = {"attack_target", "breed_target", "hurt_by", "hurt_by_entity", "is_in_water", "is_panicking", "is_pregnant",
                 "long_jump_cooling_down", "long_jump_mid_jump", "mobs", "nearest_attackable", "temptation_cooldown_ticks",
                 "tempting_player", "unreachable_tongue_targets", "visible_mobs"}

        def begin(*build, at: tuple | None = None) -> None:
            """A plot with nothing on it but `build` (fills of the plot's own places), by night; B, given everything and with
            nothing in its hand, at its side or where a step wants it."""
            away()
            clear_plot()
            for lo, hi, block in build:
                lock.console(f"fill {'%d %d %d' % w(lo)} {'%d %d %d' % w(hi)} minecraft:{block}")
            lock.console("time set 18000")
            lock.console(f"gamemode creative {name_b}")
            if at is None:
                lock.console("tp %s %r %d %r" % (name_b, *park))
            else:
                x, y, z = w(at)
                lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()
            del a.sounds[:]
            del a.events[:]

        LEAPT = '"minecraft:long_jump_cooling_down":{value:100000}'
        # (One that waits for nothing is asked for a leap in its second tick, when it stands on nothing yet - what is new touches
        # the ground with that one -, and not again for half a wait: this one is asked in its third.)
        SOON = '"minecraft:long_jump_cooling_down":{value:1}'

        def frog(where: tuple, more: str = STILL, remembers: str = "", leapt: str = LEAPT) -> tuple:
            """One of an even id in the middle of a cell of the plot, on the ground: its id and its tag."""
            x, y, z = w(where)
            brain = ",".join(memory for memory in (leapt, remembers) if memory)
            return summon_even("frog", x + 0.5, float(y), z + 0.5, f",OnGround:1b,Brain:{{memories:{{{brain}}}}}{more}")

        def prey(kind: str, where: tuple) -> int:
            """Something that does not think - a slime would hop -, of the smallest: its id."""
            x, y, z = w(where)
            known = len(a.added)
            lock.console(f'summon minecraft:{kind} {x + 0.5!r} {y} {z + 0.5!r} {{Size:0,NoAI:1b,Tags:["mp","prey"],PersistenceRequired:1b}}')
            lock.sync()
            a.absorb()
            return new_of("k" + "".join(part.capitalize() for part in kind.split("_")), known)[0]

        def dump(eid: int) -> dict:
            return a.values.get((eid, BRAINS)) or {}

        def memories(eid: int, who: dict, keep) -> dict:
            """The memories as they were last told, those a step knows by what they are to it, the time one runs out in
            left out."""
            names = {name_a: "A", name_b: "B", **who}
            found = {}
            for line in dump(eid).get("memories", []):
                key, _, text = line.partition(": ")
                text = re.sub(r" \(ttl: \d+\)", " (ttl)", text)
                for name in sorted(names, key=len, reverse=True):
                    text = text.replace(name, names[name])
                if key in keep:
                    found[key] = text
            return found

        def remembers(eid: int, key: str, who: dict | None = None) -> str | None:
            return memories(eid, who or {}, {key}).get(key)

        def goes_to(eid: int, key: str = "walk_target") -> list | None:
            """The block its walk target is - or what it looks at, where it leaps to -, on the plot."""
            m = re.fullmatch(r"BlockPos\{x=(-?\d+), y=(-?\d+), z=(-?\d+)\}", remembers(eid, key) or "")
            return m and [int(m[1]) - w((0, 0, 0))[0], int(m[2]) - FLOOR, int(m[3]) - w((0, 0, 0))[2]]

        def named(eid: int) -> str:
            return debug_name(a.uuids[eid])

        def activities(eid: int) -> list:
            return dump(eid).get("activities") or []

        def runs(eid: int, behavior: str) -> bool:
            return any(behavior in line for line in dump(eid).get("behaviors", []))

        def shown(eid: int, key: int):
            return a.data.get(eid, {}).get(key)

        def pose(eid: int) -> int:
            return shown(eid, POSES) or 0

        def heard(*sounds: str) -> list:
            return [a.sounds.count(SOUND[sound]) for sound in sounds]

        def wait(what, ticks: int) -> int | None:
            """The tick - of at most so many - in which `what` is so; None: it never was."""
            for tick in range(1, ticks + 1):
                lock.run(1)
                a.absorb()
                b.absorb()
                if what():
                    return tick
            return None

        def walked(tag: str, ticks: int, until=None, swims: bool = False) -> dict:
            """Its way, tick by tick - where it is, how fast, which way it is turned, whether it stands - until `until` says
            so; of one that stood, given its speed now. `swims`: its pitch too, which steers it in water. (That follows what
            it looks at, which it forgets after 45 to 90 ticks, by a draw: LookAtTargetSink.)"""
            lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
            lock.sync()
            facts = {}
            for tick in range(1, ticks + 1):
                lock.run(1)
                st = asked(tag)
                a.absorb()
                b.absorb()
                facts[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), tuple(st["rot"]) if swims else st["rot"][0], st["ground"])
                if until is not None and until():
                    facts["until"] = tick
                    break
            return facts

        lock.console("difficulty easy")
        lock.console("weather clear")
        begin()
        eid, tag = frog(START)
        lock.run(25)
        a.absorb()
        d = dump(eid)
        out.append(("a frog", {"named by its UUID": d.get("name") == named(eid), "health": (d.get("health"), d.get("max_health")),
                               "activities": activities(eid), "keys": [line.partition(": ")[0] for line in d.get("memories", [])],
                               "memories": memories(eid, {}, KNOWS), "shown": (shown(eid, VARIANT), shown(eid, TONGUE)),
                               "goals": a.values.get((eid, GOALS)),
                               "tag": {key: of_tag(tag, key) for key in ("variant", "Age", "ForcedAge", "AgeLocked", "InLove")}}))
        # ---- one a command makes with no tag: finalizeSpawn draws what it is of the biome, and when it may leap first
        begin()
        lock.console(f"summon minecraft:frog {sx + 0.5!r} {sy} {sz + 0.5!r}")
        lock.sync()
        new = "@e[type=frog,tag=!mp,limit=1]"
        cooldown = re.search(r'long_jump_cooling_down"?: \{value: (\d+)\}', query(new, "Brain") or "")
        out.append(("a frog with no tag", {"variant": query(new, "variant"),
                                           "leaps in 100 to 140": bool(cooldown) and 100 <= int(cooldown[1]) <= 140}))
        # ---- on a block in the air, where it has nowhere to stroll to: it croaks
        begin(((7, 8, 7), (7, 8, 7), "stone"))
        eid, tag = frog((7, 9, 7))
        croaks = wait(lambda: pose(eid) == POSE["kCroaking"], 100)
        facts = {"within 100": croaks is not None, "runs": [line for line in dump(eid).get("behaviors", []) if "Croak" in line]}
        facts["for"] = wait(lambda: pose(eid) != POSE["kCroaking"], 110)
        facts["then"] = pose(eid)
        out.append(("a frog croaks", facts))

        # ================================================================ its tongue
        # A beam in the air, a block wide: next to nowhere to stroll to, and one way along it.
        BEAM = ((1, 8, 8), (14, 8, 8), "stone")
        begin(BEAM)
        eid, tag = frog((2, 9, 8))
        slime = prey("slime", (8, 9, 8))
        who = {named(slime): "the slime"}
        shoots = wait(lambda: runs(eid, "ShootTongue"), 400)
        facts = {"after it within 400": shoots is not None, "activities": activities(eid), "goes to": goes_to(eid),
                 "tongue": shown(eid, TONGUE) == slime, "pose": pose(eid),
                 "memories": memories(eid, who, {"attack_target", "nearest_attackable", "look_target", "unreachable_tongue_targets"})}
        out.append(("a frog and a slime", facts))
        # (It turns by ten degrees a tick: twenty, and it looks at it. Its hundred ticks are enough for both.)
        lock.run(20)
        a.absorb()
        known = len(a.added)
        out.append(("a frog comes to a slime, tick by tick", walked(tag, 70, lambda: pose(eid) == POSE["kUsingTongue"])))
        st = _state(query("@e[tag=prey,limit=1]") or "")
        facts = {"the slime": st and (tuple(st["pos"]), tuple(st["vel"])), "heard": heard("kEntityFrogTongue", "kEntityFrogEat")}
        facts["gone in"] = wait(lambda: slime not in a.mobs, 20)
        facts.update({"heard then": heard("kEntityFrogTongue", "kEntityFrogEat"), "it lay dying": (slime, 60) in a.events, "pose": pose(eid)})
        facts["stands in"] = wait(lambda: pose(eid) == 0, 10)
        lock.run(1)
        a.absorb()
        facts.update({"tongue": shown(eid, TONGUE), "activities": activities(eid), "after": remembers(eid, "attack_target"),
                      "lies there": items_of(known), "orbs": len(new_of("kExperienceOrb", known))})
        out.append(("its tongue out", facts))
        # ---- of a magma cube a froglight, by what the frog is
        begin()
        known = len(a.added)
        frogs = {}
        for kind, at_ in (("warm", (3, 0, 3)), ("cold", (12, 0, 3)), ("temperate", (8, 0, 12))):
            eid, _ = frog(at_, STILL + f',variant:"minecraft:{kind}"')
            frogs[kind] = (eid, w(at_))
            prey("magma_cube", (at_[0] + 1, 0, at_[2]))
        eaten = wait(lambda: not new_of("kMagmaCube", known), 700)
        lock.run(2)
        a.absorb()
        facts = {"eaten within 700": eaten is not None}
        lie = {}
        for item in new_of("kItem", known):
            ix, iy, iz = a.mobs[item][1]
            if iy < FLOOR - 8:      # (what died out of the world left it there)
                continue
            near = min(frogs, key=lambda kind: math.hypot(frogs[kind][1][0] + 0.5 - ix, frogs[kind][1][2] + 0.5 - iz))
            stack = a.data.get(item, {}).get(mc.ITEM_DATA["kItem"])
            lie.setdefault(near, []).append((ITEM_NAME.get(stack[0], stack[0]), stack[1]) if stack else None)
        for kind, (eid, _) in frogs.items():
            facts[kind] = {"shown": shown(eid, VARIANT), "leaves": lie.get(kind)}
        out.append(("three frogs and magma cubes", facts))
        # ---- one too far off, a cow; and then one it finds no way to: on a block of its own, four from the beam
        begin(BEAM, ((8, 8, 13), (8, 8, 13), "stone"))
        eid, tag = frog((2, 9, 8))
        slime, cow = prey("slime", (13, 9, 8)), prey("cow", (4, 9, 8))
        who = {named(slime): "the slime", named(cow): "the cow"}
        lock.run(45)
        a.absorb()
        facts = {"sees": sorted(name for name in ("the slime", "the cow") if name in (remembers(eid, "visible_mobs", who) or "")),
                 "after": memories(eid, who, {"nearest_attackable", "attack_target"})}
        lock.console("tp @e[tag=prey,type=slime] %r %d %r" % (w((8, 9, 13))[0] + 0.5, w((8, 9, 13))[1], w((8, 9, 13))[2] + 0.5))
        lock.sync()
        lost = wait(lambda: "the slime" in (remembers(eid, "unreachable_tongue_targets", who) or ""), 400)
        # (Its sensor forgets it within twenty ticks - and where a stroll was drawn meanwhile, it has it for its target until that is over: ShootTongue
        # is asked of nobody who is on the way somewhere.)
        idle = wait(lambda: activities(eid) == ["core", "idle"] and memories(eid, who, {"attack_target"})["attack_target"] == "-", 90)
        facts.update({"it could not get there within 400": lost is not None, "and lets it be": idle is not None,
                      "knows": memories(eid, who, {"unreachable_tongue_targets"})})
        facts["after it again within 200"] = wait(lambda: remembers(eid, "attack_target", who) == "the slime", 200) is not None
        out.append(("a frog and what it cannot eat", facts))

        # ================================================================ water
        # ---- a pool with a ring of slabs for a shore: the way out, tick by tick from the first (it has somewhere to go in
        # that, and draws nothing until it is there)
        begin(((2, -1, 2), (12, -1, 12), "smooth_stone_slab"), ((3, -1, 3), (11, -1, 11), "water"))
        eid, tag = frog((7, -1, 7), more="")
        lock.run(1)
        a.absorb()
        facts = {"goes to": goes_to(eid), "looks there": remembers(eid, "look_target") == remembers(eid, "walk_target")}
        facts.update(walked(tag, 40, lambda: remembers(eid, "walk_target") == "-", True))
        facts["knows that it is out within 100"] = wait(lambda: remembers(eid, "is_in_water") == "-", 100) is not None
        facts["activities"] = activities(eid)
        out.append(("a frog leaves a pool, tick by tick", facts))
        # ---- ...from the bottom of a deep one, up along a wall
        begin(((3, -3, 3), (11, -1, 11), "water"))
        eid, tag = frog((7, -3, 7), more="")
        lock.run(1)
        a.absorb()
        facts = {"goes to": goes_to(eid)}
        facts.update(walked(tag, 40, lambda: remembers(eid, "walk_target") == "-", True))
        out.append(("a frog at the bottom of a deep pool, tick by tick", facts))
        # ---- where there is no land within eight blocks: it is in water, and swims - to a place in it (a stroll it had
        # drawn before it knew goes to the land beyond: this one has no speed until then)
        # (Where one goes is drawn - into the water or to the land beyond, where it is out of this step -, and it keeps to that for
        # up to 250 ticks: of nine now and then all have gone ashore, and nine more are put in.)
        for _ in range(4):
            begin(((-1, -3, -1), (SIZE, -1, SIZE), "water"))
            pool = [frog((x, -2, z)) for x in (3, 7, 11) for z in (3, 7, 11)]
            eid, tag = pool[4]
            knows = wait(lambda: remembers(eid, "is_in_water") == "INSTANCE", 21)
            facts = {"knows within 21": knows is not None, "activities": activities(eid)}
            swims = lambda: next((one for one in pool if (goes_to(one[0]) or (0, 0, 0))[1] < 0), None)
            facts["one of them swims"] = wait(lambda: swims() is not None, 500) is not None
            if facts["one of them swims"]:
                break
        eid, tag = swims() or pool[4]
        first = asked(tag)
        walked(tag, 60)
        last = asked(tag)
        facts["gets somewhere"] = bool(first and last) and math.dist(first["pos"], last["pos"]) > 0.5
        out.append(("a frog in open water", facts))

        # ================================================================ its leap
        def lands_on(x: int, y: int, z: int, landing: str, over: str = "glass") -> list:
            """What there is to land on, over something that a block of glass holds: nothing that jumps far lands on glass
            (isSolidRender)."""
            return [((x - 1, y - 2, z - 1), (x + 1, y - 1, z + 1), "glass"), ((x, y - 1, z), (x, y - 1, z), over), ((x, y, z), (x, y, z), landing)]

        def its_own(sound: str) -> list:
            """How loud, and at which pitch, a sound was heard that goes with an entity, of what is not absorbed yet. (A step of
            it is another: that is heard where it was taken.)"""
            found = []
            for name, h in a.log:
                if name == "sound_entity":
                    r = mc.Reader(bytes.fromhex(h))
                    if r.varint() == SOUND[sound] + 1:      # (a Holder: the id and one)
                        r.varint(), r.varint()              # (its SoundSource, the entity)
                        found.append((r.f32(), r.f32()))
            return found

        # ---- to the bit: from a pillar four blocks high onto a lily pad four blocks east, level with its top; and a roof three
        # blocks over the frog's feet: of the four angles it may leap at, in an order that is drawn, 65 degrees alone passes
        # under that (2.51 at the highest with the half block it is high itself; the next 3.04)
        begin(((7, 0, 8), (7, 3, 8), "stone"), *lands_on(11, 3, 8, "lily_pad", "water"), ((6, 7, 7), (12, 7, 9), "glass"))
        eid, tag = frog((7, 4, 8), leapt=SOON)
        lock.run(3)
        a.absorb()
        facts = {"activities": activities(eid), "runs": runs(eid, "LongJumpToPreferredBlock"), "looks at": goes_to(eid, "look_target")}
        facts["off after"] = wait(lambda: remembers(eid, "long_jump_mid_jump") == "true", 60)
        facts["heard, off"], lands = heard("kEntityFrogLongJump"), []
        for tick in range(1, 40):       # (how it stood until now is a draw's: it may have croaked)
            st = asked(tag)
            facts[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), st["rot"][0], st["ground"], pose(eid) if tick > 1 else None)
            if remembers(eid, "long_jump_mid_jump") != "true":
                break
            lock.run(1)
            lands += its_own("kEntityFrogStep")
            a.absorb()
            b.absorb()
        left = remembers(eid, "long_jump_cooling_down") or ""
        facts.update({"heard, down": lands, "waits 100 to 140": left.isdigit() and 100 <= int(left) <= 140,
                      "activities, down": activities(eid), "health": of_tag(tag, "Health")})
        out.append(("a frog leaps, tick by tick", facts))
        # ---- what else it leaps onto, and what not: four at a time, each on a pillar in a corner of the plot, and the landing
        # four blocks from it and level with its top. (Every other time a frog wants a lily pad or a dripleaf before all else,
        # and where it finds none it tries nothing but the first block that was drawn; it looks again after 50 to 70 ticks. Those
        # that find something have fifteen goes, and leave as soon as all of them are off; those that do not have five.)
        ONTO = {"a trapdoor": "oak_trapdoor", "an open trapdoor": "oak_trapdoor[open=true]", "a dripleaf": "big_dripleaf", "stone": "stone",
                "glass": "glass", "a slab": "stone_slab[type=top]", "magma": "magma_block", "stone beside water": "stone"}
        CORNERS = ((2, 2, 6), (13, 2, 9), (2, 13, 6), (13, 13, 9))      # (the pillar's x and z, and the landing's x)
        for names, ticks in ((("a trapdoor", "an open trapdoor", "a dripleaf", "stone"), 900),
                             (("glass", "a slab", "magma", "stone beside water"), 330)):
            build = []
            for (x, z, to), name in zip(CORNERS, names):
                build += [((x, 0, z), (x, 3, z), "stone"), *lands_on(to, 3, z, ONTO[name], "dirt" if name == "a dripleaf" else "glass")]
                if name == "stone beside water":
                    build += [((to - 1, 3, z + 1), (to + 1, 3, z + 2), "glass"), ((to, 3, z + 1), (to, 3, z + 1), "water")]
            begin(*build)
            who = {name: frog((x, 4, z), leapt="")[0] for (x, z, _), name in zip(CORNERS, names)}
            looks, goes = {}, {}
            for _ in range(ticks):
                lock.run(1)
                a.absorb()
                b.absorb()
                for name, eid in who.items():
                    looks[name] = goes_to(eid, "look_target") or looks.get(name)
                    if name not in goes and remembers(eid, "long_jump_mid_jump") == "true":
                        goes[name] = looks[name] and (looks[name][0], looks[name][2])   # (a trapdoor's own block or the one over it)
                if len(goes) == len(names):
                    break
            out.append((f"what a frog leaps onto: {', '.join(names)}", {name: goes.get(name) for name in names}))
        # ---- level ground: wherever it could leap to it can walk to
        begin()
        eid, tag = frog(START, leapt=SOON)
        lock.run(4)
        a.absorb()
        left = remembers(eid, "long_jump_cooling_down") or ""
        facts = {"waits 50 to 70": left.isdigit() and 50 <= int(left) <= 70, "activities": activities(eid)}
        lock.run(150)
        a.absorb()
        b.absorb()
        out.append(("a frog on level ground", {**facts, "heard": heard("kEntityFrogLongJump")}))

        # ================================================================ its spawn
        # ---- on a block in water. North of it a slab that fills the upper half of its block, east a lily pad, south a slab that
        # fills the lower half - and there it can lie
        begin(((6, -1, 6), (8, -1, 8), "water"), ((7, -1, 7), (7, -1, 7), "stone"),
              ((7, -1, 6), (7, -1, 6), "stone_slab[type=top,waterlogged=true]"), ((8, 0, 7), (8, 0, 7), "lily_pad"),
              ((7, -1, 8), (7, -1, 8), "stone_slab[type=bottom,waterlogged=true]"))
        SPAWN = mc.BLOCK["kFrogspawn"]
        beside = [(x, 0, z) for x in range(5, 10) for z in range(5, 10)]
        eid, tag = frog((7, 0, 7), remembers=PREGNANT)
        lock.run(1)
        a.absorb()
        facts = {"first": (activities(eid), remembers(eid, "is_pregnant"))}
        facts["lays in"] = wait(lambda: any(a.block(*w(cell)) == SPAWN for cell in beside), 5)
        facts.update({"where": [cell for cell in beside if a.block(*w(cell)) == SPAWN], "heard": heard("kEntityFrogLaySpawn"),
                      "pregnant": remembers(eid, "is_pregnant"), "activities": activities(eid)})
        out.append(("a pregnant frog in a pond", facts))
        # ---- on dry land it stays so, and its tag says it
        begin()
        eid, tag = frog(START, remembers=PREGNANT)
        lock.run(60)
        a.absorb()
        out.append(("a pregnant frog on dry land", {"activities": activities(eid), "pregnant": remembers(eid, "is_pregnant"),
                                                    "kept": sorted(re.findall(r"minecraft:(\w+)", of_tag(tag, "Brain") or ""))}))
        # ---- two that are fed: no young one, one of them pregnant
        begin(at=(6, 0, 5))
        (one, tag1), (two, tag2) = frog((4, 0, 8), more=""), frog((8, 0, 8), more="")
        use_on(one, "kSlimeBall")
        use_on(two, "kSlimeBall")
        facts = {"hearts": sorted(e in (one, two) and event for e, event in a.events), "heard": heard("kEntityFrogEat")}
        known = len(a.added)
        bred = wait(lambda: bool(new_of("kExperienceOrb", known)), 400)
        facts.update({"within 400": bred is not None, "young": len(new_of("kFrog", known)), "orbs": len(new_of("kExperienceOrb", known)),
                      "pregnant": sorted(remembers(e, "is_pregnant") or "" for e in (one, two)),
                      "about to lay": [("lay_spawn" in activities(e)) == (remembers(e, "is_pregnant") != "-") for e in (one, two)],
                      "in love": [of_tag(t, "InLove") for t in (tag1, tag2)], "Age": [of_tag(t, "Age") for t in (tag1, tag2)]})
        use_on(one, "kSlimeBall")
        facts["fed again"] = of_tag(tag1, "InLove")
        out.append(("two frogs fed", facts))

        # ================================================================ and the rest
        # ---- its egg used on it
        begin(at=(6, 0, 5))
        eid, tag = frog((4, 0, 8))
        known = len(a.added)
        use_on(eid, "kFrogSpawnEgg")
        out.append(("a frog's egg on a frog", {"new": [TYPE_NAME.get(a.mobs[e][0]) for e in sorted(set(a.added[known:])) if e in a.mobs]}))
        # ---- a fall: five points less than another's
        begin(((2, -1, 2), (13, -1, 13), "stone"))
        fell = {height: frog((x, height, 5))[1] for x, height in ((3, 5), (6, 8), (9, 9), (12, 12))}
        lock.run(40)
        a.absorb()
        out.append(("frogs that fall", {f"{height} blocks": of_tag(t, "Health") for height, t in fell.items()}))
        # ---- what it eats in a hand: it follows, and the way it comes, tick by tick
        begin(at=GOAL)
        eid, tag = frog(START)
        b.give(36, "kSlimeBall")
        lock.sync()
        follows = wait(lambda: runs(eid, "FollowTemptation"), 30)
        lock.run(20)
        a.absorb()
        facts = {"follows within 30": follows is not None, "activities": activities(eid),
                 "memories": memories(eid, {}, {"tempting_player", "walk_target", "look_target"})}
        facts.update(walked(tag, 90))
        out.append(("a frog comes to a slime ball, tick by tick", facts))
        # ---- hit by a player: it panics
        begin(at=(START[0] + 2, 0, START[2]))
        eid, tag = frog(START)
        lock.console(f"gamemode survival {name_b}")
        lock.sync()
        b.c.send("attack", mc.varint(eid))
        b.c.send("punch", b"")
        lock.sync()
        panics = wait(lambda: runs(eid, "AnimalPanic"), 40)
        out.append(("a frog a player hits", {"panics within 40": panics is not None, "health": of_tag(tag, "Health"),
                                             "memories": memories(eid, {}, {"is_panicking", "hurt_by_entity"})}))
        begin()
        lock.console("time set 1000")
        lock.console("difficulty peaceful")
        return out

    def doors_part() -> list:
        """A zombie at a door, step by step: (name, {fact: value}). One B has hurt is after B with its first look and
        draws nothing for it; what a draw decides - when it beats on the door - is compared as whether it did."""
        out = []
        ints = struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name_b)))
        HURT = ",OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % ints
        BREAKS = ",CanBreakDoors:1b"
        door = (6, 1, 8)        # (the upper half: what a BreakDoorGoal is at)
        (x, sy, sz), (gx, gy, gz) = w((9, 0, 8)), w((3, 0, 8))

        def begin(difficulty: str, kind: str = "oak_door", mode: str = "survival") -> None:
            """A cell of stone with a door for its only way out, and B before the door."""
            away()
            clear_plot()
            lock.console("time set 18000")
            lock.console(f"difficulty {difficulty}")
            lock.console(f"fill {at((6, 0, 7))} {at((11, 3, 9))} minecraft:stone")
            lock.console(f"fill {at((7, 0, 8))} {at((10, 2, 8))} minecraft:air")
            lock.console(f"fill {at((6, 0, 8))} {at((6, 1, 8))} minecraft:air")
            for y, half in ((0, "lower"), (1, "upper")):
                lock.console(f"setblock {at((6, y, 8))} minecraft:{kind}[facing=west,half={half}]")
            lock.console(f"gamemode {mode} {name_b}")
            lock.console(f"tp {name_b} {gx + 0.5!r} {gy} {gz + 0.5!r}")
            if mode == "survival":
                lock.console(f"effect give {name_b} minecraft:resistance 1000 4 true")
                lock.console(f"effect give {name_b} minecraft:saturation 1000 4 true")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()

        def goals(eid: int) -> list:
            return [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []]

        def zombie(more: str, mob: str = "zombie") -> tuple:
            return summon_even(mob, x + 0.5, float(sy), sz + 0.5, more)

        def cracks(eid: int, ticks: int, until=lambda: False) -> list:
            """(tick, half of the door - None: another block -, stage) of every crack that is told in so many ticks."""
            told = []
            mark = len(a.cracks)
            for tick in range(1, ticks + 1):
                lock.run(1)
                a.absorb()
                told += [(tick, {w(door): "upper", w((6, 0, 8)): "lower"}.get(pos), stage)
                         for who, pos, stage in a.cracks[mark:] if who == eid]
                mark = len(a.cracks)
                if until():
                    break
            return told

        # ---- whose goals have one: it is behind the others where the tag says so, and nowhere else
        facts = {}
        for mob in ("zombie", "husk", "zombified_piglin"):
            for more in ("", BREAKS):
                begin("normal", mode="creative")
                eid, tag = zombie(more, mob)
                lock.run(3)
                a.absorb()
                facts[f"{mob}{more}"] = (goals(eid), of_tag(tag, "CanBreakDoors"))
        out.append(("who breaks doors", facts))
        # ---- on hard: every crack in its tick, and the door gone - with what is told of it and what it leaves
        begin("hard")
        eid, tag = zombie(BREAKS + HURT)
        known, events = len(a.added), len(a.level_events)
        told = cracks(eid, 300, until=lambda: any(kind == 1021 for kind, *_ in a.level_events[events:]))
        names = _state_names()
        halves = {w((6, y, 8)): half for y, half in ((0, "lower"), (1, "upper"))}
        facts = {"cracks": told, "it stands at": (asked(tag) or {}).get("pos"),
                 "the door": [a.block(*w((6, y, 8))) for y in (0, 1)],
                 "events": [(kind, halves.get(pos), names.get(data, data)) for kind, pos, data in a.level_events[events:] if kind != 1019],
                 "it beat on the door": any(kind == 1019 and pos == w(door) for kind, pos, _ in a.level_events[events:]),
                 "leaves": items_of(known)}
        facts["cracks behind that"] = cracks(eid, 6)
        out.append(("a zombie breaks a door", facts))
        # ---- on normal it stands there; harder, it begins - easier again, it ends
        begin("normal")
        eid, tag = zombie(BREAKS + HURT)
        facts = {"on normal": cracks(eid, 60), "it stands at": (asked(tag) or {}).get("pos")}
        lock.console("difficulty hard")
        facts["on hard"] = cracks(eid, 30)
        lock.console("difficulty normal")
        facts["on normal again"] = cracks(eid, 6)
        lock.console("difficulty hard")
        facts["on hard again"] = cracks(eid, 30)    # (from the beginning: "breakTime = 0")
        out.append(("a zombie at a door, as the difficulty changes", facts))
        # ---- a door of iron, and a zombie that does not break doors: no way to B, and no crack
        for name, kind, more in (("a door of iron", "iron_door", BREAKS), ("a zombie that breaks no doors", "oak_door", "")):
            begin("hard", kind)
            eid, tag = zombie(more + HURT)
            path = None
            for _ in range(4):
                lock.run(1)
                a.absorb()
                path = path or a.values.get((eid, PATHS))
            out.append((name, {"its way": path and (path["reached"], [tuple(v - o for v, o in zip(n["pos"], w((0, 0, 0)))) for n in path["nodes"]]),
                               "cracks": cracks(eid, 60)}))
        begin("normal", mode="creative")
        lock.console(f"effect clear {name_b}")
        away()
        clear_plot()
        lock.console("time set 1000")
        lock.console("difficulty peaceful")
        return out

    def vindicator_part() -> list:
        """A vindicator, step by step: (name, {fact: value}). Whether it leads (six in a hundred) is drawn, and is told as
        that what it wears on its head and what its tag says of it agree."""
        out = []
        ints = struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name_b)))
        HURT = ",OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1"
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0.0d}]'
        x, sy, sz = w((9, 0, 8))
        seq = [7000]

        def begin(mode: str = "creative", bx: int = 3) -> None:
            lock.console("kill @e[type=vindicator]")    # (what goes out of the world lives a while: no other is about)
            away()
            clear_plot()
            lock.console("time set 18000")
            lock.console("difficulty normal")
            lock.console(f"gamemode {mode} {name_b}")
            px, py, pz = w((bx, 0, 8))
            lock.console(f"tp {name_b} {px + 0.5!r} {py} {pz + 0.5!r}")
            if mode == "survival":      # (whole and fed again)
                lock.console(f"effect give {name_b} minecraft:instant_health 1 20 true")
                lock.console(f"effect give {name_b} minecraft:saturation 1 20 true")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()

        def step(ticks: int) -> None:
            for _ in range(ticks):
                lock.run(1)
                a.absorb()
                b.absorb()

        def goals(eid: int) -> list:
            return [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []]

        def goes_for(eid: int) -> tuple | None:
            """The block its attack is on its way to, of the plot. (One that attacks nobody strolls when a draw says so.)"""
            path = a.values.get((eid, PATHS)) if "MeleeAttackGoal" in running(eid) else None
            return path and tuple(v - o for v, o in zip(path["target"], w((0, 0, 0))))

        KEYS = ("CanJoinRaid", "Patrolling", "Wave", "Johnny", "patrol_target")
        # ---- as it is made: by a command without a tag, and by eggs
        begin()
        known = len(a.added)
        lock.console(f"summon minecraft:vindicator {x + 0.5!r} {sy} {sz + 0.5!r}")
        lock.sync()
        step(4)
        made = new_of("kVindicator", known)
        eid = made[0] if made else -1
        one = "@e[type=vindicator,limit=1]"
        leads = query(one, "PatrolLeader")
        worn = {slot: ITEM_NAME.get(stack[0]) for slot, stack in sorted(a.worn.get(eid, {}).items())}
        out.append(("a vindicator is made", {
            "made": len(made), "holds": worn.get(0), "its head says whether it leads": (5 in worn) == (leads == "1b"),
            "tag": {key: query(one, key) for key in KEYS}, "goals": goals(eid)}))
        for name, comps in (("an egg", None), ("an egg called Johnny", {"kCustomName": mc.nbt("Johnny")}),
                            ("an egg whose tag says otherwise",
                             {"kEntityData": mc.varint(TYPE["kVindicator"]) + mc.nbt({"CanJoinRaid": False})})):
            begin(bx=7)
            known = len(a.added)
            b.give(36, "kVindicatorSpawnEgg", 1, comps)
            lock.sync()
            seq[0] += 1
            b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*w((9, -1, 8))) + mc.varint(1) +
                     struct.pack(">fff", 0.5, 1.0, 0.5) + bytes(2) + mc.varint(seq[0]))
            lock.sync()
            b.give(36, None)
            step(2)
            made = new_of("kVindicator", known)
            out.append((f"a vindicator of {name}", {"made": len(made), "holds": query(one, "equipment.mainhand.id"),
                                                    "tag": {key: query(one, key) for key in KEYS}}))
        # ---- B has hurt it: it comes, and hits with its axe
        begin("survival")
        eid, tag = summon_even("vindicator", x + 0.5, float(sy), sz + 0.5,
                               HURT % ints + ',equipment:{mainhand:{id:"minecraft:iron_axe"}}')
        had, hit = b.health, None
        for tick in range(1, 80):
            step(1)
            if b.health is not None and had is not None and b.health < had:
                hit = (tick, had - b.health)
                break
            had = b.health
        out.append(("a vindicator hits", {"hit": hit, "it stands at": (asked(tag) or {}).get("pos"), "running": running(eid)}))
        begin("survival")       # (B is whole again for whoever comes next)
        # ---- who hit it, and whether it goes for it
        for kind in ("pillager", "witch", "cow"):
            begin()
            _, by = summon_even(kind, x + 0.5, float(sy), sz + 3.5, ",NoAI:1b")
            who = [int(v) for v in re.findall(r"-?\d+", (of_tag(by, "UUID") or "").replace("I;", ""))]
            eid, tag = summon_even("vindicator", x + 0.5, float(sy), sz + 0.5, STILL + HURT % tuple(who))
            step(6)
            out.append((f"a vindicator that a {kind} hit", {"runs": "MeleeAttackGoal" in running(eid), "goes for": goes_for(eid)}))
        # ---- Johnny: by a name tag, and not by the name in a tag; an armor stand and an illager nearer than the cow
        begin(bx=7)
        summon_even("armor_stand", x + 0.5, float(sy), sz - 1.5)
        summon_even("pillager", x + 0.5, float(sy), sz + 2.5, ",NoAI:1b")
        summon_even("cow", x + 0.5, float(sy), sz + 5.5, ",NoAI:1b")
        eid, tag = summon_even("vindicator", x + 0.5, float(sy), sz + 0.5, STILL + ',CustomName:"Johnny"')
        step(20)
        facts = {"named by its tag": (of_tag(tag, "Johnny"), "MeleeAttackGoal" in running(eid))}
        for name in ("johnny", "Johnny", "Bob"):
            b.give(36, "kNameTag", 1, {"kCustomName": mc.nbt(name)})
            lock.sync()
            b.c.send("interact", mc.interact(eid))
            lock.sync()
            step(24)        # (its attack asks once in twenty ticks whether it has a target)
            facts[f"then called {name}"] = (of_tag(tag, "Johnny"), "MeleeAttackGoal" in running(eid), goes_for(eid))
        out.append(("a vindicator called Johnny", facts))
        # ---- ...and who stands behind a wall one block high: a calf's eyes are lower than a cow's
        facts = {}
        for name, age in (("a calf", -24000), ("a cow", 0)):
            begin()
            lock.console(f"setblock {at((9, 0, 12))} minecraft:stone")
            summon_even("cow", x + 0.5, float(sy), sz + 5.5, f",NoAI:1b,Age:{age}")
            eid, tag = summon_even("vindicator", x + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b,Johnny:1b")
            step(24)
            facts[name] = ("MeleeAttackGoal" in running(eid), goes_for(eid))
        out.append(("Johnny, and who stands behind a low wall", facts))
        begin()
        lock.console("time set 1000")
        lock.console("difficulty peaceful")
        return out

    def villager_part() -> list:
        """A villager that a zombie kills, and the way back, step by step: (name, {fact: value}). Neither is asked to think (NoAI), and the
        blows are /damage's, by the one that stands there: nothing is drawn but on normal."""
        out = []
        uuid_b = "[I; %d, %d, %d, %d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name_b)))
        spot, by = w((5, 0, 8)), w((8, 0, 8))
        IDLE = ",NoAI:1b"
        OLAF = (',CustomName:"Olaf",Xp:70,VillagerData:{type:"minecraft:desert",profession:"minecraft:mason",level:3},CanPickUpLoot:1b,'
                'Offers:{Recipes:[{buy:{id:"minecraft:clay_ball",count:10},sell:{id:"minecraft:emerald",count:1}}]},'
                'Gossips:[{Type:"trading",Value:9,Target:[I;1,2,3,4]}],equipment:{head:{id:"minecraft:iron_helmet",count:1}}')

        def begin(difficulty: str) -> None:
            away()
            clear_plot()
            lock.console("time set 18000")
            lock.console(f"difficulty {difficulty}")
            lock.console(f"gamemode creative {name_b}")
            x, y, z = w((3, 0, 8))
            lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r} -90 0")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()

        def summoned_at(mob: str, place: tuple, more: str) -> tuple:
            return summon_even(mob, place[0] + 0.5, float(place[1]), place[2] + 0.5, more)

        def heard(events: int) -> list:
            """What is seen and heard of a place: (level event, where it is from the plot's corner)."""
            corner = w((0, 0, 0))
            return [(kind, tuple(v - o for v, o in zip(pos, corner))) for kind, pos, _ in a.level_events[events:]]

        def of_it(tag: str) -> dict:
            """What there is of the one of that tag: what a client is told, and what it is saved as."""
            facts = {key: of_tag(tag, key) for key in ("VillagerData", "VillagerDataFinalized", "Offers", "Xp", "CustomName", "Health", "Pos",
                                                       "CanPickUpLoot", "PersistenceRequired", "NoAI", "Tags", "equipment", "drop_chances",
                                                       "IsBaby", "Age", "ConversionTime")}
            # (A gossip container is a map of maps, and saves in no order of its own.)
            count = 0
            while count < 6 and of_tag(tag, f"Gossips[{count}]") is not None:
                count += 1
            facts["Gossips"] = sorted(tuple(of_tag(tag, f"Gossips[{i}].{key}") or "" for key in ("Target", "Type", "Value")) for i in range(count))
            # (Whom it has heard of that nobody named is another on every server; and so is the number in its tag, for of those that
            # are summoned the odd ones are thrown away.)
            facts["Gossips"] = sorted(("somebody" if target not in (uuid_b, "[I; 1, 2, 3, 4]", "[I; 9, 9, 9, 9]") else target, *rest)
                                      for target, *rest in facts["Gossips"])
            facts["Tags"] = facts["Tags"] == f'["mp", "{tag}"]'
            return facts

        def effects(tag: str) -> list:
            """(They are kept in no order.)"""
            return sorted(filter(None, (of_tag(tag, f"active_effects[{i}].id") for i in range(4))))

        def told(eid: int, what: int, young: int) -> dict:
            """What a client is told it is (the accessor of either class), and whether it is young."""
            data = a.data.get(eid, {})
            return {"is": data.get(what), "young": bool(data.get(young))}

        def killed(name: str, killer: str, difficulty: str, more: str = OLAF, blow: str = "minecraft:mob_attack") -> None:
            """A villager dies by a blow of whoever stands beside it: who is there then, and twenty ticks on."""
            begin(difficulty)
            eid, tag = summoned_at("villager", spot, IDLE + more)
            _, killer_tag = summoned_at(killer, by, IDLE)
            known, seen, events = len(a.added), len(a.events), len(a.level_events)
            lock.console(f"damage @e[tag={tag},limit=1] 100 {blow} by @e[tag={killer_tag},limit=1]")
            lock.sync()
            a.absorb()
            turned = new_of("kZombieVillager", known)
            facts = {"zombie villagers": len(turned), "heard": heard(events),
                     "seen of the villager": [what for who, what in a.events[seen:] if who == eid]}
            if turned:
                facts.update(of_it(tag))
                facts["told"] = told(turned[0], mc.ZOMBIE_VILLAGER_DATA["kVillagerData"], ZOMBIE_DATA["kBaby"])
            lock.run(22)
            a.absorb()
            facts["is there after its death"] = eid in a.mobs
            facts["leaves"] = items_of(known)
            out.append((name, facts))

        killed("a villager that a zombie kills, on hard", "zombie", "hard")
        killed("a young one that a husk kills, on hard", "husk", "hard", ',Age:-20000,VillagerData:{type:"minecraft:snow",profession:"minecraft:none",level:1}')
        killed("one that a zombified piglin kills, on hard", "zombified_piglin", "hard")
        killed("one that a drowned kills, on hard", "drowned", "hard")
        killed("one that a silent zombie villager kills, on hard", "zombie_villager", "hard", ",Silent:1b" + OLAF)
        killed("one that a skeleton kills, on hard", "skeleton", "hard")
        killed("one that a zombie kills, on easy", "zombie", "easy")
        # ---- on normal: one of two ("random.nextBoolean()")
        begin("normal")
        _, killer_tag = summoned_at("zombie", w((14, 0, 14)), IDLE)
        known = len(a.added)
        for i in range(30):
            x, y, z = w((1 + i % 10, 0, 1 + i // 10))
            lock.console(f'summon minecraft:villager {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp","many"],NoAI:1b}}')
        lock.sync()
        for _ in range(30):
            lock.console(f"damage @e[tag=many,type=villager,limit=1] 100 minecraft:mob_attack by @e[tag={killer_tag},limit=1]")
        lock.run(22)
        a.absorb()
        left = sum(1 for eid in set(a.added[known:]) if eid in a.mobs and a.mobs[eid][0] == TYPE["kVillager"])
        out.append(("thirty that a zombie kills, on normal", {"some": 0 < len(new_of("kZombieVillager", known)) < 30, "villagers": left}))

        # ================================================================ the way back
        for name, more in (("a golden apple for a zombie villager", ""),
                           ("a golden apple for one that is weak", ',active_effects:[{id:"minecraft:weakness",duration:900}]')):
            begin("normal")
            eid, tag = summoned_at("zombie_villager", spot, IDLE + more)
            b.give(36, "kGoldenApple", 2)       # (while she may: a survivor gives herself nothing)
            b.select(0)
            lock.sync()
            lock.console(f"gamemode survival {name_b}")
            lock.sync()
            a.absorb()
            seen = len(a.events)
            b.c.send("interact", mc.interact(eid))
            lock.sync()
            a.absorb()
            left = int(of_tag(tag, "ConversionTime") or 0)
            facts = {"left in the hand": query(name_b, "SelectedItem.count"), "seen": [what for who, what in a.events[seen:] if who == eid],
                     "shakes": a.data.get(eid, {}).get(mc.ZOMBIE_VILLAGER_DATA["kConverting"]), "counts": 3600 <= left <= 6000,
                     "by B": of_tag(tag, "ConversionPlayer") == uuid_b, "effect": of_tag(tag, "active_effects[0].id"),
                     "as long": of_tag(tag, "active_effects[0].duration") == str(left), "another": of_tag(tag, "active_effects[1].id")}
            lock.run(5)
            facts["five ticks on"] = left - int(of_tag(tag, "ConversionTime") or 0)
            out.append((name, facts))
        for name, more in (("the end of a cure, by B", OLAF + ",drop_chances:{head:2.0f},ConversionPlayer:" + uuid_b),
                           ("the end of a young one's cure, by nobody here", ',IsBaby:1b,ConversionPlayer:[I;9,9,9,9],'
                            'VillagerData:{type:"minecraft:snow",profession:"minecraft:none",level:1},equipment:{mainhand:{id:"minecraft:stick",count:1}}')):
            begin("normal")
            eid, tag = summoned_at("zombie_villager", spot, IDLE + ",ConversionTime:5" + more)
            known, events = len(a.added), len(a.level_events)
            became = None
            for tick in range(1, 12):
                lock.run(1)
                a.absorb()
                if new_of("kVillager", known):
                    became = tick
                    break
            facts = {"is a villager in tick": became, "heard": heard(events), "leaves": items_of(known), **of_it(tag),
                     "effects": effects(tag)}
            if became:
                facts["told"] = told(new_of("kVillager", known)[0], mc.VILLAGER_DATA["kVillagerData"], mc.AGEABLE_DATA["kBaby"])
            out.append((name, facts))
        away()
        clear_plot()
        lock.console("time set 1000")
        lock.console("difficulty peaceful")
        return out

    def lightning_part() -> list:
        """A bolt (/summon) on whoever stands there, after its first tick and after its second: (name, {fact: value}). None of them
        thinks, and nothing is lit (fire_spread_radius_around_player 0). When a bolt is seen again after that is drawn: it is sent
        out of the world before."""
        out = []
        x, y, z = w((8, 0, 8))
        KEYS = ("Health", "Fire", "HurtTime", "DeathTime", "powered", "Type", "PersistenceRequired", "CanPickUpLoot", "CustomName", "Age",
                "IsBaby", "NoAI", "drop_chances")

        def begin(difficulty: str) -> None:
            away()
            clear_plot()
            lock.console("time set 18000")
            lock.console(f"difficulty {difficulty}")
            lock.console("gamerule minecraft:fire_spread_radius_around_player 0")
            lock.console(f"gamemode creative {name_b}")
            px, py, pz = w((1, 0, 1))
            lock.console(f"tp {name_b} {px + 0.5!r} {py} {pz + 0.5!r}")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()

        def now(tag: str, known: int, first: int) -> dict:
            """What there is of the one of that tag - whatever it is by now -, and what else has come."""
            facts = {key: of_tag(tag, key) for key in KEYS}
            facts["is"] = sorted(TYPE_NAME.get(a.mobs[eid][0], "?") for eid in {first, *a.added[known:]}
                                 if eid in a.mobs and a.mobs[eid][0] not in (TYPE["kLightningBolt"], TYPE["kItem"]) and a.mobs[eid][1][1] > FLOOR - 8)
            # (What lies there, but for a turtle's seagrass: none, one or two.)
            facts["leaves"] = sorted(set(items_of(known)) - {ITEM_NAME[mc.ITEM["kSeagrass"]]})
            # (What a zombified piglin holds is drawn: a sword, or a spear. And in which tick a witch that is hurt drinks something.)
            facts["holds"] = (of_tag(tag, "equipment.mainhand.id") or "nothing").replace("golden_spear", "golden_sword")
            if facts["is"] == ["kWitch"]:
                facts["holds"] = "drawn"
            return facts

        def struck(name: str, mob: str, more: str = "", difficulty: str = "normal", bolts: int = 1) -> None:
            begin(difficulty)
            eid, tag = summon_even(mob, x + 0.5, float(y), z + 0.5, ",NoAI:1b" + more)
            facts = {}
            for bolt in range(1, bolts + 1):
                known, heard = len(a.added), len(a.sounds)
                lock.console(f"summon minecraft:lightning_bolt {x + 0.5!r} {y} {z + 0.5!r}")
                for tick in (1, 2):
                    lock.run(1)
                    a.absorb()
                    b.absorb()
                    facts[f"bolt {bolt}, tick {tick}"] = now(tag, known, eid)
                facts[f"bolt {bolt}, converted with a sound"] = a.sounds[heard:].count(mc.SOUND["kEntityMooshroomConvert"])
                lock.console(f"tp @e[type=minecraft:lightning_bolt] {ox} -300 {oz}")
                lock.run(24)        # (no blow of the last counts against the next: Entity.invulnerableTime)
                a.absorb()
                b.absorb()
            out.append((name, facts))

        NAMED = ',CustomName:"Olaf",CanPickUpLoot:1b'
        struck("a cow", "cow")
        struck("a zombie", "zombie")
        struck("a blaze, which does not burn", "blaze")
        struck("one that is invulnerable", "cow", ",Invulnerable:1b")
        struck("a pig", "pig", NAMED)
        struck("a piglet", "pig", ",Age:-20000")
        struck("a pig, on peaceful", "pig", NAMED, "peaceful")
        struck("a villager", "villager", NAMED)
        struck("a young villager", "villager", ",Age:-20000")
        struck("a villager, on peaceful", "villager", NAMED, "peaceful")
        struck("a creeper", "creeper")
        struck("a mooshroom, by two bolts", "mooshroom", ',Type:"red"', bolts=2)
        struck("a turtle", "turtle")
        struck("an armor stand", "armor_stand")
        begin("normal")
        lock.console("gamerule minecraft:fire_spread_radius_around_player 128")
        lock.console("difficulty peaceful")
        lock.console("time set 1000")
        away()
        return out

    def ticks_part() -> list:
        """What a mob knows by the count of its ticks, what a command makes of it, whom peace takes: (name, {fact: value})."""
        out = []
        STILL, SINCE = ',attributes:[{id:"minecraft:movement_speed",base:0.0d}]', "ticks_since_last_hurt_by_mob"
        x, sy, sz = w((9, 0, 8))

        def begin(mode: str = "creative") -> None:
            away()
            clear_plot()
            lock.console("time set 18000")
            lock.console("difficulty normal")
            lock.console(f"gamemode {mode} {name_b}")
            px, py, pz = w((3, 0, 8))
            lock.console(f"tp {name_b} {px + 0.5!r} {py} {pz + 0.5!r}")
            b.give(36, None)
            b.select(0)
            lock.sync()
            step(2)

        def step(ticks: int) -> None:
            for _ in range(ticks):
                lock.run(1)
                a.absorb()
                b.absorb()

        def told() -> None:
            """What a tick changed is shown with an update of its entity: every third loop, also of a game that stands."""
            for _ in range(4):
                lock.sync()
            a.absorb()
            b.absorb()

        def golem() -> tuple:
            return summon_even("iron_golem", x + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")

        def hit(tag: str) -> str | None:
            """B hits it: how many ticks ago that was, as its tag says at once."""
            lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by {name_b}")
            lock.sync()
            return of_tag(tag, SINCE)

        # ---- hit before its first tick, and after it
        begin("survival")
        eid, tag = golem()
        facts = {"ticks since, at once": hit(tag)}
        step(7)
        facts["ticks since, seven on"] = of_tag(tag, SINCE)
        step(33)
        facts["it attacks"] = "MeleeAttackGoal" in running(eid)
        facts["ticks since, hit again"] = hit(tag)
        step(25)        # (its attack asks once in twenty ticks whether it has a target)
        facts["it attacks then"] = "MeleeAttackGoal" in running(eid)
        out.append(("a golem hit before its first tick", facts))
        # ---- how long it knows of it: B may be attacked so many ticks behind the hit. (Its id is even, so its selectors look
        # with its even ticks: with the very next.)
        facts = {}
        for ticks in (99, 100):
            begin()
            eid, tag = golem()
            step(2 + (ticks + 1) % 2)
            hit(tag)
            step(ticks)
            lock.console(f"gamemode survival {name_b}")
            lock.sync()
            step(25)
            facts[f"it attacks who may be attacked {ticks} ticks on"] = "MeleeAttackGoal" in running(eid)
        out.append(("a golem remembers a hit", facts))
        # ---- cows turned and sent by a command, too far from both players to look at them
        begin()
        slow = ',attributes:[{id:"minecraft:movement_speed",base:0.02d}]'
        herd = []
        for i in range(7):
            cx, cy, cz = w((14, 0, 2 + 2 * i))
            herd.append((*summon_even("cow", cx + 0.5, float(cy), cz + 0.5, slow), (cx + 0.5, cy, cz + 0.5)))
        step(2)

        def sent(how=lambda *place: "") -> None:
            """Each of them put where it was made, and `how` it is turned there; and a tick."""
            for _, tag, place in herd:
                lock.console(f"tp @e[tag={tag},limit=1] {'%r %r %r' % place} {how(*place)}".rstrip())
            lock.sync()
            step(1)
            told()

        def heads() -> int | None:
            """Where the heads of most of them are turned to: a byte, 256 to the circle."""
            seen = [a.heads.get(eid) for eid, _, _ in herd]
            most = max(set(seen), key=seen.count)
            return most if seen.count(most) >= 4 else None

        facts = {}
        sent(lambda px, py, pz: "facing %r %r %r" % (px + 10, py, pz))
        facts["a tick after they were turned to a place"] = heads()
        sent(lambda *_: "0 0")
        facts["a tick after they were turned by angles"] = heads()
        for _, tag, _ in herd:
            lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by {name_b}")
        lock.sync()
        step(45)        # (they run, slowly, and ask for no other place any more: the hit is forgotten after forty)
        going = [eid for eid, _, _ in herd if a.values.get((eid, PATHS))]
        facts["most of them run"] = len(going) >= 5
        sent()
        facts["most of those go on, sent elsewhere"] = sum(bool(a.values.get((eid, PATHS))) for eid in going) > 2
        out.append(("cows turned and sent by a command", facts))
        # ---- an open shulker sent to another block: half a block over its floor the nearest floor is the next one up
        begin()
        facts = {}
        eid, tag = summon_even("shulker", x + 0.5, float(sy), sz + 0.5, ",NoAI:1b,Peek:100b")
        for name, dx, dy, ticks in (("half a block up, before its first tick", 1, 0.5, 1), ("a block to the side", 2, 1.0, 0),
                                    ("0.4 of a block up", 1, 1.4, 0), ("half a block up", 2, 2.5, 0)):
            lock.console(f"tp @e[tag={tag},limit=1] {x + dx + 0.5!r} {sy + dy!r} {sz + 0.5!r}")
            lock.sync()
            st = asked(tag)
            facts[name] = (st and st["pos"][1] - sy, of_tag(tag, "Peek"))
            step(ticks)
        out.append(("an open shulker sent elsewhere", facts))
        # ---- a world that turns peaceful, and its first tick
        begin()
        KINDS = ("zombie", "drowned", "zombie_villager", "slime", "magma_cube", "ghast", "phantom", "guardian", "witch", "pillager", "evoker",
                 "ravager", "vex", "breeze", "piglin", "piglin_brute", "hoglin", "zoglin", "shulker", "silverfish", "enderman", "cow",
                 "wolf", "iron_golem", "snow_golem", "villager")
        known = len(a.added)
        for i, kind in enumerate(KINDS):
            cx, cy, cz = w((1 + 3 * (i % 5), 0, 1 + 3 * (i // 5)))
            lock.console(f'summon minecraft:{kind} {cx + 0.5!r} {cy} {cz + 0.5!r} {{Tags:["mp"],NoAI:1b,PersistenceRequired:1b,Silent:1b}}')
        lock.sync()
        step(2)
        name_of = {v: k for k, v in TYPE.items()}

        def left() -> list:
            return sorted(name_of[a.mobs[eid][0]] for eid in set(a.added[known:]) if eid in a.mobs)

        facts = {"made": left()}
        lock.console("difficulty peaceful")
        lock.sync()
        told()
        facts["peaceful, before a tick"] = left()
        step(1)
        told()
        facts["peaceful, after it"] = left()
        out.append(("a world turns peaceful", facts))
        away()
        lock.console("time set 1000")
        lock.console("difficulty peaceful")
        return out

    def pickup_part() -> list:
        """What a mob picks up, and what a dispenser puts on, step by step: (name, {fact: value}). None of them moves (NoAI:
        what lies by a mob is Mob.aiStep's, whether it thinks or not)."""
        out = []
        (sx, sy, sz) = w(START)
        MAY = ",CanPickUpLoot:1b"
        CERTAIN = ",drop_chances:{mainhand:2.0f,offhand:2.0f,head:2.0f}"
        EQUIP = {mc.ITEM_INFO[name]["equip_sound"] for name in ("iron_helmet", "leather_helmet", "diamond_helmet", "carved_pumpkin",
                                                                "shield", "iron_chestplate", "iron_horse_armor")}
        EQUIP |= {mc.SOUND[name] for name in ("kEntityPigSaddle", "kEntityCamelSaddle", "kEntityCamelHuskSaddle")}
        SLOTS = ("mainhand", "offhand", "feet", "legs", "chest", "head", "body", "saddle")

        def begin() -> None:
            away()
            clear_plot()
            lock.console("time set 18000")
            lock.console(f"gamemode creative {name_b}")
            x, y, z = w(GOAL)
            lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()

        def summon(mob: str, more: str, x: float = sx + 0.5, z: float = sz + 0.5) -> tuple:
            """A mob that does not think, and has stood for two ticks (what is put on in an entity's first is not heard)."""
            summoned[0] += 1
            tag, known = f"mw{summoned[0]}", len(a.added)
            lock.console(f'summon minecraft:{mob} {x!r} {float(sy)!r} {z!r} {{Tags:["mp","{tag}"],NoAI:1b{more}}}')
            lock.sync()
            lock.run(2)
            a.absorb()
            made = [eid for eid in a.added[known:] if a.mobs.get(eid, (None,))[0] == TYPE["k" + "".join(p.capitalize() for p in mob.split("_"))]]
            return (made[0] if made else None), tag

        def stack(item) -> str:
            name, count, more = (item, 1, "") if isinstance(item, str) else item
            return f'{{id:"minecraft:{name}",count:{count}{more}}}'

        def parts(text: str | None) -> list | None:
            """A compound as it is printed, whatever order its keys are printed in."""
            return None if text is None else sorted(part for part in re.split(r"[{},]\s*", text) if part)

        def state(eid: int, tag: str, known: int) -> dict:
            """What it has now - as it is shown, and of each of these its tag -, and what lies there."""
            shown = sorted(a.worn.get(eid, {}).items())
            return {"shown": [(SLOTS[slot], ITEM_NAME.get(st[0], st[0]), st[1]) for slot, st in shown],
                    "has": {SLOTS[slot]: parts(of_tag(tag, f"equipment.{SLOTS[slot]}")) for slot, _ in shown},
                    "drops by": parts(of_tag(tag, "drop_chances")), "is kept": of_tag(tag, "PersistenceRequired"),
                    "lies there": items_of(known)}

        def step(name: str, mob: str, more: str, *lies, ticks: int = 4, dx: float = 1.0, delay: int = 0) -> tuple:
            """A mob, and the items `lies` a block from it, for so many ticks."""
            begin()
            eid, tag = summon(mob, more)
            known = len(a.added)
            for item in lies:
                lock.console(f"summon minecraft:item {sx + 0.5 + dx!r} {float(sy)!r} {sz + 0.5!r} {{Item:{stack(item)},PickupDelay:{delay}s}}")
            lock.sync()
            a.absorb()
            facts = {}
            for tick in range(1, ticks + 1):
                takes, sounds = len(a.takes), len(a.sounds)
                lock.run(1)
                a.absorb()
                took = [(ITEM_NAME.get(item, item), who == eid, count) for item, who, count in a.takes[takes:]]
                heard = [sound for sound in a.sounds[sounds:] if sound in EQUIP]
                if took or heard:
                    facts[f"tick {tick}"] = {"takes": took, "is heard": heard}
            facts.update(state(eid, tag, known))
            out.append((name, facts))
            return eid, tag

        def holds(item: str, slot: str = "mainhand", more: str = "") -> str:
            return f',equipment:{{{slot}:{{id:"minecraft:{item}"{more}}}}}{CERTAIN}'

        enchanted = lambda name, level: f',components:{{"minecraft:enchantments":{{"minecraft:{name}":{level}}}}}'
        lock.console("difficulty normal")
        # ---- who, where and when
        step("a zombie that may not", "zombie", "", "iron_sword")
        step("a zombie and a sword", "zombie", MAY, "stone_sword")
        step("a zombie and a sword further off", "zombie", MAY, "stone_sword", dx=1.5)
        step("a zombie and a sword just within reach", "zombie", MAY, "stone_sword", dx=1.42)
        step("a zombie and a sword that was just dropped", "zombie", MAY, "stone_sword", delay=10, ticks=14)
        step("a zombie and three things", "zombie", MAY, "stick", "stone_sword", "iron_sword", ticks=6)
        # ---- one in the place of another
        step("a harder hit", "zombie", MAY + holds("stone_sword"), "iron_sword")
        step("a softer hit", "zombie", MAY + holds("iron_sword"), "stone_sword")
        step("a harder hit by its enchantment alone", "zombie", MAY + holds("iron_sword"), ("stone_sword", 1, enchanted("sharpness", 5)))
        step("what is gone for it", "zombie", MAY + ',equipment:{mainhand:{id:"minecraft:stone_sword"}},drop_chances:{mainhand:0.0f}', "iron_sword")
        step("the same", "zombie", MAY + holds("iron_sword"), "iron_sword")
        step("the same, enchanted", "zombie", MAY + holds("iron_sword"), ("iron_sword", 1, enchanted("unbreaking", 1)))
        step("the same, less worn", "zombie", MAY + holds("iron_sword", more=',components:{"minecraft:damage":9}'),
             ("iron_sword", 1, ',components:{"minecraft:damage":8}'))
        step("the same, named", "zombie", MAY + holds("iron_sword"), ("iron_sword", 1, ',components:{"minecraft:custom_name":"A"}'))
        step("a stick for dirt", "zombie", MAY + holds("dirt"), "stick")
        # ---- armour
        step("a helmet", "zombie", MAY, "iron_helmet")
        step("a better helmet", "zombie", MAY + holds("leather_helmet", "head"), "iron_helmet")
        step("a lesser helmet", "zombie", MAY + holds("iron_helmet", "head"), "leather_helmet")
        step("a helmet over a cursed one", "zombie", MAY + holds("leather_helmet", "head", enchanted("binding_curse", 1)), "diamond_helmet")
        step("a shield", "zombie", MAY, "shield")
        step("five pumpkins", "zombie", MAY, ("carved_pumpkin", 5, ""))
        step("armour of a horse", "zombie", MAY, "iron_horse_armor")
        # ---- by class
        for mob in ("zombie", "husk", "zombified_piglin", "skeleton", "cow", "iron_golem"):
            step(f"a glow ink sac by a {mob}", mob, MAY, "glow_ink_sac")
        for mob in ("skeleton", "stray", "wither_skeleton", "zombie"):
            step(f"a spear by a {mob}", mob, MAY, "iron_spear")
            eid, _ = step(f"a bow by a {mob} with a sword", mob, MAY + holds("iron_sword"), "bow")
            lock.run(2)
            a.absorb()
            out.append((f"the goals of a {mob} that found a bow", {"goals": [(p, n) for p, _, n in a.values.get((eid, GOALS)) or []]}))
        step("a crossbow by a wither skeleton", "wither_skeleton", MAY, "crossbow")
        step("a sword by a skeleton with a bow", "skeleton", MAY + holds("bow"), "netherite_sword")
        step("a saddle by a pig", "pig", MAY, "saddle")
        step("a saddle by a piglet", "pig", MAY + ",Age:-24000", "saddle")
        step("a saddle by a camel", "camel", MAY, "saddle")
        step("a saddle by a young camel", "camel", MAY + ",Age:-24000", "saddle")
        step("a sword by a shulker", "shulker", MAY, "iron_sword")

        # ---- a dispenser, with somebody in the block before it or nobody
        def dispenses(name: str, item, mob: str | None, more: str = "") -> None:
            begin()
            x, y, z = START
            eid = tag = None
            if mob is not None:
                eid, tag = summon(mob, more)
            known, events, sounds = len(a.added), len(a.level_events), len(a.sounds)
            lock.console(f"setblock {at((x - 1, y, z))} minecraft:dispenser[facing=east]{{Items:[{{Slot:0b,{stack(item)[1:]}]}}")
            lock.console(f"setblock {at((x - 1, y, z + 1))} minecraft:redstone_block")
            lock.sync()
            lock.run(6)
            a.absorb()
            facts = {"events": sorted(e[0] for e in a.level_events[events:] if e[1] == w((x - 1, y, z))),
                     "is heard": [sound for sound in a.sounds[sounds:] if sound in EQUIP], "lies there": items_of(known)}
            if mob is not None:
                facts.update(state(eid, tag, known))
            out.append((f"a dispenser: {name}", facts))

        dispenses("nobody", "iron_helmet", None)
        dispenses("a zombie that may not", "iron_helmet", "zombie")
        dispenses("a zombie that may", "iron_helmet", "zombie", MAY)
        dispenses("a zombie with a helmet on", "leather_helmet", "zombie", MAY + ',equipment:{mainhand:{id:"minecraft:stick"},'
                                                                               'head:{id:"minecraft:iron_helmet"}}' + CERTAIN)
        dispenses("three heads and a zombie", ("zombie_head", 3, ""), "zombie", MAY)
        # (The two with a behaviour of their own: a golem's head, or a wither's - block_probe, golems -, else somebody's.)
        for head in ("carved_pumpkin", "wither_skeleton_skull"):
            dispenses(f"a {head}, nobody", head, None)
            dispenses(f"a {head} and a zombie", head, "zombie", MAY)
            dispenses(f"a {head} and a zombie that may not", head, "zombie")
            dispenses(f"a {head} and a zombie with a helmet on", head, "zombie", MAY + ',equipment:{head:{id:"minecraft:iron_helmet"}}' + CERTAIN)
        dispenses("a helmet with all it carries on a zombie", ("iron_helmet", 1, ',components:{"minecraft:damage":7,'
                  '"minecraft:enchantments":{"minecraft:protection":2}}'), "zombie", MAY)
        dispenses("armour of a horse on a zombie", "iron_horse_armor", "zombie", MAY)
        dispenses("a shield on a zombie", "shield", "zombie", MAY)
        dispenses("a saddle on a pig", "saddle", "pig")
        dispenses("a saddle on a piglet", "saddle", "pig", ",Age:-24000")
        dispenses("a helmet on a pig", "iron_helmet", "pig")
        dispenses("a saddle on a camel", "saddle", "camel")
        dispenses("a saddle on a camel that has one", "saddle", "camel", ',equipment:{saddle:{id:"minecraft:saddle"}}')
        dispenses("a saddle on a young camel", "saddle", "camel", ",Age:-24000")
        dispenses("a saddle on a camel husk", "saddle", "camel_husk")
        dispenses("a helmet on a camel", "iron_helmet", "camel")
        dispenses("armour of a horse on a camel", "iron_horse_armor", "camel")
        dispenses("a chestplate on an armor stand", "iron_chestplate", "armor_stand")
        dispenses("a chestplate on an armor stand whose chest is shut", "iron_chestplate", "armor_stand", ",DisabledSlots:8")
        dispenses("a shield on an armor stand without arms", "shield", "armor_stand")
        dispenses("a shield on an armor stand with arms", "shield", "armor_stand", ",ShowArms:1b")
        # ---- what is used on who stands there (server/redstone/dispense_items.cpp; how much wool a sheep gives is drawn)
        dispenses("a brush on an armadillo", "brush", "armadillo")           # (first: once one has failed every brush clicks)
        dispenses("a brush on a young armadillo", "brush", "armadillo", ",Age:-24000")
        dispenses("a brush on nobody", "brush", None)
        dispenses("a brush on an armadillo, after it has failed", "brush", "armadillo")
        dispenses("shears on nobody", "shears", None)
        dispenses("shears on a pig", "shears", "pig")
        dispenses("shears on a snow golem", "shears", "snow_golem")
        dispenses("shears on a snow golem without a pumpkin", "shears", "snow_golem", ",Pumpkin:0b")
        dispenses("shears on a shorn sheep", "shears", "sheep", ",Sheared:1b")
        dispenses("shears on a lamb", "shears", "sheep", ",Age:-24000")
        dispenses("shears on a shorn bogged", "shears", "bogged", ",sheared:1b")
        dispenses("shears on a copper golem with a poppy", "shears", "copper_golem", ',equipment:{saddle:{id:"minecraft:poppy"}}')
        dispenses("shears on a copper golem", "shears", "copper_golem")
        dispenses("a block to a sulfur cube", "stone", "sulfur_cube", ",Size:0")
        dispenses("a block to a sulfur cube that has one", "stone", "sulfur_cube", ',Size:0,equipment:{body:{id:"minecraft:dirt"}}')
        dispenses("a block to a sulfur cube that has the same", "stone", "sulfur_cube", ',Size:0,equipment:{body:{id:"minecraft:stone"}}')
        dispenses("TNT to a sulfur cube", "tnt", "sulfur_cube", ",Size:0")
        dispenses("shears on a sulfur cube with a block", "shears", "sulfur_cube", ',Size:0,equipment:{body:{id:"minecraft:stone"}}')

        # ---- who goes into a bucket (server/items/mob_buckets.cpp): taken up by B, and let out by a dispenser of a bucket that says
        # what it is (of one that does not a salmon and a tropical fish are drawn)
        def bucketed(mob: str, more: str, says: str, *keys: str, takes: str = "water_bucket") -> None:
            begin()
            eid, tag = summon(mob, more)
            lock.console(f"clear {name_b}")
            lock.console(f"give {name_b} minecraft:{takes}")
            x, y, z = w(START)
            lock.console(f"tp {name_b} {x + 2.5!r} {y} {z + 0.5!r}")        # (within reach of it)
            b.select(0)
            lock.sync()
            b.c.send("interact", mc.interact(eid))
            lock.sync()
            lock.run(1)
            facts = {"is there still": of_tag(tag, "Health"), "B has": parts(query(name_b, "Inventory"))}
            lock.console(f"clear {name_b}")
            lock.console(f"kill @e[type=minecraft:{mob}]")      # (a young cube is taken up by nobody)
            begin()
            x, y, z = START
            lock.console(f"setblock {at((x - 1, y, z))} minecraft:dispenser[facing=east]{{Items:[{{Slot:0b,id:\"minecraft:{mob}_bucket\",count:1,"
                         f"components:{{{says}}}}}]}}")
            lock.console(f"setblock {at((x - 1, y, z + 1))} minecraft:redstone_block")
            lock.sync()
            lock.run(5)
            for key in keys + ("Health", "Silent"):
                facts[f"let out, its {key}"] = query(f"@e[type=minecraft:{mob},limit=1]", key)
            lock.console(f"kill @e[type=minecraft:{mob}]")
            out.append((f"a bucket: {mob}{' ' + more if more else ''}", facts))

        KEPT = '"minecraft:bucket_entity_data":{Health:2.0f,Silent:1b%s}'
        bucketed("cod", ",Health:2f", KEPT % "", "FromBucket")
        bucketed("salmon", ',type:"large"', KEPT % "" + ',"minecraft:salmon/size":"small"', "FromBucket", "type")
        bucketed("tropical_fish", ",Variant:918529", KEPT % "" + ',"minecraft:tropical_fish/pattern":"betty","minecraft:tropical_fish/base_color":"red",'
                 '"minecraft:tropical_fish/pattern_color":"white"', "FromBucket", "Variant")
        bucketed("pufferfish", ",PuffState:2", KEPT % "", "FromBucket")
        # (One that is kept young: any other is older by the ticks that ran.)
        bucketed("tadpole", ",Age:1234,AgeLocked:1b", KEPT % ",Age:77,AgeLocked:1b", "FromBucket", "Age", "AgeLocked")
        bucketed("axolotl", ",Variant:4,Age:-600,AgeLocked:1b", KEPT % ",Age:-600,AgeLocked:1b" + ',"minecraft:axolotl/variant":"blue"',
                 "FromBucket", "Variant", "Age", "AgeLocked")
        bucketed("sulfur_cube", ',Size:0,equipment:{body:{id:"minecraft:stone"}}', KEPT % "" + ',"minecraft:sulfur_cube_content":{id:"minecraft:stone"}',
                 "from_bucket", "equipment", takes="bucket")
        bucketed("sulfur_cube", ",Size:0,Age:-24000,AgeLocked:1b", KEPT % ",age:-600,age_locked:1b", "from_bucket", "Age", takes="bucket")

        # ---- a stand beside a blast (B out of it, and the crater within the plot)
        def blast(name: str, more: str) -> None:
            """An armor stand five blocks from a TNT that goes off with its first tick: where it is then, and what lies there
            but for the ground."""
            begin()
            lock.console(f"tp {name_b} {park[0]!r} {park[1]} {park[2]!r}")
            lock.sync()
            lock.run(1)
            x, y, z = w((9, 0, 8))
            summoned[0] += 1
            tag, known = f"mw{summoned[0]}", len(a.added)
            lock.console(f'summon minecraft:armor_stand {x - 4.5!r} {float(y)!r} {z + 0.5!r} {{Tags:["mp","{tag}"]{more}}}')
            lock.console(f"summon minecraft:tnt {x + 0.5!r} {float(y)!r} {z + 0.5!r} {{fuse:1s}}")
            lock.sync()
            a.absorb()
            sounds = len(a.sounds)
            lock.run(6)
            a.absorb()
            out.append((f"an armor stand beside a blast: {name}", {
                "stands": of_tag(tag, "Pos"), "wears": parts(of_tag(tag, "equipment")),
                "breaks": a.sounds[sounds:].count(mc.SOUND["kEntityArmorStandBreak"]),
                "lies there": [item for item in items_of(known) if item != "kDirt"]}))

        dressed = (',equipment:{chest:{id:"minecraft:iron_chestplate"},head:{id:"minecraft:iron_helmet",components:'
                   '{"minecraft:enchantments":{"minecraft:vanishing_curse":1}}}}')
        blast("in armour, a piece of it cursed", dressed)
        blast("not seen", dressed + ",Invisible:1b")
        blast("that nothing hurts", dressed + ",Invulnerable:1b")

        # ---- a stand that B strikes, so many ticks after the last time: what is heard, what flies, what is left of it
        def struck(name: str, mode: str, more: str, *pauses: int) -> None:
            begin()
            b.give(36, None)            # (a bare hand)
            b.select(0)
            lock.console(f"gamemode {mode} {name_b}")
            x, y, z = w(GOAL)
            known = len(a.added)
            lock.console(f'summon minecraft:armor_stand {x + 0.5!r} {float(y)!r} {z + 2.5!r} {{Tags:["mp"]{more}}}')
            lock.sync()
            lock.run(2)
            a.absorb()
            (eid,) = new_of("kArmorStand", known)
            facts = {}
            for i, pause in enumerate(pauses, 1):
                if pause:
                    lock.run(pause)
                events, sounds, chips = len(a.events), len(a.sounds), len(a.chips)
                b.c.send("attack", mc.varint(eid))
                b.c.send("punch", b"")
                lock.sync()
                lock.sync()
                a.absorb()
                facts[f"blow {i}, {pause} ticks on"] = {
                    "wobbles": a.events[events:].count((eid, 32)), "breaks": a.sounds[sounds:].count(mc.SOUND["kEntityArmorStandBreak"]),
                    "chips": [(state, [v - o for v, o in zip(at_, (x, y, z))], by, count) for state, at_, by, count in a.chips[chips:]],
                    "is there": eid in a.mobs}
            lock.run(1)
            a.absorb()
            facts["lies there"] = items_of(known)
            facts["is called"] = [stack[2] for stack in (a.data.get(item, {}).get(mc.ITEM_DATA["kItem"]) for item in new_of("kItem", known))
                                  if stack and ITEM_NAME.get(stack[0]) == "kArmorStand"]
            out.append((f"an armor stand that is struck: {name}", facts))

        named = ',CustomName:"Stan"'
        struck("twice at once", "survival", named, 0, 0)
        struck("twice, five ticks apart", "survival", "", 0, 5)
        struck("twice, six ticks apart, and once more", "survival", named, 0, 6, 0)
        struck("in armour, a piece of it cursed", "survival", dressed, 0, 0)
        struck("by a creative player", "creative", named + dressed, 0)
        begin()
        lock.console("time set 1000")
        lock.console("difficulty peaceful")
        return out

    def game_time() -> int:
        """`/time query gametime`, as an operator is answered."""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str("time query gametime"))
        lock.sync()
        for kind, data in a.log[mark:]:
            if kind == "system_chat":
                said = mc.Reader(bytes.fromhex(data)).nbt()
                if isinstance(said, dict) and said.get("translate") == "commands.time.query.gametime":
                    return int(said["with"][0])
        raise SystemExit("/time query gametime was not answered")

    def jockeys_part() -> list:
        """A mob that sits on a mob, step by step: (name, {fact: value}). The one that sits there is made with what it sits on
        (Passengers), so that nothing of either is drawn."""
        out = []
        ints = struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name_b)))
        HURT = ",OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % ints
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        YOUNG = ",Age:-24000"
        BOW = ',equipment:{mainhand:{id:"minecraft:bow"}}'
        origin = w((0, 0, 0))

        def begin(mode: str = "creative", stands: tuple = GOAL) -> None:
            """A plot with nothing on it, by night, and B where a step wants it, whole."""
            away()
            clear_plot()
            lock.console("time set 18000")
            x, y, z = w(stands)
            lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
            lock.console(f"gamemode {mode} {name_b}")
            lock.console(f"effect give {name_b} minecraft:instant_health 1 20 true")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(24)        # (a MeleeAttackGoal looks for the first time in the game's twentieth tick; and what died is gone)
            a.absorb()
            b.absorb()

        def pair(mount: str, its: str, rider: str, more: str, place: tuple = START, dx: float = 0.5) -> tuple:
            """`rider` on `mount`, which has an even id: (its id, its tag, the rider's id, how a command names that)."""
            known = len(a.added)
            x, y, z = w(place)
            eid, tag = summon_even(mount, x + dx, float(y), z + 0.5, its + f',Passengers:[{{id:"minecraft:{rider}",Tags:["mp"],'
                                   f"PersistenceRequired:1b{more}}}]")
            on = [e for e in a.added[known:] if a.mobs.get(e, (None,))[0] == TYPE["k" + "".join(p.capitalize() for p in rider.split("_"))]]
            return eid, tag, on[-1], str(uuid.UUID(bytes=a.uuids[on[-1]]))

        def numbers(selector: str, path: str) -> list | None:
            text = query(selector, path)
            return None if text is None else [float(v) + 0.0 for v in re.findall(r"-?[0-9.]+(?:E-?[0-9]+)?(?=[df])", text)]

        def seat(tag: str, rider: str) -> list | None:
            """Where who sits there is, from where what it sits on is."""
            on, who = numbers(f"@e[tag={tag},limit=1]", "Pos"), numbers(rider, "Pos")
            return on and who and [round(p - q, 9) for p, q in zip(who, on)]

        def way(tag: str, ticks: int, within: int = 40) -> dict:
            """Where a mount is, how fast and which way it is turned, for so many ticks from the one it first moves in."""
            facts, at_first, begun = {}, numbers(f"@e[tag={tag},limit=1]", "Pos"), 0
            for tick in range(1, within + ticks + 1):
                lock.run(1)
                pos, vel, rot = (numbers(f"@e[tag={tag},limit=1]", key) for key in ("Pos", "Motion", "Rotation"))
                if pos is None or (not begun and tick > within):
                    break
                if not begun and pos != at_first:
                    begun = tick
                    facts["it goes in tick"] = tick
                if begun:
                    facts[f"tick {tick - begun + 1}"] = ([p - o for p, o in zip(pos, origin)], vel, rot and rot[0])
                    if tick - begun + 1 == ticks:
                        break
            a.absorb()
            return facts

        def ran(eid: int, ticks: int) -> list:
            """The goals of a mob that run in any of so many ticks."""
            did = set()
            for _ in range(ticks):
                lock.run(1)
                a.absorb()
                did |= set(running(eid))
            return sorted(did)

        def hits_b(ticks: int) -> bool:
            b.absorb()
            had = b.health
            for _ in range(ticks):
                lock.run(1)
                b.absorb()
                if b.health is not None and had is not None and b.health < had:
                    return True
            return False

        lock.console("difficulty normal")
        lock.console("gamerule minecraft:natural_health_regeneration false")
        # ---- who steers: a young zombie its chicken, a skeleton its spider - until its bow has seen B for twenty ticks (what it does
        # then is drawn), a zombie a pig, a cow a pig (every mob does); and what the one below does of its own meanwhile
        for name, mount, its, rider, more, ticks, waits in (
                ("a young zombie on a chicken", "chicken", ",OnGround:1b", "zombie", ",IsBaby:1b" + HURT, 30, 16),
                ("a zombie on a pig", "pig", ",OnGround:1b", "zombie", HURT, 24, 16),
                ("a zombie on a spider", "spider", ",OnGround:1b", "zombie", HURT, 20, 16),
                ("a skeleton on a spider", "spider", ",OnGround:1b", "skeleton", BOW + HURT, 17, 0)):
            # (Who was hurt by B goes for it, east - half a block south of that on a spider, which is wide -: with a bow at once, else when
            # its MeleeAttackGoal first looks, some twenty ticks on. Until then two things are drawn, and make it another pair: that it
            # strolls, and that the spider sees B for itself in its first tick, which turns it before it goes - WallClimberNavigation.createPath
            # keeps where B is, 266.6 degrees, and one turns by ninety a tick: from nought to 270.0 - or, on the spider, to
            # 288.4: half a block south in one and a half. One that is turned further had set out for somewhere else. Eight that all go otherwise are no
            # draw, and the last of them is what is compared.)
            for _ in range(8):
                begin("survival")
                eid, tag, _, who = pair(mount, its, rider, more)
                facts = {"sits": seat(tag, who), **way(tag, ticks)}
                went = [value[0] for key, value in facts.items() if key.startswith("tick ")]
                if facts.get("it goes in tick", 0) > waits and 270.0 <= facts["tick 1"][2] < 300.0 and all(
                        px > START[0] + 0.5 and -0.01 < pz - START[2] - 0.5 < 0.51 for px, _, pz in went):
                    break
            facts["it does of its own"] = ran(eid, 10)
            facts["sits still"] = seat(tag, who)
            out.append((name, facts))
        begin()
        eid, tag, on, who = pair("chicken", ",OnGround:1b", "zombie", ",NoAI:1b")
        b.give(36, "kWheatSeeds")
        lock.sync()
        lock.run(7)
        a.absorb()
        facts = {"with a zombie on it": ran(eid, 100)}
        lock.console(f"kill {who}")
        lock.run(26)
        a.absorb()
        facts["is tempted without it"] = "TemptGoal" in ran(eid, 30)
        out.append(("a chicken and its seeds", facts))
        begin("survival")
        eid, tag, on, who = pair("spider", ",OnGround:1b" + HURT, "skeleton", ",NoAI:1b")
        lock.run(7)
        a.absorb()
        out.append(("a spider that is after B, with a skeleton on it", {"does": ran(eid, 60), "hits": hits_b(20)}))
        # ---- how far one reaches from there: B is 1.7 blocks from the middle of it
        facts = {}
        for name, mount in (("on its feet", None), ("on a spider", "spider"), ("on a chicken", "chicken")):
            begin("survival", (START[0] + 2, 0, START[2]))
            x = w(START)[0] + 2.5 - 1.7
            if mount:
                pair(mount, ",NoAI:1b", "zombie", STILL + HURT, dx=2.5 - 1.7)
            else:
                summon_even("zombie", x, float(w(START)[1]), w(START)[2] + 0.5, STILL + HURT)
            facts[name] = hits_b(60)
        out.append(("how far a zombie reaches", facts))
        # ---- under water: whom that puts off, and where
        for mount, rider in (("spider", "skeleton"), ("chicken", "zombie"), ("cow", "zombie"), ("camel_husk", "husk"), ("strider", "zombified_piglin")):
            begin()
            lock.console(f"fill {at((START[0] - 1, -3, START[2] - 1))} {at((START[0] + 1, -1, START[2] + 1))} minecraft:water")
            eid, tag, on, who = pair(mount, ",NoAI:1b", rider, ",NoAI:1b" + (",IsBaby:1b" if mount == "chicken" else ""), (START[0], -3, START[2]))
            facts = {"sits": seat(tag, who)}
            lock.run(3)
            facts["three ticks later"] = seat(tag, who)
            out.append((f"a {rider} on a {mount} under water", facts))
        # ---- what does not go elsewhere while it sits on something
        begin()
        eid, tag, on, who = pair("pig", ",NoAI:1b", "enderman", "")
        lock.console(f"damage {who} 4 minecraft:arrow")
        lock.run(2)
        out.append(("an enderman on a pig, and an arrow", {"health": query(who, "Health"), "sits": seat(tag, who)}))
        # ---- who comes on whom: as many as it takes until one does - forty at a time, in a game that stands still
        for name, mount, comes, most in (("a spider that carries somebody", "kSpider", "spider", 1400),
                                         ("a chicken that somebody came on", "kChicken", "zombie", 6000)):
            begin()
            carried = None
            for _ in range(most // 40):
                mark = len(a.sat)
                for i in range(40):         # (no tag at all: with one nobody is asked who comes with it)
                    x, _, z = w((i % 8, 0, 3 + i // 8))
                    lock.console(f"summon minecraft:{comes} {x + 0.5!r} {FLOOR} {z + 0.5!r}")
                lock.sync()
                lock.sync()
                a.absorb()
                carried = next(((on, who) for on, who in a.sat[mark:] if who and a.mobs.get(on, (None,))[0] == TYPE[mount]), None)
                if carried:
                    break
            facts = {"somebody does": carried is not None}
            if carried:
                on, (who,) = carried
                its, theirs = (str(uuid.UUID(bytes=a.uuids[eid])) for eid in (on, who))
                facts.update({"who": next(name for name, eid in TYPE.items() if eid == a.mobs[who][0]), "holds": query(theirs, "equipment.mainhand.id"),
                              "is young": query(theirs, "IsBaby"), "IsChickenJockey": query(its, "IsChickenJockey"),
                              "is kept": [query(of, "PersistenceRequired") for of in (its, theirs)],
                              "where": [p - q for p, q in zip(a.mobs[who][1], a.mobs[on][1])]})
            out.append((name, facts))
        # ---- a chicken that somebody came on: its eggs, who is near, what it is worth
        begin()
        _, hen = summon_even("chicken", w(START)[0] + 0.5, float(FLOOR), w(START)[2] + 0.5, STILL + ",EggLayTime:6")
        _, tag = summon_even("chicken", w(GOAL)[0] + 0.5, float(FLOOR), w(START)[2] + 0.5, STILL + ",EggLayTime:6,IsChickenJockey:1b")
        known = len(a.added)
        lock.run(12)
        a.absorb()
        facts = {"laid": items_of(known), "is a jockey": [of_tag(of, "IsChickenJockey") for of in (hen, tag)], "counts": of_tag(tag, "EggLayTime")}
        # (A hundred and fifty blocks over everybody, and not told to stay: "removeWhenFarAway" is asked in its first tick.)
        x, _, z = w(START)
        for of, its in (("far", ""), ("rare", ",IsChickenJockey:1b")):
            lock.console(f'summon minecraft:chicken {x + 0.5!r} {FLOOR + 150} {z + 0.5!r} {{Tags:["mp","{of}"]{its}}}')
        lock.sync()
        lock.run(3)
        facts["with nobody near"] = [of_tag(of, "IsChickenJockey") is not None for of in ("far", "rare")]
        out.append(("a chicken that is no hen", facts))
        begin()
        _, tag = summon_even("chicken", w(START)[0] + 0.5, float(FLOOR), w(START)[2] + 0.5, STILL + ",IsChickenJockey:1b")
        known = len(a.added)
        lock.console(f"damage @e[tag={tag},limit=1] 100 minecraft:player_attack by {name_b}")
        lock.run(1)         # (its orbs come with the blow, and fly to whoever is within eight blocks)
        a.absorb()
        out.append(("what a chicken's jockey is worth", {"orbs": sorted(
            query(str(uuid.UUID(bytes=a.uuids[eid])), "Value") or "" for eid in new_of("kExperienceOrb", known))}))
        # ---- one that becomes another on what it sits on, with who sits on it
        begin()
        lock.console("difficulty hard")
        eid, tag, on, who = pair("pig", ",NoAI:1b", "villager", ',NoAI:1b,Passengers:[{id:"minecraft:silverfish",NoAI:1b,Tags:["mp"]}]')
        _, biter = summon_even("zombie", w(GOAL)[0] + 0.5, float(FLOOR), w(GOAL)[2] + 0.5, ",NoAI:1b")
        mark = len(a.sat)
        lock.console(f"damage {who} 100 minecraft:mob_attack by @e[tag={biter},limit=1]")
        lock.sync()
        lock.run(2)
        a.absorb()
        name_of = lambda eid: next((name for name, kind in TYPE.items() if kind == a.mobs.get(eid, (None,))[0]), None)     # noqa: E731
        last = {vehicle: [name_of(rider) for rider in riders] for vehicle, riders in a.sat[mark:]}
        out.append(("a villager that is bitten on a pig", {"on the pig": last.get(eid), "all": sorted(
            (str(name_of(vehicle)), riders) for vehicle, riders in last.items())}))
        lock.console("difficulty normal")
        # ---- what a click puts on a mob, and shears take off again: B, two blocks from it
        beside = (w(GOAL)[0] - 1.5, float(FLOOR), w(GOAL)[2] + 0.5)

        PUT_ON = {i for name, i in mc.SOUND_IDS.items() if "equip" in name or "saddle" in name}     # (not what a camel says of itself)

        def put_on_and_shear(mob: str, item: str, its: str = "") -> dict:
            begin()
            beside = (w(GOAL)[0] - (3.5 if mob == "happy_ghast" else 1.5), float(FLOOR), w(GOAL)[2] + 0.5)      # (it is four blocks wide)
            eid, tag = summon_even(mob, *beside, ",NoAI:1b" + its)
            lock.run(2)
            a.absorb()
            facts = {}
            for step, hand in (("put on", item), ("shorn", "kShears")):
                known, heard = len(a.added), len(a.heard)
                use_on(eid, hand)
                lock.run(1)
                a.absorb()
                fell = new_of("kItem", known)
                facts[step] = {"equipment": of_tag(tag, "equipment"), "drop_chances": of_tag(tag, "drop_chances"), "fell": items_of(known),
                               "where": [[round(p - q, 9) for p, q in zip(a.mobs[of][1], beside)] for of in fell],
                               "heard": sorted((sound, source, tuple(p - q for p, q in zip(at, beside)), volume, pitch)
                                               for sound, source, at, volume, pitch in a.heard[heard:] if sound in PUT_ON)}
            return facts

        for mob, item, its in (("pig", "kSaddle", ""), ("pig", "kSaddle", YOUNG), ("strider", "kSaddle", ""), ("camel", "kSaddle", ""),
                               ("camel", "kSaddle", ",LastPoseTick:-1L"), ("camel_husk", "kSaddle", ""), ("cow", "kSaddle", ""),
                               ("happy_ghast", "kRedHarness", ""), ("happy_ghast", "kRedHarness", YOUNG),
                               ("nautilus", "kIronNautilusArmor", ""), ("pig", "kIronHorseArmor", "")):
            out.append((f"{item[1:]} on a {mob}{its}", put_on_and_shear(mob, item, its)))
        # ...of two pieces one a click, in the order of the slots; none while somebody sits on it, by who crouches, or that is cursed to
        # stay - a creative player's shears take that, too
        WEARS, CURSED = ',equipment:{saddle:{id:"minecraft:saddle"%s}%s}', ',components:{"minecraft:enchantments":{"minecraft:binding_curse":1}}'
        for name, more, mode, crouching in (
                ("two pieces", WEARS % ("", ',body:{id:"minecraft:iron_horse_armor"},mainhand:{id:"minecraft:white_carpet"}'), "survival", False),
                ("a saddle with somebody on it", WEARS % ("", "") + ',Passengers:[{id:"minecraft:silverfish",NoAI:1b,Tags:["mp"]}]', "survival", False),
                ("a saddle, by who crouches", WEARS % ("", ""), "survival", True),
                ("a cursed saddle", WEARS % (CURSED, ""), "survival", False), ("a cursed saddle, creative", WEARS % (CURSED, ""), "creative", False)):
            begin(mode)
            eid, tag = summon_even("cow", *beside, ",NoAI:1b" + more)
            lock.console(f"give {name_b} minecraft:shears")
            lock.sync()
            lock.run(1)
            facts = {}
            for click in range(1, 5):
                known = len(a.added)
                b.c.send("interact", mc.interact(eid, 0, secondary=crouching))
                lock.sync()
                lock.run(1)
                a.absorb()
                facts[f"click {click}"] = (of_tag(tag, "equipment"), items_of(known), query(name_b, "SelectedItem"))
            lock.console(f"clear {name_b}")
            lock.sync()
            out.append((f"shears on a cow: {name}", facts))
        begin()
        lock.console("gamerule minecraft:natural_health_regeneration true")
        lock.console("time set 1000")
        lock.console("difficulty peaceful")
        return out

    def camel_part() -> list:
        """A camel, step by step: (name, {fact: value}). The two servers are not of one age: the tick its pose changed in
        is said from the tick a step begins with (`since`)."""
        out = []
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        (sx, sy, sz), (gx, gy, gz) = w(START), w(GOAL)
        SOUND, LAST, FLAGS, POSE = mc.SOUND, mc.CAMEL_DATA["kLastPoseChangeTick"], mc.HORSE_DATA["kIdFlags"], mc.DATA["kPose"]
        SITTING = mc.POSE["kSitting"]
        began = [0]

        def begin(stands: tuple | None = None) -> None:
            """A plot with nothing on it but a floor of stone (on grass a horse grazes, one tick in three hundred, and wants
            nothing meanwhile), by night; B whole, its hand empty, where a step wants it."""
            away()
            clear_plot()
            lock.console(f"fill {at((-1, -1, -1))} {at((SIZE, -1, SIZE))} minecraft:stone")
            lock.console("time set 18000")
            if stands is None:
                lock.console("tp %s %r %d %r" % (name_b, *park))
            else:
                x, y, z = w(stands)
                lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            began[0] = game_time()
            a.absorb()
            b.absorb()
            del a.sounds[:]
            del a.events[:]

        def camel(more: str, last: int | None = None, x: float = sx + 0.5, y: float = float(sy), z: float = sz + 0.5,
                  kind: str = "camel") -> tuple:
            """One of an even id that stands; `last`: the tick its pose changed in, from the step's beginning."""
            pose = "" if last is None else f",LastPoseTick:{began[0] + last}L"
            return summon_even(kind, x, y, z, pose + more)

        def lying(more: str, ago: int, **where) -> tuple:
            """...and one that has lain for so many ticks."""
            return camel(f",LastPoseTick:{ago - began[0]}L,OnGround:1b" + more, None, **where)

        def posed(eid: int) -> tuple:
            """(is it shown lying, the tick that began in from the step's beginning, does its clock say it lies), as a client is told."""
            data = a.data.get(eid, {})
            last = data.get(LAST, 0)
            return data.get(POSE, 0) == SITTING, (abs(last) - began[0] if last else None), last < 0

        def dump(eid: int) -> dict:
            return a.values.get((eid, BRAINS)) or {}

        def runs(eid: int, behavior: str) -> bool:
            return any(behavior in line for line in dump(eid).get("behaviors", []))

        def wait(what, ticks: int) -> int | None:
            """The tick - of at most so many - in which `what` is so; None: it never was."""
            for tick in range(1, ticks + 1):
                lock.run(1)
                a.absorb()
                b.absorb()
                if what():
                    return tick
            return None

        def path_of(tag: str, ticks: int, since: int = 0) -> dict:
            """Where it is and how fast, tick by tick - the first the one after `since`."""
            facts = {}
            for tick in range(since + 1, since + ticks + 1):
                lock.run(1)
                st = asked(tag)
                facts[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), st["rot"][0], st["ground"])
            a.absorb()
            b.absorb()
            return facts

        HEARD = {SOUND[name]: name for name in ("kEntityCamelEat", "kEntityCamelSit", "kEntityCamelStand", "kEntityHorseLand",
                                                "kEntityBabyHorseLand", "kEntityGenericSmallFall", "kEntityGenericBigFall")}

        def heard() -> list:
            """What was heard of those, in order (what it says of itself is drawn, and left out)."""
            return [HEARD[sound] for sound in a.sounds if sound in HEARD]

        def tags(tag: str) -> dict:
            return {key: of_tag(tag, key) for key in ("Tame", "Bred", "Temper", "EatingHaystack", "InLove", "Age", "Health")}

        lock.console("difficulty easy")
        lock.console("weather clear")
        lock.run(max(0, 400 - game_time()))     # (a camel that has lain for a while, in a game that is younger than that)
        # ---- one with nobody about: its Brain, its tag, what is told of it - and one that was made without a tag
        begin()
        eid, tag = camel(STILL + ",OnGround:1b", -60)
        lock.run(25)
        a.absorb()
        told = dump(eid)
        out.append(("a camel", {"activities": told.get("activities"), "keys": [line.partition(": ")[0] for line in told.get("memories", [])],
                                "health": (told.get("health"), told.get("max_health")), "tag": tags(tag), "posed": posed(eid),
                                "flags": a.data.get(eid, {}).get(FLAGS), "goals": len(a.values.get((eid, GOALS)) or [])}))
        begin()
        known = len(a.added)
        lock.console(f"summon minecraft:camel {sx + 0.5!r} {sy} {sz + 0.5!r}")
        lock.sync()
        a.absorb()
        made = new_of("kCamel", known)
        out.append(("a camel without a tag", {"made": len(made), "posed": [posed(eid) for eid in made],
                                              "flags": [a.data.get(eid, {}).get(FLAGS) for eid in made]}))
        # ---- one that lies, and what it eats at the other end: when it gets up, when it goes, and the way it comes, tick
        # by tick. Drawn is the tick it sees the food in, one of the first nineteen (Sensor.randomlyDelayStart: nextInt(20)),
        # and it has lain for fifteen so that nothing of what is compared hangs on that. It has its way by the twentieth,
        # before it may get up (the twenty-fifth: forty after it lay down). A navigation asks, a hundred and one ticks after
        # it was given a way, whether the mob has come a block and a quarter from there (PathNavigation.doStuckDetection:
        # speed 0.225, squared, by twenty-five) - and it has, whenever that is: it goes from the seventy-seventh on, and has
        # come 2.7 blocks by the hundred and third. (One that lay down with the step would have come 1.1 or 1.2 of them if
        # it saw the food in the first tick or the second: given up, and begun again after a draw of up to forty ticks.)
        # And MoveToTargetSink gives up after a hundred and fifty at the least: the last tick compared is the 145th.
        begin(GOAL)
        b.give(36, "kCactus")
        lock.sync()
        eid, tag = lying("", 15)
        facts = {"at first": posed(eid)}
        facts["gets up in"] = wait(lambda: not posed(eid)[0], 70)
        facts["then"], facts["heard"], facts["follows"] = posed(eid), heard(), runs(eid, "FollowTemptation")
        facts.update(path_of(tag, 120))
        out.append(("a camel that lies, and what it eats", facts))
        # ---- the same under a ceiling a block over the floor, and the ceiling gone
        begin(GOAL)
        x, y, z = START
        over = f"{at((x - 1, y + 1, z - 1))} {at((x + 1, y + 1, z + 1))}"
        lock.console(f"fill {over} minecraft:stone")
        b.give(36, "kCactus")
        lock.sync()
        eid, tag = lying("", 100)
        lock.run(45)
        st = asked(tag)
        a.absorb()
        facts = {"follows": runs(eid, "FollowTemptation"), "posed": posed(eid), "at": st and tuple(st["pos"]), "heard": heard()}
        lock.console(f"fill {over} minecraft:air")
        lock.sync()
        facts["gets up in"] = wait(lambda: not posed(eid)[0], 5)     # (the way it has is looked for again at once, as low as it is)
        out.append(("a camel under a ceiling", facts))
        # ---- twelve on their feet for just under twenty seconds: none lies down before, some do soon after
        begin()
        herd = []
        for i in range(12):
            hx, _, hz = w((2 + 3 * (i % 4), 0, 3 + 4 * (i // 4)))
            herd.append(camel(",OnGround:1b", -350, hx + 0.5, float(sy), hz + 0.5)[0])
        lock.run(399 - 350)
        a.absorb()
        facts = {"lie before": sum(posed(eid)[0] for eid in herd)}
        lock.run(200)
        a.absorb()
        lie = [posed(eid) for eid in herd if posed(eid)[0]]
        facts.update({"some lie after": bool(lie), "none sooner than it may": all(since >= 50 for _, since, _ in lie),
                      "heard": "kEntityCamelSit" in heard()})
        out.append(("twelve camels with nobody about", facts))
        # ---- hurt while it lies: by what it does not panic of, by nothing (invulnerable), and in water; a camel husk too
        for name, kind, more in (("a camel", "camel", ""), ("a camel that cannot be hurt", "camel", ",Invulnerable:1b"),
                                 ("a camel husk", "camel_husk", "")):
            begin()
            eid, tag = lying(STILL + more, 100, kind=kind)
            lock.run(10)
            a.absorb()
            facts = {"before": posed(eid)}
            lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:generic")
            lock.sync()
            facts["health"] = of_tag(tag, "Health")     # (before a tick: in any it mends by a point, one time in nine hundred)
            lock.run(1)
            a.absorb()
            facts.update({"after": posed(eid), "heard": heard()})
            out.append((f"{name} hurt as it lies", facts))
        for kind in ("camel", "camel_husk"):
            begin()
            eid, tag = lying(STILL, 100, kind=kind)
            lock.console(f"setblock {sx} {sy} {sz} minecraft:water")
            lock.sync()
            facts = {"gets up in": wait(lambda: not posed(eid)[0], 5)}
            facts.update({"posed": posed(eid), "heard": heard()})
            out.append((f"a {kind.replace('_', ' ')} that lies, and water", facts))
        # ---- in fire: it is up in the tick that burns it, and panics as its sensor has its next turn (drawn)
        begin()
        eid, tag = lying(STILL, 100)
        lock.console(f"setblock {sx} {sy} {sz} minecraft:fire")
        lock.sync()
        up = wait(lambda: not posed(eid)[0], 5)
        panics = wait(lambda: runs(eid, "CamelPanic"), 40)
        out.append(("a camel in fire", {"up in": up, "panics within 40": panics is not None, "lies": posed(eid)[0],
                                        "is_panicking": [line for line in dump(eid).get("memories", []) if line.startswith("is_panicking")]}))
        lock.console(f"setblock {sx} {sy} {sz} minecraft:air")
        # ---- a hand: what it eats, whole and hurt, in love and not, young; nothing; a tag that says it grazes
        for name, more in (("whole", ""), ("whole and in love", ",InLove:600"), ("hurt", ",Health:20.0f"),
                           ("hurt and in love", ",Health:20.0f,InLove:600"), ("young", ",Age:-24000"), ("a parent a while ago", ",Age:3000"),
                           ("grazing", ",EatingHaystack:1b"), ("young and grazing", ",Age:-24000,EatingHaystack:1b")):
            begin((START[0] + 2, 0, START[2]))
            eid, tag = camel(STILL + ",OnGround:1b" + more, -60)
            before = a.data.get(eid, {}).get(FLAGS)
            use_on(eid, "kCactus" if "graz" not in name else None)
            a.absorb()
            out.append((f"a hand and a camel: {name}", {"tag": tags(tag), "flags": (before, a.data.get(eid, {}).get(FLAGS)), "heard": heard(),
                                                        "hearts": (eid, 18) in a.events}))
            # (An empty hand had B get on a grown one where there is riding: off, or it goes where that is put away.)
            lock.console(f"ride {name_b} dismount")
            lock.console("tp %s %r %d %r" % (name_b, *park))
            lock.sync()
        # ---- two of them in love: nothing while one is hurt; whole, a young one - which stands, and has since the world began.
        # (Both are on their feet since the step began: for fifty-two ticks they hold still, and are where they were put when
        # love may begin. It lasts sixty ticks at the least and a hundred and nine at the most - drawn -, they come nearer by
        # 0.036 blocks in each and are to be within three at its end: six apart they are, by the end of the second at the latest.)
        begin()
        (x1, y1, z1), (x2, _, z2) = w((5, 0, 5)), w((5, 0, 11))
        one, tag1 = camel(",OnGround:1b,InLove:600,Health:20.0f", 0, x1 + 0.5, float(y1), z1 + 0.5)
        two, tag2 = camel(",OnGround:1b,InLove:600", 0, x2 + 0.5, float(y1), z2 + 0.5)
        a.ran.clear()
        lock.run(50)
        a.absorb()
        loves = lambda: any("AnimalMakeLove" in line for mob in (one, two) for line in a.ran.get(mob, ()))     # noqa: E731
        facts = {"while one is hurt": loves()}
        lock.console(f"effect give @e[tag={tag1}] minecraft:instant_health 1 3")
        lock.sync()
        known = len(a.added)
        born = wait(lambda: bool(new_of("kCamel", known)), 260)
        young = new_of("kCamel", known)
        child = "@e[type=camel,tag=!mp,limit=1]"
        facts.update({"a young one within 260": born is not None, "went": loves(), "young": len(young), "its age": query(child, "Age"),
                      "its tag": [query(child, key) for key in ("LastPoseTick", "Tame", "Bred")],
                      "told": [sorted((key, value) for key, value in a.data.get(eid, {}).items() if key in (LAST, FLAGS, POSE)) for eid in young],
                      "in love": [of_tag(tag1, "InLove"), of_tag(tag2, "InLove")]})
        out.append(("two camels in love", facts))
        # ---- a tag that says it grazes, and something to eat: for how long it wants nothing
        begin(GOAL)
        b.give(36, "kCactus")
        lock.sync()
        eid, tag = camel(",OnGround:1b,EatingHaystack:1b", -60)
        facts = {"grazes for": wait(lambda: not a.data.get(eid, {}).get(FLAGS, 0) & 16, 60), "follows": runs(eid, "FollowTemptation")}
        st = asked(tag)
        facts["at"] = st and tuple(st["pos"])
        facts["follows within 30"] = wait(lambda: runs(eid, "FollowTemptation"), 30) is not None
        out.append(("a camel that grazes", facts))
        # ---- a fall, and a push - standing, lying, in the air -, tick by tick. Four blocks end in the eleventh tick, eleven in
        # the nineteenth; what that did to it is read there and then (it mends by a point in one tick of nine hundred).
        for name, kind, more, up, lands in (("a camel off four blocks", "camel", "", 4, 11),
                                            ("a young camel off four blocks", "camel", ",Age:-24000", 4, 11),
                                            ("a camel off eleven blocks", "camel", "", 11, 19),
                                            ("a camel husk off eleven blocks", "camel_husk", "", 11, 19)):
            begin()
            eid, tag = camel(STILL + more, -60, y=float(sy + up), kind=kind)
            way = path_of(tag, lands)
            facts = {"health": of_tag(tag, "Health"), "heard": heard()}
            way.update(path_of(tag, 3, lands))
            facts.update({key: value and (value[0], value[1], value[3]) for key, value in way.items()})     # (its yaw may be drawn)
            out.append((name, facts))
        for kind in ("camel", "camel_husk"):
            for name, lies, up in (("standing", False, 0), ("lying", True, 0), ("lying, in the air", True, 3)):
                begin()
                # (One that stands has stood for sixty ticks: it may be pushed, and does not lie down by itself for 340 yet.)
                more = f",LastPoseTick:{100 - began[0] if lies else began[0] - 60}L" + ("" if up else ",OnGround:1b")
                eid, tag = camel(STILL + ",Motion:[0.4d,0.0d,0.2d]" + more, y=float(sy + up), kind=kind)
                facts = {key: value and (value[0], value[1], value[3]) for key, value in path_of(tag, 15).items()}
                out.append((f"a {kind.replace('_', ' ')} pushed, {name}", facts))
        away()
        clear_plot()
        lock.console("difficulty peaceful")
        return out

    def sniffer_part() -> list:
        """A sniffer, step by step: (name, {fact: value}). As in `brain`: what a draw decides - when a sensor has its turn, how
        long it digs - is waited for, and held to what it may be.

        Nothing makes a sniffer dig: that it does is a memory no tag can give it (sniffer_digging: it has no codec), and one place
        sets it, the end of a search. So a step that wants one that digs has six, each in a pen of its own, and waits until one
        does. How long that takes, where it stands then and which way it is turned are each server's own draws, and are not
        compared: what is, is counted from the tick the digging began in, or is the same in whichever tick of it it is asked -
        what a block under its nose, a fire, its death, a hand with food make of it -, and a place is said as what it is to the
        sniffer (at its nose, where it stood).

        What is not told here, for no step could: that one which may not dig at once gets up again, for it never lies down
        (Searching.stop asks the same before it is to dig). A young one and one that remembers every block about are compared by
        what they never did while others sniffed ten times. And how a sniffer goes to what it smelt: its way is drawn."""
        out = []
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        (sx, sy, sz), (gx, gy, gz) = w(START), w(GOAL)
        SOUND, STATE, DUE = mc.SOUND, mc.SNIFFER_DATA["kState"], mc.SNIFFER_DATA["kDropSeedAtTick"]
        OF_DIGGING = {"sniffer_digging", "sniff_cooldown", "sniffer_happy", "sniffer_explored_positions", "sniffer_sniffing_target",
                      "walk_target", "tempting_player", "is_panicking"}
        PEN, FAR = 7, 18        # a pen from wall to wall; as far as a sniffer smells for a place (calculateDigPosition)
        told: dict = {}         # entity id -> the states it was told to be in, one after another
        herd: dict = {}         # tag -> (entity id, what kind of one it is), of those in pens
        lived = [0]             # the ticks those have had
        floor = [None]          # the floor of stone that lies about the pens, while it does

        def step(name: str, facts: dict, came: bool) -> None:
            """`came`: what the step waits for did happen. Where it did not on either server the two would be the same and nothing
            would have been compared: such a step is told with the server's port, which is another on each."""
            out.append((name, facts if came else {**facts, "NOTHING CAME OF IT": port}))

        def begin(*build, at: tuple | None = None) -> None:
            """A plot with nothing on it but `build` (fills), B - given everything - at its side or where a step wants it."""
            away()
            herd.clear()
            if floor[0]:
                (x0, z0), (x1, z1) = floor[0]
                lock.console(f"fill {x0} {FLOOR} {z0} {x1} {FLOOR + 1} {z1} minecraft:air")
                lock.console(f"fill {x0} {FLOOR - 1} {z0} {x1} {FLOOR - 1} {z1} minecraft:grass_block")
                floor[0] = None
            clear_plot()
            for lo, hi, block in build:
                lock.console(f"fill {'%d %d %d' % w(lo)} {'%d %d %d' % w(hi)} minecraft:{block}")
            if at is None:
                lock.console("tp %s %r %d %r" % (name_b, *park))
            else:
                x, y, z = w(at)
                lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            take()
            del a.sounds[:]
            del a.events[:]

        def take() -> None:
            """What both have read since the last call - and of every sniffer the states it was told, for it may be in one for a tick."""
            for packet, data in a.log:
                if packet == "set_entity_data":
                    r = mc.Reader(bytes.fromhex(data))
                    eid = r.varint()
                    told.setdefault(eid, []).extend(value for key, (_, value) in mc.read_entity_data(r).items() if key == STATE)
            a.absorb()
            b.absorb()

        def run(ticks: int) -> None:
            lock.run(ticks)
            lived[0] += ticks
            take()

        def dump(eid: int) -> dict:
            return a.values.get((eid, BRAINS)) or {}

        def memories(eid: int, keep, **known: str) -> dict:
            """The memories as they were last told, B by its letter, the time one runs out in left out. `known`: what a text stands for."""
            facts = {}
            for key, _, text in (line.partition(": ") for line in dump(eid).get("memories", [])):
                if key in keep:
                    facts[key] = re.sub(r" \(ttl: \d+\)", " (ttl)", text).replace(name_b, "B").replace(name_a, "A")
                    for name, place in known.items():
                        facts[key] = facts[key].replace(place, name)
            return facts

        def runs(eid: int, behavior: str) -> bool:
            return any(behavior in line for line in dump(eid).get("behaviors", []))

        def state(eid: int):
            return a.data.get(eid, {}).get(STATE, 0)

        def went(eid: int) -> list:
            """The states it went through, without the idle one and the scents."""
            return [value for value in told.get(eid, []) if value not in (0, 2)]

        def wait(what, ticks: int) -> int | None:
            """The tick - of at most so many - in which `what` is so; None: it never was."""
            for tick in range(1, ticks + 1):
                run(1)
                if what():
                    return tick
            return None

        def heard(*sounds: str) -> list:
            return [a.sounds.count(SOUND[sound]) for sound in sounds]

        # ---- those that dig: when they will
        def pens(*kinds: str) -> None:
            """A sniffer each, in a pen of its own: grass between walls two high, three pens in a row, and stone about them as far as
            they smell - of ten places drawn one on grass is taken before any other (Animal.getWalkTargetValue). `kinds`: "grown";
            "young"; or a dimension - then a strip of three by seven of its pen is grass, the rest is stone, and it remembers all
            twenty-one blocks of that, as places of that dimension. They are summoned while the game stands: what is run from here
            is what each of them has lived. (Nobody sees over the walls, so none looks at A or B and goes to them.)"""
            begin()
            rows = (len(kinds) + 2) // 3
            across, down = 3 * (PEN + 1) - 1, rows * (PEN + 1) - 1
            top = 8 - down // 2
            (x0, _, z0), (x1, _, z1) = w((-1 - FAR, 0, top - 1 - FAR)), w((across + FAR, 0, top + down + FAR))
            floor[0] = (x0, z0), (x1, z1)
            lock.console(f"fill {x0} {FLOOR - 1} {z0} {x1} {FLOOR - 1} {z1} minecraft:stone")
            lock.console(f"fill {at((-1, 0, top - 1))} {at((across, 1, top + down))} minecraft:stone")
            a_stands(ox + 0.5, float(FLOOR), oz + 0.5)     # (its own place: Lockstep.place)
            stand = {}
            for i, kind in enumerate(kinds):
                px, pz = i % 3 * (PEN + 1), top + i // 3 * (PEN + 1)
                strip = kind not in ("grown", "young")
                lock.console(f"fill {at((px, 0, pz))} {at((px + PEN - 1, 1, pz + PEN - 1))} minecraft:air")
                lock.console(f"fill {at((px, -1, pz))} {at((px + (3 if strip else PEN) - 1, -1, pz + PEN - 1))} minecraft:grass_block")
                more = ",Age:-48000" if kind == "young" else ""
                if strip:
                    places = ",".join('{dimension:"minecraft:%s",pos:[I;%d,%d,%d]}' % (kind, *w((px + dx, -1, pz + dz)))
                                      for dx in range(3) for dz in range(PEN))
                    more = ',Brain:{memories:{"minecraft:sniffer_explored_positions":{value:[' + places + "]}}}"
                summoned[0] += 1
                tag = f"mw{summoned[0]}"
                x, y, z = w((px, 0, pz))
                stand[(x + PEN / 2, float(y), z + PEN / 2)] = tag, kind
                lock.console(f"summon minecraft:sniffer {x + PEN / 2!r} {y} {z + PEN / 2!r} "
                             f'{{Tags:["mp","{tag}"],PersistenceRequired:1b,OnGround:1b{more}}}')
            known = set(a.mobs)
            lock.sync()
            told.clear()
            take()
            shown = {tuple(pos): eid for eid, (kind, pos) in a.mobs.items() if eid not in known and kind == TYPE["kSniffer"]}
            herd.update((tag, (shown[pos], what)) for pos, (tag, what) in stand.items() if pos in shown)
            if len(herd) != len(kinds):
                raise SystemExit(f"{len(kinds)} sniffers were summoned into pens, {len(herd)} are shown")
            lived[0] = 0

        def gone(tag: str) -> None:
            lock.console(f"tp @e[tag={tag}] {ox} -300 {oz}")
            herd.pop(tag)

        def digging(seen: bool = False) -> tuple:
            """The first of those in the pens that digs, fifty ticks or more before its seed is due: its id, its tag, and the tick of its
            life it began in - as it says itself, for the seed is due a hundred and twenty later. `seen`: it is handed over in that
            very tick (it goes tick by tick while one of them is on its way; one that began unseen is put away)."""
            stride = 10
            while lived[0] < 9000:
                for tag, (eid, _) in list(herd.items()):
                    if state(eid) == 5 and a.data[eid][DUE] - lived[0] >= 50:
                        if not seen or stride == 1:
                            return eid, tag, a.data[eid][DUE] - 120
                        gone(tag)
                stride = 1 if seen and any(state(eid) == 4 for eid, _ in herd.values()) else 10
                run(stride)
            raise SystemExit(f"none of {len(herd)} sniffers dug in {lived[0]} ticks")

        def a_stands(x: float, y: float, z: float) -> None:
            lock.console(f"tp {name_a} {x!r} {y!r} {z!r}")
            lock.sync()
            take()

        def alone(tag: str) -> None:
            """The others are put away: what lies about from here on is this one's. And A, who hears for sixteen blocks and whose place
            is further than that from some of the pens, hangs twelve over it: a sniffer looks for whom to look at within six."""
            for other in [other for other in herd if other != tag]:
                gone(other)
            x, y, z = asked(tag)["pos"]
            a_stands(x, y + 12.0, z)

        def place(tag: str) -> tuple:
            """The block it stands in, and the one its nose is over (Sniffer.getHeadBlock: two blocks and a quarter the way it is turned,
            a fifth of a block up)."""
            st = asked(tag)
            take()
            ahead = mc.direction_from_rotation(st["rot"][1], st["rot"][0])
            x, y, z = st["pos"]
            return tuple(math.floor(v) for v in (x, y, z)), tuple(math.floor(v) for v in (x + ahead[0] * 2.25, y + 0.20000000298023224,
                                                                                          z + ahead[2] * 2.25))

        def comes(name: str, ticks: int, over: float = 0.0) -> None:
            """One that stood until it followed, given its speed: where it is, how fast and how turned, tick by tick. `over`: how high
            what lies in its way is - it has to have been up there."""
            eid, tag = summon_even("sniffer", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b,Rotation:[-90f,0f]")
            b.give(36, "kTorchflowerSeeds")
            lock.sync()
            # (Its FollowTemptation is SnifferAi$3, whose simple name is none: that it runs is told by where it is to go.)
            wait(lambda: memories(eid, {"walk_target"}).get("walk_target") == "B", 30)
            # (Until each of its sensors has looked once - within twenty ticks, drawn - it does not see B, and what it looks at is
            # erased every other tick: LookAtTargetSink.canStillUse. After that, for a tick in 45 to 90.)
            run(20)
            looks = wait(lambda: memories(eid, {"look_target"}).get("look_target") == "B", 3) is not None
            facts = {"memories": memories(eid, {"tempting_player", "walk_target"}), "looks at B": looks}
            lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
            lock.sync()
            way = []
            for tick in range(1, ticks + 1):
                lock.run(1)
                st = asked(tag)
                take()
                facts[f"tick {tick:3d}"] = st and (tuple(st["pos"]), tuple(st["vel"]), st["rot"][0], st["ground"])
                way += [st["pos"]] if st else []
            facts["at the end"] = memories(eid, {"tempting_player", "walk_target"})
            step(name, facts, bool(way) and way[-1][0] > sx + 1.5 and max(y for _, y, _ in way) >= sy + over)

        lock.console("difficulty easy")
        lock.console("weather clear")
        lock.console("time set 18000")
        lock.console(f"gamemode creative {name_b}")
        # ---- with nobody about
        begin()
        eid, tag = summon_even("sniffer", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
        run(25)
        d = dump(eid)
        step("a sniffer", {
            "named by its UUID": d.get("name") == debug_name(a.uuids[eid]), "health": (d.get("health"), d.get("max_health")),
            "activities": d.get("activities"), "keys": [line.partition(": ")[0] for line in d.get("memories", [])],
            "goals": a.values.get((eid, GOALS)), "digs when": a.data.get(eid, {}).get(DUE, 0),
            "memories": memories(eid, {"breed_target", "hurt_by", "hurt_by_entity", "mobs", "visible_mobs", "temptation_cooldown_ticks"}
                                 | OF_DIGGING - {"walk_target"}),
            "tag": [key for key in ("state", "State", "DropSeedAtTick", "drop_seed_at_tick") if of_tag(tag, key) is not None]}, bool(d))
        # ---- one that digs, from the tick it begins to: how it came to it, what it says of when it will have a seed, the seed
        pens(*["grown"] * 6)
        eid, tag, began = digging(seen=True)
        alone(tag)
        facts = {"went through": went(eid)[-3:], "a seed is due in": a.data[eid][DUE] - lived[0],
                 "event": [event for mob, event in a.events if mob == eid],
                 "activities": dump(eid).get("activities"), "digs": runs(eid, "Digging"), "memories": memories(eid, OF_DIGGING)}
        known = len(a.added)
        run(110)
        del a.sounds[:]
        facts["a seed after"] = wait(lambda: bool(new_of("kItem", known)), 20) and lived[0] - began
        seeds, (_, nose) = new_of("kItem", known), place(tag)
        facts.update({"one of the two": [items_of(known) in (["kTorchflowerSeeds"], ["kPitcherPod"])], "heard at it": heard("kEntitySnifferDropSeed"),
                      "at its nose": [tuple(a.mobs[seed][1]) == nose for seed in seeds]})
        step("a sniffer digs", facts, len(seeds) == 1)
        run(began + 161 - lived[0])
        rises = state(eid) == 5 and wait(lambda: state(eid) != 5, 21) is not None      # (at its end in one tick, up in the next)
        facts = {"digs for 160 to 180 ticks": rises, "then": state(eid), "heard": heard("kEntitySnifferDiggingStop"),
                 "memories": memories(eid, OF_DIGGING)}
        run(39)
        facts["gets up in"] = (wait(lambda: state(eid) != 6, 20) or 100) + 39
        (x, y, z), _ = place(tag)
        here = {"where it stands": "BlockPos{x=%d, y=%d, z=%d}" % (x, y - 1, z)}
        facts.update({"is then": state(eid), "remembers": memories(eid, OF_DIGGING, **here)})
        run(1)
        facts.update({"and then": state(eid), "is happy": runs(eid, "FeelingHappy"), "heard of that": heard("kEntitySnifferHappy")})
        run(40)
        over = state(eid) == 1 and wait(lambda: state(eid) != 1, 61) is not None
        facts.update({"for 40 to 100 ticks": over, "went through": went(eid)[-5:],
                      "remembers at the end": memories(eid, OF_DIGGING - {"walk_target"}, **here),
                      # (what its tag keeps of its Brain, without the time that is left of it)
                      "its tag": re.sub(r"ttl: \d+L", "ttl", of_tag(tag, "Brain") or "").replace(
                          "[I; %d, %d, %d]" % (x, y - 1, z), "where it stood")})
        step("...gets up, and is happy", facts, rises and over)
        # ---- what it digs in: the block under its nose is another, tick by tick, and it goes on - or is up, and it was nothing
        pens(*["grown"] * 6)
        facts = {}
        good = ("dirt", "coarse_dirt", "rooted_dirt", "podzol", "moss_block", "pale_moss_block", "mud", "muddy_mangrove_roots")
        for blocks in ((*good, "stone"), ("dirt_path",), ("mycelium",)):
            eid, tag, began = digging()
            if blocks == ("mycelium",):
                alone(tag)
            known = len(a.added)
            _, (x, y, z) = place(tag)
            for block in blocks:
                lock.console(f"setblock {x} {y - 1} {z} minecraft:{block}")
                lock.sync()
                run(1)
                facts[f"in {block}"] = state(eid), memories(eid, {"sniffer_digging", "sniff_cooldown", "sniffer_explored_positions"})
        run(began + 125 - lived[0])
        facts["a seed for all that"] = items_of(known)
        step("what a sniffer digs in", facts, facts["in dirt"][0] == 5 and facts["in stone"][0] == 0)
        # ---- what keeps one from it: that it remembers every block there is to dig in - of this dimension -, that it is young.
        # (That they do not is said of as many ticks as ten sniffs take.)
        pens("the_nether", "the_nether", *["overworld"] * 3, "young")
        of = lambda what: [eid for eid, kind in herd.values() if kind == what]      # noqa: E731
        sniffs = lambda: sum(told.get(eid, [])[:-1].count(3) for eid in of("overworld"))    # noqa: E731
        while lived[0] < 9000 and not (sniffs() >= 10 and any(4 in told.get(eid, []) for eid in of("the_nether"))):
            run(20)
        facts = {"those that dug everywhere sniff": sniffs() >= 10, "...and go after": [went(eid).count(4) for eid in of("overworld")],
                 "one that did in the nether goes after a place": any(4 in went(eid) for eid in of("the_nether")),
                 "the young one": [(went(eid), dump(eid).get("activities")) for eid in of("young")],
                 "what is told of so long a list": [line for line in dump(of("overworld")[0]).get("memories", []) if "explored" in line]}
        step("a sniffer that has dug everywhere, and a young one", facts, lived[0] < 9000)
        # ---- what ends its digging: a fire, its death, what it eats in a hand near it
        pens(*["grown"] * 6)
        eid, tag, _ = digging()
        (x, y, z), _ = place(tag)
        lock.console(f"setblock {x} {y} {z} minecraft:fire")
        lock.sync()
        panics = wait(lambda: memories(eid, {"is_panicking"}).get("is_panicking") == "true", 40) is not None
        facts = {"panics within 40": panics, "state": state(eid), "memories": memories(eid, OF_DIGGING - {"walk_target"})}
        lock.console(f"setblock {x} {y} {z} minecraft:air")
        gone(tag)
        step("a sniffer that digs, and a fire", facts, panics)
        eid, tag, _ = digging()
        lock.console(f"kill @e[tag={tag}]")
        lock.sync()
        run(1)
        step("a sniffer killed while it digs", {"went through": went(eid)[-1:], "state": state(eid)}, state(eid) != 5)
        herd.pop(tag)
        eid, tag, _ = digging()
        (x, y, z), _ = place(tag)
        lock.console(f"tp {name_b} {x + 0.5!r} {y + 4} {z + 0.5!r}")
        b.give(36, "kTorchflowerSeeds")
        lock.sync()
        up = wait(lambda: state(eid) != 5, 25) is not None
        facts = {"up within 25": up, "state": state(eid), "memories": memories(eid, OF_DIGGING - {"walk_target"})}
        run(2)
        facts["would go to"] = memories(eid, {"walk_target"})
        step("a sniffer that digs, and what it eats", facts, up)
        # ---- led by what it eats, tick by tick: over the flat; over a block, which it jumps (Sniffer.jumpFromGround)
        begin(at=GOAL)
        comes("a sniffer comes, tick by tick", 90)
        begin(((6, 0, -1), (6, 0, SIZE), "stone"), at=GOAL)
        comes("a sniffer comes over a block, tick by tick", 110, over=1.0)
        # ---- the path to it, asked for out of a pond (water costs it nothing then: Sniffer.onPathfindingStart) and from beside one
        for name, lo, hi in (("out of a pond", (0, -1, 5), (5, -1, 11)), ("round a pond", (4, -1, 6), (7, -1, 10))):
            begin((lo, hi, "water"), at=GOAL)
            eid, tag = summon_even("sniffer", sx + 0.5, float(sy) - (1.0 if lo[0] == 0 else 0.0), sz + 0.5, STILL + ",OnGround:1b")
            b.give(36, "kTorchflowerSeeds")
            lock.sync()
            found = wait(lambda: tuple((a.values.get((eid, PATHS)) or {"target": ()})["target"]) == (gx, gy, gz), 60)
            path = a.values.get((eid, PATHS))
            step(f"a sniffer's path {name}", {"within 60": found is not None, "reached": found and path["reached"],
                                              "nodes": found and [_node(n) for n in path["nodes"]]}, found is not None)
        # ---- two of them, fed: they go to each other, and leave an egg
        begin()
        (x1, y1, z1), (x2, _, z2) = w((4, 0, 8)), w((9, 0, 8))
        one, tag1 = summon_even("sniffer", x1 + 0.5, float(y1), z1 + 0.5, ",OnGround:1b")
        two, tag2 = summon_even("sniffer", x2 + 0.5, float(y1), z2 + 0.5, ",OnGround:1b")
        lock.console(f"tp {name_b} {x1 + 3.0!r} {y1} {z1 - 2.5!r}")
        lock.sync()
        del a.events[:]
        del a.sounds[:]
        a.ran.clear()
        use_on(one, "kTorchflowerSeeds")
        use_on(two, "kTorchflowerSeeds")
        lock.console("tp %s %r %d %r" % (name_b, *park))
        lock.sync()
        facts = {"hearts": sorted(mob in (one, two) and event for mob, event in a.events), "heard": heard("kEntitySnifferEat")}
        known = len(a.added)
        laid = wait(lambda: bool(new_of("kItem", known)), 400)
        ages = sorted(int(age) for age in (of_tag(tag1, "Age"), of_tag(tag2, "Age")) if age and age.lstrip("-").isdigit())
        facts.update({"an egg within 400": laid is not None, "lies there": items_of(known), "young": len(new_of("kSniffer", known)),
                      "orbs": len(new_of("kExperienceOrb", known)), "heard of it": heard("kBlockSnifferEggPlop"),
                      "went": any(line == "" for mob in (one, two) for line in a.ran.get(mob, ())),      # (SnifferAi$2: no name either)
                      # (the other of the two is a tick younger as a parent if it had its tick before: `brain`, the armadillos)
                      "parents": ages[:1] + [age in (5999, 6000) for age in ages[1:]], "in love": [of_tag(tag1, "InLove"), of_tag(tag2, "InLove")]})
        step("two sniffers fed", facts, laid is not None)
        # ---- a young one: fed, kept young; and the egg of its kind
        begin(at=(START[0] + 2, 0, START[2] - 2))
        eid, tag = summon_even("sniffer", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b,Age:-48000")
        use_on(eid, "kWheatSeeds")
        facts = {"small": a.data.get(eid, {}).get(mc.AGEABLE_DATA["kBaby"]), "wheat seeds": (of_tag(tag, "Age"), heard("kEntitySnifferEat"))}
        use_on(eid, "kTorchflowerSeeds")
        facts["torchflower seeds"] = (of_tag(tag, "Age"), of_tag(tag, "ForcedAge"), heard("kEntitySnifferEat"))
        run(45)
        use_on(eid, "kGoldenDandelion")
        facts["a golden dandelion"] = (of_tag(tag, "AgeLocked"), of_tag(tag, "Age"))
        known = len(a.added)
        use_on(eid, "kSnifferSpawnEgg")
        born = new_of("kSniffer", known)
        facts["its egg"] = (len(born), query("@e[type=sniffer,tag=!mp,limit=1]", "Age"))
        step("a young sniffer", facts, facts["torchflower seeds"][0] != facts["wheat seeds"][0] and len(born) == 1)
        begin()
        lock.console("time set 1000")
        lock.console("difficulty peaceful")
        a_stands(ox + 0.5, float(FLOOR), oz + 0.5)
        return out

    def goat_part() -> list:
        """A goat, step by step: (name, {fact: value}). A tag gives it the ticks to its next ram and to its next jump, so that what
        a step is about begins in the same tick on either server, when its sensors have long looked. Until then it has no
        speed: what it would do meanwhile, and which way it would look, is drawn."""
        out = []
        NO_SPEED = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        STILL = NO_SPEED + ",OnGround:1b"
        SOUND, GOAT, BABY = mc.SOUND, mc.GOAT_DATA, mc.AGEABLE_DATA["kBaby"]
        POSES, INSTRUMENTS = {v: k[1:] for k, v in mc.POSE.items()}, mc.load_registry("instrument")
        STRENGTH = 'attributes[{id:"minecraft:attack_damage"}].base'
        # Whom it rams stands seven blocks west of it, as far as it goes for a run - and no player stands behind them.
        WHOM, FROM = (2, 0, 12), (9, 0, 12)
        # What is heard of it, but for what it says by itself, which is drawn, and its steps (its landing is one, but louder).
        HEARD = {at: name for name, at in SOUND.items() if name == "kItemShieldBlock"
                 or name.startswith("kEntityGoat") and not name.endswith(("Ambient", "Step"))}

        def waits(ram: int | None, jump: int) -> str:
            """The tag of a Brain that has so many ticks to go to its next ram (None: it looks for one at once) and to its next jump."""
            memories = {"ram_cooldown_ticks": ram, "long_jump_cooling_down": jump}
            return ",Brain:{memories:{%s}}" % ",".join(f'"minecraft:{key}":{{value:{ticks}}}' for key, ticks in memories.items() if ticks is not None)
        BUSY = waits(6000, 6000)        # (a step about something else: it neither rams nor jumps)

        def begin(mode: str = "creative", stands: tuple | None = None, holds: str | None = None) -> None:
            """A plot with nothing on it, by night; B whole, where a step wants it, its face to the east, that in its hand."""
            away()
            clear_plot()
            lock.console("time set 18000")
            lock.console(f"gamemode creative {name_b}")
            if stands is None:
                lock.console("tp %s %r %d %r" % (name_b, *park))
            else:
                x, y, z = w(stands)
                lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r} -90 0")
            lock.sync()
            b.give(36, holds)
            b.select(0)
            lock.sync()
            if mode == "survival":
                lock.console(f"gamemode survival {name_b}")
                lock.console(f"effect give {name_b} minecraft:instant_health 1 20 true")
                b.c.send("move_player_status_only", b"\x01")     # (it stands on the ground: a throw lifts who does)
                lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()
            for told_of in (a.sounds, a.voices, a.events, a.thrown, b.thrown):
                del told_of[:]

        def made(mob: str, place: tuple, more: str = "") -> tuple:
            """One in the middle of a cell: its id, and a tag of its own. (Even or odd, that is for goals: a goat has none.)"""
            summoned[0] += 1
            tag = f"mw{summoned[0]}"
            x, y, z = w(place)
            known = len(a.added)
            lock.console(f'summon minecraft:{mob} {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp","{tag}"],PersistenceRequired:1b{more}}}')
            lock.sync()
            a.absorb()
            (eid,) = new_of("k" + "".join(part.capitalize() for part in mob.split("_")), known)
            return eid, tag

        def step() -> None:
            lock.run(1)
            a.absorb()
            b.absorb()

        def wait(what, ticks: int) -> int | None:
            """The tick - of at most so many - in which `what` is so; None: it never was."""
            for tick in range(1, ticks + 1):
                step()
                if what():
                    return tick
            return None

        def dump(eid: int) -> dict:
            return a.values.get((eid, BRAINS)) or {}

        def told(eid: int, key: str) -> str | None:
            """What its Brain holds under that key, as an operator is told ("-": nothing), without for how long yet."""
            for line in dump(eid).get("memories", []):
                if line.startswith(key + ": "):
                    return re.sub(r" \(ttl: \d+\)", " (ttl)", line[len(key) + 2:])
            return None

        def within(eid: int, key: str, least: int, most: int) -> bool:
            """A wait that is drawn: is it one of those it may be?"""
            left = told(eid, key) or "-"
            return left.isdigit() and least <= int(left) <= most

        def runs(eid: int, behavior: str) -> bool:
            return any(behavior in line for line in dump(eid).get("behaviors", []))

        def shown(eid: int) -> dict:
            """What is told of it: nothing (None) of what is as every goat is made."""
            data = a.data.get(eid, {})
            return {"baby": data.get(BABY), "screams": data.get(GOAT["kIsScreamingGoat"]),
                    "left": data.get(GOAT["kHasLeftHorn"]), "right": data.get(GOAT["kHasRightHorn"])}

        def tags(tag: str) -> dict:
            return {key: of_tag(tag, key) for key in ("IsScreamingGoat", "HasLeftHorn", "HasRightHorn", "Age", "InLove", "Health", STRENGTH)}

        def heard() -> list:
            return [HEARD[sound] for sound in a.sounds if sound in HEARD]

        def moved(tag: str) -> tuple | None:
            """Where it is, how fast, whether it stands. (Not which way it is turned: that is drawn.)"""
            st = asked(tag)
            return st and (tuple(st["pos"]), tuple(st["vel"]), st["ground"])

        # A goat touches whom it rams in the tick before it hits them, and what is left of that push in a player goes with every
        # loop of a game that stands still: from there on nothing of the two is the same twice, to the bit.
        def b_thrown(bot) -> tuple | None:
            """How fast B goes, as that bot was told the last - to the block, and up to the tenth of one."""
            velocities = [velocity for who, velocity in bot.thrown if who == b.entity_id]
            return (round(velocities[-1][0]), round(velocities[-1][1], 1), round(velocities[-1][2])) if velocities else None

        def until_b(facts: dict) -> dict:
            """...and the run at B, without the two ticks from where they touch."""
            last = sum(key.startswith("run, tick") for key in facts)
            return {**facts, **{f"run, tick {tick}": "they touch" for tick in (last - 1, last)}}

        def rams(more: str = "", whom: str | None = None, effect: str | None = None, ready=None) -> tuple:
            """A goat seven blocks east of whom it is for, from when its wait is over: its id, and what came of it - what its head
            says, by the tick, and where it is to run to; then, its face to the west and with the speed of its kind, its run tick
            by tick to where its head comes up. Of `whom` (a tag), the eight ticks from the one it is thrown in. `ready`: what is
            done as the run begins."""
            eid, tag = made("goat", FROM, STILL + waits(25, 6000) + more)
            if effect:
                lock.console(f"effect give @e[tag={tag},limit=1] minecraft:{effect} 1000 1 true")
            heads, to = [], None
            for tick in range(1, 60):
                step()
                heads += [(tick, event) for who, event in a.events if who == eid]
                del a.events[:]
                to = told(eid, "ram_target")
                if to not in (None, "-") or heads and heads[-1][1] == 59:
                    break
            facts = {"its head": heads, "runs to": to}
            if ready is not None:
                ready()
            lock.console(f"rotate @e[tag={tag},limit=1] 90 0")
            lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
            lock.sync()
            states = []
            for tick in range(1, 40):
                step()
                facts[f"run, tick {tick}"] = moved(tag)
                if whom:
                    states.append(moved(whom))
                if (eid, 59) in a.events:
                    break
            least, most = (100, 300) if "IsScreamingGoat" in more else (600, 6000)
            facts["waits as it should"] = within(eid, "ram_cooldown_ticks", least, most)
            facts["heard"] = heard()
            if whom:
                for _ in range(9):
                    step()
                    states.append(moved(whom))
                since = next((i for i, state in enumerate(states) if state != states[0]), len(states))
                facts.update({f"whom it hit, tick {i}": state for i, state in enumerate(states[since:since + 8], 1)})
                facts["they have"] = of_tag(whom, "Health")
            return eid, tag, facts

        lock.console("difficulty easy")
        lock.console("weather clear")
        lock.console("gamerule minecraft:natural_health_regeneration false")      # (B heals with every loop of a game that stands still)
        # ---- nobody to ram: its head comes up, and it waits for the least time there is between two rams. (A jump is far off: else
        # whether it looks for one by now is by whether it strolled in its first tick.)
        for name, more in (("a goat", ""), ("a goat that screams", ",IsScreamingGoat:1b"), ("a young goat", ",Age:-24000")):
            begin()
            eid, tag = made("goat", START, STILL + waits(None, 6000) + more)
            first = None
            for _ in range(25):
                step()
                left = told(eid, "ram_cooldown_ticks")
                if first is None and left not in (None, "-"):
                    first = left
            d = dump(eid)
            out.append((name, {"named by its UUID": d.get("name") == debug_name(a.uuids[eid]), "health": (d.get("health"), d.get("max_health")),
                               "activities": d.get("activities"), "keys": [line.partition(": ")[0] for line in d.get("memories", [])],
                               "its head": [event for who, event in a.events if who == eid], "waits": first,
                               "shown": shown(eid), "tag": tags(tag)}))
        # ---- B, who has not everything: hit, and thrown - as a tick of its own body's travel has left it, by the time it is told
        # (ServerGamePacketListenerImpl.tickPlayer) -; behind a shield, thrown half as far and not hit
        begin("survival", WHOM)
        whole = b.health
        _, _, facts = rams()
        out.append(("a goat rams B", {**until_b(facts), "B had": whole, "B has": b.health, "B is thrown": b_thrown(b), "as A is told": b_thrown(a)}))

        def shield_up() -> None:
            b.c.send("use_item", mc.varint(0) + mc.varint(4200) + struct.pack(">ff", -90.0, 0.0))
            for _ in range(8):      # (it keeps nothing off for its first five ticks: B's own, which go on)
                lock.sync()
        begin("survival", WHOM, "kShield")
        _, _, facts = rams(",IsScreamingGoat:1b", ready=shield_up)
        out.append(("a goat that screams rams B behind a shield",
                    {**until_b(facts), "B has": b.health, "B is thrown": b_thrown(b), "as A is told": b_thrown(a)}))
        # ---- whatever else lives, and what makes the blow another: its own speed, and its age
        for name, mob, more, effect in (("a cow", "cow", "", None), ("an armor stand", "armor_stand", "", None),
                                        ("a cow, young as it is", "cow", ",Age:-24000", None), ("a cow, quicker by two", "cow", "", "speed"),
                                        ("a cow, slower by two", "cow", "", "slowness")):
            begin()
            _, whom = made(mob, WHOM, STILL if mob == "cow" else ",OnGround:1b")
            _, _, facts = rams(more, whom, effect)
            out.append((f"a goat rams {name}", facts))
        # ---- a log behind whom it was for, who is gone as it starts: it loses a horn
        for name, more in (("both horns", ""), ("one horn", ",HasLeftHorn:0b"), ("no horns", ",HasLeftHorn:0b,HasRightHorn:0b"),
                           ("both horns, that screams", ",IsScreamingGoat:1b"), ("both horns, young", ",Age:-24000")):
            begin()
            lock.console(f"fill {at((1, 0, 11))} {at((1, 1, 13))} minecraft:oak_log")
            made("armor_stand", WHOM, ",OnGround:1b")
            known = len(a.added)
            eid, tag, facts = rams(more, ready=lambda: lock.console("kill @e[type=armor_stand]"))
            horns = shown(eid)
            voice = ("admire", "call", "yearn", "dream") if "Screaming" in more else ("ponder", "sing", "seek", "feel")    # (their tags' order)
            sounds = INSTRUMENTS.index(f"minecraft:{voice[uuid_draws(a.uuids[eid])(4)]}_goat_horn")
            PONDERS = INSTRUMENTS.index("minecraft:ponder_goat_horn")      # (a goat horn's own: of one that ponders its stack says nothing)
            drops = [a.data.get(item, {}).get(mc.ITEM_DATA["kItem"]) for item in new_of("kItem", known)]
            facts.update({"horns": sorted((str(horns["left"]), str(horns["right"]))),       # (which of two it loses is drawn)
                          "its tag says so": all((of_tag(tag, key) == "0b") == (horns[side] is False)
                                                 for key, side in (("HasLeftHorn", "left"), ("HasRightHorn", "right"))),
                          "drops": [stack and (ITEM_NAME.get(stack[0]), stack[1], (stack[2] or {}).get("kInstrument", PONDERS) == sounds)
                                    for stack in drops]})
            out.append((f"a goat with {name} runs into a log", facts))
        # ---- whom it is for is not where they were: its head comes up, and it is off to where it would run from now
        begin()
        _, whom = made("cow", WHOM, STILL)
        eid, tag = made("goat", FROM, STILL + waits(25, 6000))
        facts = {"its head is down in tick": wait(lambda: (eid, 58) in a.events, 40)}
        x, y, z = w((WHOM[0], 0, WHOM[2] - 1))
        lock.console(f"tp @e[tag={whom},limit=1] {x + 0.5!r} {y} {z + 0.5!r}")
        lock.sync()
        del a.events[:]
        facts["its head"] = []
        for tick in range(1, 6):
            step()
            facts["its head"] += [(tick, event) for who, event in a.events if who == eid]
            del a.events[:]
        facts["goes to"] = told(eid, "walk_target")
        out.append(("whom a goat is for steps aside", facts))
        # ---- where it runs from: of the places seven blocks off, or as far as there is ground, the nearest to it; no nearer than four.
        # A goat idles until its wait is over, and what it does meanwhile is drawn (RunOne: RandomStroll 2,
        # SetWalkTargetFromLookTarget 2, which wants something to look at, DoNothing 1): most are off for a stroll. With no speed
        # they get nowhere; but the path is their navigation's still as the preparation begins, and they go to its end first.
        # For PrepareRamNearestTarget tries its places by createPath, which makes the one it finds the navigation's targetPos, and
        # MoveToTargetSink, which asks for a path to its new walk target in the next tick, is handed the one there is
        # (PathNavigation.createPath: "if (path != null && !path.isDone() && targets.contains(targetPos)) return path").
        # Where a stroll leads is drawn. So it is one that did nothing whose way is told, tick by tick; and of one that was off, that
        # it keeps to its path.
        def waiting(strolls: bool) -> tuple:
            """A goat three blocks north of where it will run from, with 25 ticks to wait: the first of which its first three drew this.
            (One that does nothing does so for thirty ticks or more - and may have a way to go all the same: a stroll that was drawn
            before is no business of DoNothing's.)"""
            for _ in range(60):
                eid, tag = made("goat", (9, 0, 9), STILL + waits(25, 6000))
                a.values.pop((eid, PATHS), None)        # (what was told of another, whose id it has: its way, and what its head did)
                a.events[:] = [told_of for told_of in a.events if told_of[0] != eid]
                for _ in range(3):
                    step()
                off = a.values.get((eid, PATHS)) is not None
                if off if strolls else runs(eid, "DoNothing") and not off and told(eid, "walk_target") == "-":
                    return eid, tag
                lock.console("tp @e[tag=%s] %d -300 %d" % (tag, ox, oz))
                lock.sync()
            raise AssertionError("sixty goats, and none of them drew it")
        for name, build in (("open ground", ()), ("a wall five blocks off", (((7, 0, 11), (7, 1, 13)),)),
                            ("a wall three blocks off on every side", (((5, 0, 12), (5, 1, 12)), ((2, 0, 9), (2, 1, 9)), ((2, 0, 15), (2, 1, 15)),
                                                                      ((-1, 0, 12), (-1, 1, 12))))):
            begin()
            for low, high in build:
                lock.console(f"fill {at(low)} {at(high)} minecraft:stone")
            made("cow", WHOM, STILL)
            eid, tag = waiting(False)
            facts = {"begins after": wait(lambda: runs(eid, "PrepareRamNearestTarget") or (eid, 59) in a.events, 40),
                     "its head": [event for who, event in a.events if who == eid]}
            if not facts["its head"]:
                facts["goes to"] = told(eid, "walk_target")
                lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
                lock.sync()
                for tick in range(1, 91):
                    step()
                    facts[f"tick {tick}"] = moved(tag)
                    if (eid, 58) in a.events:
                        break
                facts["its head is down"] = (eid, 58) in a.events
                st = asked(tag)
                facts["stands in"] = st and tuple(math.floor(v) for v in st["pos"])
            else:
                facts["waits"] = told(eid, "ram_cooldown_ticks")
            out.append((f"a goat gets ready to ram: {name}", facts))
        begin()
        made("cow", WHOM, STILL)
        eid, tag = waiting(True)
        off = tuple(a.values[(eid, PATHS)]["target"])
        facts = {"begins after": wait(lambda: runs(eid, "PrepareRamNearestTarget") or (eid, 59) in a.events, 40), "goes to": told(eid, "walk_target")}
        for _ in range(3):
            step()
        path = a.values.get((eid, PATHS))
        facts["goes where it was off to first"] = path is not None and tuple(path["target"]) == off
        out.append(("a goat gets ready to ram: off for a stroll", facts))
        # ---- a jump, to the bit: a pillar four blocks high in a floor of glass, which nobody lands on, with one block of grass
        # in it five blocks east; and glass over it, three blocks over the goat's feet: of the four angles it may jump at, in
        # an order that is drawn, 65 degrees alone passes under that (it rises by 1.77 at the most, the next by 2.41, and the
        # goat is 0.91 high as it jumps)
        begin()
        lock.console(f"fill {at((3, -1, 3))} {at((13, -1, 13))} minecraft:glass")
        lock.console(f"setblock {at((13, -1, 8))} minecraft:grass_block")
        lock.console(f"fill {at((8, 0, 8))} {at((8, 3, 8))} minecraft:stone")
        lock.console(f"fill {at((3, 7, 3))} {at((13, 7, 13))} minecraft:glass")
        lock.sync()
        eid, tag = made("goat", (8, 4, 8), STILL + waits(6000, 25))
        facts = {"wants to jump within 60": wait(lambda: runs(eid, "LongJumpToRandomPos"), 60) is not None, "looks at": told(eid, "look_target"),
                 "activities": dump(eid).get("activities")}
        del a.sounds[:]
        facts["off after"] = wait(lambda: told(eid, "long_jump_mid_jump") == "true", 60)
        facts["heard, off"] = heard()
        for tick in range(1, 40):
            facts[f"tick {tick}"] = (moved(tag), POSES.get(a.data.get(eid, {}).get(mc.DATA["kPose"], 0)))
            if told(eid, "long_jump_mid_jump") != "true":
                break
            step()
        lands = [(loud, pitch) for sound, who, loud, pitch in a.voices if sound == SOUND["kEntityGoatStep"] and who == eid]
        facts.update({"heard, down": lands, "waits as it should": within(eid, "long_jump_cooling_down", 600, 1200),
                      "health": of_tag(tag, "Health")})
        out.append(("a goat jumps", facts))
        # ---- off honey it jumps nowhere: it is asked, looks for no landing, and waits for half as long as between two jumps
        begin()
        lock.console(f"fill {at((3, -1, 3))} {at((13, -1, 13))} minecraft:glass")
        lock.console(f"setblock {at((13, -1, 8))} minecraft:grass_block")
        lock.console(f"fill {at((8, 0, 8))} {at((8, 2, 8))} minecraft:stone")
        lock.console(f"setblock {at((8, 3, 8))} minecraft:honey_block")
        lock.sync()
        eid, tag = made("goat", (8, 3.9375, 8), STILL + waits(6000, 25))
        gone, facts = False, {"looks for a landing": False, "waits half as long": False}
        for _ in range(60):
            step()
            facts["looks for a landing"] |= runs(eid, "LongJumpToRandomPos")
            left = told(eid, "long_jump_cooling_down")
            gone = gone or left == "-"
            if gone and left not in (None, "-"):
                # (Drawn as it is asked, and counted down in the same tick: CountDownCooldownTicks has its turn behind.)
                facts["waits half as long"] = within(eid, "long_jump_cooling_down", 299, 599)
                break
        for _ in range(45):         # (one that had found a landing would be off by now)
            step()
        facts.update({"stands": moved(tag), "heard": heard()})
        out.append(("a goat on honey", facts))
        # ---- level ground: wherever it could jump to it can walk to. (A floor in the air: few of its strolls find a place there, and
        # none leads off it, as they would on the grass.)
        begin()
        lock.console(f"fill {at((6, 9, 6))} {at((10, 9, 10))} minecraft:stone")
        lock.sync()
        eid, tag = made("goat", (8, 10, 8), STILL + waits(6000, 25))
        gone, half = False, False
        for _ in range(45):
            step()
            left = told(eid, "long_jump_cooling_down")
            walk = re.fullmatch(r"BlockPos\{x=(-?\d+), y=(-?\d+), z=(-?\d+)\}", told(eid, "walk_target") or "")
            if walk:        # (a stroll, for which it has no speed - and while it wants to be elsewhere it looks for no jump: it is put there)
                x, y, z = (int(v) for v in walk.groups())
                lock.console(f"tp @e[tag={tag},limit=1] {x + 0.5!r} {y} {z + 0.5!r}")
                lock.sync()
            gone = gone or left == "-"
            if gone and left not in (None, "-"):
                half = within(eid, "long_jump_cooling_down", 300, 600)
                break
        out.append(("a goat on level ground", {"waits half as long": half, "heard": heard()}))
        # ---- two falls: of thirteen blocks and a half, of twenty and a half
        begin()
        fallen = [made("goat", (x, y, 4), NO_SPEED + BUSY + ",IsScreamingGoat:1b")[1] for x, y in ((4, 13.5), (9, 20.5))]
        lock.run(45)
        a.absorb()
        out.append(("two goats fall", {"health": [of_tag(tag, "Health") for tag in fallen], "heard": heard()}))
        # ---- a hand: milk, and wheat
        for name, more in (("a goat", ""), ("a goat that screams", ",IsScreamingGoat:1b"), ("a young goat", ",Age:-24000")):
            begin(stands=(4, 0, 8))
            eid, tag = made("goat", START, STILL + BUSY + more)
            facts = {}
            for item in ("kBucket", "kWheat"):
                del a.sounds[:]
                del a.events[:]
                b.slots.clear()
                use_on(eid, item)
                facts[item] = {"heard": heard(), "its events": [event for who, event in a.events if who == eid], "tag": tags(tag),
                               "B has milk": any(stack and stack[0] == mc.ITEM["kMilkBucket"] for stack in b.slots.values())}
            lock.console(f"clear {name_b}")
            out.append((f"a hand and {name}", facts))
        # ---- two that scream, fed: one that screams; one that grows up; one that a command makes, and a tag says nothing of
        begin(stands=(6, 0, 5))
        parents = [made("goat", (x, 0, 8), STILL + BUSY + ",IsScreamingGoat:1b") for x in (5, 7)]
        known = len(a.added)
        for eid, _ in parents:
            use_on(eid, "kWheat")
        facts = {"a young one within 140": wait(lambda: bool(new_of("kGoat", known)), 140) is not None}
        step()
        child = "@e[type=goat,tag=!mp,limit=1]"
        facts.update({"it is": [(shown(eid), within(eid, "ram_cooldown_ticks", 598, 6000), within(eid, "long_jump_cooling_down", 598, 1200))
                                for eid in new_of("kGoat", known)],
                      "its tag": [query(child, key) for key in ("IsScreamingGoat", "HasLeftHorn", "HasRightHorn", STRENGTH)]})
        out.append(("two goats that scream, fed", facts))
        begin()
        eid, tag = made("goat", START, STILL + BUSY + ",Age:-2")
        facts = {"before": (shown(eid)["baby"], of_tag(tag, STRENGTH))}
        lock.run(3)
        a.absorb()
        facts["after"] = (shown(eid)["baby"], of_tag(tag, STRENGTH), of_tag(tag, "Age"))
        out.append(("a goat grows up", facts))
        begin()
        known = len(a.added)
        lock.console("summon minecraft:goat %r %d %r" % (w(START)[0] + 0.5, w(START)[1], w(START)[2] + 0.5))
        step()
        # (By its UUID: the young one of the step before the last, which has no tag either, may not have died below the world yet.)
        out.append(("a goat without a tag", {"it is": [(shown(eid)["baby"], within(eid, "ram_cooldown_ticks", 599, 6000),
                                                       within(eid, "long_jump_cooling_down", 599, 1200),
                                                       query(str(uuid.UUID(bytes=a.uuids[eid])), STRENGTH)) for eid in new_of("kGoat", known)]}))
        # ---- what a tag says of its voice and its horns: what is no number is as none, and none is a horn
        begin()
        facts = {}
        for i, said in enumerate(("0b", "1b", "256", "2.5f", "-0.5d", '"no"')):
            eid, tag = made("goat", (START[0] + 2 * i, 0, START[2]), STILL + BUSY + f",IsScreamingGoat:{said},HasLeftHorn:{said}")
            facts[said] = (shown(eid), of_tag(tag, "IsScreamingGoat"), of_tag(tag, "HasLeftHorn"), of_tag(tag, "HasRightHorn"))
        out.append(("a goat's horns in a tag", facts))
        # ---- a command turns it: its head no further from its body than it turns it itself
        begin()
        eid, tag = made("goat", START, STILL + BUSY + ",NoAI:1b,Rotation:[0f,0f]")
        facts = {}
        for name in ("its head", "its head, its body come after it"):
            lock.console(f"rotate @e[tag={tag},limit=1] 90 0")
            for _ in range(4):
                lock.sync()
            a.absorb()
            facts[name] = a.heads.get(eid)
            lock.run(24)        # (rotateHeadTowardsFront: twenty ticks with its head as it is)
        st = asked(tag)
        out.append(("a goat turned", {**facts, "turned": st and tuple(st["rot"])}))
        # ---- fire: it panics; and wheat in a hand, and the way it comes, tick by tick
        begin()
        eid, tag = made("goat", START, STILL + BUSY)
        lock.console(f"setblock {at(START)} minecraft:fire")
        lock.sync()
        out.append(("a goat in fire", {"panics within 40": wait(lambda: runs(eid, "AnimalPanic"), 40) is not None,
                                       "is_panicking": told(eid, "is_panicking")}))
        lock.console(f"setblock {at(START)} minecraft:air")
        begin(stands=GOAL)
        eid, tag = made("goat", START, STILL + BUSY)
        b.give(36, "kWheat")
        lock.sync()
        facts = {"follows within 30": wait(lambda: runs(eid, "FollowTemptation"), 30) is not None}
        lock.run(5)         # (its walk begins a tick sooner if a stroll was under way: by now it has begun)
        lock.console(f"rotate @e[tag={tag},limit=1] -90 0")
        lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
        lock.sync()
        for tick in range(1, 61):
            step()
            facts[f"tick {tick}"] = moved(tag)
        facts["follows still"] = runs(eid, "FollowTemptation")
        out.append(("a goat and wheat, tick by tick", facts))
        begin()
        lock.console("gamerule minecraft:natural_health_regeneration true")
        lock.console("time set 1000")
        lock.console("difficulty peaceful")
        return out

    def horse_part() -> list:
        """A horse and its kin, step by step: (name, {fact: value}). What is drawn is compared as what every draw has in
        common: the range it is in, that it happens within so many ticks."""
        out = []
        STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
        (sx, sy, sz), (gx, gy, gz) = w(START), w(GOAL)
        SOUND, FLAGS = mc.SOUND, mc.HORSE_DATA["kIdFlags"]
        TAME, STANDS, MOUTH = 2, 32, 64
        KIN = tuple(kind for word, kind in KINDS_OF_HORSES.items() if word in only or not only & KINDS_OF_HORSES.keys())
        HEARD = {number: name for name, number in SOUND.items()
                 if any(part in name for part in ("Horse", "Donkey", "Mule", "Llama", "GenericSmallFall", "GenericBigFall"))
                 and not name.endswith(("Ambient", "AmbientWater")) and "Step" not in name}

        rode = [False]      # whether B has sat on something since it was last let off

        def let_off() -> None:
            """B off what it sits on, before that is put away - or it goes where that goes -, and able to get on another: who
            got off gets on nothing for sixty ticks."""
            if rode[0]:
                lock.console(f"ride {name_b} dismount")
                lock.run(62)
                rode[0] = False

        def begin(stands: tuple | None = None) -> None:
            """A plot with nothing on it but a floor of stone (on grass a horse grazes), by night; B with an empty hand,
            where a step wants it - on nothing."""
            let_off()
            lock.console("tp %s %r %d %r" % (name_b, *park))
            lock.sync()
            away()
            clear_plot()
            lock.console(f"fill {at((-1, -1, -1))} {at((SIZE, -1, SIZE))} minecraft:stone")
            lock.console("time set 18000")
            if stands is not None:
                x, y, z = w(stands)
                lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
            b.give(36, None)
            b.select(0)
            lock.sync()
            lock.run(2)
            a.absorb()
            b.absorb()
            del a.sounds[:]
            del a.events[:]

        def another(kind: str, more: str) -> tuple:
            """The next of a row of them on the same plot, B where it was."""
            let_off()
            x, y, z = w((START[0] + 2, 0, START[2]))
            lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
            away()
            del a.sounds[:]
            del a.events[:]
            return summon_even(kind, sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b" + more)

        def flags(eid: int) -> int:
            return a.data.get(eid, {}).get(FLAGS, 0)

        def heard() -> list:
            got = [HEARD[sound] for sound in a.sounds if sound in HEARD]
            del a.sounds[:]
            return got

        def rides(eid: int) -> bool | None:
            """Whether B got on it, as it was told itself since it last read (ServerPlayer.startRiding) - it may have been thrown since: who
            is sat on ticks with every loop -; None: it was told nothing."""
            now = None
            for name, data in b.log:
                if name == "set_passengers":
                    r = mc.Reader(bytes.fromhex(data))
                    vehicle, on_it = r.varint(), [r.varint() for _ in range(r.varint())]
                    if vehicle == eid:
                        now = now or len(on_it) > 0
            return now

        def wait(what, ticks: int, by: int = 1) -> int | None:
            for tick in range(by, ticks + 1, by):
                lock.run(by)
                if what():
                    return tick
                a.absorb()
                b.absorb()
            return None

        def seen(what):
            """...asked of what A has read by then."""
            def ask():
                a.absorb()
                b.absorb()
                return what()
            return ask

        def click(eid: int, item: str | None, sneaks: bool = False) -> bool | None:
            """B's right button: whether B sits on it then."""
            b.give(36, item)
            b.select(0)
            if sneaks:
                b.c.send("player_input", bytes([0x20]))
            lock.sync()
            a.absorb()
            b.absorb()
            b.c.send("interact", mc.interact(eid, 0, sneaks))
            lock.sync()
            on_it = rides(eid)
            rode[0] = rode[0] or bool(on_it)
            if sneaks:
                b.c.send("player_input", bytes([0]))
            b.give(36, None)
            lock.sync()
            return on_it

        def tags(tag: str, *more: str) -> dict:
            return {key: of_tag(tag, key) for key in ("Tame", "Bred", "Temper", "EatingHaystack", "InLove", "Age", "Health", *more)}

        lock.console("difficulty easy")
        lock.console("weather clear")
        # ---- what each is told to be, and what a tag that says nothing has it save
        for kind in KIN:
            begin()
            eid, tag = summon_even(kind, sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
            lock.run(3)
            a.absorb()
            out.append((f"a {kind}", {"goals": [(priority, name) for priority, _, name in a.values.get((eid, GOALS)) or []],
                                      "tag": tags(tag, "Owner", "Variant", "ChestedHorse", "SkeletonTrap", "SkeletonTrapTime", "Strength",
                                                  "DespawnDelay"), "flags": flags(eid)}))
        # ---- as a command makes it, and an egg: forty of each, by what every draw has in common
        for kind in KIN:
            begin()
            known = len(a.added)
            for i in range(40):
                x, _, z = w((1 + i % 8 * 2, 0, 1 + i // 8 * 3))
                lock.console(f"summon minecraft:{kind} {x + 0.5!r} {sy} {z + 0.5!r}")
            lock.sync()
            lock.run(1)
            a.absorb()
            made = new_of("k" + "".join(part.capitalize() for part in kind.split("_")), known)
            told = [query("-".join(a.uuids[eid].hex()[i:j] for i, j in ((0, 8), (8, 12), (12, 16), (16, 20), (20, 32)))) or "" for eid in made]
            facts = {"made": len(made)}
            for key in ("max_health", "movement_speed", "jump_strength"):
                bases = [float(m.group(1)) for text in told
                         for m in [re.search(r'\{[^{}]*"?id"?: "minecraft:' + key + r'"[^{}]*\}', text)] if m
                         for m in [re.search(r"base: ([-0-9.E]+)d", m.group(0))] if m]
                low, high = {"max_health": (15.0, 30.0), "movement_speed": (0.1124, 0.3376), "jump_strength": (0.3999, 1.0001)}[key]
                facts[key] = {"said by": len(bases), "in range": all(low <= v <= high for v in bases), "drawn": len(set(bases)) > 5}
            for key in ("Variant", "Strength"):
                values = [int(m.group(1)) for text in told for m in [re.search(key + r": (-?\d+)", text)] if m]
                facts[key] = {"said by": len(values), "drawn": len(set(values)) > 1, "coats": max((v & 255 for v in values), default=0) < 7,
                              "markings": max((v >> 8 for v in values), default=0) < 5}
            facts["young"] = sum(1 for text in told if re.search(r"\bAge: -", text))
            out.append((f"forty times a {kind}", facts))
        # ---- a hand: with nothing, with what is no food, with each food - wild and tame, whole and hurt, a foal
        FOODS = ("kWheat", "kSugar", "kHayBlock", "kApple", "kRedMushroom", "kCarrot", "kGoldenCarrot", "kGoldenApple", "kEnchantedGoldenApple")
        STATES = (("wild", ""), ("wild and hurt", ",Health:10.0f,Temper:5"), ("tame", ",Tame:1b"), ("tame and hurt", ",Tame:1b,Health:10.0f"),
                  ("a foal", ",Age:-24000"), ("a foal of a locked age", ",Age:-24000,AgeLocked:1b"), ("a parent a while ago", ",Tame:1b,Age:3000"))
        for kind in KIN:
            begin((START[0] + 2, 0, START[2]))
            for state, more in STATES:
                facts = {}
                for item in (None, "kStick", "kSaddle", "kIronHorseArmor", "kWhiteCarpet", "kChest", *FOODS):
                    eid, tag = another(kind, more)
                    on_it = click(eid, item)
                    a.absorb()
                    lock.run(1)     # (what it wears is told with its next tick)
                    a.absorb()
                    worn = {slot: ITEM_NAME.get(stack[0]) for slot, stack in a.worn.get(eid, {}).items()}
                    if on_it:       # (what comes of that is loops and draws, and has a step of its own)
                        heard()
                        facts[item or "an empty hand"] = (on_it, of_tag(tag, "ChestedHorse"), worn)
                        continue
                    facts[item or "an empty hand"] = (
                        on_it, flags(eid), sorted(heard()), sorted(what for who, what in a.events if who == eid),
                        tuple(tags(tag, "ChestedHorse").values()), worn)
                out.append((f"a hand and a {kind}: {state}", facts))
        # ---- who sits on a wild one: as bad a temper as can be, and as good a one
        for kind in KIN:
            for name, temper in (("of no temper", -5), ("of the best temper", 100)):
                begin((START[0] + 2, 0, START[2]))
                eid, tag = summon_even(kind, sx + 0.5, float(sy), sz + 0.5, STILL + f",OnGround:1b,Temper:{temper}")
                heard()
                on_it = click(eid, None)
                lock.run(2)
                a.absorb()
                facts = {"rides": on_it, "runs": a.started.get((eid, "RunAroundLikeCrazyGoal"), 0) > 0}
                if on_it:
                    facts["settled"] = wait(seen(lambda: any(what in (6, 7) for who, what in a.events if who == eid)), 1000, 5) is not None
                    lock.run(1)     # (the event is said at once, and its flags with what the tracker tells behind the tick)
                    a.absorb()
                facts.update({"told": sorted(what for who, what in a.events if who == eid), "flags": flags(eid) & ~MOUTH, "heard": sorted(heard()),
                              "tag": tags(tag), "its owner is B": of_tag(tag, "Owner") is not None and
                              of_tag(tag, "Owner") == query(name_b, "UUID")})
                out.append((f"who sits on a {kind} {name}", facts))
        # ---- how long it stands on its hind legs, has its mouth open, grazes; a blow has it rear, now and then
        for kind in KIN:
            begin((START[0] + 2, 0, START[2]))
            eid, tag = summon_even(kind, sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
            click(eid, "kStick")
            a.absorb()
            facts = {"flags": flags(eid), "stands for": wait(seen(lambda: not flags(eid) & STANDS), 40)}
            click(eid, "kWheat")
            a.absorb()
            facts.update({"with food": flags(eid), "its mouth shuts after": wait(seen(lambda: not flags(eid) & MOUTH), 40)})
            out.append((f"a {kind} is made angry, and fed", facts))
            begin()
            eid, tag = summon_even(kind, sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b,EatingHaystack:1b")
            a.absorb()
            out.append((f"a {kind} grazes", {"flags": flags(eid), "for": wait(seen(lambda: not flags(eid) & 16), 60)}))
            begin((START[0] + 2, 0, START[2]))
            eid, tag = summon_even(kind, sx + 0.5, float(sy), sz + 0.5,
                                   ',attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:max_health",base:1000d}],OnGround:1b')
            reared = False
            for _ in range(30):
                b.c.send("attack", mc.varint(eid))
                b.c.send("punch", b"")
                lock.sync()
                a.absorb()
                reared = reared or bool(flags(eid) & STANDS)
                lock.run(21)
            a.absorb()
            facts = {"rears of a blow": reared, "panics": a.started.get((eid, "MountPanicGoal"), 0) > 0 or a.started.get((eid, "PanicGoal"), 0) > 0}
            out.append((f"a {kind} is hit", facts))
        # ---- a fall: what is heard of it, and what it costs
        for kind in KIN:
            for name, more, up, lands in (("four blocks", "", 4, 11), ("four blocks, young", ",Age:-24000", 4, 11), ("eleven blocks", "", 11, 19)):
                begin()
                eid, tag = summon_even(kind, sx + 0.5, float(sy + up), sz + 0.5, STILL + more)
                lock.run(lands)
                a.absorb()
                out.append((f"a {kind} off {name}", {"health": of_tag(tag, "Health"), "heard": heard(), "at": (asked(tag) or {}).get("pos")}))
        # ---- two in love: who has a young one of whom, and what it is
        PAIRS = [(one, other) for one, other in (("horse", "horse"), ("horse", "donkey"), ("donkey", "horse"), ("donkey", "donkey"), ("mule", "mule"),
                                                 ("skeleton_horse", "skeleton_horse"), ("llama", "llama"), ("llama", "trader_llama"))
                 if one in KIN and other in KIN]
        for one, other in PAIRS:
            for name, more in (("tame", ",Tame:1b"), ("one of them wild", "")):
                begin()
                (x1, y1, z1), (x2, _, z2) = w((5, 0, 6)), w((5, 0, 9))
                bases = (',OnGround:1b,InLove:600,Variant:3,attributes:[{id:"minecraft:max_health",base:%dd},{id:"minecraft:jump_strength",base:0.7d},'
                         '{id:"minecraft:movement_speed",base:0.2d}]')
                summon_even(one, x1 + 0.5, float(y1), z1 + 0.5, bases % 20 + ",Tame:1b")
                summon_even(other, x2 + 0.5, float(y1), z2 + 0.5, bases % 30 + more)
                known = len(a.added)
                young = lambda: [(TYPE_NAME[a.mobs[eid][0]], eid) for eid in dict.fromkeys(a.added[known:])       # noqa: E731
                                 if eid in a.mobs and TYPE_NAME[a.mobs[eid][0]] not in ("kExperienceOrb", "kItem")]
                born = wait(seen(young), 260, 5) is not None
                child = "@e[type=!player,type=!experience_orb,type=!item,tag=!mp,limit=1]"
                facts = {"born": born, "of": [kind for kind, _ in young()]}
                if born:
                    text = query(child) or ""
                    base = {key: float(m.group(1)) for key in ("max_health", "jump_strength", "movement_speed")
                            for m in [re.search(r'\{[^{}]*"?id"?: "minecraft:' + key + r'"[^{}]*\}', text)] if m
                            for m in [re.search(r"base: ([-0-9.E]+)d", m.group(0))] if m}
                    facts.update({"young": (query(child, "Age") or "").startswith("-"), "tame": query(child, "Tame"), "bred": query(child, "Bred"),
                                  "health": 15.0 <= base.get("max_health", 0) <= 30.0, "jump": 0.6 < base.get("jump_strength", 0) < 0.8,
                                  "speed": 0.16 < base.get("movement_speed", 0) < 0.24, "persists": query(child, "PersistenceRequired")})
                out.append((f"a {one} and a {other} in love, {name}", facts))
        # ---- its screen: whose opens, how wide it is; what is put into it is heard, worn, and dropped with it
        for kind in KIN:
            for state, more in (("wild", ""), ("tame", ",Tame:1b"), ("tame and young", ",Tame:1b,Age:-24000"),
                                ("tame, with a chest", ",Tame:1b,ChestedHorse:1b,Strength:3")):
                begin((START[0] + 2, 0, START[2]))
                eid, tag = summon_even(kind, sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b" + more)
                lock.run(1)     # (what is put on one that has had no tick yet nobody hears)
                b.give(37, "kSaddle")
                b.give(38, "kIronHorseArmor")
                b.give(39, "kWhiteCarpet")
                b.give(40, "kStone")
                lock.sync()
                b.absorb()
                b.c.send("player_input", bytes([0x20]))
                b.c.send("interact", mc.interact(eid, 0, True))
                b.c.send("player_input", bytes([0]))
                lock.sync()
                opened = [mc.Reader(bytes.fromhex(data)) for name, data in b.log if name == "mount_screen_open"]
                facts = {"opens": len(opened)}
                if opened:
                    window, columns, mount = opened[0].varint(), opened[0].varint(), opened[0].i32()
                    facts.update({"columns": columns, "its own": mount == eid})
                    first = 2 + 3 * columns + 27
                    a.absorb()
                    heard()
                    for slot in (first + 1, first + 2, first + 3, first + 4):      # (each by a shift click; the server is told nothing of what it does)
                        b.c.send("container_click", mc.varint(window) + mc.varint(0) + struct.pack(">hb", slot, 0) + mc.varint(1) + mc.varint(0)
                                 + mc.hashed_stack(None))
                    lock.sync()
                    lock.run(1)
                    a.absorb()
                    facts.update({"heard": sorted(heard()), "wears": {slot: ITEM_NAME.get(stack[0]) for slot, stack in a.worn.get(eid, {}).items()},
                                  "holds": of_tag(tag, "Items"), "armor": of_tag(tag, "PersistenceRequired")})
                    known = len(a.added)
                    b.absorb()
                    lock.console(f"kill @e[tag={tag}]")
                    lock.run(2)
                    a.absorb()
                    facts.update({"shuts": sum(1 for name, _ in b.log if name == "container_close"),
                                  "leaves": [item for item in items_of(known) if item in ("kSaddle", "kIronHorseArmor", "kWhiteCarpet", "kStone", "kChest")]})
                out.append((f"the screen of a {kind}, {state}", facts))
        # ---- who steers one: what B's client is told of it on its way. That goes by loops of the server, not by the ticks asked for: what is
        # compared is what there is of it at all - where it is, which a client passes over that knows better, and what it would take: how
        # fast it goes (handleSetEntityMotion asks nobody who steers), a place it is put back to, one for B.
        WHERE = {"move_entity_pos", "move_entity_pos_rot", "move_entity_rot", "entity_position_sync", "rotate_head", "teleport_entity"}
        for kind in KIN:
            if kind in ("llama", "trader_llama"):
                continue
            begin((START[0] + 2, 0, START[2]))
            eid, tag = summon_even(kind, sx + 0.5, float(sy), sz + 0.5,
                                   ',OnGround:1b,Tame:1b,equipment:{saddle:{id:"minecraft:saddle",count:1}}')
            facts = {"rides": click(eid, None)}
            lock.run(4)
            a.absorb()
            heard()
            b.absorb()
            told, fast, put = set(), set(), {"move_vehicle": 0, "player_position": 0}
            b.logged = LOGGED | WHERE | set(put)
            for dx, dy in ((0.2, 0.0), (0.5, 0.0), (0.8, 0.0), (1.1, 0.42), (1.4, 0.75), (1.7, 1.0), (2.0, 1.17), (2.3, 1.25), (2.6, 1.25), (2.9, 1.17),
                           (3.2, 1.0), (3.5, 0.75), (3.8, 0.42), (4.1, 0.0), (4.4, 0.0), (4.7, 0.0), (5.0, 0.0), (5.3, 0.0), (5.6, 0.0), (5.6, 0.0)):
                if dx == 0.8:
                    b.c.send("player_command", mc.varint(0) + mc.varint(3) + mc.varint(90))      # START_RIDING_JUMP (of whom: nobody asks)
                b.c.send("move_vehicle", mc.move_vehicle(sx + 0.5 + dx, sy + dy, sz + 0.5, -90.0, 0.0, dy == 0.0))
                lock.run(1)
                for name, data in b.log:
                    if name in put:
                        put[name] += 1
                    elif name in WHERE | {"set_entity_motion", "set_entity_data", "entity_event", "set_passengers", "update_attributes"}:
                        r = mc.Reader(bytes.fromhex(data))
                        if (r.i32() if name == "entity_event" else r.varint()) != eid:
                            continue
                        told.add("where it is" if name in WHERE else name)
                        if name == "set_entity_motion":
                            fast.add(mc.read_lp_vec3(r))
                b.absorb()
            b.logged = LOGGED
            a.absorb()
            facts.update({"told of it": sorted(told), "how fast": sorted(fast), "put": put, "heard": sorted(heard()), "flags": flags(eid),
                          "at": [round(v, 3) for v in (asked(tag) or {}).get("pos") or ()]})
            out.append((f"a {kind} that B steers", facts))
        # ---- a row of llamas behind one that B leads; and the last of them tied to a fence
        for kind in ("llama", "trader_llama"):
            if kind not in KIN:
                continue
            for name, fence in (("the third nobody's", False), ("the third tied to a fence", True)):
                begin((START[0], 0, START[2]))
                fx, fy, fz = w((START[0] + 12, 0, START[2] + 2))
                if fence:
                    lock.console(f"setblock {fx} {fy} {fz} minecraft:oak_fence")
                row = []
                for i, more in enumerate((",leash:{UUID:%s}" % query(name_b, "UUID"), "", f",leash:[I;{fx},{fy},{fz}]" if fence else "")):
                    x, y, z = w((START[0] + 3 + 4 * i, 0, START[2]))
                    row.append(summon_even(kind, x + 0.5, float(y), z + 0.5,
                                           ',OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0.2d}]' + more)[1])
                lock.run(60)
                stood = (asked(row[2]) or {}).get("pos")
                for west in (3, 6, 9, 12):
                    x, y, z = w((START[0] - west, 0, START[2]))
                    lock.console(f"tp {name_b} {x + 0.5!r} {y} {z + 0.5!r}")
                    lock.sync()
                    lock.run(40)
                lock.run(100)
                places = [(x + 0.5, float(y), z + 0.5)] + [(asked(tag) or {}).get("pos") or (0.0, 0.0, 0.0) for tag in row]
                near = lambda one, other: math.dist(one, other) < 4.5       # noqa: E731
                out.append((f"three of a {kind} in a row, {name}", {
                    "the first by B": near(places[0], places[1]), "the second by the first": near(places[1], places[2]),
                    "the third by the second": near(places[2], places[3]), "the third stays": math.dist(stood, places[3]) < 3.0}))
        # ---- what it follows
        for kind, lures in (("horse", ("kGoldenCarrot", "kWheat")), ("donkey", ("kGoldenCarrot",)), ("zombie_horse", ("kRedMushroom", "kGoldenCarrot")),
                            ("skeleton_horse", ("kGoldenCarrot",)), ("llama", ("kHayBlock", "kWheat"))):
            for lure in lures if kind in KIN else ():
                begin(GOAL)
                eid, tag = summon_even(kind, sx + 0.5, float(sy), sz + 0.5, ",OnGround:1b")
                b.give(36, lure)
                lock.sync()
                lock.run(6)
                a.absorb()
                out.append((f"a {kind} and {lure}", {"follows": "TemptGoal" in running(eid)}))
        # ---- a llama that is hit spits, once; what it spits is gone where it lands
        for kind in ("llama", "trader_llama"):
            if kind not in KIN:
                continue
            begin((START[0] + 2, 0, START[2]))
            eid, tag = summon_even(kind, sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b")
            lock.console(f"gamemode survival {name_b}")
            lock.sync()
            lock.run(2)
            a.absorb()
            heard()
            known, spat = len(a.added), {}
            b.c.send("attack", mc.varint(eid))
            b.c.send("punch", b"")
            lock.sync()
            for tick in range(1, 131):
                lock.run(1)
                a.absorb()
                for who in a.added[known:]:
                    if who in a.mobs and a.mobs[who][0] == TYPE["kLlamaSpit"]:
                        spat.setdefault(who, tick)
            lock.console(f"gamemode creative {name_b}")
            lock.sync()
            out.append((f"a {kind} is hit by a player", {"spits": len(spat), "after": sorted(spat.values()), "heard": sorted(heard()),
                                                       "still there": len(new_of("kLlamaSpit", known)),
                                                       "is after them still": (a.values.get((eid, GOALS)) is not None and
                                                                               "LlamaHurtByTargetGoal" in running(eid))}))
        # ---- a skeleton horse that is a trap: nobody near, then B near; what one that nobody comes to is after its quarter of an hour
        if "skeleton_horse" in KIN:
            begin()
            eid, tag = summon_even("skeleton_horse", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b,SkeletonTrap:1b")
            lock.run(20)
            a.absorb()
            facts = {"alone": (of_tag(tag, "SkeletonTrap"), of_tag(tag, "SkeletonTrapTime"), len(new_of("kSkeleton", 0)))}
            known = len(a.added)
            lock.console(f"tp {name_b} {sx + 5.5!r} {sy} {sz + 0.5!r}")
            lock.sync()
            mark = len(a.log)
            for _ in range(6):
                lock.run(1)
                a.absorb()
                if new_of("kSkeleton", known):
                    break
            lock.run(1)
            sits = {}
            for name, data in a.log[mark:]:
                if name == "set_passengers":
                    r = mc.Reader(bytes.fromhex(data))
                    vehicle = r.varint()
                    sits[vehicle] = r.varint()
            a.absorb()
            horses, men = [eid] + new_of("kSkeletonHorse", known), new_of("kSkeleton", known)
            uuid_of = lambda who: "-".join(a.uuids[who].hex()[i:j] for i, j in ((0, 8), (8, 12), (12, 16), (16, 20), (20, 32)))      # noqa: E731
            facts.update({"horses": len(horses), "skeletons": len(men), "sat on": sorted(sits.get(who, 0) for who in horses),
                          "flags": sorted(flags(who) & ~STANDS for who in horses), "wear something on the head": sum(
                              1 for who in men if mc.EQUIPMENT_SLOT["kHead"] in a.worn.get(who, {})),
                          "stay": sorted((query(uuid_of(who), "PersistenceRequired") or "") for who in horses + men),
                          "safe": sorted((query(uuid_of(who), "invulnerable_time") or "") for who in horses + men), "tag": tags(tag, "SkeletonTrap")})
            out.append(("a skeleton horse that is a trap", facts))
            for more in (",SkeletonTrap:1b", ",SkeletonTrap:1b,PersistenceRequired:1b", ""):
                begin()
                eid, tag = summon_even("skeleton_horse", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b,SkeletonTrapTime:17995" + more)
                gone = wait(seen(lambda: eid not in a.mobs), 12)
                out.append((f"a skeleton horse that waited{more}", {"gone after": gone, "time": of_tag(tag, "SkeletonTrapTime") if gone is None else None}))
        if "trader_llama" in KIN:
            for more in ("", ",Tame:1b", ",PersistenceRequired:1b", ",Age:-90,AgeLocked:1b", ",Age:-90"):
                begin()
                eid, tag = summon_even("trader_llama", sx + 0.5, float(sy), sz + 0.5, STILL + ",OnGround:1b,DespawnDelay:6" + more)
                gone = wait(seen(lambda: eid not in a.mobs), 12)
                out.append((f"a trader's llama whose time is over{more}", {"gone after": gone,
                                                                         "time": of_tag(tag, "DespawnDelay") if gone is None else None}))
        begin()
        clear_plot()
        lock.console("difficulty peaceful")
        return out

    recorded, walked, fought = [], [], []
    sniffed = []
    if not only & PARTS or "sniffer" in only:
        sniffed = sniffer_part()
        for name, facts in sniffed:
            print(f"{name}: {facts if len(str(facts)) < 900 else str(facts)[:900] + ' ...'}")
    told_goals, idle = [], {}
    bred, farm = [], []
    thought = []
    if not only & PARTS or "brain" in only:
        thought = brain_part()
        for name, facts in thought:
            print(f"{name}: {facts if len(str(facts)) < 900 else str(facts)[:900] + ' ...'}")
    camels = []
    if not only & PARTS or "camel" in only:
        camels = camel_part()
        for name, facts in camels:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    horses = []
    if not only & PARTS or "horse" in only:
        horses = horse_part()
        for name, facts in horses:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    if not only & PARTS or "breed" in only:
        lock.console("difficulty peaceful")
        bred = breed_part()
        for name, facts in bred:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    eggs = []
    if not only & PARTS or "eggs" in only:
        lock.console("difficulty easy")
        eggs = eggs_part()
        lock.console("difficulty peaceful")
        for name, facts in eggs:
            print(f"{name}: {facts}")
    stepped = []
    if not only & PARTS or "steps" in only:
        stepped = steps_part()
        for name, facts in stepped:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    sized = []
    if not only & PARTS or "sizes" in only:
        sized = sizes_part()
        for name, facts in sized:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    leads = []
    if not only & PARTS or "leash" in only:
        leads = leash_part()
        for name, facts in leads:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    placed = []
    if not only & PARTS or "placing" in only:
        placed = placing_part()
        for name, facts in placed:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    if not only & PARTS or "farm" in only:
        lock.console("difficulty peaceful")
        farm = farm_part()
        for name, facts in farm:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    if not only & PARTS or "fight" in only:
        fought = fight_part()
        for name, facts in fought:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    goats = []
    if not only & PARTS or "goat" in only:
        goats = goat_part()
        for name, facts in goats:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    frogs = []
    if not only & PARTS or "frog" in only:
        frogs = frog_part()
        for name, facts in frogs:
            print(f"{name}: {facts if len(str(facts)) < 900 else str(facts)[:900] + ' ...'}")
    golems = []
    if not only & PARTS or "golem" in only:
        golems = golem_part()
        for name, facts in golems:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    doors = []
    if not only & PARTS or "doors" in only:
        doors = doors_part()
        for name, facts in doors:
            print(f"{name}: {facts if len(str(facts)) < 900 else str(facts)[:900] + ' ...'}")
    vindicators = []
    if not only & PARTS or "vindicator" in only:
        vindicators = vindicator_part()
        for name, facts in vindicators:
            print(f"{name}: {facts if len(str(facts)) < 900 else str(facts)[:900] + ' ...'}")
    of_villagers = []
    if not only & PARTS or "villager" in only:
        of_villagers = villager_part()
        for name, facts in of_villagers:
            print(f"{name}: {facts if len(str(facts)) < 900 else str(facts)[:900] + ' ...'}")
    struck_down = []
    if not only & PARTS or "lightning" in only:
        struck_down = lightning_part()
        for name, facts in struck_down:
            print(f"{name}: {facts if len(str(facts)) < 900 else str(facts)[:900] + ' ...'}")
    ended = []
    if not only & PARTS or "end" in only:
        ended = end_part()
        for name, facts in ended:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    picked = []
    if not only & PARTS or "pickup" in only:
        picked = pickup_part()
        for name, facts in picked:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    ticked = []
    if not only & PARTS or "ticks" in only:
        ticked = ticks_part()
        for name, facts in ticked:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    of_jockeys = []
    if not only & PARTS or "jockeys" in only:
        of_jockeys = jockeys_part()
        for name, facts in of_jockeys:
            print(f"{name}: {facts if len(str(facts)) < 600 else str(facts)[:600] + ' ...'}")
    creakings = []
    if not only & PARTS or "creaking" in only:
        creakings = creaking_part()
        for name, facts in creakings:
            print(f"{name}: {facts if len(str(facts)) < 900 else str(facts)[:900] + ' ...'}")
    if not only & PARTS or "goals" in only:
        lock.console("difficulty peaceful")
        told_goals = goals_part()
        for name, facts in told_goals:
            print(f"{name}: {facts}")
    if not only & PARTS or "idle" in only:
        lock.console("difficulty peaceful")
        idle = idle_part()
        print(f"a herd: {idle}")
    # (-k paths, -k walk: the part; any other word: the scenarios whose names hold that word.)
    words = {word for word in only if word not in PARTS}
    # (The ground about the plot whole again, and under A: what the creepers of `fight` have taken out of it is drawn, and a search looks at it.)
    lock.console(f"fill {at((-14, -BELOW, -14))} {at((SIZE + 13, -2, SIZE + 13))} minecraft:dirt")
    lock.console(f"fill {at((-14, -1, -14))} {at((SIZE + 13, -1, SIZE + 13))} minecraft:grass_block")
    lock.sync()
    if not only & PARTS or "walk" in only:
        lock.console("difficulty peaceful")
        for sc in walks():
            if words and not any(word in sc["name"] for word in words):
                continue
            got = walk(sc)
            walked.append(got)
            last = got["states"][-1] if got["states"] else None
            print(f"{sc['name']}: " + (f"{len(got['states']) - 1} ticks, to {tuple(round(v, 2) for v in last['pos'])}" if last else "nothing"))
        lock.console("tp @e[tag=mp] %d -300 %d" % (ox, oz))
    if not only & PARTS or "paths" in only:
        hostile = False
        for sc in scenarios():
            if words and not any(word in sc["name"] for word in words):
                continue
            if ("prey" in MOBS[sc["mob"]]) != hostile:      # (a peaceful world keeps no monster)
                hostile = not hostile
                lock.console("difficulty easy" if hostile else "difficulty peaceful")
            for _ in range(24 if sc["attack"] or MOBS[sc["mob"]].get("brain") else 4):
                got = play(sc)
                if got is not None:
                    break
            else:
                got = {"name": sc["name"], "path": None}
            got["difficulty"] = 1 if hostile else 0
            recorded.append(got)
            path = got.get("path")
            print(f"{sc['name']}: " + (f"{len(path['nodes'])} nodes, {'reached' if path['reached'] else 'not reached'}, asked by "
                                       f"{got['asker']} in tick {got['ticks']}" if path else "no path"))
        lock.console("tp @e[tag=mp] %d -300 %d" % (ox, oz))
        lock.console("difficulty peaceful")
    # ...and what the families of mobs have in files of their own (tools/vanilla/mob_steps/)
    families: dict[str, list] = {}
    for module in mob_steps.modules():
        if not only & PARTS or only & module.PARTS:
            found = module.record(types.SimpleNamespace(**locals()))
            families.update(found)
            print(f"{', '.join(sorted(module.PARTS))}: {sum(len(rows) for rows in found.values())} steps")
    lock.console(f"deop {name_a}")
    lock.sync()
    lock.close()
    json.dump({"families": families, "leash": leads, "jockeys": of_jockeys, "sizes": sized, "villager": of_villagers, "lightning": struck_down, "placing": placed, "ticks": ticked,
               "plot": [ox, oz], "scenarios": recorded, "walks": walked, "goals": told_goals, "idle": idle, "breed": bred, "farm": farm,
               "fight": fought, "brain": thought, "end": ended, "golem": golems, "eggs": eggs,
               "doors": doors, "vindicator": vindicators, "pickup": picked, "steps": stepped, "camel": camels,
               "sniffer": sniffed, "goat": goats, "frog": frogs, "creaking": creakings, "horse": horses},
              open(out_path, "w"))
    print(f"{len(recorded)} scenarios, {sum(1 for s in recorded if s.get('path'))} with a path, {len(walked)} walks -> {out_path}")


def _node(n: dict) -> str:
    return (f"{tuple(n['pos'])} {PATH_TYPE_NAME.get(n['type'], n['type'])} malus {n['malus']!r} walked {n['walked']!r} f {n['f']!r}"
            + (" closed" if n["closed"] else ""))


def _normalise(rec: dict) -> dict[str, list]:
    out = {}
    for sc in rec["scenarios"]:
        path = sc.get("path")
        if not path:
            out[sc["name"]] = [("path", "none")]
            continue
        # (A walk towards a target goes to a place that is drawn, and which of the two asks first - its attack, in the
        # tick it finds the target standing, or its walk - is drawn too, as when it finds the target is: what is the
        # same is that one of the two did.)
        if sc["asker"] in ("MeleeAttackGoal", "MoveTowardsTargetGoal") and not sc.get("attack", True):
            out[sc["name"]] = [("asked by", "its attack or its walk towards the target")]
            continue
        rows = [("asked by", sc["asker"]), ("target", f"{tuple(path['target'])} {'reached' if path['reached'] else 'not reached'}")]
        if sc["asker"] != "MoveTowardsTargetGoal":
            rows += [("node", _node(n)) for n in path["nodes"]]
            rows += [("open", _node(n)) for n in path["open"]]
            rows += [("closed", row) for row in sorted(_node(n) for n in path["closed"])]
            rows += [("targets", str(sorted(tuple(n["pos"]) for n in path["targets"])))]
        out[sc["name"]] = rows
    for part, rows in rec.get("families", {}).items():
        for name, facts in rows:
            out[f"{part}: {name}"] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    for name, facts in rec.get("steps", []):
        out["steps: " + name] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    for name, facts in rec.get("jockeys", []):
        out["jockeys: " + name] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    for name, facts in rec.get("sizes", []):
        out["sizes: " + name] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    for name, facts in rec.get("villager", []):
        out["villager: " + name] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    for name, facts in rec.get("lightning", []):
        out["lightning: " + name] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    for name, facts in rec.get("leash", []):
        out["leash: " + name] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    for name, facts in rec.get("placing", []):
        out["placing: " + name] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    for name, facts in rec.get("ticks", []):
        out["ticks: " + name] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    # What runs when: a fact a row. A place is the plot's own on either server (the bots stand on the same block).
    for name, facts in rec.get("goals", []):
        out["goals: " + name] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    for part in ("breed", "farm", "fight", "brain", "end", "golem", "eggs", "doors", "vindicator", "pickup", "camel", "sniffer", "goat",
                 "frog", "creaking", "horse"):
        for name, facts in rec.get(part, []):
            out[f"{part}: {name}"] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    if rec.get("idle"):
        # Counts of what is drawn (ABOUT): compared as numbers, by `_same`.
        out["idle: a herd of forty for six hundred ticks"] = [(key, json.dumps(value)) for key, value in sorted(rec["idle"].items())]
    for sc in rec.get("walks", []):
        # A walk, tick by tick: the doubles as they are (repr names them), the two angles as floats. (Of what its Brain leads the
        # first alone: whether it sees its leader over a wall, and holds its head up to them, is asked at the turns of a sensor,
        # whose phase is drawn. tests/unit/walk_test.cpp has the head as it was recorded.)
        led = "follows" in MOBS.get(sc["mob"].removeprefix("minecraft:"), {})
        out[sc["name"]] = [(f"tick {i}", f"at {tuple(st['pos'])} moving {tuple(st['vel'])} turned {st['rot'][0] if led else tuple(st['rot'])}"
                            f"{' on the ground' if st['ground'] else ''} fallen {st['fall']!r}") for i, st in enumerate(sc["states"])] \
            or [("walk", "none")]
    return out


ABOUT = {"strolls", "looks at a player", "looks about", "sounds", "eats", "bare", "carry", "put down"}     # counts of what is drawn
ABOUT_WIDE = {"looks at a player"}      # ...and of what depends on where the herd went as well


def _same(x: list, y: list) -> bool:
    """Two steps' rows are the same - a count of what is drawn when the two are within a third of each other
    (and within eight: a count of a few is a few either way)."""
    if len(x) != len(y):
        return False
    for (key, left), (other, right) in zip(x, y):
        if key != other:
            return False
        if key in ABOUT and left != right:
            p, q = json.loads(left), json.loads(right)
            # (How often a cow looks at a player is how many of the herd strolled to within six blocks of one: on
            # one server it is 18 in one recording and 41 in the next. It is held to having happened, and to no more
            # than three times as often.)
            if key in ABOUT_WIDE:
                if min(p, q) < 5 or max(p, q) > 3 * min(p, q):
                    return False
            elif abs(p - q) > max(8, max(p, q) / 3):
                return False
        elif left != right:
            return False
    return True


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = json.load(open(path_ref)), json.load(open(path_ours))
    left, right = _normalise(ref), _normalise(ours)
    different = 0
    print(f"################ what an operator is told (left: {path_ref}, right: {path_ours})")
    for name in left:
        x, y = left[name], right.get(name, [])
        same = _same(x, y)
        print(f"== {name}: {'same' if same else 'DIFFERENT'} ({len(x)} / {len(y)} rows)")
        if same:
            if x != y:      # (counts that are near enough: shown, so that a drift is seen)
                print("   " + "; ".join(f"{l[0]} {l[1]} / {r[1]}" for l, r in zip(x, y) if l != r))
            continue
        different += 1
        shown = 0
        for i in range(max(len(x), len(y))):
            lhs = x[i] if i < len(x) else ("", "")
            rhs = y[i] if i < len(y) else ("", "")
            if lhs != rhs and shown < 12:
                print(f" < {lhs[0]:9s}{lhs[1]}\n > {rhs[0]:9s}{rhs[1]}")
                shown += 1
    print(f"{different} steps differ")
    return different


# ---------------------------------------------------------------------------------------------- vectors

def _state_names() -> dict[int, str]:
    """state id -> "minecraft:oak_fence[east=true]": the block, and the properties that are not its default's."""
    path = ROOT / ".cache" / "mc" / mc.META["version"] / "reports" / "blocks.json"
    out = {}
    for name, block in json.loads(path.read_text()).items():
        default = next(s for s in block["states"] if s.get("default")).get("properties", {})
        for s in block["states"]:
            props = [f"{k}={v}" for k, v in s.get("properties", {}).items() if default[k] != v]
            out[s["id"]] = name + (f"[{','.join(props)}]" if props else "")
    return out


def _f32(v: float) -> float:
    return struct.unpack("<f", struct.pack("<f", v))[0]


def emit(path_ref: str, out_path: str) -> None:
    rec = json.load(open(path_ref))
    names = _state_names()
    entities = {t["name"]: t for t in json.loads(
        (ROOT / ".cache" / "mc" / mc.META["version"] / "gamedata" / "entities.json").read_text())["types"]}
    out = bytearray(b"PATHVEC1")

    def s(text: str) -> bytes:
        raw = text.encode()
        return struct.pack("<H", len(raw)) + raw

    def nodes(listed: list) -> bytes:
        return struct.pack("<I", len(listed)) + b"".join(
            struct.pack("<iiiffBBf", *n["pos"], n["walked"], n["malus"], n["closed"], n["type"], n["f"]) for n in listed)

    kept = [sc for sc in rec["scenarios"] if sc.get("path")]
    missing = [sc["name"] for sc in rec["scenarios"] if not sc.get("path")]
    if missing:
        raise SystemExit(f"no path was recorded of: {missing}")
    out += struct.pack("<I", len(kept))
    for sc in kept:
        attributes = entities[sc["mob"]]["attributes"]
        asker = ASKERS[sc["asker"]]
        # Mob.getMaxFallDistance: getComfortableFallDistance(0) - floor(0 + 3) - of a mob without a target; of
        # one with, of the health it has to spare: (int) (health - maxHealth * 0.33f), less four for every
        # step the difficulty is below hard, and not below nought. (What is summoned is in full health.)
        fall = 3
        if asker["target"]:
            health = _f32(attributes["minecraft:max_health"])
            spare = int(_f32(health - _f32(health * _f32(0.33)))) - (3 - sc["difficulty"]) * 4
            fall = math.floor(_f32(max(spare, 0) + 3.0))
        # PathNavigation: the longest path is the greater of FOLLOW_RANGE and 16 (requiredPathLength), and the
        # search may look at sixteen nodes a block of the follow range it was made with.
        follow = sc["follow"] or attributes["minecraft:follow_range"]
        path = sc["path"]
        # (A navigation asks of what stands on the ground or is in a fluid: what was summoned in water did not stand.)
        out += s(sc["name"]) + s(sc["mob"]) + struct.pack("<dddBB", *sc["start"], 0 if sc["wet"] else 1, 1 if sc["wet"] else 0)
        out += struct.pack("<iB", fall, 1 if sc["floats"] else 0)
        out += struct.pack("<iiifiif", *path["target"], max(_f32(follow), 16.0), asker["reach"], math.floor(_f32(follow) * 16.0), 1.0)
        out += struct.pack("<I", len(sc["blocks"])) + b"".join(struct.pack("<iii", x, y, z) + s(names[state]) for x, y, z, state in sc["blocks"])
        out += struct.pack("<B", path["reached"]) + nodes(path["nodes"]) + nodes(path["open"]) + nodes(path["closed"])
        out += struct.pack("<I", len(path["targets"])) + b"".join(struct.pack("<iii", *n["pos"]) for n in path["targets"])
    Path(out_path).write_bytes(out)
    print(f"{len(kept)} paths, {len(out)} bytes -> {out_path}")


def emit_walks(path_ref: str, out_path: str) -> None:
    rec = json.load(open(path_ref))
    names = _state_names()
    out = bytearray(b"WALKVEC1")

    def s(text: str) -> bytes:
        raw = text.encode()
        return struct.pack("<H", len(raw)) + raw

    kept = [sc for sc in rec.get("walks", []) if sc["mob"] != "minecraft:strider"]
    short = [sc["name"] for sc in kept if len(sc["states"]) < 20]
    if short or not kept:
        raise SystemExit(f"no walk was recorded of: {short or 'anything'}")
    out += struct.pack("<I", len(kept))
    for sc in kept:
        out += s(sc["name"]) + s(sc["mob"]) + struct.pack("<i", sc["id"]) + struct.pack("<ddd", *sc["lure"])
        out += struct.pack("<I", len(sc["blocks"])) + b"".join(struct.pack("<iii", x, y, z) + s(names[state]) for x, y, z, state in sc["blocks"])
        out += struct.pack("<I", len(sc["states"]))
        for st in sc["states"]:
            out += struct.pack("<ddddddffBd", *st["pos"], *st["vel"], *st["rot"], st["ground"], st["fall"])
    Path(out_path).write_bytes(out)
    print(f"{len(kept)} walks, {sum(len(sc['states']) - 1 for sc in kept)} ticks, {len(out)} bytes -> {out_path}")


def main() -> int:
    if len(sys.argv) >= 4 and sys.argv[1] == "record":
        if len(sys.argv) < 7:
            raise SystemExit("record <port> <out.json> <name A> <name B> <console>: the console keeps the servers in step - compare.py has one")
        only = frozenset(w for arg in sys.argv[7:] if arg.startswith("--only=") for w in arg[len("--only="):].split(",") if w)
        record(int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6], only)
        return 0
    if len(sys.argv) >= 4 and sys.argv[1] == "diff":    # (compare.py says --only= here too: the steps are the recording's)
        return 1 if diff(sys.argv[2], sys.argv[3]) else 0
    if len(sys.argv) >= 3 and sys.argv[1] == "emit":
        emit(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else str(ROOT / "tests" / "unit" / "data" / "paths.bin"))
        return 0
    if len(sys.argv) >= 3 and sys.argv[1] == "emit-walks":
        emit_walks(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else str(ROOT / "tests" / "unit" / "data" / "walks.bin"))
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
