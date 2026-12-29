#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server do when a block changes beside another, when a scheduled tick comes due,
when a random tick falls? Record it, on vanilla and on ours, and diff.

    block_probe.py vanilla <out.json> [nameA nameB] [--only=section,...]         # runs the vanilla server itself
    block_probe.py ours <elaine> <out.json> [nameA nameB] [--only=section,...]   # runs ours
    block_probe.py diff <vanilla.json> <ours.json> [-v]

`--only`: the sections to play (SECTIONS; a part of a name will do) - what compare.py's `-k` hands
on. A recording of some sections is compared with another of the same ones.

A recording is of two bots (tests/integration/mcproto.py, offline mode, creative): B builds, A
stands three blocks away and watches. Torches on a stone and on its sides, and the stone taken
away; torches placed under a block, looking level and looking down; a redstone lamp, a block of
redstone beside it, and the block gone; amethyst on a stone that goes; `/setblock` and `/fill`
from the console - destroying, sand into the air and forty blocks up, a torch into the air and
the block under it, a lamp beside a block of redstone; sand on a stone that goes, sand and
concrete powder and gravel placed in the air, gravel onto a torch. Then the random ticks, at 4096 a
section instead of 3: grass taking bare dirt and dying under a stone, copper weathering,
amethyst budding, nylium dying, copper stairs weathering as the stairs they are - and grass by the
time of day: the clock is stopped and set from the console to either side of the two ticks of the day
at which the sky gives grass light enough to spread. Then the blocks whose state is their shape:
stairs that turn corners and stop turning them, slabs by the half that is clicked and two halves
that become one block, fences, panes and walls that reach for what stands beside them and let
go of it, a wall under a block, a torch and a wall, lanterns that hang and stand and fall, chains,
end rods, glazed terracotta, mushroom blocks - by hand, and by `/setblock` and `/fill`. Then
plants: a poppy, a dead bush, an azalea and a cactus flower on what holds them and on what does
not, leaf litter and petals up to four to a block, what gives way to a stone that is set into it,
the ground dug from under them; barrels by where their player looks. Then water, set by the
console on a floor of stone, sixteen blocks from the bots (what water does to a player is
another matter): a source that spreads a block every five ticks and seven blocks far, and drains
when it is taken away; two sources and the cell between them; a hole within its reach, and the
hole filled in; a torch, an end rod, petals, a slab and a fence in its way; water set in the
air. Then lava: a source that spreads a block every thirty ticks and three blocks far, and
drains; water set beside a source and beside lava that flowed, lava over a pit of water, lava on
soul soil beside blue ice - obsidian, cobblestone, stone and basalt, each with its hiss; a torch
in its way. Then the water in blocks that hold it: a wet slab leaking to its sides, a wet top
slab leaking downwards, stairs between two sources, a wet lantern whose floor goes. Then the
sponge: set into spread water, set dry with water beside it, set beside a wet slab. Then what is
afloat: an item set into a pool, into a channel that carries it, dropped into the pool - a
splash, and the hiss of one that burned - into lava, where it burns up or, being of netherite,
floats: every move of it that the bots are told, and what they hear; and concrete powder that
falls into the pool from far enough up to be faster than a block a tick. Heads and banners: placed
standing and against a stone, a head under a signal, what a tag makes of each - shown to the bots, played
by a note block, dropped again - the shelf mushroom, infested deepslate, and a wither out of three skulls;
then eggs: a turtle's on sand before dawn, a sniffer's on moss and frogspawn on water, each let run until
it has hatched (what the bots are shown of block entities and which mobs appear is compared in those steps
alone: `shown`); shelves: stacks put on one, taken and swapped, read by a comparator, brought by a hopper and spilled,
a row of three under a signal that swaps with the hotbar and parts again. Shulker boxes: placed by the face that is
clicked, opened and shut - the event of its lid, what hangs on its side and lies on its top, an item and a player on
it - broken by a hand, by a command, by a piston, placed by a dispenser: what it drops as, with what it holds; and what
pistons push: an item on a block that goes up, before one that goes sideways, on honey and on slime, under an arm
that is drawn in, and a player before a piston's face and on its block (a bot stands where the server has it: its
moves, as the other is told them, are the server's own). Lightning: a bolt on a rod that
stands, lies and hangs, on one that has weathered, on copper, on copper stairs and on waxed copper; and the fire it
lights on easy and on normal. Boots: B walks between two pools in a pair with frost walker, and over soul soil in one with soul
speed, and asks how fast it is. Last, TNT on five sides of a block of redstone.

`vanilla` starts the reference server under the rules in AGENTS.md (from .cache/vanilla-server/,
the cached jar, Java 25; gamemode=creative, level-type=flat, spawn-protection=0,
simulation-distance=2) with `--world block-probe` - a world of this probe's own, made anew every
time, so that nothing an earlier recording built or blew up is in the way and the other probes'
world stays as it is. It sets the game rule from the console for the steps that are about random
ticks and puts it back. `ours` starts this server on a port of its own with
`--random-tick-speed=4096` - which the older sections count on all the while; the section growers sets
the rule on both servers, and leaves each as it found it - and a world it does not keep.

Every packet either bot receives about a block, a level event, a falling block, primed TNT or an
item on the ground is logged per step, with the tick that brought it: the game stands still but
for the ticks a step lets it take, one at a time (pace.py). `diff` lines two recordings
up step by step; where the order and the timing are the point - which of four torches breaks
first, how many ticks after its signal a lamp goes out, how long sand takes to become an entity
and to land - both are compared: the events of a step in the order they came, and for each how
many ticks after the step's first it came.

Reading the diff:
  * Positions are relative to the block B stands on; entity ids, UUIDs and seeds are cut.
  * An offset of n ticks is n ticks of the game, counted from the first thing of a step that a
    tick sends (block changes, entities): what a frozen game makes of the step's action is
    tick 0. Level events and sounds are compared by their order alone: vanilla sends them
    the moment they happen - between two ticks when a packet was the cause - and this server
    with the tick. Random ticks have no timing to compare - a step waits until what it is about
    has happened, and what is compared is that it did.
  * Items are compared as they were dropped; two that lie close enough become one stack,
    which is chance - and so is where a dropped item lies and when water reaches it: the
    splash of one is left out, but in the steps that follow their items.
  * Grass that dies under a block, and dirt that grass takes, is a random tick whenever it
    happens: in the steps that are timed, a block that becomes grass or dirt is left out. (On
    ours that is within a second, the random ticks being what they are for the whole run.)
  * Vanilla shows an entity the moment it is made, this server with the tick's other entities -
    after that tick's block changes - and each walks its entities in an order of its own
    (vanilla's is a hash map's). So three things are compared of a step, each in the order it
    came and none against another: what is said about blocks, which entities appear, and what
    is said of each entity.
  * The chunks whose blocks changed in a tick are told one after another, in an order that is
    nobody's rule: vanilla walks a hash set of chunk holders (by identity), this server sorts
    them. Where a step's changes lie in two chunks, each chunk's are compared in their order.
  * An item that is followed (the steps of what is afloat) is told every tick it is in a fluid:
    its moves are compared in their order, each with what it says, and not by the tick they are
    stamped with.
  * Of the sounds only those static_ids.hpp names are compared: a block being placed and footsteps are left out; so is
    where an item that dropped flies. What an explosion takes and throws about is chance, and
    container_probe.py's subject: once the fuses burn, the explosions are counted.
  * Vanilla's world has no mobs in it (`spawn_mobs` is off: a sheep eats grass, with a level
    event of its own).
  * Known differences are listed in docs/architecture.md ("Block updates").
"""
from __future__ import annotations

import json
import math
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from container_probe import Prober  # noqa: E402
from inventory_probe import QUICK_MOVE  # noqa: E402
from world_probe import PORT, SERVER_DIR, Vanilla  # noqa: E402
from pace import Lockstep  # noqa: E402

PROBE_WORLD = "block-probe"     # in .cache/vanilla-server/: this probe's, removed and made anew by `vanilla`
SECTIONS = ("torches", "falling", "random", "stairs", "fences", "plants", "water", "lava", "waterlogged", "sponge", "afloat", "doors",
            "tall", "beds", "crops", "golems", "growers", "trees", "meal", "pots", "sea", "bubbles", "ice", "cracking", "conduit", "attached", "candles", "clicked",
            "heads", "eggs", "shelves", "bookshelf", "jukebox", "campfire", "brewing", "lectern", "wire", "diodes", "comparator", "switches", "detectors", "pistons", "shulkers", "pushed", "hoppers", "rails", "carts", "crafter", "composters", "pitcher", "statues", "ghast", "spikes", "cauldrons", "dripstone", "fire", "sculk", "sculk_sensors", "sculk_events", "sculk_shriekers", "dripleaf", "eyeblossom", "decorated", "anvils", "brush", "geysers", "bells", "technical", "vaults", "hives", "command_blocks", "spawners", "trial", "portal", "hearts", "lightning", "boots", "tnt")
RANDOM_TICK_SPEED = 4096        # every cell of a section, on average, once a tick

WORLD = {"block_update", "section_blocks_update", "level_event", "add_transient_block", "sound", "explode", "block_entity_data",
         "block_event", "sound_entity"}
# The mobs a block makes of itself (a step with `shown`): how many of each kind appeared, and in which cell.
MOBS = {mc.ENTITY_TYPE[k]: k[1:].lower() for k in ("kWither", "kTurtle", "kSniffer", "kTadpole", "kCopperGolem", "kHappyGhast",
                                                     "kBee", "kZombie", "kPig")}
ENTITY = {"add_entity", "set_entity_data", "remove_entities", "bundle_delimiter", "move_entity_pos", "move_entity_pos_rot",
          "entity_position_sync", "set_entity_motion", "teleport_entity"}
TNT, ITEM_ENTITY, FALLING = mc.ENTITY_TYPE["kTnt"], mc.ENTITY_TYPE["kItem"], mc.ENTITY_TYPE["kFallingBlock"]


GAME_EVENTS = {v: k[1:] for k, v in mc.GAME_EVENT.items() if k != "kCount"}
WARDEN_SOUNDS = {v for k, v in mc.SOUND.items() if k.startswith("kEntityWarden")}


class Watcher(Prober):
    # (open_screen, container_close: read by the bot itself, to know the menu it has open - compared by nobody)
    logged = WORLD | ENTITY | {"disconnect", "system_chat", "open_screen", "container_close", "test_instance_block_status",
                               "debug/event", "level_particles", "update_mob_effect"}

    def __init__(self, port: int, name: str):
        super().__init__(port, name)
        self.tick = 0                   # how many ticks the step it is in has run
        self.stamps: list[int] = []     # the tick each logged packet came with

    def pump(self, seconds: float) -> None:
        super().pump(seconds)
        self.stamps += [self.tick] * (len(self.log) - len(self.stamps))


def record(port: int, out_path: str, name_a: str, name_b: str, random_ticks, console, only: set | None = None,
           rest_speed: int = 3) -> None:
    """`random_ticks`: a function that is called with True before the steps about random ticks and
    with False after (the game rule, where there is one). `console`: types a line on the server's
    console - which is also what keeps the server in step (pace.py): the game stands still but
    for the ticks a step lets it take, one at a time, and a packet is stamped with the tick that
    brought it. `only`: the sections to play; the beginning is always played. `rest_speed`: the random
    tick speed the server is left at by a section that sets the rule itself (ours has it, and runs at its setting)."""
    steps: list[dict] = []
    current = ["setup"]
    ended = [0, 0]      # how much of each bot's log the steps so far have taken

    def section(name: str) -> None:
        assert name in SECTIONS
        current[0] = name

    def wanted() -> bool:
        return not only or current[0] == "setup" or any(word in current[0] for word in only)

    lock = Lockstep(console)
    a, b = Watcher(port, name_a), Watcher(port, name_b)
    for bot in (a, b):
        bot.begin(lock)

    def step(name: str, action=None, ticks: int = 8, until=None, about=None, loose=False, follow=False, chance=False,
         shown=False, said=False, events=None, heard=False):
        """What a frozen game makes of `action` is tick 0; then `ticks` ticks, one by one.
        `until(blocks)`: go on (at most `ticks`) until the block changes B has seen in this
        step satisfy it. `about`: the places a step about random ticks is about - what becomes
        of them is what is compared, not when: its ticks pass twenty at a time. `loose`: a step
        of explosions - they are counted. `follow`: a step about where its items go - every move
        of them the bots are told is compared, tick by tick; "ends": only where each lies when the step is over - and
        where it has taken whatever else is there, the other bot or an armor stand (a tracker tells of what is pushed
        when its turn comes, and its turns are counted from whenever it began). `chance`: what drops in this step is drawn
        (a loot table with a chance in it) - the items on the ground are not compared. `shown`: a step about what a
        block entity is and what a block hatches - what the bots are shown of block entities is compared, the
        stacks on the ground with all they carry, a sound that is named, and the mobs that appeared. `said`: what the bots
        are told in their chat, and the answers of a test instance block, are compared too. `events`: where a block entity
        is that says all it does by level events: when is counted from the first of those. The blocks it changes are told
        with the next loop's changes - in the tick it did it in, or the next, as the bot's mark falls -, so of them a tick more or
        less is none. And mobs come by themselves in such a step, on both sides by chance: what is more than twelve
        blocks from there is not compared (they come twenty-four from a player). `heard`: a step about what is told
        to whoever listens: the game events a bot is told of (the debug subscription `game_events`: an operator who asked is
        told of each that somebody was near enough to hear - which, in which block, in which tick), the vibrations on their way
        (their particle: from where, to which block, in how many ticks), what sculk is heard to do and the darkness a shriek
        brings."""
        if not wanted():
            return
        mark_a, mark_b = len(a.log), len(b.log)
        # What the bots were told of where an entity is between the last step and this - while they walked to
        # another place: no step's, but where the other bot stands is counted from it (`spots`, in the diff).
        between = [[(n, d) for n, d in bot.log[since:mark] if n in ("move_entity_pos", "move_entity_pos_rot", "entity_position_sync", "add_entity")]
                   for bot, since, mark in ((a, ended[0], mark_a), (b, ended[1], mark_b))]
        for bot in (a, b):
            bot.tick = 0
        if action:
            action()
        lock.sync()
        if heard:
            # Each tick with the loop behind it: what a block entity changed is shown in the next, which may be one of a game
            # that stands or the next tick's (Lockstep.tick) - and here the tick is what is asked.
            for ran in range(ticks):
                for bot in (a, b):
                    bot.tick = ran + 1
                lock.run(1)
        elif about is None and not loose:
            # Tick by tick: what is read up to the mark that arms tick n + 1 is tick n's.
            for ran in range(ticks):
                for bot in (a, b):
                    bot.tick = ran
                lock.tick()
            for bot in (a, b):
                bot.tick = ticks
            lock.settle()
        else:
            ran = 0
            while ran < ticks and not (until and until(_blocks(b.log[mark_b:]))):
                now = min(20, ticks - ran)
                lock.run(now)
                ran += now
            if until and not until(_blocks(b.log[mark_b:])):
                print(f"!! {name}: it did not happen within {ticks} ticks")
        ended[0], ended[1] = len(a.log), len(b.log)
        steps.append({"step": name, "about": [list(p) for p in about] if about is not None else None, "loose": loose, "follow": follow, "chance": chance, "shown": shown, "said": said, "events": list(events) if events else None, "heard": heard,
                      "A before": between[0], "B before": between[1],
                      "A": [(n, d, t) for (n, d), t in zip(a.log[mark_a:], a.stamps[mark_a:])],
                      "B": [(n, d, t) for (n, d), t in zip(b.log[mark_b:], b.stamps[mark_b:])]})
        print(f"{name}: A {len(a.log) - mark_a}, B {len(b.log) - mark_b} packets")

    def walk(bot, x: float, z: float):
        for _ in range(1000):    # (two blocks a move: as far as the last place is from the first, when the ones between are left out)
            dx, dz = x - bot.pos[0], z - bot.pos[2]
            if abs(dx) < 1e-9 and abs(dz) < 1e-9:
                return
            bot.move(dx=max(-2.0, min(2.0, dx)), dz=max(-2.0, min(2.0, dz)))
            bot.tick_end()
            lock.mark()     # (one move a loop of the server)
        raise SystemExit(f"{bot.name} is at {bot.pos}, and not where it walks to: {x}, {z}")

    def idle(ticks: int) -> None:
        if wanted():
            lock.step(ticks)

    # A spot of its own for every pair of names, in the chunk the bots spawned in or the next.
    spot = zlib.crc32((name_a + name_b).encode()) % 16
    ox = int(b.pos[0] // 16) * 16 + 1 + spot % 4 * 4
    oz = int(b.pos[2] // 16) * 16 + 1 + spot // 4 * 4
    oy = int(b.pos[1]) - 1      # the block they stand on
    origin = (ox, oy, oz)

    def place(n: int):
        """Both walk to the n-th place - each eight blocks east of the last, B on its corner and A
        three blocks off - and what is built there is counted from that corner. (Of a section that
        is not played only the corner is said.)"""
        if wanted():
            walk(b, ox + 8 * n + 0.5, oz + 0.5)
            walk(a, ox + 8 * n + 3.5, oz - 1.5)
            for bot in (a, b):
                bot.look(0.0, 0.0)      # south: +z
                lock.chunks(bot)        # (a place far off: what is built there is built in chunks that have come)
            idle(4)
        return lambda dx, dy, dz: (ox + 8 * n + dx, oy + dy, oz + dz)

    def hotbar(*items: str) -> None:
        if not wanted():
            return
        for slot, item in enumerate(items):
            b.give(36 + slot, item, 64)
        idle(3)

    NORTH, SOUTH, WEST, EAST = 2, 3, 4, 5       # Direction's ids: the face of a block that is clicked
    side = {NORTH: (0.5, 0.5, 0.0), SOUTH: (0.5, 0.5, 1.0), WEST: (0.0, 0.5, 0.5), EAST: (1.0, 0.5, 0.5)}

    def against(pos: tuple, face: int) -> None:
        b.use(pos, face=face, cursor=side[face])

    # ---- torches: what holds them, and the order they break in
    step("settled", ticks=10)
    section("torches")
    at = place(0)
    hotbar("kStone", "kTorch", "kSoulTorch", "kCopperTorch", "kRedstoneLamp", "kRedstoneBlock", "kAmethystCluster",
           "kLargeAmethystBud", "kTnt")
    step("B builds a pillar of two stones", lambda: (b.select(0), b.use(at(0, 0, 2)), b.use(at(0, 1, 2))))
    step("B puts a torch on top of it", lambda: (b.select(1), b.use(at(0, 2, 2))))
    step("...and on its north, east and west sides",
         lambda: (against(at(0, 2, 2), NORTH), against(at(0, 2, 2), EAST), against(at(0, 2, 2), WEST)))
    step("B puts a torch on a torch", lambda: b.use(at(0, 3, 2)))
    step("B puts a soul torch on the south side, and a copper torch on the east of the lower stone",
         lambda: (b.select(2), against(at(0, 2, 2), SOUTH), b.select(3), against(at(0, 1, 2), EAST)))
    step("B breaks the stone the five are on", lambda: b.dig(at(0, 2, 2)), ticks=12)
    step("B breaks the stone under it", lambda: b.dig(at(0, 1, 2)), ticks=12)
    # Under a block, where a torch cannot hang: by where its player looks.
    step("B builds two more pillars, each with a stone to its south",
         lambda: (b.select(0), b.use(at(-1, 0, 1)), b.use(at(-1, 1, 1)), b.use(at(-1, 0, 2)),
                  b.use(at(1, 0, 1)), b.use(at(1, 1, 1)), b.use(at(1, 0, 2))))
    step("B takes the lower stone out of each", lambda: (b.dig(at(-1, 1, 1)), b.dig(at(1, 1, 1))))
    step("B, looking level, puts a torch under the first",
         lambda: (b.select(1), b.look(0.0, 0.0), b.use(at(-1, 2, 1), face=0, cursor=(0.5, 0.0, 0.5))))
    step("B, looking down, puts a torch under the second",
         lambda: (b.look(0.0, 90.0), b.use(at(1, 2, 1), face=0, cursor=(0.5, 0.0, 0.5)), b.look(0.0, 0.0)))
    step("B takes all of it away", lambda: [b.dig(at(*p)) for p in ((-1, 2, 1), (1, 2, 1), (-1, 1, 2), (1, 1, 2), (1, 1, 1))], ticks=12)

    # ---- a lamp: a neighbour update, and a tick four later
    step("B places a redstone lamp", lambda: (b.select(4), b.use(at(0, 0, 3))))
    step("B places a block of redstone beside it", lambda: (b.select(5), b.use(at(1, 0, 3))))
    step("B places a second lamp on the other side", lambda: (b.select(4), b.use(at(2, 0, 3))))
    step("B breaks the block of redstone", lambda: b.dig(at(1, 1, 3)), ticks=12)
    step("B puts it back, breaks it and puts it back at once",
         lambda: (b.select(5), b.use(at(1, 0, 3)), b.dig(at(1, 1, 3)), b.use(at(1, 0, 3))), ticks=12)
    step("B breaks it, and puts it back two ticks later", lambda: b.dig(at(1, 1, 3)), ticks=2)
    step("...now", lambda: b.use(at(1, 0, 3)), ticks=12)
    step("B takes the lamps and the block away", lambda: [b.dig(at(*p)) for p in ((1, 1, 3), (0, 1, 3), (2, 1, 3))], ticks=12)

    # ---- amethyst: a cluster and a bud go with what they grow on
    step("B places a stone, a cluster on it and a bud on its west side",
         lambda: (b.select(0), b.use(at(-2, 0, 3)), b.select(6), b.use(at(-2, 1, 3)), b.select(7), against(at(-2, 1, 3), WEST)))
    step("B breaks the stone", lambda: b.dig(at(-2, 1, 3)), ticks=12)

    # ---- commands: a block a command destroys breaks like any other, one it sets is placed
    if console:
        def setblock(pos: tuple, what: str) -> None:
            console(f"setblock {pos[0]} {pos[1]} {pos[2]} {what}")

        def fill(lo: tuple, hi: tuple, what: str) -> None:
            console("fill {} {} {} {} {} {} {}".format(*lo, *hi, what))

        def floor(at) -> None:
            """A floor of stone for a fluid to lie on, twelve blocks south of the bots: grass
            under water dies, a random tick."""
            step("the console lays a floor of stone", lambda: fill(at(-8, 0, 4), at(8, 0, 20), "minecraft:stone"), ticks=4)

        step("B builds a stone with a torch on it", lambda: (b.select(0), b.use(at(2, 0, 5)), b.select(1), b.use(at(2, 1, 5))))
        step("the console destroys the stone", lambda: setblock(at(2, 1, 5), "minecraft:air destroy"), ticks=12)
        step("the console sets sand in the air", lambda: setblock(at(4, 3, 5), "minecraft:sand"), ticks=24)
        # A long fall: what its viewers are told on the way (a client moves a falling block by itself).
        step("the console sets sand forty blocks up", lambda: setblock(at(5, 41, 6), "minecraft:sand"), ticks=80)
        step("the console sets a torch in the air", lambda: setblock(at(3, 3, 6), "minecraft:torch"), ticks=10)
        step("the console sets a stone under it", lambda: setblock(at(3, 2, 6), "minecraft:stone"), ticks=10)
        step("...and air in its place", lambda: setblock(at(3, 2, 6), "minecraft:air"), ticks=12)
        # A block that is set by a command tells its neighbours, and is not told itself. (On stone:
        # grass that dies under the lamp would tell it - a random tick, on ours at once.)
        step("the console lays three stones into the ground", ticks=6,
             action=lambda: console("fill {} {} {} {} {} {} minecraft:stone".format(*at(-3, 0, 6), *at(-1, 0, 6))))
        step("the console sets a block of redstone, and a lamp beside it",
             lambda: (setblock(at(-3, 1, 6), "minecraft:redstone_block"), setblock(at(-2, 1, 6), "minecraft:redstone_lamp")), ticks=10)
        step("the console sets a stone on the lamp's other side", lambda: setblock(at(-1, 1, 6), "minecraft:stone"), ticks=10)
        step("the console fills the three with air, destroying", ticks=12,
             action=lambda: console("fill {} {} {} {} {} {} minecraft:air destroy".format(*at(-3, 1, 6), *at(-1, 1, 6))))

    # ---- falling blocks: the tick two after, the fall, the landing
    section("falling")
    at = place(1)
    hotbar("kStone", "kTorch", "kSand", "kGravel", "kWhiteConcretePowder")
    step("B places sand on the ground", lambda: (b.select(2), b.use(at(-1, 0, 2))), ticks=10)
    step("B places a stone and sand on it", lambda: (b.select(0), b.use(at(0, 0, 2)), b.select(2), b.use(at(0, 1, 2))))
    step("B breaks the stone under the sand", lambda: b.dig(at(0, 1, 2)), ticks=24)
    step("B builds a pillar of three", lambda: (b.select(0), b.use(at(1, 0, 3)), b.use(at(1, 1, 3)), b.use(at(1, 2, 3))))
    step("B places concrete powder against its top, on the east", lambda: (b.select(4), against(at(1, 3, 3), EAST)), ticks=30)
    step("B places a torch west of the pillar", lambda: (b.select(1), b.use(at(0, 0, 3))))
    step("B places gravel against the pillar's top, over the torch", lambda: (b.select(3), against(at(1, 3, 3), WEST)), ticks=30)
    step("B places sand on sand, three high, and breaks the lowest",
         lambda: (b.select(2), b.use(at(-1, 1, 2)), b.use(at(-1, 2, 2)), b.dig(at(-1, 1, 2))), ticks=30)

    # ---- random ticks
    section("random")
    if random_ticks and wanted():
        at = place(2)
        hotbar("kStone", "kDirt", "kCopperBlock", "kBuddingAmethyst", "kCrimsonNylium", "kCutCopperStairs", "kCopperChest")
        grass, dirt = mc.BLOCK["kGrassBlock"], mc.BLOCK["kDirt"]
        cluster = range(mc.BLOCK["kAmethystCluster"] - 9, mc.BLOCK["kAmethystCluster"] + 3)   # its twelve states
        random_ticks(True)
        idle(4)
        untouched = [at(x, 0, z) for x in (2, 3, 4) for z in (0, 1, 2)]
        step("nothing happens to grass that has nowhere to go", ticks=20, about=untouched)
        step("B digs a hole in the grass: the dirt under it is taken", lambda: b.dig(at(3, 0, 0)), ticks=400,
             until=lambda blocks: blocks.get(at(3, -1, 0)) == grass, about=[at(3, 0, 0), at(3, -1, 0)])
        step("B puts a stone on grass: it dies", lambda: (b.select(0), b.use(at(3, 0, 1))), ticks=400,
             until=lambda blocks: blocks.get(at(3, 0, 1)) == dirt, about=[at(3, 0, 1), at(3, 1, 1)])
        step("B puts dirt on grass: the grass dies, the dirt grows over", lambda: (b.select(1), b.use(at(3, 0, 2))), ticks=600,
             until=lambda blocks: blocks.get(at(3, 0, 2)) == dirt and blocks.get(at(3, 1, 2)) == grass,
             about=[at(3, 0, 2), at(3, 1, 2)])
        step("B places a block of copper: it weathers, all the way", lambda: (b.select(2), b.use(at(5, 0, 0))), ticks=1200,
             until=lambda blocks: blocks.get(at(5, 1, 0)) == mc.BLOCK["kOxidizedCopper"], about=[at(5, 1, 0)])
        buds = [at(5, 2, 3), at(4, 1, 3), at(6, 1, 3), at(5, 1, 2), at(5, 1, 4)]
        step("B places budding amethyst: a cluster grows on every side", lambda: (b.select(3), b.use(at(5, 0, 3))), ticks=2400,
             until=lambda blocks: all(blocks.get(p) in cluster for p in buds), about=[at(5, 1, 3)] + buds)
        step("B places crimson nylium and a stone on it: netherrack", lambda: (b.select(4), b.use(at(1, 0, 3)), b.select(0), b.use(at(1, 1, 3))),
             ticks=400, until=lambda blocks: blocks.get(at(1, 1, 3)) == mc.BLOCK["kNetherrack"], about=[at(1, 1, 3), at(1, 2, 3)])
        # Copper with a shape weathers into the next block with the same shape: stairs upside down, facing east.
        oxidized = mc.BLOCK["kOxidizedCutCopperStairs"] - 11 + 3 * 20 + 1     # facing east, half top, straight, dry
        step("B places cut copper stairs upside down against a stone: they weather as they are",
             lambda: (b.select(0), b.use(at(0, 0, 2)), b.select(5), b.look(-90.0, 0.0),
                      b.use(at(0, 1, 2), face=EAST, cursor=(1.0, 0.75, 0.5)), b.look(0.0, 0.0)), ticks=2400,
             until=lambda blocks: blocks.get(at(1, 1, 2)) == oxidized, about=[at(1, 1, 2)])
        # A copper chest weathers too - a pair of them as one: whenever a client is told, both halves are the same block.
        aged = {mc.BLOCK[k] - 1: n for n, k in enumerate(("kCopperChest", "kExposedCopperChest", "kWeatheredCopperChest",
                                                          "kOxidizedCopperChest"))}     # first state of each -> its age

        def pair_is(blocks: dict, age: int) -> bool:
            left, right = blocks.get(at(2, 1, 5)), blocks.get(at(3, 1, 5))
            return left is not None and right is not None and aged.get(left - 3) == age and aged.get(right - 5) == age
        step("B places two copper chests side by side: the pair weathers", lambda: (b.select(6), b.use(at(2, 0, 5)), b.use(at(3, 0, 5))),
             ticks=2400, until=lambda blocks: pair_is(blocks, 1), about=[at(2, 1, 5), at(3, 1, 5)])
        step("and then it is quiet", ticks=30, about=untouched + buds + [at(5, 1, 0), at(1, 1, 3), at(1, 1, 2)])
        if console:
            # The time of day. Grass spreads where the light above it is nine or more - the sky's
            # fifteen less what the hour takes: six levels at tick 13014 of the day, seven from
            # 13015 on; seven until 22985 before dawn, six from 22986. The clock stands still
            # for it and is put where each step wants it, a day further on each time.
            console("time pause")
            idle(2)
            step("midnight: B digs a hole in the grass, and the dirt under it stays dirt",
                 lambda: (console("time set midnight"), b.dig(at(2, 0, 4))), ticks=80, about=[at(2, 0, 4), at(2, -1, 4)])
            step("dusk, tick 13015 of the day: still dirt", lambda: console("time set 37015"), ticks=80, about=[at(2, -1, 4)])
            step("dusk, tick 13014 of the day: it is taken", lambda: console("time set 61014"), ticks=400,
                 until=lambda blocks: blocks.get(at(2, -1, 4)) == grass, about=[at(2, -1, 4)])
            step("dawn, tick 22985 of the day: B digs another hole, and the dirt stays dirt",
                 lambda: (console("time set 94985"), b.dig(at(2, 0, 6))), ticks=80, about=[at(2, 0, 6), at(2, -1, 6)])
            step("dawn, tick 22986 of the day: it is taken", lambda: console("time set 118986"), ticks=400,
                 until=lambda blocks: blocks.get(at(2, -1, 6)) == grass, about=[at(2, -1, 6)])
            console("time set 126000")     # (the morning after, for what follows)
            console("time resume")
        random_ticks(False)
        idle(4)

    # ---- stairs and slabs: the half that is clicked, the corner the neighbours make, two halves that are one block
    section("stairs")
    at = place(3)
    hotbar("kStone", "kOakStairs", "kOakSlab", "kStoneSlab")
    DOWN_FACE = 0
    upper = {NORTH: (0.5, 0.75, 0.0), SOUTH: (0.5, 0.75, 1.0), WEST: (0.0, 0.75, 0.5), EAST: (1.0, 0.75, 0.5)}
    lower = {NORTH: (0.5, 0.25, 0.0), SOUTH: (0.5, 0.25, 1.0), WEST: (0.0, 0.25, 0.5), EAST: (1.0, 0.25, 0.5)}
    step("B, looking south, places stairs", lambda: (b.select(1), b.look(0.0, 0.0), b.use(at(0, 0, 3))))
    step("B, looking east, places stairs behind them: an outer corner", lambda: (b.look(-90.0, 0.0), b.use(at(0, 0, 4))))
    step("B breaks the second stairs: straight again", lambda: b.dig(at(0, 1, 4)))
    step("B, looking west, places stairs in front of them: an inner corner", lambda: (b.look(90.0, 0.0), b.use(at(0, 0, 2))))
    step("B, looking south, places stairs west of the first: they run straight on", lambda: (b.look(0.0, 0.0), b.use(at(-1, 0, 3))))
    step("B breaks those: the corner again", lambda: b.dig(at(-1, 1, 3)))
    step("B breaks the first and, looking north, places stairs north of the ones that face west: into the corner",
         lambda: (b.dig(at(0, 1, 3)), b.look(180.0, 0.0), b.use(at(0, 0, 1)), b.look(0.0, 0.0)))
    step("B builds a stone and places stairs against the upper half of its east side, the lower half of its west",
         lambda: (b.select(0), b.use(at(2, 0, 4)), b.select(1), b.use(at(2, 1, 4), face=EAST, cursor=upper[EAST]),
                  b.use(at(2, 1, 4), face=WEST, cursor=lower[WEST])))
    step("B, looking east, places stairs south of the upside-down ones: halves do not turn each other",
         lambda: (b.look(-90.0, 0.0), b.use(at(3, 1, 4), face=SOUTH, cursor=lower[SOUTH]), b.look(0.0, 0.0)))
    # Slabs.
    step("B places a slab on the ground", lambda: (b.select(2), b.use(at(-2, 0, 2))))
    step("...and the same slab on it: one block", lambda: b.use(at(-2, 1, 2), cursor=(0.5, 0.5, 0.5)))
    step("...and another: it lies on the double slab", lambda: b.use(at(-2, 1, 2)))
    step("B builds a stone and places a slab against the upper half of its north side",
         lambda: (b.select(0), b.use(at(-2, 0, 5)), b.select(2), b.use(at(-2, 1, 5), face=NORTH, cursor=upper[NORTH])))
    step("...and against the lower half of the same side: the top slab is filled",
         lambda: b.use(at(-2, 1, 5), face=NORTH, cursor=lower[NORTH]))
    step("B places a slab against the upper half of the stone's west side, and clicks that slab's side, high: another beside it",
         lambda: (b.use(at(-2, 1, 5), face=WEST, cursor=upper[WEST]), b.use(at(-3, 1, 5), face=NORTH, cursor=upper[NORTH])))
    step("...and low: the slab itself is filled", lambda: b.use(at(-3, 1, 5), face=NORTH, cursor=lower[NORTH]))
    step("B clicks the top slab that is left from below: filled",
         lambda: b.use(at(-3, 1, 4), face=DOWN_FACE, cursor=(0.5, 0.5, 0.5)))
    step("B places a slab on the ground and a stone slab on it: two blocks",
         lambda: (b.use(at(-1, 0, 1)), b.select(3), b.use(at(-1, 1, 1), cursor=(0.5, 0.5, 0.5))))
    if console:
        step("the console destroys a double slab, and half a one: two of it, and one",
             lambda: (setblock(at(-2, 1, 2), "minecraft:air destroy"), setblock(at(-1, 1, 1), "minecraft:air destroy")), ticks=12)
        step("the console sets stairs beside stairs, a slab that is double, and stairs in a corner",
             lambda: (setblock(at(1, 1, 1), "minecraft:oak_stairs[facing=east]"), setblock(at(3, 1, 2), "minecraft:oak_slab[type=double]"),
                      setblock(at(2, 1, 1), "minecraft:oak_stairs[facing=south]")), ticks=10)

    # ---- fences, panes and walls: what they reach for; lanterns, chains, rods, glazed terracotta, mushroom blocks
    section("fences")
    at = place(4)
    hotbar("kStone", "kOakFence", "kNetherBrickFence", "kGlassPane", "kCobblestoneWall", "kTorch", "kIronBars", "kLantern", "kIronChain")
    step("B places a stone and a fence beside it", lambda: (b.select(0), b.use(at(0, 0, 3)), b.select(1), b.use(at(1, 0, 3))))
    step("...a second fence", lambda: b.use(at(2, 0, 3)))
    step("...and a nether brick fence beside the two of wood", lambda: (b.select(2), b.use(at(3, 0, 3))))
    step("B places a pane south of the stone, a second beside it, and iron bars beside that",
         lambda: (b.select(3), b.use(at(0, 0, 4)), b.use(at(1, 0, 4)), b.select(6), b.use(at(2, 0, 4))))
    step("B places a wall north of the stone", lambda: (b.select(4), b.use(at(0, 0, 2))))
    step("...a second, west of it", lambda: b.use(at(-1, 0, 2)))
    step("...a third: the one in the middle has no post", lambda: b.use(at(-2, 0, 2)))
    step("B places a stone on the middle wall: tall", lambda: (b.select(0), b.use(at(-1, 1, 2))))
    step("B breaks it: low", lambda: b.dig(at(-1, 2, 2)))
    step("B places a torch on the middle wall: a post", lambda: (b.select(5), b.use(at(-1, 1, 2))))
    step("B breaks it: none", lambda: b.dig(at(-1, 2, 2)))
    step("B places a wall on the middle wall: a post under a post", lambda: (b.select(4), b.use(at(-1, 1, 2))))
    step("B places a pane south of the third wall: a corner", lambda: (b.select(3), b.use(at(-2, 0, 3))))
    step("B breaks the stone: everything lets go of it", lambda: b.dig(at(0, 1, 3)), ticks=12)
    step("B clicks the fence's north side with a stone: it is placed there", ticks=10,
         action=lambda: (b.select(0), b.use(at(1, 1, 3), face=NORTH, cursor=(0.5, 0.5, 0.375))))
    # Lanterns: under a block they hang, on one they stand; neither, and they are not placed.
    step("B builds a stone in the air", lambda: (b.use(at(2, 0, 1)), b.use(at(2, 1, 1)), b.dig(at(2, 1, 1))))
    step("B hangs a lantern under it", lambda: (b.select(7), b.use(at(2, 2, 1), face=DOWN_FACE, cursor=(0.5, 0.0, 0.5))))
    step("B stands a lantern on the ground", lambda: b.use(at(3, 0, 1)))
    step("B clicks the side of the stone in the air with a lantern: nothing holds one there",
         lambda: b.use(at(2, 2, 1), face=EAST, cursor=(1.0, 0.5, 0.5)))
    step("B breaks the stone the lantern hangs from", lambda: b.dig(at(2, 2, 1)), ticks=12)
    step("B places a chain on the ground, one against its west side and one against its north",
         lambda: (b.select(8), b.use(at(-2, 0, 5)), against(at(-2, 1, 5), WEST), against(at(-2, 1, 5), NORTH)))
    hotbar("kStone", "kEndRod", "kWhiteGlazedTerracotta", "kBrownMushroomBlock", "kWaxedCopperGrate")
    step("B places an end rod on the ground, one on that, and one against the side of the lower",
         lambda: (b.select(1), b.use(at(1, 0, 5)), b.use(at(1, 1, 5)), against(at(1, 1, 5), EAST)))
    step("B places glazed terracotta looking south, and looking east",
         lambda: (b.select(2), b.look(0.0, 0.0), b.use(at(3, 0, 4)), b.look(-90.0, 0.0), b.use(at(3, 0, 5)), b.look(0.0, 0.0)))
    step("B places two mushroom blocks side by side, and a copper grate", ticks=10,
         action=lambda: (b.select(3), b.use(at(-1, 0, 4)), b.use(at(-1, 0, 5)), b.select(4), b.use(at(0, 0, 5))))
    step("B breaks one of the mushroom blocks", lambda: b.dig(at(-1, 1, 5)), ticks=12)
    if console:
        # What a command sets takes the shape its neighbours give it; what a command fills does too.
        step("the console sets two stones, a fence between them and a wall north of the fence",
             lambda: (setblock(at(-3, 1, -2), "minecraft:stone"), setblock(at(-1, 1, -2), "minecraft:stone"),
                      setblock(at(-2, 1, -2), "minecraft:oak_fence"), setblock(at(-2, 1, -3), "minecraft:cobblestone_wall")), ticks=10)
        step("the console fills a row of walls north of that wall", ticks=10,
             action=lambda: console("fill {} {} {} {} {} {} minecraft:cobblestone_wall".format(*at(-3, 1, -4), *at(-1, 1, -4))))
        step("the console sets a pane with arms nobody holds, and one strictly",
             lambda: (setblock(at(-2, 1, -5), "minecraft:glass_pane[east=true,west=true]"),
                      setblock(at(0, 1, -4), "minecraft:glass_pane[north=true] strict")), ticks=10)
        step("the console fills the row with air, destroying", ticks=12,
             action=lambda: console("fill {} {} {} {} {} {} minecraft:air destroy".format(*at(-3, 1, -4), *at(-1, 1, -4))))

    # ---- plants: what they stand on, how many lie in one block, what gives way to a block and what breaks
    section("plants")
    at = place(5)
    hotbar("kStone", "kPoppy", "kPinkPetals", "kLeafLitter", "kShortGrass", "kDeadBush", "kSand", "kCactusFlower", "kAzalea")

    def sneak(on: bool) -> None:
        b.c.send("player_input", bytes([0x20 if on else 0]))   # the shift bit of player_input

    step("B places a poppy on the grass, and tries one on a stone",
         lambda: (b.select(1), b.use(at(0, 0, 2)), b.select(0), b.use(at(1, 0, 2)), b.select(1), b.use(at(1, 1, 2))))
    step("B tries a dead bush on the stone, and places one on sand",
         lambda: (b.select(5), b.use(at(1, 1, 2)), b.select(6), b.use(at(2, 0, 2)), b.select(5), b.use(at(2, 1, 2))))
    step("B tries an azalea on the stone, and places a cactus flower there", lambda: (b.select(8), b.use(at(1, 1, 2)), b.select(7), b.use(at(1, 1, 2))))
    step("B places an azalea on the grass", lambda: (b.select(8), b.use(at(2, 0, 4))))
    step("B places leaf litter on a stone", lambda: (b.select(0), b.use(at(3, 0, 2)), b.select(3), b.use(at(3, 1, 2))))
    step("...a second onto it", lambda: b.use(at(3, 2, 2)))
    step("...a third and a fourth", lambda: (b.use(at(3, 2, 2)), b.use(at(3, 2, 2))))
    step("...and a fifth, which has nowhere to go", lambda: b.use(at(3, 2, 2)))
    step("B places petals on the grass", lambda: (b.select(2), b.use(at(-1, 0, 2))))
    step("...two more, by the ground under them", lambda: (b.use(at(-1, 0, 2)), b.use(at(-1, 0, 2))))
    step("B, sneaking, clicks the ground under them with petals", lambda: (sneak(True), b.use(at(-1, 0, 2)), sneak(False)))
    step("...and not sneaking: the fourth", lambda: b.use(at(-1, 0, 2)))
    step("B, looking west, places petals and leaf litter", lambda: (b.look(90.0, 0.0), b.use(at(-1, 0, 3)), b.select(3), b.use(at(-1, 0, 4)),
                                                                     b.look(0.0, 0.0)))
    step("B places short grass, and tries short grass on it", lambda: (b.select(4), b.use(at(-2, 0, 2)), b.use(at(-2, 1, 2))))
    step("B sets a stone into the short grass, into the leaf litter, and against the poppy",
         lambda: (b.select(0), b.use(at(-2, 1, 2)), b.use(at(3, 2, 2)), against(at(0, 1, 2), NORTH)))
    step("B clicks the petals with a stone: it is set over them", lambda: b.use(at(-1, 1, 3)))
    step("B digs the ground from under the poppy", lambda: b.dig(at(0, 0, 2)), ticks=12)
    step("B digs the ground from under the four petals", lambda: b.dig(at(-1, 0, 2)), ticks=12)
    step("B breaks the stone under the cactus flower", lambda: b.dig(at(1, 1, 2)), ticks=12)
    step("B places a stone, litter on it, and breaks the stone", lambda: (b.select(0), b.use(at(4, 0, 4)), b.select(3), b.use(at(4, 1, 4)),
                                                                          b.use(at(4, 2, 4)), b.dig(at(4, 1, 4))), ticks=12)
    if console:
        step("the console sets a poppy in the air, and one on the grass",
             lambda: (setblock(at(5, 3, 2), "minecraft:poppy"), setblock(at(5, 1, 2), "minecraft:poppy")), ticks=10)
        step("the console sets full petals facing east, and destroys them",
             lambda: (setblock(at(5, 1, 3), "minecraft:wildflowers[facing=east,flower_amount=4]"),
                      setblock(at(5, 1, 3), "minecraft:air destroy")), ticks=12)
        step("the console sets a barrel, open, and a smoker, lit", ticks=10,
             action=lambda: (setblock(at(5, 1, 5), "minecraft:barrel[facing=up,open=true]"), setblock(at(4, 1, 5), "minecraft:smoker[lit=true]")))
    hotbar("kBarrel", "kSmoker", "kBlastFurnace")
    step("B places a barrel looking south, looking up, and looking down", ticks=10,
         action=lambda: (b.select(0), b.use(at(-2, 0, 5)), b.look(0.0, -90.0), b.use(at(-1, 0, 5)),
                         b.look(0.0, 90.0), b.use(at(0, 0, 5)), b.look(0.0, 0.0)))
    step("B, looking east, places a smoker and a blast furnace", ticks=10,
         action=lambda: (b.look(-90.0, 0.0), b.select(1), b.use(at(1, 0, 5)), b.select(2), b.use(at(2, 0, 5)), b.look(0.0, 0.0)))

    # ---- water: a fluid's ticks. Every step is the console's - twelve blocks south of where the
    # bots stand, out of the water's reach - on a floor of stone (grass under water dies, a random
    # tick). What is compared is which cells change in which tick, and into what: a fluid is five
    # ticks a step, and every step is a `block_update` or a section's worth of them.
    section("water")
    if console and wanted():
        at = place(8)
        floor(at)
        step("the console sets water on it: a block every five ticks, seven blocks far",
             lambda: setblock(at(0, 1, 12), "minecraft:water"), ticks=42)
        step("...and there it lies", ticks=10)
        step("the console takes the source away: the water sinks and dries up", lambda: setblock(at(0, 1, 12), "minecraft:air"), ticks=100)
        step("...and is gone", ticks=10)
        # Two sources and the cell between them, in a trench that keeps them in.
        at = place(10)
        floor(at)
        step("the console digs a trench of three and sets water at its ends: the middle becomes a source", ticks=12,
             action=lambda: (fill(at(-1, 0, 12), at(1, 0, 12), "minecraft:air"), setblock(at(-1, 0, 12), "minecraft:water"),
                             setblock(at(1, 0, 12), "minecraft:water")))
        step("the console takes one end away: it fills again, with water that flows", lambda: setblock(at(-1, 0, 12), "minecraft:air"),
             ticks=12)
        step("...and the other end", lambda: setblock(at(1, 0, 12), "minecraft:air"), ticks=12)
        # A way down within reach: there, and nowhere else.
        at = place(12)
        floor(at)
        step("the console digs a hole and sets water three blocks from it: it goes there, and falls in", ticks=30,
             action=lambda: (setblock(at(3, 0, 12), "minecraft:air"), setblock(at(0, 1, 12), "minecraft:water")))
        step("the console fills the hole in: the water spreads from where it stands", lambda: setblock(at(3, 0, 12), "minecraft:stone"),
             ticks=22)
        step("the console sets a stone where the source is: what flowed dries up", lambda: setblock(at(0, 1, 12), "minecraft:stone"),
             ticks=90)
        # What gives way to water is washed away and drops; what holds its ground stays dry.
        at = place(14)
        floor(at)
        step("the console sets a torch, an end rod, petals, a slab and a fence", ticks=6,
             action=lambda: (setblock(at(1, 1, 12), "minecraft:torch"), setblock(at(-1, 1, 12), "minecraft:end_rod"),
                             setblock(at(0, 1, 11), "minecraft:pink_petals[flower_amount=3]"), setblock(at(0, 1, 13), "minecraft:oak_slab"),
                             setblock(at(1, 1, 11), "minecraft:oak_fence")))
        step("...and water between them", lambda: setblock(at(0, 1, 12), "minecraft:water"), ticks=22)
        step("the console sets a stone where the source is", lambda: setblock(at(0, 1, 12), "minecraft:stone"), ticks=80)
        # From above: a falling column, a block every five ticks, and a pool round where it lands.
        at = place(16)
        floor(at)
        step("the console sets water five blocks up: it falls, and spreads where it lands", lambda: setblock(at(0, 6, 12), "minecraft:water"),
             ticks=50)
        step("the console takes it away: the column goes from the top", lambda: setblock(at(0, 6, 12), "minecraft:air"), ticks=120)
        step("and then it is quiet", ticks=10)
        # Blue ice beside it (26.4): brittle ice, whichever came first, still or flowing; above, below and in a slab it is water.
        # (A few ticks each: what brittle ice does by itself is `cracking`'s.)
        at = place(113)
        floor(at)
        step("the console sets blue ice, and water on each of its four sides", ticks=3,
             action=lambda: (setblock(at(0, 1, 4), "minecraft:blue_ice"), setblock(at(1, 1, 4), "minecraft:water"), setblock(at(-1, 1, 4), "minecraft:water"),
                             setblock(at(0, 1, 5), "minecraft:water"), setblock(at(0, 1, 3), "minecraft:water")))
        step("the console sets water in the ground, and blue ice beside it", ticks=3,
             action=lambda: (setblock(at(0, 0, 8), "minecraft:water"), setblock(at(1, 0, 8), "minecraft:blue_ice")))
        step("the console sets water in the ground under blue ice and over it, beside packed ice, and a wet slab beside blue ice", ticks=3,
             action=lambda: (setblock(at(-4, 0, 8), "minecraft:water"), setblock(at(-4, 1, 8), "minecraft:blue_ice"), setblock(at(4, 0, 8), "minecraft:packed_ice"),
                             setblock(at(5, 0, 8), "minecraft:water"), setblock(at(-4, 0, 12), "minecraft:blue_ice"),
                             setblock(at(-3, 0, 12), "minecraft:oak_slab[waterlogged=true]")))
        step("the console sets water three blocks from blue ice, between walls: it comes to it and is ice", ticks=22,
             action=lambda: (fill(at(-1, 1, 15), at(5, 1, 15), "minecraft:stone"), fill(at(-1, 1, 17), at(5, 1, 17), "minecraft:stone"),
                             setblock(at(-1, 1, 16), "minecraft:stone"), setblock(at(3, 1, 15), "minecraft:blue_ice"), setblock(at(0, 1, 16), "minecraft:water")))
        # What lies on a source does not lie on what flows, though both are water.
        at = place(115)
        floor(at)
        step("the console sets lily pads and frogspawn on a source and on water that flows, and a stone beside each", ticks=1,
             action=lambda: [setblock(at(x, y, z), block) for x, level in ((-4, 0), (0, 3), (4, 8)) for z, lies in ((6, "lily_pad"), (12, "frogspawn"))
                             for y, block in ((0, f"minecraft:water[level={level}]"), (1, f"minecraft:{lies}"))]
             + [setblock(at(x + 1, 1, z), "minecraft:stone") for x in (-4, 0, 4) for z in (6, 12)])

    # ---- lava: thirty ticks a step, two levels a block - and what it becomes where it meets water
    section("lava")
    if console and wanted():
        at = place(18)
        floor(at)
        step("the console sets lava on it: a block every thirty ticks, three blocks far", lambda: setblock(at(0, 1, 12), "minecraft:lava"),
             ticks=100)
        step("...and there it lies", ticks=35)
        # Lava that rises in its cell: LavaFluid.getSpreadDelay would have it wait four times as
        # long, three times in four - and the wait counts for nothing, because the block that
        # is set asks for its own tick first. What rose sinks thirty ticks on, not a hundred and twenty.
        step("the console sets a second source at the edge of it: the lava there rises", lambda: setblock(at(4, 1, 12), "minecraft:lava"),
             ticks=32)
        step("...and takes it away again: what rose sinks thirty ticks after it rose", lambda: setblock(at(4, 1, 12), "minecraft:air"),
             ticks=130)
        step("the console takes the source away: the lava sinks and dries up", lambda: setblock(at(0, 1, 12), "minecraft:air"), ticks=160)
        step("...and is gone", ticks=35)
        at = place(20)
        floor(at)
        step("the console sets lava, and water beside it: obsidian", ticks=3,
             action=lambda: (setblock(at(-6, 1, 8), "minecraft:lava"), setblock(at(-5, 1, 8), "minecraft:water")))
        step("...takes the water away, sets lava again, and water on it: obsidian", ticks=3,
             action=lambda: (setblock(at(-5, 1, 8), "minecraft:air"), setblock(at(-6, 1, 10), "minecraft:lava"),
                             setblock(at(-6, 2, 10), "minecraft:water")))
        step("...and takes that water away", lambda: setblock(at(-6, 2, 10), "minecraft:air"), ticks=3)
        step("the console sets lava, a torch two blocks from it, and digs a pit, fills it with water and sets lava over it", ticks=32,
             action=lambda: (setblock(at(0, 1, 12), "minecraft:lava"), setblock(at(0, 1, 14), "minecraft:torch"),
                             setblock(at(6, 0, 16), "minecraft:water"), setblock(at(6, 1, 16), "minecraft:lava")))
        step("the console sets water beside the lava that has flowed: cobblestone", lambda: setblock(at(2, 1, 12), "minecraft:water"), ticks=3)
        step("...and takes it away; thirty ticks on the lava has reached the torch", lambda: setblock(at(2, 1, 12), "minecraft:air"), ticks=32)
        step("the console sets soul soil, blue ice beside it, and lava on the soil: basalt", ticks=3,
             action=lambda: (setblock(at(-6, 0, 16), "minecraft:soul_soil"), setblock(at(-5, 1, 16), "minecraft:blue_ice"),
                             setblock(at(-6, 1, 16), "minecraft:lava")))
        step("the console clears the place", lambda: fill(at(-8, 1, 4), at(8, 2, 20), "minecraft:air"), ticks=6)
        step("and then it is quiet", ticks=35)

    # ---- the water in a block that holds it: ticked when the block's shape is asked, out through
    # what the block's shape leaves open, and into a dry block where a source would form
    section("waterlogged")
    if console and wanted():
        at = place(22)
        floor(at)
        step("the console sets a wet slab: its water leaves it to the sides", lambda: setblock(at(0, 1, 12), "minecraft:oak_slab[waterlogged=true]"),
             ticks=22)
        step("the console sets a stone where the slab is: what flowed dries up", lambda: setblock(at(0, 1, 12), "minecraft:stone"), ticks=70)
        step("the console sets a wet top slab a block up: its water falls out of it", ticks=17,
             action=lambda: setblock(at(-5, 2, 8), "minecraft:oak_slab[type=top,waterlogged=true]"))
        step("...and a stone in its place", lambda: setblock(at(-5, 2, 8), "minecraft:stone"), ticks=60)
        step("the console sets stairs, and a source of water to either side: the stairs are waterlogged", ticks=7,
             action=lambda: (setblock(at(5, 1, 16), "minecraft:oak_stairs"), setblock(at(4, 1, 16), "minecraft:water"),
                             setblock(at(6, 1, 16), "minecraft:water")))
        step("the console clears the place", lambda: fill(at(-8, 1, 4), at(8, 2, 20), "minecraft:air"), ticks=8)
        step("the console sets a wet lantern and takes the floor from under it: the lantern goes, its water falls into the hole", ticks=17,
             action=lambda: (setblock(at(0, 1, 12), "minecraft:lantern[waterlogged=true]"), setblock(at(0, 0, 12), "minecraft:air")))
        step("the console fills two wet fences side by side: each leaks where the other is not", ticks=12,
             action=lambda: fill(at(-5, 1, 16), at(-4, 1, 16), "minecraft:oak_fence[waterlogged=true]"))
        step("the console clears the place again, and fills the hole", ticks=8,
             action=lambda: (fill(at(-8, 1, 4), at(8, 2, 20), "minecraft:air"), setblock(at(0, 0, 12), "minecraft:stone")))
        step("and then it is quiet", ticks=10)

    # ---- the sponge: what it takes when it is placed, and when water comes to it
    section("sponge")
    if console and wanted():
        at = place(24)
        floor(at)
        step("the console sets water and lets it spread", lambda: setblock(at(0, 1, 12), "minecraft:water"), ticks=37)
        step("the console sets a sponge two blocks from the source: sixty-four cells of water gone, and what is left drains",
             lambda: setblock(at(2, 1, 12), "minecraft:sponge"), ticks=90)
        step("the console sets a dry sponge and water beside it: the water is gone, the sponge wet", ticks=6,
             action=lambda: (setblock(at(-6, 1, 6), "minecraft:sponge"), setblock(at(-5, 1, 6), "minecraft:water")))
        step("the console sets a wet slab and a sponge beside it: the slab is dry", ticks=8,
             action=lambda: (setblock(at(6, 1, 6), "minecraft:oak_slab[waterlogged=true]"), setblock(at(5, 1, 6), "minecraft:sponge")))
        step("the console sets water on a wet sponge: it stays, and flows", lambda: setblock(at(-6, 2, 6), "minecraft:water"), ticks=12)
        step("the console clears the place", lambda: fill(at(-8, 1, 4), at(8, 2, 20), "minecraft:air"), ticks=8)
        step("and then it is quiet", ticks=10)

    # ---- afloat: items in water and lava, and every move of them that their viewers are told.
    # None of them lies on the ground while it is watched: an item that does moves every fourth
    # tick, and which is its entity id's to say - not the same number on two servers.
    section("afloat")
    if console and wanted():
        at = place(26)
        floor(at)

        def summon(pos: tuple, up: float, stack: str = "minecraft:stone", more: str = "") -> None:
            console(f"summon minecraft:item {pos[0] + 0.5} {pos[1] + up} {pos[2] + 0.5} "
                    f'{{Item:{{id:"{stack}",count:1}},PickupDelay:32767s{more}}}')

        step("the console builds a pool, a channel with water run out in it, and a pit of lava", ticks=40, action=lambda: (
            fill(at(-7, 1, 6), at(-3, 2, 10), "minecraft:stone"), fill(at(-6, 1, 7), at(-4, 2, 9), "minecraft:water"),
            fill(at(-1, 1, 6), at(5, 1, 8), "minecraft:stone"),
            [setblock(at(i, 1, 7), f"minecraft:water[level={i}]") for i in range(5)],
            fill(at(-7, 1, 13), at(-3, 2, 17), "minecraft:stone"), fill(at(-6, 1, 14), at(-4, 2, 16), "minecraft:lava")))
        step("an item on the bottom of the pool: it floats up", lambda: summon(at(-5, 1, 8), 0.0), ticks=50, follow=True)
        step("an item in the channel: the water carries it", lambda: summon(at(0, 1, 7), 0.3), ticks=28, follow=True)
        step("an item falls into the pool: a splash", lambda: summon(at(-5, 1, 8), 4.0), ticks=13, follow=True)
        step("a burning item falls into the pool: its fire is out, with a hiss", ticks=13, follow=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), summon(at(-5, 1, 8), 4.0, more=",Fire:200s")))
        step("concrete powder forty blocks over the pool: where its fall meets the water it is concrete", ticks=60,
             action=lambda: setblock(at(-5, 42, 8), "minecraft:white_concrete_powder"))
        step("an item over the lava: it falls in and burns", lambda: summon(at(-5, 1, 15), 2.5), ticks=12, follow=True)
        step("an ingot of netherite in the lava: it sinks, and floats up", ticks=60, follow=True,
             action=lambda: summon(at(-5, 1, 15), 1.2, "minecraft:netherite_ingot"))
        step("the console clears the place", ticks=8,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-8, 1, 4), at(8, 2, 20), "minecraft:air")))
        step("and then it is quiet", ticks=10)

    # ---- TNT, last, for what it leaves: a signal reaches the six blocks around it in an order
    # ---- what opens: gates, trapdoors, doors - how each is placed, a click, a signal, what a door's halves do together
    section("doors")
    at = place(28)
    hotbar("kStone", "kOakFenceGate", "kCobblestoneWall", "kRedstoneBlock", "kOakTrapdoor", "kIronTrapdoor", "kOakDoor", "kIronDoor")
    step("B places a gate", lambda: (b.select(1), b.use(at(0, 0, 2))))
    step("B opens it", lambda: b.use(at(0, 1, 2)))
    step("B shuts it, turns north and opens it", lambda: (b.use(at(0, 1, 2)), b.look(180.0, 0.0), b.use(at(0, 1, 2)), b.look(0.0, 0.0)))
    step("B shuts it and sets a wall beside it", lambda: (b.use(at(0, 1, 2)), b.select(2), b.use(at(1, 0, 2))))
    step("B sets a block of redstone on its other side", lambda: (b.select(3), b.use(at(-1, 0, 2))))
    step("B clicks the gate that a signal holds open, twice", lambda: (b.use(at(0, 1, 2)), b.use(at(0, 1, 2))))
    step("B breaks the block of redstone", lambda: b.dig(at(-1, 1, 2)), ticks=12)
    step("B, looking west, places a gate beside a block of redstone",
         lambda: (b.use(at(-2, 0, 2)), b.look(90.0, 0.0), b.select(1), b.use(at(-3, 0, 2)), b.look(0.0, 0.0)))
    step("B breaks the wall", lambda: b.dig(at(1, 1, 2)), ticks=12)
    # Trapdoors: on the floor, on the two halves of a side, under a block.
    step("B places a stone, a trapdoor on the floor, and one on each half of the stone's sides",
         lambda: (b.select(0), b.use(at(0, 0, 4)), b.select(4), b.use(at(2, 0, 4)),
                  b.use(at(0, 1, 4), face=WEST, cursor=upper[WEST]), b.use(at(0, 1, 4), face=EAST, cursor=lower[EAST])))
    step("B, looking east, places one on the stone and one under a stone",
         lambda: (b.look(-90.0, 0.0), b.use(at(0, 1, 4)), b.select(0), b.use(at(0, 1, 4), face=NORTH, cursor=upper[NORTH]),
                  b.use(at(0, 1, 3)), b.dig(at(0, 1, 3)), b.select(4), b.use(at(0, 2, 3), face=0, cursor=(0.5, 0.0, 0.5)), b.look(0.0, 0.0)))
    step("B opens the trapdoor on the floor", lambda: b.use(at(2, 1, 4)))
    step("B shuts it, and opens the one on the upper half", lambda: (b.use(at(2, 1, 4)), b.use(at(-1, 1, 4), face=WEST, cursor=side[WEST])))
    step("B places an iron trapdoor and clicks it with another", lambda: (b.select(5), b.use(at(-3, 0, 4)), b.use(at(-3, 1, 4))))
    step("B clicks it with an empty hand", lambda: (b.select(8), b.use(at(-3, 1, 4))))
    step("B sets a block of redstone beside it", lambda: (b.select(3), b.use(at(-4, 0, 4))))
    step("B breaks the block of redstone", lambda: b.dig(at(-4, 1, 4)), ticks=12)
    step("B sets a block of redstone beside the open wooden one, and breaks it", lambda: (b.use(at(-2, 0, 4)), b.dig(at(-2, 1, 4))), ticks=12)
    # Doors: the hinge by the click, by the door beside it, by the wall beside it.
    at = place(30)
    step("B places a door, clicking the west half of the ground", lambda: (b.select(6), b.use(at(0, 0, 3), cursor=(0.25, 1.0, 0.5))))
    step("...one beside it, clicking the west half too", lambda: b.use(at(1, 0, 3), cursor=(0.25, 1.0, 0.5)))
    step("...one by the east half, apart", lambda: b.use(at(-2, 0, 3), cursor=(0.75, 1.0, 0.5)))
    step("B builds a wall of two stones and places a door at its west side, clicking the west half",
         lambda: (b.select(0), b.use(at(4, 0, 3)), b.use(at(4, 1, 3)), b.select(6), b.use(at(3, 0, 3), cursor=(0.25, 1.0, 0.5))))
    step("B, looking east, places a door", lambda: (b.look(-90.0, 0.0), b.use(at(-4, 0, 3), cursor=(0.5, 1.0, 0.25)), b.look(0.0, 0.0)))
    step("B opens the first door by its upper half", lambda: b.use(at(0, 2, 3), face=NORTH, cursor=side[NORTH]))
    step("B shuts it by its lower half", lambda: b.use(at(0, 1, 3), face=NORTH, cursor=side[NORTH]))
    step("B sets a stone and a block of redstone on it, beside the upper half of the door that stands apart",
         lambda: (b.select(0), b.use(at(-3, 0, 3)), b.select(3), b.use(at(-3, 1, 3))))
    step("B clicks the door a signal holds open", lambda: b.use(at(-2, 1, 3), face=NORTH, cursor=side[NORTH]))
    step("B breaks the block of redstone", lambda: b.dig(at(-3, 2, 3)), ticks=12)
    step("B tries a door under a stone",
         lambda: (b.select(0), b.use(at(4, 2, 3), face=NORTH, cursor=side[NORTH]), b.select(6), b.use(at(4, 0, 2))))
    step("B places an iron door and clicks it with an empty hand", lambda: (b.select(7), b.use(at(2, 0, 1)), b.select(8), b.use(at(2, 1, 1))))
    step("B digs the ground from under the first door", lambda: b.dig(at(0, 0, 3)), ticks=12)
    step("B breaks the upper half of the second", lambda: b.dig(at(1, 2, 3)), ticks=12)
    step("B breaks the lower half of the one by the wall", lambda: b.dig(at(3, 1, 3)), ticks=12)
    step("B sets a stone into the upper half of the one that stands apart", lambda: (b.dig(at(-2, 2, 3)), b.select(0), b.use(at(-3, 1, 3))), ticks=12)
    # Copper: wax and the axe reach both halves by one of them (a sneaking player's: the door takes the click of any other).
    # Oxidized, which is as far as copper goes: the other server's random ticks never stop.
    at = place(32)
    hotbar("kOxidizedCopperDoor", "kHoneycomb", "kStone", "kOxidizedCopperTrapdoor", "kCopperDoor")
    if wanted():
        b.give(36 + 2, "kIronAxe", 1)
        idle(3)
    step("B places an oxidized copper door and a trapdoor of it", lambda: (b.select(0), b.use(at(0, 0, 3)), b.select(3), b.use(at(2, 0, 3))))
    step("B clicks the door with a honeycomb", lambda: (b.select(1), b.use(at(0, 1, 3), face=NORTH, cursor=side[NORTH])))
    step("B, sneaking, waxes the lower half", lambda: (sneak(True), b.use(at(0, 1, 3), face=NORTH, cursor=side[NORTH]), sneak(False)))
    step("B, sneaking, takes the wax off by the upper half",
         lambda: (b.select(2), sneak(True), b.use(at(0, 2, 3), face=NORTH, cursor=side[NORTH]), sneak(False)))
    step("B, sneaking, waxes the trapdoor and takes the wax off",
         lambda: (sneak(True), b.select(1), b.use(at(2, 1, 3)), b.select(2), b.use(at(2, 1, 3)), sneak(False)))
    if console:
        step("the console sets the lower half of a door alone, and one in the air", ticks=6,
             action=lambda: (setblock(at(6, 1, 10), "minecraft:oak_door"), setblock(at(8, 3, 10), "minecraft:oak_door")))
        step("the console sets a stone beside each", ticks=6,
             action=lambda: (setblock(at(6, 1, 11), "minecraft:stone"), setblock(at(8, 3, 11), "minecraft:stone")))
        step("the console sets a stone under the one in the air, and takes it away", ticks=8,
             action=lambda: (setblock(at(8, 2, 10), "minecraft:stone"), setblock(at(8, 2, 10), "minecraft:air")))
        step("the console sets an upper half on the lower one: of another door, open", ticks=6,
             action=lambda: setblock(at(6, 2, 10), "minecraft:spruce_door[half=upper,open=true]"))
        # A burst of wind (what was wind charged dies) opens what a hand opens - not what is of iron, not what a
        # signal holds. Of cherry but for one gate: the sounds come in the order the burst takes its blocks in, which is drawn.
        # (The door of two kinds is taken away first: 7.8 blocks off, where one burst in many reaches - a ray is 5 * 1.3 / 0.225 * 0.3 = 8.7 long at the most.)
        def wind() -> None:
            setblock(at(6, 2, 10), "minecraft:air")
            setblock(at(6, 1, 10), "minecraft:air")
            setblock(at(1, 1, 16), "minecraft:oak_fence_gate")
            setblock(at(-1, 1, 16), "minecraft:cherry_trapdoor")
            for y, half in ((1, "lower"), (2, "upper")):
                setblock(at(0, y, 17), f"minecraft:cherry_door[half={half}]")
                setblock(at(0, y, 15), f"minecraft:iron_door[half={half}]")
            setblock(at(2, 1, 15), "minecraft:redstone_block")
            setblock(at(1, 1, 15), "minecraft:cherry_fence_gate[open=true,powered=true]")
            x, y, z = at(0, 1, 16)
            console(f'summon minecraft:bat {x}.5 {y} {z}.5 {{NoAI:1b,active_effects:[{{id:"minecraft:wind_charged",duration:2000}}]}}')
        step("the console stands a gate, a trapdoor, a door, an iron door and a gate under a signal around a bat that is wind charged (a bat leaves nothing)", wind,
             ticks=6)
        step("...and kills the bat: the burst opens the first three", lambda: console("kill @e[type=minecraft:bat]"), ticks=30)
        step("the console sets a wet trapdoor, open: its water leaves it", ticks=12,
             action=lambda: setblock(at(-4, 1, 12), "minecraft:oak_trapdoor[waterlogged=true,open=true]"))
        step("the console sets a stone in its place", lambda: setblock(at(-4, 1, 12), "minecraft:stone"), ticks=40)
    if random_ticks and wanted():
        oxidized = range(mc.BLOCK["kOxidizedCopperDoor"] - 11, mc.BLOCK["kOxidizedCopperDoor"] - 11 + 64)
        random_ticks(True)
        idle(4)
        step("B, sneaking, scrapes the door by its lower half: it oxidizes again, both halves", ticks=2400,
             action=lambda: (b.select(2), sneak(True), b.use(at(0, 1, 3), face=NORTH, cursor=side[NORTH]), sneak(False)),
             about=[at(0, 1, 3), at(0, 2, 3)], until=lambda blocks: blocks.get(at(0, 1, 3)) in oxidized and blocks.get(at(0, 2, 3)) in oxidized)
        step("B places a copper door: it weathers all the way, the upper half with the lower", ticks=4800,
             action=lambda: (b.select(4), b.use(at(-2, 0, 3))), about=[at(-2, 1, 3), at(-2, 2, 3)],
             until=lambda blocks: blocks.get(at(-2, 1, 3)) in oxidized and blocks.get(at(-2, 2, 3)) in oxidized)
        random_ticks(False)
        idle(4)

    # ---- plants of two blocks: both halves or none, each gone with the other
    section("tall")
    at = place(34)
    hotbar("kStone", "kSunflower", "kTallGrass", "kPitcherPlant", "kSmallDripleaf", "kClay", "kLargeFern", "kShears")
    step("B places a sunflower on the grass, and tries one on a stone",
         lambda: (b.select(1), b.use(at(0, 0, 2)), b.select(0), b.use(at(1, 0, 2)), b.select(1), b.use(at(1, 1, 2))))
    step("B tries a sunflower under a stone", lambda: (b.select(0), b.use(at(1, 1, 2), face=EAST, cursor=upper[EAST]), b.use(at(2, 1, 2)),
                                                       b.dig(at(2, 1, 2)), b.select(1), b.use(at(2, 0, 2))))
    step("B places tall grass, a large fern and a pitcher plant", lambda: (b.select(2), b.use(at(-1, 0, 2)), b.select(6), b.use(at(-2, 0, 2)),
                                                                           b.select(3), b.use(at(-3, 0, 2))))
    step("B places tall grass into short grass", lambda: (console and setblock(at(-4, 1, 2), "minecraft:short_grass"), b.select(2),
                                                          b.use(at(-4, 0, 2))))
    step("B tries a small dripleaf on the grass, and places one on clay",
         lambda: (b.select(4), b.use(at(0, 0, 4)), b.select(5), b.use(at(1, 0, 4)), b.select(4), b.use(at(1, 1, 4))))
    step("B, looking west, places one on clay too", lambda: (b.select(5), b.use(at(3, 0, 4)), b.look(90.0, 0.0), b.select(4), b.use(at(3, 1, 4)),
                                                             b.look(0.0, 0.0)))
    # (Tall grass that breaks by itself leaves seeds one time in eight: here a creative player breaks it, which leaves nothing.)
    step("B breaks the lower half of the sunflower", lambda: b.dig(at(0, 1, 2)), ticks=12)
    step("B places it again and breaks the upper half", lambda: (b.select(1), b.use(at(0, 0, 2)), b.dig(at(0, 2, 2))), ticks=12)
    step("B places it again and digs the ground from under it", lambda: (b.use(at(0, 0, 2)), b.dig(at(0, 0, 2))), ticks=12)
    step("B breaks the lower half of the tall grass", lambda: b.dig(at(-1, 1, 2)), ticks=12)
    step("B breaks the upper half of the large fern", lambda: b.dig(at(-2, 2, 2)), ticks=12)
    step("B digs the ground from under the pitcher plant", lambda: b.dig(at(-3, 0, 2)), ticks=12)
    step("B sets a stone into the upper half of a dripleaf", lambda: (b.select(0), b.use(at(1, 2, 4), face=NORTH, cursor=side[NORTH])), ticks=12)
    step("B breaks the clay under the other", lambda: b.dig(at(3, 1, 4)), ticks=12)
    if console:
        floor(at)
        step("the console sets the two halves of a sunflower on stone, upper first", ticks=6,
             action=lambda: (setblock(at(0, 2, 8), "minecraft:sunflower[half=upper]"), setblock(at(0, 1, 8), "minecraft:sunflower")))
        step("the console sets a stone beside the lower half", lambda: setblock(at(1, 1, 8), "minecraft:stone"), ticks=8)
        step("the console sets soil, a source of water on it, and a small dripleaf in the water", ticks=14,
             action=lambda: (setblock(at(4, 1, 12), "minecraft:dirt"), setblock(at(4, 2, 12), "minecraft:water"),
                             setblock(at(4, 2, 12), "minecraft:small_dripleaf[waterlogged=true]"),
                             setblock(at(4, 3, 12), "minecraft:small_dripleaf[half=upper]")))
        step("the console takes the soil away", lambda: setblock(at(4, 1, 12), "minecraft:air"), ticks=30)
        step("the console sets two sources of water on the floor, one on the other, and tall seagrass in them", ticks=14,
             action=lambda: (setblock(at(-4, 1, 12), "minecraft:water"), setblock(at(-4, 2, 12), "minecraft:water"),
                             setblock(at(-4, 1, 12), "minecraft:tall_seagrass"),
                             setblock(at(-4, 2, 12), "minecraft:tall_seagrass[half=upper]")))
        step("the console destroys its upper half", lambda: setblock(at(-4, 2, 12), "minecraft:air destroy"), ticks=30)
        step("the console clears the place", lambda: fill(at(-8, 1, 4), at(8, 3, 20), "minecraft:air"), ticks=30)

    # ---- beds: the foot where it is placed, the head beyond it the way its player looks; each half gone with the other
    section("beds")
    at = place(36)
    hotbar("kStone")
    if wanted():    # (a bed is a stack of one)
        for slot, item in enumerate(("kRedBed", "kStrawBed", "kBlueBed")):
            b.give(37 + slot, item, 1)
        idle(3)
    step("B places a red bed", lambda: (b.select(1), b.use(at(0, 0, 2))))
    step("B, looking west, places a bed of straw", lambda: (b.look(90.0, 0.0), b.select(2), b.use(at(-2, 0, 2)), b.look(0.0, 0.0)))
    step("B, looking north, places a blue bed", lambda: (b.look(180.0, 0.0), b.select(3), b.use(at(2, 0, 3)), b.look(0.0, 0.0)))
    step("B, looking east, places a bed of straw", lambda: (b.look(-90.0, 0.0), b.select(2), b.use(at(0, 0, 5)), b.look(0.0, 0.0)))
    step("B tries a bed whose head would lie in a stone", lambda: (b.select(0), b.use(at(-2, 0, 6)), b.select(1), b.use(at(-2, 0, 5))))
    step("B tries a bed whose head would lie in a bed", lambda: (b.select(3), b.use(at(0, 0, 1))))
    step("B breaks the foot of the red bed", lambda: b.dig(at(0, 1, 2)), ticks=12)
    step("B breaks the head of the blue bed", lambda: b.dig(at(2, 1, 2)), ticks=12)
    step("B breaks the foot of a bed of straw", lambda: b.dig(at(-2, 1, 2)), ticks=12)
    step("B breaks the head of the other", lambda: b.dig(at(1, 1, 5)), ticks=12)
    if console:
        floor(at)
        step("the console sets the foot of a bed alone, and a head alone", ticks=8,
             action=lambda: (setblock(at(0, 1, 10), "minecraft:red_bed"), setblock(at(3, 1, 10), "minecraft:red_bed[part=head]")))
        step("the console sets a foot, a stone beside it, and the head with someone in it", ticks=8,
             action=lambda: (setblock(at(0, 1, 12), "minecraft:white_bed[facing=east]"), setblock(at(0, 1, 13), "minecraft:stone"),
                             setblock(at(1, 1, 12), "minecraft:white_bed[facing=east,part=head,occupied=true]")))
        step("the console sets a head of straw and its foot", ticks=8,
             action=lambda: (setblock(at(-3, 1, 11), "minecraft:straw_bed[part=head,facing=north]"),
                             setblock(at(-3, 1, 12), "minecraft:straw_bed[facing=north]")))
        step("the console sets the head of another bed beyond the white foot", ticks=8,
             action=lambda: setblock(at(1, 1, 12), "minecraft:black_bed[facing=east,part=head]"))
        step("the console destroys the foot of the bed of straw", lambda: setblock(at(-3, 1, 12), "minecraft:air destroy"), ticks=12)
        step("the console clears the place", ticks=12,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-8, 1, 4), at(8, 3, 20), "minecraft:air")))

    # ---- farmland and what grows on it. Random ticks, so: every step waits for what it expects, and
    # compares the places it names; what is left standing when the section ends has nothing more to do
    # (ours ticks at this speed all the time). How long a stage takes is chance; what comes of it is not.
    section("crops")
    if console and random_ticks and wanted():
        at = place(38)
        hotbar("kWheatSeeds")
        b.give(36 + 1, "kIronHoe", 1)                          # (a tool comes one at a time)
        b.give(36 + 2, "kBoneMeal", 64)
        b.give(36 + 3, "kTorchflowerSeeds", 64)
        grass, dirt, farmland = mc.BLOCK["kGrassBlock"], mc.BLOCK["kDirt"], mc.BLOCK["kFarmland"]
        random_ticks(True)
        idle(4)
        step("the console sets water into the ground and farmland three blocks from it: wet through", ticks=400,
             action=lambda: (setblock(at(0, 0, 2), "minecraft:water"), setblock(at(3, 0, 2), "minecraft:farmland")),
             until=lambda blocks: blocks.get(at(3, 0, 2)) == farmland + 7, about=[at(3, 0, 2)])
        step("B sows wheat on grass: nothing; and on the farmland", lambda: (b.select(0), b.use(at(2, 0, 4)), b.use(at(3, 0, 2))),
             ticks=4, about=[at(2, 1, 4), at(3, 0, 2)])    # (the wheat may be a stage older already: the next step's)
        step("...it grows up, and the farmland stays", ticks=600,
             until=lambda blocks: blocks.get(at(3, 1, 2)) == mc.BLOCK["kWheat"] + 7, about=[at(3, 1, 2), at(3, 0, 2)])
        step("the console sets beetroots and the torchflower's crop on farmland beside it: three stages, and the flower", ticks=600,
             action=lambda: (setblock(at(2, 0, 2), "minecraft:farmland"), setblock(at(2, 1, 2), "minecraft:beetroots"),
                             setblock(at(4, 0, 2), "minecraft:farmland"), setblock(at(4, 1, 2), "minecraft:torchflower_crop")),
             until=lambda blocks: (blocks.get(at(2, 1, 2)) == mc.BLOCK["kBeetroots"] + 3 and
                                   blocks.get(at(4, 1, 2)) == mc.BLOCK["kTorchflower"]),
             about=[at(2, 1, 2), at(4, 1, 2), at(2, 0, 2), at(4, 0, 2)])
        step("...nether wart on soul sand: three stages", ticks=600,
             action=lambda: (setblock(at(1, 0, 4), "minecraft:soul_sand"), setblock(at(1, 1, 4), "minecraft:nether_wart")),
             until=lambda blocks: blocks.get(at(1, 1, 4)) == mc.BLOCK["kNetherWart"] + 3, about=[at(1, 1, 4)])
        step("the console sets farmland and a stone on it: dirt", ticks=40,
             action=lambda: (setblock(at(3, 0, 4), "minecraft:farmland"), setblock(at(3, 1, 4), "minecraft:stone")),
             until=lambda blocks: blocks.get(at(3, 0, 4)) == dirt, about=[at(3, 0, 4), at(3, 1, 4)])
        step("...farmland with a fence gate on it: it stays, and is wet", ticks=400,
             action=lambda: (setblock(at(4, 0, 4), "minecraft:farmland"), setblock(at(4, 1, 4), "minecraft:oak_fence_gate")),
             until=lambda blocks: blocks.get(at(4, 0, 4)) == farmland + 7, about=[at(4, 0, 4), at(4, 1, 4)])
        step("...farmland far from the water: dirt again, and grass before long", ticks=600,
             action=lambda: setblock(at(6, 0, 6), "minecraft:farmland"),
             until=lambda blocks: blocks.get(at(6, 0, 6)) == grass, about=[at(6, 0, 6)])
        # The hoe (a block transformer). What it makes lies under random ticks: farmland is wet near the water,
        # dirt in the open is grass before long - which is what each step waits for.
        step("B tills the grass by the water with a hoe: farmland, and wet through", lambda: (b.select(1), b.use(at(1, 0, 1))), ticks=400,
             until=lambda blocks: blocks.get(at(1, 0, 1)) == farmland + 7, about=[at(1, 0, 1)])
        step("...coarse dirt: dirt - grass, before long", ticks=600,
             action=lambda: (setblock(at(2, 0, 1), "minecraft:coarse_dirt"), lock.sync(), b.use(at(2, 0, 1))),
             until=lambda blocks: blocks.get(at(2, 0, 1)) == grass, about=[at(2, 0, 1)])
        step("...rooted dirt: the same, and its roots come out", ticks=600,
             action=lambda: (setblock(at(1, 0, 3), "minecraft:rooted_dirt"), lock.sync(), b.use(at(1, 0, 3))),
             until=lambda blocks: blocks.get(at(1, 0, 3)) == grass, about=[at(1, 0, 3)])
        # Bone meal. How much it adds to most crops is chance; to the torchflower's it is one stage: twice is the
        # flower, each time seen (level event 1505), and a third time is nothing. (The game stands while B clicks.)
        step("B sows a torchflower on the farmland it tilled and puts bone meal on it three times: the flower", ticks=2,
             action=lambda: (b.select(3), b.use(at(1, 0, 1)), b.select(2), b.use(at(1, 1, 1)), b.use(at(1, 1, 1)), b.use(at(1, 1, 1)),
                             b.select(1)),
             about=[at(1, 1, 1), at(1, 0, 1)])
        step("B takes the hoe to stone, and to dirt with a stone on it: nothing", ticks=4,
             action=lambda: (b.use(at(3, 1, 4)), b.use(at(3, 0, 4), face=NORTH, cursor=side[NORTH])), about=[at(3, 1, 4), at(3, 0, 4)])
        # A stem with stone on three sides has one side for its fruit: which side is chance no more.
        pumpkin, stem = mc.BLOCK["kPumpkin"], mc.BLOCK["kPumpkinStem"]
        step("the console sets a pumpkin's stem on farmland, stone on three sides of it: a pumpkin south of it", ticks=2000,
             action=lambda: (setblock(at(6, 0, 2), "minecraft:farmland"), setblock(at(5, 1, 2), "minecraft:stone"),
                             setblock(at(7, 1, 2), "minecraft:stone"), setblock(at(6, 1, 1), "minecraft:stone"),
                             setblock(at(6, 1, 2), "minecraft:pumpkin_stem")),
             until=lambda blocks: blocks.get(at(6, 1, 3)) == pumpkin, about=[at(6, 1, 2), at(6, 1, 3), at(6, 0, 2)])
        step("...a stone in the pumpkin's place: a grown stem again", ticks=20,
             action=lambda: setblock(at(6, 1, 3), "minecraft:stone"),
             until=lambda blocks: blocks.get(at(6, 1, 2)) == stem + 7, about=[at(6, 1, 2), at(6, 1, 3)])
        step("the console takes the farmland from under the wheat: the wheat goes with it", ticks=6, loose=True,
             action=lambda: setblock(at(3, 0, 2), "minecraft:stone"), about=[at(3, 1, 2), at(3, 0, 2)])
        # Far from the water: farmland in the rain, and dry again; and ice beside a light, as near as it melts and a block further.
        far = at(1, 0, 11)
        step("it rains, on farmland that no water is near: wet through", ticks=600,
             action=lambda: (console("weather rain 1d"), setblock(far, "minecraft:farmland[moisture=2]"), setblock(at(1, 3, 11), "minecraft:air")),
             until=lambda blocks: blocks.get(far) == farmland + 7, about=[far])
        step("...under a roof it dries, and is dirt or grass", ticks=600, action=lambda: setblock(at(1, 3, 11), "minecraft:glass"),
             until=lambda blocks: blocks.get(far) in (dirt, grass), about=[])
        near, further = at(3, 0, 9), at(1, 0, 6)
        step("ice in the ground, and a light: the one two blocks off melts, the one three off does not", ticks=400,
             action=lambda: (console("weather clear 1d"), setblock(near, "minecraft:ice"), setblock(further, "minecraft:ice"),
                             setblock(at(1, 0, 9), "minecraft:glowstone")),
             until=lambda blocks: blocks.get(near) == mc.BLOCK["kWater"], about=[near, further])
        step("...nor in a hundred ticks more", ticks=100, about=[near, further])
        step("the console fills the place", ticks=6, loose=True,
             action=lambda: (setblock(at(1, 3, 11), "minecraft:air"), fill(at(1, 0, 6), at(3, 0, 11), "minecraft:grass_block")))
        console("kill @e[type=minecraft:item]")
        random_ticks(False)
        idle(4)

    # ---- golems out of blocks. A golem has a mind of its own, and a snow golem leaves snow where it stands from
    # its first tick (the game rule mob_griefing, which is asked first, is on): what is compared is the tick that makes one - the blocks that go, each seen to break, the snow
    # under it, and the golem that is there - and then it is taken away again.
    section("golems")
    if console and wanted():
        at = place(40)
        hotbar("kSnowBlock", "kCarvedPumpkin", "kIronBlock", "kJackOLantern", "kPumpkin")
        b.give(36 + 5, "kShears", 1)                           # (a tool comes one at a time)
        b.give(36 + 6, "kCopperBlock", 64)
        # (Snow is stood on stone here: grass under a block of snow dies on a random tick, which ours has 4096 of
        # a tick here and vanilla three - and the snow a golem leaves makes what lives under it snowy.)
        setblock(at(2, 0, 1), "minecraft:stone"), setblock(at(3, 0, 1), "minecraft:stone")
        idle(2)
        step("B stands two blocks of snow on each other", lambda: (b.select(0), b.use(at(2, 0, 1)), b.use(at(2, 1, 1))))
        step("...and a carved pumpkin on them: a snow golem", lambda: (b.select(1), b.use(at(2, 2, 1))), ticks=1)
        step("the console takes it away", lambda: console("tp @e[type=minecraft:snow_golem] ~ -200 ~"), ticks=4, loose=True)
        step("B builds a T of iron", lambda: (b.select(2), b.use(at(2, 0, 3)), b.use(at(2, 1, 3)), against(at(2, 2, 3), WEST),
                                              against(at(2, 2, 3), EAST)))
        step("...and puts a jack o'lantern on it: an iron golem", lambda: (b.select(3), b.use(at(2, 2, 3))), ticks=1)
        step("the console takes it away", lambda: console("tp @e[type=minecraft:iron_golem] ~ -200 ~"), ticks=4, loose=True)
        step("a pumpkin on one block of snow is a pumpkin", lambda: (b.select(0), b.use(at(3, 0, 1)), b.select(1), b.use(at(3, 1, 1))))
        step("B sets a pumpkin down and takes shears to its west face: carved, and the seeds fall out of it",
             lambda: (b.select(4), b.use(at(1, 0, 2)), b.select(5), against(at(1, 1, 2), WEST)))
        step("...another, and its top: its face is turned to B", lambda: (b.select(4), b.use(at(3, 0, 2)), b.select(5), b.use(at(3, 1, 2))))
        step("...a carved one again: nothing", lambda: b.use(at(3, 1, 2)))
        step("B carves a pumpkin that stands on two blocks of snow: a snow golem", ticks=1,
             action=lambda: (b.select(0), b.use(at(2, 0, 1)), b.use(at(2, 1, 1)), b.select(4), b.use(at(2, 2, 1)), b.select(5),
                             against(at(2, 3, 1), SOUTH)))
        step("the console takes it away", lambda: console("tp @e[type=minecraft:snow_golem] ~ -200 ~"), ticks=4, loose=True)
        step("B puts a carved pumpkin on a block of copper: a copper golem, a chest of copper, and the pumpkin gone", ticks=2,
             action=lambda: (b.select(6), b.use(at(1, 0, 1)), b.select(1), b.use(at(1, 1, 1))), about=[at(1, 1, 1), at(1, 2, 1)])
        step("the console takes it away", ticks=4, loose=True,
             action=lambda: (console("tp @e[type=minecraft:copper_golem] ~ -200 ~"), setblock(at(1, 1, 1), "minecraft:air")))
        # (A dispenser's: SpawnGolemFromCarvedPumpkinDispenseBehavior. That it equips somebody else is mob_probe's, part pickup.)
        gun = lambda pos, item: setblock(pos, f'minecraft:dispenser[facing=east]{{Items:[{{Slot:0b,id:"minecraft:{item}",count:1}}]}}')
        step("a dispenser with a carved pumpkin before air, and a signal: a click", ticks=6,
             action=lambda: (gun(at(-3, 3, 2), "carved_pumpkin"), lock.sync(), setblock(at(-3, 3, 1), "minecraft:redstone_block")))
        step("...over two blocks of snow: a snow golem", ticks=5, about=[at(-2, 3, 2), at(-2, 2, 2)],
             action=lambda: (setblock(at(-3, 3, 1), "minecraft:air"), setblock(at(-2, 0, 2), "minecraft:stone"),
                             setblock(at(-2, 1, 2), "minecraft:snow_block"), setblock(at(-2, 2, 2), "minecraft:snow_block"), lock.sync(),
                             setblock(at(-3, 3, 1), "minecraft:redstone_block")))
        step("the console takes it away", lambda: console("tp @e[type=minecraft:snow_golem] ~ -200 ~"), ticks=4, loose=True)
        step("one with a wither skeleton's skull before a T of soul sand, in a peaceful world: a click", ticks=6,
             action=lambda: (gun(at(-3, 3, 5), "wither_skeleton_skull"), setblock(at(-2, 1, 5), "minecraft:soul_sand"),
                             fill(at(-2, 2, 4), at(-2, 2, 6), "minecraft:soul_sand"), lock.sync(),
                             setblock(at(-3, 3, 4), "minecraft:redstone_block")))
        step("...and in another: the skull is on it, and looks away from the dispenser", ticks=6,
             action=lambda: (console("difficulty easy"), setblock(at(-3, 3, 4), "minecraft:air"), lock.sync(),
                             setblock(at(-3, 3, 4), "minecraft:redstone_block")))
        step("the console clears that away", ticks=4, loose=True,
             action=lambda: (console("difficulty peaceful"), fill(at(-3, 1, 1), at(-2, 3, 6), "minecraft:air"),
                             setblock(at(-2, 0, 2), "minecraft:grass_block")))
        console("kill @e[type=minecraft:item]")
        idle(2)

    # ---- what grows by itself (server/blocks/growers.cpp). Both servers have the rule: what is compared tick by tick is
    # compared in a game without random ticks, and what grows is compared by what comes of it. What is drawn
    # where a hand is at work - the age of a head that is planted, how many berries, how far bone meal goes -
    # is left out by naming the places that are no chance (`about`).
    section("growers")
    if console and wanted():
        at = place(42)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        cave, kelp, kelp_plant, water = mc.BLOCK["kCaveVines"], mc.BLOCK["kKelp"], mc.BLOCK["kKelpPlant"], mc.BLOCK["kWater"]
        DOWN = 0

        def clear() -> None:
            step("the console clears the place", ticks=6, loose=True,
                 action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-4, 1, 1), at(5, 7, 4), "minecraft:air"),
                                 fill(at(-4, 0, 1), at(5, 0, 4), "minecraft:grass_block"),
                                 fill(at(-4, -2, 1), at(5, -1, 4), "minecraft:dirt"), console("kill @e[type=minecraft:item]")))

        speed(0)
        hotbar("kSugarCane", "kCactus", "kStone", "kKelp", "kTwistingVines", "kWeepingVines", "kBoneMeal", "kSweetBerries")
        b.give(36 + 8, None)                                    # (an empty hand)
        step("the console sets sand by water, and sand far from it", ticks=4,
             action=lambda: (setblock(at(0, 0, 2), "minecraft:water"), setblock(at(1, 0, 2), "minecraft:sand"),
                             setblock(at(4, 0, 2), "minecraft:sand")))
        step("B plants sugar cane on the dry sand: nothing; on the wet, three high", ticks=4,
             action=lambda: (b.select(0), b.use(at(4, 0, 2)), b.use(at(1, 0, 2)), b.use(at(1, 1, 2)), b.use(at(1, 2, 2))))
        step("the console takes the water: nothing", lambda: setblock(at(0, 0, 2), "minecraft:stone"), ticks=4)
        step("B sets a stone beside the cane: it breaks from the bottom up", lambda: (b.select(2), b.use(at(2, 0, 2))), ticks=12)
        step("B plants a cactus on the sand, and one on it", lambda: (b.select(1), b.use(at(4, 0, 2)), b.use(at(4, 1, 2))), ticks=4)
        step("...and a cactus beside a stone: nothing", ticks=4,
             action=lambda: (setblock(at(2, 0, 3), "minecraft:sand"), lock.sync(), b.select(1), b.use(at(2, 0, 3))))
        step("B sets a stone beside the cactus: it breaks from the bottom up", lambda: (b.select(2), b.use(at(5, 0, 2))), ticks=12)
        clear()
        # Kelp, and the vines that grow on as it does. A head that a hand plants is of an age that is drawn: the
        # block under it, which is the body then, is what is looked at.
        step("the console digs a pit of water two deep, and B plants kelp beside it: nothing", ticks=4,
             action=lambda: (setblock(at(-1, 0, 3), "minecraft:water"), setblock(at(-1, -1, 3), "minecraft:water"), lock.sync(),
                             b.select(3), b.use(at(1, 0, 3))))
        step("B plants kelp on the pit's floor, and kelp on that: the body under a head", ticks=2,
             action=lambda: (b.use(at(-1, -2, 3)), b.use(at(-1, -1, 3))), about=[at(-1, -1, 3)])
        step("the console sets magma under it: the kelp goes, and its places are water", ticks=10,
             action=lambda: (setblock(at(-1, 0, 3), "minecraft:kelp[age=25]"), setblock(at(-1, -2, 3), "minecraft:magma_block")),
             until=lambda blocks: blocks.get(at(-1, -1, 3)) == water and blocks.get(at(-1, 0, 3)) == water,
             about=[at(-1, -1, 3), at(-1, 0, 3)])
        step("the console sets twisting vines that are done growing, and B plants one on them: the body under a head", ticks=2,
             action=lambda: (setblock(at(3, 1, 3), "minecraft:twisting_vines[age=25]"), lock.sync(), b.select(4), b.use(at(3, 1, 3))),
             about=[at(3, 1, 3)])
        step("the ground goes from under them: they break from the bottom up", ticks=10, chance=True,
             action=lambda: (setblock(at(3, 2, 3), "minecraft:twisting_vines[age=25]"), setblock(at(3, 0, 3), "minecraft:air")),
             until=lambda blocks: blocks.get(at(3, 2, 3)) == 0, about=[at(3, 1, 3), at(3, 2, 3)])
        step("a stone in the air with weeping vines under it, and B hangs one under them: the body over a head", ticks=2,
             action=lambda: (setblock(at(1, 4, 3), "minecraft:stone"), setblock(at(1, 3, 3), "minecraft:weeping_vines[age=25]"),
                             lock.sync(), b.select(5), b.use(at(1, 3, 3), face=DOWN, cursor=(0.5, 0.0, 0.5))),
             about=[at(1, 3, 3)])
        step("the stone goes: they go, from the top down", ticks=10, chance=True,
             action=lambda: (setblock(at(1, 2, 3), "minecraft:weeping_vines[age=25]"), setblock(at(1, 4, 3), "minecraft:air")),
             until=lambda blocks: blocks.get(at(1, 2, 3)) == 0, about=[at(1, 3, 3), at(1, 2, 3)])
        console("kill @e[type=minecraft:item]")
        step("the console hangs a cave vine with berries under a stone", ticks=4,
             action=lambda: (setblock(at(1, 4, 3), "minecraft:stone"), setblock(at(1, 3, 3), "minecraft:cave_vines[age=25,berries=true]")))
        step("B picks the berries with an empty hand", ticks=4,
             action=lambda: (b.select(8), b.use(at(1, 3, 3), face=DOWN, cursor=(0.5, 0.0, 0.5))))
        step("...and again: nothing", lambda: b.use(at(1, 3, 3), face=DOWN, cursor=(0.5, 0.0, 0.5)), ticks=2)
        step("B puts bone meal on the vine: berries; and once more: nothing", ticks=2,
             action=lambda: (b.select(6), b.use(at(1, 3, 3), face=DOWN, cursor=(0.5, 0.0, 0.5)),
                             b.use(at(1, 3, 3), face=DOWN, cursor=(0.5, 0.0, 0.5))))
        step("B picks them with the bone meal in its hand", lambda: b.use(at(1, 3, 3), face=DOWN, cursor=(0.5, 0.0, 0.5)), ticks=4)
        # The berry bush: what a hand gets off a grown one is one berry or two more than off the other - a place, not a count.
        step("B plants a berry bush, and puts bone meal on it twice", ticks=2,
             action=lambda: (b.select(7), b.use(at(-3, 0, 2)), b.select(6), b.use(at(-3, 1, 2)), b.use(at(-3, 1, 2))))
        step("B picks its berries with an empty hand: the second stage again", ticks=2, chance=True,
             action=lambda: (b.select(8), b.use(at(-3, 1, 2))), about=[at(-3, 1, 2)])
        step("...and again: nothing", lambda: b.use(at(-3, 1, 2)), ticks=2)
        step("the console sets a grown bush, and B picks it with bone meal in its hand", ticks=2, about=[at(-3, 1, 3)], chance=True,
             action=lambda: (setblock(at(-3, 1, 3), "minecraft:sweet_berry_bush[age=3]"), lock.sync(), b.select(6), b.use(at(-3, 1, 3))))
        clear()
        # Cocoa, the vine, bamboo, mushrooms.
        hotbar("kCocoaBeans", "kVine", "kStone", "kBamboo", "kBrownMushroom", "kChorusPlant", "kBoneMeal", "kChorusFlower")
        step("the console sets a jungle log and a stone; B hangs cocoa on the stone: nothing; on the log's north side", ticks=2,
             action=lambda: (setblock(at(3, 1, 3), "minecraft:jungle_log"), setblock(at(1, 1, 3), "minecraft:stone"), lock.sync(),
                             b.select(0), against(at(1, 1, 3), NORTH), against(at(3, 1, 3), NORTH)))
        step("B puts bone meal on the cocoa three times: two stages", ticks=2,
             action=lambda: (b.select(6), b.use(at(3, 1, 2)), b.use(at(3, 1, 2)), b.use(at(3, 1, 2))))
        step("the log goes: the cocoa falls", lambda: setblock(at(3, 1, 3), "minecraft:air"), ticks=6)
        step("B hangs a vine on the stone's north side, and a second face onto it from a stone west of it", ticks=2,
             action=lambda: (b.select(1), against(at(1, 1, 3), NORTH), setblock(at(0, 1, 2), "minecraft:stone"), lock.sync(),
                             against(at(0, 1, 2), EAST)))
        step("...and a vine onto the vine from below: no side is left that would hold a face - nothing", ticks=2,
             action=lambda: b.use(at(1, 1, 2), face=DOWN, cursor=(0.5, 0.0, 0.5)))
        step("the stone west of them goes: a face less", lambda: setblock(at(0, 1, 2), "minecraft:air"), ticks=4)
        step("B sets a stone into the vine's place", lambda: (b.select(2), against(at(1, 1, 3), NORTH)), ticks=4)
        step("B plants bamboo on the grass: the shoot; and bamboo on that: a stalk on a stalk", ticks=2,
             action=lambda: (b.select(3), b.use(at(-2, 0, 2)), b.use(at(-2, 1, 2))))
        # (One stalk more or two, and with the second the lower ones are thick: chance. That it took the meal is not.)
        step("B puts bone meal on it: a stalk or two more", ticks=2, about=[], action=lambda: (b.select(6), b.use(at(-2, 1, 2))))
        step("the console stands three stalks there instead", ticks=2, about=[],
             action=lambda: (fill(at(-2, 1, 2), at(-2, 5, 2), "minecraft:air"), fill(at(-2, 1, 2), at(-2, 3, 2), "minecraft:bamboo")))
        step("...and takes the ground: they break from the bottom up", lambda: setblock(at(-2, 0, 2), "minecraft:air"), ticks=12)
        step("B sets a mushroom on grass in the light: nothing; on podzol: it stands", ticks=2,
             action=lambda: (setblock(at(-3, 0, 3), "minecraft:podzol"), lock.sync(), b.select(4), b.use(at(-3, 0, 2)),
                             b.use(at(-3, 0, 3))))
        step("the podzol is dirt: the mushroom goes", lambda: setblock(at(-3, 0, 3), "minecraft:dirt"), ticks=4)
        # The chorus: the plant's arms. (What it drops is chance.)
        step("the console sets end stone; B plants a chorus plant on it, one on that, and a flower on top", ticks=2,
             action=lambda: (setblock(at(3, 0, 2), "minecraft:end_stone"), lock.sync(), b.select(5), b.use(at(3, 0, 2)),
                             b.use(at(3, 1, 2)), b.select(7), b.use(at(3, 2, 2))))
        step("B sets a plant beside the upper one: the stem breaks above its foot, and what hung on it", chance=True, action=lambda: (b.select(5), against(at(3, 2, 2), WEST)),
             ticks=2)
        step("...and one beside the foot: it stays, and the two join", lambda: against(at(3, 1, 2), WEST), ticks=8)
        step("the console builds a stem of two with a flower, and takes the end stone: it breaks from the bottom up", ticks=8, chance=True,
             action=lambda: (fill(at(2, 1, 2), at(3, 4, 2), "minecraft:air"), console("kill @e[type=minecraft:item]"),
                             setblock(at(3, 1, 2), "minecraft:chorus_plant"), setblock(at(3, 2, 2), "minecraft:chorus_plant"),
                             setblock(at(3, 3, 2), "minecraft:chorus_flower"), lock.sync(), setblock(at(3, 0, 2), "minecraft:air")))
        clear()
        # What grows, with a great many random ticks a tick: what comes of it.
        speed(RANDOM_TICK_SPEED)
        step("the console sets water by sand, and sugar cane on it: three high, and no higher", ticks=600,
             action=lambda: (setblock(at(0, 0, 2), "minecraft:water"), setblock(at(1, 0, 2), "minecraft:sand"),
                             setblock(at(1, 1, 2), "minecraft:sugar_cane")),
             until=lambda blocks: blocks.get(at(1, 3, 2), 0) != 0, about=[at(1, 4, 2)])
        step("...a cactus on sand: three high, or less under its flower", ticks=900,
             action=lambda: (setblock(at(4, 0, 2), "minecraft:sand"), setblock(at(4, 1, 2), "minecraft:cactus")),
             until=lambda blocks: blocks.get(at(4, 3, 2), 0) != 0 or mc.BLOCK["kCactusFlower"] in blocks.values(), about=[at(4, 5, 2)])
        step("...kelp in a pit of water two deep: its body, and its head under the air", ticks=600,
             action=lambda: (setblock(at(-1, 0, 3), "minecraft:water"), setblock(at(-1, -1, 3), "minecraft:water"),
                             setblock(at(-1, -1, 3), "minecraft:kelp")),
             until=lambda blocks: blocks.get(at(-1, 0, 3)) in range(kelp, kelp + 26), about=[at(-1, -1, 3), at(-1, 1, 3)])
        step("...a berry bush: four stages", ticks=900, action=lambda: setblock(at(-3, 1, 2), "minecraft:sweet_berry_bush"),
             until=lambda blocks: blocks.get(at(-3, 1, 2)) == mc.BLOCK["kSweetBerryBush"] + 3, about=[at(-3, 1, 2)])
        step("...cocoa on a jungle log: three stages", ticks=900,
             action=lambda: (setblock(at(3, 1, 3), "minecraft:jungle_log"), setblock(at(3, 1, 2), "minecraft:cocoa[facing=south]")),
             until=lambda blocks: blocks.get(at(3, 1, 2)) == mc.BLOCK["kCocoa"] + 8 + 1, about=[at(3, 1, 2)])
        step("...a bamboo shoot: a stalk, and stalks on it", ticks=900, action=lambda: setblock(at(-2, 1, 2), "minecraft:bamboo_sapling"),
             until=lambda blocks: blocks.get(at(-2, 3, 2), 0) != 0, about=[at(-2, 6, 3)])     # (how thick by then is chance)
        step("...twisting vines: the body where they stood", ticks=900, action=lambda: setblock(at(-3, 1, 4), "minecraft:twisting_vines"),
             until=lambda blocks: blocks.get(at(-3, 3, 4), 0) != 0, about=[at(-3, 1, 4), at(-3, 2, 4)])
        step("...a chorus flower on end stone: its plant where it stood, with an arm down and one up", ticks=900,
             action=lambda: (setblock(at(1, 0, 4), "minecraft:end_stone"), setblock(at(1, 1, 4), "minecraft:chorus_flower")),
             until=lambda blocks: blocks.get(at(1, 1, 4)) in range(mc.BLOCK["kChorusPlant"] - 63, mc.BLOCK["kChorusPlant"] + 1),
             about=[at(1, 1, 4)])
        speed(0)
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (fill(at(-4, 1, 1), at(5, 30, 5), "minecraft:air"), fill(at(-4, 0, 1), at(5, 0, 5), "minecraft:grass_block"),
                             fill(at(-4, -2, 1), at(5, -1, 5), "minecraft:dirt"), console("kill @e[type=minecraft:item]")))
        # Shears on a head that may still grow (ShearsItem.useOn), and on one that may not.
        heads = {"weeping vines": at(0, 2, 3), "a cave vine": at(-2, 2, 3), "twisting vines": at(2, 1, 3)}
        step("the console hangs vines from stones, and sets one on the ground", ticks=4,
             action=lambda: (setblock(at(0, 3, 3), "minecraft:stone"), setblock(at(-2, 3, 3), "minecraft:stone"),
                             setblock(heads["weeping vines"], "minecraft:weeping_vines[age=3]"),
                             setblock(heads["a cave vine"], "minecraft:cave_vines[age=24]"),
                             setblock(heads["twisting vines"], "minecraft:twisting_vines")))
        hotbar("kShears")
        for name, pos in heads.items():
            step(f"B's shears on {name}", lambda pos=pos: (b.select(0), against(pos, NORTH)), ticks=4)
            step(f"...once more on {name}", lambda pos=pos: against(pos, NORTH), ticks=4)
        step("the console clears the place of them", ticks=6, loose=True, action=lambda: fill(at(-4, 1, 1), at(5, 5, 5), "minecraft:air"))
        speed(rest_speed)

    # ---- trees in the live world (server/blocks/trees.cpp): leaves and their log, saplings, the mangrove's propagule. Which
    # tree a sapling grows into, and after how much bone meal, is drawn: what is compared of a tree is that the
    # block over its sapling is its trunk - the tree itself is world generation's, and held to the jar there.
    section("trees")
    if console and wanted():
        at = place(43)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        DOWN = 0

        def clear() -> None:
            step("the console clears the place", ticks=6, loose=True,
                 action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-10, 1, -5), at(10, 30, 10), "minecraft:air"),
                                 fill(at(-10, 0, -5), at(10, 0, 10), "minecraft:grass_block"),
                                 fill(at(-10, -2, -5), at(10, -1, 10), "minecraft:dirt"), console("kill @e[type=minecraft:item]")))

        speed(0)
        hotbar("kOakLeaves", "kOakSapling", "kStone", "kBoneMeal", "kMangrovePropagule", "kDarkOakSapling")
        step("the console sets a log, and a row of three leaves from the far end: each counts from the one before", ticks=8,
             action=lambda: (setblock(at(-1, 2, 2), "minecraft:oak_log"), setblock(at(2, 2, 2), "minecraft:oak_leaves"),
                             setblock(at(1, 2, 2), "minecraft:oak_leaves"), setblock(at(0, 2, 2), "minecraft:oak_leaves")))
        step("B places leaves at the end of the row: they know how far at once, and are a hand's", ticks=4,
             action=lambda: (b.select(0), against(at(2, 2, 2), EAST)))
        step("the log goes: one after the other they are seven away", lambda: setblock(at(-1, 2, 2), "minecraft:air"), ticks=12)
        step("a log beside the far end: they count from there", lambda: setblock(at(3, 2, 3), "minecraft:oak_log"), ticks=12)
        step("leaves set beside a log that are said to be far: they look", ticks=6,
             action=lambda: setblock(at(3, 2, 4), "minecraft:oak_leaves[distance=5]"))
        clear()
        # Saplings.
        step("B plants a sapling on grass; on stone: nothing", ticks=4,
             action=lambda: (setblock(at(0, 0, 3), "minecraft:stone"), lock.sync(), b.select(1), b.use(at(2, 0, 3)), b.use(at(0, 0, 3))))
        step("the grass under it is stone: it goes", lambda: setblock(at(2, 0, 3), "minecraft:stone"), ticks=4)
        step("a sapling under a stone, and forty bone meals: it takes every one, and has no room to be a tree", ticks=4,
             action=lambda: (setblock(at(0, 0, 3), "minecraft:grass_block"), setblock(at(0, 1, 3), "minecraft:oak_sapling"),
                             setblock(at(0, 3, 3), "minecraft:stone"), lock.sync(), b.select(3),
                             [b.use(at(0, 1, 3)) for _ in range(40)]), about=[at(0, 1, 3)])
        step("one dark oak sapling: no bone meal is taken", ticks=4,
             action=lambda: (setblock(at(-2, 1, 3), "minecraft:dark_oak_sapling"), lock.sync(), [b.use(at(-2, 1, 3)) for _ in range(4)]))
        clear()
        step("a sapling with a fence beside it, and forty bone meals: a trunk over where it stood, and the fence holds on to it", ticks=4,
             action=lambda: (setblock(at(2, 1, 3), "minecraft:oak_sapling"), setblock(at(3, 1, 3), "minecraft:oak_fence"), lock.sync(),
                             b.select(3), [b.use(at(2, 1, 3)) for _ in range(40)]),
             about=[at(2, 2, 3), at(3, 1, 3), at(2, 0, 3)], chance=True)
        step("four dark oaks in a square: one tree, a trunk of four", ticks=4, chance=True,
             action=lambda: (fill(at(-3, 1, 3), at(-2, 1, 4), "minecraft:dark_oak_sapling"), lock.sync(),
                             [b.use(at(-2, 1, 3)) for _ in range(40)]),
             about=[at(-3, 2, 3), at(-2, 2, 3), at(-3, 2, 4), at(-2, 2, 4)])
        clear()
        # The propagule.
        step("the console sets mangrove leaves, and B puts bone meal on them: a propagule hangs under them", ticks=4,
             action=lambda: (setblock(at(1, 3, 2), "minecraft:mangrove_leaves[persistent=true]"), lock.sync(), b.select(3),
                             b.use(at(1, 3, 2), face=DOWN, cursor=(0.5, 0.0, 0.5))))
        step("...and again: nothing, there is no air under them", lambda: b.use(at(1, 3, 2), face=NORTH, cursor=side[NORTH]), ticks=2)
        step("B puts bone meal on the propagule five times: four ages", ticks=2,
             action=lambda: [b.use(at(1, 2, 2), face=NORTH, cursor=side[NORTH]) for _ in range(5)])
        step("the leaves go: it goes", lambda: setblock(at(1, 3, 2), "minecraft:air"), ticks=4, chance=True)
        step("B plants a propagule on grass, and one on stone: nothing", ticks=4,
             action=lambda: (setblock(at(0, 0, 3), "minecraft:stone"), lock.sync(), b.select(4), b.use(at(2, 0, 3)), b.use(at(0, 0, 3))))
        step("the console hangs one in the air: it goes", lambda: setblock(at(-2, 3, 3), "minecraft:mangrove_propagule[hanging=true]"),
             ticks=4, chance=True)
        clear()
        # With a great many random ticks a tick: what comes of it.
        speed(RANDOM_TICK_SPEED)
        step("leaves by themselves go; beside a log, and set as a hand's, they stay", ticks=900, chance=True,
             action=lambda: (setblock(at(-1, 2, 2), "minecraft:oak_log"), setblock(at(0, 2, 2), "minecraft:oak_leaves"),
                             setblock(at(3, 2, 2), "minecraft:oak_leaves[persistent=true]"), setblock(at(3, 2, 4), "minecraft:oak_leaves")),
             until=lambda blocks: blocks.get(at(3, 2, 4)) == 0, about=[at(0, 2, 2), at(3, 2, 2), at(3, 2, 4)])
        step("...a birch sapling: its trunk", ticks=900, chance=True, action=lambda: setblock(at(2, 1, 4), "minecraft:birch_sapling"),
             until=lambda blocks: blocks.get(at(2, 2, 4)) == mc.BLOCK["kBirchLog"], about=[at(2, 2, 4)])
        step("...a propagule under mangrove leaves: grown, and no further", ticks=900,
             action=lambda: (setblock(at(-3, 4, 3), "minecraft:mangrove_leaves[persistent=true]"),
                             setblock(at(-3, 3, 3), "minecraft:mangrove_propagule[hanging=true,age=0]")),
             until=lambda blocks: blocks.get(at(-3, 3, 3)) == mc.BLOCK["kMangrovePropagule"] - 5 + 33, about=[at(-3, 3, 3)])
        speed(0)
        clear()
        speed(rest_speed)

    # ---- bone meal on the blocks that have their own way with it (server/blocks/bone_meal.cpp). What is a feature - grass and
    # flowers on grass, the nether's plants on nylium, a patch of moss - is drawn: of those the places that are no
    # chance are compared, and the rest by counting what the two recordings hold (see docs/status.md).
    section("meal")
    if console and wanted():
        at = place(44)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))

        def clear() -> None:
            step("the console clears the place", ticks=6, loose=True,
                 action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-10, 1, -5), at(10, 30, 10), "minecraft:air"),
                                 fill(at(-10, 0, -5), at(10, 0, 10), "minecraft:grass_block"),
                                 fill(at(-10, -2, -5), at(10, -1, 10), "minecraft:dirt"), console("kill @e[type=minecraft:item]")))

        meals = lambda pos, n=1, face=1: [b.use(pos, face=face, cursor=(0.5, 1.0, 0.5) if face == 1 else side[face]) for _ in range(n)]
        speed(0)
        hotbar("kBoneMeal", "kStone")
        step("rooted dirt in the air, and bone meal on it twice: roots hang under it, once", ticks=4,
             action=lambda: (setblock(at(1, 3, 2), "minecraft:rooted_dirt"), lock.sync(), b.select(0), meals(at(1, 3, 2), 2, NORTH)))
        step("the rooted dirt goes: the roots go", lambda: setblock(at(1, 3, 2), "minecraft:air"), ticks=4)
        step("short grass and a fern, and bone meal on each: the plants of two blocks", ticks=4,
             action=lambda: (setblock(at(2, 1, 3), "minecraft:short_grass"), setblock(at(3, 1, 3), "minecraft:fern"), lock.sync(),
                             meals(at(2, 1, 3)), meals(at(3, 1, 3))))
        step("short grass under a stone: no room, no bone meal taken", ticks=4,
             action=lambda: (setblock(at(0, 1, 3), "minecraft:short_grass"), setblock(at(0, 2, 3), "minecraft:stone"), lock.sync(),
                             meals(at(0, 1, 3), 2, NORTH)))
        step("petals, and bone meal four times: four of them, and one dropped", ticks=4, chance=True,
             action=lambda: (setblock(at(-2, 1, 3), "minecraft:pink_petals"), lock.sync(), meals(at(-2, 1, 3), 4)))
        step("a sunflower, and bone meal on its lower half: one dropped", ticks=4, chance=True,
             action=lambda: (setblock(at(-3, 1, 3), "minecraft:sunflower[half=lower]"), setblock(at(-3, 2, 3), "minecraft:sunflower[half=upper]"),
                             lock.sync(), meals(at(-3, 1, 3), 1, NORTH)))
        clear()
        # What spreads to a side: three sides are shut, so that the fourth is no draw.
        def walled(x: int, what: str, ground: str) -> None:
            fill(at(x - 1, 0, 2), at(x + 1, 0, 4), ground)
            for dx, dz in ((-1, 0), (1, 0), (0, -1)):
                setblock(at(x + dx, 1, 3 + dz), "minecraft:stone")
            setblock(at(x, 1, 3), what)
        step("a bush between three stones, and bone meal twice: another on the open side, once", ticks=4,
             action=lambda: (walled(2, "minecraft:bush", "minecraft:grass_block"), lock.sync(), meals(at(2, 1, 3), 2)))
        step("short dry grass on sand: tall; and bone meal on that twice: short beside it, once", ticks=4,
             action=lambda: (walled(-2, "minecraft:short_dry_grass", "minecraft:sand"), lock.sync(), meals(at(-2, 1, 3), 3)))
        clear()
        step("an azalea, and forty bone meals: a trunk, and rooted dirt under it", ticks=4, chance=True,
             action=lambda: (setblock(at(1, 1, 4), "minecraft:azalea"), lock.sync(), meals(at(1, 1, 4), 40, NORTH)),
             about=[at(1, 2, 4), at(1, 0, 4)])
        step("an azalea under a stone: it takes the bone meal, and has no room", ticks=4, about=[at(-2, 1, 4)],
             action=lambda: (setblock(at(-2, 1, 4), "minecraft:azalea"), setblock(at(-2, 3, 4), "minecraft:stone"), lock.sync(),
                             meals(at(-2, 1, 4), 10, NORTH)))
        clear()
        step("netherrack beside crimson nylium, and bone meal: nylium; netherrack by itself: nothing", ticks=4,
             action=lambda: (setblock(at(2, 0, 3), "minecraft:crimson_nylium"), setblock(at(3, 0, 3), "minecraft:netherrack"),
                             setblock(at(-2, 0, 3), "minecraft:netherrack"), lock.sync(), meals(at(3, 0, 3)), meals(at(-2, 0, 3))))
        step("a warped fungus on crimson nylium: no bone meal taken", ticks=4,
             action=lambda: (setblock(at(2, 1, 3), "minecraft:warped_fungus"), lock.sync(), meals(at(2, 1, 3), 3)))
        step("a crimson fungus on it, and forty bone meals: its stem over where it stood", ticks=4, chance=True,
             action=lambda: (setblock(at(2, 1, 3), "minecraft:crimson_fungus"), lock.sync(), meals(at(2, 1, 3), 40)),
             about=[at(2, 2, 3), at(2, 3, 3)])
        step("a red mushroom on podzol, and forty bone meals: a stem", ticks=4, chance=True,
             action=lambda: (setblock(at(-3, 0, 4), "minecraft:podzol"), setblock(at(-3, 1, 4), "minecraft:red_mushroom"), lock.sync(),
                             meals(at(-3, 1, 4), 40)), about=[at(-3, 2, 4), at(-3, 3, 4)])
        clear()
        step("moss in a floor of stone, and bone meal: moss around it", ticks=4, chance=True,
             action=lambda: (fill(at(-3, 0, 1), at(3, 0, 6), "minecraft:stone"), setblock(at(0, 0, 3), "minecraft:moss_block"), lock.sync(),
                             meals(at(0, 0, 3))), about=[at(-1, 0, 3), at(1, 0, 3), at(0, 0, 2), at(0, 0, 4), at(1, 0, 4), at(-1, 0, 2)])
        clear()
        for n in range(8):      # (a second bone meal finds grass over the block: each is on fresh ground)
            step(f"bone meal on grass: grass and flowers (counted, not compared) {n + 1}", ticks=4, chance=True, about=[],
                 action=lambda: meals(at(0, 0, 4)))
            clear()
        for n in range(4):
            step(f"bone meal on crimson nylium: the nether's plants (counted, not compared) {n + 1}", ticks=4, chance=True, about=[],
                 action=lambda: (fill(at(-4, 0, 1), at(4, 0, 7), "minecraft:crimson_nylium"), lock.sync(), meals(at(0, 0, 4))))
            clear()
        speed(rest_speed)

    # ---- flower pots (server/blocks/pots.cpp), and the roots a hand hangs.
    section("pots")
    if console and wanted():
        at = place(45)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kFlowerPot", "kPoppy", "kOakSapling", "kStone", "kHangingRoots", "kCactus")
        b.give(36 + 8, None)                                    # (an empty hand)
        step("B sets a pot, and puts a poppy into it", lambda: (b.select(0), b.use(at(2, 0, 3)), b.select(1), b.use(at(2, 1, 3))), ticks=4)
        step("a sapling into the full pot: nothing", lambda: (b.select(2), b.use(at(2, 1, 3))), ticks=4)
        step("an empty hand on it: the pot is empty", lambda: (b.select(8), b.use(at(2, 1, 3))), ticks=4)
        step("...and again: nothing; a stone on it: nothing, and no stone set", ticks=4,
             action=lambda: (b.use(at(2, 1, 3)), b.select(3), b.use(at(2, 1, 3))))
        step("the sapling into it, then a cactus into another", ticks=4,
             action=lambda: (b.select(2), b.use(at(2, 1, 3)), b.select(0), b.use(at(0, 0, 3)), b.select(5), b.use(at(0, 1, 3))))
        step("the ground goes from under a pot: it stays", lambda: setblock(at(2, 0, 3), "minecraft:air"), ticks=4)
        step("the console sets a stone in the air, and B hangs roots under it", ticks=4,
             action=lambda: (setblock(at(-2, 3, 3), "minecraft:stone"), lock.sync(), b.select(4),
                             b.use(at(-2, 3, 3), face=0, cursor=(0.5, 0.0, 0.5))))
        step("the stone goes: the roots go", lambda: setblock(at(-2, 3, 3), "minecraft:air"), ticks=4)
        speed(RANDOM_TICK_SPEED)
        step("an eyeblossom in a pot, shut, and it is night: it opens", ticks=600,
             action=lambda: (console("time set 14000"), setblock(at(3, 1, 4), "minecraft:potted_closed_eyeblossom")),
             until=lambda blocks: blocks.get(at(3, 1, 4)) == mc.BLOCK["kPottedOpenEyeblossom"], about=[at(3, 1, 4)])
        step("...and by day it shuts", ticks=600, action=lambda: console("time set 1000"),
             until=lambda blocks: blocks.get(at(3, 1, 4)) == mc.BLOCK["kPottedClosedEyeblossom"], about=[at(3, 1, 4)])
        speed(0)
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- of the sea (server/blocks/water_plants.cpp): corals that die out of water - when is drawn, so a step waits for
    # it - seagrass, sea pickles, and bone meal on each and on the ground under water.
    section("sea")
    if console and wanted():
        at = place(46)
        B = mc.BLOCK
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kFireCoral", "kHornCoralFan", "kTubeCoralBlock", "kSeagrass", "kSeaPickle", "kBoneMeal")
        became = lambda want: (lambda blocks: all(blocks.get(pos) == state for pos, state in want.items()))

        def dies(name: str, want: dict, action=None) -> None:
            step(name, action, ticks=120, until=became(want), about=list(want))

        step("the console lays two layers of stone", lambda: fill(at(-6, -1, 1), at(6, 0, 5), "minecraft:stone"), ticks=4)
        dies("a block of coral in the dry: dead in three to five seconds", {at(0, 1, 2): B["kDeadTubeCoralBlock"]},
             lambda: setblock(at(0, 1, 2), "minecraft:tube_coral_block"))
        step("a block of coral beside a source in the ground: it lives", ticks=120, about=[at(3, 0, 2)],
             action=lambda: (setblock(at(2, 0, 2), "minecraft:water"), setblock(at(3, 0, 2), "minecraft:brain_coral_block")))
        dies("the water goes: dead", {at(3, 0, 2): B["kDeadBrainCoralBlock"]}, lambda: setblock(at(2, 0, 2), "minecraft:stone"))
        step("B plants a coral on the stone, and one on a coral: the first, dry", lambda: (b.select(0), b.use(at(0, 0, 4)), b.use(at(0, 1, 4))),
             ticks=4)
        dies("...and it dies", {at(0, 1, 4): B["kDeadFireCoral"] + 1})
        step("B plants a coral into a source in the ground: wet", ticks=4,
             action=lambda: (setblock(at(-2, 0, 4), "minecraft:water"), lock.sync(), b.use(at(-2, -1, 4))))
        step("...and it lives", ticks=120, about=[at(-2, 0, 4)])
        step("B stands a fan on the stone and hangs one on the west side of a stone", ticks=4,
             action=lambda: (setblock(at(2, 1, 4), "minecraft:stone"), lock.sync(), b.select(1), b.use(at(1, 0, 3)),
                             against(at(2, 1, 4), WEST)))
        dies("...and both die, the one on the wall turned as it was",
             {at(1, 1, 3): B["kDeadHornCoralFan"] + 1, at(1, 1, 4): B["kDeadHornCoralWallFan"] + 2 * 2 + 1})
        step("the stone goes: the dead wall fan breaks", lambda: setblock(at(2, 1, 4), "minecraft:air"), ticks=4)
        step("B places a block of coral", lambda: (b.select(2), b.use(at(2, 0, 4))), ticks=4)
        dies("...and it dies", {at(2, 1, 4): B["kDeadTubeCoralBlock"]})
        step("B plants seagrass in the dry: nothing; into a source in the ground: seagrass", ticks=4,
             action=lambda: (setblock(at(4, 0, 4), "minecraft:water"), lock.sync(), b.select(3), b.use(at(4, 0, 3)), b.use(at(4, -1, 4))))
        step("bone meal on it: nothing", lambda: (b.select(5), b.use(at(4, 0, 4))), ticks=4)
        step("a source on it, between stones, and bone meal: the tall one", ticks=4,
             action=lambda: ([setblock(at(4 + dx, 1, 4 + dz), "minecraft:stone") for dx, dz in ((-1, 0), (1, 0), (0, -1), (0, 1))],
                             setblock(at(4, 1, 4), "minecraft:water"), lock.sync(), b.use(at(4, 0, 4))))
        step("the stone under it goes: both halves, and water is left", lambda: setblock(at(4, -1, 4), "minecraft:air"), ticks=12)
        step("B puts a sea pickle on the stone, three more onto it, and a fifth", ticks=4,
             action=lambda: (b.select(4), b.use(at(-4, 0, 4)), [b.use(at(-4, 1, 4)) for _ in range(4)]))
        step("B puts a sea pickle into a source in the ground: wet", ticks=4,
             action=lambda: (setblock(at(-4, 0, 3), "minecraft:water"), lock.sync(), b.use(at(-4, -1, 3))))
        step("bone meal on the dry pickles: nothing", lambda: (b.select(5), b.use(at(-4, 1, 4))), ticks=4)
        step("a wet pickle on a block of coral, stone around it, and bone meal: four", ticks=4,
             action=lambda: (setblock(at(-4, -1, 2), "minecraft:tube_coral_block"), setblock(at(-4, 0, 2), "minecraft:sea_pickle"),
                             lock.sync(), b.use(at(-4, 0, 2))))
        step("the stone goes from under the dry pickles: they break", lambda: setblock(at(-4, 0, 4), "minecraft:air"), ticks=4, chance=True)
        step("bone meal on the bottom of a pool: seagrass there (and around, by chance)", ticks=4, about=[at(-2, 0, 2)],
             action=lambda: (fill(at(-2, 0, 2), at(-1, 0, 3), "minecraft:water"), lock.sync(), b.use(at(-2, -1, 2))))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-6, 1, 1), at(6, 3, 5), "minecraft:air"),
                             fill(at(-6, 0, 1), at(6, 0, 5), "minecraft:grass_block"),
                             fill(at(-6, -1, 1), at(6, -1, 5), "minecraft:dirt"), console("kill @e[type=minecraft:item]")))
        speed(rest_speed)

    # ---- columns of bubbles (server/blocks/fluids.cpp): tick by tick - a second until the water over soul sand is one,
    # five ticks until it is what a new block under it makes it - and an item that one carries.
    section("bubbles")
    if console and wanted():
        at = place(47)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        step("the console builds a shaft of stone over soul sand, three sources in it: bubbles, a second on", ticks=26,
             action=lambda: (fill(at(1, 1, 2), at(3, 3, 4), "minecraft:stone"), setblock(at(2, 0, 3), "minecraft:soul_sand"),
                             fill(at(2, 1, 3), at(2, 3, 3), "minecraft:water")))
        step("magma under it: they drag down, five ticks on", lambda: setblock(at(2, 0, 3), "minecraft:magma_block"), ticks=10)
        step("a source set on top, walled in: it is of the column", ticks=10,
             action=lambda: (fill(at(1, 4, 2), at(3, 4, 4), "minecraft:stone"), setblock(at(2, 4, 3), "minecraft:water")))
        step("stone under it: water again", lambda: setblock(at(2, 0, 3), "minecraft:stone"), ticks=10)
        step("soul sand again, and the lowest source taken out: nothing rises through the gap", ticks=30,
             action=lambda: (setblock(at(2, 0, 3), "minecraft:soul_sand"), setblock(at(2, 1, 3), "minecraft:stone")))
        step("the console sets a column of bubbles on dirt, and tells it of a change: water", ticks=10,
             action=lambda: (fill(at(-3, 1, 2), at(-1, 1, 4), "minecraft:stone"), setblock(at(-2, 1, 3), "minecraft:bubble_column[drag=false]"),
                             setblock(at(-2, 0, 3), "minecraft:dirt")))
        step("a rising column four high, open at the top", ticks=26,
             action=lambda: (fill(at(-5, 1, 6), at(-3, 4, 8), "minecraft:stone"), setblock(at(-4, 0, 7), "minecraft:soul_sand"),
                             fill(at(-4, 1, 7), at(-4, 4, 7), "minecraft:water")))
        # (Ten ticks: while it is in the water every move of it is told. What it is told in the air comes every
        # twentieth tick of a count that begins a tick apart on the two servers - the afloat section's items stay wet too.)
        step("an item on its bottom: carried up", ticks=10, follow=True,
             action=lambda: console(f"summon minecraft:item {at(-4, 1, 7)[0] + 0.5} {at(-4, 1, 7)[1]} {at(-4, 1, 7)[2] + 0.5} "
                                    '{Item:{id:"minecraft:stone",count:1},PickupDelay:32767s}'))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-6, 1, 1), at(6, 5, 9), "minecraft:air"),
                             fill(at(-6, 0, 1), at(6, 0, 9), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- frosted ice (server/blocks/ice.cpp): when it is an age older is drawn, so the steps wait for the water it ends as;
    # what a change beside it does at once is compared tick by tick.
    section("ice")
    if console and wanted():
        at = place(48)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        water = mc.BLOCK["kWater"]
        became = lambda cells: (lambda blocks: all(blocks.get(pos) == water for pos in cells))
        step("noon, and stone under where the ice will be", ticks=4,
             action=lambda: (console("time set 6000"), fill(at(-6, -1, 1), at(6, -1, 9), "minecraft:stone")))
        step("a block of frosted ice in the ground: water in the end", lambda: setblock(at(2, 0, 3), "minecraft:frosted_ice"),
             ticks=400, until=became([at(2, 0, 3)]), about=[at(2, 0, 3)])
        step("the console fills a row of three", lambda: fill(at(-3, 0, 3), at(-1, 0, 3), "minecraft:frosted_ice"), ticks=4)
        step("the console sets one, and one beside it", ticks=4,
             action=lambda: (setblock(at(0, 0, 6), "minecraft:frosted_ice"), lock.sync(), setblock(at(1, 0, 6), "minecraft:frosted_ice")))
        plate = [at(x, 0, z) for x in (-5, -4, -3) for z in (6, 7, 8)]
        step("the console fills three by three", lambda: fill(at(-5, 0, 6), at(-3, 0, 8), "minecraft:frosted_ice"), ticks=4)
        step("...and all of it is water in the end", ticks=1200, until=became(plate), about=plate)
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (fill(at(-6, 0, 1), at(6, 0, 9), "minecraft:grass_block"), fill(at(-6, -1, 1), at(6, -1, 9), "minecraft:dirt")))
        speed(rest_speed)

    # ---- a conduit (server/blocks/conduits.cpp): it looks around every fortieth tick of the game - which tick that is
    # is the server's - so a step runs eighty and what is compared is what was heard of it in them: that it woke,
    # that it hit its prey twice, that it went to sleep. (Its hum is left out: _normalise.)
    section("cracking")     # brittle ice, icicles, the crystal of the ice caves (26.4)
    if console and wanted():
        at = place(104)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kIcicle", "kIceCrystal")
        summon = lambda kind, x, more="": console(f"summon minecraft:{kind} {at(x, 3, 3)[0] + 0.5} {at(x, 3, 3)[1]} {at(x, 3, 3)[2] + 0.5} "
                                                  f"{{Silent:1b,DeathLootTable:\"minecraft:empty\",attributes:[{{id:\"minecraft:movement_speed\",base:0.0d}}]{more}}}")
        ice = lambda: fill(at(-3, 2, 3), at(3, 2, 3), "minecraft:brittle_ice")
        clear = lambda: (console("kill @e[type=!minecraft:player]"), lock.sync(), console("kill @e[type=minecraft:item]"),
                         fill(at(-5, 1, 1), at(5, 8, 6), "minecraft:air"), fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block"))
        step("a pig on a row of brittle ice: it cracks three times, breaks, and what is beside it cracks", ticks=110, shown=True,
             action=lambda: (ice(), summon("pig", 0)))
        step("a stray cracks none", ticks=60, shown=True, action=lambda: (clear(), lock.sync(), ice(), summon("stray", 0)))
        step("the console clears the place", action=clear, ticks=6, loose=True)
        step("B puts crystals on a stone, on its top and its side; the stone goes", ticks=6, shown=True,
             action=lambda: (setblock(at(0, 1, 4), "minecraft:stone"), lock.sync(), b.select(1), b.use(at(0, 1, 4)), lock.sync(),
                             b.use(at(0, 1, 4), face=2, cursor=(0.5, 0.5, 0.0)), lock.sync(), setblock(at(0, 1, 4), "minecraft:air")))
        step("the console hangs three icicles one from another", ticks=6, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(0, 7, 4), "minecraft:stone"), lock.sync(),
                             [(setblock(at(0, y, 4), "minecraft:icicle[vertical_direction=down]"), lock.sync()) for y in (6, 5, 4)]))
        step("what they hang from goes: they fall, and break on the ground", ticks=40, shown=True, action=lambda: setblock(at(0, 7, 4), "minecraft:air"))
        hung = lambda x, over, count: (setblock(at(x, 8, 4), over), lock.sync(),
                                       [(setblock(at(x, 7 - k, 4), "minecraft:icicle[vertical_direction=down]"), lock.sync()) for k in range(count)])
        # (Two, of which one may fall: which of several is ticked first is chance.)
        step("with random ticks, beside a light: the first of two stays, and the other falls", ticks=400,
             action=lambda: (console("kill @e[type=minecraft:item]"), hung(0, "minecraft:stone", 2), setblock(at(2, 6, 4), "minecraft:glowstone"),
                             speed(RANDOM_TICK_SPEED)),
             until=lambda blocks: blocks.get(at(0, 6, 4)) == 0, about=[at(0, 7 - k, 4) for k in range(2)])
        step("the light goes; under packed ice one grows, by itself, to five", ticks=4000,
             action=lambda: (speed(0), clear(), lock.sync(), hung(0, "minecraft:packed_ice", 1), speed(RANDOM_TICK_SPEED)),
             until=lambda blocks: blocks.get(at(0, 3, 4), 0) != 0, about=[at(0, 7 - k, 4) for k in range(5)])
        step("...and no further", ticks=1500, about=[at(0, y, 4) for y in range(1, 8)])
        step("the light of day and no more: random ticks are over", lambda: speed(0), ticks=4, loose=True)
        step("the console clears the place", action=clear, ticks=6, loose=True)
        speed(rest_speed)

    section("conduit")
    if console and wanted():
        at = place(49)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        heart = at(0, 5, 6)

        def rings() -> None:
            for axis in range(3):
                for u in range(-2, 3):
                    for v in range(-2, 3):
                        if max(abs(u), abs(v)) == 2:
                            pos = list(heart)
                            pos[(axis + 1) % 3] += u
                            pos[(axis + 2) % 3] += v
                            setblock(tuple(pos), "minecraft:prismarine")

        step("a tank of glass full of water, a conduit in it: nothing", ticks=80, about=[],
             action=lambda: (fill(at(-4, 1, 2), at(4, 9, 10), "minecraft:glass"), fill(at(-3, 2, 3), at(3, 8, 9), "minecraft:water"),
                             setblock(heart, "minecraft:conduit")))
        step("three rings of prismarine about it: it wakes", rings, ticks=80, about=[])
        # (The reference world is peaceful, and nothing hostile lasts a tick in it: not for these eighty. The zombie
        # stands on the floor of the tank: one without a brain stays where it is put on a vanilla server, and here
        # it would sink to there.)
        step("a zombie that does nothing, in the water: hit at every look", ticks=80, about=[],
             action=lambda: (console("difficulty easy"), lock.sync(),
                             console(f"summon minecraft:zombie {heart[0] + 1.5} {heart[1] - 3} {heart[2] + 1.5} "
                                     "{NoAI:1b,PersistenceRequired:1b,Silent:1b}")))
        step("the zombie is taken away, and a stone set into the water about the conduit: it sleeps", ticks=80, about=[],
             action=lambda: (console("tp @e[type=minecraft:zombie] 0 -200 0"), console("difficulty peaceful"),
                             setblock((heart[0], heart[1] + 1, heart[2]), "minecraft:stone")))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-4, 1, 2), at(4, 9, 10), "minecraft:air")))
        speed(rest_speed)

    # ---- what lies on a block, hangs from one or clings to one (server/blocks/attached.cpp).
    section("attached")
    if console and wanted():
        at = place(50)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kWhiteCarpet", "kLadder", "kSnow", "kGlowLichen", "kResinClump", "kSculkVein", "kPaleHangingMoss", "kSporeBlossom",
               "kBoneMeal")
        step("B lays a carpet, and one against the side of a stone in the air: the first", ticks=4,
             action=lambda: (setblock(at(3, 2, 2), "minecraft:stone"), lock.sync(), b.select(0), b.use(at(2, 0, 2)),
                             against(at(3, 2, 2), WEST)))
        step("the ground goes from under the carpet", lambda: setblock(at(2, 0, 2), "minecraft:air"), ticks=4)
        step("B hangs a ladder on the north side of a stone, and tries one on the ground", ticks=4,
             action=lambda: (setblock(at(0, 1, 3), "minecraft:stone"), setblock(at(3, 2, 2), "minecraft:air"),
                             setblock(at(2, 0, 2), "minecraft:grass_block"), lock.sync(), b.select(1),
                             against(at(0, 1, 3), NORTH), b.use(at(1, 0, 3))))
        step("the stone goes: the ladder goes", lambda: setblock(at(0, 1, 3), "minecraft:air"), ticks=4)
        step("B lays nine layers of snow: eight", lambda: (b.select(2), [b.use(at(-2, 0, 2)) for _ in range(9)]), ticks=4)
        step("...and one beside it; the ground goes from under both", ticks=4,
             action=lambda: (b.use(at(-2, 0, 3)), lock.sync(), fill(at(-2, 0, 2), at(-2, 0, 3), "minecraft:air")))
        step("B puts lichen, resin and a vein on the ground, and lichen once more onto the lichen from the side of a stone", ticks=4,
             action=lambda: (fill(at(-2, 0, 2), at(-2, 0, 3), "minecraft:grass_block"), setblock(at(1, 1, 3), "minecraft:stone"),
                             lock.sync(), b.select(3), b.use(at(2, 0, 3)), against(at(1, 1, 3), EAST), b.select(4),
                             b.use(at(-1, 0, 3)), b.select(5), b.use(at(-2, 0, 3))))
        step("the ground goes from under the lichen: one face left; then the stone: none", ticks=4,
             action=lambda: (setblock(at(2, 0, 3), "minecraft:air"), lock.sync(), setblock(at(1, 1, 3), "minecraft:air")))
        step("the ground goes from under the resin and the vein", lambda: fill(at(-2, 0, 3), at(-1, 0, 3), "minecraft:air"), ticks=4)
        step("B hangs moss under a stone, more under that, and gives it bone meal", ticks=4,
             action=lambda: (setblock(at(2, 4, 3), "minecraft:stone"), fill(at(-2, 0, 3), at(2, 0, 3), "minecraft:grass_block"),
                             lock.sync(), b.select(6), b.use(at(2, 4, 3), face=0, cursor=(0.5, 0.0, 0.5)),
                             b.use(at(2, 3, 3), face=0, cursor=(0.5, 0.0, 0.5)), b.select(8), against(at(2, 3, 3), NORTH)))
        step("the stone goes: the moss goes, a tick on", lambda: setblock(at(2, 4, 3), "minecraft:air"), ticks=6)
        step("B hangs a spore blossom under a stone; the stone goes", ticks=4,
             action=lambda: (setblock(at(-2, 3, 3), "minecraft:stone"), lock.sync(), b.select(7),
                             b.use(at(-2, 3, 3), face=0, cursor=(0.5, 0.0, 0.5)), lock.sync(),
                             setblock(at(-2, 3, 3), "minecraft:air")))
        hotbar("kIronShovel", "kPaleMossCarpet", "kScaffolding", "kDirtPath", "kBoneMeal")
        step("a shovel on the grass: a path; a stone on it: dirt, a tick on", ticks=6,
             action=lambda: (b.select(0), b.use(at(0, 0, 4)), lock.sync(), setblock(at(0, 1, 4), "minecraft:stone")))
        step("B lays a path under a stone: dirt; and one in the open", ticks=4,
             action=lambda: (setblock(at(1, 1, 5), "minecraft:stone"), setblock(at(1, 0, 5), "minecraft:air"),
                             setblock(at(-1, 0, 5), "minecraft:air"), lock.sync(), b.select(3),
                             b.use(at(1, -1, 5)), b.use(at(-1, -1, 5))))
        step("B lays a pale moss carpet in the open: no sides, nothing above", lambda: (b.select(1), b.use(at(3, 0, 2))), ticks=4)
        step("the console sets one beside a stone, and B gives it bone meal: the carpet above, with its side", ticks=4,
             action=lambda: (fill(at(-3, 1, 2), at(-3, 2, 2), "minecraft:stone"), setblock(at(-2, 1, 2), "minecraft:pale_moss_carpet"),
                             lock.sync(), b.select(4), b.use(at(-2, 1, 2))))
        step("the stones go: the sides go, and the carpet above", lambda: fill(at(-3, 1, 2), at(-3, 2, 2), "minecraft:air"), ticks=4)
        step("the console clears the place", ticks=6,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        step("B stands scaffolding on the ground, one on it from its side, and two out from its top", ticks=4,
             action=lambda: (b.select(2), b.use(at(0, 0, 3)), against(at(0, 1, 3), WEST), b.use(at(0, 2, 3)), b.use(at(0, 2, 3))))
        step("the foot goes: what nothing holds breaks, piece by piece", lambda: setblock(at(0, 1, 3), "minecraft:air"), ticks=24)
        step("the console sets scaffolding into the air: it falls, and stands", ticks=30,
             action=lambda: setblock(at(2, 5, 3), "minecraft:scaffolding"))
        step("the console clears the place", ticks=6,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- candles, and a candle on a cake (server/blocks/candles.cpp).
    section("candles")
    if console and wanted():
        at = place(51)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kCandle", "kFlintAndSteel", "kFireCharge", "kRedCandle", "kCake")
        b.give(36 + 8, None)                                    # (an empty hand)
        step("B sets five candles in one place: four", lambda: (b.select(0), [b.use(at(0, 0, 3)) for _ in range(5)]), ticks=4)
        step("flint and steel lights them", lambda: (b.select(1), b.use(at(0, 1, 3))), ticks=4)
        step("...and again: nothing", lambda: b.use(at(0, 1, 3)), ticks=4)
        step("an empty hand puts them out", lambda: (b.select(8), b.use(at(0, 1, 3))), ticks=4)
        step("a fire charge lights them", lambda: (b.select(2), b.use(at(0, 1, 3))), ticks=4)
        step("water beside them: it flows in, and they are out", lambda: setblock(at(1, 1, 3), "minecraft:water"), ticks=12)
        step("flint and steel on wet candles: nothing", lambda: (b.select(1), b.use(at(0, 1, 3))), ticks=4)
        step("the water goes; the ground goes from under the candles: they stay", ticks=12,
             action=lambda: (setblock(at(1, 1, 3), "minecraft:air"), lock.sync(), setblock(at(0, 0, 3), "minecraft:air")))
        step("B sets a cake and puts a red candle on it", lambda: (b.select(4), b.use(at(2, 0, 3)), b.select(3), b.use(at(2, 1, 3))), ticks=4)
        step("flint and steel lights it; an empty hand on the candle puts it out", ticks=4,
             action=lambda: (b.select(1), b.use(at(2, 1, 3)), lock.sync(), b.select(8), b.use(at(2, 1, 3), cursor=(0.5, 0.9, 0.5))))
        step("a fire charge lights it; an empty hand on the cake eats it, and the candle falls off", ticks=6,
             action=lambda: (b.select(2), b.use(at(2, 1, 3)), lock.sync(), b.select(8),
                             b.use(at(2, 1, 3), face=NORTH, cursor=(0.5, 0.25, 0.0))))
        step("a candle on what is left of the cake: no candle cake", lambda: (b.select(3), b.use(at(2, 1, 3))), ticks=4)
        step("the console sets a candle cake; the ground goes from under it", ticks=6,
             action=lambda: (setblock(at(-2, 1, 3), "minecraft:candle_cake"), lock.sync(), setblock(at(-2, 0, 3), "minecraft:air")))
        step("the console clears the place", ticks=6,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- what answers a click (server/blocks/clicked.cpp). (The dragon's egg goes where chance takes it: not here.)
    section("clicked")
    if console and wanted():
        at = place(52)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kComposter", "kPumpkinPie", "kRedstoneOre", "kRespawnAnchor", "kGlowstone", "kEndPortalFrame", "kLight", "kStick")
        b.give(36 + 8, None)                                    # (an empty hand)
        step("B sets a composter and puts seven pies in: full", lambda: (b.select(0), b.use(at(0, 0, 3)), b.select(1),
                                                                         [b.use(at(0, 1, 3)) for _ in range(7)]), ticks=4)
        step("an eighth: nothing; a second later it is ready", lambda: b.use(at(0, 1, 3)), ticks=24)
        step("a click takes the bone meal", lambda: b.use(at(0, 1, 3)), ticks=4, chance=True)
        step("a stick into it: nothing", lambda: (b.select(7), b.use(at(0, 1, 3))), ticks=4)
        step("B sets redstone ore, and clicks it with a stick: lit", ticks=4,
             action=lambda: (b.select(2), b.use(at(2, 0, 3)), lock.sync(), b.select(7), b.use(at(2, 1, 3))))
        step("...with ore in hand: lit, and the ore placed", ticks=4,
             action=lambda: (setblock(at(2, 1, 3), "minecraft:redstone_ore"), lock.sync(), b.select(2), b.use(at(2, 1, 3))))
        step("B sets a portal frame and a light", lambda: (b.select(5), b.use(at(-2, 0, 3)), b.select(6), b.use(at(-3, 0, 3))), ticks=4)
        step("B sets an anchor and charges it four times", ticks=4,
             action=lambda: (b.select(3), b.use(at(-1, 0, 4)), b.select(4), [b.use(at(-1, 1, 4)) for _ in range(4)]))
        step("water beside it, and a click with an empty hand: it blows up, and breaks nothing", ticks=8, loose=True,
             action=lambda: (setblock(at(-2, 1, 4), "minecraft:water"), lock.sync(), b.select(8), b.use(at(-1, 1, 4))))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- heads and banners (server/blocks/heads.cpp), the shelf mushroom, infested deepslate.
    section("heads")
    if console and wanted():
        at = place(62)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kSkeletonSkull", "kPlayerHead", "kStone", "kShelfMushroom", "kBoneMeal", "kWitherSkeletonSkull", "kInfestedDeepslate")
        b.give(36 + 7, "kWhiteBanner", 16)
        idle(3)
        clear = lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                         fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block"))
        step("B stands a skull on the ground, and puts one against the north side of a stone", ticks=4, shown=True,
             action=lambda: (setblock(at(2, 1, 4), "minecraft:stone"), lock.sync(), b.select(0), b.use(at(0, 0, 3)),
                             against(at(2, 1, 4), NORTH)))
        step("a block of redstone beside the one that stands: powered; it goes: not", ticks=4, shown=True,
             action=lambda: (setblock(at(1, 1, 3), "minecraft:redstone_block"), lock.sync(), setblock(at(1, 1, 3), "minecraft:air")))
        step("B looks east and stands a player's head beside it", ticks=4, shown=True,
             action=lambda: (b.look(-90.0, 0.0), b.select(1), b.use(at(-1, 0, 3)), b.look(0.0, 0.0)))
        step("the console sets a head that is somebody's, with a sound and a name, on a note block", ticks=4, shown=True,
             action=lambda: (setblock(at(-3, 0, 3), "minecraft:note_block"), lock.sync(), setblock(
                 at(-3, 1, 3), 'minecraft:player_head{profile:{name:"Notch"},note_block_sound:"minecraft:entity.pig.ambient",'
                               'custom_name:"Bob"}')))
        step("a signal reaches the note block: the head's sound", lambda: setblock(at(-3, 0, 4), "minecraft:redstone_block"),
             ticks=4, shown=True)
        step("the head is destroyed: it drops as what it was", lambda: setblock(at(-3, 1, 3), "minecraft:air destroy"), ticks=4,
             shown=True)
        step("...and one that is a creeper's, with a name: the name alone", ticks=4, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"),
                             setblock(at(-3, 1, 3), 'minecraft:creeper_head{custom_name:"Hiss",note_block_sound:"minecraft:entity.pig.ambient"}'),
                             lock.sync(), setblock(at(-3, 1, 3), "minecraft:air destroy")))
        step("the console clears the place", action=clear, ticks=6)
        step("B stands a banner on the ground, and hangs one on the north side of a stone", ticks=4, shown=True,
             action=lambda: (setblock(at(2, 1, 4), "minecraft:stone"), lock.sync(), b.select(7), b.use(at(0, 0, 3)),
                             against(at(2, 1, 4), NORTH)))
        step("the ground goes from under the one, the stone from behind the other", ticks=4,
             action=lambda: (setblock(at(0, 0, 3), "minecraft:air"), lock.sync(), setblock(at(2, 1, 4), "minecraft:air")))
        step("the console sets a banner with a pattern and a name", ticks=4, shown=True, action=lambda: (
            console("kill @e[type=minecraft:item]"), setblock(at(0, 0, 3), "minecraft:grass_block"), lock.sync(), setblock(
                at(-2, 1, 3), 'minecraft:red_banner{patterns:[{pattern:"minecraft:creeper",color:"white"}],CustomName:"Flag"}')))
        step("...and destroys it: it drops as what it was", lambda: setblock(at(-2, 1, 3), "minecraft:air destroy"), ticks=4,
             shown=True)
        step("the console clears the place", action=clear, ticks=6)
        step("B hangs a shelf mushroom on the north side of a stone, tries one on the ground, and gives the first bone meal twice",
             ticks=4, action=lambda: (setblock(at(2, 1, 4), "minecraft:stone"), lock.sync(), b.select(3), against(at(2, 1, 4), NORTH),
                                      b.use(at(0, 0, 3)), b.select(4), b.use(at(2, 1, 3)), b.use(at(2, 1, 3))))
        step("the stone goes: the mushroom goes, as two", lambda: setblock(at(2, 1, 4), "minecraft:air"), ticks=4)
        step("B puts infested deepslate on the ground and against the north side of a stone", ticks=4,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(2, 1, 4), "minecraft:stone"), lock.sync(),
                             b.select(6), b.use(at(0, 0, 3)), against(at(2, 1, 4), NORTH)))
        step("the console clears the place", action=clear, ticks=6)
        console("difficulty easy")
        step("a T of soul sand, two skulls on it by the console, and the third: nothing", ticks=4, shown=True,
             action=lambda: (setblock(at(0, 1, 4), "minecraft:soul_sand"), fill(at(-1, 2, 4), at(1, 2, 4), "minecraft:soul_sand"),
                             fill(at(-1, 3, 4), at(1, 3, 4), "minecraft:wither_skeleton_skull")))
        step("B takes the third away and puts it there by hand: a wither", ticks=2, shown=True,
             action=lambda: (setblock(at(1, 3, 4), "minecraft:air"), lock.sync(), b.select(5), b.use(at(1, 2, 4))))
        step("the console takes it away", lambda: console("tp @e[type=minecraft:wither] ~ -200 ~"), ticks=4, loose=True)
        step("the console clears the place", action=clear, ticks=6, loose=True)
        speed(rest_speed)

    # ---- eggs (server/blocks/eggs.cpp). When a turtle's egg cracks is a random tick, and how long the others take is
    # drawn: what comes of them is compared, not when.
    section("eggs")
    if console and wanted():
        at = place(63)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kTurtleEgg", "kSnifferEgg")
        b.give(36 + 8, None)
        AIR_ = 0
        gone = lambda *where: (lambda blocks: all(blocks.get(p) == AIR_ for p in where))
        step("B sets five turtle eggs in one place: four", lambda: (b.select(0), [b.use(at(0, 0, 3)) for _ in range(5)]), ticks=4)
        step("the console sets three on sand: seen to settle", ticks=4,
             action=lambda: (console("time set 6000"), setblock(at(2, 0, 3), "minecraft:sand"), lock.sync(),
                             setblock(at(2, 1, 3), "minecraft:turtle_egg[eggs=3]")))
        step("before dawn, with random ticks: they crack, and are three small turtles", ticks=400, shown=True, about=[at(2, 1, 3)],
             until=gone(at(2, 1, 3)), action=lambda: (console("time set 21100"), speed(RANDOM_TICK_SPEED)))
        step("the console takes them away", ticks=4, loose=True,
             action=lambda: (speed(0), console("time set 6000"), console("tp @e[type=minecraft:turtle] ~ -200 ~")))
        step("a sniffer's egg on moss, and frogspawn on water: seen to be glad of the moss", ticks=4,
             action=lambda: (setblock(at(-2, 0, 3), "minecraft:moss_block"), setblock(at(-2, 1, 3), "minecraft:sniffer_egg"),
                             setblock(at(-2, 0, 5), "minecraft:water"), setblock(at(-2, 1, 5), "minecraft:frogspawn")))
        step("...in time: a small sniffer, and tadpoles in the water", ticks=1200, shown=True, about=[at(-2, 1, 3), at(-2, 1, 5)],
             until=gone(at(-2, 1, 3), at(-2, 1, 5)), action=lambda: lock.run(12000))
        step("frogspawn on water again; the water becomes stone: gone", ticks=4,
             action=lambda: (console("tp @e[type=minecraft:sniffer] ~ -200 ~"), console("tp @e[type=minecraft:tadpole] ~ -200 ~"),
                             setblock(at(-2, 0, 5), "minecraft:water"), setblock(at(-2, 1, 5), "minecraft:frogspawn"), lock.sync(),
                             setblock(at(-2, 0, 5), "minecraft:stone")))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- shelves (server/blocks/shelves.cpp): three stacks that are seen - what the bots are shown of them is compared.
    section("shelves")
    if console and wanted():
        at = place(64)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kOakShelf", "kDiamond", "kStick")
        for slot in range(3, 9):
            b.give(36 + slot, None)
        b.give(36 + 1, "kDiamond", 5)      # (few enough to spill as one stack: Containers.dropItemStack draws how it splits more)
        b.give(36 + 2, "kStick", 7)
        b.give(36 + 8, "kApple", 2)
        idle(3)
        front = lambda pos, third: b.use(pos, face=NORTH, cursor=(0.9 - 0.4 * third, 0.5, 0.7))
        shelf = at(0, 1, 3)
        step("a comparator and dust behind where the shelf will be; B puts a shelf on the ground", ticks=4, shown=True,
             action=lambda: (setblock(at(0, 1, 5), "minecraft:redstone_wire"), setblock(at(0, 1, 4), "minecraft:comparator[facing=north]"),
                             lock.sync(), b.select(0), b.use(at(0, 0, 3))))
        step("B puts diamonds on its left third", lambda: (b.select(1), front(shelf, 0)), ticks=6, shown=True)
        step("...and sticks on its right one", lambda: (b.select(2), front(shelf, 2)), ticks=6, shown=True)
        step("an empty hand takes the diamonds, and takes nothing off the middle", ticks=6, shown=True,
             action=lambda: (b.select(3), front(shelf, 0), front(shelf, 1)))
        step("the diamonds it holds now for the sticks: a swap", lambda: front(shelf, 2), ticks=6, shown=True)
        step("a click on its top, and one of the off hand: nothing", ticks=4, shown=True,
             action=lambda: (b.select(2), b.use(shelf, face=1, cursor=(0.5, 1.0, 0.7)),
                             b.use(shelf, face=NORTH, hand=1, cursor=(0.5, 0.5, 0.7))))
        step("a hopper over it with two apples: they come onto the shelf", ticks=20, shown=True,
             action=lambda: setblock(at(0, 2, 3), 'minecraft:hopper{Items:[{Slot:0b,id:"minecraft:apple",count:2}]}'))
        step("the hopper goes, and the shelf is destroyed: it spills", ticks=4, shown=True,
             action=lambda: (setblock(at(0, 2, 3), "minecraft:air"), lock.sync(), console("kill @e[type=minecraft:item]"), lock.sync(),
                             setblock(shelf, "minecraft:air destroy")))
        clear = lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                         fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block"))
        step("the console clears the place", action=clear, ticks=6)
        row = [at(-1, 1, 3), at(0, 1, 3), at(1, 1, 3)]
        under = lambda pos: (pos[0], pos[1] - 1, pos[2])
        step("four shelves in a row", lambda: fill(at(-2, 1, 3), at(1, 1, 3), "minecraft:oak_shelf"), ticks=3, shown=True)
        step("a block of redstone under the second from the east: powered", ticks=3,
             action=lambda: setblock(under(row[1]), "minecraft:redstone_block"))
        step("...under the one east of it: the two are joined", lambda: setblock(under(row[2]), "minecraft:redstone_block"), ticks=3)
        step("...under the one west of it: three", lambda: setblock(under(row[0]), "minecraft:redstone_block"), ticks=3)
        step("...under the fourth: it stays by itself", lambda: setblock(at(-2, 0, 3), "minecraft:redstone_block"), ticks=3)
        step("B clicks the middle of the three: the row for its hotbar", lambda: (b.select(4), front(row[1], 1)), ticks=4, shown=True)
        step("...and the eastern one: the hotbar is back", lambda: front(row[2], 0), ticks=4, shown=True)
        step("...and the fourth: its own three, for the last three of the hotbar", lambda: front(at(-2, 1, 3), 2), ticks=4,
             shown=True)
        step("the middle one loses its signal: no row", lambda: setblock(under(row[1]), "minecraft:stone"), ticks=3)
        step("...has it again: the three, joined - not the fourth", lambda: setblock(under(row[1]), "minecraft:redstone_block"),
             ticks=3)
        step("the middle one is set to air: the two are by themselves, and it spilled nothing",
             lambda: setblock(row[1], "minecraft:air"), ticks=3)
        step("B puts a shelf where it was, by hand: powered as it is placed, and joined", ticks=4, shown=True,
             action=lambda: (b.select(0), b.use(under(row[1]))))
        step("one that faces the other way, powered, east of them: not joined", ticks=3, action=lambda: (
            setblock(at(2, 1, 3), "minecraft:oak_shelf[facing=south]"), lock.sync(), setblock(at(2, 0, 3), "minecraft:redstone_block")))
        step("the console clears the place", action=clear, ticks=6)
        step("the console sets one with a tag: a stack in the middle, one beyond its three, lying at the bottom, a name",
             ticks=3, shown=True, action=lambda: setblock(
                 at(0, 1, 3), 'minecraft:spruce_shelf{Items:[{Slot:1b,id:"minecraft:apple",count:2},{Slot:5b,id:"minecraft:stone",'
                              'count:1}],align_items_to_bottom:1b,CustomName:"no"}'))
        step("B sets a shelf into water: waterlogged", ticks=4, shown=True,
             action=lambda: (setblock(at(2, 0, 3), "minecraft:water"), lock.sync(), b.select(0), b.use(at(2, -1, 3))))
        step("the console clears the place", action=clear, ticks=6)
        speed(rest_speed)

    # ---- redstone. Mostly by the console: a block a command sets is told nothing itself, its neighbours are - so
    # what reads a signal stands before what gives it. Tick by tick, on the same blocks of both worlds: the order
    # dust tells its neighbours in is by where they are.
    if console:
        def sets(*blocks) -> None:
            for pos, what in blocks:
                setblock(pos, "minecraft:" + what)

        section("wire")
        at = place(53)
        step("lamps, then a block of redstone and a row of dust that ends at one of them", ticks=6,
             action=lambda: sets((at(3, 1, 3), "redstone_lamp"), (at(0, 1, 4), "redstone_lamp"), (at(-1, 0, 4), "redstone_lamp"),
                                 (at(-3, 1, 3), "redstone_block"), (at(-2, 1, 3), "redstone_wire"), (at(-1, 1, 3), "redstone_wire"),
                                 (at(0, 1, 3), "redstone_wire"), (at(1, 1, 3), "redstone_wire"), (at(2, 1, 3), "redstone_wire")))
        step("a branch south, up a stone and down again", ticks=6,
             action=lambda: sets((at(1, 1, 5), "stone"), (at(1, 1, 4), "redstone_wire"), (at(1, 2, 5), "redstone_wire"),
                                 (at(1, 1, 6), "redstone_wire"), (at(2, 1, 6), "redstone_lamp")))
        step("a stone over the piece before the step: the way up is cut", lambda: sets((at(1, 2, 4), "stone")), ticks=8)
        step("...and open again", lambda: sets((at(1, 2, 4), "air")), ticks=8)
        step("the source goes", lambda: sets((at(-3, 1, 3), "air")), ticks=10)
        step("...and comes back", lambda: sets((at(-3, 1, 3), "redstone_block")), ticks=6)
        step("B clicks a single piece of dust twice: a dot, a cross", ticks=6,
             action=lambda: (sets((at(-3, 1, 6), "redstone_wire")), lock.sync(), b.select(8), b.use(at(-3, 1, 6)), lock.sync(),
                             b.use(at(-3, 1, 6))))
        step("the stone under the step goes: the dust on it breaks", lambda: sets((at(1, 1, 5), "air")), ticks=8)
        # Sixteen pieces: the last is dark. And two pistons that face one place, set off by one row of dust: which
        # of them hears first is which goes out.
        step("a long row, and pistons at its end that face each other", ticks=6,
             action=lambda: (fill(at(-7, 1, 8), at(8, 1, 8), "minecraft:redstone_wire"),
                             sets((at(8, 1, 7), "piston[facing=east]"), (at(10, 1, 7), "piston[facing=west]"),
                                  (at(9, 1, 8), "redstone_wire"), (at(10, 1, 8), "redstone_wire"))))
        step("a block of redstone at its far end... too far", lambda: sets((at(-8, 1, 8), "redstone_block")), ticks=8)
        step("...and one beside its last pieces", lambda: sets((at(9, 1, 9), "redstone_block")), ticks=8)
        step("that one goes", lambda: sets((at(9, 1, 9), "air")), ticks=8)
        step("a second pair, north and south of the dust", ticks=6,
             action=lambda: sets((at(4, 1, 7), "sticky_piston[facing=up]"), (at(4, 1, 9), "sticky_piston[facing=up]"),
                                 (at(4, 3, 7), "stone"), (at(4, 3, 9), "stone")))
        step("the near source again", lambda: sets((at(9, 1, 9), "redstone_block")), ticks=8)
        step("...and gone", lambda: sets((at(9, 1, 9), "air")), ticks=10)
        step("the console clears the place", ticks=6,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-8, 1, 1), at(12, 4, 10), "minecraft:air"),
                             fill(at(-8, 0, 1), at(12, 0, 10), "minecraft:grass_block")))

        section("diodes")
        at = place(54)
        step("a torch on a stone, lamps over it and beside it", ticks=6,
             action=lambda: sets((at(0, 1, 3), "stone"), (at(0, 3, 3), "redstone_lamp"), (at(1, 2, 3), "redstone_lamp"),
                                 (at(0, 2, 3), "redstone_torch"), (at(0, 1, 2), "lever[face=wall,facing=north]")))
        step("B pulls the lever on the stone", lambda: (b.select(8), b.use(at(0, 1, 2))), ticks=10)
        step("...and back", lambda: b.use(at(0, 1, 2)), ticks=10)
        step("a torch on the wall of a block of redstone: off", lambda: sets((at(-2, 1, 3), "redstone_block"), (at(-2, 1, 4), "redstone_wall_torch[facing=south]")), ticks=6)
        # A clock of one torch: it burns out.
        step("a torch that powers its own block, by dust", ticks=60,
             action=lambda: sets((at(3, 1, 5), "stone"), (at(3, 2, 5), "redstone_wire"), (at(4, 1, 5), "redstone_wall_torch[facing=east]"),
                                 (at(4, 2, 5), "stone"), (at(4, 3, 5), "redstone_wire")))
        step("...taken away", lambda: fill(at(3, 1, 5), at(4, 3, 5), "minecraft:air"), ticks=6)
        step("repeaters of every delay behind one block of redstone, a lamp before each", ticks=14,
             action=lambda: (sets(*[((at(-3 + i, 1, 8), "redstone_lamp")) for i in range(4)],
                                  *[((at(-3 + i, 1, 7), f"repeater[facing=north,delay={i + 1}]")) for i in range(4)]),
                             fill(at(-3, 1, 6), at(0, 1, 6), "minecraft:redstone_block")))
        step("the blocks go", lambda: fill(at(-3, 1, 6), at(0, 1, 6), "minecraft:air"), ticks=14)
        step("a pulse of two ticks into the slowest: it is stretched", ticks=2, action=lambda: sets((at(0, 1, 6), "redstone_block")))
        step("...the pulse ends", lambda: sets((at(0, 1, 6), "air")), ticks=20)
        step("a repeater that points into the side of the first: locked while it is on", ticks=8,
             action=lambda: sets((at(-4, 1, 7), "repeater[facing=west]"), (at(-5, 1, 7), "redstone_block")))
        step("the first one's source comes: it stays off", lambda: sets((at(-3, 1, 6), "redstone_block")), ticks=8)
        step("the lock goes: now it turns on", lambda: sets((at(-5, 1, 7), "air")), ticks=10)
        step("B clicks the first repeater: the next delay", lambda: b.use(at(-3, 1, 7)), ticks=4)
        step("an observer that looks at a lamp, dust behind it", ticks=8,
             action=lambda: sets((at(3, 1, 8), "redstone_lamp"), (at(5, 1, 8), "redstone_wire"), (at(4, 1, 8), "observer[facing=west]")))
        step("the lamp is lit: the observer sees it", lambda: sets((at(3, 1, 9), "redstone_block")), ticks=10)
        step("...and sees it go out", lambda: sets((at(3, 1, 9), "air")), ticks=14)
        step("the console clears the place", ticks=6,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-6, 1, 1), at(6, 4, 10), "minecraft:air")))

        section("comparator")
        at = place(55)
        full = ",".join('{Slot:%db,id:"minecraft:dirt",count:64}' % i for i in range(3))
        step("a comparator behind a furnace with one stack, dust before it", ticks=8,
             action=lambda: sets((at(-2, 1, 3), 'furnace{Items:[{Slot:0b,id:"minecraft:dirt",count:64}]}'),
                                 (at(-1, 1, 3), "comparator[facing=west]"), (at(0, 1, 3), "redstone_wire")))
        step("...and one behind a stone behind a full furnace", ticks=8,
             action=lambda: sets((at(-2, 1, 5), "furnace{Items:[" + full + "]}"), (at(-1, 1, 5), "stone"),
                                 (at(0, 1, 5), "comparator[facing=west]"), (at(1, 1, 5), "redstone_wire")))
        step("a block of redstone at the side of the second", lambda: sets((at(0, 1, 6), "redstone_block")), ticks=8)
        step("B clicks it: it subtracts", lambda: (b.select(8), b.use(at(0, 1, 5))), ticks=8)
        step("the block at its side goes", lambda: sets((at(0, 1, 6), "air")), ticks=8)
        step("a comparator behind a cake, a composter and a block of redstone", ticks=8,
             action=lambda: sets((at(3, 1, 3), "cake[bites=2]"), (at(4, 1, 3), "comparator[facing=west]"), (at(5, 1, 3), "redstone_wire"),
                                 (at(3, 1, 5), "composter[level=5]"), (at(4, 1, 5), "comparator[facing=west]"), (at(5, 1, 5), "redstone_wire"),
                                 (at(3, 1, 7), "redstone_block"), (at(4, 1, 7), "comparator[facing=west]"), (at(5, 1, 7), "redstone_wire")))
        step("the furnace goes: the comparator that read it is dark", lambda: sets((at(-2, 1, 3), "air")), ticks=8)
        step("the console clears the place", ticks=6,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-4, 1, 1), at(6, 3, 8), "minecraft:air")))

        section("switches")
        at = place(56)
        hotbar("kLever", "kStoneButton", "kOakButton", "kRedstoneLamp", "kStone", "kNoteBlock", "kCopperBulb", "kDaylightDetector")
        step("B builds a lamp and puts a lever on top of it, a stone button on its west and a wooden one on its east", ticks=6,
             action=lambda: (b.select(3), b.use(at(0, 0, 3)), b.select(0), b.use(at(0, 1, 3)), b.select(1), against(at(0, 1, 3), WEST),
                             b.select(2), against(at(0, 1, 3), EAST)))
        step("B pulls the lever", lambda: (b.select(8), b.use(at(0, 2, 3))), ticks=6)
        step("...and back", lambda: b.use(at(0, 2, 3)), ticks=8)
        step("B presses the stone button", lambda: b.use(at(-1, 1, 3)), ticks=30)
        step("B presses the wooden one", lambda: b.use(at(1, 1, 3)), ticks=40)
        step("B puts a lever under a stone, and one on its south side", ticks=6,
             action=lambda: (b.select(4), b.use(at(3, 0, 3)), b.use(at(3, 1, 3)), b.dig(at(3, 1, 3)), lock.sync(), b.select(0),
                             b.use(at(3, 2, 3), face=0, cursor=(0.5, 0.0, 0.5)), against(at(3, 2, 3), SOUTH)))
        step("B breaks the lamp: what was on it goes", lambda: b.dig(at(0, 1, 3)), ticks=8)
        step("B places a note block and a block of redstone beside it", ticks=6,
             action=lambda: (b.select(5), b.use(at(-3, 0, 3)), lock.sync(), sets((at(-4, 1, 3), "redstone_block"))))
        step("B tunes it twice, and hits it", lambda: (b.select(8), b.use(at(-3, 1, 3)), lock.sync(), b.use(at(-3, 1, 3)), lock.sync(),
                                                       b.dig(at(-3, 1, 3))), ticks=6)
        step("a stone under a second one: a drum", lambda: sets((at(-3, 1, 5), "stone"), (at(-3, 2, 5), "note_block"), (at(-4, 2, 5), "redstone_block")), ticks=6)
        step("a copper bulb, and a signal three times", ticks=4, action=lambda: sets((at(2, 1, 6), "copper_bulb"), (at(3, 1, 6), "redstone_block")))
        step("...off", lambda: sets((at(3, 1, 6), "air")), ticks=4)
        step("...on", lambda: sets((at(3, 1, 6), "redstone_block")), ticks=4)
        step("the console clears the place", ticks=6,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 3, 8), "minecraft:air")))

        section("detectors")
        at = place(57)
        item = '{Item:{id:"minecraft:stone",count:1}}'
        step("three plates, each with a lamp", ticks=4,
             action=lambda: sets((at(-2, 1, 4), "redstone_lamp"), (at(0, 1, 4), "redstone_lamp"), (at(2, 1, 4), "redstone_lamp"),
                                 (at(-2, 1, 3), "oak_pressure_plate"), (at(0, 1, 3), "stone_pressure_plate"),
                                 (at(2, 1, 3), "light_weighted_pressure_plate")))
        step("an item falls on each", ticks=30,
             action=lambda: [console("summon item {} {} {} {}".format(at(x, 0, 0)[0] + 0.5, at(0, 2, 0)[1] + 0.5, at(0, 0, 3)[2] + 0.5, item)) for x in (-2, 0, 2)])
        step("an armor stand on the stone one and on the weighted one", ticks=30,
             action=lambda: [console("summon armor_stand {} {} {}".format(at(x, 0, 0)[0] + 0.5, at(0, 1, 0)[1], at(0, 0, 3)[2] + 0.5)) for x in (0, 2)])
        step("all of them gone", lambda: console("kill @e[type=!minecraft:player]"), ticks=40)
        step("string between two hooks", ticks=6,
             action=lambda: sets((at(-3, 1, 6), "stone"), (at(2, 1, 6), "stone"), (at(2, 1, 7), "redstone_lamp"),
                                 (at(-2, 1, 6), "tripwire_hook[facing=east]"), (at(1, 1, 6), "tripwire_hook[facing=west]"),
                                 (at(-1, 1, 6), "tripwire"), (at(0, 1, 6), "tripwire")))
        step("an item on the string", ticks=20,
             action=lambda: console("summon item {} {} {} {}".format(at(-1, 0, 0)[0] + 0.5, at(0, 1, 0)[1] + 0.3, at(0, 0, 6)[2] + 0.5, item)))
        step("...gone", lambda: console("kill @e[type=minecraft:item]"), ticks=24)
        step("a piece of the string is taken away", lambda: sets((at(-1, 1, 6), "air")), ticks=24)
        # (It looks every twentieth tick of the game's time, which is no two servers' the same: what it comes to is
        # compared, not when.)
        step("a daylight detector at noon", ticks=60, about=[at(4, 1, 6)],
             action=lambda: (console("time set noon"), sets((at(4, 1, 6), "daylight_detector"))))
        step("...in the evening", lambda: console("time set 12500"), ticks=60, about=[at(4, 1, 6)])
        step("...at midnight", lambda: console("time set midnight"), ticks=60, about=[at(4, 1, 6)])
        step("...in the morning", lambda: console("time set 23500"), ticks=60, about=[at(4, 1, 6)])
        step("the console clears the place", ticks=6,
             action=lambda: (console("time set noon"), console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 3, 8), "minecraft:air")))

        section("pistons")
        at = place(58)
        step("a piston with a stone before it, and a sticky one", ticks=4,
             action=lambda: sets((at(-3, 1, 3), "piston[facing=east]"), (at(-2, 1, 3), "stone"),
                                 (at(-3, 1, 6), "sticky_piston[facing=east]"), (at(-2, 1, 6), "stone")))
        step("a signal to both", lambda: sets((at(-3, 1, 4), "redstone_block"), (at(-3, 1, 7), "redstone_block")), ticks=8)
        step("...and away", lambda: sets((at(-3, 1, 4), "air"), (at(-3, 1, 7), "air")), ticks=8)
        step("a pulse of one tick: the sticky one leaves its block", ticks=1, action=lambda: sets((at(-3, 1, 7), "redstone_block")))
        step("...the pulse ends", lambda: sets((at(-3, 1, 7), "air")), ticks=10)
        step("twelve stones before one piston, thirteen before another", ticks=4,
             action=lambda: (sets((at(-6, 2, 9), "piston[facing=east]"), (at(-6, 4, 9), "piston[facing=east]")),
                             fill(at(-5, 2, 9), at(6, 2, 9), "minecraft:stone"), fill(at(-5, 4, 9), at(7, 4, 9), "minecraft:stone")))
        step("a signal to both", lambda: sets((at(-6, 3, 9), "redstone_block")), ticks=8)
        step("what a piston breaks, what it does not move, what it moves", ticks=4,
             action=lambda: sets((at(2, 1, 3), "piston[facing=south]"), (at(2, 1, 4), "dandelion"),
                                 (at(4, 1, 3), "piston[facing=south]"), (at(4, 1, 4), "obsidian"),
                                 (at(6, 1, 3), "piston[facing=south]"), (at(6, 1, 4), "furnace"),
                                 (at(8, 1, 3), "piston[facing=south]"), (at(8, 1, 4), "redstone_lamp"), (at(8, 1, 6), "redstone_block")))
        step("a signal to the four", lambda: fill(at(2, 2, 3), at(8, 2, 3), "minecraft:redstone_block"), ticks=8)
        step("a sticky piston with slime: what clings to it comes along", ticks=4,
             action=lambda: sets((at(0, 1, 6), "sticky_piston[facing=up]"), (at(0, 2, 6), "slime_block"), (at(1, 2, 6), "stone"),
                                 (at(0, 3, 6), "stone"), (at(-1, 2, 6), "honey_block")))
        step("up", lambda: sets((at(0, 1, 7), "redstone_block")), ticks=8)
        step("down", lambda: sets((at(0, 1, 7), "air")), ticks=8)
        step("the console clears the place", ticks=6,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-7, 1, 1), at(10, 5, 10), "minecraft:air")))

        section("shulkers")
        at = place(65)
        if wanted():      # (one to a stack: a creative client may not make more of them)
            for slot, (item, count) in enumerate((("kShulkerBox", 1), ("kStone", 20), ("kRedShulkerBox", 1))):
                b.give(36 + slot, item, count)
            for slot in range(3, 9):
                b.give(36 + slot, None)
            idle(3)

        def item_at(x: float, y: float, z: float, stack: str = "minecraft:diamond") -> None:
            console(f'summon minecraft:item {x} {y} {z} {{Item:{{id:"{stack}",count:1}},PickupDelay:32767s}}')

        box = at(0, 1, 3)
        lid = lambda pos: b.use(pos, face=NORTH, cursor=(0.5, 0.5, 0.0))
        step("B puts a shulker box on the ground, and one against the north side of a stone", ticks=4, shown=True,
             action=lambda: (sets((at(2, 1, 4), "stone")), lock.sync(), b.select(0), b.use(at(0, 0, 3)),
                             b.select(2), against(at(2, 1, 4), NORTH)))
        step("a torch on its side, dust on its top, a rail on the other's", ticks=4,
             action=lambda: sets((at(1, 1, 3), "wall_torch[facing=east]"), (at(0, 2, 3), "redstone_wire"), (at(2, 2, 3), "rail")))
        step("a block before its lid, and B clicks it: shut", ticks=4, shown=True,
             action=lambda: (sets((at(0, 2, 3), "glass")), lock.sync(), lid(box)))
        step("the block goes, dust lies there again, and B opens it", ticks=14, shown=True,
             action=lambda: (sets((at(0, 2, 3), "redstone_wire")), lock.sync(), lid(box)))
        step("B shift-clicks its stone into it, and a shulker box - which does not go", ticks=3,
             action=lambda: (b.wclick(55, 0, QUICK_MOVE), b.wclick(56, 0, QUICK_MOVE)))
        step("B closes it", b.close, ticks=14, shown=True)
        step("B opens the one that lies on its side: the rail stays", lambda: b.use(at(2, 1, 3), face=1), ticks=14, shown=True)
        step("...and closes that", b.close, ticks=14, shown=True)
        stand = lambda x, y, z: console(f"summon minecraft:armor_stand {x} {y} {z}")
        step("an armor stand on the first, and B opens it: lifted", ticks=20, follow=True,
             action=lambda: (stand(box[0] + 0.5, box[1] + 1, box[2] + 0.5), lock.step(2), lid(box)))
        step("...and closes it: it comes down", b.close, ticks=20, follow=True)
        step("an armor stand before the lid of the other, and B opens it: pushed", ticks=20, follow=True,
             action=lambda: (console("kill @e[type=minecraft:armor_stand]"), lock.sync(), stand(box[0] + 2.5, box[1], box[2] - 0.25),
                             lock.step(2), b.use(at(2, 1, 3), face=1)))
        step("...and closes it again", b.close, ticks=20, follow=True)
        # (An item on the lid is lifted until the lid outruns it, and then is in the box's shape: thrown out of
        # it sideways, as far as is drawn - ItemEntity.tick, moveTowardsClosestSpace. That it is, is all there is to say.)
        step("an item on the first, and B opens it: thrown off, somewhere", ticks=24, chance=True,
             action=lambda: (console("kill @e[type=minecraft:armor_stand]"), lock.sync(),
                             item_at(box[0] + 0.5, box[1] + 1, box[2] + 0.5), lock.sync(), lid(box)))
        step("...and closes it under the item", b.close, ticks=14, chance=True)
        step("the console takes B onto the first box", ticks=4,
             action=lambda: (console("kill @e[type=minecraft:item]"), console(f"tp {name_b} {box[0] + 0.5} {box[1] + 1} {box[2] + 0.5}")))
        step("B opens the box it stands on: lifted", lambda: b.use(box, face=1), ticks=16, follow=True)
        step("...and closes it under itself", b.close, ticks=16, follow=True)
        step("the console takes B back", lambda: console(f"tp {name_b} {at(0, 0, 0)[0] + 0.5} {box[1]} {at(0, 0, 0)[2] + 0.5}"), ticks=4)
        step("a comparator behind the box", lambda: sets((at(-1, 1, 3), "comparator[facing=east]")), ticks=4)
        step("a hopper over it that holds a shulker box and 40 apples: the apples go in", ticks=340,
             action=lambda: sets((at(0, 2, 3), 'hopper{Items:[{Slot:0b,id:"minecraft:pink_shulker_box",count:1},'
                                               '{Slot:1b,id:"minecraft:apple",count:40}]}')))
        step("the hopper is destroyed: the shulker box it kept spills", lambda: setblock(at(0, 2, 3), "minecraft:air destroy"),
             ticks=6, shown=True)
        step("B breaks the box: it lies there with the stone and the apples in it",
             lambda: (console("kill @e[type=minecraft:item]"), lock.sync(), b.dig(box)), ticks=6, shown=True)
        step("...and the other, which is empty: nothing", lambda: b.dig(at(2, 1, 3)), ticks=6, shown=True)
        step("the console sets one with a tag and a name, and an empty one, and destroys both", ticks=6, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"),
                             sets((box, 'cyan_shulker_box[facing=east]{Items:[{Slot:3b,id:"minecraft:apple",count:2}],CustomName:"Box"}'),
                                  (at(2, 1, 3), "blue_shulker_box")),
                             lock.sync(), setblock(box, "minecraft:air destroy"), setblock(at(2, 1, 3), "minecraft:air destroy")))
        step("a piston pushes a block into one", ticks=8, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"),
                             sets((at(-3, 1, 5), "piston[facing=east]"), (at(-2, 1, 5), "stone"),
                                  (at(-1, 1, 5), 'shulker_box{Items:[{Slot:0b,id:"minecraft:apple",count:1}]}'),
                                  (at(-3, 1, 6), "redstone_block"))))
        step("a dispenser with a box that holds apples, one over a hole, and one before a stone", ticks=4,
             action=lambda: (console("kill @e[type=minecraft:item]"),
                             sets((at(2, 1, 5), 'dispenser[facing=east]{Items:[{Slot:0b,id:"minecraft:lime_shulker_box",count:1,'
                                                'components:{"minecraft:container":[{slot:5,item:{id:"minecraft:apple",count:3}}]}}]}'),
                                  (at(2, 3, 5), 'dispenser[facing=east]{Items:[{Slot:0b,id:"minecraft:pink_shulker_box",count:1}]}'),
                                  (at(2, 1, 7), 'dispenser[facing=east]{Items:[{Slot:0b,id:"minecraft:gray_shulker_box",count:1}]}'),
                                  (at(3, 1, 7), "stone"))))
        step("a signal to the three", ticks=8, shown=True,
             action=lambda: sets((at(2, 2, 5), "redstone_block"), (at(2, 1, 8), "redstone_block")))
        step("the placed ones are destroyed", ticks=6, shown=True,
             action=lambda: (setblock(at(3, 1, 5), "minecraft:air destroy"), setblock(at(3, 3, 5), "minecraft:air destroy")))
        step("the console clears the shulker boxes away", ticks=6,
             action=lambda: (console("kill @e[type=minecraft:item]"), console("kill @e[type=minecraft:armor_stand]"),
                             fill(at(-5, 1, 1), at(5, 4, 9), "minecraft:air")))

        section("pushed")
        at = place(66)
        corner = at(0, 0, 0)
        take = lambda x, y, z: console(f"tp {name_b} {corner[0] + x} {corner[1] + y} {corner[2] + z}")
        step("a piston under a stone and an item on the stone; a signal", ticks=30, follow="ends",
             action=lambda: (sets((at(-3, 1, 3), "piston[facing=up]"), (at(-3, 2, 3), "stone")), lock.sync(),
                             item_at(at(-3, 0, 0)[0] + 0.5, corner[1] + 3, corner[2] + 3.5), lock.sync(),
                             sets((at(-4, 1, 3), "redstone_block"))))
        step("...and away: the item stays on the stone", lambda: sets((at(-4, 1, 3), "air")), ticks=30, follow="ends")
        step("an item before a stone that a piston pushes at it", ticks=30, follow="ends",
             action=lambda: (console("kill @e[type=minecraft:item]"), sets((at(-3, 1, 6), "piston[facing=east]"), (at(-2, 1, 6), "stone")),
                             lock.sync(), item_at(corner[0] - 0.8, corner[1] + 1, corner[2] + 6.5), lock.sync(),
                             sets((at(-3, 1, 7), "redstone_block"))))
        # (An item that a head leaves in a block is thrown out of it as far as is drawn: an armor stand is not.)
        step("an armor stand in the way of that piston's arm, and the signal goes: out of the base again", ticks=10, follow=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), sets((at(-1, 1, 6), "air")), lock.sync(),
                             console(f"summon minecraft:armor_stand {corner[0] - 1.5} {corner[1] + 1} {corner[2] + 6.5}"), lock.step(2),
                             sets((at(-3, 1, 7), "air"))))
        step("honey before a sticky piston that is out, slime on a piston", ticks=4,
             action=lambda: (console("kill @e[type=minecraft:armor_stand]"),
                             sets((at(2, 2, 3), "sticky_piston[facing=east,extended=true]"), (at(3, 2, 3), "piston_head[facing=east,type=sticky]"),
                                  (at(4, 2, 3), "honey_block"), (at(2, 1, 3), "stone"), (at(2, 2, 4), "redstone_block"),
                                  (at(2, 1, 7), "piston[facing=up]"), (at(2, 2, 7), "slime_block"))))
        step("an armor stand on the honey, and the sticky one loses its signal: drawn along", ticks=10, follow=True,
             action=lambda: (console(f"summon minecraft:armor_stand {corner[0] + 4.5} {corner[1] + 3} {corner[2] + 3.5}"), lock.step(2),
                             sets((at(2, 2, 4), "air"))))
        step("an item on the slime, and its piston gets a signal: thrown up", ticks=200, follow="ends",
             action=lambda: (item_at(corner[0] + 2.5, corner[1] + 3, corner[2] + 7.5), lock.sync(), sets((at(3, 1, 7), "redstone_block"))))
        # (A cobweb slows whatever moves in it but what a piston moves: Entity.move, MoverType.PISTON.)
        step("an armor stand in a cobweb, before the arm of a piston", ticks=10, follow=True,
             action=lambda: (console("kill @e[type=minecraft:armor_stand]"),
                             sets((at(-3, 1, 9), "piston[facing=east]"), (at(-1, 1, 9), "cobweb")), lock.sync(),
                             console(f"summon minecraft:armor_stand {corner[0] - 1.15} {corner[1] + 1} {corner[2] + 9.5}"), lock.step(3),
                             sets((at(-4, 1, 9), "redstone_block"))))
        step("...and one before the lid of a shulker box", ticks=14, follow=True,
             action=lambda: (console("kill @e[type=minecraft:armor_stand]"),
                             sets((at(1, 1, 1), "shulker_box[facing=east]"), (at(2, 1, 1), "cobweb")), lock.sync(),
                             console(f"summon minecraft:armor_stand {corner[0] + 2.4} {corner[1] + 1} {corner[2] + 1.5}"), lock.step(3),
                             b.use(at(1, 1, 1), face=1)))
        step("B closes it", b.close, ticks=14, follow=True)
        step("the console takes B before the face of a piston", ticks=4,
             action=lambda: (console("kill @e[type=minecraft:item]"), console("kill @e[type=minecraft:armor_stand]"),
                             fill(at(-5, 1, 1), at(5, 4, 9), "minecraft:air"),
                             sets((at(-3, 1, 3), "piston[facing=east]")), lock.sync(), take(-1.5, 1, 3.5)))
        step("a signal: B is pushed", lambda: sets((at(-3, 1, 4), "redstone_block")), ticks=8, follow=True)
        step("...and away: B stays", lambda: sets((at(-3, 1, 4), "air")), ticks=8, follow=True)
        step("the console takes B onto a stone on a piston", ticks=4,
             action=lambda: (sets((at(2, 1, 3), "piston[facing=up]"), (at(2, 2, 3), "stone")), lock.sync(), take(2.5, 3, 3.5)))
        step("a signal: B is lifted", lambda: sets((at(3, 1, 3), "redstone_block")), ticks=8, follow=True)
        step("the console takes B back and clears the place", ticks=6,
             action=lambda: (take(0.5, 1, 0.5), fill(at(-5, 1, 1), at(5, 5, 9), "minecraft:air")))

        section("hoppers")
        at = place(59)
        step("a chest of three stones over a hopper over a barrel, a comparator on the barrel", ticks=4,
             action=lambda: sets((at(0, 1, 3), "barrel"), (at(1, 1, 3), "comparator[facing=west]"), (at(2, 1, 3), "redstone_wire"),
                                 (at(0, 2, 3), "hopper[facing=down]")))
        step("the chest is set", lambda: sets((at(0, 3, 3), 'chest{Items:[{Slot:0b,id:"minecraft:stone",count:3}]}')), ticks=40)
        step("a dropper that points at a hopper, and one that points at nothing", ticks=4,
             action=lambda: sets((at(-3, 1, 5), "hopper[facing=east]"), (at(-2, 1, 5), "comparator[facing=west]"), (at(-1, 1, 5), "redstone_wire"),
                                 (at(-3, 2, 5), 'dropper[facing=down]{Items:[{Slot:4b,id:"minecraft:dirt",count:2}]}'),
                                 (at(3, 1, 5), 'dropper[facing=up]{Items:[{Slot:0b,id:"minecraft:dirt",count:1}]}')))
        step("a signal to the first: its item goes into the hopper", lambda: sets((at(-4, 2, 5), "redstone_block")), ticks=14)
        # (Which way the item is thrown is drawn. And vanilla tells of a new entity where it is made - ChunkMap.addEntity -
        # so before the click and the smoke of the dropper that made it; here the tracker tells at the end of the tick.)
        step("a signal to the second: its item is thrown out", lambda: sets((at(4, 1, 5), "redstone_block")), ticks=14, chance=True)
        step("a dispenser with TNT", ticks=4,
             action=lambda: sets((at(-2, 1, 8), 'dispenser[facing=up]{Items:[{Slot:0b,id:"minecraft:tnt",count:1}]}')))
        step("...set off", lambda: sets((at(-3, 1, 8), "redstone_block")), ticks=8)
        step("the fuse burns", ticks=90, loose=True)
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 4, 9), "minecraft:air")))

        section("rails")
        at = place(60)
        hotbar("kRail", "kPoweredRail", "kStone", "kLever", "kDetectorRail", "kActivatorRail")
        step("B lays three rails in a row to the south", ticks=4,
             action=lambda: (b.select(0), b.use(at(0, 0, 3)), b.use(at(0, 0, 4)), b.use(at(0, 0, 5))))
        step("...one east of the last: a curve", lambda: b.use(at(1, 0, 5)), ticks=4)
        step("...one west of it: a junction", lambda: b.use(at(-1, 0, 5)), ticks=4)
        step("B puts a lever beside the junction, and pulls it: the curve turns", ticks=6,
             action=lambda: (b.select(3), b.use(at(0, 0, 6)), lock.sync(), b.select(8), b.use(at(0, 1, 6))))
        step("...and back", lambda: b.use(at(0, 1, 6)), ticks=6)
        step("a stone east of the row and a rail on it: the one before it climbs", ticks=6,
             action=lambda: (b.select(2), b.use(at(2, 0, 5)), b.select(0), b.use(at(2, 1, 5))))
        step("B breaks that stone: the rail on it goes, and the slope lies down", lambda: b.dig(at(2, 1, 5)), ticks=8)
        step("B lays a rail west and one east of an empty place, looking south, then one between", ticks=6,
             action=lambda: (b.select(0), b.use(at(-3, 0, 8)), b.use(at(-1, 0, 8)), b.use(at(-2, 0, 8))))
        step("eleven powered rails in a row, laid by B from west to east", ticks=6,
             action=lambda: (b.select(1), [b.use(at(-5 + i, 0, 10)) for i in range(11)]))
        step("a block of redstone at the western end: nine of them are on", lambda: sets((at(-6, 1, 10), "redstone_block")), ticks=6)
        step("...and one at the eastern end: all of them", lambda: sets((at(6, 1, 10), "redstone_block")), ticks=6)
        step("the western one goes", lambda: sets((at(-6, 1, 10), "air")), ticks=6)
        step("B breaks the rail in the middle", lambda: b.dig(at(0, 1, 10)), ticks=6)
        step("the eastern one goes", lambda: sets((at(6, 1, 10), "air")), ticks=6)
        step("a detector rail that is set pressed comes up; activator rails and a slope of powered ones, by the console", ticks=6,
             action=lambda: sets((at(-3, 1, 12), "redstone_lamp"), (at(-4, 1, 12), "detector_rail[powered=true]"),
                                 (at(0, 1, 12), "activator_rail"), (at(1, 1, 12), "activator_rail"), (at(2, 1, 12), "stone"),
                                 (at(2, 2, 12), "powered_rail"), (at(3, 2, 12), "stone"), (at(3, 3, 12), "powered_rail"),
                                 (at(-1, 1, 12), "redstone_torch")))
        step("the torch goes", lambda: sets((at(-1, 1, 12), "air")), ticks=6)
        step("two pistons, one over the other: rails that ride on stones", ticks=4,
             action=lambda: sets((at(-4, 1, 14), "piston[facing=east]"), (at(-3, 1, 14), "stone"), (at(-3, 2, 14), "stone"),
                                 (at(-4, 2, 14), "piston[facing=east]"), (at(-2, 1, 14), "stone"), (at(-1, 1, 14), "stone"),
                                 (at(-2, 2, 14), "rail"), (at(-1, 2, 14), "rail")))
        step("...pushed: the rails stay", lambda: sets((at(-4, 3, 14), "redstone_block")), ticks=10)
        step("a piston, a rail before it and a hole in the floor before that", ticks=4,
             action=lambda: sets((at(3, 1, 14), "piston[facing=east]"), (at(4, 1, 14), "powered_rail[shape=east_west]"),
                                 (at(5, 0, 14), "air")))
        step("...pushed: the rail goes", lambda: sets((at(3, 2, 14), "redstone_block")), ticks=10)
        step("the console clears the place", ticks=6,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-7, 1, 1), at(8, 4, 15), "minecraft:air"),
                             sets((at(5, 0, 14), "grass_block"))))

        # What carts do to blocks, and what blocks do to carts: how one runs is physics_probe.py's, what is seen of one cart_probe.py's.
        section("carts")
        at = place(110)

        def cart(what: str, pos: tuple, nbt: str = "") -> None:
            console(f"summon {what} {pos[0] + 0.5} {pos[1] + 0.0625} {pos[2] + 0.5} {{Tags:[\"carts\"]{',' + nbt if nbt else ''}}}")

        nine = "Items:[" + ",".join('{Slot:%db,id:"minecraft:stone",count:64}' % i for i in range(9)) + "]"
        step("a detector rail, a lamp beside it, a comparator that reads it, and dust to a lamp from that", ticks=4,
             action=lambda: sets((at(0, 1, 3), "detector_rail[shape=east_west]"), (at(-1, 1, 3), "redstone_lamp"),
                                 (at(0, 1, 4), "comparator[facing=north]"), (at(0, 1, 5), "redstone_wire"), (at(0, 1, 6), "redstone_wire")))
        step("a cart with a chest that is a third full stands on it", lambda: cart("chest_minecart", at(0, 1, 3), nine), ticks=30)
        step("...goes: within twenty ticks the rail comes up", lambda: console("kill @e[tag=carts]"), ticks=30, loose=True)
        step("a cart that has a command block with nothing done", lambda: cart("command_block_minecart", at(0, 1, 3), "SuccessCount:7"), ticks=26)
        step("...goes", lambda: console("kill @e[tag=carts]"), ticks=30)
        step("what lies there is gone; an activator rail with a signal", ticks=4,
             action=lambda: (console("kill @e[type=minecraft:item]"),
                             sets((at(-4, 0, 3), "redstone_block"), (at(-4, 1, 3), "activator_rail[shape=east_west]"))))
        step("a cart whose command puts a stone over it, and takes it away", ticks=14,
             action=lambda: cart("command_block_minecart", at(-4, 1, 3), 'Command:"setblock ~ ~3 ~ stone"'))
        step("...goes", lambda: console("kill @e[tag=carts]"), ticks=4)
        apples = 'Items:[{Slot:0b,id:"minecraft:apple",count:3}]'
        step("a hopper with a comparator, a rail over it", ticks=4,
             action=lambda: sets((at(3, 1, 3), "hopper[facing=down]"), (at(3, 1, 4), "comparator[facing=north]"),
                                 (at(3, 1, 5), "redstone_wire"), (at(3, 2, 3), "rail[shape=east_west]")))
        step("a cart with three apples over the hopper", lambda: cart("chest_minecart", at(3, 2, 3), apples), ticks=30)
        step("...goes", lambda: console("kill @e[tag=carts]"), ticks=4)
        step("a chest over a cart with a hopper, a comparator behind the chest", ticks=12,
             action=lambda: (sets((at(3, 3, 3), "chest{" + apples + "}"), (at(3, 2, 4), "stone"), (at(3, 3, 4), "comparator[facing=north]")),
                             cart("hopper_minecart", at(3, 2, 3))))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[tag=carts]"), console("kill @e[type=minecraft:item]"),
                             fill(at(-5, 1, 1), at(4, 5, 9), "minecraft:air"), sets((at(-4, 0, 3), "grass_block"))))

        section("crafter")
        at = place(61)
        log = '{Slot:0b,id:"minecraft:oak_log",count:2}'
        cake = ",".join('{Slot:%db,id:"minecraft:%s",count:1}' % (i, what) for i, what in enumerate(
            ["milk_bucket", "milk_bucket", "milk_bucket", "sugar", "egg", "sugar", "wheat", "wheat", "wheat"]))
        step("a crafter with logs that faces a barrel, a comparator behind each", ticks=6,
             action=lambda: sets((at(-2, 1, 3), "barrel"), (at(-2, 1, 4), "comparator[facing=north]"), (at(-2, 1, 5), "redstone_wire"),
                                 (at(-3, 1, 4), "comparator[facing=north]"), (at(-3, 1, 5), "redstone_wire"),
                                 (at(-3, 1, 3), "crafter[orientation=east_up]{Items:[" + log + "]}")))
        step("a signal: four ticks on it crafts, and shows it for six", lambda: sets((at(-3, 2, 3), "redstone_block")), ticks=14)
        step("...off and on again: the second log", ticks=2, action=lambda: sets((at(-3, 2, 3), "air")))
        step("...on", lambda: sets((at(-3, 2, 3), "redstone_block")), ticks=14)
        step("...and once more, with nothing to make", ticks=2, action=lambda: sets((at(-3, 2, 3), "air")))
        step("...on", lambda: sets((at(-3, 2, 3), "redstone_block")), ticks=8)
        step("a crafter that faces nothing makes a cake: it and three buckets lie before it", ticks=4,
             action=lambda: sets((at(2, 1, 3), "crafter[orientation=south_up]{Items:[" + cake + "]}"),
                                 (at(2, 1, 2), "comparator[facing=south]"), (at(2, 1, 1), "redstone_wire")))
        step("...its signal", lambda: sets((at(2, 2, 3), "redstone_block")), ticks=12, chance=True)
        step("a crafter with shut slots: a comparator counts them; one that comes held crafts by itself", ticks=10,
             action=lambda: sets((at(5, 1, 3), "crafter[orientation=up_north]{disabled_slots:[I;0,1,2,8]," +
                                               "Items:[{Slot:2b,id:\"minecraft:stone\",count:1}]}"),
                                 (at(5, 1, 4), "comparator[facing=north]"), (at(5, 1, 5), "redstone_wire")))
        step("a crafter into a crafter, one by one", ticks=4,
             action=lambda: sets((at(-2, 1, 8), "crafter[orientation=west_up]"), (at(-2, 1, 9), "comparator[facing=north]"),
                                 (at(-2, 1, 10), "redstone_wire"),
                                 (at(-3, 1, 8), "crafter[orientation=east_up]{Items:[{Slot:4b,id:\"minecraft:oak_log\",count:1}]}")))
        step("...its signal", lambda: sets((at(-3, 2, 8), "redstone_block")), ticks=12)
        step("a hopper fills a crafter: evenly, and not the shut slots", ticks=4,
             action=lambda: sets((at(3, 1, 8), "crafter[orientation=north_up]{disabled_slots:[I;0,1,2,3,4,5]}"),
                                 (at(3, 1, 9), "comparator[facing=north]"), (at(3, 1, 10), "redstone_wire")))
        step("...the hopper", ticks=60,
             action=lambda: sets((at(3, 2, 8), 'hopper[facing=down]{Items:[{Slot:0b,id:"minecraft:stone",count:6}]}')))
        hotbar("kCrafter", "kStone")
        step("B places a crafter looking level, then one looking down and one looking up", ticks=6,
             action=lambda: (b.select(0), b.look(0.0, 0.0), b.use(at(-1, 0, 2)), lock.sync(), b.look(0.0, 90.0), b.use(at(0, 0, 2)),
                             lock.sync(), b.select(1), b.use(at(1, 0, 2)), b.use(at(1, 1, 2)), b.use(at(1, 2, 2)), lock.sync(),
                             b.dig(at(1, 2, 2)), lock.sync(), b.select(0), b.look(90.0, -90.0),
                             b.use(at(1, 3, 2), face=0, cursor=(0.5, 0.0, 0.5)), b.look(0.0, 0.0)))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(6, 4, 10), "minecraft:air")))

        section("composters")       # (a container without a block entity: ComposterBlock.getContainer)
        at = place(111)
        pies = lambda n: 'Items:[{Slot:0b,id:"minecraft:stone",count:1},{Slot:1b,id:"minecraft:pumpkin_pie",count:%d}]' % n     # (a layer each, always)
        step("a composter, a comparator behind it", ticks=4,
             action=lambda: sets((at(0, 2, 3), "composter"), (at(1, 1, 3), "stone"), (at(1, 2, 3), "comparator[facing=west]"), (at(2, 1, 3), "stone"), (at(2, 2, 3), "redstone_wire")))
        step("a hopper over it with a stone and nine pies: seven go in, and it is ready a second later", ticks=90,
             action=lambda: setblock(at(0, 3, 3), "hopper[facing=down]{" + pies(9) + "}"))
        step("a hopper under it with a comparator: it takes the bone meal, and the other two pies go in", ticks=40,
             action=lambda: sets((at(-1, 1, 3), "comparator[facing=east]"), (at(-2, 1, 3), "redstone_wire"), (at(0, 1, 3), "hopper[facing=down]")))
        step("it is half full, and a bone meal lies in it: the hopper under it takes nothing", ticks=20,
             action=lambda: (sets((at(0, 1, 3), "air"), (at(0, 3, 3), "air"), (at(0, 2, 3), "composter[level=3]"), (at(0, 1, 3), "hopper[facing=down]")),
                             console("summon item {} {} {} {{NoGravity:1b,Item:{{id:\"minecraft:bone_meal\",count:1}}}}".format(at(0, 2, 3)[0] + 0.5, at(0, 2, 3)[1] + 0.6, at(0, 2, 3)[2] + 0.5))))
        step("...nor with a full one that is not ready", ticks=12, action=lambda: sets((at(0, 2, 3), "composter[level=7]")))
        step("...ready: one", ticks=20)
        five = ",".join('{Slot:%db,id:"minecraft:%s",count:1}' % (i, what) for i, what in enumerate(("stone", "dirt", "sand", "gravel", "clay")))
        step("a hopper that has no place for it: it is lost", ticks=20,
             action=lambda: (console("kill @e[type=minecraft:item]"), sets((at(0, 1, 3), "air"), (at(0, 2, 3), "composter[level=8]"), (at(0, 1, 3), "hopper[facing=down]{Items:[" + five + "]}"))))
        step("the console clears the place", ticks=4, action=lambda: (fill(at(-3, 1, 1), at(3, 4, 4), "minecraft:air"), console("kill @e[type=minecraft:item]")))
        step("droppers with pies over an empty composter, one that is not ready, a ready one - and beside an empty one", ticks=4,
             action=lambda: sets(*[part for k, level in enumerate((0, 7, 8)) for part in
                                   ((at(-4 + 2 * k, 1, 6), f"composter[level={level}]"), (at(-4 + 2 * k, 2, 6), "dropper[facing=down]{" + pies(3).replace("stone", "pumpkin_pie") + "}"))],
                                 (at(3, 1, 6), "composter"), (at(4, 1, 6), "dropper[facing=west]{" + pies(3).replace("stone", "pumpkin_pie") + "}")))
        step("...their signals", ticks=12, action=lambda: sets(*[(at(-4 + 2 * k, 3, 6), "redstone_block") for k in range(3)], (at(4, 2, 6), "redstone_block")))
        cookies = '{Slot:0b,id:"minecraft:wheat",count:1},{Slot:1b,id:"minecraft:cocoa_beans",count:1},{Slot:2b,id:"minecraft:wheat",count:1}'
        step("a crafter that makes eight cookies over a composter: one goes in", ticks=4,
             action=lambda: sets((at(-3, 1, 9), "composter"), (at(-3, 2, 9), "crafter[orientation=down_north]{Items:[" + cookies + "]}")))
        step("...its signal", lambda: sets((at(-3, 3, 9), "redstone_block")), ticks=12, chance=True)
        step("a cart with a hopper under a ready one, a comparator behind that", ticks=12,
             action=lambda: (sets((at(1, 1, 9), "rail[shape=north_south]"), (at(2, 1, 9), "stone"), (at(2, 2, 9), "comparator[facing=west]"), (at(3, 1, 9), "stone"),
                                  (at(3, 2, 9), "redstone_wire"), (at(1, 2, 9), "composter[level=8]")), cart("hopper_minecart", at(1, 1, 9))))
        step("...which a hopper under it empties", ticks=20, action=lambda: sets((at(1, 0, 9), "hopper[facing=down]"), (at(0, 0, 9), "comparator[facing=east]"), (at(-1, 0, 9), "redstone_wire")))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[tag=carts]"), console("kill @e[type=minecraft:item]"), fill(at(-5, 0, 1), at(5, 5, 10), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 10), "minecraft:grass_block")))

    # ---- the pitcher crop (server/blocks/crops.cpp): one block until its third age, two from there
    section("pitcher")
    if console and wanted():
        at = place(67)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        crop = mc.BLOCK["kPitcherCrop"]
        hotbar("kPitcherPod", "kBoneMeal")
        step("the console lays farmland; B sets a pod on it", ticks=4,
             action=lambda: (setblock(at(0, 0, 3), "minecraft:farmland"), lock.sync(), b.select(0), b.use(at(0, 0, 3))))
        step("B puts bone meal on it five times: four ages, the upper half from the third", ticks=4,
             action=lambda: (b.select(1), [(b.use(at(0, 1, 3)), lock.sync()) for _ in range(5)]))
        step("...and on the upper half of one of the third age: the lower one grows", ticks=4,
             action=lambda: (setblock(at(2, 0, 3), "minecraft:farmland"), setblock(at(2, 1, 3), "minecraft:pitcher_crop[age=3]"),
                             setblock(at(2, 2, 3), "minecraft:pitcher_crop[age=3,half=upper]"), lock.sync(), b.use(at(2, 2, 3))))
        step("B breaks the upper half of it: both go, nothing drops", lambda: b.dig(at(2, 2, 3)), ticks=4)
        step("the console destroys the lower half of the grown one: the plant", ticks=6,
             action=lambda: setblock(at(0, 1, 3), "minecraft:air destroy"))
        step("the farmland goes from under a young one", ticks=6,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(0, 1, 3), "minecraft:pitcher_crop[age=1]"), lock.sync(),
                             setblock(at(0, 0, 3), "minecraft:stone")))
        step("with random ticks: a pod in the open grows up; one under a stone waits at its second age", ticks=1200,
             action=lambda: (setblock(at(-2, 0, 3), "minecraft:farmland"), setblock(at(-2, 1, 3), "minecraft:pitcher_crop"),
                             setblock(at(-4, 0, 3), "minecraft:farmland"), setblock(at(-4, 1, 3), "minecraft:pitcher_crop"),
                             setblock(at(-4, 2, 3), "minecraft:stone"), speed(RANDOM_TICK_SPEED)),
             until=lambda blocks: (blocks.get(at(-2, 1, 3)) == crop + 8 and blocks.get(at(-2, 2, 3)) == crop + 7 and
                                   blocks.get(at(-4, 1, 3)) == crop + 4),
             about=[at(-2, 1, 3), at(-2, 2, 3), at(-4, 1, 3), at(-4, 2, 3)])
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (speed(0), console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 4, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- the copper golem's statue and the dried ghast (server/blocks/statues.cpp)
    section("statues")
    if console and wanted():
        at = place(68)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kCopperGolemStatue", "kHoneycomb")
        b.give(36 + 2, "kIronAxe", 1)
        b.give(36 + 8, None)
        step("B places a statue", lambda: (b.select(0), b.use(at(0, 0, 3))), ticks=4, shown=True)
        step("...and clicks it with an empty hand five times: its poses, heard", ticks=4, shown=True,
             action=lambda: (b.select(8), [(b.use(at(0, 1, 3)), lock.sync()) for _ in range(5)]))
        step("a honeycomb waxes it; on the waxed one it is a click like any other", ticks=4,
             action=lambda: (b.select(1), b.use(at(0, 1, 3)), lock.sync(), b.use(at(0, 1, 3))))
        step("the axe takes the wax off", lambda: (b.select(2), b.use(at(0, 1, 3))), ticks=4)
        step("...and makes the golem of it", lambda: b.use(at(0, 1, 3)), ticks=4, shown=True)
        step("a comparator behind one that runs: three; a click: four", ticks=6,
             action=lambda: (console("tp @e[type=minecraft:copper_golem] ~ -200 ~"),
                             setblock(at(-2, 1, 3), "minecraft:copper_golem_statue[copper_golem_pose=running]"),
                             setblock(at(-2, 1, 4), "minecraft:comparator[facing=north]"), setblock(at(-2, 1, 5), "minecraft:redstone_wire"),
                             lock.sync(), b.select(8), b.use(at(-2, 1, 3))))
        step("one with a name, as a star, destroyed: its item has both", ticks=6, shown=True,
             action=lambda: (setblock(at(2, 1, 3), 'minecraft:exposed_copper_golem_statue[copper_golem_pose=star]'
                                                   '{components:{"minecraft:custom_name":"Bob"}}'), lock.sync(),
                             setblock(at(2, 1, 3), "minecraft:air destroy")))
        step("a named one, waxed and scraped by B, and then the golem: named", ticks=6, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"),
                             setblock(at(2, 1, 3), 'minecraft:copper_golem_statue{components:{"minecraft:custom_name":"Bob"}}'), lock.sync(),
                             b.select(1), b.use(at(2, 1, 3)), lock.sync(), b.select(2), b.use(at(2, 1, 3)), lock.sync(), b.use(at(2, 1, 3))))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("tp @e[type=minecraft:copper_golem] ~ -200 ~"), console("kill @e[type=minecraft:item]"),
                             fill(at(-5, 1, 1), at(5, 4, 6), "minecraft:air")))
        speed(rest_speed)

    section("ghast")
    if console and wanted():
        at = place(69)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kDriedGhast")
        ghast = mc.BLOCK["kDriedGhast"]
        step("B places a dried ghast on the ground: heard", lambda: (b.select(0), b.use(at(0, 0, 3))), ticks=4)
        step("...and one into water that lies in the ground: heard otherwise", ticks=4,
             action=lambda: (setblock(at(2, 0, 3), "minecraft:water"), lock.sync(), b.use(at(2, -1, 3))))
        step("in water, with random ticks: three levels, each heard, and then a small happy ghast; a wet one in the air dries", ticks=1200,
             shown=True, about=[at(2, 0, 3), at(-2, 1, 3)],
             until=lambda blocks: blocks.get(at(2, 0, 3)) == mc.BLOCK["kWater"] and blocks.get(at(-2, 1, 3)) == ghast,
             action=lambda: (setblock(at(-2, 1, 3), "minecraft:dried_ghast[hydration=2]"), speed(256), lock.run(20200)))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (speed(0), console("tp @e[type=minecraft:happy_ghast] ~ -200 ~"), console("kill @e[type=minecraft:item]"),
                             fill(at(-5, 1, 1), at(5, 4, 6), "minecraft:air"), fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- the sulfur spike (server/blocks/speleothems.cpp): how thick each block of a column is, what breaks and what falls
    section("spikes")
    if console and wanted():
        at = place(70)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kSulfurSpike")
        spike = mc.BLOCK["kSulfurSpike"]
        under = dict(face=0, cursor=(0.5, 0.0, 0.5))
        step("B, looking down, sets four spikes one on another: base, middle, frustum, tip", ticks=4,
             action=lambda: (b.look(0.0, 60.0), b.select(0), [(b.use(at(0, y, 3)), lock.sync()) for y in range(4)]))
        step("the console takes the ground from under them: they break from the bottom up", ticks=10,
             action=lambda: setblock(at(0, 0, 3), "minecraft:air"))
        step("a stone overhead: B, looking up, hangs two under it", ticks=4,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(0, 0, 3), "minecraft:grass_block"),
                             setblock(at(2, 5, 3), "minecraft:stone"), lock.sync(), b.look(0.0, -60.0),
                             b.use(at(2, 5, 3), **under), lock.sync(), b.use(at(2, 4, 3), **under)))
        step("...and, looking down, stands one under them and a second that meets them: merged", ticks=4,
             action=lambda: (b.look(0.0, 60.0), b.use(at(2, 0, 3)), lock.sync(), b.use(at(2, 1, 3))))
        step("B, sneaking, sets a tip under a tip that hangs: not merged", ticks=4,
             action=lambda: (setblock(at(-2, 4, 3), "minecraft:stone"), setblock(at(-2, 3, 3), "minecraft:sulfur_spike[vertical_direction=down]"),
                             setblock(at(-2, 1, 3), "minecraft:stone"), lock.sync(), sneak(True), b.use(at(-2, 1, 3)), lock.sync(),
                             sneak(False)))
        step("the stone goes from over the two that hang: they fall, and break on the one that stands", ticks=30,
             action=lambda: setblock(at(2, 5, 3), "minecraft:air"))
        step("one that hangs in water, five blocks up, falls dry and leaves its water; it breaks on the ground", ticks=40,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(4, 7, 3), "minecraft:stone"),
                             setblock(at(4, 6, 3), "minecraft:sulfur_spike[vertical_direction=down,waterlogged=true]"), lock.sync(),
                             setblock(at(4, 7, 3), "minecraft:glass"), lock.sync(), setblock(at(4, 7, 3), "minecraft:air")))
        step("with random ticks, under sulfur and over water: it grows a block, and no further", ticks=1200,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(3, 5, 2), at(5, 7, 4), "minecraft:air"),
                             setblock(at(0, 0, 5), "minecraft:water"), setblock(at(0, 3, 5), "minecraft:sulfur"),
                             setblock(at(0, 2, 5), "minecraft:sulfur_spike[vertical_direction=down]"), speed(RANDOM_TICK_SPEED)),
             until=lambda blocks: blocks.get(at(0, 1, 5)) == spike + 2, about=[at(0, 2, 5), at(0, 1, 5)])
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (speed(0), console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 8, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- cauldrons (server/blocks/cauldrons.cpp): what is used on one, what burns in one, what a comparator reads, the rain
    section("cauldrons")
    if console and wanted():
        at = place(71)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        for slot, item in enumerate(("kCauldron", "kWaterBucket", "kLavaBucket", "kPowderSnowBucket", "kBucket", "kGlassBottle")):
            b.give(36 + slot, item, 1)
        for slot in (6, 7, 8):
            b.give(36 + slot, None)
        idle(3)
        console(f'give {name_b} potion[potion_contents={{potion:"minecraft:water"}}]')
        console(f"give {name_b} leather_boots[dyed_color=255]")
        console(f'give {name_b} white_banner[banner_patterns=[{{pattern:"minecraft:creeper",color:"red"}}]]')
        idle(3)
        pot = at(0, 1, 3)
        C = {k: mc.BLOCK[k] for k in ("kCauldron", "kWaterCauldron", "kLavaCauldron", "kPowderSnowCauldron")}
        step("B sets a cauldron and empties a bucket of water into it", ticks=4,
             action=lambda: (b.select(0), b.use(at(0, 0, 3)), lock.sync(), b.select(1), b.use(pot)))
        step("...and takes it back with an empty one", lambda: (b.select(4), b.use(pot)), ticks=4)
        step("lava in, and out", lambda: (b.select(2), b.use(pot), lock.sync(), b.select(4), b.use(pot)), ticks=4)
        step("powder snow in, and out", lambda: (b.select(3), b.use(pot), lock.sync(), b.select(4), b.use(pot)), ticks=4)
        step("a bottle of water, three times: a level each", ticks=4,
             action=lambda: (b.select(6), [(b.use(pot), lock.sync()) for _ in range(3)]))
        step("a glass bottle, three times: empty", lambda: (b.select(5), [(b.use(pot), lock.sync()) for _ in range(3)]), ticks=4)
        step("an empty bucket at a cauldron that is not full: nothing", ticks=4,
             action=lambda: (setblock(pot, "minecraft:water_cauldron[level=2]"), lock.sync(), b.select(4), b.use(pot)))
        step("dyed boots and a banner with a pattern are washed in it: empty", ticks=4,
             action=lambda: (b.select(7), b.use(pot), lock.sync(), b.select(8), b.use(pot)))
        step("a red shulker box is washed in a full one: a level less", ticks=4,
             action=lambda: (b.give(36 + 6, None), lock.sync(), console(f"give {name_b} red_shulker_box"), lock.sync(),
                             setblock(pot, "minecraft:water_cauldron[level=3]"), lock.sync(), b.select(6), b.use(pot)))
        step("water over an empty one: lava and snow stay in their buckets, water goes in", ticks=4,
             action=lambda: (setblock(pot, "minecraft:cauldron"), [setblock(at(dx, 2, 3 + dz), "minecraft:glass")
                                                                   for dx, dz in ((-1, 0), (1, 0), (0, -1), (0, 1))],
                             setblock(at(0, 2, 3), "minecraft:water"), lock.sync(), b.select(2), b.use(pot), lock.sync(), b.select(3),
                             b.use(pot), lock.sync(), b.select(1), b.use(pot)))
        step("a comparator behind each kind of cauldron", ticks=8,
             action=lambda: (fill(at(-1, 2, 2), at(1, 2, 4), "minecraft:air"), setblock(pot, "minecraft:air"),
                             [(setblock(at(-4 + 2 * k, 1, 5), what), setblock(at(-4 + 2 * k, 1, 4), "minecraft:comparator[facing=south]"),
                               setblock(at(-4 + 2 * k, 1, 3), "minecraft:redstone_wire"))
                              for k, what in enumerate(("minecraft:cauldron", "minecraft:water_cauldron[level=1]",
                                                        "minecraft:water_cauldron[level=3]", "minecraft:lava_cauldron",
                                                        "minecraft:powder_snow_cauldron[level=2]"))]))
        step("what burns in a cauldron of water, and in one of snow, is put out and takes a level", ticks=12,
             action=lambda: (fill(at(-5, 1, 1), at(5, 3, 6), "minecraft:air"), setblock(at(-2, 1, 4), "minecraft:water_cauldron[level=3]"),
                             setblock(at(0, 1, 4), "minecraft:water_cauldron[level=1]"),
                             setblock(at(2, 1, 4), "minecraft:powder_snow_cauldron[level=3]"), lock.sync(),
                             [console("summon minecraft:armor_stand {} {} {} {{Fire:400s}}".format(x + 0.5, at(0, 1, 4)[1] + 0.3, at(0, 1, 4)[2] + 0.5))
                              for x in (at(-2, 1, 4)[0], at(0, 1, 4)[0], at(2, 1, 4)[0])]))
        step("in the rain a cauldron under the sky fills to the brim; one under a roof does not, nor one of lava", ticks=6000,
             action=lambda: (console("kill @e[type=minecraft:armor_stand]"), fill(at(-5, 1, 1), at(5, 3, 6), "minecraft:air"),
                             setblock(at(-2, 1, 4), "minecraft:cauldron"), setblock(at(0, 1, 4), "minecraft:cauldron"),
                             setblock(at(0, 4, 4), "minecraft:stone"), setblock(at(2, 1, 4), "minecraft:lava_cauldron"),
                             console("weather rain"), speed(RANDOM_TICK_SPEED)),
             until=lambda blocks: blocks.get(at(-2, 1, 4)) == C["kWaterCauldron"] + 2, about=[at(-2, 1, 4), at(0, 1, 4), at(2, 1, 4)])
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (speed(0), console("weather clear"), console("kill @e[type=minecraft:item]"),
                             fill(at(-5, 1, 1), at(5, 4, 6), "minecraft:air")))
        speed(rest_speed)

    # ---- the pointed dripstone (server/blocks/speleothems.cpp): a speleothem as the sulfur spike is, and what it drips
    section("dripstone")
    if console and wanted():
        at = place(72)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kPointedDripstone")
        tip = mc.BLOCK["kPointedDripstone"]
        down = "minecraft:pointed_dripstone[vertical_direction=down]"

        def hang(x: int, z: int, over: str, root: str = "minecraft:stone", length: int = 2) -> None:
            """A stalactite under a block of `root`, six blocks up, with `over` on that - kept in by a ring of stone."""
            fill(at(x - 1, 8, z - 1), at(x + 1, 8, z + 1), "minecraft:stone")
            setblock(at(x, 7, z), root)
            setblock(at(x, 8, z), over)
            for k in range(length):
                setblock(at(x, 6 - k, z), down)

        step("B, looking down, sets four one on another: base, middle, frustum, tip", ticks=4,
             action=lambda: (b.look(0.0, 60.0), b.select(0), [(b.use(at(0, y, 3)), lock.sync()) for y in range(4)]))
        step("the console takes the ground from under them: they break from the bottom up", ticks=10,
             action=lambda: setblock(at(0, 0, 3), "minecraft:air"))
        step("one that hangs falls with what held it, and breaks on the ground", ticks=30,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(0, 0, 3), "minecraft:grass_block"),
                             setblock(at(2, 5, 3), "minecraft:stone"), setblock(at(2, 4, 3), down), lock.sync(),
                             setblock(at(2, 5, 3), "minecraft:air")))
        # (One fluid a step: which of two cauldrons has its drop first is chance.)
        step("with random ticks: water over the block it hangs from fills a cauldron under it, and mud is clay; nothing "
             "through a stone in the way", ticks=4000,
             action=lambda: (console("kill @e[type=minecraft:item]"), hang(-3, 4, "minecraft:water"), hang(3, 4, "minecraft:water"),
                             hang(-3, 1, "minecraft:mud", length=1), [setblock(at(x, 1, 4), "minecraft:cauldron") for x in (-3, 3)],
                             setblock(at(3, 3, 4), "minecraft:stone"), speed(RANDOM_TICK_SPEED)),
             until=lambda blocks: (blocks.get(at(-3, 1, 4)) == mc.BLOCK["kWaterCauldron"] + 2 and
                                   blocks.get(at(-3, 8, 1)) == mc.BLOCK["kClay"]),
             about=[at(-3, 1, 4), at(3, 1, 4), at(-3, 8, 1)])
        step("...and lava an empty one", ticks=4000,
             action=lambda: (speed(0), hang(0, 4, "minecraft:lava"), setblock(at(0, 1, 4), "minecraft:cauldron"), speed(RANDOM_TICK_SPEED)),
             until=lambda blocks: blocks.get(at(0, 1, 4)) == mc.BLOCK["kLavaCauldron"], about=[at(0, 1, 4)])
        step("under dripstone with water over it, and over water: it grows a block, and no further", ticks=4000,
             action=lambda: (speed(0), fill(at(-5, 1, 0), at(5, 9, 6), "minecraft:air"), setblock(at(0, 0, 5), "minecraft:water"),
                             fill(at(-1, 4, 4), at(1, 4, 6), "minecraft:stone"), setblock(at(0, 4, 5), "minecraft:water"),
                             setblock(at(0, 3, 5), "minecraft:dripstone_block"), setblock(at(0, 2, 5), down), speed(RANDOM_TICK_SPEED)),
             until=lambda blocks: blocks.get(at(0, 1, 5)) == tip + 2, about=[at(0, 2, 5), at(0, 1, 5)])
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (speed(0), console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 0), at(5, 9, 6), "minecraft:air"),
                             fill(at(-5, 0, 0), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- fire and soul fire (server/blocks/fire.cpp). The steps that are tick by tick stand under a rule that says nobody
    # is near enough for a fire to burn on (fire_spread_radius_around_player 0: it neither ages nor spreads nor goes
    # out); what a fire does by itself is chance, and compared by what comes of it.
    section("fire")
    if console and wanted():
        at = place(73)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        near = lambda n: (console(f"gamerule minecraft:fire_spread_radius_around_player {n}"), idle(3))
        speed(0)
        near(0)
        hotbar("kFlintAndSteel", "kFireCharge")
        b.give(36 + 8, None)                                    # (an empty hand)
        step("flint and steel on the ground: a fire; and again: nothing", ticks=4,
             action=lambda: (b.select(0), b.use(at(0, 0, 3)), lock.sync(), b.use(at(0, 0, 3))))
        step("on soul sand: soul fire", ticks=4,
             action=lambda: (setblock(at(2, 0, 3), "minecraft:soul_sand"), lock.sync(), b.use(at(2, 0, 3))))
        step("on the side of wool in the air: a fire with a side; on the side of stone: none", ticks=4,
             action=lambda: (setblock(at(-2, 2, 3), "minecraft:white_wool"), setblock(at(-4, 2, 3), "minecraft:stone"), lock.sync(),
                             b.use(at(-2, 2, 3), face=NORTH, cursor=(0.5, 0.5, 0.0)), lock.sync(),
                             b.use(at(-4, 2, 3), face=NORTH, cursor=(0.5, 0.5, 0.0))))
        step("a fire charge lights one, and lights soul fire", ticks=4,
             action=lambda: (setblock(at(4, 0, 3), "minecraft:soul_soil"), lock.sync(), b.select(1), b.use(at(4, 0, 3)), lock.sync(),
                             b.use(at(1, 0, 3))))
        step("B punches the first fire out", lambda: b.dig(at(0, 1, 3)), ticks=4)
        step("the wool goes: its fire with it; the soul sand turns to stone: so does that", ticks=4,
             action=lambda: (setblock(at(-2, 2, 3), "minecraft:air"), lock.sync(), setblock(at(2, 0, 3), "minecraft:stone")))
        step("the ground goes from under a fire", lambda: setblock(at(1, 0, 3), "minecraft:air"), ticks=4)
        step("the console sets fire in the air, soul fire on grass, and fire on soul soil", ticks=4,
             action=lambda: (setblock(at(1, 0, 3), "minecraft:grass_block"), setblock(at(-1, 3, 5), "minecraft:fire"), lock.sync(),
                             setblock(at(0, 1, 5), "minecraft:soul_fire"), lock.sync(),
                             setblock(at(3, 0, 5), "minecraft:soul_soil"), setblock(at(3, 1, 5), "minecraft:fire")))
        step("water flows over a fire: gone, without a sound", ticks=12,
             action=lambda: (setblock(at(-3, 1, 5), "minecraft:fire"), lock.sync(), setblock(at(-4, 1, 5), "minecraft:water")))
        step("the console takes the water away", ticks=4, loose=True,
             action=lambda: (setblock(at(-4, 1, 5), "minecraft:air"), fill(at(-5, 1, 4), at(-2, 1, 6), "minecraft:air")))
        step("a dispenser with flint and steel, and a signal: a fire before it", ticks=8,
             action=lambda: (setblock(at(1, 1, 5), 'minecraft:dispenser[facing=south]{Items:[{Slot:0b,id:"minecraft:flint_and_steel",count:1}]}'),
                             lock.sync(), setblock(at(1, 2, 5), "minecraft:redstone_block")))
        step("...and again, with the fire there: a click", ticks=8,
             action=lambda: (setblock(at(1, 2, 5), "minecraft:air"), lock.sync(), setblock(at(1, 2, 5), "minecraft:redstone_block")))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"),
                             fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"), fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        # What a fire does when somebody is near: it burns the wool beside it away, and with nothing left to burn
        # every fire that came of it goes out.
        step("with somebody near: a fire burns the wool beside it away, and goes out", ticks=6000,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(0, 1, 4), "minecraft:white_wool"),
                             setblock(at(0, 1, 3), "minecraft:fire"), near(128)),
             until=lambda blocks: blocks.get(at(0, 1, 4)) == 0 and blocks.get(at(0, 1, 3)) == 0, about=[at(0, 1, 4), at(0, 1, 3)])
        # ...and lava: the air over it, beside planks, catches fire.
        step("lava under air beside planks: a fire", ticks=3000,
             action=lambda: (near(0), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"), fill(at(3, 0, 2), at(5, 0, 4), "minecraft:stone"),
                             setblock(at(4, 0, 3), "minecraft:lava"), setblock(at(5, 1, 3), "minecraft:stone"),
                             setblock(at(3, 1, 3), "minecraft:stone"), setblock(at(4, 1, 2), "minecraft:stone"),
                             setblock(at(4, 1, 4), "minecraft:oak_planks"), setblock(at(4, 2, 3), "minecraft:stone"),
                             # (...and the planks walled in: the air over the lava is the one place a fire can come to be)
                             setblock(at(3, 1, 4), "minecraft:stone"), setblock(at(5, 1, 4), "minecraft:stone"),
                             setblock(at(4, 1, 5), "minecraft:stone"), setblock(at(4, 2, 4), "minecraft:stone"), lock.sync(),
                             near(128), speed(RANDOM_TICK_SPEED)),
             until=lambda blocks: blocks.get(at(4, 1, 3), 0) != 0, about=[at(4, 1, 3)])
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (speed(0), near(0), console("kill @e[type=minecraft:item]"), fill(at(-5, 0, 1), at(5, 6, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        near(128)
        speed(rest_speed)

    # ---- the sculk catalyst (server/blocks/sculk.cpp). A charge of one point is told step by step: it takes no draw that
    # shows. What a death leaves is drawn (a pig's experience), and where a larger charge goes is chance.
    section("sculk")
    if console and wanted():
        at = place(74)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kSculkCatalyst")
        cursors = lambda *each: "minecraft:sculk_catalyst{cursors:[" + ",".join(
            f"{{pos:[I;{p[0]},{p[1]},{p[2]}],charge:{charge}}}" for p, charge in each) + "]}"
        # (In the middle of a block. Never `f"{x}.5"`: of -7 that is -7.5, the block before it - and where the two servers have us
        # stand on either side of nought, a pig nine blocks off is eight on one of them.)
        pig = lambda x, z, tag: console("summon minecraft:pig {} {} {} {{NoAI:1b,Silent:1b,Tags:[\"{}\"]}}".format(
            at(x, 0, 0)[0] + 0.5, at(0, 1, 0)[1], at(0, 0, z)[2] + 0.5, tag))
        step("B sets a sculk catalyst", lambda: (b.select(0), b.use(at(0, 0, 3))), ticks=4, shown=True)
        step("a catalyst with a charge of one over the grass: a vein, sculk under it, veins around, and it is spent", ticks=6,
             action=lambda: (setblock(at(0, 1, 3), "minecraft:air"), lock.sync(), setblock(at(0, 1, 3), cursors((at(0, 1, 6), 1)))))
        step("...of one in the air, with nothing to cling to: lost", ticks=6,
             action=lambda: (setblock(at(0, 1, 3), "minecraft:air"), lock.sync(), setblock(at(0, 1, 3), cursors((at(-3, 4, 6), 1)))))
        step("a pig dies nine blocks from it: nothing", ticks=6,
             action=lambda: (setblock(at(0, 1, 3), "minecraft:air"), lock.sync(), setblock(at(0, 1, 3), "minecraft:sculk_catalyst"), lock.sync(),
                             pig(0, 12, "far"), lock.sync(), console("kill @e[tag=far]")),
             chance=True)
        step("a pig dies four blocks from it: it blooms for eight ticks, and the grass the pig lay on is sculk", ticks=40,
             action=lambda: (pig(-4, 3, "near"), lock.sync(), console("kill @e[tag=near]")),
             until=lambda blocks: blocks.get(at(0, 1, 3)) == mc.BLOCK["kSculkCatalyst"] and blocks.get(at(-4, 0, 3)) == mc.BLOCK["kSculk"],
             about=[at(0, 1, 3), at(-4, 0, 3)], chance=True)
        # ---- what somebody broke dies in its own name (26.4): B has thirty levels, and none of them is the catalyst's
        broken = lambda what, x, tags, blow: (
            console("kill @e[type=minecraft:item]"), console(f"experience set {name_b} 30 levels"),
            console("summon minecraft:{} {} {} {} {{Tags:[it]{}}}".format(what, at(x, 0, 0)[0] + 0.5, at(0, 1, 0)[1], at(0, 0, 3)[2] + 0.5, tags)), lock.sync(),
            console(f"damage @e[tag=it,limit=1] 10 minecraft:{blow} by {name_b}"))
        step("B breaks an armor stand by it: it blooms, and nothing spreads", lambda: broken("armor_stand", 3, "", "arrow"), ticks=14, chance=True)
        step("B breaks a cushion by it: nothing", lambda: broken("cushion", 3, "", "player_attack"), ticks=14, chance=True)
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console(f"experience set {name_b} 0 levels"), console("kill @e[type=minecraft:item]"), fill(at(-6, 1, 1), at(5, 6, 8), "minecraft:air"),
                             fill(at(-6, 0, 1), at(5, 0, 8), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- what listens (server/vibrations.cpp, server/blocks/sculk_sensors.cpp, sculk_shriekers.cpp): B is an operator and is told
    # of every game event that somebody was near enough to hear; the bots stand still, but for what a step has them do. What the
    # console breaks (`destroy`: Level.destroyBlock) is an event with nobody behind it.
    def listen() -> None:
        console(f"op {name_b}")
        console("gamerule minecraft:random_tick_speed 0")
        idle(3)
        b.c.send("debug_subscription_request", mc.debug_subscription_request("kGameEvents"))
        idle(3)

    def deafen() -> None:
        b.c.send("debug_subscription_request", mc.debug_subscription_request())
        console(f"gamerule minecraft:random_tick_speed {rest_speed}")
        console(f"deop {name_b}")
        idle(3)

    def beat(n: int) -> None:
        lock.sync()     # (what the bots sent is in, and done)
        for _ in range(n):
            lock.run(1)

    def summon(what: str, x: int, y: int, z: int, tag: str = "") -> None:
        console("summon minecraft:{} {} {} {}{}".format(what, at(x, 0, 0)[0] + 0.5, at(0, y, 0)[1], at(0, 0, z)[2] + 0.5, tag))

    def stand(x: int, y: int, z: int) -> None:
        summon("armor_stand", x, y, z)

    def to(x: int, y: int, z: int) -> None:
        console("tp {} {} {} {}".format(name_b, at(x, 0, 0)[0] + 0.5, at(0, y, 0)[1], at(0, 0, z)[2] + 0.5))

    def smash(pos: tuple) -> None:
        console(f"setblock {pos[0]} {pos[1]} {pos[2]} minecraft:air destroy")

    def clear(at) -> None:
        # (Quietly: `fill ... replace` tells nobody. The sensors go first, and what is on its way with them.)
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=!minecraft:player]"), fill(at(-12, 1, -6), at(12, 6, 14), "minecraft:air"),
                             fill(at(-12, 0, -6), at(12, 0, 14), "minecraft:grass_block")))

    section("sculk_sensors")
    if console and wanted():
        at = place(94)
        listen()
        hotbar("kSculkSensor", "kGlass", "kWhiteWool", "kCalibratedSculkSensor", "kAmethystBlock")
        step("B sets a sculk sensor: it does not hear itself", lambda: (b.select(0), b.use(at(0, 0, 3))), ticks=6, heard=True)
        step("B sets glass two blocks from it: it clicks for thirty ticks and is deaf for ten", ticks=50, heard=True,
             action=lambda: (b.select(1), b.use(at(2, 0, 3))))
        step("B breaks the glass, and sets another while it clicks: the second is not heard", ticks=50, heard=True,
             action=lambda: (b.dig(at(2, 1, 3)), beat(4), b.use(at(2, 0, 3))))
        step("the console sets glass about, unheard", ticks=6, heard=True,
             action=lambda: [setblock(at(*p), "minecraft:glass") for p in ((-1, 1, 5), (3, 1, 3), (0, 1, 7), (0, 1, 11), (0, 2, 11), (4, 1, 3))])
        step("...and breaks two of them in one tick: the nearer is taken", ticks=50, heard=True,
             action=lambda: (smash(at(0, 1, 7)), smash(at(-1, 1, 5))))
        step("...one eight blocks off: heard", ticks=50, heard=True, action=lambda: smash(at(0, 1, 11)))
        step("...and one a block higher: not", ticks=20, heard=True, action=lambda: smash(at(0, 2, 11)))
        step("B sets glass and breaks another, as far from it, in one tick: the higher frequency", ticks=50, heard=True,
             action=lambda: (b.select(1), b.dig(at(2, 1, 3)), b.use(at(-2, 0, 3))))
        step("B sets wool: nobody hears it", ticks=20, heard=True, action=lambda: (b.select(2), b.use(at(1, 0, 3))))
        step("the console breaks glass behind the wool: nor that", ticks=20, heard=True, action=lambda: smash(at(3, 1, 3)))
        step("B breaks the wool: nor that", ticks=20, heard=True, action=lambda: b.dig(at(1, 1, 3)))
        step("the console breaks the next behind it, with nothing between now", ticks=50, heard=True, action=lambda: smash(at(4, 1, 3)))
        step("the console sets a comparator to it, and wire", ticks=6, heard=True,
             action=lambda: (setblock(at(1, 1, 3), "minecraft:comparator[facing=west]"), setblock(at(2, 1, 3), "minecraft:redstone_wire")))
        step("a block breaks: the comparator gives the frequency", ticks=50, heard=True, action=lambda: smash(at(-2, 1, 3)))
        step("...and a door that opens: another", ticks=50, heard=True,
             action=lambda: (setblock(at(-2, 1, 3), "minecraft:oak_trapdoor"), lock.sync(), b.use(at(-2, 1, 3))))
        step("the console takes the sensor as it clicks", ticks=12, heard=True,
             action=lambda: (smash(at(-2, 1, 3)), beat(4), setblock(at(0, 1, 3), "minecraft:air")))
        clear(at)
        step("the console sets a sensor in water: it clicks unheard", ticks=50, heard=True,
             action=lambda: (fill(at(-2, 1, 1), at(5, 1, 5), "minecraft:glass"), fill(at(-1, 1, 2), at(4, 1, 4), "minecraft:air"),
                             setblock(at(0, 1, 3), "minecraft:sculk_sensor[waterlogged=true]"), setblock(at(3, 1, 3), "minecraft:glass"),
                             lock.sync(), smash(at(3, 1, 3))))
        clear(at)
        step("an armor stand falls onto one, and stands there: it hears it again and again", ticks=120, heard=True,
             action=lambda: (setblock(at(0, 1, 3), "minecraft:sculk_sensor"), lock.sync(),
                             stand(0, 3, 3)))
        clear(at)
        step("the console sets two sensors out of each other's hearing, and amethyst beside the first", ticks=6, heard=True,
             action=lambda: (setblock(at(-4, 1, 3), "minecraft:sculk_sensor"), setblock(at(-3, 1, 3), "minecraft:amethyst_block"),
                             setblock(at(5, 1, 3), "minecraft:sculk_sensor"), setblock(at(-7, 1, 3), "minecraft:glass")))
        step("glass breaks before the first: the amethyst rings, and the second hears that", ticks=70, heard=True, action=lambda: smash(at(-7, 1, 3)))
        clear(at)
        # A comparator that nothing reads anew gives what its tag says: the signal at the back of a calibrated sensor.
        step("B sets a calibrated sensor", lambda: (b.select(3), b.use(at(0, 0, 3))), ticks=6, heard=True)
        step("glass breaks before it: it clicks for ten ticks", ticks=40, heard=True,
             action=lambda: (setblock(at(0, 1, 9), "minecraft:glass"), lock.sync(), smash(at(0, 1, 9))))
        step("...sixteen blocks from it: heard", ticks=40, heard=True,
             action=lambda: (setblock(at(0, 1, 19), "minecraft:glass"), lock.sync(), smash(at(0, 1, 19))))
        for back in ("north", "south"):
            z = 2 if back == "north" else 4
            for signal in (12, 13):
                step(f"{signal} from the {back} of one that looks away from it: a block that breaks", ticks=40, heard=True,
                     # (One after another: in which order several of one tick are told is a hash set's.)
                     action=lambda: (setblock(at(0, 1, z), "minecraft:air"), lock.sync(), setblock(at(0, 1, 3), "minecraft:air"), lock.sync(),
                                     setblock(at(0, 1, 3), f"minecraft:calibrated_sculk_sensor[facing={'south' if back == 'north' else 'north'}]"), lock.sync(),
                                     setblock(at(0, 1, z), f"minecraft:comparator[facing={back},powered=true]{{OutputSignal:{signal}}}"), lock.sync(),
                                     setblock(at(3, 1, 3), "minecraft:glass"), lock.sync(), smash(at(3, 1, 3))))
        clear(at)
        deafen()

    # What tells whom: one thing after another beside a sensor, and what B is told of it. (The sensor is deaf for most of them:
    # that somebody is near enough is all that is asked.)
    section("sculk_events")
    if console and wanted():
        at = place(96)
        listen()
        hotbar("kStone", "kLever", None, None, None, None, None, None, "kOakDoor")
        b.give(40, "kSnowball", 16)
        for slot, item in ((2, "kWaterBucket"), (3, "kFlintAndSteel"), (5, "kShears"), (6, "kIronHelmet"), (7, "kShield")):
            b.give(36 + slot, item, 1)      # (one: a stack of more is refused)
        step("the console sets a sensor", lambda: setblock(at(0, 1, 5), "minecraft:sculk_sensor"), ticks=6, heard=True)
        step("B pulls a lever twice", ticks=8, heard=True,
             action=lambda: (b.select(1), b.use(at(1, 0, 3)), beat(1), b.use(at(1, 1, 3)), beat(1), b.use(at(1, 1, 3))))
        step("B presses a button of stone, which comes out again", ticks=30, heard=True,
             action=lambda: (setblock(at(-1, 1, 3), "minecraft:stone_button[face=floor]"), lock.sync(), b.use(at(-1, 1, 3))))
        step("B sets a door, opens and shuts it", ticks=8, heard=True,
             action=lambda: (b.select(8), b.use(at(2, 0, 3)), beat(1), b.use(at(2, 1, 3)), beat(1), b.use(at(2, 1, 3))))
        step("B breaks the door", ticks=8, heard=True, action=lambda: b.dig(at(2, 1, 3)))
        for name, block, times in (("a fence gate", "oak_fence_gate", 2), ("a trapdoor", "oak_trapdoor", 2), ("a note block", "note_block", 1),
                                   ("a daylight detector", "daylight_detector", 1), ("a bell", "bell[facing=south]", 1),
                                   ("a cake", "cake", 1), ("a composter", "composter", 1), ("a lit candle", "candle[lit=true]", 1),
                                   ("a decorated pot", "decorated_pot", 1), ("a comparator", "comparator", 1),
                                   ("a chiseled bookshelf", "chiseled_bookshelf[facing=north]", 1), ("a respawn anchor", "respawn_anchor", 1),
                                   ("a sweet berry bush", "sweet_berry_bush[age=3]", 1), ("a copper golem statue", "copper_golem_statue", 1)):
            # (Of two uses each is in a loop of its own: what is told of the first hangs on whether the second is in the same.)
            step(f"B uses {name}, with nothing in the hand", ticks=6, heard=True, chance=True,
                 action=lambda: (b.give(44, None), b.select(8), setblock(at(1, 1, 2), f"minecraft:{block}"), lock.sync(),
                                 *((against(at(1, 1, 2), NORTH), lock.sync()) for _ in range(times))))
        for name, block in (("a chest", "chest"), ("a barrel", "barrel"), ("a shulker box", "shulker_box"), ("an ender chest", "ender_chest"),
                            ("a furnace", "furnace")):
            step(f"B opens and shuts {name}", ticks=12, heard=True, chance=True,
                 action=lambda: (setblock(at(1, 1, 2), f"minecraft:{block}"), lock.sync(), b.use(at(1, 1, 2)), beat(2),
                                 b.close()))
        idle(12)                                        # (the berries of a while ago land where they may: they are heard to)
        console("kill @e[type=minecraft:item]")
        idle(6)
        step("the console takes what is there", lambda: setblock(at(1, 1, 2), "minecraft:air"), ticks=6, heard=True)
        step("B empties a bucket of water, and the console takes it", ticks=4, heard=True,
             action=lambda: (b.select(2), b.look(0.0, 60.0), b.c.send("use_item", mc.varint(0) + mc.varint(900) + struct.pack(">ff", 0.0, 60.0)),
                             lock.sync(), fill(at(-6, 1, 0), at(6, 2, 10), "minecraft:air replace minecraft:water"), b.look(0.0, 0.0)))
        step("B lights the ground, and TNT", ticks=4, heard=True,
             action=lambda: (b.select(3), b.use(at(1, 0, 2)), beat(1), setblock(at(-1, 1, 2), "minecraft:tnt"), lock.sync(), b.use(at(-1, 1, 2))))
        step("the TNT burns down, and goes off", ticks=90, heard=True, chance=True,
             action=lambda: (setblock(at(4, 0, 7), "minecraft:water"),      # (in water it breaks nothing: which blocks go is chance)
                             console("tp @e[type=minecraft:tnt] {} {} {}".format(at(4, 0, 0)[0] + 0.5, at(0, 0, 0)[1], at(0, 0, 7)[2] + 0.5))))
        step("the console puts out the fire, and lays grass", ticks=6, heard=True,
             action=lambda: (setblock(at(1, 1, 2), "minecraft:air"), fill(at(-3, 0, -3), at(5, 0, 8), "minecraft:grass_block")))
        # (Three blocks off: after a tick the ball is a block and a half on, and at two it would be on the stone's very edge. A little
        # upwards: how fast it goes is drawn, and of those that are thrown straight on one in twelve is a block further after that tick.)
        step("B throws a snowball at a stone before it", ticks=14, heard=True,
             action=lambda: (setblock(at(0, 2, 3), "minecraft:stone"), lock.sync(), b.select(4), b.look(0.0, -8.0),
                             b.c.send("use_item", mc.varint(0) + mc.varint(901) + struct.pack(">ff", 0.0, -8.0)), lock.sync(), b.look(0.0, 0.0)))
        step("B shears a sheep, and hits it", ticks=8, heard=True, chance=True,
             action=lambda: (setblock(at(0, 2, 3), "minecraft:air"),
                             summon("sheep", 1, 1, 2, ' {NoAI:1b,Silent:1b,Tags:["heard"]}'), beat(3),
                             b.select(5), b.c.send("interact", mc.interact(_newest(b, "kSheep"))), beat(1),
                             b.c.send("attack", mc.varint(_newest(b, "kSheep")))))
        step("...and the console kills it", ticks=30, heard=True, chance=True, action=lambda: console("kill @e[tag=heard]"))
        step("B puts a helmet on, by its use", ticks=6, heard=True,
             action=lambda: (b.select(6), b.c.send("use_item", mc.varint(0) + mc.varint(902) + struct.pack(">ff", 0.0, 0.0))))
        step("B holds a shield up, and lets it down", ticks=6, heard=True,
             action=lambda: (b.select(7), b.c.send("use_item", mc.varint(0) + mc.varint(903) + struct.pack(">ff", 0.0, 0.0)), beat(2),
                             b.action(6)))
        step("B casts a fishing rod at the ground, and draws it in", ticks=14, heard=True,
             action=lambda: (b.give(40, "kFishingRod", 1), b.select(4), lock.sync(),
                             b.c.send("use_item", mc.varint(0) + mc.varint(905) + struct.pack(">ff", 0.0, 60.0)), beat(8),
                             b.c.send("use_item", mc.varint(0) + mc.varint(906) + struct.pack(">ff", 0.0, 60.0)), beat(1),
                             b.select(7)))      # (the shield again: the next step but one holds it up)
        # From here on a shrieker is who is near enough: it hears none of this, so nothing of one step is left to the next (what a
        # sensor makes of a drop that lands somewhere is chance). Sixteen kinds of event, each by what is always the same.
        step("a shrieker stands where the sensor did", ticks=4, action=lambda: setblock(at(0, 1, 5), "minecraft:sculk_shrieker"))
        step("B holds the shield up, and throws it away", ticks=6, heard=True, chance=True,
             action=lambda: (b.c.send("use_item", mc.varint(0) + mc.varint(904) + struct.pack(">ff", 0.0, 0.0)), beat(2), b.action(5)))
        console("kill @e[type=minecraft:item]")
        idle(2)
        step("the console sets a piston beside a block of redstone, a stone before it, and takes the redstone", ticks=12, heard=True,
             action=lambda: (setblock(at(-3, 1, 5), "minecraft:stone"), setblock(at(-3, 1, 6), "minecraft:piston[facing=north]"), lock.sync(),
                             setblock(at(-3, 1, 7), "minecraft:redstone_block"), beat(4),
                             setblock(at(-3, 1, 7), "minecraft:air")))
        use_item = lambda n, pitch=0.0: b.c.send("use_item", mc.varint(0) + mc.varint(n) + struct.pack(">ff", 0.0, pitch))
        step("the console hangs a string between two hooks, and takes it", ticks=14, heard=True,
             action=lambda: (setblock(at(-4, 1, 2), "minecraft:stone"), setblock(at(0, 1, 2), "minecraft:stone"), lock.sync(),
                             setblock(at(-3, 1, 2), "minecraft:tripwire_hook[facing=east]"), lock.sync(),
                             setblock(at(-1, 1, 2), "minecraft:tripwire_hook[facing=west]"), lock.sync(),
                             setblock(at(-2, 1, 2), "minecraft:tripwire"), beat(2), setblock(at(-2, 1, 2), "minecraft:air")))
        step("an armor stand comes down on slime, and is thrown up", ticks=40, heard=True,
             action=lambda: (setblock(at(2, 1, 6), "minecraft:slime_block"), lock.sync(), stand(2, 5, 6)))
        step("...another into the water", ticks=20, heard=True,
             action=lambda: (console("kill @e[type=minecraft:armor_stand]"), setblock(at(2, 1, 6), "minecraft:air"), lock.sync(),
                             setblock(at(3, 0, 6), "minecraft:water"), lock.sync(), stand(3, 4, 6)))
        step("a chicken comes down, and beats its wings", ticks=20, heard=True,
             action=lambda: (console("kill @e[type=minecraft:armor_stand]"), setblock(at(3, 0, 6), "minecraft:grass_block"), lock.sync(),
                             summon("chicken", 1, 8, 5, " {Silent:1b}")))
        step("B lets a pig out of its egg, and the console kills both", ticks=4, heard=True, chance=True,
             action=lambda: (console("kill @e[type=minecraft:chicken]"), b.give(36, "kPigSpawnEgg", 1), b.select(0), b.use(at(1, 0, 2)), lock.sync(),
                             console("kill @e[type=minecraft:pig]")))
        step("B fills a bucket with water", ticks=4, heard=True,
             action=lambda: (setblock(at(0, 0, 1), "minecraft:water"), b.give(36, "kBucket", 1), b.look(0.0, 60.0), lock.sync(), use_item(905, 60.0),
                             lock.sync(), b.look(0.0, 0.0), setblock(at(0, 0, 1), "minecraft:grass_block")))
        idle(25)                                        # (what the two left lands where it may, and is in the way)
        console("kill @e[type=minecraft:item]")
        idle(6)
        water = {"kPotionContents": b"\x01" + mc.varint(0) + b"\x00" + mc.varint(0) + b"\x00"}     # (minecraft:water: no colour, nothing more)
        step("B fills a bottle, and empties one onto dirt", ticks=4, heard=True,
             action=lambda: (setblock(at(0, 0, 1), "minecraft:water"), b.give(36, "kGlassBottle", 1), b.look(0.0, 60.0), lock.sync(), use_item(907, 60.0),
                             lock.sync(), b.look(0.0, 0.0), setblock(at(0, 0, 1), "minecraft:grass_block"), setblock(at(1, 0, 2), "minecraft:dirt"),
                             b.give(36, "kPotion", 1, water), lock.sync(), b.use(at(1, 0, 2)), lock.sync(), setblock(at(1, 0, 2), "minecraft:grass_block")))
        step("a bottle of water breaks on a campfire, and puts it out", ticks=20, heard=True,
             action=lambda: (setblock(at(2, 1, 6), "minecraft:campfire"), lock.sync(),
                             summon("splash_potion", 2, 5, 6, ' {Item:{id:"minecraft:splash_potion",count:1,components:'
                                    '{"minecraft:potion_contents":"minecraft:water"}}}')))
        step("a dispenser fills a bottle, and empties it", ticks=16, heard=True,
             action=lambda: (setblock(at(2, 1, 6), "minecraft:air"), lock.sync(), setblock(at(-2, 0, 5), "minecraft:water"), lock.sync(),
                             setblock(at(-2, 1, 5), 'minecraft:dispenser[facing=down]{Items:[{Slot:0b,id:"minecraft:glass_bottle",count:1}]}'), lock.sync(),
                             setblock(at(-2, 2, 5), "minecraft:redstone_block"), beat(6), setblock(at(-2, 2, 5), "minecraft:air"), lock.sync(),
                             setblock(at(-2, 0, 5), "minecraft:dirt"), beat(6), setblock(at(-2, 2, 5), "minecraft:redstone_block")))
        step("the console takes the dispenser", ticks=4,
             action=lambda: (setblock(at(-2, 2, 5), "minecraft:air"), lock.sync(), setblock(at(-2, 1, 5), "minecraft:air"), lock.sync(),
                             setblock(at(-2, 0, 5), "minecraft:grass_block")))
        step("B blows a horn, and takes something else into the hand", ticks=4, heard=True,
             action=lambda: (b.give(36, "kGoatHorn", 1), lock.sync(), use_item(908), lock.sync(), b.select(8), lock.sync(), b.select(0)))
        step("B puts a crystal on obsidian", ticks=4, heard=True,
             action=lambda: (setblock(at(1, 0, 2), "minecraft:obsidian"), b.give(36, "kEndCrystal", 1), lock.sync(), b.use(at(1, 0, 2))))
        step("...which is killed", ticks=4, heard=True, action=lambda: console("kill @e[type=minecraft:end_crystal]"))
        step("a dragon that only hangs there is killed", ticks=4, heard=True,
             action=lambda: (setblock(at(1, 0, 2), "minecraft:grass_block"), summon("ender_dragon", 2, 5, 3, " {NoAI:1b,Silent:1b}"), beat(2),
                             console("kill @e[type=minecraft:ender_dragon]")))
        # (One that hovers sits: its wings go a tenth of their turn a tick, and are heard in the ninth tick and the nineteenth.)
        step("...and one that hovers beats its wings", ticks=22, heard=True,
             action=lambda: summon("ender_dragon", 2, 6, 3, " {Silent:1b}"))
        step("...until it is killed too", ticks=4, heard=True, action=lambda: console("kill @e[type=minecraft:ender_dragon]"))
        falls = "Motion:[0.0d,-0.5d,0.0d]"
        step("a trident comes down", ticks=14, heard=True, action=lambda: summon("trident", 2, 4, 6, f" {{{falls}}}"))
        step("a wind charge comes down, and bursts", ticks=12, heard=True,
             action=lambda: (console("kill @e[type=minecraft:trident]"), summon("wind_charge", 2, 4, 6, f" {{{falls},acceleration_power:0d}}")))
        step("a ghast's fireball with no power in it comes down, and goes off", ticks=14, heard=True,
             action=lambda: summon("fireball", 2, 4, 6, f" {{{falls},acceleration_power:0d,ExplosionPower:0b}}"))
        step("a rocket goes up, and off", ticks=8, heard=True, action=lambda: summon("firework_rocket", 2, 2, 6, " {LifeTime:3}"))
        console("gamerule minecraft:fire_spread_radius_around_player 0")
        idle(3)
        step("lightning strikes: in its first tick, and lights nothing", ticks=2, heard=True, action=lambda: summon("lightning_bolt", 2, 1, 6))
        console("kill @e[type=minecraft:lightning_bolt]")       # (how often it is seen again is drawn)
        console("gamerule minecraft:fire_spread_radius_around_player 128")
        idle(3)
        step("B has a record played, and takes it out", ticks=6, heard=True, chance=True,
             action=lambda: (setblock(at(1, 1, 2), "minecraft:jukebox"), b.give(36, "kMusicDisc13", 1), lock.sync(), b.use(at(1, 1, 2)), beat(45),
                             b.select(8), b.use(at(1, 1, 2))))
        console("kill @e[type=minecraft:item]")
        idle(2)
        step("B has trousers on, and has none again", ticks=4, heard=True,
             action=lambda: (b.give(7, "kIronLeggings", 1), lock.sync(), b.give(7, None)))
        step("B drinks a bucket of milk", ticks=4, heard=True,      # (by its own ticks, which are loops: over with the action)
             action=lambda: (b.give(36, "kMilkBucket", 1), b.select(0), use_item(906), *(lock.sync() for _ in range(40))))
        step("sand comes down from three blocks up, and an armor stand", ticks=30, heard=True,
             action=lambda: (setblock(at(3, 4, 5), "minecraft:sand"),
                             stand(2, 3, 6)))
        clear(at)
        deafen()

    # A shrieker shrieks for a player alone, and one that may summon warns: the darkness, and from the second warning on what is
    # heard of the warden, nearer each time. (B's count of them is asked for with /data: /warden_spawn_tracker is not ours.)
    section("sculk_shriekers")
    if console and wanted():
        at = place(98)
        listen()
        hotbar("kSculkShrieker", "kStone")
        b.give(38, "kSnowball", 16)
        console("difficulty easy")
        idle(3)
        count = lambda: b.c.send("chat_command", mc.mc_str("data get entity @s warden_spawn_tracker.warning_level"))
        step("B sets a shrieker, and steps on it: it shrieks, and warns nobody", ticks=100, heard=True, said=True,
             action=lambda: (b.select(0), b.use(at(0, 0, 3)), lock.sync(), to(0, 2, 3), *(lock.sync() for _ in range(8)),
                             to(0, 1, 0), count()))     # (a player's own tick goes on in a game that stands)
        step("an armor stand on it: nothing", ticks=20, heard=True,
             action=lambda: stand(0, 3, 3))
        # (What /tp takes somewhere is "on the ground" until it moves, and an item at rest moves every fourth tick, by its id: it asks
        # the shrieker at once, hanging over it, or when it has come down. Either is over with the action.)
        step("a stone that B threw comes down on it: it shrieks for B", ticks=20, heard=True, chance=True,
             action=lambda: (console("kill @e[type=minecraft:armor_stand]"), b.select(1), b.action(5), lock.sync(),
                             console("tp @e[type=minecraft:item] {} {} {}".format(at(0, 0, 0)[0] + 0.5, at(0, 2, 0)[1], at(0, 0, 3)[2] + 0.5)), beat(8)))
        step("...and is over", ticks=100, about=[at(0, 1, 3)], action=lambda: console("kill @e[type=minecraft:item]"))
        # (Thrown from the middle of a block it ends its first tick, in which it is heard, on the edge of one: from a quarter further.)
        console("tp {} {} {} {}".format(name_b, at(0, 0, 0)[0] + 0.5, at(0, 1, 0)[1], at(0, 0, 0)[2] + 0.75))
        idle(3)
        step("a snowball of B's lands by a sensor: the shrieker hears that click, for B", ticks=110, heard=True,
             action=lambda: (setblock(at(1, 1, 5), "minecraft:sculk_sensor"), setblock(at(0, 2, 6), "minecraft:stone"), b.select(2), b.look(0.0, 0.0),
                             lock.sync(), b.c.send("use_item", mc.varint(0) + mc.varint(905) + struct.pack(">ff", 0.0, 0.0))))
        for what, blow in (("armor_stand", "arrow"), ("cushion", "player_attack")):
            step(f"B breaks a {what} by the sensor: the shrieker shrieks for B, who is not what died", ticks=110, heard=True, chance=True,
                 action=lambda: (console("summon minecraft:{} {} {} {} {{Tags:[it]}}".format(what, at(3, 0, 0)[0] + 0.5, at(0, 1, 0)[1], at(0, 0, 5)[2] + 0.5)), lock.sync(),
                                 console(f"damage @e[tag=it,limit=1] 10 minecraft:{blow} by {name_b}")))
        step("the console takes the sensor and the stone", ticks=4,
             action=lambda: (setblock(at(1, 1, 5), "minecraft:air"), lock.sync(), setblock(at(0, 2, 6), "minecraft:air")))
        step("the console sets one that may summon, and a sensor beside it", ticks=6, heard=True,
             action=lambda: (setblock(at(0, 1, 3), "minecraft:air"), lock.sync(),
                             setblock(at(0, 1, 3), "minecraft:sculk_shrieker[can_summon=true]"), setblock(at(3, 1, 3), "minecraft:sculk_sensor")))
        step("glass breaks by itself: the sensor clicks, and the shrieker is still", ticks=50, heard=True,
             action=lambda: (setblock(at(5, 1, 3), "minecraft:glass"), lock.sync(), smash(at(5, 1, 3))))
        console("gamerule minecraft:spawn_wardens false")
        idle(3)
        step("B sets a stone, and no warden may come: it shrieks and warns nobody", ticks=100, heard=True, said=True,
             action=lambda: (b.select(1), b.use(at(1, 0, 1)), beat(1), count()))
        console("gamerule minecraft:spawn_wardens true")
        idle(3)
        for time_ in ("first", "second", "third"):
            step(f"B breaks and sets the stone: the {time_} warning", ticks=230, heard=True, said=True,
                 action=lambda: (b.dig(at(1, 1, 1)), beat(12), count()))
            step(f"...and it is put back unheard ({time_})", lambda: setblock(at(1, 1, 1), "minecraft:stone"), ticks=2, heard=True)
        # Twenty tries for a warden, five blocks about, each at a block with a whole top that has nothing on it: one is made there, and
        # heard, before it is asked whether it has room. So with slabs on all of that ground nobody tries - the two stand beyond it:
        # a block that somebody stands on is a floor with no room, and how many of the tries fall on it is drawn -; and with a floor
        # over all of it, and a roof two blocks above, every try is heard. (Where there is room one comes: mob_steps/warden.py.) Nobody
        # walks there, which the sensor would hear.
        about_it = lambda y0, y1: (*at(-5, y0, -2), *at(5, y1, 8))
        aside = lambda x, z: console("tp {} {} {} {}".format(name_a, at(x, 0, 0)[0] + 0.5, at(0, 1, 0)[1], at(0, 0, z)[2] + 0.5))
        setblock(at(1, 1, 1), "minecraft:air")
        to(0, 1, -4)
        aside(3, -5)
        idle(3)
        console("fill {} {} {} {} {} {} minecraft:stone_slab keep".format(*about_it(1, 1)))
        setblock(at(1, 2, 1), "minecraft:stone")
        idle(3)
        step("...the fourth, and no floor for a warden: what answers is heard", ticks=230, heard=True, said=True, chance=True,
             action=lambda: (b.dig(at(1, 2, 1)), beat(12), count()))
        setblock(at(1, 2, 1), "minecraft:stone")
        for y0, y1 in ((3, 3), (6, 7)):
            console("fill {} {} {} {} {} {} minecraft:stone".format(*about_it(y0, y1)))
        idle(3)
        step("...again, and a floor with no room over it: a warden is heard at each of twenty tries, and then what answers", ticks=110,
             heard=True, said=True, chance=True, action=lambda: (b.dig(at(1, 2, 1)), beat(12), count()))
        step("it is asked for: there is none", ticks=4, said=True,
             action=lambda: b.c.send("chat_command", mc.mc_str("data get entity @e[type=minecraft:warden,limit=1] Health")))
        console("fill {} {} {} {} {} {} minecraft:air replace minecraft:stone".format(*about_it(3, 7)))
        console("fill {} {} {} {} {} {} minecraft:air replace minecraft:stone_slab".format(*about_it(1, 1)))
        to(0, 1, 0)
        aside(3, -2)
        idle(3)
        console("difficulty peaceful")
        console(f"effect clear {name_b}")
        console(f"effect clear {name_a}")
        clear(at)
        deafen()

    # ---- the big dripleaf and the eyeblossom (server/blocks/dripleaf.cpp)
    section("dripleaf")
    if console and wanted():
        at = place(75)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kBigDripleaf", "kBoneMeal")
        step("clay", ticks=4, action=lambda: fill(at(-4, 0, 3), at(4, 0, 3), "minecraft:clay"))
        step("B places a big dripleaf on clay, and one on it: the lower one is a stem", ticks=4,
             action=lambda: (b.select(0), b.use(at(0, 0, 3)), lock.sync(), b.use(at(0, 1, 3))))
        step("bone meal on the leaf, and on the stem: two higher", ticks=4,
             action=lambda: (b.select(1), b.use(at(0, 2, 3)), lock.sync(), b.use(at(0, 1, 3))))
        step("bone meal on a small dripleaf under a stone: a big one, as high as there is room", ticks=4,
             action=lambda: (setblock(at(4, 3, 3), "minecraft:stone"), setblock(at(4, 1, 3), "minecraft:small_dripleaf[half=lower]"),
                             setblock(at(4, 2, 3), "minecraft:small_dripleaf[half=upper]"), lock.sync(), b.use(at(4, 1, 3))))
        step("an armor stand on a leaf: it leans, lets go, and is up again", ticks=135,
             action=lambda: (setblock(at(2, 1, 3), "minecraft:big_dripleaf"), lock.sync(),
                             console("summon armor_stand {} {} {}".format(at(2, 0, 0)[0] + 0.5, at(0, 2, 0)[1], at(0, 0, 3)[2] + 0.5))))
        step("a signal beside one that leans: up; and what stands on it then does not tilt it", ticks=30,
             action=lambda: (console("tp @e[type=minecraft:armor_stand] ~ -200 ~"), setblock(at(-2, 1, 3), "minecraft:big_dripleaf[tilt=partial]"),
                             lock.sync(), setblock(at(-3, 1, 3), "minecraft:redstone_block"), lock.sync(),
                             console("summon armor_stand {} {} {}".format(at(-2, 0, 0)[0] + 0.5, at(0, 2, 0)[1], at(0, 0, 3)[2] + 0.5))))
        step("a snowball from above: down at once, signal or not, and up a hundred ticks on", ticks=125,
             action=lambda: (console("tp @e[type=minecraft:armor_stand] ~ -200 ~"),
                             setblock(at(-2, 4, 3), 'minecraft:dispenser[facing=down]{Items:[{Slot:0b,id:"minecraft:snowball",count:1}]}'),
                             lock.sync(), setblock(at(-2, 5, 3), "minecraft:redstone_block")))
        step("the clay under the column goes: stem by stem it breaks", ticks=12, action=lambda: setblock(at(0, 0, 3), "minecraft:air"))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("tp @e[type=minecraft:armor_stand] ~ -200 ~"), console("kill @e[type=minecraft:item]"),
                             fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"), fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    section("eyeblossom")
    if console and wanted():
        at = place(76)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kClosedEyeblossom")
        # (One alone: which of several a random tick finds first is chance, and the rest follow it at ticks that
        # are drawn - the scenario eyeblossoms_follow_each_other has them.)
        flower = at(0, 1, 3)
        step("B places an eyeblossom by day", ticks=4, action=lambda: (console("time set 1000"), b.select(0), b.use(at(0, 0, 3))))
        step("night, with random ticks: it opens, heard at length", ticks=1200, about=[flower],
             until=lambda blocks: blocks.get(flower) == mc.BLOCK["kOpenEyeblossom"], action=lambda: (console("time set 14000"), speed(64)))
        step("...and by day it shuts", ticks=1200, about=[flower], until=lambda blocks: blocks.get(flower) == mc.BLOCK["kClosedEyeblossom"],
             action=lambda: console("time set 1000"))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (speed(0), console("time set 6000"), console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 4, 6), "minecraft:air")))
        speed(rest_speed)

    # ---- the decorated pot (server/blocks/decorated_pots.cpp)
    section("decorated")
    if console and wanted():
        at = place(77)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kDecoratedPot", "kStone")
        b.give(36 + 2, "kIronPickaxe", 1)
        b.give(36 + 8, None)
        sherds = '{sherds:{front:"minecraft:angler_pottery_sherd",back:{id:"minecraft:brick"}},item:{id:"minecraft:stone",count:64}}'
        step("B places a pot", lambda: (b.select(0), b.use(at(0, 0, 3))), ticks=4, shown=True)
        step("...puts three stones into it, one a click, and clicks it with an empty hand: it refuses", ticks=6, shown=True,
             action=lambda: (b.select(1), [(b.use(at(0, 1, 3)), lock.sync()) for _ in range(3)], b.select(8), b.use(at(0, 1, 3))))
        step("...and breaks it with a pickaxe: cracked as it goes, and what it held lies there", ticks=6, shown=True,
             action=lambda: (b.select(2), b.dig(at(0, 1, 3))))
        step("one with sherds and a full stack, a comparator behind it: fifteen", ticks=6, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(2, 1, 3), "minecraft:decorated_pot" + sherds),
                             setblock(at(2, 1, 4), "minecraft:comparator[facing=north]"), setblock(at(2, 1, 5), "minecraft:redstone_wire")))
        step("a hopper under it takes the stones, one every eight ticks", ticks=40,
             action=lambda: setblock(at(2, 0, 3), "minecraft:hopper"))
        # (What a pot held is spilled in stacks of a size that is drawn: one alone, to be compared.)
        one = sherds.replace("count:64", "count:1")
        step("another, destroyed by the console: itself, with its sherds - and the stone it held", ticks=6, shown=True,
             action=lambda: (setblock(at(4, 1, 3), "minecraft:decorated_pot" + one), lock.sync(), setblock(at(4, 1, 3), "minecraft:air destroy")))
        step("a snowball from above on another: its sherds, and what it held", ticks=20, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(-2, 1, 3), "minecraft:decorated_pot" + one),
                             setblock(at(-2, 4, 3), 'minecraft:dispenser[facing=down]{Items:[{Slot:0b,id:"minecraft:snowball",count:1}]}'),
                             lock.sync(), setblock(at(-2, 5, 3), "minecraft:redstone_block")))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- anvils (server/blocks/falling.cpp, server/blocks/anvil.cpp; what its menu makes is container_probe's)
    section("anvils")
    if console and wanted():
        at = place(78)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kAnvil", "kStone")
        step("B places an anvil looking south, and one looking east", ticks=4,
             action=lambda: (b.select(0), b.use(at(0, 0, 3)), b.look(-90.0, 0.0), b.use(at(1, 0, 3)), b.look(0.0, 0.0)))
        step("B places a stone, an anvil on it, and breaks the stone: the anvil falls, and is heard to land", ticks=20,
             action=lambda: (b.select(1), b.use(at(-2, 0, 3)), b.select(0), b.use(at(-2, 1, 3)), lock.sync(), b.dig(at(-2, 1, 3))))
        step("one set in the air over a torch: it breaks there, and is heard to", ticks=30,
             action=lambda: (setblock(at(3, 1, 3), "minecraft:torch"), setblock(at(3, 5, 3), "minecraft:chipped_anvil[facing=west]")))
        # (From twenty blocks up the chance that it is the worse for it is one.)
        step("one from twenty-two blocks up: chipped where it lands, turned as it was", ticks=60,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(-4, 23, 3), "minecraft:anvil[facing=east]")))
        step("a damaged one from as high: it is no more", ticks=60,
             action=lambda: setblock(at(-4, 24, 4), "minecraft:damaged_anvil"))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- suspicious sand and gravel, and the brush (server/blocks/brushing.cpp)
    section("brush")
    if console and wanted():
        at = place(79)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kStone", "kSuspiciousSand")
        b.give(36, "kBrush", 1)     # (one to a stack)
        idle(3)
        # B's eyes are 2.62 above the block it stands on; the middle of the north face of a block three ahead, on the
        # ground, is 2.5 away and 1.12 below them. (Three, not two: what comes out lies before that face, to be picked
        # up at once - and a bot a block from it would have it before anybody was shown it.)
        down = math.degrees(math.atan2(1.12, 2.5))
        spot = at(0, 1, 3)
        brush = lambda: (b.look(0.0, down), b.select(0), b.use(spot, face=NORTH, cursor=side[NORTH]))
        sand, gravel = mc.BLOCK["kSuspiciousSand"], mc.BLOCK["kSuspiciousGravel"]
        step("B places suspicious sand", lambda: (b.select(1), b.use(at(2, 0, 3))), ticks=4, shown=True)
        step("suspicious gravel set in the air: it falls, and is gone where it lands", ticks=30, shown=True,
             action=lambda: setblock(at(-2, 5, 3), "minecraft:suspicious_gravel"))
        # A stroke is the brush's tenth tick, and a player's ticks are not the game's: one that stands still for the
        # probe gives its players a tick with every loop. How often a block is brushed while the game takes its ten
        # ticks between two strokes that count is chance - what is compared is what becomes of the block (`about`).
        step("sand that holds three diamonds, brushed out: it shows more of them thrice, and they lie before it", ticks=600,
             shown=True, about=[spot], until=lambda blocks: blocks.get(spot) == mc.BLOCK["kSand"],
             action=lambda: (setblock(spot, 'minecraft:suspicious_sand{item:{id:"minecraft:diamond",count:3}}'), lock.sync(), brush()))
        step("B lets go of the brush", lambda: b.action(6), ticks=4, shown=True)
        step("gravel that names a table, brushed until it shows twice: what it holds is drawn at the first stroke", ticks=200,
             shown=True, about=[spot], until=lambda blocks: blocks.get(spot) == gravel + 2,
             action=lambda: (console("kill @e[type=minecraft:item]"),
                             setblock(spot, 'minecraft:suspicious_gravel{LootTable:"minecraft:archaeology/trail_ruins_common",LootTableSeed:7L}'),
                             lock.sync(), brush()))
        step("B lets go: forty ticks on it settles, two strokes every four ticks", lambda: b.action(6), ticks=200, shown=True,
             about=[spot], until=lambda blocks: blocks.get(spot) == gravel)
        step("B brushes it out: what its table made", ticks=600, shown=True, about=[spot], action=brush,
             until=lambda blocks: blocks.get(spot) == mc.BLOCK["kGravel"])
        step("the console clears the brushed place", ticks=6, loose=True,
             action=lambda: (b.action(6), console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block")))
    section("bookshelf")
    if console and wanted():
        at = place(80)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kChiseledBookshelf", "kBook", "kStone", "kStone")
        b.give(36 + 2, "kEnchantedBook", 1)
        for slot in range(4, 9):
            b.give(36 + slot, None)
        idle(3)
        # The sixth of the front that is clicked: columns from the left of who looks at it, the upper row first.
        sixth = lambda pos, column, row: b.use(pos, face=NORTH, cursor=(0.9 - 0.4 * column, 0.75 - 0.5 * row, 0.0))
        shelf = at(0, 1, 3)
        clear = lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                         fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block"))
        step("a comparator and dust behind where the bookshelf will be; B puts one on the ground", ticks=4, shown=True,
             action=lambda: (setblock(at(0, 1, 5), "minecraft:redstone_wire"), setblock(at(0, 1, 4), "minecraft:comparator[facing=north]"),
                             lock.sync(), b.select(0), b.use(at(0, 0, 3))))
        step("B puts a book into its upper left sixth", lambda: (b.select(1), sixth(shelf, 0, 0)), ticks=6, shown=True)
        step("...an enchanted one into the lower right", lambda: (b.select(2), sixth(shelf, 2, 1)), ticks=6, shown=True)
        step("a stone on the empty middle: nothing; a book onto the first book takes it out", ticks=6, shown=True,
             action=lambda: (b.select(3), sixth(shelf, 1, 0), lock.sync(), b.select(1), sixth(shelf, 0, 0)))
        step("an empty hand takes the enchanted one; a click on its top, and one of the off hand: nothing", ticks=6, shown=True,
             action=lambda: (b.select(8), sixth(shelf, 2, 1), lock.sync(), b.use(shelf, face=1, cursor=(0.5, 1.0, 0.5)),
                             b.use(shelf, face=NORTH, hand=1, cursor=(0.5, 0.75, 0.0))))
        step("a hopper over it with two books and an apple: the books come into it, one a slot", ticks=30, shown=True,
             action=lambda: setblock(at(0, 2, 3), 'minecraft:hopper{Items:[{Slot:0b,id:"minecraft:apple",count:1},'
                                                  '{Slot:1b,id:"minecraft:book",count:2}]}'))
        step("a hopper under it takes them out again", ticks=30, shown=True,
             action=lambda: (setblock(at(0, 2, 3), "minecraft:air"), lock.sync(), setblock(at(0, 0, 3), "minecraft:hopper")))
        step("the console clears the place", action=clear, ticks=6)
        step("one with a tag: three books, the fourth slot touched last - and a comparator behind it", ticks=4, shown=True,
             action=lambda: (setblock(at(0, 1, 3), 'minecraft:chiseled_bookshelf[slot_1_occupied=true]{Items:[{Slot:1b,id:"minecraft:book",'
                                                   'count:1},{Slot:4b,id:"minecraft:written_book",count:1},{Slot:9b,id:"minecraft:book",count:1},'
                                                   '{Slot:2b,id:"minecraft:stone",count:1}],last_interacted_slot:3}'),
                             lock.sync(), setblock(at(0, 1, 4), "minecraft:comparator[facing=north]"),
                             setblock(at(0, 1, 5), "minecraft:redstone_wire")))
        step("B takes the book its state does not show: nothing; the one it shows: taken", ticks=6, shown=True,
             action=lambda: (b.select(8), sixth(at(0, 1, 3), 1, 1), lock.sync(), sixth(at(0, 1, 3), 1, 0)))
        step("the console destroys it: itself is gone, what it held lies there", ticks=4, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), lock.sync(), setblock(at(0, 1, 3), "minecraft:air destroy")))
        step("the console clears the place", action=clear, ticks=6)
        speed(rest_speed)

    section("jukebox")
    if console and wanted():
        at = place(81)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kJukebox", "kStone", "kStone", "kStone")
        b.give(36 + 1, "kMusicDisc13", 1)       # (one to a stack: a stack of more is none)
        b.give(36 + 2, "kMusicDiscCat", 1)
        for slot in range(4, 9):
            b.give(36 + slot, None)
        idle(3)
        box = at(0, 1, 3)
        clear = lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                         fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block"))
        step("a comparator and dust behind where the jukebox will be, a lamp beside it; B puts one on the ground", ticks=4, shown=True,
             action=lambda: (setblock(at(0, 1, 5), "minecraft:redstone_wire"), setblock(at(0, 1, 4), "minecraft:comparator[facing=north]"),
                             setblock(at(1, 1, 3), "minecraft:redstone_lamp"), lock.sync(), b.select(0), b.use(at(0, 0, 3))))
        step("a stone on it: nothing but the stone on top of it", lambda: (b.select(3), b.use(box)), ticks=4, shown=True)
        step("B puts a disc into it: it plays, the lamp is lit, the comparator reads the song", ticks=8, shown=True,
             action=lambda: (b.dig(at(0, 2, 3)), lock.sync(), b.select(1), b.use(box)))
        step("another disc on it: the first flies out, and the song is over", lambda: (b.select(2), b.use(box)), ticks=8, shown=True)
        step("...and goes in at the next click", lambda: b.use(box), ticks=8, shown=True)
        step("an empty hand throws it out", lambda: (b.select(8), b.use(box)), ticks=8, shown=True)
        # (A jukebox that plays holds the hoppers beside it: its signal. One over it gives it a disc and is held.)
        step("a hopper over it with a stone and a disc: the disc goes in and plays, and the hopper is held", ticks=20, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"),
                             setblock(at(0, 2, 3), 'minecraft:hopper{Items:[{Slot:0b,id:"minecraft:stone",count:1},'
                                                   '{Slot:1b,id:"minecraft:music_disc_13",count:1}]}')))
        step("the console clears the place", action=clear, ticks=6)
        tagged = 'minecraft:jukebox{RecordItem:{id:"minecraft:music_disc_cat",count:1}}'
        step("one that a tag gives a disc: its state says none, a comparator reads the song", ticks=6, shown=True,
             action=lambda: (setblock(at(0, 1, 3), tagged), lock.sync(), setblock(at(0, 1, 4), "minecraft:comparator[facing=north]"),
                             setblock(at(0, 1, 5), "minecraft:redstone_wire")))
        step("a hopper under it takes the disc, and the comparator reads nothing", ticks=14, shown=True,
             action=lambda: setblock(at(0, 0, 3), "minecraft:hopper"))
        step("the hopper goes, and the jukebox is set anew", ticks=6, shown=True,
             action=lambda: (setblock(at(0, 0, 3), "minecraft:grass_block"), lock.sync(), setblock(at(0, 1, 3), "minecraft:air"),
                             lock.sync(), setblock(at(0, 1, 3), tagged)))
        step("B clicks it: nothing; the console destroys it: the disc lies there", ticks=6, shown=True,
             action=lambda: (b.select(8), b.use(box), lock.sync(), setblock(box, "minecraft:air destroy")))
        step("one whose song has twenty-five ticks left, a lamp beside it: lit, then dark", ticks=40, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(1, 1, 3), "minecraft:redstone_lamp"), lock.sync(),
                             setblock(box, 'minecraft:jukebox[has_record=true]{RecordItem:{id:"minecraft:music_disc_11",count:1},'
                                           'ticks_since_song_started:1415L}')))
        step("the console sets air where it stood: no disc, and the song is told to stop", ticks=4, shown=True,
             action=lambda: setblock(box, "minecraft:air"))
        # ---- a chest over it: a playlist (26.4)
        over = at(0, 2, 3)
        ends = lambda length: console(f"data merge block {box[0]} {box[1]} {box[2]} {{ticks_since_song_started:{length * 20 + 16}L}}")
        step("a chest over a jukebox, and nothing in it", ticks=6, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(box, "minecraft:jukebox"), lock.sync(), setblock(over, "minecraft:chest")))
        step("a disc, a stone and a disc in the chest: the first plays", ticks=6, shown=True,
             action=lambda: [console(f"item replace block {over[0]} {over[1]} {over[2]} container.{slot} with minecraft:{what}")
                             for slot, what in ((3, "music_disc_13"), (5, "stone"), (20, "music_disc_cat"))])
        step("its song ends, and the other plays", lambda: ends(178), ticks=10, shown=True)
        step("...and the first again", lambda: ends(185), ticks=10, shown=True)
        step("B opens the chest: a screen of its own, and where the list is", lambda: (b.select(8), b.use(over)), ticks=6)
        step("B clicks the jukebox: the disc lies on the chest, and the next one plays", ticks=10, shown=True,
             action=lambda: (b.close(), lock.sync(), b.use(box)))
        step("the console takes the chest away: the song goes on, and is over for good", ticks=16, shown=True,
             action=lambda: (setblock(over, "minecraft:air"), lock.sync(), console("kill @e[type=minecraft:item]"), ends(185)))
        step("the console clears the place", action=clear, ticks=6)
        speed(rest_speed)

    section("campfire")
    if console and wanted():
        at = place(82)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kCampfire", "kSoulCampfire", "kBeef", "kStone", "kStone", "kStone", "kStone", "kFireCharge")
        for slot, tool in ((3, "kIronShovel"), (4, "kFlintAndSteel"), (5, "kWaterBucket")):   # (one to a stack)
            b.give(36 + slot, tool, 1)
        b.give(36 + 8, None)
        idle(3)
        fire = at(0, 1, 3)
        clear = lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                         fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block"))
        step("B puts a campfire on the ground, and a soul campfire on a bale of hay", ticks=4, shown=True,
             action=lambda: (setblock(at(2, 1, 3), "minecraft:hay_block"), lock.sync(), b.select(0), b.use(at(0, 0, 3)),
                             b.select(1), b.use(at(2, 1, 3))))
        step("B lays beef on it, five times: four lie there", ticks=6, shown=True,
             action=lambda: (b.select(2), [(b.use(fire), lock.sync()) for _ in range(5)]))
        step("a stone on it is a stone on it; an empty hand does nothing", ticks=4, shown=True,
             action=lambda: (b.select(6), b.use(fire), lock.sync(), b.select(8), b.use(fire)))
        step("a shovel puts it out; a second click of it does nothing", ticks=4, shown=True,
             action=lambda: (b.dig(at(0, 2, 3)), lock.sync(), b.select(3), b.use(fire), lock.sync(), b.use(fire)))
        step("flint and steel light it again", lambda: (b.select(4), b.use(fire)), ticks=4, shown=True)
        step("the shovel, then a fire charge", lambda: (b.select(3), b.use(fire), lock.sync(), b.select(7), b.use(fire)), ticks=4,
             shown=True)
        # (A bucket is emptied where its holder looks: down at the fire, three blocks south.)
        def pour() -> None:
            b.seq = getattr(b, "seq", 0) + 1
            b.c.send("use_item", mc.varint(0) + mc.varint(b.seq) + struct.pack(">ff", 0.0, 25.0))
        step("a bucket of water: wet, and out", lambda: (b.select(5), pour()), ticks=8, shown=True)
        step("flint and steel on the wet one: nothing", lambda: (b.select(4), b.use(fire, face=NORTH, cursor=(0.5, 0.2, 0.0))),
             ticks=4, shown=True)
        step("the hay under the soul campfire goes, and comes back", ticks=4, shown=True,
             action=lambda: (setblock(at(2, 1, 3), "minecraft:stone"), lock.sync(), setblock(at(2, 1, 3), "minecraft:hay_block")))
        step("the console clears the place", action=clear, ticks=6)
        cooking = ('minecraft:campfire{Items:[{Slot:0b,id:"minecraft:beef",count:1},{Slot:2b,id:"minecraft:stone",count:1}],'
                   'CookingTimes:[I;592,0,5,0],CookingTotalTimes:[I;600,600,8,600]}')
        step("one whose beef is nearly done, and a stone on it that nothing cooks: both drop when their time is up", ticks=14,
             shown=True, action=lambda: setblock(fire, cooking))
        step("one that is out, with beef: a dispenser's flint and steel lights it", ticks=8, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"),
                             setblock(at(2, 1, 3), 'minecraft:campfire[lit=false]{Items:[{Slot:1b,id:"minecraft:beef",count:1}]}'),
                             setblock(at(2, 1, 2), 'minecraft:dispenser[facing=south]{Items:[{Slot:0b,id:"minecraft:flint_and_steel",count:1}]}'),
                             lock.sync(), setblock(at(2, 2, 2), "minecraft:redstone_block")))
        step("the console destroys it: itself is gone - charcoal - and the beef lies there", ticks=4, shown=True, chance=True,
             action=lambda: setblock(at(2, 1, 3), "minecraft:air destroy"))
        step("B sets a campfire into water: wet, and out", ticks=4, shown=True,
             action=lambda: (setblock(at(-2, 0, 3), "minecraft:water"), lock.sync(), b.select(0), b.use(at(-2, -1, 3))))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (clear(), setblock(at(-2, 0, 3), "minecraft:grass_block")))
        speed(rest_speed)

    section("brewing")
    if console and wanted():
        at = place(83)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kBrewingStand", "kStone")
        for slot in range(2, 9):
            b.give(36 + slot, None)
        idle(3)
        stand = at(0, 1, 3)
        water = 'id:"minecraft:potion",components:{"minecraft:potion_contents":{potion:"minecraft:water"}}'
        clear = lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                         fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block"))
        step("a comparator and dust behind where the stand will be; B puts a brewing stand on the ground", ticks=4, shown=True,
             action=lambda: (setblock(at(0, 1, 5), "minecraft:redstone_wire"), setblock(at(0, 1, 4), "minecraft:comparator[facing=north]"),
                             lock.sync(), b.select(0), b.use(at(0, 0, 3))))
        step("a hopper over it with dirt and nether wart: the wart is its reagent", ticks=12, shown=True,
             action=lambda: setblock(at(0, 2, 3), 'minecraft:hopper{Items:[{Slot:0b,id:"minecraft:dirt",count:1},'
                                                  '{Slot:1b,id:"minecraft:nether_wart",count:1}]}'))
        step("a hopper beside it with dirt, blaze powder and two bottles of water: fuel, and a bottle a place", ticks=40,
             shown=True, action=lambda: setblock(
                 at(1, 1, 3), 'minecraft:hopper[facing=west]{Items:[{Slot:0b,id:"minecraft:dirt",count:1},{Slot:1b,'
                              'id:"minecraft:blaze_powder",count:1},{Slot:2b,%s},{Slot:3b,%s}]}' % (water, water)))
        step("a hopper under it takes the bottles, and leaves the wart", ticks=30, shown=True,
             action=lambda: (setblock(at(0, 2, 3), "minecraft:air"), setblock(at(1, 1, 3), "minecraft:air"), lock.sync(),
                             setblock(at(0, 0, 3), "minecraft:hopper")))
        step("the console clears the place", action=clear, ticks=6)
        step("one that is eight ticks from done, with a bottle the reagent makes nothing of: the stand is heard", ticks=14,
             shown=True, action=lambda: (
                 setblock(at(0, 1, 4), "minecraft:comparator[facing=north]"), setblock(at(0, 1, 5), "minecraft:redstone_wire"),
                 lock.sync(),
                 setblock(stand, 'minecraft:brewing_stand{BrewTime:8,Fuel:2,Items:[{Slot:0b,%s},{Slot:1b,id:"minecraft:glass_bottle",'
                                 'count:1},{Slot:3b,id:"minecraft:nether_wart",count:1},{Slot:4b,id:"minecraft:blaze_powder",'
                                 'count:3}]}' % water)))
        step("the console destroys it: itself is gone, what it held lies there", ticks=4, shown=True,
             action=lambda: setblock(stand, "minecraft:air destroy"))
        step("the console clears the place", action=clear, ticks=6)
        speed(rest_speed)

    section("lectern")
    if console and wanted():
        at = place(84)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kLectern", "kStone")
        page = lambda text: mc.nbt(text) + b"\x00"
        b.give(36 + 2, "kWrittenBook", 1, {"kWrittenBookContent": mc.mc_str("Title") + b"\x00" + mc.mc_str("Author") + mc.varint(0) +
                                           mc.varint(3) + page("one") + page("two") + page("three") + b"\x00"})
        for slot in range(3, 9):
            b.give(36 + slot, None)
        idle(3)
        desk = at(0, 2, 3)
        button = lambda n: (b.c.send("container_button_click", mc.varint(b.window) + mc.varint(n)), lock.sync())
        clear = lambda: (console("kill @e[type=minecraft:item]"), fill(at(-5, 1, 1), at(5, 6, 6), "minecraft:air"),
                         fill(at(-5, 0, 1), at(5, 0, 6), "minecraft:grass_block"))
        step("a stone with a lamp beside it and one under it, a comparator and dust on stones behind; B puts a lectern on the stone",
             ticks=4, shown=True,
             action=lambda: (fill(at(0, 1, 3), at(0, 1, 5), "minecraft:stone"), setblock(at(1, 1, 3), "minecraft:redstone_lamp"),
                             setblock(at(0, 0, 3), "minecraft:redstone_lamp"), setblock(at(0, 2, 5), "minecraft:redstone_wire"),
                             setblock(at(0, 2, 4), "minecraft:comparator[facing=north]"), lock.sync(), b.select(0),
                             b.use(at(0, 1, 3))))
        step("B lays a book of three pages on it: the comparator reads one", lambda: (b.select(2), b.use(desk)), ticks=6, shown=True)
        step("B opens it and turns a page: a signal for two ticks, into the stone under it; the comparator reads eight", ticks=8,
             shown=True, action=lambda: (b.use(desk), lock.sync(), button(2)))
        step("...the last page: fifteen", lambda: button(2), ticks=8, shown=True)
        step("...two pages back at once, and on again in the same tick", lambda: (button(100), button(101)), ticks=8, shown=True)
        step("B takes the book: no book, no signal", lambda: button(3), ticks=6, shown=True)
        step("the console clears the place", action=clear, ticks=6)
        tagged = ('minecraft:lectern[has_book=true]{Book:{id:"minecraft:writable_book",components:{"minecraft:writable_book_content":'
                  '{pages:["a","b","c","d"]}}},Page:2}')
        step("one with a tag: a book and quill of four pages, open at the third - and a comparator behind it", ticks=6, shown=True,
             action=lambda: (setblock(at(0, 1, 3), tagged), lock.sync(), setblock(at(0, 1, 4), "minecraft:comparator[facing=north]"),
                             setblock(at(0, 1, 5), "minecraft:redstone_wire")))
        step("one whose state says no book though its tag has one: a comparator reads nothing, a click opens nothing", ticks=6,
             shown=True, action=lambda: (setblock(at(2, 1, 3), tagged.replace("[has_book=true]", "")), lock.sync(),
                                         setblock(at(2, 1, 4), "minecraft:comparator[facing=north]"),
                                         setblock(at(2, 1, 5), "minecraft:redstone_wire"), lock.sync(), b.select(8),
                                         b.use(at(2, 1, 3))))
        step("the console destroys both: the book of the one that says it has one lies on it", ticks=4, shown=True,
             action=lambda: (setblock(at(0, 1, 3), "minecraft:air destroy"), setblock(at(2, 1, 3), "minecraft:air destroy")))
        step("the console clears the place", action=clear, ticks=6)
        speed(rest_speed)

    # ---- potent sulfur (server/blocks/geysers.cpp): dry, wet, a geyser over magma that sleeps and erupts by turns, one over
    # lava that erupts without end - what it throws up, who breathes its gas. When a countdown runs out is the world
    # seed's (geyserPositional), and each server makes a world of its own seed: a step about one compares what came
    # of it, not when - and the gas is breathed every tenth tick of the game, whichever that is.
    section("geysers")
    if console and wanted():
        at = place(85)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kPotentSulfur")
        heart = at(0, 1, 3)
        step("a shaft of glass roofed with stone; B sets potent sulfur down at its foot: dry", ticks=4,
             action=lambda: (fill(at(-1, 0, 2), at(1, 7, 4), "minecraft:glass"), fill(at(0, 1, 3), at(0, 6, 3), "minecraft:air"),
                             setblock(at(0, 7, 3), "minecraft:stone"), lock.sync(), b.look(0.0, 60.0), b.select(0),
                             b.use(at(0, 0, 3))))
        step("water over it: wet", ticks=4, action=lambda: setblock(at(0, 2, 3), "minecraft:water"))
        step("magma under it: a geyser that sleeps", ticks=4, action=lambda: setblock(at(0, 0, 3), "minecraft:magma_block"))
        step("a zombie that does nothing, on it in the water: the gas makes it sick", ticks=40, about=[],
             action=lambda: (console("difficulty easy"), lock.sync(),
                             console(f"summon minecraft:zombie {heart[0] + 0.5} {heart[1] + 1} {heart[2] + 0.5} "
                                     "{NoAI:1b,PersistenceRequired:1b,Silent:1b}")))
        step("the zombie is taken away; the countdown set to two: it erupts, and sleeps again", ticks=140, about=[heart],
             action=lambda: (console("tp @e[type=minecraft:zombie] ~ -200 ~"), console("difficulty peaceful"), lock.sync(),
                             setblock(heart, "minecraft:air"),
                             setblock(heart, "minecraft:potent_sulfur[potent_sulfur_state=dormant]{countdown:2}")))
        step("lava under it: a geyser that erupts without end", ticks=4, shown=True, action=lambda: setblock(at(0, 0, 3), "minecraft:lava"))
        step("an item dropped into the shaft: thrown up, again and again", ticks=40, follow=True,
             action=lambda: console(f"summon minecraft:item {heart[0] + 0.5} {heart[1] + 3} {heart[2] + 0.5} "
                                    '{Item:{id:"minecraft:stone",count:1},PickupDelay:32767s}'))
        step("the water taken away: dry again", ticks=4,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(0, 2, 3), "minecraft:air")))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (fill(at(-1, 1, 2), at(1, 7, 4), "minecraft:air"), fill(at(-1, 0, 2), at(1, 0, 4), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- the bell (server/blocks/bells.cpp): how it hangs - on the floor, on a wall, between two, under a ceiling - what it
    # goes with, and what rings it: a click on its side, a signal that comes, an arrow.
    section("bells")
    if console and wanted():
        at = place(86)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kBell")
        empty = 8
        UP = 1
        step("B, looking down, sets a bell on the ground: turned as B looks", ticks=4,
             action=lambda: (b.look(0.0, 60.0), b.select(0), b.use(at(0, 0, 3))))
        step("B clicks its south side with an empty hand: it rings", ticks=4, shown=True,
             action=lambda: (b.select(empty), b.use(at(0, 1, 3), face=SOUTH, cursor=(0.5, 0.5, 1.0))))
        step("...its west side, its top, and high on its south side: nothing", ticks=4,
             action=lambda: (b.use(at(0, 1, 3), face=WEST, cursor=(0.0, 0.5, 0.5)), b.use(at(0, 1, 3), face=UP, cursor=(0.5, 1.0, 0.5)),
                             b.use(at(0, 1, 3), face=SOUTH, cursor=(0.5, 0.9, 1.0))))
        step("a block of redstone beside it: it rings, and is powered", ticks=4, shown=True,
             action=lambda: setblock(at(1, 1, 3), "minecraft:redstone_block"))
        step("the redstone taken away: not powered", ticks=4, action=lambda: setblock(at(1, 1, 3), "minecraft:air"))
        step("a stone in the air; B hangs a bell on its east side: on a wall", ticks=4,
             action=lambda: (setblock(at(-2, 3, 3), "minecraft:stone"), lock.sync(), b.look(0.0, 0.0), b.select(0),
                             against(at(-2, 3, 3), EAST)))
        step("a stone on its other side: it hangs between the two", ticks=4,
             action=lambda: setblock(at(0, 3, 3), "minecraft:stone"))
        step("the first stone taken away: it hangs on the second", ticks=4,
             action=lambda: setblock(at(-2, 3, 3), "minecraft:air"))
        step("B clicks its north side: it rings", ticks=4, shown=True,
             action=lambda: (b.select(empty), b.use(at(-1, 3, 3), face=NORTH, cursor=(0.5, 0.5, 0.0))))
        step("the second stone taken away: it drops", ticks=4, action=lambda: setblock(at(0, 3, 3), "minecraft:air"))
        step("B hangs a bell under a stone: under the ceiling; B clicks its east side: it rings", ticks=4, shown=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(at(2, 4, 3), "minecraft:stone"), lock.sync(),
                             b.select(0), b.use(at(2, 4, 3), face=0, cursor=(0.5, 0.0, 0.5)), lock.sync(), b.select(empty),
                             b.use(at(2, 3, 3), face=EAST, cursor=(1.0, 0.5, 0.5))))
        step("an arrow flies into the north side of the one on the ground: it rings", ticks=10, shown=True,
             action=lambda: console("summon minecraft:arrow {} {} {} {{Motion:[0.0d,0.0d,0.6d]}}".format(
                 at(0, 1, 3)[0] + 0.5, at(0, 1, 3)[1] + 0.4, at(0, 1, 3)[2] - 1.0)))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:arrow]"), console("kill @e[type=minecraft:item]"),
                             fill(at(-3, 1, 1), at(3, 5, 5), "minecraft:air")))
        speed(rest_speed)

    # ---- the blocks of a game master (server/blocks/game_master.cpp): placed by an operator, what their screens send, what
    # they show and say. B is made an operator for the section.
    section("technical")
    if console and wanted():
        at = place(87)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        console(f"op {name_b}")
        idle(3)
        hotbar("kJigsaw", "kStructureBlock", "kTestBlock", "kTestInstanceBlock")
        s = lambda v: mc.varint(len(v.encode())) + v.encode()
        step("B, looking down, sets a jigsaw on the ground, and one against the side of a stone", ticks=4, shown=True,
             action=lambda: (setblock(at(-2, 1, 3), "minecraft:stone"), lock.sync(), b.look(0.0, 60.0), b.select(0),
                             b.use(at(0, 0, 3)), lock.sync(), b.look(0.0, 0.0), against(at(-2, 1, 3), EAST)))
        step("B's screen names the first's pool, target, final state, joint and priorities", ticks=4, shown=True,
             action=lambda: b.c.send("set_jigsaw_block", mc.pack_block_pos(*at(0, 1, 3)) + s("start") + s("minecraft:end") +
                                     s("village/houses") + s("minecraft:stone") + s("aligned") + mc.varint(3) + mc.varint(7)))
        step("B sets down a test block, a structure block and a test instance block", ticks=4, shown=True,
             action=lambda: (b.look(0.0, 60.0), b.select(2), b.use(at(2, 0, 3)), lock.sync(), b.select(1), b.use(at(2, 0, 5)),
                             lock.sync(), b.select(3), b.use(at(0, 0, 5))))
        step("B's screen sets the test block to log, with a message", ticks=4, shown=True,
             action=lambda: b.c.send("set_test_block", mc.pack_block_pos(*at(2, 1, 3)) + mc.varint(1) + s("Hello there")))
        step("a lamp beside a test block that starts and is powered: lit", ticks=4,
             action=lambda: (setblock(at(4, 1, 3), "minecraft:redstone_lamp"), lock.sync(),
                             setblock(at(4, 1, 2), "minecraft:test_block[mode=start]{powered:1b}")))
        step("two corners of a structure; B's screen has the structure block find them", ticks=4, shown=True, said=True,
             action=lambda: (setblock(at(1, 1, 7), 'minecraft:structure_block{name:"house",mode:"CORNER"}'),
                             setblock(at(4, 4, 9), 'minecraft:structure_block{name:"house",mode:"CORNER"}'), lock.sync(),
                             b.c.send("set_structure_block", mc.pack_block_pos(*at(2, 1, 5)) + mc.varint(3) + mc.varint(0) +
                                      s("house") + bytes([0, 1, 0, 0, 0, 0]) + mc.varint(0) + mc.varint(0) + s("") +
                                      struct.pack(">f", 1.0) + mc.varint(0) + bytes([5]))))
        # (To save and to load: records_probe.py -k test_.)
        step("...with no name", ticks=4, shown=True, said=True,
             action=lambda: b.c.send("set_structure_block", mc.pack_block_pos(*at(2, 1, 5)) + mc.varint(0) + mc.varint(0) +
                                     s("") + bytes([0, 1, 0, 0, 0, 0]) + mc.varint(0) + mc.varint(0) + s("") +
                                     struct.pack(">f", 1.0) + mc.varint(0) + bytes([5])))
        instance = lambda test: (b"\x01" + s(test) if test else b"\x00") + mc.varint(1) * 3 + mc.varint(0) + b"\x00" + \
            mc.varint(0) + b"\x00"
        step("B's screen asks the test instance block about its test, and about one that is none", ticks=4, said=True,
             action=lambda: [b.c.send("test_instance_block_action", mc.pack_block_pos(*at(0, 1, 5)) + mc.varint(1) + instance(t))
                             for t in ("minecraft:always_pass", "minecraft:nothing")])
        step("...sets it to a test that is none, and runs it", ticks=4, shown=True, said=True,
             action=lambda: b.c.send("test_instance_block_action", mc.pack_block_pos(*at(0, 1, 5)) + mc.varint(6) +
                                     instance("minecraft:nothing")))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console(f"deop {name_b}"), fill(at(-3, 1, 1), at(5, 5, 10), "minecraft:air"),
                             fill(at(-3, 0, 1), at(5, 0, 10), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- the vault (server/blocks/vaults.cpp): it wakes for B, refuses what is not its key, takes its key and opens. (What it
    # shows and what it gives are drawn - the one from the level's source, the other from the world's sequence of its
    # table, of each server's seed - and not compared: its block entity's data is not shown here.)
    section("vaults")
    if console and wanted():
        at = place(88)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        hotbar("kStone", "kTrialKey")
        safe = at(0, 1, 3)
        step("a vault three blocks from B: it wakes at once", ticks=4,
             action=lambda: setblock(safe, "minecraft:vault[facing=north]"))
        step("B clicks it with a stone: refused, heard", ticks=4,
             action=lambda: (b.select(0), b.use(safe, face=NORTH, cursor=(0.5, 0.5, 0.0))))
        step("...with its key: it unlocks, heard; fourteen ticks on its shutter opens", ticks=20,
             action=lambda: (b.select(1), b.use(safe, face=NORTH, cursor=(0.5, 0.5, 0.0))))
        step("an ominous vault beside it, of the ominous key: it wakes too", ticks=4,
             action=lambda: setblock(at(2, 1, 3), 'minecraft:vault[facing=north,ominous=true]{config:{key_item:'
                                                  '{id:"minecraft:ominous_trial_key",count:1},'
                                                  'loot_table:"minecraft:chests/trial_chambers/reward_ominous"}}'))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("kill @e[type=minecraft:item]"), fill(at(-2, 1, 1), at(4, 3, 5), "minecraft:air")))
        speed(rest_speed)

    section("hives")
    if console and wanted():
        # A hive full of honey with a bee in it that stays in (a hundred thousand ticks). What comes out is compared as it
        # appears: it does not think, or where it is off to would be compared too. (What a bee does: mob_steps/bee.py.)
        at = place(89)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))  # noqa: E731
        speed(0)
        b.give(36, "kShears", 1)
        b.give(37, "kGlassBottle", 16)
        b.give(38, "kStone", 64)
        idle(3)
        hive = at(0, 1, 3)
        bee = '{entity_data:{id:"minecraft:bee",NoAI:1b},ticks_in_hive:0,min_ticks_in_hive:100000}'
        full = f"minecraft:beehive[facing=north,honey_level=5]{{bees:[{bee}]}}"
        put_away = lambda: (console("kill @e[type=minecraft:bee]"), console("kill @e[type=minecraft:item]"))  # noqa: E731
        step("a comparator behind a beehive full of honey, with a bee: five", ticks=6, shown=True,
             action=lambda: (setblock(at(0, 1, 4), "minecraft:comparator[facing=north]"), setblock(hive, full), lock.sync()))
        step("B shears it: three combs, no honey - the bee comes out before its front", ticks=4, shown=True,
             action=lambda: (b.select(0), b.use(hive, face=NORTH, cursor=(0.5, 0.5, 0.0))))
        step("a bee nest full again, a lit campfire two blocks under it: B's bottle takes its honey, the bee stays",
             ticks=4, shown=True,
             action=lambda: (put_away(), setblock(at(0, -1, 3), "minecraft:campfire[lit=true]"),
                             setblock(at(0, 0, 3), "minecraft:air"),
                             setblock(hive, full.replace("beehive", "bee_nest")), lock.sync(), b.select(1),
                             b.use(hive, face=NORTH, cursor=(0.5, 0.5, 0.0))))
        # (CampfireBlock.isSmokeyPos: what stops smoke is asked what is under it, and that is the campfire.)
        step("...a stone between the campfire and the nest, honey again: the smoke of one right under it goes through, the bee stays",
             ticks=4, shown=True,
             action=lambda: (setblock(at(0, 0, 3), "minecraft:stone"), setblock(hive, full.replace("beehive", "bee_nest")),
                             lock.sync(), b.use(hive, face=NORTH, cursor=(0.5, 0.5, 0.0))))
        step("...two stones between them: the bottle, and the bee comes out", ticks=4, shown=True,
             action=lambda: (setblock(at(0, -2, 3), "minecraft:campfire[lit=true]"), setblock(at(0, -1, 3), "minecraft:stone"),
                             setblock(hive, full.replace("beehive", "bee_nest")), lock.sync(),
                             b.use(hive, face=NORTH, cursor=(0.5, 0.5, 0.0))))
        step("a hive with a bee and some honey, broken by B (creative): the hive as an item, its bee and honey in it",
             ticks=6, shown=True,
             action=lambda: (put_away(), setblock(hive, f"minecraft:beehive[facing=east,honey_level=3]{{bees:[{bee}]}}"),
                             lock.sync(), b.dig(hive)))
        step("a hive with nothing in it, broken: nothing is left", ticks=6, shown=True,
             action=lambda: (put_away(), setblock(hive, "minecraft:beehive[facing=south]"), lock.sync(), b.dig(hive)))
        step("fire beside a hive with a bee: the bee comes out", ticks=3, shown=True,
             action=lambda: (put_away(), setblock(at(1, 0, 3), "minecraft:netherrack"),
                             setblock(hive, f"minecraft:beehive[facing=north]{{bees:[{bee}]}}"),
                             setblock(at(1, 1, 3), "minecraft:fire")))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (put_away(), setblock(at(0, -2, 3), "minecraft:dirt"), fill(at(-1, -1, 2), at(1, 2, 4), "minecraft:air")))
        speed(rest_speed)

    section("command_blocks")
    if console and wanted():
        # B is an operator - a game master in creative mode, told what command blocks did (command_block_output); A is
        # not. What a command block says goes into its LastOutput behind the time of day: the screen is opened of
        # blocks that have said nothing yet.
        at = place(90)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))  # noqa: E731
        speed(0)
        console(f"op {name_b}")
        idle(3)
        s = lambda v: mc.varint(len(v.encode())) + v.encode()  # noqa: E731
        x0, y0, z0 = at(0, 1, 3)
        stone = lambda dx: f"setblock {x0 + dx} {y0 + 2} {z0} minecraft:stone"  # noqa: E731
        flags = lambda track, cond, auto: bytes([(1 if track else 0) | (2 if cond else 0) | (4 if auto else 0)])  # noqa: E731
        step("a command block facing east, three chain blocks ahead of it - one that fails, a conditional one, one that "
             "is not - and a comparator behind it", ticks=4,
             action=lambda: (setblock(at(0, 1, 3), f'minecraft:command_block[facing=east]{{Command:"{stone(0)}"}}'),
                             setblock(at(1, 1, 3), 'minecraft:chain_command_block[facing=east]{auto:1b,'
                                                   'Command:"kill @e[type=minecraft:pig]"}'),
                             setblock(at(2, 1, 3), 'minecraft:chain_command_block[facing=east,conditional=true]{auto:1b,'
                                                   f'Command:"{stone(2)}"}}'),
                             setblock(at(3, 1, 3), f'minecraft:chain_command_block[facing=east]{{auto:1b,Command:"/{stone(3)}"}}'),
                             setblock(at(0, 1, 2), "minecraft:comparator[facing=south]")))
        step("a block of redstone beside it: it runs at the next tick, then its chain - B is told", ticks=6, said=True,
             action=lambda: setblock(at(0, 1, 4), "minecraft:redstone_block"))
        step("the signal gone and back, command_block_output false: B is told nothing", ticks=6, said=True,
             action=lambda: (console("gamerule minecraft:command_block_output false"), setblock(at(0, 1, 4), "minecraft:air"),
                             console(f"fill {x0} {y0 + 2} {z0} {x0 + 3} {y0 + 2} {z0} minecraft:air"), lock.sync(),
                             setblock(at(0, 1, 4), "minecraft:redstone_block")))
        for most in (2, 1):
            step(f"max_command_sequence_length {most}, the second no longer conditional: so many of the chain run", ticks=6,
                 action=lambda: (console(f"gamerule minecraft:max_command_sequence_length {most}"), setblock(at(0, 1, 4), "minecraft:air"),
                                 setblock(at(2, 1, 3), f'minecraft:chain_command_block[facing=east]{{auto:1b,Command:"{stone(2)}"}}'),
                                 console(f"fill {x0} {y0 + 2} {z0} {x0 + 3} {y0 + 2} {z0} minecraft:air"), lock.sync(),
                                 setblock(at(0, 1, 4), "minecraft:redstone_block")))
        step("command_blocks_work false: nothing runs, nothing succeeds", ticks=6,
             action=lambda: (console("gamerule minecraft:command_blocks_work false"), setblock(at(0, 1, 4), "minecraft:air"),
                             console(f"fill {x0} {y0 + 2} {z0} {x0 + 3} {y0 + 2} {z0} minecraft:air"), lock.sync(),
                             setblock(at(0, 1, 4), "minecraft:redstone_block")))
        step("the rules as they were; a repeating command block, automatic, tells both every tick", ticks=5, said=True,
             action=lambda: (console("gamerule minecraft:command_blocks_work true"),
                             console("gamerule minecraft:command_block_output true"),
                             console("gamerule minecraft:max_command_sequence_length 65536"),
                             setblock(at(0, 1, 6), 'minecraft:repeating_command_block{auto:1b,Command:"tellraw @a \\"tick\\""}')))
        step("...and stops: the console sets it to need redstone", ticks=4, said=True,
             action=lambda: setblock(at(0, 1, 6), 'minecraft:repeating_command_block{auto:0b,Command:"tellraw @a \\"tick\\""}'))
        step("B clicks a command block that has said nothing: it is sent what it holds", ticks=3, shown=True,
             action=lambda: (setblock(at(2, 1, 6), 'minecraft:command_block[facing=up]{Command:"say a",CustomName:"Box"}'),
                             lock.sync(), b.use(at(2, 1, 6), face=1)))
        step("B's screen makes it a chain command block, conditional, automatic, with a command", ticks=4, shown=True, said=True,
             action=lambda: b.c.send("set_command_block", mc.pack_block_pos(*at(2, 1, 6)) + s("say b") + mc.varint(0) +
                                     flags(False, True, True)))
        step("...then a repeating one that needs redstone, with no command", ticks=4, said=True,
             action=lambda: b.c.send("set_command_block", mc.pack_block_pos(*at(2, 1, 6)) + s("") + mc.varint(1) +
                                     flags(True, False, False)))
        step("A, no operator, sends the same: it may not", ticks=4, said=True,
             action=lambda: a.c.send("set_command_block", mc.pack_block_pos(*at(2, 1, 6)) + s("say c") + mc.varint(2) +
                                     flags(True, False, False)))
        step("a command block of Searge, powered", ticks=4,
             action=lambda: (setblock(at(4, 1, 6), 'minecraft:command_block{Command:"Searge"}'), lock.sync(),
                             setblock(at(4, 1, 7), "minecraft:redstone_block"), lock.sync(),
                             setblock(at(4, 1, 5), "minecraft:comparator[facing=south]")))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: fill(at(-1, 0, 1), at(5, 4, 8), "minecraft:air"))
        console(f"deop {name_b}")
        speed(rest_speed)

    section("spawners")
    if console and wanted():
        # Spawners whose mob is put where its tag says ("Pos") and that wait the same each time: what is made, where
        # and when is the game's to say, not chance's. (A place a spawner draws is drawn from each server's random.)
        # At(.., 0, ..) is the grass: what stands on it is at 1. Not in peace - the servers do not start alike there.
        at = place(91)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))  # noqa: E731
        speed(0)
        console("difficulty easy")
        b.give(36, "kPigSpawnEgg", 1)
        idle(3)
        x0, y0, z0 = at(0, 0, 0)
        put = lambda dx, dy, dz: f"Pos:[{x0 + dx + 0.5}d,{float(y0 + dy)}d,{z0 + dz + 0.5}d]"  # noqa: E731

        def spawner(entity: str, extra: str = "", rules: str = "") -> str:
            return ("minecraft:spawner{Delay:1s,MinSpawnDelay:400s,MaxSpawnDelay:400s,SpawnCount:1s," + extra +
                    "SpawnData:{entity:" + entity + rules + "}}")
        zombie = lambda dx, dy, dz: '{id:"minecraft:zombie",' + put(dx, dy, dz) + "}"  # noqa: E731
        step("a closed box of stone: dark inside", ticks=4,
             action=lambda: fill(at(-1, 0, 2), at(1, 3, 4), "minecraft:stone hollow"))
        step("a spawner of zombies that puts its zombie in the box: one zombie, and it waits", ticks=6, shown=True,
             action=lambda: setblock(at(3, 0, 3), spawner(zombie(0, 1, 3))))
        step("...one beside it that may see one zombie near: it waits, and makes none", ticks=6, shown=True,
             action=lambda: setblock(at(2, 0, 5), spawner(zombie(0, 1, 3), "MaxNearbyEntities:1s,")))
        step("a spawner of zombies that puts its zombie in the light: none, a try every tick", ticks=6, shown=True,
             action=lambda: setblock(at(4, 0, 4), spawner(zombie(6, 1, 4))))
        step("a spawner of pigs that puts its pig on grass: a pig", ticks=6, shown=True,
             action=lambda: setblock(at(4, 0, 6), spawner('{id:"minecraft:pig",' + put(6, 1, 6) + "}")))
        step("...its pig on stone: none", ticks=6, shown=True,
             action=lambda: (setblock(at(6, 0, 8), "minecraft:stone"),
                             setblock(at(4, 0, 8), spawner('{id:"minecraft:pig",' + put(6, 1, 8) + "}"))))
        step("a spawner's own rules - a block light of nought - a zombie in the open: made", ticks=6, shown=True,
             action=lambda: setblock(at(5, 0, 1), spawner(zombie(7, 1, 1), rules=",custom_spawn_rules:{block_light_limit:0}")))
        step("...of five to six: none", ticks=6, shown=True,
             action=lambda: setblock(at(5, 0, 2), spawner(zombie(7, 1, 2), rules=",custom_spawn_rules:{block_light_limit:[5,6]}")))
        step("a spawner that wants a player within one block: it does nothing", ticks=6, shown=True,
             action=lambda: setblock(at(1, 0, 1), spawner(zombie(7, 1, 5), "RequiredPlayerRange:1s,")))
        # (A zombified piglin's rule - checkZombifiedPiglinSpawnRules: not in peace, nor on a nether wart block - in the
        # dark of a box, for a monster is not made in the light. Its tag names its place, so finalizeSpawn is not run:
        # it holds nothing that a draw gave it.)
        piglin = lambda dx, dz: '{id:"minecraft:zombified_piglin",' + put(dx, 1, dz) + "}"  # noqa: E731
        step("a closed box of stone, its floor a nether wart block", ticks=4,
             action=lambda: (fill(at(-1, 0, 6), at(1, 3, 8), "minecraft:stone hollow"), lock.sync(),
                             setblock(at(0, 0, 7), "minecraft:nether_wart_block")))
        step("a spawner of zombified piglins that puts its piglin in the box: none, a try every tick", ticks=6, shown=True,
             action=lambda: setblock(at(2, 0, 7), spawner(piglin(0, 7))))
        step("...the floor stone again: one", ticks=6, shown=True, action=lambda: setblock(at(0, 0, 7), "minecraft:stone"))
        step("a spawner of zombified piglins that puts its piglin in the light: none", ticks=6, shown=True,
             action=lambda: setblock(at(3, 0, 8), spawner(piglin(5, 8))))
        step("spawner_blocks_work false: B's pig egg on it is refused", ticks=3, said=True,
             action=lambda: (console("gamerule minecraft:spawner_blocks_work false"), lock.sync(), b.select(0),
                             b.use(at(1, 0, 1), face=1)))
        step("...true again: the egg makes it a spawner of pigs", ticks=3, shown=True,
             action=lambda: (console("gamerule minecraft:spawner_blocks_work true"), lock.sync(), b.use(at(1, 0, 1), face=1)))
        step("an empty spawner, and the egg: pigs, of nothing it had", ticks=3, shown=True,
             action=lambda: (setblock(at(2, 0, 1), "minecraft:spawner{RequiredPlayerRange:1s}"), lock.sync(),
                             b.use(at(2, 0, 1), face=1)))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (fill(at(-1, 1, 0), at(7, 4, 8), "minecraft:air"), fill(at(-1, 0, 0), at(7, 0, 8), "minecraft:grass_block"),
                             console("kill @e[type=minecraft:zombie]"), console("kill @e[type=minecraft:pig]"),
                             console("kill @e[type=minecraft:zombified_piglin]")))
        speed(rest_speed)

    # ---- the trial spawner (server/blocks/trial_spawners.cpp). When it looks for players goes by the world's own time - every
    # twentieth tick -, so a step that waits for that is long enough for any, and ends where nothing happens for twenty ticks
    # and more: what a step sees is counted from its first event. What it makes is put where its tag says, does nothing, and
    # drops nothing (a bee); its rewards are of a table of one thing.
    section("trial")
    if console and wanted():
        at = place(93)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))  # noqa: E731
        speed(0)
        for line in ("difficulty easy", "gamerule minecraft:spawn_mobs true", f"op {name_b}"):
            console(line)
        idle(3)
        x0, y0, z0 = at(0, 0, 0)
        trial = at(0, 1, 5)
        key = 'loot_tables_to_eject:[{weight:1,data:"minecraft:spawners/trial_chamber/key"}],'

        def makes(mob: str, dx: int, dz: int, numbers: str, more: str = "") -> str:
            where = f"Pos:[{x0 + dx + 0.5}d,{float(y0 + 1)}d,{z0 + dz + 0.5}d]"
            return ("{" + numbers + key + 'spawn_potentials:[{weight:1,data:{entity:{id:"minecraft:' + mob + '",NoAI:1b,' + where + "}" + more + "}}]}")
        bees = lambda numbers, dx=2: makes("bee", dx, 5, numbers)     # noqa: E731
        mode = lambda bot, m: console(f"gamemode {m} {bot}")    # noqa: E731
        gone = lambda kind: console(f"kill @e[type=minecraft:{kind}]")  # noqa: E731
        asks = lambda path="": b.c.send("chat_command", mc.mc_str("data get block {} {} {} ".format(*trial) + path))    # noqa: E731
        step("a trial spawner of bees, A and B in creative: it has something to make, and waits", ticks=25, shown=True, events=trial,
             action=lambda: setblock(trial, "minecraft:trial_spawner{target_cooldown_length:300,normal_config:" +
                                     bees("total_mobs:2f,simultaneous_mobs:1f,ticks_between_spawn:30,") + "}"))
        step("B plays in survival: found, and forty ticks later a bee - and no second", ticks=130, shown=True, events=trial,
             action=lambda: mode(name_b, "survival"))
        step("the bee is killed: the second, thirty ticks later", ticks=60, shown=True, events=trial, action=lambda: gone("bee"))
        step("...and that: beaten, open in two seconds, a key in three, shut", ticks=130, shown=True, events=trial, action=lambda: gone("bee"))
        step("B in creative again: it rests, and waits", ticks=220, shown=True, events=trial, action=lambda: mode(name_b, "creative"))
        step("one that makes nothing for one player and a bee for two; both play", ticks=100, shown=True, events=trial,
             action=lambda: (console("kill @e[type=minecraft:item]"), setblock(trial, "minecraft:air"), lock.sync(),
                             setblock(trial, "minecraft:trial_spawner{target_cooldown_length:300,normal_config:" +
                                      bees("total_mobs:0f,total_mobs_added_per_player:1f,") + "}"),
                             mode(name_a, "survival"), mode(name_b, "survival")))
        step("its bee is killed: a key for each", ticks=160, shown=True, events=trial, action=lambda: gone("bee"))
        # Seen, and not seen: a wall with the spawner behind it, of what a look goes through and what it does not.
        step("A in creative; a wall of stone between B and a trial spawner: it waits", ticks=30, shown=True, events=trial,
             action=lambda: (console("kill @e[type=minecraft:item]"), mode(name_a, "creative"), setblock(trial, "minecraft:air"), lock.sync(),
                             fill(at(-1, 1, 3), at(1, 4, 3), "minecraft:stone"), lock.sync(),
                             setblock(trial, "minecraft:trial_spawner{normal_config:" + bees("total_mobs:1f,ticks_between_spawn:1000,") + "}")))
        for wall, seen in (("minecraft:oak_leaves", False), ("minecraft:soul_sand", False), ("minecraft:oak_slab[type=top]", True),
                           ("minecraft:glass", True)):
            step(f"...of {wall}: {'seen' if seen else 'not'}", ticks=90 if seen else 30, shown=True, events=trial,
                 action=lambda wall=wall: (setblock(trial, "minecraft:air"), gone("bee"), lock.sync(),
                                           fill(at(-1, 1, 3), at(1, 4, 3), wall), lock.sync(),
                                           setblock(trial, "minecraft:trial_spawner{normal_config:" +
                                                    bees("total_mobs:1f,ticks_between_spawn:1000,") + "}")))
        step("the wall is gone; a bee that would come behind a stone the spawner does not see past: none", ticks=90, shown=True, events=trial,
             action=lambda: (setblock(trial, "minecraft:air"), gone("bee"), lock.sync(), fill(at(-1, 1, 3), at(1, 4, 3), "minecraft:air"),
                             fill(at(1, 1, 4), at(1, 3, 6), "minecraft:stone"), lock.sync(),
                             setblock(trial, "minecraft:trial_spawner{normal_config:" + bees("total_mobs:1f,") + "}")))
        step("the stone is gone: there it is", ticks=30, shown=True, events=trial, action=lambda: fill(at(1, 1, 4), at(1, 3, 6), "minecraft:air"))
        # What stops one in the middle of it.
        for off, on in (("gamerule minecraft:spawn_mobs false", "gamerule minecraft:spawn_mobs true"),
                        ("gamerule minecraft:spawner_blocks_work false", "gamerule minecraft:spawner_blocks_work true"),
                        ("difficulty peaceful", "difficulty easy")):
            step(f"{off}: it waits", ticks=30, shown=True, events=trial, action=lambda off=off: console(off))
            step(f"{on}: found again", ticks=30, shown=True, events=trial, action=lambda on=on: console(on))
        # Ominous. A stone over B's head, so that what hangs there hangs in one place.
        ominous = makes("zombie", -2, 5, "total_mobs:1f,ticks_between_spawn:100000,", ',equipment:{loot_table:"minecraft:equipment/trial_chamber_melee",slot_drop_chances:0f}')
        ominous = ominous.replace("{", '{items_to_drop_when_ominous:"minecraft:spawners/trial_chamber/key",', 1)
        step("a trial spawner with another config for the ominous, B near it: a bee", ticks=90, shown=True, events=trial,
             action=lambda: (setblock(trial, "minecraft:air"), gone("bee"), lock.sync(), setblock(at(0, 4, 0), "minecraft:stone"), lock.sync(),
                             setblock(trial, "minecraft:trial_spawner{target_cooldown_length:300,normal_config:" + bees("total_mobs:1f,") +
                                      ",ominous_config:" + ominous + "}")))
        step("B has a bad omen: it is ominous, its bee gone, its clients told", ticks=22, shown=True, events=trial,
             action=lambda: console(f"effect give {name_b} minecraft:bad_omen 1000 1 true"))
        step("...what hangs over B, a key, falls", ticks=292, shown=True, events=trial)
        step("...and nobody is there: B in creative", ticks=4, loose=True, action=lambda: (mode(name_b, "creative"), console("kill @e[type=minecraft:item]")))
        # The wrong numbers of a tag, and what is left of it. (What is no mob is never drawn: it would stay as it is.)
        wrong = ('{spawn_range:500,total_mobs:-1f,simultaneous_mobs:3f,ticks_between_spawn:-5,spawn_potentials:[{weight:-1,data:{entity:{id:"pig"}}},'
                 '{weight:2,data:{entity:{id:"pig"},custom_spawn_rules:{block_light_limit:16},equipment:{slot_drop_chances:1f}}},{weight:0,data:{entity:{id:"No"}}},'
                 '{weight:1,data:{entity:{id:"cow"},equipment:{loot_table:"a",slot_drop_chances:{head:1f,nose:2f}}}}],loot_tables_to_eject:5}')
        step("a tag with numbers no codec lets through: the rest of it is kept", ticks=3, said=True, events=trial,
             action=lambda: (setblock(trial, "minecraft:air"), lock.sync(),
                             setblock(trial, "minecraft:trial_spawner{normal_config:" + wrong + ',ominous_config:"minecraft:trial_chamber/none",'
                                      "required_player_range:0,target_cooldown_length:-1,total_mobs_spawned:-3,spawn_data:{entity:{},custom_spawn_rules:{sky_light_limit:99}}}"),
                             lock.sync(), asks("normal_config"), lock.sync(), asks("ominous_config"), lock.sync(), asks("required_player_range"),
                             lock.sync(), asks("target_cooldown_length"), lock.sync(), asks("total_mobs_spawned"), lock.sync()))
        for path in ("minecraft:trial_chamber/slow_ranged/stray/ominous", "trial_chamber/breeze/normal"):
            step(f"...one that names {path}", ticks=3, said=True, shown=True, events=trial,
                 action=lambda path=path: (setblock(trial, "minecraft:air"), lock.sync(),
                                           setblock(trial, f'minecraft:trial_spawner{{normal_config:"{path}"}}'), lock.sync(), asks("normal_config")))
        b.give(36, "kPigSpawnEgg", 1)
        idle(3)
        step("B's pig egg on it: both its configs make pigs", ticks=4, said=True, shown=True, events=trial,
             action=lambda: (b.select(0), b.use(trial, face=NORTH, cursor=(0.5, 0.5, 0.0)), lock.sync(), asks("normal_config"), lock.sync(),
                             asks("ominous_config")))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (fill(at(-3, 1, 0), at(3, 4, 6), "minecraft:air"), console("kill @e[type=!player]"), console(f"effect clear {name_b}"),
                             mode(name_a, "creative"), mode(name_b, "creative"), console("gamerule minecraft:spawn_mobs false"),
                             console(f"deop {name_b}")))
        speed(rest_speed)

    # ---- the portals as blocks (server/blocks/portal_blocks.cpp): a fire in a frame of obsidian, the frame broken, a portal a
    # command sets with no frame; an eye into a frame, the twelfth into a ring of them; a gateway that cools down.
    section("portal")
    if console and wanted():
        at = place(92)
        hotbar("kStone", "kEnderEye")
        # (One flint and steel: a stack of more than it stacks to is refused by both - handleSetCreativeModeSlot:
        # "itemStack.getCount() > itemStack.getMaxStackSize()" - and hotbar gives 64.)
        b.give(36, "kFlintAndSteel", 1)
        idle(3)
        step("the console builds a frame of obsidian, two by three inside", ticks=4,
             action=lambda: (fill(at(-1, 0, 3), at(2, 4, 3), "minecraft:obsidian"), lock.sync(),
                             fill(at(0, 1, 3), at(1, 3, 3), "minecraft:air")))
        step("B lights its floor: a nether portal across the inside", ticks=6,
             action=lambda: (b.select(0), b.use(at(0, 0, 3))))
        step("the console takes a block of its side away: the portal goes", ticks=6,
             action=lambda: setblock(at(2, 2, 3), "minecraft:air"))
        step("the console sets a portal along z with nothing around it, and stone across its plane", ticks=6,
             action=lambda: (setblock(at(-2, 2, 5), "minecraft:nether_portal[axis=z]"), lock.sync(),
                             setblock(at(-1, 2, 5), "minecraft:stone")))
        step("...and stone in its plane: it goes", ticks=6, action=lambda: setblock(at(-2, 2, 6), "minecraft:stone"))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (fill(at(-3, 1, 1), at(4, 5, 7), "minecraft:air"), fill(at(-3, 0, 1), at(4, 0, 7), "minecraft:grass_block")))
        # A ring of frames around the three by three from (1, 1, 3): each faces inside; the one B's eye goes into last is
        # the middle of the north row, the one nearest to B.
        ring = [((1 + i, 2), "south") for i in range(3)] + [((1 + i, 6), "north") for i in range(3)] + \
               [((0, 3 + i), "east") for i in range(3)] + [((4, 3 + i), "west") for i in range(3)]
        step("the console sets a frame without an eye; B puts one in", ticks=6,
             action=lambda: (setblock(at(1, 1, 2), "minecraft:end_portal_frame[facing=south]"), lock.sync(),
                             b.select(1), b.use(at(1, 1, 2))))
        step("...and another on it: nothing", ticks=4, action=lambda: b.use(at(1, 1, 2)))
        step("the console sets the rest of a ring, with eyes but one", ticks=6,
             action=lambda: [setblock(at(x, 1, z), f"minecraft:end_portal_frame[facing={f},eye={'false' if (x, z) == (2, 2) else 'true'}]")
                             for (x, z), f in ring if (x, z) != (1, 2)])
        step("B puts the twelfth eye in: the end portal", ticks=6, action=lambda: b.use(at(2, 1, 2)))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (fill(at(-3, 1, 1), at(5, 5, 7), "minecraft:air"), fill(at(-3, 0, 1), at(5, 0, 7), "minecraft:grass_block")))
        step("the console sets a gateway near its 2400th tick, and it cools down", ticks=16, shown=True,
             action=lambda: setblock(at(2, 3, 4), "minecraft:end_gateway{Age:2390L,exit_portal:[I;1,2,3],ExactTeleport:1b}"))
        step("the console clears the place", ticks=6, loose=True, action=lambda: setblock(at(2, 3, 4), "minecraft:air"))
        # Whoever stands in a gateway while it cools down is taken when that is over: one with the second tick, and forty after that
        # the next. (Five ticks for each to be seen where it is then: here it is there a loop later than it is taken.)
        out = ",".join(map(str, at(5, 1, 6)))
        stands = " ".join(str(v + 0.5 if i != 1 else v) for i, v in enumerate(at(2, 1, 4)))
        step("the console sets a gateway, and three armor stands stand in it: it takes one", ticks=20, follow=True,
             action=lambda: (setblock(at(2, 1, 4), f"minecraft:end_gateway{{Age:300L,exit_portal:[I;{out}],ExactTeleport:1b}}"), lock.sync(),
                             console(f"summon armor_stand {stands}"), lock.sync(), console(f"summon armor_stand {stands}"), lock.sync(),
                             console(f"summon armor_stand {stands}")))
        step("...and nobody else, while it cools down", ticks=21, follow=True)
        step("...with the next, the second", ticks=5, follow=True)
        step("...and nobody else, once more", ticks=35, follow=True)
        step("...and the third", ticks=5, follow=True)
        # The event of its cooldown - a beam, and for the server the forty ticks once more - goes to the last block of all that who is
        # taken is in, on the way it came: to the gateway of what is no larger than that, and past it of most else.
        x, y, z = at(2, 1, 4)
        for what, off, motion, more in (
                ("item", (0.5, 0.0, 0.5), (0, 0, 0), 'Item:{id:"minecraft:stone"},PickupDelay:32767s,'),
                ("item", (0.95, 0.0, 0.5), (0, 0, 0), 'Item:{id:"minecraft:stone"},PickupDelay:32767s,'),
                ("item", (0.05, 0.0, 0.5), (0, 0, 0), 'Item:{id:"minecraft:stone"},PickupDelay:32767s,'),
                ("snowball", (-1.0, 0.4, 0.5), (0.8, 0.0, 0.0), ""), ("snowball", (2.0, 0.4, 0.5), (-0.8, 0.0, 0.0), ""),
                ("snowball", (0.95, 0.4, -1.0), (0.0, 0.0, 0.8), ""), ("snowball", (0.05, 0.4, 2.0), (0.0, 0.0, -0.8), ""),
                ("snowball", (0.5, 2.2, 0.5), (0.0, -0.8, 0.0), ""), ("snowball", (0.95, 2.2, 0.05), (0.02, -0.8, 0.02), ""),
                ("chicken", (0.5, 0.0, 0.5), (0, 0, 0), "NoAI:1b,"), ("chicken", (0.9, 0.0, 0.9), (0, 0, 0), "NoAI:1b,"),
                ("chicken", (0.1, 0.0, 0.1), (0, 0, 0), "NoAI:1b,"), ("cow", (0.5, 0.0, 0.5), (0, 0, 0), "NoAI:1b,"),
                ("minecart", (0.5, 0.0, 0.5), (0, 0, 0), ""), ("minecart", (0.3, 0.0, 0.5), (0, 0, 0), "")):
            place_of = " ".join(f"{v + o:g}" for v, o in zip((x, y, z), off))
            step(f"...{what} at {off}, going {motion}", ticks=44, shown=True, loose=True,
                 action=lambda: console(f"summon {what} {place_of} {{{more}Motion:[{motion[0]}d,{motion[1]}d,{motion[2]}d]}}"))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (setblock(at(2, 1, 4), "minecraft:air"), console("kill @e[type=!player]")))

    # ---- the creaking heart as a block (server/blocks/creaking_hearts.cpp), on a peaceful server, where it makes no creaking: its
    # logs, the hour, what a hand places and what it leaves. When it looks about by itself is drawn (`about`: that it does is
    # compared). What it makes and holds is mob_probe.py's, part creaking.
    section("hearts")
    if console and wanted():
        at = place(97)
        hotbar("kCreakingHeart", "kPaleOakLog", "kStone")
        mid, up, down = at(0, 2, 4), at(0, 3, 4), at(0, 1, 4)
        step("the console sets a heart by day, and a comparator that reads it", ticks=6, shown=True,
             action=lambda: (console("time set 6000"), setblock(at(0, 1, 5), "minecraft:stone"), setblock(mid, "minecraft:creaking_heart"),
                             setblock(at(0, 2, 5), "minecraft:comparator[facing=north]")))
        step("...a pale oak log under it", ticks=4, action=lambda: setblock(down, "minecraft:pale_oak_log"))
        for log in ("pale_oak_log[axis=x]", "oak_log", "stripped_oak_wood"):
            step(f"...{log} on it: nothing", ticks=4, action=lambda log=log: setblock(up, "minecraft:" + log))
        step("...stripped pale oak wood: it sleeps", ticks=4, action=lambda: setblock(up, "minecraft:stripped_pale_oak_wood"))
        step("it looks about, and sleeps on", ticks=60, about=[mid])
        step("by night it wakes", ticks=40, about=[mid], action=lambda: console("time set 18000"))
        step("in the morning it sleeps", ticks=40, about=[mid], action=lambda: console("time set 23500"))
        step("its upper log gone: it is uprooted", ticks=40, about=[mid], action=lambda: setblock(up, "minecraft:air"))
        step("...another there, by night: awake", ticks=4, action=lambda: (console("time set 13000"), setblock(up, "minecraft:pale_oak_wood")))
        step("the console sets one with its logs there: awake with the next tick", ticks=4, shown=True,
             action=lambda: (setblock(mid, "minecraft:air"), lock.sync(), setblock(mid, "minecraft:creaking_heart[natural=true]")))
        step("B breaks it", ticks=6, shown=True, action=lambda: b.dig(mid))
        step("B places one between the logs, against the lower one", ticks=6, shown=True,
             action=lambda: (b.select(0), b.use(down)))
        step("the console destroys it: its resin", ticks=6, chance=True,
             action=lambda: console("setblock %d %d %d minecraft:air destroy" % mid))
        step("two logs from west to east, and B's heart against the side of one", ticks=6, shown=True,
             action=lambda: (setblock(at(1, 1, 2), "minecraft:pale_oak_log[axis=x]"), setblock(at(3, 1, 2), "minecraft:pale_oak_log[axis=x]"),
                             lock.sync(), b.select(0), against(at(1, 1, 2), EAST)))
        step("...and one that has none, against the ground", ticks=6, shown=True, action=lambda: b.use(at(2, 0, 4)))
        step("a hopper gives it nothing, a note block over it sounds as over wood", ticks=6,
             action=lambda: (setblock(at(2, 2, 4), "minecraft:note_block"), lock.sync(), setblock(at(3, 2, 4), "minecraft:redstone_block")))
        step("the console clears the place", ticks=6, loose=True,
             action=lambda: (console("time set 6000"), fill(at(-1, 1, 1), at(4, 5, 7), "minecraft:air"),
                             console("kill @e[type=minecraft:item]")))

    # ---- lightning (server/lightning.cpp): what a bolt does to the blocks it comes down on. (Whom it hits: mob_probe.py, the part
    # of that name. When it is seen again after its first two ticks is drawn, and nothing here is of those.)
    section("lightning")
    if console and wanted():
        at = place(101)
        near = lambda n: console(f"gamerule minecraft:fire_spread_radius_around_player {n}")
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)        # (copper weathers by a random tick, and a rod is copper)

        def strike(dx: int, dy: int, dz: int) -> None:
            """A bolt on top of the block that is there."""
            x, y, z = at(dx, dy, dz)
            console(f"summon minecraft:lightning_bolt {x + 0.5} {y + 1} {z + 0.5}")

        step("the console lays stone, and nothing lights a fire", ticks=4,
             action=lambda: (near(0), fill(at(-5, 0, 1), at(5, 0, 10), "minecraft:stone")))
        # Its power is there with the bolt's first tick - which is told behind that tick, sooner or later: the step of its own - and
        # over with the eighth after it, and the lamp beside it goes out four later. That is counted from a stone that is set, or
        # taken away, as they begin: what a step's action does to a block is its tick 0.
        marks = [0]

        def struck(name: str, dx: int, dy: int, dz: int) -> None:
            step(f"{name} is struck", lambda: strike(dx, dy, dz), ticks=1)
            marks[0] += 1
            step(f"{name}: how long its power lasts", ticks=16,
                 action=lambda: setblock(at(5, 1, 2), "minecraft:stone" if marks[0] % 2 else "minecraft:air"))

        for name, facing in (("a rod that stands", "up"), ("a rod that lies", "east"), ("a rod that lies across", "north"), ("a rod that hangs", "down")):
            step(f"{name}, with a lamp beside it", ticks=4,
                 action=lambda facing=facing: (setblock(at(0, 1, 4), f"minecraft:lightning_rod[facing={facing}]"),
                                               setblock(at(1, 1, 4), "minecraft:redstone_lamp")))
            struck(name, 0, 1, 4)
        step("a bolt that comes down beside a rod", lambda: strike(-2, 0, 4), ticks=12)
        # (Copper that has weathered is as new when it is struck, and a rod is copper: it is another block then, whose onPlace asks
        # for the tick that ends its power.)
        step("a rod that has weathered, and one that is waxed", ticks=4,
             action=lambda: (setblock(at(0, 1, 4), "minecraft:oxidized_lightning_rod"), setblock(at(3, 1, 7), "minecraft:waxed_oxidized_lightning_rod")))
        struck("a rod that has weathered", 0, 1, 4)
        struck("a rod that is waxed", 3, 1, 7)
        step("copper that has weathered, stairs of it, and waxed", ticks=4,
             action=lambda: (setblock(at(-3, 1, 4), "minecraft:oxidized_copper"),
                             setblock(at(-3, 1, 7), "minecraft:weathered_cut_copper_stairs[facing=east,half=top]"),
                             setblock(at(-3, 1, 10), "minecraft:waxed_oxidized_copper")))
        step("a bolt on the copper", lambda: strike(-3, 1, 4), ticks=6)
        step("a bolt on the stairs", lambda: strike(-3, 1, 7), ticks=6)
        step("a bolt on the waxed copper", lambda: strike(-3, 1, 10), ticks=6)
        step("the console clears the place, and lays netherrack", ticks=6,
             action=lambda: (fill(at(-5, 1, 1), at(5, 3, 10), "minecraft:air"), fill(at(-2, 0, 3), at(2, 0, 7), "minecraft:netherrack")))
        lit = at(0, 1, 5)
        step("on normal, with nobody near enough for a fire: none", ticks=60, about=[lit],
             action=lambda: (console("difficulty normal"), strike(0, 0, 5)))
        step("on normal: a fire in its first tick", ticks=1, about=[lit], action=lambda: (near(128), strike(0, 0, 5)))
        step("the bolt goes, and the fires", ticks=60, loose=True)
        step("the console puts them out", ticks=6, loose=True, action=lambda: fill(at(-4, 1, 1), at(4, 3, 9), "minecraft:air"))
        step("on easy: none in its first", ticks=1, about=[lit], action=lambda: (console("difficulty easy"), strike(0, 0, 5)))
        step("...but when it is seen again", ticks=60, about=[lit], until=lambda blocks: lit in blocks)
        step("the console clears the place again", ticks=60, loose=True,
             action=lambda: (console("difficulty peaceful"), fill(at(-5, 1, 1), at(5, 3, 10), "minecraft:air"),
                             fill(at(-5, 0, 1), at(5, 0, 10), "minecraft:grass_block")))
        speed(rest_speed)

    # ---- what enchanted boots do where their wearer goes (server/entities/boots.cpp): at night, when no ice melts.
    section("boots")
    if console and wanted():
        at = place(103)
        speed = lambda n: (console(f"gamerule minecraft:random_tick_speed {n}"), idle(3))
        speed(0)
        console(f"op {name_b}")
        console("time set 18000")
        idle(3)
        known = list(mc.load_registry("enchantment"))
        wears = lambda **levels: b.give(8, "kDiamondBoots", 1, {"kEnchantments": mc.varint(len(levels)) + b"".join(      # noqa: E731
            mc.varint(known.index("minecraft:" + name)) + mc.varint(level) for name, level in levels.items())} if levels else {})

        def go(dx: float = 0.0, dy: float = 0.0, dz: float = 0.0, ground: bool = True) -> None:
            b.move(dx=dx, dy=dy, dz=dz, ground=ground)
            b.tick_end()

        step("two pools with a path between them, a stone over one, a wet slab in it", ticks=12,
             action=lambda: (fill(at(-6, 0, 1), at(-1, 0, 12), "minecraft:water"), fill(at(1, 0, 1), at(6, 0, 12), "minecraft:water"),
                             setblock(at(2, 1, 3), "minecraft:stone"), setblock(at(2, 0, 2), "minecraft:oak_slab[waterlogged=true]")))
        step("B puts on boots with frost walker II", lambda: wears(frost_walker=2), ticks=4)
        step("...goes a block along the path", lambda: go(dz=1.0), ticks=4)
        step("...to the end of its block", lambda: go(dz=0.4), ticks=4)
        step("...two blocks in the air", lambda: go(dy=1.2, dz=1.6, ground=False), ticks=2)
        # (Who comes down says that it stands before the server has it stand: it is told what is under it - forceSendPlayerSupportBlocks,
        # every two hundred of its ticks at most, which go on while the game stands. So such a step says which blocks it is about.)
        pools = [at(dx, 0, dz) for dx in range(-6, 7) for dz in range(1, 13)]
        step("...and comes down", lambda: go(dy=-1.2), ticks=4, about=pools)
        step("...with frost walker I, two blocks on", lambda: (wears(frost_walker=1), lock.sync(), go(dz=2.0)), ticks=4)
        step("...with none, two blocks on", lambda: (wears(), lock.sync(), go(dz=2.0)), ticks=4)
        x, y, z = at(0, 3, 10)
        step("an armor stand that wears some falls on the path", ticks=20,
             action=lambda: console(f'summon minecraft:armor_stand {x + 0.5} {y} {z + 0.5} {{equipment:{{feet:{{id:"minecraft:iron_boots",count:1,'
                                    'components:{"minecraft:enchantments":{"minecraft:frost_walker":1}}}}}'))
        step("the console takes it all away, and lays soul soil across a floor of stone", ticks=4,
             action=lambda: (console("kill @e[type=minecraft:armor_stand]"), fill(at(-6, 1, 1), at(6, 2, 12), "minecraft:air"),
                             fill(at(-6, 0, 1), at(6, 0, 12), "minecraft:stone"), fill(at(-2, 0, 2), at(2, 0, 4), "minecraft:soul_soil")))

        def asks() -> None:
            lock.sync()
            for which in ("speed", "efficiency"):
                b.c.send("chat_command", mc.mc_str(f"attribute @s minecraft:movement_{which} get"))

        for name, act in (("B puts on boots with soul speed III, on stone", lambda: wears(soul_speed=3)),
                          ("...goes onto the soul soil", lambda: go(dz=-4.0)),      # (from the seventh block of the path to the third)
                          ("...up in the air", lambda: go(dy=1.2, ground=False)),
                          ("...in the air over stone", lambda: go(dx=2.0, dz=2.0, ground=False)),
                          ("...down on it", lambda: go(dy=-1.2)),
                          ("...in the air again, over the soil", lambda: go(dx=-2.0, dy=1.2, dz=-2.0, ground=False)),
                          ("...down on that", lambda: go(dy=-1.2)),
                          ("...with soul speed I in the place of III", lambda: wears(soul_speed=1)),
                          ("...with none", lambda: wears())):
            step(name, lambda act=act: act(), ticks=3, about=pools)
            step(name + ": how fast it is", asks, ticks=2, said=True)
        step("the console clears the place", ticks=4, loose=True,
             action=lambda: (console(f"deop {name_b}"), console("time set 6000"), fill(at(-6, 0, 1), at(6, 0, 12), "minecraft:grass_block")))
        speed(rest_speed)

    section("tnt")
    at = place(6)
    hotbar("kStone", "kTnt", "kRedstoneBlock")
    step("B places TNT west, east, south and north of an empty place",
         lambda: (b.select(1), b.use(at(-1, 0, 3)), b.use(at(1, 0, 3)), b.use(at(0, 0, 4)), b.use(at(0, 0, 2))))
    step("...and, against a stone on the southern one, over it",
         lambda: (b.select(0), b.use(at(0, 1, 4)), b.select(1), against(at(0, 2, 4), NORTH)))
    step("B places a block of redstone in the middle", lambda: (b.select(2), b.use(at(0, 0, 3))), ticks=10)
    step("the fuses burn", ticks=95, loose=True)
    step("afterwards", ticks=30, loose=True)

    for bot in (a, b):
        bot.c.close()
    lock.close()
    # (A packet's stamp is the tick that brought it: "tick_ms" 1. Older recordings stamped milliseconds.)
    Path(out_path).write_text(json.dumps({"origin": origin, "ids": {"A": a.entity_id, "B": b.entity_id}, "tick_ms": 1,
                                          "steps": steps}))
    print(f"wrote {out_path}")


def _newest(bot, kind: str) -> int:
    """The entity of this kind that a bot was shown last."""
    found = 0
    for name, hexdata in bot.log:
        if name == "add_entity":
            r = mc.Reader(bytes.fromhex(hexdata))
            eid = r.varint()
            r.take(16)
            if r.varint() == mc.ENTITY_TYPE[kind]:
                found = eid
    return found


def _blocks(log: list) -> dict:
    out = {}
    for name, hexdata in log:
        r = mc.Reader(bytes.fromhex(hexdata))
        if name == "block_update":
            pos, state = mc.parse_block_update(r)
            out[pos] = state
        elif name == "section_blocks_update":
            out.update(mc.parse_section_blocks_update(r))
    return out


# ----------------------------------------------------------------------------- diff

def _anonymous(text):
    """A message without who it is about: a UUID is drawn."""
    if isinstance(text, dict):
        return {k: _anonymous(v) for k, v in text.items() if k not in ("insertion", "uuid")}
    return [_anonymous(v) for v in text] if isinstance(text, list) else text


def _rel(pos, origin) -> tuple:
    return tuple(p - o for p, o in zip(pos, origin))


SOIL = (mc.BLOCK["kGrassBlock"], mc.BLOCK["kDirt"])
OF_BLOCKS = {"block", "level_event", "add_transient_block", "sound", "blocks in the end"}


def _rel_pos(tag, origin):
    """A tag with the "Pos" of an entity in it (a spawner's SpawnData) - counted from the origin, as every place is."""
    if isinstance(tag, dict):
        return {k: ([v[i] - origin[i] for i in range(3)] if k == "Pos" and isinstance(v, list) and len(v) == 3
                    else _rel_pos(v, origin)) for k, v in tag.items()}
    if isinstance(tag, list):
        return [_rel_pos(v, origin) for v in tag]
    return tag


def _normalise(rec: dict, who: str) -> dict[str, list]:
    origin = rec["origin"]
    tick_ms = rec.get("tick_ms", 50.0)     # (a recording of before there was --tick-rate: vanilla's 50)
    kinds: dict[int, str] = {}     # entity id -> "tnt1", "falling2"
    counts = {"tnt": 0, "item": 0, "falling": 0}
    dropped: dict[int, tuple] = {}  # item entity -> the stack it was dropped as
    spots: dict[int, list] = {}     # every other entity a bot was shown - the other bot, an armor stand - and where it is
    loose: set = set()              # ...and the items of a step that asks only where they end (follow="ends")
    out = {}
    for st in rec["steps"]:
        rows = []
        items = []
        first = None               # when the first of the step's events that a tick sends came
        first_event = None         # ...and the first of its level events (a step of `events`)
        timed = st.get("about") is None     # (a step about random ticks says what it is about)
        final: dict = {}           # for the steps that are about random ticks: what the blocks ended up as
        mobs: dict = {}            # (kind, cell) -> how many appeared there

        def row(kind: str, text: str, ms: int | None = None, chunk: tuple = ()) -> None:
            """`ms`: when it came - of what a server sends with its tick. A level event and a
            sound are sent when they happen: by vanilla between two ticks if a packet was the
            cause, a moment before that tick's block changes; by ours with them. `chunk`: of a
            block change, the chunk it is in (see _streams)."""
            nonlocal first
            if ms is None or not timed:
                rows.append((kind, text))
                return
            if first is None:
                first = ms
            rows.append((kind, f"+{round((ms - (first if first_event is None else first_event)) / tick_ms)}t {text}", *chunk))

        def far(pos) -> bool:
            """Whether a place is out of what a step of `events` is about."""
            at = st.get("events")
            return bool(at) and max(abs(pos[0] - at[0]), abs(pos[2] - at[2])) > 12

        about = None if st.get("about") is None else {tuple(p) for p in st["about"]}
        follow = bool(st.get("follow"))
        afloat: dict[int, str] = {}     # in a step that follows its items: an item's name, in the order they appeared

        def moving(eid: int) -> str | None:
            """The entity whose moves this step compares: a falling block always, an item where the step follows them."""
            kind = kinds.get(eid, "")
            return kind if kind.startswith("falling") else afloat.get(eid)

        taken: set = set()      # the others (see `spots`) that were moved in this step

        def other(eid: int, to=None, by=None) -> bool:
            """An entity that is none of the kinds above - the other bot, an armor stand: where it is now. True if
            it is one."""
            if eid in kinds and eid not in loose:
                return False
            if to is not None:
                # (Told where it is, out of turn: a move only if that is somewhere else than it was known to be.)
                if eid in spots and [round(v, 3) for v in spots[eid]] != [round(v, 3) for v in to]:
                    taken.add(eid)
                spots[eid] = list(to)
            elif by != (0, 0, 0):
                taken.add(eid)
                if eid in spots:
                    spots[eid] = [v + d / 4096 for v, d in zip(spots[eid], by)]
            return True

        def when(eid: int, ms: int) -> int | None:
            """Of a falling block, the tick a move came with. Of an item that is followed, none:
            it is told every tick, so its moves in their order are its ticks - and the tick a
            packet is stamped with slips by one whenever a bot answers a mark a loop late (what
            the tracker shows of a tick, it shows in the loop after: pace.py)."""
            return None if eid in afloat else ms

        for name, hexdata in st.get(who + " before", ()):
            r = mc.Reader(bytes.fromhex(hexdata))
            eid = r.varint()
            if name == "add_entity":    # (the other bot, come into sight again)
                r.take(16)
                if r.varint() not in (TNT, ITEM_ENTITY, FALLING):
                    kinds.pop(eid, None)
                    spots[eid] = [r.f64(), r.f64(), r.f64()]
            elif name == "entity_position_sync":
                if r.u8():
                    r.u8()
                other(eid, to=(r.f64(), r.f64(), r.f64()))
            else:
                if r.u8() & 2:
                    r.bool(), r.varint()
                other(eid, by=(r.i16(), r.i16(), r.i16()))
        taken.clear()
        if st.get("loose"):
            out[st["step"]] = [("explosions", str(sum(name == "explode" for name, _, _ in st[who])))]
            continue
        for name, hexdata, ms in st[who]:
            r = mc.Reader(bytes.fromhex(hexdata))
            if name in ("block_update", "section_blocks_update"):
                changed = [mc.parse_block_update(r)] if name == "block_update" else sorted(mc.parse_section_blocks_update(r).items())
                for pos, state in changed:
                    if not timed:
                        if about is None or tuple(pos) in about:
                            final[_rel(pos, origin)] = state
                    elif state not in SOIL:     # (a random tick, whenever it falls: see the top)
                        row("block", f"{_rel(pos, origin)} = {state}", ms,
                            ((pos[0] // 16 - origin[0] // 16, pos[2] // 16 - origin[2] // 16),))
            elif name == "level_event":
                kind = r.i32()
                where = mc.unpack_block_pos(r.u64())
                # (Not the sparks of copper that lightning runs along: how far it does is drawn. A rod's say its axis.)
                if about is None or tuple(where) in about:
                    data = r.i32()
                    if (kind, data) == (3002, -1):
                        continue
                    said = f"{kind} at {_rel(where, origin)} data {data} global {r.bool()}"
                    if st.get("events"):
                        if far(where):      # (a sheep that came by itself eats grass)
                            continue
                        first_event = ms if first_event is None else first_event
                        said = f"+{ms - first_event}t {said}"
                    row(name, said)
            elif name == "block_event":
                if st.get("shown"):     # (the lid of a shulker box: sent as its tick runs it, which is when it happens)
                    where = _rel(mc.unpack_block_pos(r.u64()), origin)
                    rows.append((name, f"lid at {where}: {r.u8()} {r.u8()} of block {r.varint()}"))
            elif name == "add_transient_block":
                pos = _rel(mc.unpack_block_pos(r.u64()), origin)
                row(name, f"{pos} = {r.varint()}", ms)
            elif name == "debug/event":
                if st.get("heard"):
                    event, where = mc.read_debug_event(r)
                    if st.get("chance") and event == mc.GAME_EVENT["kHitGround"]:
                        continue            # (what is dropped, wherever and whenever it lands)
                    # (By its block: where something lands or steps is a matter of its own, compared by the probes of what moves.)
                    rows.append((name, f"+{ms}t {GAME_EVENTS[event]} in {_rel(tuple(math.floor(v) for v in where), origin)}"))
            elif name == "level_particles":
                particle = r.varint()
                if st.get("heard") and particle == mc.PARTICLE["kVibration"]:
                    to, ticks = mc.read_vibration(r)
                    r.take(2)
                    where = tuple(math.floor(v) for v in (r.f64(), r.f64(), r.f64()))
                    rows.append((name, f"+{ms}t a vibration from {_rel(where, origin)} to {_rel(to, origin)} in {ticks} ticks"))
            elif name == "update_mob_effect":
                if st.get("heard") and r.varint() == rec["ids"][who]:
                    rows.append((name, f"+{ms}t effect {r.varint()}: {r.d[r.i:].hex()}"))
            elif name in ("system_chat", "test_instance_block_status"):
                if st.get("said"):
                    text = r.nbt()
                    if st.get("heard") or st["step"] == "it is asked for: one, whole":
                        text = _anonymous(text)
                    # (what the console's commands say to the operators is not the section's; a block's place, said in
                    # a message, is counted from where the bots stand - as everything else is)
                    if isinstance(text, dict) and text.get("translate") == "chat.type.admin":
                        continue
                    if isinstance(text, dict) and len(text.get("with", ())) >= 3 and all(isinstance(v, int) for v in text["with"][:3]):
                        text = {**text, "with": [*_rel(text["with"][:3], origin), *text["with"][3:]]}
                    rows.append((name, json.dumps(text, sort_keys=True) +
                                 (f" overlay {r.bool()}" if name == "system_chat" else
                                  f" size {(r.varint(), r.varint(), r.varint()) if r.bool() else None}")))
            elif name == "block_entity_data":
                if st.get("shown"):     # (a compound's entries come in the order of a hash map: sorted)
                    where = _rel(mc.unpack_block_pos(r.u64()), origin)
                    kind = r.varint()
                    tag = _rel_pos(r.nbt(), origin)
                    if isinstance(tag, dict) and "next_mob_spawns_at" in tag:   # (a trial spawner's: a tick of that world's own time)
                        tag["next_mob_spawns_at"] = "a tick"
                    rows.append((name, f"{where} type {kind}: {json.dumps(tag, sort_keys=True)}"))
            elif name == "sound":
                sound = r.varint() - 1
                if sound < 0:           # a sound that is named (a head on a note block): its name, and no fixed range
                    sound = r.str()
                    r.bool()
                    if st.get("shown"):
                        rows.append((name, f"{sound} source {r.varint()}"))
                    continue
                source = r.varint()
                pos = tuple(v / 8 - o for v, o in zip((r.i32(), r.i32(), r.i32()), origin))
                # Only the sounds this server makes at all - and of those an entity's (a splash,
                # the hiss of its fire: every source but BLOCKS) only where the step follows its
                # items: what a block drops is thrown as chance has it, so where and when it
                # meets water is no rule.
                # ...and not a conduit's hum: every eightieth tick of the game, and now and then by chance.
                if sound in (mc.SOUND["kBlockConduitAmbient"], mc.SOUND["kBlockConduitAmbientShort"]):
                    continue
                # ...nor, in a step that says what it is about, sculk as it spreads: how much charge a death left
                # is drawn, and so is where it goes from its second step on.
                if about is not None and sound == mc.SOUND["kBlockSculkSpread"]:
                    continue
                # ...nor a brush on what gives nothing: a stroke a tenth tick of its holder's, which are not the game's.
                if sound == mc.SOUND["kItemBrushBrushingGeneric"]:
                    continue
                if st.get("heard") and sound in WARDEN_SOUNDS:     # (where a warden is heard to come from is drawn)
                    row(name, f"{sound} source {source}")
                elif sound in mc.SOUND.values() and (source == 4 or follow):
                    row(name, f"{sound} source {source} at {pos}")
            elif name == "sound_entity":
                if st.get("shown"):     # (a sound that is an entity's - a ghastling's: which sound, not whose id)
                    rows.append((name, f"{r.varint() - 1} source {r.varint()}"))
            elif name == "explode":
                rows.append(("  (not compared)", "an explosion"))
            elif name == "add_entity":
                eid = r.varint()
                r.take(16)
                etype = r.varint()
                pos = (r.f64(), r.f64(), r.f64())
                if far(pos):
                    kinds.pop(eid, None)
                    continue
                velocity = tuple(round(v, 4) for v in mc.read_lp_vec3(r))
                r.take(3)
                data = r.varint()
                if etype not in (TNT, ITEM_ENTITY, FALLING):
                    kinds.pop(eid, None)
                    spots[eid] = list(pos)
                if etype in MOBS and st.get("shown"):
                    cell = _rel(tuple(math.floor(v) for v in pos), origin)
                    mobs[(MOBS[etype], cell)] = mobs.get((MOBS[etype], cell), 0) + 1
                if etype in (TNT, ITEM_ENTITY, FALLING):
                    kind = "tnt" if etype == TNT else "item" if etype == ITEM_ENTITY else "falling"
                    counts[kind] += 1
                    kinds[eid] = f"{kind}{counts[kind]}"
                    dropped.pop(eid, None)      # (an id is used again, by this server soon)
                    if etype == ITEM_ENTITY and st.get("follow") == "ends":
                        loose.add(eid)
                        spots[eid] = list(pos)
                    elif etype == ITEM_ENTITY and follow:
                        afloat[eid] = f"afloat{len(afloat) + 1}"
                        rows.append(("add_entity", f"an item at {_rel(pos, origin)} velocity {velocity}"))
                    if etype == FALLING:
                        row(name, f"a falling block of {data} at {_rel(pos, origin)} velocity {velocity}", ms)
                    elif etype == TNT:
                        # Vanilla shows a primed TNT the moment it is made, ours with the tick's other
                        # entities: which TNT went off first is in the order, not in the moment.
                        rows.append(("add_entity", f"a primed TNT at {_rel(pos, origin)}"))
            elif name == "set_entity_data":
                eid = r.varint()
                if eid not in kinds:
                    continue
                data = mc.read_entity_data(r)
                if kinds[eid].startswith("item"):
                    if mc.ITEM_DATA["kItem"] in data:
                        # What was dropped - not what two stacks that lay close enough became later.
                        stack = tuple(data[mc.ITEM_DATA["kItem"]][1][:2])
                        if dropped.setdefault(eid, stack) == stack:
                            # (...with what it carries, where the step is about that: as text, a component's map sorted)
                            items.append((*stack, json.dumps(data[mc.ITEM_DATA["kItem"]][1][2], sort_keys=True, default=str))
                                         if st.get("shown") else stack)
                elif kinds[eid].startswith("falling"):
                    start = data.get(mc.FALLING_DATA["kStartPos"])
                    if start:
                        rows.append(("set_entity_data", f"{kinds[eid]} began at {_rel(start[1], origin)}"))
            elif name in ("move_entity_pos", "move_entity_pos_rot"):
                eid = r.varint()
                if moving(eid) or eid not in kinds or eid in loose:
                    props = r.u8()
                    if props & 2:   # (VecDelta.Stepped: whether it is begun at once, and one step)
                        r.bool(), r.varint()
                    dx, dy, dz = r.i16(), r.i16(), r.i16()
                    if other(eid, by=(dx, dy, dz)):
                        continue
                    row(name, f"{moving(eid)} by ({dx}, {dy}, {dz}) ground {props & 1}", when(eid, ms))
            elif name == "entity_position_sync":
                eid = r.varint()
                if moving(eid) or eid not in kinds or eid in loose:
                    if r.u8():      # (as container_probe.py reads it)
                        r.u8()
                    there = (r.f64(), r.f64(), r.f64())
                    if other(eid, to=there):
                        continue
                    pos = _rel(there, origin)
                    row(name, f"{moving(eid)} at {pos} {r.d[r.i:].hex()}", when(eid, ms))
            elif name == "set_entity_motion":
                eid = r.varint()
                if moving(eid):
                    velocity = tuple(round(v, 4) for v in mc.read_lp_vec3(r))
                    # An item that lies still is given its weight every tick and moved every fourth, by its id
                    # (ItemEntity.tick: "(tickCount + getId()) % 4 == 0"): which of the two a tracker's look falls on
                    # is nobody's rule.
                    if velocity != (0.0, -0.04, 0.0):
                        row(name, f"{moving(eid)} velocity {velocity}", when(eid, ms))
            elif name == "teleport_entity":
                eid = r.varint()
                if moving(eid):
                    row(name, f"{moving(eid)} {r.d[r.i:].hex()}", when(eid, ms))
            elif name == "remove_entities":
                for eid in [r.varint() for _ in range(r.varint())]:
                    if moving(eid):
                        row(name, moving(eid), when(eid, ms))
            elif name == "disconnect":
                rows.append((name, hexdata))
        if final:
            rows.append(("blocks in the end", str(sorted(final.items()))))
        # The others that a step which follows what it moves has taken somewhere: where each is in the end - not move
        # by move, which is a tracker's turn (every second tick for a player, every third for an armor stand, from
        # whenever it began to count).
        if follow:
            ends = sorted(tuple(round(v, 3) for v in _rel(spots[eid], origin)) for eid in taken if eid in spots)
            for end in ends:
                rows.append(("others", f"one ends at {end}"))
            if len(ends) != len(taken):
                rows.append(("others", f"{len(taken) - len(ends)} moved from where nobody said"))
        for (kind, cell), count in sorted(mobs.items()):    # (how many tadpoles is drawn)
            rows.append(("mobs", f"{'some' if kind == 'tadpole' else count} {kind} in {cell}"))
        if items and not st.get("chance"):
            rows.append(("items on the ground", str(sorted(items))))
        # A falling block is told where it began twice when it is seen from its first tick: once with the
        # entity, once as a value that changed. Either server does; which comes first is not the point.
        if st.get("heard"):     # (each of its ticks has loops of a game that stands behind it, by which a tracker's turns come)
            rows = [r for r in rows if r[0] not in ("move_entity_pos", "move_entity_pos_rot", "set_entity_motion", "entity_position_sync")]
        out[st["step"]] = rows
    return out


def _chunk_by_chunk(rows: list) -> list:
    """The block changes of one tick, chunk after chunk: which chunk a server tells first is
    chance (see the top), what it says of each, and in which order, is not."""
    out, i = [], 0
    while i < len(rows):
        j = i + 1
        if rows[i][0] == "block" and len(rows[i]) > 2:
            tick = rows[i][1].split()[0]
            while j < len(rows) and rows[j][0] == "block" and len(rows[j]) > 2 and rows[j][1].split()[0] == tick:
                j += 1
            out += sorted(rows[i:j], key=lambda r: r[2])    # (stable: a chunk's own changes stay as they came)
        else:
            out.append(rows[i])
        i = j
    return out


def _streams(rows: list) -> tuple:
    """What is compared of a step: what is said about blocks, in its order; which entities
    appear, in theirs; and what is said of each entity, in its own (see the top)."""
    blocks = _chunk_by_chunk([r for r in rows if r[0] in OF_BLOCKS])
    appear = [r for r in rows if r[0] == "add_entity"]
    each: dict[str, list] = {}
    for r in rows:
        if r[0] in OF_BLOCKS or r[0] == "add_entity":
            continue
        words = r[1].split()
        label = r[0] if not words or r[0] in ("items on the ground", "explosions", "disconnect") else \
            words[1] if words[0].startswith("+") and len(words) > 1 else words[0]
        each.setdefault(label, []).append(r)
    return blocks, appear, each


def _slipped(ref: list, ours: list) -> list:
    """Ours, of a step of `events`: a block change that is what vanilla's is, a tick sooner or later, is vanilla's (see step)."""
    if len(ref) != len(ours):
        return ours
    out = []
    for x, y in zip(ref, ours):
        if x[0] == y[0] == "block":
            (tx, _, what_x), (ty, _, what_y) = x[1].partition(" "), y[1].partition(" ")
            if what_x == what_y and abs(int(tx[1:-1]) - int(ty[1:-1])) <= 1:
                y = x
        out.append(y)
    return out


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = json.load(open(path_ref)), json.load(open(path_ours))
    different = 0
    by_events = {st["step"] for st in ref["steps"] if st.get("events")}
    for who in ("A", "B"):
        print(f"################ what {who} is told (left: {path_ref}, right: {path_ours})")
        left, right = _normalise(ref, who), _normalise(ours, who)
        for step in left:
            if step not in right:
                print(f"== {step}: only on the left")
                continue
            x, y = left[step], right[step]
            notes = [r[1] for r in x + y if r[0] == "  (not compared)"]
            x = [r for r in x if r[0] != "  (not compared)"]
            y = [r for r in y if r[0] != "  (not compared)"]
            if step in by_events:
                y = _slipped(x, y)
            same = _streams(x) == _streams(y)
            print(f"== {step}: {'same' if same else 'DIFFERENT'} ({len(x)} / {len(y)} rows)")
            different += not same
            for i in range(max(len(x), len(y)) if not same or "-v" in sys.argv else 0):
                lhs = x[i] if i < len(x) else ("", "")
                rhs = y[i] if i < len(y) else ("", "")
                print(f"   {lhs[0]:20s}{lhs[1][:80]:80s} {' ' if lhs == rhs else '|'} {rhs[0]:20s}{rhs[1][:80]}")
            if notes and "-v" in sys.argv:
                print("   not compared: " + "; ".join(notes)[:400])
    print(f"{different} steps differ")
    return different


# ----------------------------------------------------------------------------- the servers

def record_vanilla(out: str, name_a: str, name_b: str, only: set | None = None) -> None:
    world = SERVER_DIR / PROBE_WORLD
    if world.exists():
        if not (world / "level.dat").exists():
            raise SystemExit(f"{world} is not a world: it is not this probe's to remove")
        shutil.rmtree(world)
    v = Vanilla(PROBE_WORLD, Path(tempfile.gettempdir()) / "block_probe_vanilla.log")

    def rule(fast: bool) -> None:
        v.cmd(f"gamerule minecraft:random_tick_speed {RANDOM_TICK_SPEED if fast else 3}")
        v.until(r"Game rule \S*random_tick_speed is now set to", timeout=20)

    try:
        v.until(r"Done \(")
        v.cmd("gamerule minecraft:spawn_mobs false")     # (kept in this probe's world, which is made anew)
        v.until(r"Game rule \S*spawn_mobs is now set to", timeout=20)
        record(PORT, out, name_a, name_b, rule, v.cmd, only)
    finally:
        v.stop()


def record_ours(exe: str, out: str, name_a: str, name_b: str, only: set | None = None) -> None:
    with socket.socket() as probe:      # a port nothing listens on: reactors bind with SO_REUSEPORT
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    tmp = Path(tempfile.mkdtemp(prefix="block-probe-"))
    log = open(tmp / "server.log", "w")
    proc = subprocess.Popen([exe, "--server-ip=127.0.0.1", f"--server-port={port}", "--online-mode=false", "--white-list=false", "--spawn-mobs=false", "--respawn-radius=0", "--view-distance=2",
                             "--simulation-distance=2", f"--random-tick-speed={RANDOM_TICK_SPEED}", "--config=/nonexistent",
                             "--level-name=", "--level-type=minecraft:flat", f"--ops-file={tmp / 'ops.json'}",
                             "--difficulty=peaceful"],          # (as server.properties of the other has it)
                            stdin=subprocess.PIPE, stdout=log, stderr=log)
    try:
        end = time.time() + 30
        while "listening on" not in (tmp / "server.log").read_text():
            if proc.poll() is not None or time.time() > end:
                raise SystemExit("our server did not start:\n" + (tmp / "server.log").read_text())
            time.sleep(0.05)
        def console(line: str) -> None:
            proc.stdin.write(line.encode() + b"\n")
            proc.stdin.flush()

        record(port, out, name_a, name_b, lambda fast: None, console, only, rest_speed=RANDOM_TICK_SPEED)
    finally:
        plat.ask_stop(proc)
        code = proc.wait(timeout=30)
        log.close()
        print((tmp / "server.log").read_text().strip())
        print(f"our server exited with {code}")
        shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    only = {word for arg in sys.argv if arg.startswith("--only=") for word in arg[len("--only="):].split(",") if word}
    argv = [arg for arg in sys.argv[1:] if arg != "-v" and not arg.startswith("--only=")]
    what, args = (argv[0], argv[1:]) if argv else ("", [])
    fixed = {"vanilla": 1, "ours": 2}.get(what)
    if fixed is not None and len(args) >= fixed:
        if only and not any(word in name for name in SECTIONS for word in only):    # (a word may be another probe's)
            print(f"--only names no section; there are: {', '.join(SECTIONS)}")
            return 2
        names = tuple(args[fixed:fixed + 2]) if len(args) >= fixed + 2 else ("ProbeG", "ProbeH")
        if what == "vanilla":
            record_vanilla(args[0], *names, only=only)
        else:
            record_ours(args[0], args[1], *names, only=only)
        return 0
    if what == "diff" and len(args) == 2:   # -v: print every step's rows, and what is not compared
        return 1 if diff(args[0], args[1]) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
