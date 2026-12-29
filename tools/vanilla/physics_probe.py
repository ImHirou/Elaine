#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does vanilla's physics do with an entity - tick by tick, in exact doubles?

    physics_probe.py record <out.json> [--only REGEX]    # runs the vanilla server itself
    physics_probe.py emit <in.json> <out.bin>            # the recording as the unit test's vectors
    physics_probe.py list [--only REGEX]                 # the scenarios (of a lot: with their plots)
    physics_probe.py perf <out.json> [count]             # ...and how long it takes vanilla (runs the server too)
    physics_probe.py wire <out.json>                     # what a viewer is told about items that lie still

`record` starts the vanilla reference server (under the rules in AGENTS.md: from
.cache/vanilla-server/, the cached jar, Java 25), joins one bot so that the server does not
pause, freezes the game (`/tick freeze`) and builds one small fixture per scenario - a platform
in the air with whatever blocks the scenario names - then summons the scenario's entity with an
exact position and velocity and steps the game one tick at a time (`/tick step 1`). After
every step each entity's NBT is read back with `/data get entity`: `Pos`, `Motion`, `OnGround`
and `fall_distance` are printed as the shortest decimal that names the double, so what is
recorded is the state bit for bit. The fixtures are taken down again before the server stops.

`emit` turns a recording into tests/unit/data/physics_vectors.bin: per scenario the blocks, the
entities and their state after every tick, doubles as their eight bytes. The unit test
(tests/unit/physics_test.cpp) builds the same blocks at the same coordinates, runs this
server's physics and compares bits.

The scenarios are in lots, each a recording of its own (`--only '^hurt_'`, then `emit` into its
file): the plain ones (physics_vectors.bin), falling blocks, what is in a fluid or on fire, what has
no life in a block of fire (`--only '^block_fire_'` into physics_fire.bin), what
has attributes of its own, experience orbs (`--only '^orb_'` into physics_orbs.bin: the bot stands
where a recording's orbs are drawn to it, and one it takes is cut off the recording a little before
that), boats with nobody in them (`--only '^boat_'` into physics_boats.bin), carts
on their rails (`--only '^cart_'` into physics_carts.bin), and - physics_hurt.bin - what a tick takes of something that has
health: there every state has `Health`, `Air`, `HurtTime` and `DeathTime` too, the mobs are
summoned so that nothing but the world hurts them, and one that dies is gone from the recording
in that tick (no selector finds the dying). Where the world is peaceful the probe puts the
difficulty up for the length of a recording.

What the recording does not see: an entity's id (the bot is shown it, or it is counted from a
neighbour's - `/summon` hands ids out in order), and what happens inside a tick. Nothing here is
random: scenarios that would draw from an entity's RandomSource (an item pushed out of a block
it is stuck in) are not recorded.

`perf` is the other half of a comparison: what `count` items, armor stands or primed TNT - lying
still, or falling through open air - add to a vanilla tick. It summons them far from the bot in
force-loaded chunks, runs the game flat out (`/tick sprint`) and takes the time of a tick without
them off the time with them; `/debug` then says which part of the tick it was. Ours for the same
cases: `build/release/bench physics`, and `tests/integration/run.py -k ten_thousand --slow` on
a running server. Do not run anything else on the machine meanwhile.

