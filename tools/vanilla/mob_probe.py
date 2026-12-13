#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a mob think? A server tells an operator who asks - record it, on vanilla and on ours, and diff.

    tools/vanilla/compare.py mob_probe                  # both servers, both recordings, the diff
    tools/vanilla/compare.py mob_probe -k paths         # only that part
    mob_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=...]
    mob_probe.py diff <vanilla.json> <ours.json>
    mob_probe.py emit <vanilla.json> [paths.bin]        # the recorded paths, for tests/unit/path_test.cpp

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

What is compared, scenario by scenario: who asked, where to, whether that was reached, the nodes of the path in
order - each with its type, what it cost, how far it was walked to and its f - the open set in the heap's order,
the closed set as a set (it is a HashSet's order there), the targets.

`emit` writes the vanilla recording as vectors (the layout: tests/unit/path_test.cpp): the blocks of each plot
that are not a flat world's, the mob, where it stood, what was asked, and the answer.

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
          "disconnect"}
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
PARTS = {"paths"}


class Watcher(Actor):
    logged = LOGGED

    def __init__(self, port: int, name: str):
        super().__init__(port, name)
        self.chunks: dict = {}      # (cx, cz) -> the packet, parsed when a block of it is asked for
        self.changed: dict = {}     # (x, y, z) -> state, since the chunk was sent
        self.mobs: dict = {}        # entity id -> (type, (x, y, z))
        self.values: dict = {}      # (entity id, subscription) -> its last value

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
                self.values[(eid, sub)] = value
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

    recorded = []
    # (-k paths: the part; any other word: the scenarios of it whose names hold that word.)
    words = {word for word in only if word not in PARTS}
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
    json.dump({"plot": [ox, oz], "scenarios": recorded}, open(out_path, "w"))
    print(f"{len(recorded)} scenarios, {sum(1 for s in recorded if s.get('path'))} with a path -> {out_path}")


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
    return out


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = json.load(open(path_ref)), json.load(open(path_ours))
    left, right = _normalise(ref), _normalise(ours)
    different = 0
    print(f"################ what an operator is told (left: {path_ref}, right: {path_ours})")
    for name in left:
        x, y = left[name], right.get(name, [])
        print(f"== {name}: {'same' if x == y else 'DIFFERENT'} ({len(x)} / {len(y)} rows)")
        if x == y:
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
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
