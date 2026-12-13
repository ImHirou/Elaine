# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what a mob's mind reads off a block state and off its own type (docs/conventions/mob-ai.md,
pathfinding.md).

Emitted (included by src/ai/):
  mobs.hpp         path::PathType's constants with their ids and default maluses; path::kState (one byte a block
                   state: its path type and the three bits of isPathfindable); path::kFloor (how high its collision
                   shape reaches: the floor of the cell above); mobs::kMalus (per entity type, what each path type
                   costs it: the maluses its classes' constructors set)
  state_path.bin   path::kState
  state_floor.bin  path::kFloor

Nothing here is computed: a state's path type is what the extractor was answered by
WalkNodeEvaluator.getPathTypeFromState itself (gamedata `states.path_type`), and whether a state can be walked,
swum or flown through by BlockState.isPathfindable (`states.pathfindable`).

The search itself is a port by hand (src/ai/path.cpp, walk_nodes.cpp) of the classes in PORTED: it is right for
the bytecode it was read from. `generate` holds each of them to what it was then - a class that reads otherwise
stops it, with the word to read the class again.
"""
from __future__ import annotations

import hashlib
import re
import zipfile

import gen_physics
import mcgen
import pseudo
from mcgen import die, jar_for

PATH_TYPE = "net.minecraft.world.level.pathfinder.PathType"
# PathType in the order of its ids, with what each costs a mob that says nothing else (PathType.getMalus).
PATH_TYPES = [
    ("BLOCKED", -1.0), ("OPEN", 0.0), ("WALKABLE", 0.0), ("WALKABLE_DOOR", 0.0), ("TRAPDOOR", 0.0), ("POWDER_SNOW", -1.0),
    ("ON_TOP_OF_POWDER_SNOW", 0.0), ("FENCE", -1.0), ("LAVA", -1.0), ("WATER", 8.0), ("WATER_BORDER", 8.0), ("RAIL", 0.0),
    ("UNPASSABLE_RAIL", -1.0), ("FIRE_IN_NEIGHBOR", 8.0), ("FIRE", 16.0), ("DAMAGING_IN_NEIGHBOR", 8.0), ("DAMAGING", -1.0),
    ("DOOR_OPEN", 0.0), ("DOOR_WOOD_CLOSED", -1.0), ("DOOR_IRON_CLOSED", -1.0), ("BREACH", 4.0), ("LEAVES", -1.0),
    ("STICKY_HONEY", 8.0), ("COCOA", 0.0), ("DAMAGE_CAUTIOUS", 0.0), ("ON_TOP_OF_TRAPDOOR", 0.0),
    ("BIG_MOBS_CLOSE_TO_DANGER", 4.0),
]
# What WalkNodeEvaluator.checkNeighbourBlocks looks for around a cell that would be WALKABLE: a section that
# holds no state of these types has nothing for it to find (Chunk::danger_sections).
DANGER = ("DAMAGING", "FIRE", "LAVA", "WATER", "DAMAGE_CAUTIOUS")

# The classes src/ai is a port of, each with the digest of its bytecode as it was read (javap -p -c -constants,
# less the numbers of its constant pool). A new one: read the class again (mcgen.py pseudo <class>), port what
# changed, then enter the digest `generate` names.
PORTED = {
    "net.minecraft.world.level.pathfinder.BinaryHeap": "78d52a680c93",
    "net.minecraft.world.level.pathfinder.Node": "cdb4afe73872",
    "net.minecraft.world.level.pathfinder.Target": "ce47c529c8cf",
    "net.minecraft.world.level.pathfinder.Path": "bde0e41858a8",
    "net.minecraft.world.level.pathfinder.PathFinder": "cc58dee729f8",
    "net.minecraft.world.level.pathfinder.NodeEvaluator": "f9321f992bb9",
    "net.minecraft.world.level.pathfinder.WalkNodeEvaluator": "97ceadd20c6b",
    "net.minecraft.world.level.pathfinder.PathfindingContext": "1aefa1716f0f",
}

# Mob.setPathfindingMalus as a class's constructor calls it: what a path type costs every mob of that class,
# where that is not PathType's own. The class nearest the entity's own counts (a constructor runs after its
# superclass's).
MALUS = {
    "Animal": {"FIRE_IN_NEIGHBOR": 16.0, "FIRE": -1.0},
    "Chicken": {"WATER": 0.0},
    "AgeableWaterCreature": {"WATER": 0.0},
    "WaterAnimal": {"WATER": 0.0},
    "Fox": {"DAMAGING_IN_NEIGHBOR": 0.0, "DAMAGING": 0.0},
    "Wolf": {"POWDER_SNOW": -1.0, "ON_TOP_OF_POWDER_SNOW": -1.0},
    "Enderman": {"WATER": -1.0},
    "Ravager": {"LEAVES": 0.0},
    "Strider": {"WATER": -1.0, "LAVA": 0.0, "FIRE_IN_NEIGHBOR": 0.0, "FIRE": 0.0},
    "AbstractPiglin": {"FIRE_IN_NEIGHBOR": 16.0, "FIRE": -1.0},
    "WitherSkeleton": {"LAVA": 8.0},
    "Drowned": {"WATER": 0.0},
    "ZombifiedPiglin": {"LAVA": 8.0},
    "AbstractVillager": {"FIRE_IN_NEIGHBOR": 16.0, "FIRE": -1.0},
    "CopperGolem": {"FIRE_IN_NEIGHBOR": 16.0, "DAMAGING_IN_NEIGHBOR": 16.0, "FIRE": -1.0},
    "Turtle": {"WATER": 0.0, "DOOR_IRON_CLOSED": -1.0, "DOOR_WOOD_CLOSED": -1.0, "DOOR_OPEN": -1.0},
    "Bee": {"FIRE": -1.0, "WATER": -1.0, "WATER_BORDER": 16.0, "COCOA": -1.0, "FENCE": -1.0},
    "Parrot": {"FIRE_IN_NEIGHBOR": -1.0, "FIRE": -1.0, "COCOA": -1.0},
    "Blaze": {"WATER": -1.0, "LAVA": 8.0, "FIRE_IN_NEIGHBOR": 0.0, "FIRE": 0.0},
    "Guardian": {"WATER": 0.0},
    "Goat": {"POWDER_SNOW": -1.0, "ON_TOP_OF_POWDER_SNOW": -1.0},
    "Frog": {"WATER": 4.0, "TRAPDOOR": -1.0},
    "Axolotl": {"WATER": 0.0},
    "Sniffer": {"WATER": -1.0, "ON_TOP_OF_POWDER_SNOW": -1.0, "DAMAGE_CAUTIOUS": -1.0},
    "Warden": {"UNPASSABLE_RAIL": 0.0, "DAMAGING": 8.0, "POWDER_SNOW": 8.0, "LAVA": 8.0, "FIRE": 0.0, "FIRE_IN_NEIGHBOR": 0.0},
    "Breeze": {"ON_TOP_OF_TRAPDOOR": -1.0, "FIRE": -1.0},
    "AbstractNautilus": {"WATER": 0.0},
}
# ...and who calls it anywhere else: a malus that changes while a mob lives is its port's to make, with the
# mob (or the goal) - until then the type's row is what its constructors set. {class: the methods}.
MALUS_ELSEWHERE = {
    "Sniffer": {"onPathfindingStart", "onPathfindingDone"},      # water costs it nothing for the length of a search
    "Creaking": {"setTransient"},                                # one a heart made walks through what hurts
    "FollowMobGoal": {"start", "stop"},                          # water is free while it follows, and its own again
    "FollowOwnerGoal": {"start", "stop"},
    "AmphibiousNodeEvaluator": {"prepare", "done"},              # water is free to what swims while it searches
}


def _digest(version: str, cls: str) -> str:
    text = mcgen.javap_text(version, ["-p", "-c", "-constants"], [cls])
    text = re.sub(r"#\d+(,\s*\d+)?", "#", text)
    text = "\n".join(line for line in text.splitlines() if not line.startswith("Compiled from"))
    return hashlib.sha256(text.encode()).hexdigest()[:12]


def _malus_calls(version: str) -> dict[str, dict[str, list]]:
    """{class: {method: [(path type, malus)]}} of every class of the jar that names setPathfindingMalus."""
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        named = sorted(n[:-6].replace("/", ".") for n in z.namelist()
                       if n.startswith("net/minecraft/") and n.endswith(".class") and b"setPathfindingMalus" in z.read(n))
    out: dict[str, dict[str, list]] = {}
    for fq in named:
        short = fq.rsplit(".", 1)[1]
        method = ""
        for line in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [fq]), None, fields=False).splitlines():
            m = re.match(r"^  (?! )(?:[\w.$<>\[\]?, ]+ )?([\w$<>]+)\(.*\)(?: \{|;)$", line)
            if m:
                method = "<init>" if m.group(1) == short else m.group(1)
                continue
            m = re.search(r"setPathfindingMalus\((.*)\);?$", line)
            if not m:
                continue
            args = re.fullmatch(r"PathType\.(\w+), (-?[\d.]+)f?", m.group(1))
            out.setdefault(short, {}).setdefault(method, []).append((args.group(1), float(args.group(2))) if args else m.group(1))
    return out


def emit(hdr: str, version: str, game: dict, static_regs: dict, fluid_tags: dict, cfloat32) -> dict:
    """`fluid_tags`: the fluid tags, flattened to ids."""
    entity_ids = {name.split(":", 1)[1]: e["protocol_id"] for name, e in static_regs["minecraft:entity_type"]["entries"].items()}
    block_ids = static_regs["minecraft:block"]["entries"]
    block_names = sorted(block_ids, key=lambda name: block_ids[name]["protocol_id"])
    states = game["states"]
    n = states["state_count"]
    cols = states["columns"]

    # ---- PathType
    enum = game["enums"].get(PATH_TYPE)
    if enum is None:
        die(f"gamedata has no enum {PATH_TYPE} - run: mcgen.py gamedata")
    if [(c["name"], c["id"], float(c["malus"])) for c in enum] != [(name, i, malus) for i, (name, malus) in enumerate(PATH_TYPES)]:
        die("PathType is not what gen_mobs.PATH_TYPES has: a constant that is new, or a malus that changed - read "
            "WalkNodeEvaluator again for what it does with it, then update PATH_TYPES\n"
            f"       the jar: {[(c['name'], c['malus']) for c in enum]}")
    if states["legend"]["path_type"] != [name for name, _ in PATH_TYPES] or states["legend"]["pathfindable"] != ["LAND", "WATER", "AIR"]:
        die("gamedata states.path_type / pathfindable are not in PathType's and PathComputationType's order - run: mcgen.py gamedata")
    if len(PATH_TYPES) > 32:
        die("path::kState keeps a path type in five bits")
    if len(cols["path_type"]) != n or len(cols["pathfindable"]) != n:
        die("gamedata states.path_type: not a value a state - run: mcgen.py gamedata")
    # Where WalkNodeEvaluator asks FluidTags.ENTITY_FLOATABLE the port asks for water (world::holds_water).
    if set(fluid_tags.get("minecraft:entity_floatable", ())) != set(fluid_tags["minecraft:water"]):
        die("the fluid tag #entity_floatable is no longer #water: src/ai/walk_nodes.cpp asks world::holds_water for it")

    # A section says of itself whether it holds a fluid (Chunk::fluid_sections) and whether it has held anything
    # else of DANGER (danger_sections): water and lava must be fluids for that to be all of it.
    dry = [i for i in range(n) if PATH_TYPES[cols["path_type"][i]][0] in ("WATER", "LAVA") and cols["fluid_state"][i] == 0]
    if dry:
        die(f"states {dry[:8]} are WATER or LAVA to a path and hold no fluid: world::Dimension::holds takes kDanger from the fluids")

    # ---- the classes the port was read from
    for cls, digest in PORTED.items():
        now = _digest(version, cls)
        if now != digest:
            die(f"{cls} is not the class src/ai was ported from (its bytecode reads {now}, gen_mobs.PORTED has {digest}):\n"
                f"       read it again (mcgen.py pseudo {cls}), port what changed, then enter {now}")

    # ---- per state
    state_path = bytes(cols["path_type"][i] | cols["pathfindable"][i] << 5 for i in range(n))
    # The top of a state's collision shape, as nobody in particular meets it (WalkNodeEvaluator.getFloorLevel:
    # "shape.isEmpty() ? 0 : shape.max(Axis.Y)" of getCollisionShape(level, pos)). One whose shape is its block
    # entity's is asked of the dimension (kFloorAsk).
    moving = {i for i in range(n) if game["blocks"][block_names[cols["block"][i]]]["class"][0] in gen_physics.MOVING_SHAPE}
    tops = [0.0]
    floor = bytearray(n)
    for i in range(n):
        shape = cols["collision_shape"][i]
        boxes = states["shapes"][shape] if shape >= 0 else []
        top = max((b[4] for b in boxes), default=0.0)
        if i in moving:
            floor[i] = 0xFF
            continue
        if top not in tops:
            tops.append(top)
        floor[i] = tops.index(top)
    if len(tops) >= 0xFF:
        die("path::kFloor is a byte: more heights of collision shapes than it counts")

    # ---- maluses, by class and then by entity type
    calls = _malus_calls(version)
    for cls, methods in sorted(calls.items()):
        ctor = methods.get("<init>", [])
        if any(isinstance(c, str) for c in ctor):
            die(f"{cls}'s constructor sets a malus that is no constant: {ctor} - read it, then gen_mobs.MALUS")
        if dict(ctor) != MALUS.get(cls, {}):
            die(f"{cls}'s constructor sets other maluses than gen_mobs.MALUS has: {ctor}")
        if set(methods) - {"<init>"} != MALUS_ELSEWHERE.get(cls, set()):
            die(f"{cls} sets a malus in {sorted(set(methods) - {'<init>'})}: read them, then gen_mobs.MALUS_ELSEWHERE")
    gone = (set(MALUS) | set(MALUS_ELSEWHERE)) - set(calls)
    if gone:
        die(f"gen_mobs.MALUS / MALUS_ELSEWHERE name classes that set no malus any more: {sorted(gone)}")
    index = {name: i for i, (name, _) in enumerate(PATH_TYPES)}
    rows: list[tuple] = [tuple(malus for _, malus in PATH_TYPES)]
    row_of = [0] * len(entity_ids)
    notes = {0: ["PathType's own"]}
    for t in game["entities"]["types"]:
        if "Mob" not in t["class"]:
            continue
        row = list(rows[0])
        for cls in reversed(t["class"]):
            for name, malus in MALUS.get(cls, {}).items():
                row[index[name]] = malus
        row = tuple(row)
        if row not in rows:
            rows.append(row)
        row_of[entity_ids[t["name"].split(":", 1)[1]]] = rows.index(row)
        notes.setdefault(rows.index(row), []).append(t["name"].split(":", 1)[1])

    def const(name: str) -> str:
        return "k" + "".join(p.capitalize() for p in name.split("_"))

    o = [hdr, """
#include "entities.hpp"

// What a mob's pathfinder reads off a block state and off its own type (tools/mcgen/gen_mobs.py).
namespace proto::gen::path {

// ---- net.minecraft.world.level.pathfinder.PathType, by id
"""]
    for i, (name, _) in enumerate(PATH_TYPES):
        o.append(f"inline constexpr unsigned {const(name)} = {i};\n")
    o.append(f"inline constexpr unsigned kTypeCount = {len(PATH_TYPES)};\n"
             "// PathType.getMalus(): what a type costs a mob whose classes say nothing else. Below nought: it does not go there.\n"
             "inline constexpr float kDefaultMalus[kTypeCount] = {" + ", ".join(cfloat32(m) for _, m in PATH_TYPES) + "};\n"
             "inline constexpr const char* kTypeNames[kTypeCount] = {\n")
    for i in range(0, len(PATH_TYPES), 6):
        o.append("    " + ", ".join(f'"{name}"' for name, _ in PATH_TYPES[i:i + 6]) + ",\n")
    o.append("};\n// The types WalkNodeEvaluator.checkNeighbourBlocks looks for around a cell: a bit a type.\n"
             "inline constexpr unsigned kDanger = " + " | ".join(f"1u << {const(name)}" for name in DANGER) + ";\n")
    o.append("""
// ---- kState[state]: WalkNodeEvaluator.getPathTypeFromState in the low five bits, then BlockState.isPathfindable
// of LAND, WATER and AIR.
inline constexpr unsigned char kTypeMask = 0x1F;
inline constexpr unsigned char kByLand = 0x20, kByWater = 0x40, kByAir = 0x80;
inline constexpr unsigned char kState[] = {
#embed "state_path.bin"
};
// ---- kFloor[state]: how high the state's collision shape reaches in its cell, as nobody in particular meets it -
// kFloorTops of it; kFloorAsk: the shape is its block entity's (world::Dimension::moving_shape).
inline constexpr unsigned char kFloorAsk = 0xFF;
inline constexpr unsigned char kFloor[] = {
#embed "state_floor.bin"
};
""")
    o.append(f"inline constexpr double kFloorTops[{len(tops)}] = {{" + ", ".join(repr(t) for t in tops) + "};\n")
    o.append("\n}  // namespace proto::gen::path\n\nnamespace proto::gen::mobs {\n\n"
             "// ---- Mob.getPathfindingMalus: what each path type costs an entity type - kMalus[kMalusRow[type]] - as the\n"
             "// constructors of its classes set it (Mob.setPathfindingMalus). A type that is no Mob has PathType's own.\n"
             f"inline constexpr float kMalus[{len(rows)}][path::kTypeCount] = {{\n")
    for i, row in enumerate(rows):
        o.append("    {" + ", ".join(cfloat32(m) for m in row) + "},  // " + ", ".join(notes[i])[:120] + "\n")
    o.append("};\ninline constexpr unsigned char kMalusRow[entity_type::kCount] = {\n")
    for i in range(0, len(row_of), 32):
        o.append("    " + ", ".join(str(r) for r in row_of[i:i + 32]) + ",\n")
    o.append("};\n\n}  // namespace proto::gen::mobs\n")
    return {"mobs.hpp": "".join(o), "state_path.bin": state_path, "state_floor.bin": bytes(floor)}