Coordinates matter - floating point rounds by magnitude - so the fixtures stand at fixed
places: around (-993, 1008), where no other probe builds, and a few at the world's origin, where
an entity's box lies inside the unit cube (Shapes.create then makes it a CubeVoxelShape).
"""
from __future__ import annotations

import json
import queue
import re
import socket
import struct
import subprocess
import sys
import threading
import time
from dataclasses import dataclass, field
from decimal import Decimal
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import host  # noqa: E402
import mcproto as mc  # noqa: E402
from entity_probe import Bot  # noqa: E402
from mcproto import varint  # noqa: E402

VERSION = mc.META["version"]
SERVER_DIR = ROOT / ".cache" / "vanilla-server"
JAVA = host.java("/usr/lib/jvm/java-25-openjdk/bin/java")
PORT = 25577

# The bot stands on the ground in the middle; plots are 7 x 7 platforms on an 8-block grid
# around it, stacked every 14 blocks, all within its 2-chunk simulation distance.
BOT_AT = (-992.5, -60.0, 1008.5)
PLOT_X0, PLOT_Z0, PLOT_Y0, PLOT_DY, PLOT_LEVELS = -993, 1008, -46, 14, 25


def fixed(v: float) -> str:
    """A double as a decimal without an exponent that parses back to the same double."""
    s = repr(float(v))
    if "e" in s or "E" in s or s in ("inf", "-inf", "nan"):
        s = format(Decimal(float(v)), "f")
        if "." not in s:
            s += ".0"
    return s


@dataclass
class Sc:
    name: str
    kind: str                       # item | tnt | armor_stand | pig | falling_block | experience_orb | any other type
    pos: tuple                      # relative to the plot's origin: the block above the middle of its floor
    motion: tuple = (0.0, 0.0, 0.0)
    blocks: tuple = ()              # (dx, dy, dz, "minecraft:ice[...]"), relative likewise
    floor: str | None = "minecraft:stone"
    ticks: int = 60
    nbt: str = ""                   # more entity NBT: attributes...
    at: tuple | None = None         # an absolute plot origin instead of a place in the grid
    step_height: float | None = None   # armor stands: the step_height attribute (their own is 0)
    extra: tuple = ()               # more entities of the same kind in the plot: (pos, motion)
    events: tuple = ()              # (tick, dx, dy, dz, block): set after that tick was recorded, before the next
    on_ground: bool = False         # summoned with OnGround:1b (what it is known to stand on is another matter: see emit)
    item: str = "minecraft:stone"   # an item's stack
    fireproof: bool = False         # ...which lava and fire do nothing to (ItemEntity.fireImmune)
    attributes: tuple = ()          # what lives: (name, base) of attributes it is summoned with ("gravity", 0.02)
    effects: tuple = ()             # ...and (name, amplifier, ticks) of the effects - one of an effect that is there
                                    # already lies under it (hidden_effect): the stronger and shorter first


def column(x, z, y0, y1, block):
    return tuple((x, y, z, block) for y in range(y0, y1 + 1))


def scenarios() -> list[Sc]:
    S: list[Sc] = []
    stone, ice = "minecraft:stone", "minecraft:ice"

    # ------------------------------------------------------------------ items
    S.append(Sc("item_drop", "item", (0.5, 3.0, 0.5), ticks=70))
    S.append(Sc("item_drop_offcentre", "item", (0.3, 2.7, 0.81), ticks=50))
    S.append(Sc("item_throw", "item", (-2.2, 0.5, 0.3), (0.25, 0.2, 0.1), ticks=110))
    S.append(Sc("item_throw_negative", "item", (2.1, 0.75, 0.6), (-0.21, 0.33, -0.17), ticks=110))
    S.append(Sc("item_throw_steep", "item", (0.5, 0.1, 0.5), (0.02, 0.9, -0.03), ticks=90))
    S.append(Sc("item_slide_ice", "item", (-2.5, 0.0, 0.5), (0.1, 0.0, 0.03), floor=ice, ticks=160))
    S.append(Sc("item_slide_packed_ice", "item", (-2.5, 0.3, 0.5), (0.08, 0.0, -0.02), floor="minecraft:packed_ice", ticks=160))
    S.append(Sc("item_slide_blue_ice", "item", (-2.5, 0.3, -0.5), (0.05, 0.0, 0.01), floor="minecraft:blue_ice", ticks=200))
    S.append(Sc("item_slime_drop", "item", (0.5, 4.0, 0.5), floor="minecraft:slime_block", ticks=160))
    S.append(Sc("item_slime_throw", "item", (-1.5, 2.0, 0.5), (0.06, 0.0, 0.02), floor="minecraft:slime_block", ticks=160))
    S.append(Sc("item_slime_rest", "item", (0.5, 0.0, 0.5), floor="minecraft:slime_block", ticks=60))
    S.append(Sc("item_soul_sand", "item", (-1.5, 1.5, 0.5), (0.12, 0.0, 0.04), floor="minecraft:soul_sand", ticks=90))
    S.append(Sc("item_mud", "item", (-1.5, 1.5, 0.5), (0.12, 0.1, -0.04), floor="minecraft:mud", ticks=90))
    S.append(Sc("item_honey_top", "item", (-1.5, 1.5, 0.5), (0.12, 0.0, 0.04), floor="minecraft:honey_block", ticks=90))
    S.append(Sc("item_honey_side", "item", (1.09, 3.5, 0.5), blocks=column(0, 0, 0, 2, "minecraft:honey_block"), ticks=70))
    S.append(Sc("item_honey_side_moving", "item", (1.3, 3.5, 0.5), (-0.03, 0.0, 0.01),
                blocks=column(0, 0, 0, 2, "minecraft:honey_block"), ticks=70))
    S.append(Sc("item_wall_x", "item", (0.5, 0.2, 0.5), (0.4, 0.3, 0.0), blocks=column(2, 0, 0, 1, stone), ticks=60))
    S.append(Sc("item_wall_diagonal", "item", (0.5, 0.2, 0.5), (0.3, 0.3, 0.2),
                blocks=column(2, 0, 0, 1, stone) + column(2, 1, 0, 1, stone) + column(2, 2, 0, 1, stone), ticks=80))
    S.append(Sc("item_wall_z_negative", "item", (0.5, 0.4, 0.5), (0.05, 0.25, -0.35),
                blocks=column(0, -2, 0, 1, stone) + column(1, -2, 0, 1, stone), ticks=80))
    S.append(Sc("item_corner", "item", (0.5, 0.2, 0.5), (0.3, 0.3, 0.3),
                blocks=column(2, 0, 0, 1, stone) + column(2, 1, 0, 1, stone) + column(2, 2, 0, 1, stone) +
                column(0, 2, 0, 1, stone) + column(1, 2, 0, 1, stone), ticks=80))
    S.append(Sc("item_ceiling", "item", (0.5, 0.3, 0.5), (0.01, 0.6, 0.0), blocks=((0, 2, 0, stone),), ticks=60))
    S.append(Sc("item_edge_slide", "item", (0.3, 1.0, 0.5), (0.45, 0.0, 0.0), blocks=((0, 0, 0, stone),), ticks=90))
    S.append(Sc("item_edge_rest", "item", (0.95, 1.5, 0.95), blocks=((0, 0, 0, stone),), ticks=50))
    S.append(Sc("item_edge_overhang", "item", (1.12, 1.5, 0.5), blocks=((0, 0, 0, stone),), ticks=50))
    S.append(Sc("item_cobweb", "item", (0.5, 4.0, 0.5), (0.05, 0.0, 0.02),
                blocks=((0, 1, 0, "minecraft:cobweb"), (0, 2, 0, "minecraft:cobweb")), ticks=160))
    S.append(Sc("item_cobweb_floor", "item", (0.5, 1.5, 0.5), blocks=((0, 0, 0, "minecraft:cobweb"),), ticks=120))
    S.append(Sc("item_chest_top", "item", (0.5, 2.0, 0.5), (0.02, 0.0, 0.01), blocks=((0, 0, 0, "minecraft:chest[facing=north]"),), ticks=80))
    S.append(Sc("item_chest_edge", "item", (0.95, 2.0, 0.5), blocks=((0, 0, 0, "minecraft:chest[facing=north]"),), ticks=60))
    S.append(Sc("item_chest_side", "item", (-1.2, 0.3, 0.5), (0.2, 0.1, 0.0), blocks=((0, 0, 0, "minecraft:chest[facing=north]"),), ticks=70))
    # Which block an entity stands on when two or four are equally near.
    S.append(Sc("item_seam_x_ice_stone", "item", (0.0, 0.0, -1.5), (0.0, 0.0, 0.12), floor=None, ticks=110,
                blocks=tuple((x, -1, z, ice if x < 0 else stone) for x in range(-2, 2) for z in range(-3, 4))))
    S.append(Sc("item_seam_x_stone_ice", "item", (0.0, 0.0, -1.5), (0.0, 0.0, 0.12), floor=None, ticks=110,
                blocks=tuple((x, -1, z, stone if x < 0 else ice) for x in range(-2, 2) for z in range(-3, 4))))
    S.append(Sc("item_seam_z_ice_stone", "item", (-1.5, 0.0, 0.0), (0.12, 0.0, 0.0), floor=None, ticks=110,
                blocks=tuple((x, -1, z, ice if z < 0 else stone) for z in range(-2, 2) for x in range(-3, 4))))
    S.append(Sc("item_seam_z_stone_ice", "item", (-1.5, 0.0, 0.0), (0.12, 0.0, 0.0), floor=None, ticks=110,
                blocks=tuple((x, -1, z, stone if z < 0 else ice) for z in range(-2, 2) for x in range(-3, 4))))
    four = {(-1, -1): ice, (0, -1): "minecraft:blue_ice", (-1, 0): stone, (0, 0): "minecraft:packed_ice"}
    for n, (vx, vz) in enumerate(((0.002, 0.0), (0.0, 0.002))):
        S.append(Sc(f"item_corner_tie_{n}", "item", (0.0, 0.0, 0.0), (vx, 0.0, vz), floor=None, ticks=40,
                    blocks=tuple((x, -1, z, b) for (x, z), b in four.items())))
    # Small velocities: 1e-7 is where a collision drops a movement, 3.16e-4 where an entity
    # stops being moved, 1e-5 what counts as a collision, 3.16e-3 when an item moves every tick.
    for n, v in enumerate((5e-8, 2e-7, 2e-4, 5e-4, 2e-3, 5e-3, 2e-2)):
        S.append(Sc(f"item_small_v_ground_{n}", "item", (0.5, 0.0, 0.5), (v, 0.0, v / 3), ticks=40))
    S.append(Sc("item_small_v_air", "item", (0.5, 6.0, 0.5), (5e-8, 0.0, -3e-8), ticks=60))
    S.append(Sc("item_small_v_wall", "item", (1.87, 0.0, 0.5), (4e-6, 0.0, 0.0), blocks=column(2, 0, 0, 1, stone), ticks=40))
    S.append(Sc("item_touching_wall", "item", (1.875, 0.0, 0.5), (0.05, 0.0, 0.02), blocks=column(2, 0, 0, 1, stone), ticks=40))
    S.append(Sc("item_up_only", "item", (0.5, 0.0, 0.5), (0.0, 0.4, 0.0), ticks=50))
    S.append(Sc("item_void", "item", (0.5, 0.0, 0.5), at=(PLOT_X0 + 24, -70, PLOT_Z0), floor=None, ticks=70))
    S.append(Sc("item_origin", "item", (0.5, 3.0, 0.5), at=(0, 0, 0), ticks=60))
    S.append(Sc("item_origin_soul_sand", "item", (0.5, 2.0, 0.5), (0.01, 0.0, 0.0), at=(8, 1, 0), floor="minecraft:soul_sand", ticks=60))
    # Shapes of more than one box, or taller than their block: nothing here can place them
    # yet, the collision code has to know them all the same.
    shapes = {
        "slab_bottom": "minecraft:stone_slab[type=bottom]", "slab_top": "minecraft:stone_slab[type=top]",
        "stairs_east": "minecraft:oak_stairs[facing=east,half=bottom]", "stairs_north_top": "minecraft:oak_stairs[facing=north,half=top]",
        "fence": "minecraft:oak_fence", "wall": "minecraft:cobblestone_wall", "bars": "minecraft:iron_bars",
        "carpet": "minecraft:white_carpet", "snow3": "minecraft:snow[layers=3]", "snow8": "minecraft:snow[layers=8]",
        "cauldron": "minecraft:cauldron", "lantern": "minecraft:lantern",
        "anvil": "minecraft:anvil[facing=north]", "farmland": "minecraft:farmland", "trapdoor": "minecraft:oak_trapdoor[half=bottom,open=false]",
        "enchanting_table": "minecraft:enchanting_table", "daylight_detector": "minecraft:daylight_detector",
        "cake": "minecraft:cake", "end_rod": "minecraft:end_rod[facing=up]", "stonecutter": "minecraft:stonecutter[facing=north]",
        "campfire": "minecraft:campfire[lit=false]", "composter": "minecraft:composter", "lectern": "minecraft:lectern[facing=north]",
        "brewing_stand": "minecraft:brewing_stand", "dirt_path": "minecraft:dirt_path", "bell": "minecraft:bell[attachment=floor,facing=north]",
        "grindstone": "minecraft:grindstone[face=floor,facing=north]", "candle": "minecraft:candle[candles=3]",
        "sea_pickle": "minecraft:sea_pickle[pickles=4,waterlogged=false]", "chain": "minecraft:iron_chain[axis=y]",
        "flower_pot": "minecraft:flower_pot", "skull": "minecraft:skeleton_skull[rotation=0]", "conduit": "minecraft:conduit[waterlogged=false]",
        "dragon_egg": "minecraft:dragon_egg", "lightning_rod": "minecraft:lightning_rod[facing=up]",
    }
    for name, block in shapes.items():
        S.append(Sc(f"item_on_{name}", "item", (0.3, 2.5, 0.6), (0.03, 0.0, -0.02), blocks=((0, 0, 0, block),), ticks=70))
        S.append(Sc(f"item_into_{name}", "item", (-1.4, 0.35, 0.45), (0.22, 0.12, 0.01), blocks=((0, 0, 0, block),), ticks=70))
    S.append(Sc("item_over_fence", "item", (-1.4, 1.1, 0.5), (0.2, 0.05, 0.0), blocks=((0, 0, 0, "minecraft:oak_fence"),), ticks=60))
    S.append(Sc("item_over_wall", "item", (-1.4, 1.3, 0.5), (0.2, 0.0, 0.0), blocks=((0, 0, 0, "minecraft:cobblestone_wall"),), ticks=60))
    S.append(Sc("item_fence_row", "item", (-1.4, 1.2, 0.2), (0.2, 0.0, 0.03),
                blocks=((0, 0, -1, "minecraft:oak_fence[south=true]"), (0, 0, 0, "minecraft:oak_fence[north=true,south=true]"),
                        (0, 0, 1, "minecraft:oak_fence[north=true]")), ticks=60))

    # Friction follows the block underneath; a fast fall looks ahead for what breaks it.
    S.append(Sc("item_ice_to_stone", "item", (-2.5, 0.0, 0.5), (0.2, 0.0, 0.0), floor=None, ticks=110,
                blocks=tuple((x, -1, z, ice if x < 0 else stone) for x in range(-3, 4) for z in range(-1, 2))))
    S.append(Sc("item_fast_fall", "item", (0.5, 9.0, 0.5), (0.0, -1.3, 0.0), ticks=40))
    S.append(Sc("item_fast_cobweb", "item", (0.5, 9.0, 0.5), (0.0, -1.3, 0.0), blocks=((0, 3, 0, "minecraft:cobweb"),), ticks=120))
    S.append(Sc("item_fast_wall", "item", (-2.5, 0.5, -2.0), (1.5, 0.2, 0.9), ticks=60,
                blocks=column(2, -1, 0, 2, stone) + column(2, 0, 0, 2, stone) + column(2, 1, 0, 2, stone) + column(2, 2, 0, 2, stone)))
    S.append(Sc("item_far_corner", "item", (-2.2, 0.5, 0.3), (0.25, 0.2, 0.1), at=(1000, 20, -1000), ticks=80))
    S.append(Sc("item_slab_floor", "item", (-1.2, 1.0, 0.3), (0.1, 0.0, 0.05), floor="minecraft:stone_slab[type=bottom]", ticks=70))
    # The world changes under an entity at rest.
    under = tuple((x, -5, z, stone) for x in range(-1, 2) for z in range(-1, 2))
    S.append(Sc("item_floor_removed", "item", (0.5, 0.0, 0.5), blocks=under, ticks=80, events=((30, 0, -1, 0, "minecraft:air"),)))
    S.append(Sc("item_floor_removed_moving", "item", (0.3, 0.0, 0.5), (0.004, 0.0, 0.0), blocks=under, ticks=80,
                events=((27, 0, -1, 0, "minecraft:air"),)))
    S.append(Sc("item_floor_to_soul_sand", "item", (0.5, 0.0, 0.5), ticks=70, events=((30, 0, -1, 0, "minecraft:soul_sand"),)))
    S.append(Sc("item_floor_to_slab", "item", (0.5, 0.0, 0.5), ticks=70, events=((33, 0, -1, 0, "minecraft:stone_slab[type=bottom]"),)))
    S.append(Sc("item_floor_to_ice", "item", (0.2, 0.0, 0.5), (0.03, 0.0, 0.0), ticks=90, events=((6, 0, -1, 0, ice),)))
    S.append(Sc("item_floor_to_slime", "item", (0.5, 0.0, 0.5), ticks=90, events=((31, 0, -1, 0, "minecraft:slime_block"),)))
    S.append(Sc("item_cobweb_placed", "item", (0.5, 0.0, 0.5), ticks=70, events=((30, 0, 0, 0, "minecraft:cobweb"),)))
    S.append(Sc("item_wall_placed", "item", (0.875, 0.0, 0.5), ticks=60, events=((30, 1, 0, 0, stone),)))
    S.append(Sc("item_floor_back", "item", (0.5, 0.0, 0.5), blocks=under, ticks=80,
                events=((30, 0, -1, 0, "minecraft:air"), (33, 0, -2, 0, stone))))

    # ------------------------------------------------------------------ primed TNT (a fuse that outlasts the recording)
    tnt = "fuse:1200s"
    S.append(Sc("tnt_drop", "tnt", (0.5, 3.0, 0.5), nbt=tnt, ticks=70))
    S.append(Sc("tnt_hop", "tnt", (0.5, 0.0, 0.5), (0.013, 0.2, -0.015), nbt=tnt, ticks=60))
    S.append(Sc("tnt_throw", "tnt", (-2.0, 0.5, 0.5), (0.3, 0.3, 0.07), nbt=tnt, ticks=80))
    S.append(Sc("tnt_ice", "tnt", (-2.0, 0.5, 0.5), (0.2, 0.0, 0.03), floor=ice, nbt=tnt, ticks=100))
    S.append(Sc("tnt_slime", "tnt", (0.5, 4.0, 0.5), (0.02, 0.0, 0.0), floor="minecraft:slime_block", nbt=tnt, ticks=140))
    S.append(Sc("tnt_soul_sand", "tnt", (-1.5, 1.0, 0.5), (0.15, 0.0, 0.0), floor="minecraft:soul_sand", nbt=tnt, ticks=70))
    S.append(Sc("tnt_wall", "tnt", (0.5, 0.2, 0.5), (0.4, 0.3, 0.05), blocks=column(2, 0, 0, 2, stone), nbt=tnt, ticks=70))
    S.append(Sc("tnt_honey_side", "tnt", (1.45, 3.5, 0.5), blocks=column(0, 0, 0, 2, "minecraft:honey_block"), nbt=tnt, ticks=80))
    S.append(Sc("tnt_honey_top", "tnt", (0.5, 2.5, 0.5), (0.1, 0.0, 0.0), floor="minecraft:honey_block", nbt=tnt, ticks=70))
    S.append(Sc("tnt_cobweb", "tnt", (0.5, 4.0, 0.5), (0.05, 0.0, 0.0),
                blocks=((0, 1, 0, "minecraft:cobweb"), (0, 2, 0, "minecraft:cobweb")), nbt=tnt, ticks=160))
    S.append(Sc("tnt_ceiling", "tnt", (0.5, 0.0, 0.5), (0.0, 0.7, 0.0), blocks=((0, 3, 0, stone),), nbt=tnt, ticks=60))
    S.append(Sc("tnt_on_fence", "tnt", (0.4, 3.0, 0.55), blocks=((0, 0, 0, "minecraft:oak_fence"),), nbt=tnt, ticks=70))
    S.append(Sc("tnt_into_slab", "tnt", (-0.8, 0.0, 0.5), (0.45, 0.0, 0.0), blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),), nbt=tnt, ticks=60))
    S.append(Sc("tnt_edge", "tnt", (0.3, 1.0, 0.5), (0.5, 0.0, 0.0), blocks=((0, 0, 0, stone),), nbt=tnt, ticks=70))

    S.append(Sc("tnt_floor_removed", "tnt", (0.5, 0.0, 0.5), nbt=tnt, ticks=70,
                blocks=tuple((x, -5, z, stone) for x in range(-1, 2) for z in range(-1, 2)), events=((25, 0, -1, 0, "minecraft:air"),)))
    S.append(Sc("tnt_fast_wall", "tnt", (-2.4, 0.5, 0.5), (2.0, 0.5, 0.0), blocks=column(2, 0, 0, 3, stone), nbt=tnt, ticks=50))

    # ------------------------------------------------------------------ living: armor stands (LivingEntity.travel, no brain)
    S.append(Sc("stand_drop", "armor_stand", (0.5, 5.0, 0.5), ticks=60))
    S.append(Sc("stand_rest", "armor_stand", (0.5, 0.0, 0.5), ticks=20))
    S.append(Sc("stand_push", "armor_stand", (-2.0, 0.0, 0.5), (0.4, 0.0, 0.1), ticks=60))
    S.append(Sc("stand_push_air", "armor_stand", (-2.0, 2.0, 0.5), (0.3, 0.2, -0.1), ticks=60))
    S.append(Sc("stand_ice", "armor_stand", (-2.5, 0.0, 0.5), (0.25, 0.0, 0.05), floor=ice, ticks=120))
    S.append(Sc("stand_blue_ice", "armor_stand", (-2.5, 0.0, 0.5), (0.15, 0.0, 0.0), floor="minecraft:blue_ice", ticks=160))
    S.append(Sc("stand_slime", "armor_stand", (0.5, 5.0, 0.5), (0.03, 0.0, 0.0), floor="minecraft:slime_block", ticks=160))
    S.append(Sc("stand_soul_sand", "armor_stand", (-2.0, 0.5, 0.5), (0.3, 0.0, 0.0), floor="minecraft:soul_sand", ticks=60))
    S.append(Sc("stand_honey", "armor_stand", (-2.0, 0.5, 0.5), (0.3, 0.0, 0.0), floor="minecraft:honey_block", ticks=60))
    S.append(Sc("stand_honey_side", "armor_stand", (1.2, 4.5, 0.5), blocks=column(0, 0, 0, 3, "minecraft:honey_block"), ticks=90))
    S.append(Sc("stand_wall", "armor_stand", (1.4, 0.0, 0.5), (0.5, 0.0, 0.1), blocks=column(2, 0, 0, 2, stone), ticks=40))
    S.append(Sc("stand_cobweb", "armor_stand", (0.5, 4.5, 0.5), blocks=((0, 1, 0, "minecraft:cobweb"),), ticks=160))
    S.append(Sc("stand_ceiling", "armor_stand", (0.5, 0.0, 0.5), (0.0, 0.5, 0.0), blocks=((0, 3, 0, stone),), ticks=40))
    S.append(Sc("stand_edge", "armor_stand", (0.3, 1.0, 0.5), (0.6, 0.0, 0.0), blocks=((0, 0, 0, stone),), ticks=60))
    S.append(Sc("stand_low_ceiling", "armor_stand", (-0.5, 0.0, 0.5), (0.4, 0.0, 0.0), blocks=((0, 1, 0, stone),), ticks=40))
    S.append(Sc("stand_drop_high", "armor_stand", (0.5, 12.0, 0.5), (0.01, 0.0, 0.0), ticks=70))
    S.append(Sc("stand_slab_floor", "armor_stand", (-1.0, 1.0, 0.5), (0.3, 0.0, 0.0), floor="minecraft:stone_slab[type=bottom]", ticks=50))
    S.append(Sc("stand_wall_diagonal", "armor_stand", (1.3, 0.0, -1.5), (0.4, 0.0, 0.5),
                blocks=column(2, -2, 0, 2, stone) + column(2, -1, 0, 2, stone) + column(2, 0, 0, 2, stone) + column(2, 1, 0, 2, stone), ticks=50))
    S.append(Sc("stand_seam_ice_stone", "armor_stand", (0.0, 0.0, -2.0), (0.0, 0.0, 0.5), floor=None, ticks=80,
                blocks=tuple((x, -1, z, ice if x < 0 else stone) for x in range(-2, 2) for z in range(-3, 4))))
    S.append(Sc("stand_seam_stone_ice", "armor_stand", (0.0, 0.0, -2.0), (0.0, 0.0, 0.5), floor=None, ticks=80,
                blocks=tuple((x, -1, z, stone if x < 0 else ice) for x in range(-2, 2) for z in range(-3, 4))))
    S.append(Sc("stand_ice_step", "armor_stand", (-2.0, 0.0, 0.5), (0.3, 0.0, 0.0), floor=ice, step_height=0.6, ticks=80,
                blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),)))
    S.append(Sc("stand_floor_removed", "armor_stand", (0.5, 0.0, 0.5), ticks=60,
                blocks=tuple((x, -5, z, stone) for x in range(-1, 2) for z in range(-1, 2)), events=((20, 0, -1, 0, "minecraft:air"),)))
    S.append(Sc("stand_small_v", "armor_stand", (0.5, 0.0, 0.5), (0.0029, 0.0, 0.0031), ticks=20))
    S.append(Sc("stand_fast_wall", "armor_stand", (-2.5, 0.0, 0.5), (3.0, 0.0, 0.2), blocks=column(2, 0, 0, 2, stone), ticks=40))
    # Stepping up: an armor stand's own step height is 0; given one it climbs like a mob. Only
    # what is on the ground steps, so these start there (OnGround:1b) or get there on the way.
    for name, block in (("slab", "minecraft:stone_slab[type=bottom]"), ("block", stone), ("stairs", "minecraft:oak_stairs[facing=east,half=bottom]"),
                        ("stairs_west", "minecraft:oak_stairs[facing=west,half=bottom]"),
                        ("carpet", "minecraft:white_carpet"), ("soul_sand", "minecraft:soul_sand"), ("snow5", "minecraft:snow[layers=5]"),
                        ("farmland", "minecraft:farmland"), ("fence", "minecraft:oak_fence"), ("trapdoor", "minecraft:oak_trapdoor[half=bottom,open=false]"),
                        ("cake", "minecraft:cake"), ("stonecutter", "minecraft:stonecutter[facing=north]"), ("snow8", "minecraft:snow[layers=8]"),
                        ("chest", "minecraft:chest[facing=north]"), ("honey", "minecraft:honey_block"), ("daylight", "minecraft:daylight_detector"),
                        ("enchanting", "minecraft:enchanting_table"), ("lantern", "minecraft:lantern"), ("cauldron", "minecraft:cauldron")):
        S.append(Sc(f"stand_step_{name}", "armor_stand", (-0.5, 0.0, 0.5), (0.4, 0.0, 0.02), blocks=((0, 0, 0, block),),
                    step_height=0.6, on_ground=True, ticks=40))
        S.append(Sc(f"stand_walk_{name}", "armor_stand", (-1.15, 0.0, 0.45), (0.4, 0.0, 0.01), blocks=((0, 0, 0, block),),
                    step_height=0.6, ticks=40))
        S.append(Sc(f"stand_nostep_{name}", "armor_stand", (-0.5, 0.0, 0.5), (0.4, 0.0, 0.02), blocks=((0, 0, 0, block),),
                    on_ground=True, ticks=30))
    S.append(Sc("stand_step_two_slabs", "armor_stand", (-1.6, 0.0, 0.5), (0.9, 0.0, 0.0), step_height=0.6, on_ground=True, ticks=50,
                blocks=((-1, 0, 0, "minecraft:stone_slab[type=bottom]"), (0, 0, 0, stone))))
    S.append(Sc("stand_step_high", "armor_stand", (-0.5, 0.0, 0.5), (0.4, 0.0, 0.0), blocks=((0, 0, 0, stone),), step_height=1.0,
                on_ground=True, ticks=40))
    S.append(Sc("stand_step_higher", "armor_stand", (-0.5, 0.0, 0.5), (0.4, 0.0, 0.0), blocks=column(0, 0, 0, 1, stone), step_height=1.5,
                on_ground=True, ticks=40))
    S.append(Sc("stand_step_airborne", "armor_stand", (-0.5, 0.3, 0.5), (0.4, 0.0, 0.0), step_height=0.6, ticks=40,
                blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),)))
    S.append(Sc("stand_step_falling", "armor_stand", (-0.4, 1.0, 0.5), (0.3, 0.0, 0.0), step_height=0.6, ticks=40,
                blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),)))
    S.append(Sc("stand_step_landing", "armor_stand", (-0.6, 0.05, 0.5), (0.4, -0.2, 0.0), step_height=0.6, ticks=40,
                blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),)))
    S.append(Sc("stand_step_diagonal", "armor_stand", (-0.5, 0.0, -0.5), (0.4, 0.0, 0.4), step_height=0.6, on_ground=True, ticks=40,
                blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"), (0, 0, 1, stone), (1, 0, 0, stone))))
    S.append(Sc("stand_step_corner", "armor_stand", (-0.5, 0.0, -0.5), (0.4, 0.0, 0.3), step_height=0.6, on_ground=True, ticks=40,
                blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),)))
    S.append(Sc("stand_step_under_ceiling", "armor_stand", (-0.5, 0.0, 0.5), (0.4, 0.0, 0.0), step_height=0.6, on_ground=True, ticks=40,
                blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"), (0, 2, 0, stone), (-1, 2, 0, stone))))
    S.append(Sc("stand_step_headroom", "armor_stand", (-0.5, 0.0, 0.5), (0.4, 0.0, 0.0), step_height=0.6, on_ground=True, ticks=40,
                blocks=((0, 0, 0, "minecraft:white_carpet"), (0, 2, 0, "minecraft:stone_slab[type=top]"),
                        (-1, 2, 0, "minecraft:stone_slab[type=top]"))))
    S.append(Sc("stand_step_slime", "armor_stand", (-0.9, 2.0, 0.5), (0.12, 0.0, 0.0), step_height=0.6, floor="minecraft:slime_block", ticks=100,
                blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),)))
    S.append(Sc("stand_step_staircase", "armor_stand", (-2.6, 0.0, 0.5), (1.3, 0.0, 0.0), step_height=0.6, on_ground=True, ticks=60,
                blocks=((-2, 0, 0, "minecraft:stone_slab[type=bottom]"), (-1, 0, 0, stone), (0, 0, 0, stone),
                        (0, 1, 0, "minecraft:stone_slab[type=bottom]"), (1, 0, 0, stone), (1, 1, 0, stone))))

    # ------------------------------------------------------------------ living: mobs that cannot walk (movement_speed 0)
    still = 'attributes:[{id:"minecraft:movement_speed",base:0.0d}],PersistenceRequired:1b'
    S.append(Sc("pig_drop", "pig", (0.5, 4.0, 0.5), nbt=still, ticks=40))
    S.append(Sc("pig_slab", "pig", (-0.8, 0.0, 0.5), (0.4, 0.0, 0.0), blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),), nbt=still,
                on_ground=True, ticks=30))
    S.append(Sc("pig_walk_slab", "pig", (-1.35, 0.0, 0.5), (0.4, 0.0, 0.0), blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),), nbt=still, ticks=30))
    S.append(Sc("pig_wall", "pig", (1.2, 0.0, 0.5), (0.4, 0.0, 0.1), blocks=column(2, 0, 0, 1, stone), nbt=still, ticks=30))
    S.append(Sc("pig_pair", "pig", (0.2, 0.0, 0.5), nbt=still, ticks=30, extra=(((0.7, 0.0, 0.6), (0.0, 0.0, 0.0)),)))
    S.append(Sc("pig_pair_again", "pig", (0.2, 0.0, 0.5), nbt=still, ticks=30, extra=(((0.7, 0.0, 0.6), (0.0, 0.0, 0.0)),)))
    S.append(Sc("pig_trio", "pig", (0.0, 0.0, 0.0), nbt=still, ticks=30,
                extra=(((0.5, 0.0, 0.1), (0.0, 0.0, 0.0)), ((0.2, 0.0, 0.6), (0.0, 0.0, 0.0)))))
    S.append(Sc("pig_same_spot", "pig", (0.5, 0.0, 0.5), nbt=still, ticks=20, extra=(((0.5, 0.0, 0.5), (0.0, 0.0, 0.0)),)))
    S.append(Sc("pig_stand", "pig", (0.5, 0.0, 0.5), nbt=still, ticks=20,
                extra=(((0.8, 0.0, 0.5), (0.0, 0.0, 0.0)),)))

    # ------------------------------------------------------------------ an obstacle course, and things thrown about in it
    import random
    rng = random.Random(26_3)
    # ------------------------------------------------------------------ falling blocks
    # A FallingBlockEntity is gone the tick it touches the ground - a block again, or broken on what
    # does not give way: what is recorded is its fall, and the tick it ends in.
    fb = "falling_block"
    S.append(Sc("falling_drop", fb, (0.5, 3.0, 0.5), ticks=40))
    S.append(Sc("falling_drop_from_rest_height", fb, (0.5, 1.0, 0.5), ticks=20))
    S.append(Sc("falling_offcentre", fb, (0.31, 4.7, 0.83), ticks=40))
    S.append(Sc("falling_thrown", fb, (-2.0, 1.5, 0.3), (0.21, 0.35, 0.08), ticks=60))
    S.append(Sc("falling_thrown_negative", fb, (2.1, 2.25, 0.6), (-0.17, 0.2, -0.13), ticks=60))
    S.append(Sc("falling_fast", fb, (0.5, 9.0, 0.5), (0.0, -1.3, 0.0), ticks=30))
    S.append(Sc("falling_wall", fb, (-1.5, 2.0, 0.5), (0.4, 0.3, 0.0), blocks=column(2, 0, 0, 3, stone), ticks=60))
    S.append(Sc("falling_ceiling", fb, (0.5, 0.5, 0.5), (0.01, 0.7, 0.0), blocks=((0, 3, 0, stone),), ticks=60))
    S.append(Sc("falling_cobweb", fb, (0.5, 4.0, 0.5), (0.03, 0.0, 0.01), blocks=((0, 2, 0, "minecraft:cobweb"),), ticks=160))
    S.append(Sc("falling_slime", fb, (0.5, 4.0, 0.5), floor="minecraft:slime_block", ticks=50))
    S.append(Sc("falling_honey_side", fb, (1.48, 3.5, 0.5), blocks=column(0, 0, 0, 2, "minecraft:honey_block"), ticks=70))
    S.append(Sc("falling_onto_slab", fb, (0.5, 3.0, 0.5), blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),), ticks=40))
    S.append(Sc("falling_onto_fence", fb, (0.5, 4.0, 0.5), blocks=((0, 0, 0, "minecraft:oak_fence"),), ticks=40))
    S.append(Sc("falling_past_edge", fb, (1.3, 3.0, 0.5), blocks=((0, 0, 0, stone), (0, 1, 0, stone)), ticks=50))
    S.append(Sc("falling_ice_slide", fb, (-2.0, 0.6, 0.5), (0.3, 0.0, 0.05), floor=ice, ticks=40))
    S.append(Sc("falling_origin", fb, (0.5, 3.0, 0.5), at=(0, 0, 8), ticks=40))

    # ------------------------------------------------------------------ in water and lava
    # A fixture here is the fluid as it stands once it has run out - sources in walls, or every
    # level written out - because the game ticks while it is recorded: a fluid that still flowed
    # would be another world every tick, and the unit test builds the blocks once. `record`
    # lets the game run before it summons anything, and stops if a block of a plot changes.
    #
    # Who is recorded where: a mob with a FloatGoal jumps as chance has it once water stands
    # more than 0.4 over its feet, so deep water is for what has none - the armor stand, the
    # giant (no goals at all), the zombified piglin, the skeleton horse - and a pig wades. Walls
    # two blocks over a mob that strolls: it jumps at what it could climb, speed or none.
    W, L = "minecraft:water", "minecraft:lava"

    def pool(r, depth, fluid=W, walls=0):
        """Sources `r` blocks around the middle and `depth` deep, in a wall of stone."""
        cells = []
        for y in range(max(depth, walls)):
            for x in range(-r - 1, r + 2):
                for z in range(-r - 1, r + 2):
                    if max(abs(x), abs(z)) == r + 1:
                        cells.append((x, y, z, stone))
                    elif y < depth:
                        cells.append((x, y, z, fluid))
        return tuple(cells)

    def channel(fluid=W, walls=1):
        """One block wide along x: a source at the west end, a level less each block (two, of lava) to the east wall."""
        levels = (0, 1, 2, 3, 4) if fluid == W else (0, 2, 4, 6)
        cells = []
        for y in range(walls):
            cells += [(-3, y, 0, stone), (-2 + len(levels), y, 0, stone)]
            for i in range(len(levels)):
                cells += [(-2 + i, y, -1, stone), (-2 + i, y, 1, stone)]
        return tuple(cells) + tuple((-2 + i, 0, 0, f"{fluid}[level={level}]") for i, level in enumerate(levels))

    def room(walls=1):
        """Five by five, a source in the middle: water a level less with every block from it."""
        cells = [(x, y, z, stone) for y in range(walls) for x in range(-3, 4) for z in range(-3, 4) if max(abs(x), abs(z)) == 3]
        return tuple(cells) + tuple((x, 0, z, f"{W}[level={abs(x) + abs(z)}]") for x in range(-2, 3) for z in range(-2, 3))

    def snake(walls=1):
        """A channel that turns twice, so that it is long enough for water to run out in: the last cells hold 3, 2 and 1 of 8."""
        water = {(-2, -2): 0, (-1, -2): 1, (0, -2): 2, (1, -2): 3, (2, -2): 4, (2, -1): 5, (2, 0): 6, (1, 0): 7}
        dry = {(0, 0), (-1, 0), (-2, 0)}
        cells = [(x, y, z, stone) for y in range(walls) for x in range(-3, 4) for z in range(-3, 2)
                 if (x, z) not in water and (x, z) not in dry]
        return tuple(cells) + tuple((x, 0, z, f"{W}[level={level}]") for (x, z), level in water.items())

    def shaft(height, wall=stone):
        """A column of falling water, walled in, under its source."""
        cells = [(x, y, z, wall) for y in range(height) for x, z in ((-1, 0), (1, 0), (0, -1), (0, 1))]
        return tuple(cells) + tuple((0, y, 0, f"{W}[level=8]") for y in range(height - 1)) + ((0, height - 1, 0, W),)

    def waterfall():
        """The channel, and a hole in its floor at the east end: the water goes over the edge and down two blocks."""
        cells = [(-3, 0, 0, stone), (3, 0, 0, stone)]
        for x in range(-2, 3):
            cells += [(x, 0, -1, stone), (x, 0, 1, stone)]
        cells += [(2, -1, 0, f"{W}[level=8]"), (2, -2, 0, f"{W}[level=8]"), (2, -3, 0, stone),
                  (1, -2, 0, stone), (3, -2, 0, stone), (2, -2, -1, stone), (2, -2, 1, stone)]
        return tuple(cells) + tuple((-2 + i, 0, 0, f"{W}[level={i}]") for i in range(5))

    # Water beside a ladder that has water under it: what is neither in #blocks_fluid_flow nor
    # gives way to a fluid, the one case in which FlowingFluid.getFlow looks a block down.
    ladder = ((0, 0, 0, stone), (-1, 1, 0, stone), (0, 1, -1, stone), (0, 1, 1, stone), (2, 1, 0, stone), (1, 1, -1, stone),
              (1, 1, 1, stone), (2, 0, 0, stone), (1, 0, -1, stone), (1, 0, 1, stone),
              (1, 1, 0, "minecraft:ladder[facing=west]"), (1, 0, 0, W), (0, 1, 0, W))
    cell = ((-1, 0, 0, stone), (1, 0, 0, stone), (0, 0, -1, stone), (0, 0, 1, stone))    # one block of room, walled in
    roof = tuple((x, 7, z, stone) for x in range(-2, 3) for z in range(-2, 3))            # no sky: what burns in the sun does not
    # Soul sand under water that flows: under a source it would blow bubbles, and a bubble column is another block.
    soul = dict(blocks=channel() + ((-2, -1, 0, stone),), floor="minecraft:soul_sand")
    safe = "Invulnerable:1b,PersistenceRequired:1b"     # lava hurts it and it does not die (nothing here has health)
    netherite = dict(item="minecraft:netherite_ingot", fireproof=True)

    def fl(name, kind, pos, motion=(0.0, 0.0, 0.0), **kw):
        S.append(Sc("fluid_" + name, kind, pos, motion, **kw))

    # ...items: they float up, and a current carries them
    fl("item_pool_drop", "item", (0.5, 4.0, 0.5), blocks=pool(1, 2), ticks=120)
    fl("item_pool_bottom", "item", (0.3, 0.0, 0.6), blocks=pool(1, 2), ticks=100)
    fl("item_pool_thrown", "item", (-0.5, 0.8, 0.5), (0.3, 0.1, 0.12), blocks=pool(1, 2), ticks=100)
    fl("item_fast_dive", "item", (0.5, 7.0, 0.5), (0.0, -1.6, 0.0), blocks=pool(1, 3), ticks=100)
    fl("item_channel", "item", (-1.5, 0.3, 0.5), blocks=channel(), ticks=140)
    fl("item_channel_upstream", "item", (2.3, 0.5, 0.5), (-0.25, 0.0, 0.0), blocks=channel(), ticks=140)
    fl("item_room", "item", (1.3, 0.2, -0.7), blocks=room(), ticks=140)
    fl("item_snake", "item", (2.5, 0.0, -1.5), blocks=snake(), ticks=160)
    fl("item_shaft", "item", (0.5, 5.5, 0.5), blocks=shaft(4), ticks=100)
    fl("item_shaft_ice", "item", (0.5, 5.5, 0.5), blocks=shaft(4, ice), ticks=100)
    fl("item_ladder_edge", "item", (0.5, 1.3, 0.5), blocks=ladder, ticks=100)
    fl("item_waterfall", "item", (-1.5, 0.3, 0.5), blocks=waterfall(), ticks=160)
    fl("item_wet_slab", "item", (0.5, 1.5, 0.5), blocks=cell + ((0, 0, 0, "minecraft:stone_slab[type=bottom,waterlogged=true]"),), ticks=100)
    fl("item_wet_chest", "item", (0.5, 1.5, 0.5), blocks=cell + ((0, 0, 0, "minecraft:chest[facing=north,waterlogged=true]"),), ticks=80)
    fl("item_water_comes_and_goes", "item", (0.5, 0.0, 0.5), blocks=cell, ticks=140, events=((30, 0, 0, 0, W), (90, 0, 0, 0, "minecraft:air")))
    fl("item_soul_sand", "item", (-0.5, 0.3, 0.5), (0.2, 0.0, 0.0), ticks=100, **soul)
    # ...and burn: in lava at once, on fire a point of five every second
    fl("item_lava_pool", "item", (0.5, 2.5, 0.5), blocks=pool(1, 2, L), ticks=40)
    fl("item_lava_first_tick", "item", (0.5, 0.5, 0.5), blocks=pool(1, 2, L), ticks=20)
    fl("item_fire", "item", (0.5, 2.0, 0.5), nbt="Fire:50s", ticks=80)
    fl("item_fire_dies", "item", (0.5, 2.0, 0.5), nbt="Fire:130s", ticks=120)
    fl("netherite_lava_pool", "item", (0.5, 2.5, 0.5), blocks=pool(1, 2, L), ticks=120, **netherite)
    fl("netherite_lava_channel", "item", (-1.5, 0.3, 0.5), blocks=channel(L), ticks=160, **netherite)
    fl("netherite_fire", "item", (0.5, 2.0, 0.5), nbt="Fire:50s", ticks=30, **netherite)

    # ...primed TNT: it sinks
    fl("tnt_pool_drop", "tnt", (0.5, 4.0, 0.5), blocks=pool(1, 2), nbt=tnt, ticks=100)
    fl("tnt_pool_thrown", "tnt", (-0.4, 1.0, 0.5), (0.25, 0.2, 0.1), blocks=pool(1, 2), nbt=tnt, ticks=100)
    fl("tnt_channel", "tnt", (-1.5, 0.0, 0.5), blocks=channel(), nbt=tnt, ticks=140)
    fl("tnt_shaft", "tnt", (0.5, 5.0, 0.5), blocks=shaft(4), nbt=tnt, ticks=100)
    fl("tnt_waterfall", "tnt", (-1.5, 0.0, 0.5), blocks=waterfall(), nbt=tnt, ticks=160)
    fl("tnt_soul_sand", "tnt", (-0.5, 1.0, 0.5), (0.2, 0.0, 0.0), nbt=tnt, ticks=100, **soul)
    fl("tnt_lava_pool", "tnt", (0.5, 3.0, 0.5), blocks=pool(1, 2, L), nbt=tnt, ticks=100)

    # ...what lives: it sinks slowly, walks on the bottom, is lifted out against a bank
    fl("stand_pool_deep", "armor_stand", (0.5, 4.0, 0.5), blocks=pool(1, 3), ticks=140)
    fl("stand_pool_walk", "armor_stand", (-0.5, 0.0, 0.3), (0.35, 0.0, 0.1), blocks=pool(1, 2), on_ground=True, ticks=80)
    fl("stand_shore", "armor_stand", (0.6, 0.9, 0.5), (0.3, 0.0, 0.0), blocks=pool(1, 1), ticks=80)
    fl("stand_fast_dive", "armor_stand", (0.5, 8.0, 0.5), (0.0, -1.7, 0.0), blocks=pool(1, 3), ticks=100)
    fl("stand_channel", "armor_stand", (-1.5, 0.0, 0.5), blocks=channel(), on_ground=True, ticks=140)
    fl("stand_room", "armor_stand", (1.4, 0.0, -0.6), blocks=room(), ticks=140)
    fl("stand_snake", "armor_stand", (2.5, 0.0, -1.5), blocks=snake(), ticks=160)
    fl("stand_shaft", "armor_stand", (0.5, 5.0, 0.5), blocks=shaft(4), ticks=100)
    fl("stand_waterfall", "armor_stand", (-1.5, 0.0, 0.5), blocks=waterfall(), ticks=160)
    fl("stand_soul_sand", "armor_stand", (-0.5, 0.5, 0.5), (0.3, 0.0, 0.0), ticks=80, **soul)
    fl("stand_water_comes_and_goes", "armor_stand", (0.5, 0.0, 0.5), blocks=cell + tuple((x, 1, z, b) for x, _, z, b in cell), ticks=140,
       events=((30, 0, 0, 0, W), (31, 0, 1, 0, W), (90, 0, 1, 0, "minecraft:air"), (91, 0, 0, 0, "minecraft:air")))
    fl("stand_lava_pool", "armor_stand", (0.5, 3.0, 0.5), blocks=pool(1, 2, L), nbt=safe, ticks=100)
    fl("stand_lava_channel", "armor_stand", (-1.5, 0.0, 0.5), blocks=channel(L), nbt=safe, on_ground=True, ticks=160)
    fl("stand_fire", "armor_stand", (0.5, 0.0, 0.5), nbt="Fire:60s," + safe, on_ground=True, ticks=80)
    fl("stand_fire_into_water", "armor_stand", (0.5, 3.0, 0.5), nbt="Fire:100s," + safe, blocks=pool(1, 2), ticks=80)
    fl("giant_pool", "giant", (0.5, 3.0, 0.5), blocks=pool(2, 2), nbt="PersistenceRequired:1b", ticks=100)
    fl("giant_room", "giant", (0.8, 0.0, 0.2), blocks=room(), nbt="PersistenceRequired:1b", ticks=100)
    fl("giant_lava", "giant", (0.5, 1.0, 0.5), blocks=pool(2, 1, L), nbt=safe, ticks=80)
    fl("piglin_pool", "zombified_piglin", (0.5, 3.5, 0.5), blocks=pool(1, 2, walls=5), nbt=still, ticks=80)
    fl("piglin_lava", "zombified_piglin", (0.5, 3.5, 0.5), blocks=pool(1, 2, L, walls=5), nbt=still, ticks=80)
    fl("horse_pool", "skeleton_horse", (0.5, 3.5, 0.5), (0.2, 0.0, 0.1), blocks=pool(1, 2, walls=5), nbt=still, ticks=80)
    fl("pig_snake", "pig", (2.5, 0.0, -0.5), blocks=snake(walls=2), nbt=still, ticks=120)
    # ...and what lives in water, where its own class moves it
    fl("frog_pool", "frog", (0.5, 3.0, 0.5), blocks=pool(1, 2, walls=5), nbt=still, ticks=80)
    fl("frog_channel", "frog", (-1.5, 0.0, 0.5), blocks=channel(walls=3), nbt=still, ticks=60)
    fl("nautilus_pool", "nautilus", (0.5, 3.0, 0.5), blocks=pool(1, 2, walls=5), nbt=still, ticks=80)
    fl("axolotl_pool", "axolotl", (0.5, 3.0, 0.5), blocks=pool(1, 2, walls=5), nbt=still, ticks=80)
    fl("axolotl_channel", "axolotl", (-1.5, 0.0, 0.5), blocks=channel(walls=3), nbt=still, ticks=60)
    fl("drowned_pool", "drowned", (0.5, 3.5, 0.5), blocks=pool(1, 2, walls=5) + roof, nbt=still, ticks=80)
    fl("drowned_drop", "drowned", (0.5, 4.0, 0.5), blocks=roof, nbt=still, ticks=40)

    # ------------------------------------------------------------------ attributes
    # What a living entity's own attributes do to how it moves: each one alone, where it shows, and
    # some together. An armor stand mostly - it lives, and wants nothing - and a pig, which is moved
    # as every mob is: with a speed of none (a mob that strolls is no recording).
    slime, soul_sand = "minecraft:slime_block", "minecraft:soul_sand"

    def at(name, kind, pos, motion=(0.0, 0.0, 0.0), attributes=(), **kw):
        if kind != "armor_stand":
            attributes = (("movement_speed", 0.0),) + tuple(attributes)
            kw["nbt"] = "PersistenceRequired:1b" + ("," + kw["nbt"] if kw.get("nbt") else "")
        S.append(Sc("attr_" + name, kind, pos, motion, attributes=tuple(attributes), **kw))

    stand = "armor_stand"
    # gravity: light, heavy, none, and one that pulls upwards - in the air, in water, in lava
    at("gravity_light", stand, (0.5, 4.0, 0.5), attributes=(("gravity", 0.02),), ticks=80)
    at("gravity_heavy", stand, (0.5, 6.0, 0.5), attributes=(("gravity", 1.0),), ticks=30)
    at("gravity_none", stand, (0.5, 2.0, 0.5), (0.1, 0.2, 0.05), attributes=(("gravity", 0.0),), ticks=80)
    at("gravity_up", stand, (0.5, 0.0, 0.5), attributes=(("gravity", -0.04),), blocks=((0, 5, 0, stone),), ticks=80)
    at("gravity_pig", "pig", (0.5, 4.0, 0.5), attributes=(("gravity", 0.03),), ticks=60)
    at("gravity_pig_thrown", "pig", (-1.5, 0.5, 0.5), (0.2, 0.4, 0.05), attributes=(("gravity", 0.2),), ticks=60)
    at("gravity_light_water", stand, (0.5, 4.0, 0.5), attributes=(("gravity", 0.02),), blocks=pool(1, 3), ticks=140)
    at("gravity_up_water", stand, (0.5, 0.0, 0.5), attributes=(("gravity", -0.03),), blocks=pool(1, 3), ticks=140)
    at("gravity_none_lava", stand, (0.5, 0.6, 0.5), (0.05, 0.1, 0.0), attributes=(("gravity", 0.0),), blocks=pool(1, 2, L), nbt=safe, ticks=80)
    at("gravity_heavy_lava", stand, (0.5, 3.0, 0.5), attributes=(("gravity", 0.3),), blocks=pool(1, 2, L), nbt=safe, ticks=80)
    # step_height: none, more than a block, and what a wall of two is to one that steps three
    slab = "minecraft:stone_slab[type=bottom]"
    at("step_none_pig", "pig", (-0.8, 0.0, 0.5), (0.4, 0.0, 0.0), attributes=(("step_height", 0.0),), blocks=((0, 0, 0, slab),), ticks=30)
    at("step_high_pig", "pig", (-1.35, 0.0, 0.5), (0.4, 0.0, 0.0), attributes=(("step_height", 1.5),),
       blocks=((0, 0, 0, stone), (1, 0, 0, stone), (1, 1, 0, slab)), ticks=40)
    at("step_tall", stand, (-1.2, 0.0, 0.5), (0.4, 0.0, 0.0), attributes=(("step_height", 3.0),), blocks=column(1, 0, 0, 1, stone), ticks=40)
    at("step_part", stand, (-1.2, 0.0, 0.5), (0.4, 0.0, 0.05), attributes=(("step_height", 0.75),),
       blocks=((0, 0, 0, slab), (1, 0, 0, stone)), ticks=40)
    # friction_modifier: the block under it counts for nothing, for half, for double, for more than there is
    for name, value, floor in (("none", 0.0, stone), ("half", 0.5, stone), ("double", 2.0, stone), ("stop", 5.0, stone),
                               ("ice", 0.5, ice), ("ice_more", 30.0, ice), ("slime", 1.7, slime)):
        at("friction_" + name, stand, (-2.5, 0.0, 0.5), (0.3, 0.0, 0.05), attributes=(("friction_modifier", value),), floor=floor,
           on_ground=True, ticks=100)
    at("friction_pig", "pig", (-2.0, 0.0, 0.5), (0.3, 0.0, -0.04), attributes=(("friction_modifier", 0.3),), on_ground=True, ticks=80)
    # air_drag_modifier: thrown at a wall, so that it stays on its plot
    for name, value in (("none", 0.0), ("half", 0.5), ("triple", 3.0), ("all", 60.0)):
        at("drag_" + name, stand, (-2.0, 0.5, 0.5), (0.2, 0.5, 0.03), attributes=(("air_drag_modifier", value),),
           blocks=column(2, 0, 0, 3, stone), ticks=80)
    at("drag_pig", "pig", (-2.0, 0.5, 0.5), (0.2, 0.5, 0.03), attributes=(("air_drag_modifier", 1.5),), blocks=column(2, 0, 0, 3, stone), ticks=60)
    # bounciness: off the ground, off a wall, off what is overhead, on a block that bounces by itself
    at("bounce_drop", stand, (0.5, 4.0, 0.5), attributes=(("bounciness", 0.6),), ticks=140)
    at("bounce_full", stand, (0.5, 3.0, 0.5), attributes=(("bounciness", 1.0),), ticks=140)
    at("bounce_wall", stand, (-1.5, 0.5, 0.5), (0.4, 0.3, 0.1), attributes=(("bounciness", 0.8),), blocks=column(2, 0, 0, 3, stone), ticks=120)
    at("bounce_ceiling", stand, (0.5, 0.0, 0.5), (0.0, 0.9, 0.0), attributes=(("bounciness", 0.7),), blocks=((0, 3, 0, stone),), ticks=100)
    at("bounce_slime", stand, (0.5, 4.0, 0.5), attributes=(("bounciness", 0.3),), floor=slime, ticks=140)
    at("bounce_honey", stand, (0.5, 4.0, 0.5), attributes=(("bounciness", 0.9),), floor="minecraft:honey_block", ticks=100)
    at("bounce_pig", "pig", (0.5, 4.0, 0.5), attributes=(("bounciness", 0.5),), ticks=100)
    at("bounce_pig_corner", "pig", (0.0, 0.5, 0.0), (0.3, 0.2, 0.25), attributes=(("bounciness", 1.0),),
       blocks=column(2, 0, 0, 2, stone) + column(0, 0, 2, 2, stone) + column(2, 0, 2, 2, stone), ticks=100)
    at("bounce_light", stand, (0.5, 3.0, 0.5), (0.05, 0.0, 0.0), attributes=(("bounciness", 0.9), ("gravity", 0.02)), ticks=140)
    # water_movement_efficiency: on the bottom all of it counts, off it half
    at("water_walk", stand, (-0.5, 0.0, 0.3), (0.35, 0.0, 0.1), attributes=(("water_movement_efficiency", 1.0),), blocks=pool(1, 2),
       on_ground=True, ticks=80)
    at("water_walk_half", stand, (-0.5, 0.0, 0.3), (0.35, 0.0, 0.1), attributes=(("water_movement_efficiency", 0.5),), blocks=pool(1, 2),
       on_ground=True, ticks=80)
    at("water_sink", stand, (0.2, 4.0, 0.5), (0.1, 0.0, 0.02), attributes=(("water_movement_efficiency", 1.0),), blocks=pool(1, 3), ticks=140)
    at("water_channel", stand, (-1.5, 0.0, 0.5), attributes=(("water_movement_efficiency", 0.7),), blocks=channel(), on_ground=True, ticks=140)
    at("water_pig", "pig", (2.5, 0.0, -0.5), attributes=(("water_movement_efficiency", 0.6),), blocks=snake(walls=2), ticks=120)
    # movement_efficiency: how little of a block's slowness is left
    for name, value, floor in (("soul_all", 1.0, soul_sand), ("soul_half", 0.5, soul_sand), ("honey", 0.75, "minecraft:honey_block")):
        at("efficient_" + name, stand, (-1.5, 1.5, 0.5), (0.12, 0.0, 0.04), attributes=(("movement_efficiency", value),), floor=floor, ticks=90)
    at("efficient_pig", "pig", (-1.5, 1.0, 0.5), (0.12, 0.0, 0.04), attributes=(("movement_efficiency", 0.7),), floor=soul_sand, ticks=90)
    # burning_time: how long lava lights it for - seen once the lava is gone
    lit = cell + ((0, 0, 0, L),)
    for name, value in (("long", 2.0), ("short", 0.5), ("none", 0.0), ("third", 0.3333), ("least", 0.001)):
        at("burn_" + name, stand, (0.5, 0.0, 0.5), attributes=(("burning_time", value),), blocks=lit, nbt=safe,
           events=((12, 0, 0, 0, "minecraft:air"),), ticks=60)
    # (No pig here: one that stands in lava - or in water over its knees - floats up by its FloatGoal. A giant wants nothing.)
    at("burn_giant", "giant", (0.5, 1.0, 0.5), attributes=(("burning_time", 0.25),), blocks=pool(2, 1, L), nbt="Invulnerable:1b", ticks=60)
    # several at once
    at("all_stand", stand, (-1.5, 2.0, 0.5), (0.25, 0.3, 0.06),
       attributes=(("gravity", 0.05), ("friction_modifier", 0.7), ("air_drag_modifier", 1.3), ("bounciness", 0.4), ("step_height", 1.0),
                   ("movement_efficiency", 0.5)),
       blocks=((1, 0, 0, stone), (2, 0, 0, stone), (2, 1, 0, slab)), floor=soul_sand, ticks=140)
    at("all_pig", "pig", (2.5, 0.0, -0.5), (0.0, 0.3, 0.05),
       attributes=(("gravity", 0.1), ("friction_modifier", 1.4), ("air_drag_modifier", 0.6), ("bounciness", 0.25), ("step_height", 0.3),
                   ("movement_efficiency", 0.2), ("water_movement_efficiency", 0.4)),
       blocks=snake(walls=2), ticks=140)

    # ------------------------------------------------------------------ what hurts
    # What a tick takes of something that has health: a fall and what it lands on, lava and the
    # fire it leaves, the water over its eyes, a wall around its head, the void, a floor that
    # burns, a cactus, a bush. Recorded with `Health` (a float), `Air`, `HurtTime` and `DeathTime`
    # beside where it is - and to the tick it is gone in, where it dies. A pig mostly (it cannot
    # walk: a speed of none), and a giant where a pig would swim.
    def hu(name, kind, pos, motion=(0.0, 0.0, 0.0), attributes=(), **kw):
        if kind != "armor_stand":
            attributes = (("movement_speed", 0.0),) + tuple(attributes)
            kw["nbt"] = "PersistenceRequired:1b" + ("," + kw["nbt"] if kw.get("nbt") else "")
        S.append(Sc("hurt_" + name, kind, pos, motion, attributes=tuple(attributes), **kw))

    hay, honey, magma = "minecraft:hay_block", "minecraft:honey_block", "minecraft:magma_block"
    # (The low ones first: where there are more scenarios than plots on a level, a second level stands over the first of them.)
    # a short fall - three blocks are safe, each one more is a point; a cactus beside it; a bush it goes through
    hu("fall_3", "pig", (0.5, 3.0, 0.5), ticks=40)
    hu("fall_4", "pig", (0.5, 4.0, 0.5), ticks=40)
    hu("fall_5_5", "pig", (0.5, 5.5, 0.5), ticks=40)
    hu("cactus_pig", "pig", (0.6, 0.0, 0.5), on_ground=True, ticks=60,
       blocks=((1, -2, 0, stone), (1, -1, 0, "minecraft:sand"), (1, 0, 0, "minecraft:cactus")))
    hu("cactus_far", "pig", (0.5, 0.0, 0.5), on_ground=True, ticks=30,
       blocks=((1, -2, 0, stone), (1, -1, 0, "minecraft:sand"), (1, 0, 0, "minecraft:cactus")))
    hu("berries_pig", "pig", (-0.5, 0.0, 0.5), (0.45, 0.0, 0.0), floor="minecraft:dirt", on_ground=True, ticks=80,
       blocks=((0, 0, 0, "minecraft:sweet_berry_bush[age=2]"), (1, 0, 0, "minecraft:sweet_berry_bush[age=3]")))
    hu("berries_drop", "pig", (0.5, 3.0, 0.5), (0.0, 0.0, 0.02), floor="minecraft:dirt", ticks=60,
       blocks=((0, 0, 0, "minecraft:sweet_berry_bush[age=1]"),))
    hu("berries_young", "pig", (-0.5, 0.0, 0.5), (0.45, 0.0, 0.0), floor="minecraft:dirt", on_ground=True, ticks=60,
       blocks=((0, 0, 0, "minecraft:sweet_berry_bush[age=0]"),))
    hu("berries_fox", "fox", (-0.5, 0.0, 0.5), (0.45, 0.0, 0.0), floor="minecraft:dirt", on_ground=True, ticks=40,
       blocks=((0, 0, 0, "minecraft:sweet_berry_bush[age=3]"),))
    # a fall: three blocks are safe, each one more is a point - and the last of them kills
    hu("fall_10", "pig", (0.5, 10.0, 0.5), ticks=50)
    hu("fall_13", "pig", (0.5, 13.0, 0.5), ticks=80)
    hu("fall_giant", "giant", (0.5, 23.0, 0.5), ticks=80)
    hu("fall_off_a_ledge", "pig", (-0.6, 4.0, 0.5), (0.6, 0.0, 0.0), blocks=tuple((x, y, 0, stone) for x in (-2, -1) for y in (0, 1, 2, 3)),
       on_ground=True, ticks=60)
    # ...onto what takes some of it: hay and honey a fifth, a bed half, slime all
    hu("fall_hay", "pig", (0.5, 13.0, 0.5), floor=hay, ticks=50)
    hu("fall_honey", "pig", (0.5, 13.0, 0.5), floor=honey, ticks=50)
    hu("fall_slime", "pig", (0.5, 10.0, 0.5), floor=slime, ticks=160)
    hu("fall_bed", "pig", (0.5, 13.0, 0.5), ticks=120,
       blocks=((0, 0, -1, "minecraft:white_bed[part=head,facing=north] strict"), (0, 0, 0, "minecraft:white_bed[part=foot,facing=north] strict")))
    # (No stalagmite here: PointedDripstoneBlock.fallOn is in the tables, and a pig that comes down on a tip is a
    # scenario of the integration tests - pointed_dripstone.)
    hu("fall_water", "giant", (0.5, 20.0, 0.5), blocks=pool(2, 2), ticks=100)
    # lava: four points whenever a hit counts, and the fire it lights goes on when the lava is gone
    hu("lava_giant", "giant", (0.5, 1.0, 0.5), blocks=pool(2, 1, L), ticks=80)
    hu("lava_goes", "giant", (0.5, 1.0, 0.5), blocks=pool(2, 1, L), ticks=160,
       events=tuple((20, x, 0, z, "minecraft:air") for x in range(-2, 3) for z in range(-2, 3)))
    hu("lava_horse", "skeleton_horse", (0.5, 3.5, 0.5), blocks=pool(1, 2, L, walls=5), ticks=90)
    hu("lava_piglin", "zombified_piglin", (0.5, 3.5, 0.5), blocks=pool(1, 2, L, walls=5), ticks=60)     # (immune to fire)
    hu("fire_giant", "giant", (0.5, 0.0, 0.5), nbt="Fire:100s", on_ground=True, ticks=130)
    hu("fire_pig", "pig", (0.5, 0.0, 0.5), nbt="Fire:230s", on_ground=True, ticks=260)
    # a block of fire (BaseFireBlock.entityInside): a point whenever a hit counts - two of soul fire - and lit for
    # eight seconds, which go on when the fire is gone; nothing of what no fire hurts; and a pig that stands in two
    fire, soul_fire = "minecraft:fire", "minecraft:soul_fire"
    hu("fire_block_pig", "pig", (0.5, 0.0, 0.5), on_ground=True, ticks=70, blocks=((0, 0, 0, fire),))
    hu("fire_block_goes", "pig", (0.5, 0.0, 0.5), on_ground=True, ticks=230, blocks=((0, 0, 0, fire),),
       events=((15, 0, 0, 0, "minecraft:air"),))
    hu("fire_block_soul", "pig", (0.5, 0.0, 0.5), floor="minecraft:soul_soil", on_ground=True, ticks=50,
       blocks=((0, 0, 0, soul_fire),))
    hu("fire_block_both", "giant", (0.5, 0.0, 0.5), floor="minecraft:soul_soil", on_ground=True, ticks=50,
       blocks=((-1, -1, 0, stone), (-1, 0, 0, fire), (1, 0, 0, soul_fire)))
    hu("fire_block_piglin", "zombified_piglin", (0.5, 0.0, 0.5), on_ground=True, ticks=30, blocks=((0, 0, 0, fire),))
    hu("fire_block_drop", "pig", (0.5, 4.0, 0.5), ticks=60, blocks=((0, 0, 0, fire),))
    # its breath: gone, it is hurt every twentieth tick; one that breathes water keeps what it has
    hu("drown_giant", "giant", (0.5, 0.0, 0.5), blocks=pool(2, 12), nbt="Air:30s", on_ground=True, ticks=130)
    hu("drown_out", "giant", (0.5, 0.0, 0.5), blocks=pool(2, 12), nbt="Air:5s", on_ground=True, ticks=120,
       events=tuple((40, x, y, z, "minecraft:air") for y in range(11, 5, -1) for x in range(-2, 3) for z in range(-2, 3)))
    hu("drown_drowned", "drowned", (0.5, 3.5, 0.5), blocks=pool(1, 2, walls=5) + roof, nbt="Air:10s", ticks=60)
    # a block where its head is; a floor that burns - not what is immune to fire; a cactus beside it; a bush
    # (A giant: a pig with a block around its head jumps as chance has it.)
    hu("wall_giant", "giant", (0.5, 0.0, 0.5), on_ground=True, ticks=100,
       events=tuple((5, x, 10, z, stone) for x in range(-2, 3) for z in range(-2, 3)) +
       tuple((60, x, 10, z, "minecraft:air") for x in range(-2, 3) for z in range(-2, 3)))
    hu("magma_pig", "pig", (0.5, 0.5, 0.5), floor=magma, ticks=130)
    hu("magma_piglin", "zombified_piglin", (0.5, 0.5, 0.5), floor=magma, ticks=30)
    # powder snow: a tick of frost a tick it is in it, a hundred and forty until it is frozen through - and then a point
    # every fortieth tick of its life; out of the snow two ticks thaw a tick. Not what its kind keeps warm.
    snow = "minecraft:powder_snow"
    hu("snow_giant", "giant", (0.5, 0.0, 0.5), on_ground=True, ticks=250, blocks=((0, 0, 0, snow),))
    hu("snow_goes", "giant", (0.5, 0.0, 0.5), on_ground=True, ticks=250, blocks=((0, 0, 0, snow),),
       events=((165, 0, 0, 0, "minecraft:air"),))
    hu("snow_stray", "stray", (0.5, 0.0, 0.5), on_ground=True, ticks=200, blocks=((0, 0, 0, snow), (0, 1, 0, snow)))
    # (What falls onto it from far up, and what walks on it: the lot `block_snow_`, below.)
    # below the world: four points whenever a hit counts, until nothing is left
    hu("void_pig", "pig", (0.5, 0.0, 0.5), at=(-1040, -131, 1040), floor=None, ticks=70)
    hu("void_giant", "giant", (0.5, 0.0, 0.5), at=(-1056, -131, 1056), floor=None, ticks=60)

    # ------------------------------------------------------------------ effects
    # What a living entity's effects do to how it moves: levitation in the place of falling, slow
    # falling (and no fall to speak of when it lands), dolphin's grace in water, weaving in a cobweb -
    # for as long as each lasts, and with what lies under it when it ends. An armor stand and a giant,
    # which want nothing, and a pig that cannot walk; with their health, for the fall that follows.
    def fx(name, kind, pos, motion=(0.0, 0.0, 0.0), effects=(), **kw):
        attributes = ()
        if kind != "armor_stand":
            attributes = (("movement_speed", 0.0),)
            kw["nbt"] = "PersistenceRequired:1b" + ("," + kw["nbt"] if kw.get("nbt") else "")
        S.append(Sc("fx_" + name, kind, pos, motion, attributes=attributes, effects=tuple(effects), **kw))

    lev, slow, grace, weave = "levitation", "slow_falling", "dolphins_grace", "weaving"
    web = "minecraft:cobweb"
    fx("lev_stand", "armor_stand", (0.5, 0.0, 0.5), on_ground=True, effects=((lev, 0, 40),), ticks=90)
    fx("lev_pig_2", "pig", (0.5, 0.0, 0.5), on_ground=True, effects=((lev, 2, 30),), ticks=110)     # ...and the fall from where it ended
    fx("lev_short", "pig", (0.5, 0.0, 0.5), on_ground=True, effects=((lev, 9, 3),), ticks=60)
    fx("lev_one_tick", "armor_stand", (0.5, 2.0, 0.5), effects=((lev, 4, 1),), ticks=40)          # over before it moves at all
    fx("lev_ceiling", "armor_stand", (0.5, 0.0, 0.5), on_ground=True, effects=((lev, 1, 60),), ticks=90,
       blocks=tuple((x, 4, z, stone) for x in (-1, 0, 1) for z in (-1, 0, 1)))
    fx("lev_falling", "pig", (0.5, 12.0, 0.5), (0.0, -0.6, 0.0), effects=((lev, 0, 25),), ticks=110)   # it was coming down
    fx("lev_under", "armor_stand", (0.5, 0.0, 0.5), on_ground=True, effects=((lev, 5, 8), (lev, 0, 40)), ticks=100)
    fx("lev_thrown", "armor_stand", (0.5, 1.0, 0.5), (0.3, 0.4, 0.1), effects=((lev, 0, 30),), ticks=90)
    fx("lev_strong", "armor_stand", (0.5, 0.0, 0.5), on_ground=True, effects=((lev, 127, 4),), ticks=140)
    fx("slow_stand", "armor_stand", (0.5, 6.0, 0.5), effects=((slow, 0, 400),), ticks=200)
    fx("slow_pig", "pig", (0.5, 13.0, 0.5), effects=((slow, 0, 30),), ticks=100)                 # the rest of the way it falls
    fx("slow_pig_down", "pig", (0.5, 8.0, 0.5), effects=((slow, 3, 600),), ticks=220)              # ...and all the way it does not
    fx("slow_up", "armor_stand", (0.5, 0.5, 0.5), (0.0, 0.9, 0.0), effects=((slow, 0, 300),), ticks=160)
    fx("slow_slime", "armor_stand", (0.5, 5.0, 0.5), (0.0, -0.7, 0.0), floor="minecraft:slime_block", effects=((slow, 0, 300),), ticks=120)
    fx("slow_water", "giant", (0.5, 14.0, 0.5), blocks=pool(2, 2), effects=((slow, 0, 300),), ticks=260)
    fx("slow_lava", "giant", (0.5, 3.0, 0.5), blocks=pool(2, 1, L), effects=((slow, 0, 300),), ticks=80)
    fx("slow_and_lev", "armor_stand", (0.5, 3.0, 0.5), effects=((slow, 0, 60), (lev, 0, 20)), ticks=160)
    fx("grace_giant", "giant", (-1.0, 0.0, 0.5), (0.5, 0.0, 0.2), blocks=pool(3, 13), on_ground=True, effects=((grace, 0, 200),), ticks=80)
    fx("grace_none", "giant", (-1.0, 0.0, 0.5), (0.5, 0.0, 0.2), blocks=pool(3, 13), on_ground=True, ticks=80)
    fx("grace_ends", "giant", (-1.0, 0.0, 0.5), (0.5, 0.0, 0.2), blocks=pool(3, 13), on_ground=True, effects=((grace, 2, 6),), ticks=80)
    fx("web_weaving", "armor_stand", (0.5, 3.0, 0.5), (0.1, 0.0, 0.0), blocks=((0, 0, 0, web), (0, 1, 0, web)), effects=((weave, 0, 400),), ticks=120)
    fx("web_plain", "armor_stand", (0.5, 3.0, 0.5), (0.1, 0.0, 0.0), blocks=((0, 0, 0, web), (0, 1, 0, web)), ticks=160)
    fx("web_weaving_ends", "pig", (0.5, 3.0, 0.5), blocks=((0, 0, 0, web), (0, 1, 0, web)), effects=((weave, 0, 20),), ticks=160)

    floors = [stone, stone, ice, "minecraft:soul_sand", "minecraft:slime_block", "minecraft:honey_block", "minecraft:packed_ice", "minecraft:mud"]
    obstacles = ["minecraft:stone_slab[type=bottom]", "minecraft:oak_stairs[facing=east,half=bottom]", "minecraft:oak_fence",
                 "minecraft:cobblestone_wall", "minecraft:chest[facing=north]", "minecraft:cobweb", "minecraft:white_carpet",
                 "minecraft:snow[layers=4]", stone, "minecraft:oak_stairs[facing=south,half=top]", "minecraft:iron_bars",
                 "minecraft:stone_slab[type=top]", "minecraft:anvil[facing=east]", "minecraft:cauldron", "minecraft:end_rod[facing=up]"]

    def course(k: int) -> tuple:
        r = random.Random(1000 + k)
        blocks = [(x, -1, z, r.choice(floors)) for x in range(-3, 4) for z in range(-3, 4)]
        used = set()
        for _ in range(9):
            x, z = r.randint(-3, 3), r.randint(-3, 3)
            if (x, z) in used or (x, z) == (0, 0):
                continue
            used.add((x, z))
            blocks.append((x, 0, z, r.choice(obstacles)))
            if r.random() < 0.25:
                blocks.append((x, 1, z, r.choice(obstacles)))
        if r.random() < 0.5:    # something overhead, but not where the entity is summoned
            x, z = r.choice([(x, z) for x in (-1, 0, 1) for z in (-1, 0, 1) if (x, z) != (0, 0)])
            blocks.append((x, 2, z, r.choice([stone, "minecraft:stone_slab[type=top]", "minecraft:cobweb"])))
        return tuple(blocks)

    def throw(r, up: float) -> tuple:
        return (round(r.uniform(-0.45, 0.45), 3), round(r.uniform(-0.1, up), 3), round(r.uniform(-0.45, 0.45), 3))

    for k in range(40):
        r = random.Random(2000 + k)
        S.append(Sc(f"course_item_{k}", "item", (round(r.uniform(0.2, 0.8), 3), round(r.uniform(0.3, 2.5), 3), round(r.uniform(0.2, 0.8), 3)),
                    throw(r, 0.5), blocks=course(k % 10), floor=None, ticks=120))
    for k in range(16):
        r = random.Random(3000 + k)
        S.append(Sc(f"course_tnt_{k}", "tnt", (0.5, round(r.uniform(0.0, 2.5), 3), 0.5), throw(r, 0.5), blocks=course(k % 10), floor=None,
                    nbt=tnt, ticks=120))
    for k in range(30):
        r = random.Random(4000 + k)
        S.append(Sc(f"course_stand_{k}", "armor_stand", (0.5, round(r.choice([0.0, 0.0, r.uniform(0.0, 1.5)]), 3), 0.5), throw(r, 0.3),
                    blocks=course(k % 10), floor=None, step_height=r.choice([None, 0.6, 0.6, 1.0]), ticks=100))

    # ------------------------------------------------------------------ columns of bubbles
    # (`--only '^fluid_bubble_'` into physics_bubbles.bin.) The column is built as the block it is: over soul sand
    # and over magma it stands as it was set. What is in it is carried up or pulled down (Entity.onInsideBubbleColumn),
    # and where air is over the cell it is in, thrown out or pulled under (onAboveBubbleColumn).
    up, down = "minecraft:bubble_column[drag=false]", "minecraft:bubble_column[drag=true]"
    sand, hot = "minecraft:soul_sand", "minecraft:magma_block"
    lid = lambda r, y: tuple((x, y, z, stone) for x in range(-r, r + 1) for z in range(-r, r + 1))

    def bu(name, kind, pos, motion=(0.0, 0.0, 0.0), **kw):
        S.append(Sc("fluid_bubble_" + name, kind, pos, motion, **kw))

    bu("up_item_drop", "item", (0.5, 5.0, 0.5), blocks=pool(1, 3, up), floor=sand, ticks=160)
    bu("up_item_bottom", "item", (0.3, 0.0, 0.6), blocks=pool(1, 4, up), floor=sand, ticks=120)
    bu("up_item_thrown", "item", (-0.5, 0.8, 0.5), (0.3, 0.1, 0.12), blocks=pool(1, 3, up), floor=sand, ticks=120)
    bu("up_item_lid", "item", (0.4, 0.5, 0.5), blocks=pool(1, 3, up) + lid(1, 3), floor=sand, ticks=100)
    bu("down_item_drop", "item", (0.5, 5.0, 0.5), blocks=pool(1, 3, down), floor=hot, ticks=120)
    bu("down_item_thrown", "item", (-0.5, 2.5, 0.5), (0.2, 0.3, 0.1), blocks=pool(1, 3, down), floor=hot, ticks=100)
    bu("down_item_lid", "item", (0.4, 2.5, 0.5), blocks=pool(1, 3, down) + lid(1, 3), floor=hot, ticks=80)
    bu("up_tnt", "tnt", (0.5, 4.0, 0.5), blocks=pool(1, 3, up), floor=sand, nbt=tnt, ticks=160)
    bu("down_tnt", "tnt", (0.5, 4.0, 0.5), blocks=pool(1, 3, down), floor=hot, nbt=tnt, ticks=100)
    bu("up_stand_drop", "armor_stand", (0.5, 5.0, 0.5), blocks=pool(1, 3, up), floor=sand, ticks=160)
    bu("up_stand_bottom", "armor_stand", (0.5, 0.0, 0.5), blocks=pool(1, 4, up), floor=sand, on_ground=True, ticks=140)
    bu("up_stand_lid", "armor_stand", (0.5, 0.0, 0.5), blocks=pool(1, 4, up) + lid(1, 4), floor=sand, on_ground=True, ticks=100)
    bu("down_stand_drop", "armor_stand", (0.5, 5.0, 0.5), blocks=pool(1, 3, down), floor=hot, nbt=safe, ticks=120)
    bu("down_stand_walk", "armor_stand", (-0.5, 0.0, 0.3), (0.35, 0.0, 0.1), blocks=pool(1, 3, down), floor=hot, nbt=safe, on_ground=True,
       ticks=80)
    bu("up_giant", "giant", (0.5, 3.0, 0.5), blocks=pool(2, 3, up), floor=sand, nbt="PersistenceRequired:1b", ticks=120)
    bu("down_giant", "giant", (0.5, 3.0, 0.5), blocks=pool(2, 3, down), floor=hot, nbt="PersistenceRequired:1b", ticks=100)   # (and the magma burns it)
    # One column in a pool of water: in and out of it sideways.
    one = pool(1, 3) + tuple((0, y, 0, up) for y in range(3)) + ((0, -1, 0, sand),)
    bu("one_item", "item", (-0.4, 2.0, 0.5), (0.12, 0.0, 0.0), blocks=one, ticks=140)
    bu("one_stand", "armor_stand", (-0.4, 0.0, 0.5), (0.2, 0.0, 0.0), blocks=one, on_ground=True, ticks=140)

    # ------------------------------------------------------------------ powder snow, to who it is something to
    # (`--only '^block_snow_'` into physics_snow.bin.) PowderSnowBlock.getCollisionShape: nothing to most - they sink
    # into it, held and with no fall to speak of - but the lower nine tenths of a block to what has fallen more than
    # two and a half blocks (which lands on that, and sinks in the tick after), and a whole block to a falling block,
    # and to what walks on it while its feet are above it: an endermite, an armor stand in leather boots.
    drift = lambda r, h=1: tuple((x, y, z, snow) for x in range(-r, r + 1) for z in range(-r, r + 1) for y in range(h))
    boots = 'equipment:{feet:{id:"minecraft:leather_boots",count:1}}'

    def sn(name, kind, pos, motion=(0.0, 0.0, 0.0), **kw):
        S.append(Sc("block_snow_" + name, kind, pos, motion, **kw))

    sn("item_far", "item", (0.5, 5.0, 0.5), blocks=drift(1), ticks=120)
    sn("item_near", "item", (0.4, 2.2, 0.6), blocks=drift(1), ticks=120)
    sn("item_thrown", "item", (-2.5, 1.4, 0.5), (0.3, 0.2, 0.05), blocks=drift(1, 2), ticks=120)
    sn("item_deep", "item", (0.5, 6.0, 0.5), blocks=drift(1, 3), ticks=160)
    sn("tnt_far", "tnt", (0.5, 5.0, 0.5), blocks=drift(1), nbt=tnt, ticks=100)
    sn("tnt_near", "tnt", (0.5, 2.0, 0.5), blocks=drift(1), nbt=tnt, ticks=100)
    sn("falling_block", fb, (0.5, 4.0, 0.5), blocks=drift(1), ticks=40)
    sn("falling_block_edge", fb, (1.2, 3.0, 0.5), (0.05, 0.0, 0.0), blocks=drift(1), ticks=40)
    sn("stand_far", "armor_stand", (0.5, 5.0, 0.5), blocks=drift(1), ticks=120)
    sn("stand_near", "armor_stand", (0.5, 1.5, 0.5), blocks=drift(1), ticks=120)
    sn("stand_deep", "armor_stand", (0.5, 7.0, 0.5), blocks=drift(1, 3), ticks=120)
    sn("stand_walks_in", "armor_stand", (-2.2, 0.0, 0.5), (0.4, 0.0, 0.0), blocks=drift(1, 2), on_ground=True, ticks=80)
    sn("boots_on_top", "armor_stand", (0.5, 2.0, 0.5), blocks=drift(1), nbt=boots, ticks=60)
    sn("boots_far", "armor_stand", (0.5, 6.0, 0.5), blocks=drift(1), nbt=boots, ticks=80)
    sn("boots_across", "armor_stand", (-0.8, 1.0, 0.5), (0.3, 0.0, 0.0), blocks=drift(1), nbt=boots, on_ground=True, ticks=80)
    sn("boots_inside", "armor_stand", (0.5, 0.4, 0.5), blocks=drift(1), nbt=boots, ticks=80)
    sn("boots_step_up", "armor_stand", (-2.2, 0.0, 0.5), (0.4, 0.0, 0.0), blocks=drift(1), nbt=boots, on_ground=True, step_height=1.0, ticks=60)
    # (One that is in the snow climbs out of it - ClimbOnTopOfPowderSnowGoal, a brain's: not recorded.)
    sn("endermite_on_top", "endermite", (0.5, 1.6, 0.5), blocks=drift(1), nbt=still, ticks=60)
    sn("giant_far", "giant", (0.5, 5.0, 0.5), blocks=drift(3), nbt="PersistenceRequired:1b", ticks=80)

    # ------------------------------------------------------------------ cauldrons, to what is in them
    # (`--only '^block_cauldron_'` into physics_cauldrons.bin.) LayeredCauldronBlock / LavaCauldronBlock.entityInside,
    # of what meets the cauldron's shape with what it holds (getEntityInsideCollisionShape): water and snow put a fire
    # out - at the first level too, and not an empty one - lava lights one and burns; and what lies on the rim, or
    # stands on it, is in none of it. (The cauldron loses a level to what it puts out: a block's business.)
    def ca(name, kind, pos, block, motion=(0.0, 0.0, 0.0), **kw):
        S.append(Sc("block_cauldron_" + name, kind, pos, motion, blocks=((0, 0, 0, "minecraft:" + block),), **kw))

    burns = safe + ",Fire:300s"
    ca("stand_water_3", "armor_stand", (0.5, 2.0, 0.5), "water_cauldron[level=3]", nbt=burns, ticks=60)
    ca("stand_water_1", "armor_stand", (0.5, 2.0, 0.5), "water_cauldron[level=1]", nbt=burns, ticks=60)
    ca("stand_snow_2", "armor_stand", (0.5, 2.0, 0.5), "powder_snow_cauldron[level=2]", nbt=burns, ticks=60)
    ca("stand_empty", "armor_stand", (0.5, 2.0, 0.5), "cauldron", nbt=burns, ticks=60)
    ca("stand_rim_water", "armor_stand", (0.5, 2.0, 0.0), "water_cauldron[level=3]", nbt=burns, ticks=60)
    ca("stand_lava", "armor_stand", (0.5, 2.0, 0.5), "lava_cauldron", nbt=safe, ticks=80)
    ca("stand_rim_lava", "armor_stand", (0.5, 2.0, 0.0), "lava_cauldron", nbt=safe, ticks=60)
    ca("item_lava", "item", (0.5, 2.0, 0.5), "lava_cauldron", ticks=60)
    ca("item_thrown_lava", "item", (-1.5, 1.2, 0.5), "lava_cauldron", motion=(0.25, 0.25, 0.0), ticks=80)
    ca("item_rim_lava", "item", (0.5, 2.0, 0.06), "lava_cauldron", ticks=60)
    ca("item_water", "item", (0.4, 2.0, 0.6), "water_cauldron[level=2]", nbt="Fire:200s", ticks=60)
    ca("netherite_lava", "item", (0.5, 2.0, 0.5), "lava_cauldron", ticks=80, **netherite)
    ca("tnt_lava", "tnt", (0.5, 2.0, 0.5), "lava_cauldron", nbt=tnt, ticks=60)
    ca("giant_lava", "giant", (0.5, 2.0, 0.5), "lava_cauldron", nbt="PersistenceRequired:1b", ticks=60)   # (it stands on it)

    # ------------------------------------------------------------------ fire
    # (`--only '^block_fire_'` into physics_fire.bin.) BaseFireBlock.entityInside, of what has no life: an item
    # loses a point of its five for every block of fire it lies in, two for soul fire, and burns on behind one it
    # fell through; one that no fire hurts lies there; primed TNT does not mind. (What lives: the lot `hurt_`;
    # an orb, an arrow: theirs. The fires stand as they are set: `record` puts the rule that spreads them to 0.)
    def fi(name, kind, pos, motion=(0.0, 0.0, 0.0), **kw):
        S.append(Sc("block_fire_" + name, kind, pos, motion, **kw))

    fi("item", "item", (0.5, 2.0, 0.5), blocks=((0, 0, 0, fire),), ticks=40)
    fi("item_at_rest", "item", (0.5, 0.0, 0.5), blocks=((0, 0, 0, fire),), on_ground=True, ticks=40)
    fi("item_soul", "item", (0.5, 2.0, 0.5), floor="minecraft:soul_soil", blocks=((0, 0, 0, soul_fire),), ticks=40)
    fi("item_edge", "item", (1.0, 2.0, 0.5), blocks=((0, 0, 0, fire), (1, 0, 0, fire)), ticks=40)
    fi("item_through", "item", (0.5, 6.0, 0.5), ticks=140,
       blocks=((1, 2, 0, "minecraft:oak_planks"), (0, 2, 0, "minecraft:fire[east=true]")))
    fi("item_thrown_through", "item", (-2.5, 0.4, 0.5), (0.5, 0.2, 0.0), blocks=((0, 0, 0, fire),), ticks=140)
    fi("netherite", "item", (0.5, 2.0, 0.5), blocks=((0, 0, 0, fire),), ticks=60, **netherite)
    fi("netherite_at_rest", "item", (0.5, 0.0, 0.5), blocks=((0, 0, 0, fire),), on_ground=True, ticks=60, **netherite)
    fi("tnt", "tnt", (0.5, 2.0, 0.5), blocks=((0, 0, 0, fire),), nbt=tnt, ticks=60)

    # ------------------------------------------------------------------ experience orbs
    # (`--only '^orb_'` into physics_orbs.bin.) ExperienceOrb.tick: gravity of 0.03 unless it is in a block, a bounce
    # off the ground, the way up under water, the pull of a player within eight blocks. Each of another value, and
    # fewer than forty of them: orbs of one value whose ids are the same modulo forty merge, which is no physics.
    # What draws from its RandomSource is not recorded but for the tick an orb ends in: lava throws it about, and
    # one that is stuck in a block with nobody to follow is shot out of it.
    orb = "experience_orb"
    orbs = [0]

    def xp(name, pos, motion=(0.0, 0.0, 0.0), **kw):
        orbs[0] += 1
        kw["nbt"] = f"Value:{orbs[0]}s" + ("," + kw["nbt"] if kw.get("nbt") else "")
        S.append(Sc("orb_" + name, orb, pos, motion, **kw))

    xp("drop", (0.5, 3.0, 0.5), ticks=80)
    xp("drop_offcentre", (0.3, 2.7, 0.81), ticks=70)
    xp("drop_high", (0.5, 11.0, 0.5), (0.01, 0.0, 0.0), ticks=110)
    xp("rest", (0.5, 0.0, 0.5), ticks=40)
    xp("rest_moving", (0.2, 0.0, 0.5), (0.05, 0.0, 0.02), ticks=60)
    xp("throw", (-2.2, 0.5, 0.3), (0.25, 0.2, 0.1), ticks=110)
    xp("throw_negative", (2.1, 0.75, 0.6), (-0.21, 0.33, -0.17), ticks=110)
    xp("throw_steep", (0.5, 0.1, 0.5), (0.02, 0.9, -0.03), ticks=110)
    xp("hop", (0.5, 0.0, 0.5), (0.13, 0.4, -0.06), ticks=90)          # as one is made: up to 0.4 up, 0.2 sideways
    xp("no_gravity", (0.5, 2.0, 0.5), (0.1, 0.05, 0.02), nbt="NoGravity:1b", ticks=80)
    xp("slide_ice", (-2.5, 0.0, 0.5), (0.3, 0.0, 0.05), floor=ice, ticks=120)
    xp("slime", (0.5, 4.0, 0.5), (0.02, 0.0, 0.0), floor="minecraft:slime_block", ticks=160)
    xp("soul_sand", (-1.5, 1.5, 0.5), (0.12, 0.0, 0.04), floor="minecraft:soul_sand", ticks=90)
    xp("honey_side", (1.2, 3.5, 0.5), blocks=column(0, 0, 0, 2, "minecraft:honey_block"), ticks=80)
    xp("wall", (0.5, 0.2, 0.5), (0.4, 0.3, 0.05), blocks=column(2, 0, 0, 2, stone), ticks=80)
    xp("ceiling", (0.5, 0.3, 0.5), (0.01, 0.6, 0.0), blocks=((0, 2, 0, stone),), ticks=70)
    xp("edge", (0.3, 1.0, 0.5), (0.45, 0.0, 0.0), blocks=((0, 0, 0, stone),), ticks=90)
    xp("onto_slab", (0.4, 3.0, 0.6), blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),), ticks=70)
    xp("into_stairs", (-1.4, 0.35, 0.45), (0.22, 0.12, 0.01), blocks=((0, 0, 0, "minecraft:oak_stairs[facing=east,half=bottom]"),),
       ticks=80)
    xp("cobweb", (0.5, 4.0, 0.5), (0.05, 0.0, 0.02), blocks=((0, 1, 0, "minecraft:cobweb"), (0, 2, 0, "minecraft:cobweb")), ticks=160)
    xp("floor_removed", (0.5, 0.0, 0.5), blocks=under, ticks=90, events=((30, 0, -1, 0, "minecraft:air"),))
    # ...in water it rises while its eyes are under (0.425 over its feet), and a current carries it
    xp("fluid_pool_drop", (0.5, 4.0, 0.5), blocks=pool(1, 2), ticks=140)
    xp("fluid_pool_bottom", (0.3, 0.0, 0.6), blocks=pool(1, 2), ticks=120)
    xp("fluid_pool_thrown", (-0.5, 0.8, 0.5), (0.3, 0.1, 0.12), blocks=pool(1, 2), ticks=120)
    xp("fluid_channel", (-1.5, 0.3, 0.5), blocks=channel(), ticks=160)
    xp("fluid_shaft", (0.5, 5.5, 0.5), blocks=shaft(4), ticks=120)
    xp("fluid_water_comes_and_goes", (0.5, 0.0, 0.5), blocks=cell, ticks=140, events=((30, 0, 0, 0, W), (90, 0, 0, 0, "minecraft:air")))
    # ...and burns: five points of health, one a second on fire
    xp("fire", (0.5, 2.0, 0.5), nbt="Fire:50s", ticks=80)
    xp("fire_dies", (0.5, 2.0, 0.5), nbt="Fire:130s", ticks=130)
    xp("fluid_fire_into_water", (0.5, 3.0, 0.5), nbt="Fire:200s", blocks=pool(1, 2), ticks=80)
    # ...and in a block of fire: a point a tick
    xp("fluid_fire_block", (0.5, 2.0, 0.5), blocks=((0, 0, 0, "minecraft:fire"),), ticks=40)
    # (No lava: an orb whose feet are in a block of it is thrown about by chance every tick - before it is deep enough
    # to be hurt, where it came from above: recorded, it hopped out of the pool unharmed.)
    # ...and is drawn to a player within eight blocks - the bot, on the world's own ground - for as long as it stays
    # that near: where it would touch the bot it is taken, in a tick of the bot's own, and the recording of it
    # ends a little before (`emit`).
    bx, by, bz = int(BOT_AT[0] - 0.5), int(BOT_AT[1]), int(BOT_AT[2] - 0.5)
    near = dict(at=(bx, by, bz), floor=None)

    def follow(name, pos, motion=(0.0, 0.0, 0.0), **kw):
        xp("follow_" + name, pos, motion, **near, **kw)

    follow("ground", (5.5, 0.0, 0.5), ticks=200)
    follow("ground_diagonal", (-3.5, 0.0, -4.5), ticks=200)
    follow("air", (4.5, 5.0, 2.5), ticks=120)
    follow("thrown_past", (-5.5, 1.0, 3.5), (0.3, 0.3, -0.25), ticks=200)
    follow("edge_of_reach", (0.5, 0.0, 8.4), (0.0, 0.0, -0.12), ticks=200)       # outside eight blocks, sliding in
    follow("leaves", (0.5, 0.0, -6.5), (0.0, 0.5, -0.6), ticks=200)               # thrown out of reach: followed no more
    follow("outside", (-8.5, 0.0, 0.5), ticks=40)
    follow("above", (1.5, 7.2, 0.5), ticks=120)

    # ------------------------------------------------------------------ what flies
    # (`--only '^shot_'` into physics_shots.bin.) An arrow, and what is thrown - a snowball and, another in a column
    # of bubbles, a pearl; an egg flies as a snowball does and is left out (one in eight leaves a chicken behind).
    # Nothing but what it hits stops one (it does not move as other entities do: it is put where its way ends), so
    # every plot has what ends the flight inside it. Nobody threw them: the pearl is gone where it lands. What is
    # thrown is gone where it hits (None in the recording, from that tick on); an arrow stays in what it hit, falls
    # when that is gone, and is recorded with whether it is in the ground, how long it shakes and has been there.
    # Not recorded: what draws from a RandomSource and shows - there is none of it (an arrow that falls out of a
    # block draws three numbers and multiplies nothing by them).
    arrow, ball, pearl = "arrow", "snowball", "ender_pearl"
    wall_e = column(3, -1, 0, 4, stone) + column(3, 0, 0, 4, stone) + column(3, 1, 0, 4, stone)
    wall_w = column(-3, -1, 0, 4, stone) + column(-3, 0, 0, 4, stone) + column(-3, 1, 0, 4, stone)
    wall_s = column(-1, 3, 0, 4, stone) + column(0, 3, 0, 4, stone) + column(1, 3, 0, 4, stone)

    def sh(name, kind, pos, motion=(0.0, 0.0, 0.0), **kw):
        S.append(Sc("shot_" + name, kind, pos, motion, **kw))

    sh("arrow_drop", arrow, (0.5, 4.0, 0.5), ticks=60)
    sh("arrow_drop_offcentre", arrow, (0.31, 2.7, 0.83), (0.01, 0.0, -0.02), ticks=60)
    sh("arrow_lob", arrow, (-2.5, 0.5, 0.3), (0.35, 0.45, 0.1), ticks=70)
    sh("arrow_lob_negative", arrow, (2.4, 0.75, 0.6), (-0.31, 0.5, -0.07), ticks=70)
    sh("arrow_steep", arrow, (0.5, 0.1, 0.5), (0.02, 0.7, -0.03), ticks=80)
    sh("arrow_fast_wall", arrow, (-2.5, 1.2, 0.5), (2.9, 0.1, 0.2), blocks=wall_e, ticks=40)
    sh("arrow_fast_wall_negative", arrow, (2.5, 1.0, 0.7), (-2.6, 0.3, -0.25), blocks=wall_w, ticks=40)
    sh("arrow_dispensed", arrow, (-2.5, 1.5, 0.5), (1.1, 0.0, 0.0), blocks=wall_e, ticks=40)     # as fast as a dispenser shoots
    sh("arrow_south", arrow, (0.4, 1.3, -2.5), (0.03, 0.2, 1.3), blocks=wall_s, ticks=40)
    sh("arrow_fast_down", arrow, (0.5, 8.0, 0.5), (0.1, -2.5, 0.05), ticks=40)
    sh("arrow_ceiling", arrow, (0.5, 0.2, 0.5), (0.02, 1.2, 0.01), blocks=((0, 3, 0, stone),), ticks=90,
       events=((30, 0, 3, 0, "minecraft:air"),))                                               # ...and falls out of it
    sh("arrow_block_removed", arrow, (0.5, 3.0, 0.5), blocks=((0, 0, 0, stone),), ticks=80, events=((25, 0, 0, 0, "minecraft:air"),))
    sh("arrow_block_replaced", arrow, (0.5, 3.0, 0.5), blocks=((0, 0, 0, stone),), ticks=60, events=((25, 0, 0, 0, ice),))
    sh("arrow_in_block", arrow, (0.5, 0.5, 0.5), (0.3, 0.0, 0.0), blocks=((0, 0, 0, stone),), ticks=40)
    sh("arrow_in_slab_top", arrow, (0.5, 0.75, 0.5), (0.0, 0.3, 0.0), blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),), ticks=50)
    sh("arrow_slab", arrow, (0.4, 3.0, 0.6), blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),), ticks=50)
    sh("arrow_stairs", arrow, (-1.4, 0.35, 0.45), (0.42, 0.12, 0.01), blocks=((0, 0, 0, "minecraft:oak_stairs[facing=east,half=bottom]"),),
       ticks=50)
    sh("arrow_fence", arrow, (-1.5, 1.2, 0.5), (0.3, 0.2, 0.0), blocks=((0, 0, 0, "minecraft:oak_fence"),), ticks=50)
    sh("arrow_wall", arrow, (-1.5, 1.1, 0.45), (0.5, 0.15, 0.01), blocks=((0, 0, 0, "minecraft:cobblestone_wall"),), ticks=50)
    sh("arrow_pane", arrow, (0.5, 0.6, -1.5), (0.0, 0.1, 0.6), blocks=((0, 0, 0, "minecraft:glass_pane[east=true,west=true]"),), ticks=50)
    sh("arrow_graze", arrow, (1.0001, 1.5, -2.5), (0.0, 0.1, 0.45), blocks=((0, 1, 0, stone),), ticks=50)
    sh("arrow_corner", arrow, (-1.5, 0.6, -1.5), (0.5, 0.05, 0.5), blocks=((0, 0, 1, stone), (1, 0, 0, stone)), ticks=50)
    sh("arrow_no_gravity", arrow, (-2.5, 1.0, 0.5), (0.2, 0.05, 0.1), blocks=wall_e, nbt="NoGravity:1b", ticks=60)
    sh("arrow_cobweb", arrow, (0.5, 4.0, 0.5), (0.05, 0.0, 0.02), blocks=((0, 1, 0, "minecraft:cobweb"), (0, 2, 0, "minecraft:cobweb")),
       ticks=60)
    sh("arrow_honey", arrow, (1.3, 3.5, 0.5), blocks=column(0, 0, 0, 2, "minecraft:honey_block"), ticks=60)
    sh("arrow_powder_snow", arrow, (0.5, 4.0, 0.5), (0.02, 0.0, 0.0), blocks=drift(1, 2), ticks=60)
    sh("arrow_scaffolding", arrow, (-2.5, 0.5, 0.5), (0.5, 0.15, 0.0), blocks=((0, 0, 0, "minecraft:scaffolding"),), ticks=50)
    sh("arrow_scaffolding_above", arrow, (0.5, 3.0, 0.5), blocks=((0, 0, 0, "minecraft:scaffolding"),), ticks=50)
    sh("arrow_crossing", arrow, (-2.5, 0.5, 0.5), (0.4, 0.4, 0.0), extra=(((2.5, 0.5, 0.5), (-0.4, 0.4, 0.0)),), ticks=60)
    sh("arrow_fire", arrow, (-2.5, 0.5, 0.3), (0.2, 0.6, 0.05), nbt="Fire:130s", ticks=120)       # it burns down as it flies, not in the ground
    sh("arrow_fluid_pool", arrow, (0.5, 4.0, 0.5), blocks=pool(1, 3), ticks=120)
    sh("arrow_fluid_pool_thrown", arrow, (-2.5, 3.6, 0.5), (0.8, 0.2, 0.1), blocks=pool(1, 3), ticks=120)
    sh("arrow_fluid_shallow", arrow, (-1.8, 0.6, 0.4), (0.9, 0.0, 0.02), blocks=channel() + wall_e, ticks=80)
    sh("arrow_fluid_in_wall", arrow, (-2.2, 0.6, 0.4), (0.9, 0.0, 0.05), blocks=channel(), ticks=40)   # it begins in the channel's end
    sh("arrow_fluid_channel", arrow, (-1.5, 1.5, 0.5), blocks=channel(), ticks=120)            # a current carries what flies
    sh("arrow_fluid_fire_out", arrow, (0.5, 5.0, 0.5), blocks=pool(1, 3), nbt="Fire:200s", ticks=120)
    # (a block of fire lights what flies through it, and what sticks in the ground under it)
    sh("arrow_fluid_fire_block", arrow, (-2.5, 0.6, 0.5), (0.5, 0.1, 0.0), blocks=((0, 0, 0, "minecraft:fire"),), ticks=60)
    sh("arrow_fluid_fire_block_into", arrow, (0.5, 4.0, 0.5), blocks=((0, 0, 0, "minecraft:fire"),), ticks=60)
    sh("arrow_fluid_lava", arrow, (0.5, 4.0, 0.5), blocks=pool(1, 2, L), ticks=120)
    sh("arrow_fluid_bubbles_up", arrow, (0.5, 5.0, 0.5), blocks=pool(1, 3, up), floor=sand, ticks=160)
    sh("arrow_fluid_bubbles_down", arrow, (0.4, 5.0, 0.6), blocks=pool(1, 3, down), floor=hot, ticks=100)
    sh("arrow_fluid_bubbles_thrown", arrow, (-2.5, 3.5, 0.5), (0.6, 0.2, 0.05), blocks=pool(1, 3, up), floor=sand, ticks=160)
    sh("spectral_lob", "spectral_arrow", (-2.5, 0.5, 0.3), (0.3, 0.5, 0.12), ticks=70)
    sh("ball_drop", ball, (0.5, 4.0, 0.5), ticks=40)
    sh("ball_lob", ball, (-2.5, 0.5, 0.3), (0.35, 0.45, 0.1), ticks=60)
    sh("ball_lob_negative", ball, (2.4, 0.75, 0.6), (-0.31, 0.5, -0.07), ticks=60)
    sh("ball_thrown", ball, (-2.5, 1.5, 0.5), (1.4, 0.3, 0.1), blocks=wall_e, ticks=30)           # as fast as a hand throws
    sh("ball_dispensed", ball, (2.5, 1.5, 0.4), (-1.1, 0.0, 0.02), blocks=wall_w, ticks=30)
    sh("ball_ceiling", ball, (0.5, 0.2, 0.5), (0.02, 0.9, 0.01), blocks=((0, 3, 0, stone),), ticks=30)
    sh("ball_no_gravity", ball, (-2.5, 1.0, 0.5), (0.2, 0.05, 0.1), blocks=wall_e, nbt="NoGravity:1b", ticks=60)
    sh("ball_slab", ball, (0.4, 3.0, 0.6), blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),), ticks=40)
    sh("ball_fence", ball, (-1.5, 1.2, 0.5), (0.3, 0.2, 0.0), blocks=((0, 0, 0, "minecraft:oak_fence"),), ticks=40)
    sh("ball_graze", ball, (1.0001, 1.5, -2.5), (0.0, 0.1, 0.45), blocks=((0, 1, 0, stone),), ticks=40)
    sh("ball_cobweb", ball, (0.5, 4.0, 0.5), (0.05, 0.0, 0.02), blocks=((0, 1, 0, "minecraft:cobweb"), (0, 2, 0, "minecraft:cobweb")),
       ticks=60)
    sh("ball_honey", ball, (1.2, 3.5, 0.5), blocks=column(0, 0, 0, 2, "minecraft:honey_block"), ticks=60)
    sh("ball_powder_snow", ball, (0.5, 4.0, 0.5), (0.02, 0.0, 0.0), blocks=drift(1, 2), ticks=60)
    sh("ball_fire", ball, (-2.5, 0.5, 0.3), (0.2, 0.6, 0.05), nbt="Fire:50s", ticks=80)
    sh("ball_fluid_pool", ball, (0.5, 4.0, 0.5), blocks=pool(1, 3), ticks=120)
    sh("ball_fluid_pool_thrown", ball, (-2.5, 3.6, 0.5), (0.8, 0.2, 0.1), blocks=pool(1, 3), ticks=120)
    sh("ball_fluid_channel", ball, (-1.5, 1.5, 0.5), blocks=channel(), ticks=80)
    sh("ball_fluid_lava", ball, (0.5, 4.0, 0.5), blocks=pool(1, 2, L), ticks=80)
    sh("ball_fluid_bubbles_up", ball, (0.5, 5.0, 0.5), blocks=pool(1, 3, up), floor=sand, ticks=160)
    sh("ball_fluid_bubbles_inside", ball, (0.4, 1.2, 0.6), blocks=pool(1, 4, up), floor=sand, ticks=120)   # in one as it appears
    sh("ball_fluid_bubbles_top", ball, (0.5, 2.9, 0.5), (0.0, 0.2, 0.0), blocks=pool(1, 3, up), floor=sand, ticks=120)
    sh("ball_fluid_bubbles_down", ball, (0.4, 5.0, 0.6), blocks=pool(1, 3, down), floor=hot, ticks=100)
    sh("ball_fluid_bubbles_lid", ball, (0.4, 0.5, 0.5), blocks=pool(1, 3, up) + lid(1, 3), floor=sand, ticks=100)
    sh("pearl_lob", pearl, (-2.5, 0.5, 0.3), (0.35, 0.45, 0.1), ticks=60)
    sh("pearl_thrown", pearl, (-2.5, 1.5, 0.5), (1.4, 0.3, 0.1), blocks=wall_e, ticks=30)
    sh("pearl_fluid_pool", pearl, (0.5, 4.0, 0.5), blocks=pool(1, 3), ticks=120)
    sh("pearl_fluid_bubbles_up", pearl, (0.5, 5.0, 0.5), blocks=pool(1, 3, up), floor=sand, ticks=160)
    sh("pearl_fluid_bubbles_inside", pearl, (0.4, 1.2, 0.6), blocks=pool(1, 4, up), floor=sand, ticks=120)
    sh("pearl_fluid_bubbles_down", pearl, (0.4, 5.0, 0.6), blocks=pool(1, 3, down), floor=hot, ticks=100)
    # A potion that is thrown (of nothing: its stack is its class's own) falls faster, and a bottle o' enchanting faster still.
    splash, lingering, bottle = "splash_potion", "lingering_potion", "experience_bottle"
    sh("splash_drop", splash, (0.5, 4.0, 0.5), ticks=40)
    sh("splash_lob", splash, (-2.5, 0.5, 0.3), (0.35, 0.45, 0.1), ticks=60)
    sh("splash_lob_negative", splash, (2.4, 0.75, 0.6), (-0.31, 0.5, -0.07), ticks=60)
    sh("splash_dispensed", splash, (-2.5, 1.5, 0.5), (1.375, 0.0, 0.02), blocks=wall_e, ticks=30)
    sh("splash_fluid_pool", splash, (0.5, 4.0, 0.5), blocks=pool(1, 3), ticks=120)
    sh("splash_fluid_bubbles_up", splash, (0.5, 5.0, 0.5), blocks=pool(1, 3, up), floor=sand, ticks=160)
    sh("lingering_lob", lingering, (-2.5, 0.5, 0.3), (0.3, 0.5, 0.12), ticks=60)
    sh("bottle_drop", bottle, (0.5, 4.0, 0.5), ticks=40)
    sh("bottle_lob", bottle, (-2.5, 0.5, 0.3), (0.35, 0.6, 0.1), ticks=60)
    sh("bottle_lob_negative", bottle, (2.4, 0.75, 0.6), (-0.31, 0.55, -0.07), ticks=60)
    sh("bottle_fluid_pool", bottle, (0.5, 4.0, 0.5), blocks=pool(1, 3), ticks=120)

    # ------------------------------------------------------------------ firework rockets
    # (`--only '^rocket_'` into physics_rockets.bin.) With no star in it, a rocket goes off at nothing that lives alone: a block
    # it hits is a block it goes along. It goes up by itself, faster every tick; what was shot at an angle (named shot_) flies
    # as fast as it did. It moves as anything does - Entity.move -, whatever that leaves of its velocity.
    def rk(name, pos, motion=(0.0, 0.0, 0.0), **kw):
        kw["nbt"] = "LifeTime:1000" + (",ShotAtAngle:1b" if name.startswith("shot_") else "") + ("," + kw["nbt"] if "nbt" in kw else "")
        S.append(Sc("rocket_" + name, "firework_rocket", pos, motion, **kw))

    rk("up", (0.5, 0.0, 0.5), ticks=14)
    rk("slant", (-1.5, 0.2, 0.3), (0.02, 0.05, 0.01), ticks=14)
    rk("slant_negative", (1.4, 0.2, 0.7), (-0.017, 0.05, -0.023), ticks=14)
    rk("ceiling", (0.4, 0.2, 0.6), (0.004, 0.05, -0.003), blocks=tuple((x, 3, z, stone) for x in range(-2, 3) for z in range(-2, 3)), ticks=26)
    rk("wall", (1.5, 0.2, 0.5), (0.12, 0.0, 0.01), blocks=wall_e, ticks=20)
    rk("wall_negative", (-1.4, 0.2, 0.7), (-0.15, 0.0, -0.02), blocks=wall_w, ticks=20)
    rk("falling", (0.5, 6.0, 0.5), (0.05, -0.9, 0.02), ticks=30)
    rk("cobweb", (0.5, 0.0, 0.5), (0.01, 0.05, 0.0), blocks=((0, 1, 0, "minecraft:cobweb"), (0, 2, 0, "minecraft:cobweb")), ticks=26)
    rk("no_gravity", (0.5, 0.0, 0.5), (0.02, 0.05, 0.0), nbt="NoGravity:1b", ticks=14)       # (it has none to lose)
    rk("fire", (0.5, 0.0, 0.5), (0.01, 0.05, 0.0), nbt="Fire:10s", ticks=14)
    rk("shot_flat", (-2.5, 1.2, 0.5), (0.8, 0.02, 0.05), blocks=wall_e, ticks=20)
    rk("shot_fast", (-2.5, 1.2, 0.3), (1.6, -0.05, 0.1), blocks=wall_e, ticks=20)
    rk("shot_down", (-2.0, 1.5, 0.5), (0.1, -0.5, 0.02), ticks=30)                            # along the ground
    rk("shot_down_ice", (-2.0, 1.5, 0.5), (0.1, -0.5, 0.02), floor=ice, ticks=30)
    rk("shot_down_slime", (0.5, 2.5, 0.5), (0.02, -0.5, 0.01), floor="minecraft:slime_block", ticks=30)
    rk("shot_down_soul_sand", (-2.0, 1.5, 0.5), (0.1, -0.3, 0.02), floor="minecraft:soul_sand", ticks=30)
    rk("shot_slab", (-1.5, 0.3, 0.5), (0.2, -0.02, 0.0), blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),), ticks=20)
    rk("shot_stairs", (-1.4, 0.35, 0.45), (0.3, 0.02, 0.01), blocks=((0, 0, 0, "minecraft:oak_stairs[facing=east,half=bottom]"),), ticks=20)
    rk("shot_fence", (-1.5, 1.2, 0.5), (0.3, 0.0, 0.02), blocks=((0, 1, 0, "minecraft:oak_fence"),), ticks=20)
    rk("shot_graze", (1.0001, 1.5, -2.5), (0.0, 0.0, 0.35), blocks=((0, 1, 0, stone),), ticks=16)
    rk("shot_corner", (-1.5, 0.6, -1.5), (0.4, 0.0, 0.4), blocks=((0, 0, 1, stone), (1, 0, 0, stone)), ticks=20)
    rk("shot_honey", (1.3, 3.5, 0.5), (-0.02, -0.3, 0.0), blocks=column(0, 0, 0, 2, "minecraft:honey_block"), ticks=30)
    rk("shot_cobweb", (-2.5, 1.5, 0.5), (0.4, 0.0, 0.0), blocks=((0, 1, 0, "minecraft:cobweb"),), ticks=40)
    rk("shot_powder_snow", (0.5, 4.0, 0.5), (0.0, -0.4, 0.0), blocks=drift(1, 2), ticks=40)
    rk("shot_wall_goes", (-1.5, 1.2, 0.5), (0.5, 0.0, 0.0), blocks=wall_e, ticks=20, events=tuple((10, 3, y, 0, "minecraft:air") for y in range(5)))
    rk("fluid_pool", (0.5, 0.2, 0.5), (0.01, 0.0, 0.0), blocks=pool(1, 3), ticks=16)
    rk("fluid_channel", (-1.5, 0.2, 0.5), blocks=channel(), ticks=16)
    rk("fluid_lava", (0.5, 0.2, 0.5), blocks=pool(1, 2, L), ticks=16)
    rk("fluid_bubbles_up", (0.5, 0.2, 0.5), blocks=pool(1, 3, up), floor=sand, ticks=14)
    rk("fluid_bubbles_down", (0.4, 2.0, 0.6), blocks=pool(1, 3, down), floor=hot, ticks=18)
    rk("shot_fluid_pool", (-0.5, 4.0, 0.5), (0.05, -0.3, 0.02), blocks=pool(1, 3), ticks=40)
    rk("shot_fluid_fire_block", (-2.5, 0.3, 0.5), (0.3, 0.0, 0.0), blocks=((0, 0, 0, "minecraft:fire"),), ticks=16)
    rk("shot_fluid_fire_out", (0.5, 4.5, 0.5), (0.0, -0.3, 0.0), blocks=pool(1, 3), nbt="Fire:200s", ticks=40)

    # ------------------------------------------------------------------ boats
    # (`--only '^boat_'` into physics_boats.bin, which tests/unit/boat_test.cpp replays.) One in a plot, with nobody in it: it
    # floats, slides and falls by itself. Each stays in its own plot - a kerb stands about what slides -, for one that met another
    # would push it.
    def bo(name, pos, motion=(0.0, 0.0, 0.0), kind="oak_boat", **kw):
        S.append(Sc("boat_" + name, kind, pos, motion, **kw))

    kerb = tuple((x, 0, z, stone) for x in range(-3, 4) for z in range(-3, 4) if max(abs(x), abs(z)) == 3)
    on_water = 1.0 + 0.8888889 - 0.35      # in a pool two deep, nearly as it comes to lie
    # ---- on land
    bo("drop", (0.5, 3.0, 0.5), ticks=50)
    bo("drop_offcentre", (0.31, 2.7, 0.83), (0.01, 0.0, -0.02), ticks=50)
    bo("drop_fast", (0.5, 9.0, 0.5), (0.0, -1.3, 0.0), ticks=40)
    bo("still", (0.5, 0.0, 0.5), ticks=12)
    for block in (stone, ice, "minecraft:packed_ice", "minecraft:blue_ice", "minecraft:slime_block", "minecraft:soul_sand",
                  "minecraft:honey_block", "minecraft:mud"):
        name = block.split(":")[1]
        bo("slide_" + name, (-1.2, 0.0, 0.3), (0.31, 0.0, 0.07), blocks=kerb, floor=block, ticks=90)
    bo("slide_two_grounds", (-1.2, 0.0, 0.5), (0.3, 0.0, 0.02), floor=ice, ticks=90,        # (the mean of what it lies on)
       blocks=kerb + tuple((x, -1, z, stone) for x in range(-3, 4) for z in range(-3, 1)))
    bo("slide_on_carpet", (-1.2, 0.0625, 0.5), (0.3, 0.0, 0.0), ticks=50,
       blocks=kerb + tuple((x, 0, z, "minecraft:white_carpet") for x in range(-2, 3) for z in range(-2, 3)), floor=ice)
    bo("against_a_wall", (-0.3, 0.0, 0.5), (0.5, 0.0, 0.05), blocks=wall_e, floor=ice, ticks=30)
    bo("against_a_slab", (-1.0, 0.0, 0.5), (0.4, 0.0, 0.0), blocks=kerb + ((1, 0, 0, "minecraft:stone_slab[type=bottom]"),), ticks=30)
    bo("on_a_slab", (0.5, 2.0, 0.5), blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),), ticks=40)
    bo("on_stairs", (0.5, 2.0, 0.5), (0.03, 0.0, 0.0), blocks=((0, 0, 0, "minecraft:oak_stairs[facing=east,half=bottom]"),), ticks=60)
    bo("on_a_fence", (0.5, 3.0, 0.5), blocks=((0, 0, 0, "minecraft:oak_fence"),), ticks=50)
    bo("on_a_corner", (1.0, 3.0, 1.0), blocks=((0, 0, 0, stone),), ticks=60)
    bo("off_an_edge", (0.2, 1.0, 0.5), (0.2, 0.0, 0.0), blocks=kerb + ((0, 0, 0, ice), (-1, 0, 0, ice)), ticks=70)
    bo("slime_drop", (0.5, 5.0, 0.5), (0.01, 0.0, 0.0), floor="minecraft:slime_block", blocks=kerb, ticks=160)
    bo("slime_ceiling", (0.5, 0.4, 0.5), (0.0, 0.9, 0.0), blocks=((0, 3, 0, "minecraft:slime_block"),), ticks=60)
    bo("honey_wall", (0.31, 6.0, 0.5), (0.1, 0.0, 0.0), blocks=column(2, 0, 0, 7, "minecraft:honey_block"), ticks=90)
    bo("cobweb", (0.5, 3.0, 0.5), blocks=((0, 1, 0, "minecraft:cobweb"),), ticks=120)
    bo("powder_snow", (0.5, 2.0, 0.5), blocks=((0, 0, 0, "minecraft:powder_snow"), (1, 0, 0, "minecraft:powder_snow")), ticks=60)
    bo("powder_snow_fast", (0.5, 9.0, 0.5), (0.0, -0.5, 0.0), ticks=50,
       blocks=tuple((x, 0, z, "minecraft:powder_snow") for x in range(-1, 2) for z in range(-1, 2)))
    bo("ground_goes", (0.5, 0.0, 0.5), blocks=tuple((x, -4, z, stone) for x in range(-2, 3) for z in range(-2, 3)), ticks=60,
       events=tuple((20, x, -1, z, "minecraft:air") for x in range(-1, 2) for z in range(-1, 2)))
    bo("no_gravity", (-0.8, 3.0, 0.5), (0.1, 0.02, 0.01), nbt="NoGravity:1b", ticks=60)
    bo("cactus", (0.1, 0.0, 0.5), (0.3, 0.0, 0.0), blocks=((1, 0, 0, "minecraft:cactus strict"),), ticks=20)        # it breaks
    bo("burning", (0.5, 0.0, 0.5), nbt="Fire:70s", ticks=80)
    bo("in_fire", (0.5, 1.5, 0.5), blocks=((0, 0, 0, "minecraft:fire"),), floor="minecraft:netherrack", ticks=30)
    bo("lily_pads_on_stone", (0.5, 2.0, 0.5), blocks=tuple((x, 0, 0, "minecraft:lily_pad strict") for x in (-1, 0, 1)), ticks=40)
    bo("raft_drop", (0.5, 3.0, 0.5), kind="bamboo_raft", ticks=40)
    # ---- on water and in it
    calm = pool(2, 2)
    bo("fluid_drop", (0.5, 5.0, 0.5), blocks=calm, ticks=110)
    bo("fluid_drop_low", (0.4, 2.6, 0.6), blocks=calm, ticks=90)
    bo("fluid_drop_fast", (0.5, 9.0, 0.5), (0.0, -1.2, 0.0), blocks=pool(2, 3), ticks=110)         # (out of the air into the deep of it)
    bo("fluid_drop_through", (0.5, 9.0, 0.5), (0.0, -2.9, 0.0), blocks=pool(2, 3), ticks=110)
    bo("fluid_drop_one_deep", (0.5, 4.0, 0.5), (0.0, -0.8, 0.0), blocks=pool(2, 1), ticks=90)
    bo("fluid_afloat", (0.5, on_water, 0.5), blocks=calm, ticks=100)
    bo("fluid_afloat_slides", (-0.4, on_water, 0.3), (0.3, 0.0, 0.06), blocks=calm, ticks=100)
    bo("fluid_chest_boat", (-0.4, on_water, 0.3), (-0.2, 0.0, 0.1), "oak_chest_boat", blocks=calm, ticks=60)
    bo("fluid_afloat_no_gravity", (0.5, on_water, 0.5), blocks=calm, nbt="NoGravity:1b", ticks=80)
    bo("fluid_deep", (0.5, 0.3, 0.5), blocks=pool(2, 3), ticks=200)                                  # (it goes down, and stays there)
    bo("fluid_deep_slides", (-0.4, 0.8, 0.5), (0.3, 0.1, 0.05), blocks=pool(2, 3), ticks=120)
    bo("fluid_off_the_shore", (-1.8, 1.0, 0.5), (0.35, 0.0, 0.0), blocks=pool(2, 1), ticks=80)
    bo("fluid_against_the_shore", (0.2, 0.6, 0.5), (0.4, 0.0, 0.0), blocks=pool(2, 1), ticks=80)
    bo("fluid_under_a_lid", (0.5, 1.2, 0.5), blocks=calm + lid(2, 2), ticks=80)
    bo("fluid_lid_over_the_air", (0.5, 3.5, 0.5), (0.0, -1.1, 0.0), ticks=80,                         # (no room to be put on top)
       blocks=pool(2, 3) + tuple((x, 3, 0, "minecraft:stone_slab[type=bottom]") for x in (-2, 2)))
    stream = (tuple((x, 0, z, stone) for x in range(-3, 4) for z in range(-3, 4) if abs(z) >= 2 or abs(x) == 3) +
              tuple((-2 + i, 0, z, f"{W}[level={i}]") for i in range(5) for z in (-1, 0, 1)))
    bo("fluid_stream", (-1.3, 0.7, 0.5), blocks=stream, ticks=140)
    bo("fluid_stream_upstream", (1.6, 0.6, 0.5), (-0.4, 0.0, 0.0), blocks=stream, ticks=120)
    bo("fluid_room", (1.2, 0.6, -0.4), blocks=room(), ticks=120)
    falls = pool(1, 3, f"{W}[level=8]") + tuple((x, 3, z, W) for x in (-1, 0, 1) for z in (-1, 0, 1)) + tuple(
        (x, 3, z, stone) for x in range(-2, 3) for z in range(-2, 3) if max(abs(x), abs(z)) == 2)
    bo("fluid_falls", (0.5, 1.4, 0.5), blocks=falls, ticks=120)
    bo("fluid_falls_from_above", (0.5, 6.0, 0.5), blocks=falls, ticks=120)
    bo("fluid_fire_out", (0.5, 4.0, 0.5), blocks=calm, nbt="Fire:200s", ticks=60)
    bo("fluid_lava", (0.5, 3.0, 0.5), blocks=pool(2, 1, L), ticks=40)                                 # it burns, and breaks
    # ---- over a column of bubbles: three seconds, and it is thrown up, or goes down
    bo("fluid_bubbles_up", (0.5, 3.4, 0.5), blocks=pool(2, 3, up), floor=sand, ticks=180)
    bo("fluid_bubbles_down", (0.4, 3.4, 0.6), blocks=pool(2, 3, down), floor=hot, ticks=180)
    bo("fluid_bubbles_inside", (0.5, 0.4, 0.5), blocks=pool(2, 4, up), floor=sand, ticks=140)
    bo("fluid_bubbles_inside_down", (0.5, 1.4, 0.5), blocks=pool(2, 4, down), floor=hot, ticks=140)
    bo("fluid_bubbles_one", (0.5, 2.9, 0.5), ticks=140,                                                # (one column under a part of it)
       blocks=tuple(b for b in calm if not (b[0] == 0 and b[2] == 0)) + ((0, 0, 0, up), (0, 1, 0, up), (0, -1, 0, sand)))

    # ------------------------------------------------------------------ carts
    # (`--only '^cart_'` into physics_carts.bin, which tests/unit/minecart_test.cpp replays - and which says there what a tag
    # here says: what one carries, who sits in it, its fuel.) Every block is set as it is written ("strict": no rail turns to
    # another, or goes off for want of a signal), so that what is recorded is the run and nothing of the redstone. A second cart
    # in a plot is `extra`: the later one, of the same kind. Who sits in one is a pig without a mind.
    def ca(name, pos, motion=(0.0, 0.0, 0.0), kind="minecart", blocks=(), **kw):
        S.append(Sc("cart_" + name, kind, pos, motion, blocks=tuple((x, y, z, b.removesuffix(" strict") + " strict")
                                                                    for x, y, z, b in blocks), **kw))

    ew, ns = "minecraft:rail[shape=east_west]", "minecraft:rail[shape=north_south]"

    def rails(*spots):
        return tuple(spots)

    def line(x0, x1, state=ew, y=0, z=0):
        return rails(*((x, y, z, state) for x in range(x0, x1 + 1)))

    def powered(on, shape="east_west", kind="powered_rail"):
        return f"minecraft:{kind}[shape={shape},powered={'true' if on else 'false'}]"

    pig = 'Passengers:[{id:"minecraft:pig",NoAI:1b,Silent:1b,Tags:["phys"]}]'
    on_rail = 0.0625
    end_e, end_w = ((3, 0, 0, stone), (3, 1, 0, stone)), ((-3, 0, 0, stone), (-3, 1, 0, stone))
    track = line(-2, 2) + end_e + end_w
    # ---- a straight
    ca("straight", (-1.5, on_rail, 0.5), (0.2, 0.0, 0.0), blocks=track, ticks=120)
    ca("straight_negative", (1.7, on_rail, 0.5), (-0.17, 0.0, 0.0), blocks=track, ticks=120)
    ca("straight_south", (0.5, on_rail, -1.5), (0.0, 0.0, 0.23), ticks=120,
       blocks=rails(*((0, 0, z, ns) for z in range(-2, 3))) + ((0, 0, 3, stone), (0, 0, -3, stone)))
    ca("straight_too_fast", (-1.5, on_rail, 0.5), (3.1, 0.0, 0.0), blocks=track, ticks=80)
    ca("straight_across", (-0.3, on_rail, 0.5), (0.1, 0.0, 0.2), blocks=track, ticks=80)      # (what it has sideways turns along)
    ca("straight_beside", (0.2, 0.3, 0.85), (0.05, 0.0, 0.0), blocks=track, ticks=80)          # (put on the middle of the rail)
    ca("straight_ridden", (-1.5, on_rail, 0.5), (0.2, 0.0, 0.0), blocks=track, nbt=pig, ticks=160)
    ca("still", (0.5, on_rail, 0.5), blocks=track, ticks=30)
    ca("still_at_an_edge", (1.0, on_rail, 0.5), blocks=track, ticks=30)
    ca("turned", (-1.5, on_rail, 0.5), (0.2, 0.0, 0.0), blocks=track, nbt="Rotation:[135f,20f]", ticks=60)
    ca("turned_flipped", (1.5, on_rail, 0.5), (-0.2, 0.0, 0.0), blocks=track, nbt="FlippedRotation:1b", ticks=60)
    ca("back_and_forth", (1.2, on_rail, 0.5), (0.3, 0.0, 0.0), ticks=120,                      # (off a slope, and back again)
       blocks=line(-2, 1) + rails((2, 0, 0, "minecraft:rail[shape=ascending_east]"), (3, 1, 0, ew)) + ((3, 0, 0, stone),) + end_w)
    ca("no_gravity", (-1.5, on_rail, 0.5), (0.2, 0.0, 0.0), blocks=track, nbt="NoGravity:1b", ticks=60)
    ca("no_gravity_air", (-1.5, 3.0, 0.5), (0.1, 0.02, 0.01), nbt="NoGravity:1b", ticks=40)
    # ---- a curve, each of the four, and round a ring
    for name, (cx, cz), start, motion in (
            ("south_east", (0, 0), (1.9, 0.5), (-0.25, 0.0)), ("south_west", (0, 0), (-0.9, 0.5), (0.25, 0.0)),
            ("north_west", (0, 0), (-0.9, 0.5), (0.25, 0.0)), ("north_east", (0, 0), (1.9, 0.5), (-0.25, 0.0))):
        side = 1 if "east" in name else -1
        down = 1 if "south" in name else -1
        ca("curve_" + name, (start[0], on_rail, start[1]), (motion[0], 0.0, motion[1]), ticks=100,
           blocks=rails((0, 0, 0, f"minecraft:rail[shape={name}]"), *((side * i, 0, 0, ew) for i in (1, 2)),
                        *((0, 0, down * i, ns) for i in (1, 2))) + ((side * 3, 0, 0, stone), (0, 0, down * 3, stone)))
    ring = rails((-1, 0, -1, "minecraft:rail[shape=south_east]"), (0, 0, -1, ew), (1, 0, -1, "minecraft:rail[shape=south_west]"),
                 (1, 0, 0, ns), (1, 0, 1, "minecraft:rail[shape=north_west]"), (0, 0, 1, powered(True)),
                 (-1, 0, 1, "minecraft:rail[shape=north_east]"), (-1, 0, 0, ns))
    ca("ring", (0.5, on_rail, -0.5), (0.3, 0.0, 0.0), blocks=ring, ticks=200)
    ca("ring_other_way", (0.5, on_rail, -0.5), (-0.3, 0.0, 0.0), blocks=ring, ticks=200)
    ca("ring_ridden", (0.5, on_rail, -0.5), (0.3, 0.0, 0.0), blocks=ring, nbt=pig, ticks=200)
    ca("ring_chest", (0.5, on_rail, -0.5), (0.3, 0.0, 0.0), "chest_minecart", blocks=ring, ticks=200)
    # ---- slopes: each of the four, up and down
    for name, dx, dz in (("east", 1, 0), ("west", -1, 0), ("north", 0, -1), ("south", 0, 1)):
        flat = ew if dx else ns
        hill = (rails((0, 0, 0, f"minecraft:rail[shape=ascending_{name}]"), *((-dx * i, 0, -dz * i, flat) for i in (1, 2)),
                      *((dx * i, 1, dz * i, flat) for i in (1, 2))) +
                tuple((dx * i, 0, dz * i, stone) for i in (1, 2, 3)) + ((dx * 3, 1, dz * 3, stone), (-dx * 3, 0, -dz * 3, stone)))
        ca("slope_up_" + name, (0.5 - dx * 1.6, on_rail, 0.5 - dz * 1.6), (0.38 * dx, 0.0, 0.38 * dz), blocks=hill, ticks=120)
        ca("slope_down_" + name, (0.5 + dx * 1.3, 1.0 + on_rail, 0.5 + dz * 1.3), (-0.1 * dx, 0.0, -0.1 * dz), blocks=hill, ticks=120)
        ca("slope_back_" + name, (0.5 - dx * 1.6, on_rail, 0.5 - dz * 1.6), (0.1 * dx, 0.0, 0.1 * dz), blocks=hill, ticks=120)
        ca("slope_still_" + name, (0.5, 0.5 + on_rail, 0.5), blocks=hill, ticks=120)
    # ---- powered rails: on, off, from a standstill against a block on either side, on a slope
    ca("powered", (-1.7, on_rail, 0.5), (0.05, 0.0, 0.0), blocks=line(-2, 2, powered(True)) + end_e + end_w, ticks=100)
    ca("powered_one", (-1.7, on_rail, 0.5), (0.1, 0.0, 0.0), blocks=line(-2, 2) + rails((0, 0, 0, powered(True))) + end_e + end_w, ticks=120)
    ca("powered_off", (-1.7, on_rail, 0.5), (0.3, 0.0, 0.0), blocks=line(-2, 2, powered(False)) + end_e + end_w, ticks=60)
    ca("powered_off_ridden", (-1.7, on_rail, 0.5), (0.3, 0.0, 0.0), blocks=line(-2, 2, powered(False)) + end_e + end_w, nbt=pig, ticks=60)
    ca("powered_from_west", (-1.5, on_rail, 0.5), blocks=line(-2, 2, powered(True)) + end_e + end_w, ticks=80)
    ca("powered_from_east", (2.5, on_rail, 0.5), blocks=line(-2, 2, powered(True)) + end_e + end_w, ticks=80)
    ca("powered_from_north", (0.5, on_rail, -1.5), ticks=80,
       blocks=rails(*((0, 0, z, powered(True, "north_south")) for z in range(-2, 3))) + ((0, 0, 3, stone), (0, 0, -3, stone)))
    ca("powered_from_south", (0.5, on_rail, 2.5), ticks=80,
       blocks=rails(*((0, 0, z, powered(True, "north_south")) for z in range(-2, 3))) + ((0, 0, 3, stone), (0, 0, -3, stone)))
    ca("powered_from_nothing", (0.5, on_rail, 0.5), blocks=line(-2, 2, powered(True)) + end_e + end_w, ticks=30)
    ca("powered_slope", (-1.5, on_rail, 0.5), (0.1, 0.0, 0.0), ticks=120,
       blocks=line(-2, -1, powered(True)) + rails((0, 0, 0, powered(True, "ascending_east")), (1, 1, 0, ew), (2, 1, 0, ew)) +
       tuple((x, 0, 0, stone) for x in (1, 2, 3)) + ((3, 1, 0, stone),) + end_w)
    ca("powered_slope_off", (0.5, 0.5 + on_rail, 0.5), ticks=60,
       blocks=line(-2, -1) + rails((0, 0, 0, powered(False, "ascending_east")), (1, 1, 0, ew)) + ((1, 0, 0, stone), (2, 1, 0, stone)) + end_w)
    ca("activator_off", (-1.7, on_rail, 0.5), (0.3, 0.0, 0.0), blocks=line(-2, 2, powered(False, kind="activator_rail")) + end_e + end_w, ticks=80)
    # ---- off the rails, and onto them
    ca("off_the_end", (-1.5, on_rail, 0.5), (0.35, 0.0, 0.0), blocks=line(-2, -1) + ((3, 0, 0, stone),) + end_w, ticks=60)
    ca("off_the_end_ice", (-1.5, on_rail, 0.5), (0.35, 0.0, 0.0), blocks=line(-2, -1) + ((3, 0, 0, stone),) + end_w, floor=ice, ticks=60)
    ca("drop", (0.3, 3.0, 0.6), (0.05, 0.0, -0.02), ticks=60)
    ca("drop_on_rail", (0.3, 3.0, 0.6), (0.05, 0.0, -0.02), blocks=track, ticks=100)
    ca("drop_slime", (0.5, 4.0, 0.5), (0.02, 0.0, 0.01), floor="minecraft:slime_block", ticks=120)
    ca("drop_too_fast", (-1.5, 4.0, 0.5), (2.0, 0.0, 0.7), blocks=wall_e, ticks=60)
    ca("ground", (-1.5, 0.0, 0.5), (0.4, 0.0, 0.1), ticks=40)
    ca("ground_soul_sand", (-1.5, 0.0, 0.5), (0.4, 0.0, 0.1), floor="minecraft:soul_sand", ticks=40)
    ca("rail_on_soul_sand", (-1.5, on_rail, 0.5), (0.2, 0.0, 0.0), blocks=track, floor="minecraft:soul_sand", ticks=100)
    ca("rail_on_honey", (-1.5, on_rail, 0.5), (0.2, 0.0, 0.0), blocks=track, floor="minecraft:honey_block", ticks=100)
    ca("wall", (-0.5, 0.0, 0.5), (0.4, 0.0, 0.05), blocks=wall_e, ticks=30)
    ca("cobweb", (0.5, 2.6, 0.5), (0.05, 0.0, 0.0), blocks=((0, 1, 0, "minecraft:cobweb"),), ticks=100)
    ca("slab", (-1.5, 0.0, 0.5), (0.4, 0.0, 0.0), blocks=((0, 0, 0, "minecraft:stone_slab[type=bottom]"),), ticks=30)
    # ---- in water
    wet = "minecraft:rail[shape=east_west,waterlogged=true]"
    ca("fluid_pool", (0.5, 3.6, 0.5), blocks=pool(1, 3), ticks=100)
    ca("fluid_channel", (-1.5, 0.2, 0.5), blocks=channel(), ticks=120)
    ca("fluid_rail", (-0.4, on_rail, 0.5), (0.3, 0.0, 0.0), ticks=80,
       blocks=pool(1, 1) + rails((-1, 0, 0, wet), (0, 0, 0, wet), (1, 0, 0, wet)))
    ca("fluid_rail_powered", (-0.4, on_rail, 0.5), (0.05, 0.0, 0.0), ticks=80,
       blocks=pool(1, 1) + rails(*((x, 0, 0, "minecraft:powered_rail[shape=east_west,powered=true,waterlogged=true]") for x in (-1, 0, 1))))
    ca("fluid_furnace", (-0.4, on_rail, 0.5), (0.1, 0.0, 0.0), "furnace_minecart", nbt="Fuel:3000s,PushX:1.0d,PushZ:0.0d", ticks=80,
       blocks=pool(1, 1) + rails((-1, 0, 0, wet), (0, 0, 0, wet), (1, 0, 0, wet)))
    # ---- what it is, and what it carries
    ca("chest", (-1.5, on_rail, 0.5), (0.25, 0.0, 0.0), "chest_minecart", blocks=track, ticks=160)
    ca("chest_full", (-1.5, on_rail, 0.5), (0.25, 0.0, 0.0), "chest_minecart", blocks=track, ticks=160,
       nbt="Items:[" + ",".join(f'{{Slot:{i}b,id:"minecraft:stone",count:64}}' for i in range(27)) + "]")
    ca("chest_some", (-1.5, on_rail, 0.5), (0.25, 0.0, 0.0), "chest_minecart", blocks=track, ticks=160,
       nbt="Items:[" + ",".join(f'{{Slot:{i}b,id:"minecraft:stone",count:64}}' for i in range(9)) + "]")
    ca("chest_loot", (-1.5, on_rail, 0.5), (0.25, 0.0, 0.0), "chest_minecart", blocks=track, ticks=100,
       nbt='LootTable:"minecraft:chests/simple_dungeon"')
    ca("furnace", (-1.5, on_rail, 0.5), (0.1, 0.0, 0.0), "furnace_minecart", blocks=track, nbt="Fuel:3000s,PushX:1.0d,PushZ:0.0d", ticks=100)
    ca("furnace_curve", (-0.9, on_rail, 0.5), (0.1, 0.0, 0.0), "furnace_minecart", ticks=100,
       blocks=rails((0, 0, 0, "minecraft:rail[shape=south_west]"), (-1, 0, 0, ew), (-2, 0, 0, ew), (0, 0, 1, ns), (0, 0, 2, ns)) +
       ((0, 0, 3, stone), (-3, 0, 0, stone)), nbt="Fuel:3000s,PushX:0.7d,PushZ:0.2d")
    ca("furnace_burns_out", (-1.5, on_rail, 0.5), (0.1, 0.0, 0.0), "furnace_minecart", blocks=track,
       nbt="Fuel:4s,PushX:0.4d,PushZ:0.0d", ticks=80)
    ca("furnace_cold", (-1.5, on_rail, 0.5), (0.3, 0.0, 0.0), "furnace_minecart", blocks=track, ticks=80)
    ca("furnace_ground", (-1.5, 0.0, 0.5), (0.1, 0.0, 0.0), "furnace_minecart", nbt="Fuel:3000s,PushX:1.0d,PushZ:0.0d", ticks=40)
    # ---- one into another
    ca("into_another", (-1.5, on_rail, 0.5), (0.35, 0.0, 0.0), blocks=track, extra=(((1.3, on_rail, 0.5), (0.0, 0.0, 0.0)),), ticks=120)
    ca("into_another_later_first", (1.3, on_rail, 0.5), blocks=track, extra=(((-1.5, on_rail, 0.5), (0.35, 0.0, 0.0)),), ticks=120)
    ca("head_on", (-1.4, on_rail, 0.5), (0.3, 0.0, 0.0), blocks=track, extra=(((2.1, on_rail, 0.5), (-0.25, 0.0, 0.0)),), ticks=120)
    ca("side_by_side", (0.3, on_rail, 0.5), blocks=track + line(-2, 2, z=1), extra=(((0.4, on_rail, 1.5), (0.0, 0.0, 0.0)),), ticks=60)
    ca("furnaces_meet", (-1.5, on_rail, 0.5), (0.1, 0.0, 0.0), "furnace_minecart", blocks=track, nbt="Fuel:3000s,PushX:1.0d,PushZ:0.0d",
       extra=(((1.3, on_rail, 0.5), (0.0, 0.0, 0.0)),), ticks=80)
    return S


def place(scs: list[Sc]) -> None:
    """Give every scenario its plot: `origin`, the block above the middle of its floor."""
    slots = [(i, j) for j in range(-2, 3) for i in range(-2, 3) if (i, j) != (0, 0)]
    n = 0
    for sc in scs:
        if sc.at is not None:
            sc.origin = sc.at
            continue
        level, k = divmod(n, len(slots))
        if level >= PLOT_LEVELS:
            raise SystemExit("more scenarios than plots: add levels")
        sc.origin = (PLOT_X0 + slots[k][0] * 8, PLOT_Y0 + level * PLOT_DY, PLOT_Z0 + slots[k][1] * 8)
        n += 1


# ----------------------------------------------------------------------------- the server

LINE = re.compile(r"^\[\d\d:\d\d:\d\d\] \[([^\]]*)\]: (.*)$")


class Vanilla:
    def __init__(self, log_path: Path):
        eula = SERVER_DIR / "eula.txt"
        if not eula.exists() or "eula=true" not in eula.read_text():
            raise SystemExit(f"{eula} is missing or not accepted: that is the user's to do (AGENTS.md)")
        props = (SERVER_DIR / "server.properties").read_text()
        for must in ("server-ip=127.0.0.1", "online-mode=false", f"server-port={PORT}"):
            if must not in props:
                raise SystemExit(f"server.properties must have {must}")
        jar = ROOT / ".cache" / "mc" / VERSION / "server.jar"
        self.log = open(log_path, "w")
        self.proc = subprocess.Popen([JAVA, *host.java_flags(), "-Xms1G", "-Xmx2G", "-jar", str(jar), "--nogui"], cwd=SERVER_DIR, text=True, bufsize=1,
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.lines: queue.Queue[str] = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self) -> None:
        for line in self.proc.stdout:
            self.log.write(line)
            m = LINE.match(line.rstrip("\n"))
            text = m.group(2) if m else line.rstrip("\n")
            # What a command answers is logged as "System chat: ...", what /say says as "[Not Secure] [Server] ...".
            self.lines.put(text.removeprefix("System chat: "))
        self.lines.put("<<EOF>>")

    def cmd(self, *lines: str) -> None:
        for line in lines:
            self.log.write(f">>> {line}\n")
        self.proc.stdin.write("".join(line + "\n" for line in lines))
        self.proc.stdin.flush()

    def until(self, pattern: str, timeout: float = 60.0) -> tuple[re.Match, list[str]]:
        """The first line that matches, and the lines before it."""
        rx = re.compile(pattern)
        before: list[str] = []
        end = time.time() + timeout
        while True:
            try:
                line = self.lines.get(timeout=max(0.01, end - time.time()))
            except queue.Empty:
                raise SystemExit(f"the server did not say /{pattern}/ within {timeout} s; last lines: {before[-5:]}")
            if line == "<<EOF>>":
                raise SystemExit(f"the server stopped while waiting for /{pattern}/; last lines: {before[-8:]}")
            m = rx.search(line)
            if m:
                return m, before
            before.append(line)

    def stop(self) -> None:
        try:
            self.cmd("stop")
            self.proc.wait(timeout=60)
        except Exception:
            self.proc.terminate()
        self.log.close()


class Watcher(Bot):
    """The bot: keeps the server awake, and keeps what it is shown of the entities."""

    def __init__(self, name: str):
        super().__init__(PORT, name)
        self.packets: list[tuple[str, str]] = []
        self.ids: dict[str, int] = {}       # uuid (hex) -> entity id
        self.changes: list[tuple[tuple[int, int, int], int]] = []    # blocks it was told have changed: (pos, state id)
        self.lock = threading.Lock()
        self.alive = True

    def run(self) -> None:
        c = self.c
        while self.alive:
            c.sock.settimeout(0.05)
            try:
                got, r = c.recv_any()
            except (socket.timeout, TimeoutError):
                continue
            except Exception:
                return
            data = r.d[r.i:]
            if got == "player_position":
                tid = r.varint()
                x, y, z = r.f64(), r.f64(), r.f64()
                r.take(24)
                yaw, pitch = r.f32(), r.f32()
                c.send("accept_teleportation", varint(tid) + struct.pack(">dddff", x, y, z, yaw, pitch))
            elif got == "keep_alive":
                c.send("keep_alive", data)
            elif got == "chunk_batch_finished":
                c.send("chunk_batch_received", struct.pack(">f", 20.0))
            elif got == "add_entity":
                eid = r.varint()
                with self.lock:
                    self.ids[r.take(16).hex()] = eid
            elif got == "block_update":
                with self.lock:
                    self.changes.append(mc.parse_block_update(r))
            elif got == "section_blocks_update":
                with self.lock:
                    self.changes += list(mc.parse_section_blocks_update(r).items())
            if got in mc.ENTITY_PACKETS or got in ("disguised_chat", "system_chat"):
                with self.lock:
                    self.packets.append((got, data.hex()))


# ----------------------------------------------------------------------------- record

NUM = r"(-?[0-9.E-]+|NaN|-?Infinity)"
POS = re.compile(r"\bPos: \[" + NUM + "d, " + NUM + "d, " + NUM + r"d\]")
MOTION = re.compile(r"\bMotion: \[" + NUM + "d, " + NUM + "d, " + NUM + r"d\]")
GROUND = re.compile(r"\bOnGround: (\d)b")
FALL = re.compile(r"\bfall_distance: " + NUM + "d")
FUSE = re.compile(r"\bfuse: (-?\d+)s")
FIRE = re.compile(r"\bFire: (-?\d+)s")
HEALTH = re.compile(r"\bHealth: (-?\d+)s")       # an item's (what lives has a float)
LIFE = re.compile(r"\bHealth: " + NUM + "f")      # ...which is this
AIR = re.compile(r"\bAir: (-?\d+)s")
HURT_TIME = re.compile(r"\bHurtTime: (-?\d+)s")
DEATH_TIME = re.compile(r"\bDeathTime: (-?\d+)s")
ROTATION = re.compile(r"\bRotation: \[" + NUM + "f, " + NUM + r"f\]")
IN_GROUND = re.compile(r"\binGround: (\d)b")     # an arrow's, with the two that follow
SHAKE = re.compile(r"\bshake: (-?\d+)b")
ARROW_LIFE = re.compile(r"\blife: (-?\d+)s")
DUMP = re.compile(r"^(e\d+) has the following entity data: (.*)$")


def type_of(kind: str) -> str:
    """The entity type of a scenario's kind: its name."""
    return "minecraft:" + kind


