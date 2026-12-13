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

  walk      the same plot and the same lure: a cow (a pig) that is led over a fixture, for as long as it takes it to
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
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from pace import Lockstep, console_of  # noqa: E402
from inventory_probe import Actor  # noqa: E402

LOGGED = {"add_entity", "remove_entities", "block_update", "section_blocks_update", "level_chunk_with_light", "debug/entity_value",
          "system_chat", "sound", "disconnect"}
PATHS, GOALS = mc.DEBUG_SUBSCRIPTION["kEntityPaths"], mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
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
MOBS = {
    "cow": {"lure": "kWheat", "floats": True},                    # #cow_food
    "chicken": {"lure": "kWheatSeeds", "floats": True},           # #chicken_food
    "pig": {"lure": "kCarrot", "floats": True},                   # #pig_food
    "horse": {"lure": "kGoldenCarrot", "floats": True},           # #horse_tempt_items (AbstractHorse.addBehaviourGoals)
    "iron_golem": {"prey": "husk", "floats": False},              # NearestAttackableTargetGoal: an Enemy that is no creeper
}
# Who asks for a path, by the goal that runs when it is there: the reach it asks with, and whether the mob has
# a target then (Mob.getMaxFallDistance: with one it takes falls it would not take without).
ASKERS = {
    "TemptGoal": {"reach": 1, "target": False},                 # navigation.moveTo(player, speed): createPath(entity, 1)
    "MeleeAttackGoal": {"reach": 0, "target": True},            # canUse: createPath(target, 0)
    "MoveTowardsTargetGoal": {"reach": 1, "target": True},      # moveTo(x, y, z, speed): createPath(x, y, z, 1)
}
START, GOAL = (2, 0, 8), (11, 0, 8)
PARTS = {"paths", "walk", "goals", "idle"}
WALK_TICKS = 260        # the most a walk is recorded for; it ends ten ticks after the mob has come to stand