def without_riders(nbt: str) -> str:
    """The data of an entity less its Passengers, whose own places and velocities stand in front of its."""
    at = nbt.find("Passengers: [")
    if at < 0:
        return nbt
    depth = 0
    for i in range(at + len("Passengers: "), len(nbt)):
        depth += {"[": 1, "{": 1, "]": -1, "}": -1}.get(nbt[i], 0)
        if depth == 0:
            return nbt[:at] + nbt[i + 1:]
    return nbt


RUN = int(time.time()) & 0x7FFFFFFF      # in every UUID: vanilla refuses one it has seen, even on a dead entity


def uuid_of(n: int) -> tuple[str, str]:
    ints = (0x50485953, RUN, 0, n)
    return "[I;" + ",".join(str(v) for v in ints) + "]", "".join(f"{v:08x}" for v in ints)


def record(out_path: str, only: str | None) -> None:
    scs = [s for s in scenarios() if not only or re.search(only, s.name)]
    place(scs)
    log_path = Path(out_path).with_suffix(".server.log")
    v = Vanilla(log_path)
    bot = None
    difficulty = None
    spawned = "true"
    try:
        v.until(r"Done \(", 180)
        v.cmd("tick freeze")
        v.until(r"^The game is frozen", 20)
        # A fire of a fixture stands as it was set: no fire burns on, ages or goes out while nobody is "near
        # enough" (the rule is put back with the fixtures).
        v.cmd("gamerule minecraft:fire_spread_radius_around_player 0")
        # Nobody comes by himself: one that spawned on a plot once got into a cart there.
        v.cmd("gamerule minecraft:spawn_mobs")
        spawned = v.until(r"^Game rule \S*spawn_mobs is currently set to (\w+)", 20)[0].group(1)
        v.cmd("gamerule minecraft:spawn_mobs false")
        # A monster is not summoned where the game is peaceful (the giant, what is undead): the
        # world's difficulty is put up for the length of the recording, and back after it.
        v.cmd("difficulty")
        was = v.until(r"^The difficulty is (\w+)", 20)[0].group(1).lower()
        if was == "peaceful":
            v.cmd("difficulty easy")
            v.until(r"^The difficulty has been set to Easy", 20)
            difficulty = was
        bot = Watcher("PhysWatch")
        bot.join()
        threading.Thread(target=bot.run, daemon=True).start()
        bot.c.send("player_loaded")
        v.cmd(f"tp PhysWatch {fixed(BOT_AT[0])} {fixed(BOT_AT[1])} {fixed(BOT_AT[2])}")
        v.until(r"Teleported PhysWatch", 20)
        far = sorted({(sc.origin[0] >> 4, sc.origin[2] >> 4) for sc in scs if sc.at is not None})
        for cx, cz in far:
            v.cmd(f"forceload add {cx * 16 - 16} {cz * 16 - 16} {cx * 16 + 31} {cz * 16 + 31}")
        time.sleep(1.5)     # the chunks around the bot load
        # What an aborted run left behind: gone before anything is summoned (a mob takes a
        # second to die, and only while the game runs).
        v.cmd("tick unfreeze", "kill @e[tag=phys]", "execute at PhysWatch run kill @e[type=!player,distance=..160]")
        time.sleep(1.6)
        v.cmd("tick freeze")
        v.until(r"^The game is frozen", 20)
        # What stands where no entity ticks yet begins a tick or two late, and that is no recording: the game says when it does
        # (ExecuteCommand.isChunkLoaded: FullChunkStatus.ENTITY_TICKING), and a machine with much to do takes its time.
        end = time.time() + 120
        for x, y, z in sorted({(sc.origin[0] + dx, sc.origin[1], sc.origin[2] + dz) for sc in scs for dx in (-6, 6) for dz in (-6, 6)}):
            while True:
                v.cmd(f"execute if loaded {x} {y} {z}")
                if v.until(r"^Test (passed|failed)", 20)[0].group(1) == "passed":
                    break
                if time.time() > end:
                    raise SystemExit(f"nothing ticks at {x} {y} {z}")
                time.sleep(0.2)

        # Between the plots, where nothing of this run is, things lie that an earlier one threw there - and stop what falls past.
        reach, top = 20, max((sc.origin[1] for sc in scs if sc.at is None), default=PLOT_Y0) + 12
        for y in range(PLOT_Y0 - 6, top + 1, 19):       # (as many blocks as one /fill takes: 32768)
            v.cmd(f"fill {PLOT_X0 - reach} {y} {PLOT_Z0 - reach} {PLOT_X0 + reach} {min(y + 18, top)} {PLOT_Z0 + reach} minecraft:air")

        # ---- fixtures
        entities = []   # (tag, scenario index, entity index in the scenario)
        for si, sc in enumerate(scs):
            ox, oy, oz = sc.origin
            sc.abs_blocks = []
            # (What an earlier run left where this plot is - one that was cut short, or built higher - is gone first.)
            if oy - 6 >= -64:
                v.cmd(f"fill {ox - 3} {oy - 6} {oz - 3} {ox + 3} {oy + 12} {oz + 3} minecraft:air")
            if sc.floor:
                v.cmd(f"fill {ox - 3} {oy - 1} {oz - 3} {ox + 3} {oy - 1} {oz + 3} {sc.floor}")
                sc.abs_blocks += [(ox + dx, oy - 1, oz + dz, sc.floor) for dx in range(-3, 4) for dz in range(-3, 4)]
            for dx, dy, dz, block in sc.blocks:
                # ("... strict": set as it is written - half a bed would not stay otherwise.)
                v.cmd(f"setblock {ox + dx} {oy + dy} {oz + dz} {block}")
                sc.abs_blocks = [b for b in sc.abs_blocks if b[:3] != (ox + dx, oy + dy, oz + dz)]
                sc.abs_blocks.append((ox + dx, oy + dy, oz + dz, block.removesuffix(" strict")))
        v.cmd("say FIXTURES")
        _, before = v.until(r"\[Server\] FIXTURES", 60)
        bad = [line for line in before if "<--[HERE]" in line or "Unknown" in line or "Incorrect" in line or "Expected" in line]
        if bad:
            raise SystemExit("a fixture command failed:\n  " + "\n  ".join(bad[:10]))

        # ---- fluids: a fixture of them is meant to stand as it was built. The game runs for
        # a while before anything is summoned - a hundred ticks are three steps of lava - and
        # from here on no block of such a plot may change but by the scenario's own events:
        # the bot is told of every change.
        steady = [sc for sc in scs if sc.name.startswith(("fluid_", "orb_fluid_", "shot_arrow_fluid_", "shot_ball_fluid_",
                                                          "shot_pearl_fluid_", "shot_splash_fluid_", "shot_bottle_fluid_",
                                                          "rocket_fluid_", "rocket_shot_fluid_", "boat_fluid_", "cart_fluid_"))]

        def flowed() -> None:
            with bot.lock:
                changes, bot.changes = bot.changes, []
            for (x, y, z), state in changes:
                for sc in steady:
                    ox, oy, oz = sc.origin
                    if abs(x - ox) <= 4 and abs(z - oz) <= 4 and oy - 6 <= y <= oy + 12:
                        if (x, y, z) not in {(ox + dx, oy + dy, oz + dz) for _, dx, dy, dz, _ in sc.events}:
                            raise SystemExit(f"{sc.name}: the block at {(x - ox, y - oy, z - oz)} of its plot changed (to state "
                                             f"{state}): a fixture of fluid has to stand still")
        if steady:
            time.sleep(1.0)     # the bot hears of the fixtures
            with bot.lock:
                bot.changes = []
            v.cmd("tick step 100")
            v.until(r"^Stepping 100 tick", 20)
            time.sleep(100 / 20 + 1.5)
            flowed()

        # ---- entities, in one batch: /summon hands out ids in order
        for si, sc in enumerate(scs):
            ox, oy, oz = sc.origin
            sc.ents = []
            for ei, (pos, motion) in enumerate(((sc.pos, sc.motion),) + tuple(sc.extra)):
                tag = f"e{len(entities)}"
                snbt_uuid, hex_uuid = uuid_of(len(entities) + 1)
                apos = (ox + pos[0], oy + pos[1], oz + pos[2])
                nbt = [f'Tags:["phys"]', f'CustomName:"{tag}"', f"UUID:{snbt_uuid}",
                       "Motion:[" + ",".join(fixed(m) + "d" for m in motion) + "]"]
                if sc.kind == "item":
                    nbt += [f'Item:{{id:"{sc.item}",count:1}}', "PickupDelay:32767s"]
                if sc.kind == "falling_block":
                    # Sand, which leaves no item where it cannot become a block again (26.x: a default
                    # state is its block's name alone).
                    nbt += ['BlockState:"minecraft:sand"', "DropItem:0b"]
                if sc.on_ground:
                    nbt.append("OnGround:1b")
                attrs = [f'{{id:"minecraft:{name}",base:{fixed(value)}d}}' for name, value in sc.attributes]
                if sc.step_height is not None:
                    attrs.append(f'{{id:"minecraft:step_height",base:{fixed(sc.step_height)}d}}')
                extra = sc.nbt
                if sc.effects:
                    # The first of an effect is what it has; each later one lies under the one before it.
                    by_effect: dict = {}
                    for name, amplifier, ticks in sc.effects:
                        by_effect.setdefault(name, []).append((amplifier, ticks))
                    def details(chain: list) -> str:
                        amplifier, ticks = chain[0]
                        under = f",hidden_effect:{{{details(chain[1:])}}}" if len(chain) > 1 else ""
                        return f"amplifier:{amplifier if amplifier < 128 else amplifier - 256}b,duration:{ticks}{under}"
                    nbt.append("active_effects:[" + ",".join(f'{{id:"minecraft:{name}",{details(chain)}}}'
                                                             for name, chain in by_effect.items()) + "]")
                if attrs:
                    nbt.append("attributes:[" + ",".join(attrs) + "]")
                if extra:
                    nbt.append(extra)
                v.cmd(f"summon {type_of(sc.kind)} {fixed(apos[0])} {fixed(apos[1])} {fixed(apos[2])} {{{','.join(nbt)}}}")
                sc.ents.append({"tag": tag, "uuid": hex_uuid, "pos": apos, "motion": tuple(float(m) for m in motion), "states": []})
                entities.append((tag, si, ei))
        by_tag = {tag: scs[si].ents[ei] for tag, si, ei in entities}
        max_ticks = max(sc.ticks for sc in scs)
        ticks_of = {tag: scs[si].ticks for tag, si, _ in entities}

        # ---- the ticks. `tick step` only arms the step: the game takes it in its next tick, and
        # a command sent right behind it may still be read before that. So a clock is summoned
        # with the others - a primed TNT that hangs in the air and counts its fuse down, one a
        # tick - and a dump counts for the tick its clock shows.
        clock_at = (BOT_AT[0] + 0.5, 250.0, BOT_AT[2] + 0.5)
        v.cmd(f"summon minecraft:tnt {fixed(clock_at[0])} {fixed(clock_at[1])} {fixed(clock_at[2])} "
              '{Tags:["phys"],CustomName:"clock",NoGravity:1b,fuse:32000s}')
        marks = 0

        def dump() -> tuple[int, dict[str, str]]:
            nonlocal marks
            marks += 1
            v.cmd("execute as @e[tag=phys] run data get entity @s", f"say MARK {marks}")
            _, before = v.until(rf"\[Server\] MARK {marks}$", 60)
            got: dict[str, str] = {}
            clock = None
            for line in before:
                if line.startswith("clock has the following entity data: "):
                    clock = int(FUSE.search(line).group(1))
                    continue
                m = DUMP.match(line)
                if m:
                    got[m.group(1)] = without_riders(m.group(2))
                elif "<--[HERE]" in line or "Unable to summon" in line or "Invalid" in line:
                    raise SystemExit(f"the server said: {line}")
            if clock is None:
                raise SystemExit("the clock is gone")
            return 32000 - clock, got

        t = 0
        while True:
            ticked, got = dump()
            if ticked == t - 1:         # the step has not been taken yet
                time.sleep(0.03)
                continue
            if ticked != t:
                raise SystemExit(f"the clock shows tick {ticked}, expected {t}")
            for tag, nbt in got.items():
                if t > ticks_of[tag]:
                    continue
                pos, mot = POS.search(nbt), MOTION.search(nbt)
                state = {"pos": [float(pos.group(i)) for i in (1, 2, 3)], "motion": [float(mot.group(i)) for i in (1, 2, 3)],
                         "on_ground": GROUND.search(nbt).group(1) == "1", "fall": float(FALL.search(nbt).group(1))}
                fuse, health = FUSE.search(nbt), HEALTH.search(nbt)
                if fuse:
                    state["fuse"] = int(fuse.group(1))
                state["fire"] = int(FIRE.search(nbt).group(1))
                rotation = ROTATION.search(nbt)
                state["rotation"] = [float(rotation.group(1)), float(rotation.group(2))]
                stuck = IN_GROUND.search(nbt)
                if stuck:
                    state["in_ground"] = stuck.group(1) == "1"
                    state["shake"] = int(SHAKE.search(nbt).group(1))
                    state["arrow_life"] = int(ARROW_LIFE.search(nbt).group(1))
                if health:
                    state["health"] = int(health.group(1))
                life = LIFE.search(nbt)
                if life:    # what lives: how much of it, the breath it holds, how long it flinches and dies
                    state["life"] = float(life.group(1))
                    state["air"] = int(AIR.search(nbt).group(1))
                    state["hurt_time"] = int(HURT_TIME.search(nbt).group(1))
                    state["death_time"] = int(DEATH_TIME.search(nbt).group(1))
                by_tag[tag]["states"].append(state)
            if t == 0 and len(got) != len(entities):
                raise SystemExit(f"{len(entities) - len(got)} entities were not summoned: {sorted(set(by_tag) - set(got))[:10]}")
            for tag, e in by_tag.items():
                if tag not in got and t <= ticks_of[tag] and len(e["states"]) == t:
                    e["states"].append(None)        # gone: discarded in this tick
            flowed()
            if t % 20 == 0:
                print(f"tick {t} / {max_ticks}: {len(got)} entities", flush=True)
            if t == max_ticks:
                break
            for sc in scs:
                for when, dx, dy, dz, block in sc.events:
                    if when == t:
                        v.cmd(f"setblock {sc.origin[0] + dx} {sc.origin[1] + dy} {sc.origin[2] + dz} {block}")
            t += 1
            v.cmd("tick step 1")
            v.until(r"^Stepping 1 tick", 20)
            time.sleep(0.06)

        with bot.lock:
            ids = dict(bot.ids)
        # Ids of what the bot was not shown, counted from a neighbour's.
        # (Who was summoned sitting on one has the id behind it.)
        nth, riders = [], 0
        for i, (_, si, _) in enumerate(entities):
            nth.append(i + riders)
            riders += "Passengers:" in scs[si].nbt
        known = [(nth[i], ids[by_tag[tag]["uuid"]]) for i, (tag, _, _) in enumerate(entities) if by_tag[tag]["uuid"] in ids]
        if not known:
            raise SystemExit("the bot was shown none of the entities: no entity ids")
        base = known[0][1] - known[0][0]
        if any(eid - i != base for i, eid in known):
            raise SystemExit("entity ids are not in the order of the summons")
        for i, (tag, _, _) in enumerate(entities):
            by_tag[tag]["id"] = base + nth[i]
    finally:
        try:
            v.cmd("kill @e[tag=phys]")
            if any(sc.kind == "experience_bottle" for sc in scs):
                v.cmd("kill @e[type=experience_orb]")
            for sc in scs:
                ox, oy, oz = sc.origin
                if oy - 6 >= -64:       # (a plot on the world's own ground has nothing of its own to take down)
                    v.cmd(f"fill {ox - 3} {oy - 6} {oz - 3} {ox + 3} {oy + 12} {oz + 3} minecraft:air")
            if difficulty:
                v.cmd(f"difficulty {difficulty}")
            v.cmd("gamerule minecraft:fire_spread_radius_around_player 128")
            v.cmd(f"gamerule minecraft:spawn_mobs {spawned}")
            v.cmd("tick unfreeze")
            time.sleep(1.6)     # mobs die
            v.cmd("forceload remove all", "say CLEAN")
            v.until(r"\[Server\] CLEAN", 60)
        except SystemExit as e:
            print(f"cleanup: {e}")
        if bot:
            bot.alive = False
            bot.c.close()
        v.stop()

    out = {"version": VERSION, "format": 7, "bot": list(BOT_AT), "scenarios": [
        {"name": sc.name, "kind": sc.kind, "origin": sc.origin, "ticks": sc.ticks, "step_height": sc.step_height, "on_ground": sc.on_ground,
         "fireproof": sc.fireproof, "attributes": [list(a) for a in sc.attributes], "effects": [list(e) for e in sc.effects],
         "blocks": [list(b) for b in sorted(sc.abs_blocks)], "entities": sc.ents,
         "events": [[when, sc.origin[0] + dx, sc.origin[1] + dy, sc.origin[2] + dz, block] for when, dx, dy, dz, block in sc.events]}
        for sc in scs]}
    Path(out_path).write_text(json.dumps(out))
    print(f"wrote {out_path}: {len(scs)} scenarios, {len(entities)} entities, {max_ticks} ticks")


# ----------------------------------------------------------------------------- emit

KINDS = ["item", "tnt", "armor_stand", "pig", "falling_block", "living", "experience_orb", "shot"]    # "living": any other type, by its name
SHOTS = ("arrow", "spectral_arrow", "snowball", "egg", "ender_pearl", "splash_potion", "lingering_potion",
         "experience_bottle", "firework_rocket")                                                                         # "shot": these, likewise


def emit(in_path: str, out_path: str) -> None:
    """The recording as tests/unit/data/physics_vectors.bin, which physics_test.cpp embeds and
    reads (the layout is written out there). An entity's states are cut 26 ticks after it last
    moved: that is six rounds of an item's four-tick rest, and the file is a third smaller.

    A recording need not be of everything: `record --only '^falling_'` and `emit` into
    tests/unit/data/physics_falling.bin is how the falling blocks were added beside the rest, and
    `--only '^fluid_|^drowned_'` into physics_fluids.bin what is in water and lava. A recording made
    since then is written in the second form (PHYSVEC2): the type of what was summoned, by name,
    and with every state how long it still burns (Fire) and, of an item, its health. The third
    (PHYSVEC3: `--only '^attr_'` into physics_attributes.bin) has the attributes a scenario's
    entities were summoned with as well, each by its name with its base."""
    rec = json.load(open(in_path))
    v2 = rec.get("format", 1) >= 2
    v3 = rec.get("format", 1) >= 3
    v5 = rec.get("format", 1) >= 5      # (PHYSVEC5: `--only '^fx_'` into physics_effects.bin) and the effects a scenario's
                                        # entities were summoned with: name, amplifier, ticks - in the order given
    v6 = rec.get("format", 1) >= 6      # (PHYSVEC6: `--only '^orb_'` into physics_orbs.bin) and where the bot stood: an orb
                                        # within eight blocks of a player is drawn to it
    v4 = rec.get("format", 1) >= 4      # (PHYSVEC4: `--only '^hurt_'` into physics_hurt.bin) with every state what lives has of
                                        # health - a float - and of air, and how long it flinches and dies
    v7 = rec.get("format", 1) >= 7      # (PHYSVEC7: `--only '^shot_'` into physics_shots.bin, '^rocket_' into physics_rockets.bin) with every state how the entity
                                        # is turned - yRot, xRot - and, of an arrow, whether it is in the ground (else 0),
                                        # how long it shakes still and how long it has been there

    def text(v: str) -> bytes:
        raw = v.encode()
        return struct.pack("<B", len(raw)) + raw

    # Where the server ticked entities: within its simulation distance of the bot - as far as there are chunks, which are loaded
    # by the view distance -, and in the chunks that were force-loaded for the scenarios that stand elsewhere. An entity that
    # leaves those stops, in the recording as on any vanilla server.
    known = {sc.name: sc for sc in scenarios()}
    recorded = [sc for sc in rec["scenarios"] if sc["name"] in known]    # (a scenario taken off the list since is left out)
    said = (SERVER_DIR / "server.properties").read_text()
    distance = min(int(re.search(rf"^{key}=(\d+)$", said, re.M).group(1)) for key in ("simulation-distance", "view-distance"))
    forced = sorted({(sc["origin"][0] >> 4, sc["origin"][2] >> 4) for sc in recorded if known[sc["name"]].at is not None})
    o = bytearray((b"PHYSVEC7" if v7 else b"PHYSVEC6" if v6 else b"PHYSVEC5" if v5 else b"PHYSVEC4" if v4 else b"PHYSVEC3" if v3 else
                   b"PHYSVEC2" if v2 else b"PHYSVEC1") +
                  struct.pack("<iiiI", int(BOT_AT[0] // 16), int(BOT_AT[2] // 16), distance, len(forced)))
    for cx, cz in forced:
        o += struct.pack("<iiii", cx - 1, cz - 1, cx + 1, cz + 1)
    if v6:
        o += struct.pack("<3d", *rec["bot"])
    o += struct.pack("<I", len(recorded))
    states = 0
    for sc in recorded:
        step = sc.get("step_height")
        events = sc.get("events", [])
        kind = sc["kind"] if sc["kind"] in KINDS else "shot" if sc["kind"] in SHOTS else "living"
        o += text(sc["name"]) + struct.pack("<BBd", KINDS.index(kind), 1 if sc.get("on_ground") else 0, -1.0 if step is None else step)
        if v2:
            o += text(type_of(sc["kind"])) + struct.pack("<B", 1 if sc.get("fireproof") else 0)
        if v3:
            o += struct.pack("<B", len(sc["attributes"]))
            for name, value in sc["attributes"]:
                o += text("minecraft:" + name) + struct.pack("<d", value)
        if v5:
            o += struct.pack("<B", len(sc.get("effects", [])))
            for name, amplifier, ticks in sc.get("effects", []):
                o += text("minecraft:" + name) + struct.pack("<Bi", amplifier, ticks)
        o += struct.pack("<I", len(sc["blocks"]))
        for x, y, z, block in sc["blocks"]:
            o += struct.pack("<iii", x, y, z) + text(block)
        o += struct.pack("<I", len(events))
        for when, x, y, z, block in events:
            o += struct.pack("<Iiii", when, x, y, z) + text(block)
        o += struct.pack("<I", len(sc["entities"]))
        keep = 0
        for e in sc["entities"]:
            st = e["states"]
            last = 0
            for t in range(1, len(st)):
                if (st[t] is None or st[t - 1] is None or st[t]["pos"] != st[t - 1]["pos"] or st[t]["on_ground"] != st[t - 1]["on_ground"] or
                        st[t].get("fire") != st[t - 1].get("fire") or st[t].get("shake") != st[t - 1].get("shake") or
                        any(st[t].get(k) != st[t - 1].get(k) for k in ("life", "air", "hurt_time", "death_time"))):
                    last = t
            keep = max(keep, last)
        keep = max([keep] + [when for when, *_ in events]) + 26
        for e in sc["entities"]:
            st = e["states"][:keep + 1]
            # An orb the bot took: in which tick is the bot's own business (a player ticks while the game stands).
            # The recording ends two ticks before it is seen to be gone.
            if sc["name"].startswith("orb_follow_") and None in st:
                st = st[:max(1, st.index(None) - 2)]
            o += struct.pack("<iI", e["id"], len(st))
            for s_ in st:
                if s_ is None:
                    o += struct.pack("<Bi7d", 2, 0, *([0.0] * 7)) + (struct.pack("<hh", 0, 0) if v2 else b"")
                    o += struct.pack("<fhhh", 0.0, 0, 0, 0) if v4 else b""
                    o += struct.pack("<ffBBh", 0.0, 0.0, 0, 0, 0) if v7 else b""
                else:
                    o += struct.pack("<Bi7d", 1 if s_["on_ground"] else 0, s_.get("fuse", 0), *s_["pos"], *s_["motion"], s_["fall"])
                    if v2:
                        o += struct.pack("<hh", s_["fire"], s_.get("health", 0))
                    if v4:
                        o += struct.pack("<fhhh", s_.get("life", 0.0), s_.get("air", 0), s_.get("hurt_time", 0), s_.get("death_time", 0))
                    if v7:
                        o += struct.pack("<ffBBh", *s_["rotation"], 1 if s_.get("in_ground") else 0, s_.get("shake", 0) & 255,
                                         s_.get("arrow_life", 0))
            states += len(st)
    Path(out_path).write_bytes(bytes(o))
    print(f"wrote {out_path}: {len(recorded)} scenarios, {states} states, {len(o)} bytes")


# ----------------------------------------------------------------------------- how long it takes

# The field of `perf`: far from the bot (nothing there is shown to it), force-loaded so that
# what is in it ticks. Entities stand on a grid 1.5 blocks apart: nothing touches, no item is
# near enough to another to merge with it.
PERF_X0, PERF_Z0, PERF_SIDE = 4000, 4000, 100
PERF_CASES = [
    # name, entity, nbt, y, ticks to let it settle, ticks measured
    ("items at rest", "item", 'Item:{id:"minecraft:stone",count:1}', -60.0, 300, 1000),
    ("items falling", "item", 'Item:{id:"minecraft:stone",count:1}', 1200.0, 20, 300),
    ("armor stands at rest", "armor_stand", "", -60.0, 200, 1000),
    ("armor stands falling", "armor_stand", "", 1500.0, 20, 200),
    ("primed TNT at rest", "tnt", "fuse:32000s", -60.0, 200, 1000),
]


def perf(out_path: str, count: int) -> None:
    """What a tick costs a vanilla server with `count` entities in it that it would not have
    otherwise: `/tick sprint` runs ticks back to back and says how long one took; the same
    without the entities is taken off. The server's profiler (`/debug`) says where in the tick
    it went - under its own overhead, which is why the first number is the one to quote."""
    side = int(count ** 0.5)
    count = side * side
    assert side <= PERF_SIDE
    log_path = Path(out_path).with_suffix(".server.log")
    v = Vanilla(log_path)
    bot = None
    results = {"count": count, "version": VERSION, "cases": {}}
    try:
        v.until(r"Done \(", 180)
        bot = Watcher("PhysBench")
        bot.join()
        threading.Thread(target=bot.run, daemon=True).start()
        bot.c.send("player_loaded")
        v.cmd(f"tp PhysBench {fixed(BOT_AT[0])} {fixed(BOT_AT[1])} {fixed(BOT_AT[2])}")
        v.until(r"Teleported PhysBench", 20)
        x1, z1 = PERF_X0 + int(side * 1.5) + 16, PERF_Z0 + int(side * 1.5) + 16
        v.cmd(f"forceload add {PERF_X0 - 16} {PERF_Z0 - 16} {x1} {z1}", "kill @e[tag=physbench]", "say LOADED")
        v.until(r"\[Server\] LOADED", 120)
        time.sleep(3.0)

        def sprint(ticks: int) -> float:
            v.cmd(f"tick sprint {ticks}")
            m, _ = v.until(r"Sprint completed with ([\d.]+) ticks per second, or ([\d.]+) ms per tick", 600)
            return float(m.group(2))

        def profile(ticks: int) -> list[str]:
            """The profiler's account of `ticks` ticks: the lines that are about entities."""
            before = set((SERVER_DIR / "debug").glob("profile-results-*.txt")) if (SERVER_DIR / "debug").exists() else set()
            v.cmd("debug start")
            v.until(r"Started tick profiling", 20)
            sprint(ticks)
            v.cmd("debug stop")
            v.until(r"Stopped tick profiling", 60)
            new = sorted(set((SERVER_DIR / "debug").glob("profile-results-*.txt")) - before)
            if not new:
                return []
            text = new[-1].read_text().splitlines()
            keep = [line for line in text[:12]]
            keep += [line for line in text if re.search(r"\] [| ]*(tick|levels|entities|minecraft:(item|armor_stand|tnt)|chunkSource|tracker|"
                                                        r"move|rest|blockEntities|global|ServerLevel\S*|entityTracking?|broadcast)\(", line)]
            new[-1].unlink()        # ours to make, ours to take away
            return keep[:80]

        sprint(400)                 # the JIT has seen a tick
        idle = min(sprint(1000), sprint(1000))
        results["idle_ms_per_tick"] = idle
        print(f"nothing: {idle:.4f} ms per tick")
        for name, kind, nbt, y, settle, ticks in PERF_CASES:
            tags = 'Tags:["physbench"]'
            body = "{" + (nbt + "," if nbt else "") + tags + "}"
            lines = [f"summon {kind} {fixed(PERF_X0 + 0.5 + i * 1.5)} {fixed(y)} {fixed(PERF_Z0 + 0.5 + j * 1.5)} {body}"
                     for i in range(side) for j in range(side)]
            for at in range(0, len(lines), 500):
                v.cmd(*lines[at:at + 500])
            v.cmd("say SUMMONED")
            _, before = v.until(r"\[Server\] SUMMONED", 300)
            bad = [line for line in before if "<--[HERE]" in line or "Unknown" in line or "Incorrect" in line or "Unable" in line]
            if bad:
                raise SystemExit("a summon failed:\n  " + "\n  ".join(bad[:5]))
            sprint(settle)
            took = [sprint(ticks)]
            if "falling" not in name:            # (what falls has landed by a second run)
                took.append(sprint(ticks))
                prof = profile(400)
            else:
                prof = []
            v.cmd("execute if entity @e[tag=physbench]")
            m, _ = v.until(r"Test (passed|failed)(?:, count: (\d+))?", 60)
            left = int(m.group(2) or 0)
            v.cmd("kill @e[tag=physbench]", "say KILLED")
            v.until(r"\[Server\] KILLED", 120)
            sprint(40)              # armor stands take a tick to go
            ms = min(took)
            results["cases"][name] = {"ms_per_tick": ms, "ns_per_entity_tick": (ms - idle) * 1e6 / count, "runs": took,
                                      "entities_at_the_end": left, "profile": prof}
            print(f"{name}: {ms:.4f} ms per tick with {count} of them ({left} left at the end) -> "
                  f"{(ms - idle) * 1e6 / count:.0f} ns per entity per tick")
        results["idle_after_ms_per_tick"] = sprint(1000)
        v.cmd(f"forceload remove {PERF_X0 - 16} {PERF_Z0 - 16} {x1} {z1}")
    finally:
        if bot:
            bot.alive = False
        v.stop()
    Path(out_path).write_text(json.dumps(results, indent=1))
    print(f"wrote {out_path}")


# ----------------------------------------------------------------------------- what a viewer is told

def wire(out_path: str) -> None:
    """What a vanilla server tells a player about an item that is put on the ground beside it and
    lies there: every packet about it for 15 seconds. An item at rest falls for three ticks and
    is stopped by the ground in the fourth (ItemEntity.tick moves it only every fourth tick),
    and each time that is a change of velocity its viewers hear of. Recorded on 26.3: of four
    items made a tick apart, three are sent a velocity twice a second - (0, -0.04, 0) and
    (0, 0, 0) in turn for the first, -0.08 and -0.12 for the next two - and the fourth never."""
    v = Vanilla(Path(out_path).with_suffix(".server.log"))
    bot = None
    out = {"items": []}
    try:
        v.until(r"Done \(", 180)
        bot = Watcher("PhysWire")
        bot.join()
        threading.Thread(target=bot.run, daemon=True).start()
        bot.c.send("player_loaded")
        v.cmd(f"tp PhysWire {fixed(BOT_AT[0])} {fixed(BOT_AT[1])} {fixed(BOT_AT[2])}")
        v.until(r"Teleported PhysWire", 20)
        time.sleep(2.0)
        with bot.lock:
            bot.packets.clear()
        t0 = time.time()
        # Four of them, a tick apart: where in its round of four an item's update falls depends on when it was made.
        for i in range(4):
            v.cmd(f"summon item {fixed(BOT_AT[0] + 3.5 + i)} {fixed(BOT_AT[1])} {fixed(BOT_AT[2] + 3.5)} "
                  '{Item:{id:"minecraft:stone",count:1},PickupDelay:32767s,Tags:["physwire"]}')
            time.sleep(0.05)
        time.sleep(15.0)
        with bot.lock:
            packets = list(bot.packets)
        v.cmd("kill @e[tag=physwire]")
        time.sleep(0.5)
        by_id: dict[int, list] = {}
        for name, data in packets:
            if name not in ("add_entity", "set_entity_motion", "move_entity_pos", "entity_position_sync", "set_entity_data", "remove_entities"):
                continue
            r = mc.Reader(bytes.fromhex(data))
            if name == "remove_entities":
                continue
            eid = r.varint()
            what: object = None
            if name == "add_entity":
                r.take(16)
                what = r.varint()        # its type: what else lives near the bot is left out below
            if name == "set_entity_motion":
                what = [round(c, 5) for c in mc.read_lp_vec3(r)]
            elif name == "move_entity_pos":
                r.varint()
                what = [r.i16(), r.i16(), r.i16()]
            elif name == "entity_position_sync":
                r.varint()
                what = [r.f64(), r.f64(), r.f64()]
            by_id.setdefault(eid, []).append((name, what))
        for eid, log in sorted(by_id.items()):
            if log[0] != ("add_entity", mc.ENTITY_TYPE["kItem"]):
                continue
            out["items"].append({"id": eid, "packets": log})
            motions = [w for n, w in log if n == "set_entity_motion"]
            print(f"item {eid}: {len(log)} packets in {time.time() - t0:.0f} s; velocities sent: {motions[:12]}{' ...' if len(motions) > 12 else ''}")
            print(f"    others: {[(n, w) for n, w in log if n not in ('set_entity_motion', 'add_entity')][:8]}")
    finally:
        if bot:
            bot.alive = False
        v.stop()
    Path(out_path).write_text(json.dumps(out, indent=1))


def main() -> int:
    a = sys.argv[1:]
    if len(a) == 2 and a[0] == "wire":
        wire(a[1])
        return 0
    if len(a) >= 2 and a[0] == "perf":
        perf(a[1], int(a[2]) if len(a) > 2 else 10000)
        return 0
    if len(a) >= 2 and a[0] == "record":
        only = a[a.index("--only") + 1] if "--only" in a else None
        record(a[1], only)
        return 0
    if len(a) == 3 and a[0] == "emit":
        emit(a[1], a[2])
        return 0
    if a[:1] == ["list"]:
        # (A lot has its plots when it is recorded; all the lots together are more than there are plots.)
        only = a[a.index("--only") + 1] if "--only" in a else None
        scs = [s for s in scenarios() if not only or re.search(only, s.name)]
        if only:
            place(scs)
        for sc in scs:
            print(f"{sc.name:32s} {sc.kind:12s} " + (f"at {sc.origin} " if only else "") + f"ticks {sc.ticks}")
        print(f"{len(scs)} scenarios")
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