class Watcher(Actor):
    logged = LOGGED

    def __init__(self, port: int, name: str):
        super().__init__(port, name)
        self.chunks: dict = {}      # (cx, cz) -> the packet, parsed when a block of it is asked for
        self.changed: dict = {}     # (x, y, z) -> state, since the chunk was sent
        self.mobs: dict = {}        # entity id -> (type, (x, y, z))
        self.values: dict = {}      # (entity id, subscription) -> its last value
        self.started: dict = {}     # (entity id, the goal's name) -> how often it was told to have begun running
        self.sounds: list = []      # the ids of the sounds heard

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
                r.take(16)
                self.mobs[eid] = (r.varint(), (r.f64(), r.f64(), r.f64()))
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
                self.values[(eid, sub)] = value
            elif name == "sound":
                holder = r.varint()
                self.sounds.append(holder - 1 if holder else r.str())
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
    a.c.send("debug_subscription_request", mc.debug_subscription_request("kEntityPaths", "kGoalSelectors"))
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
        lock.console(f'summon minecraft:{sc["mob"]} {sx!r} {sy} {sz!r} {{Tags:["mp"],PersistenceRequired:1b'
                     + (",OnGround:1b" if sc["attack"] and not sc["wet"] else "")
                     + (f',attributes:[{{id:"minecraft:follow_range",base:{sc["follow"]}d}}]' if sc["follow"] else "") + "}")
        lock.sync()
        a.absorb()
        kind = mc.ENTITY_TYPE["k" + "".join(part.capitalize() for part in sc["mob"].split("_"))]
        made = [eid for eid, (etype, _) in a.mobs.items() if eid not in known and etype == kind]
        out = {"name": sc["name"], "mob": "minecraft:" + sc["mob"], "floats": mob["floats"], "start": [sx, float(sy), sz], "wet": sc["wet"],
               "follow": sc["follow"],
               "goal": [gx, gy, gz], "path": None, "asker": None, "ticks": 0, "blocks": []}
        if len(made) != 1 or list(a.mobs[made[0]][1]) != out["start"]:
            print(f"{sc['name']}: the mob was not shown where it was summoned ({[a.mobs[e] for e in made]})")
            return out
        eid = made[0]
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
        asked = [name for name in running if name in ASKERS]
        if len(asked) != 1 or (sc["attack"] and asked[0] != "MeleeAttackGoal"):
            print(f"{sc['name']}: a path while {running} run - played again")
            return None
        out["asker"] = asked[0]
        out["path"] = a.values[(eid, PATHS)]
        out["blocks"] = [[x, y, z, a.block(x, y, z)]
                         for x in range(w(lo)[0], w(hi)[0] + 1) for y in range(w(lo)[1] - 1, w(hi)[1] + 1) for z in range(w(lo)[2], w(hi)[2] + 1)
                         if a.block(x, y, z) != flat(y)]
        return out

    summoned = [0]

    def asked(tag: str) -> dict | None:
        """The mob of that tag as `/data get entity` shows it to an operator."""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(f"data get entity @e[tag={tag},limit=1]"))
        lock.sync()
        for kind, data in a.log[mark:]:
            if kind == "system_chat":
                said = mc.Reader(bytes.fromhex(data)).nbt()
                if isinstance(said, dict) and said.get("translate") == "commands.data.entity.query":
                    return _state(_plain(said["with"][-1]))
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
        for _ in range(8):      # (an id is the next one, or a slot that was free: until it is even)
            known = set(a.mobs)
            summoned[0] += 1
            tag = f"mw{summoned[0]}"
            lock.console(f'summon minecraft:{sc["mob"]} {sx!r} {sy} {sz!r} {{Tags:["mp","{tag}"],PersistenceRequired:1b}}')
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
        """A mob of an even id (which of two ticks it thinks in is its id's parity): its id and its tag."""
        kind = mc.ENTITY_TYPE["k" + "".join(part.capitalize() for part in mob.split("_"))]
        for _ in range(8):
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
        raise SystemExit(f"no {mob} of an even id in eight")

    def running(eid: int) -> list:
        return sorted(name for _, runs, name in a.values.get((eid, GOALS)) or [] if runs)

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

    recorded, walked = [], []
    told_goals, idle = [], {}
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
            for _ in range(24 if sc["attack"] else 4):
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
    lock.console(f"deop {name_a}")
    lock.sync()
    lock.close()
    json.dump({"plot": [ox, oz], "scenarios": recorded, "walks": walked, "goals": told_goals, "idle": idle}, open(out_path, "w"))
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
        rows = [("asked by", sc["asker"]), ("target", f"{tuple(path['target'])} {'reached' if path['reached'] else 'not reached'}")]
        # (A walk towards a target goes to a place that is drawn: what is the same is who asked.)
        if sc["asker"] != "MoveTowardsTargetGoal":
            rows += [("node", _node(n)) for n in path["nodes"]]
            rows += [("open", _node(n)) for n in path["open"]]
            rows += [("closed", row) for row in sorted(_node(n) for n in path["closed"])]
            rows += [("targets", str(sorted(tuple(n["pos"]) for n in path["targets"])))]
        out[sc["name"]] = rows
    # What runs when: a fact a row. A place is the plot's own on either server (the bots stand on the same block).
    for name, facts in rec.get("goals", []):
        out["goals: " + name] = [(key, json.dumps(value)) for key, value in sorted(facts.items())]
    if rec.get("idle"):
        # Counts of what is drawn (ABOUT): compared as numbers, by `_same`.
        out["idle: a herd of forty for six hundred ticks"] = [(key, json.dumps(value)) for key, value in sorted(rec["idle"].items())]
    for sc in rec.get("walks", []):
        # A walk, tick by tick: the doubles as they are (repr names them), the two angles as floats.
        out[sc["name"]] = [(f"tick {i}", f"at {tuple(st['pos'])} moving {tuple(st['vel'])} turned {tuple(st['rot'])}"
                            f"{' on the ground' if st['ground'] else ''} fallen {st['fall']!r}") for i, st in enumerate(sc["states"])] \
            or [("walk", "none")]
    return out


ABOUT = {"strolls", "looks at a player", "looks about", "sounds"}     # counts of what is drawn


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
            if abs(p - q) > max(8, max(p, q) / 3):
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

    kept = rec.get("walks", [])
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
