# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what natural spawning reads (docs/conventions/spawning.md) -> spawning.hpp, state_spawn.bin.

  the categories       MobCategory, by ordinal: how many a player's chunks hold, who is friendly, who stays
  a state              spawning::kState: who may spawn on it (BlockBehaviour.Properties.isValidSpawn - `gamedata`
                       states.valid_spawn), whether a mob may stand in it (NaturalSpawner.isValidEmptySpawnBlock,
                       less what its type is immune to), what burns, what hurts, what a start may not be in
  an entity type       spawning::kTypes: its category, where SpawnPlacements puts it and by which rule, what its
                       classes say of a place (getWalkTargetValue, checkSpawnObstruction), how many spawn together
  a biome              what spawns there, by category (the biome's `gameplay/natural_mob_spawns`), and how
                       likely a chunk of it is made with animals (`gameplay/creature_world_gen_spawn_probability`)

A rule is entered in RULES by the method SpawnPlacements registers, a class's own answer in WALK - each held to
the bytecode it was read from. A type whose rule, or a method of whose classes, is not entered spawns nowhere
(kNatural is not set), and the generator says which those are. What is ported of the classes themselves -
NaturalSpawner, its state, the placement types - is PORTED: a digest a class.
"""

from __future__ import annotations

import hashlib
import json
import re
import zipfile

import gen_mobs
import mcgen
import pseudo
from mcgen import die, jar_for

ENTITY = "net.minecraft.world.entity."
CATEGORIES = ["monster", "creature", "ambient", "axolotls", "underground_water_creature", "water_creature", "water_ambient", "misc"]
PLACEMENTS = ["NO_RESTRICTIONS", "IN_WATER", "IN_LAVA", "ON_GROUND"]
HEIGHTMAPS = {"MOTION_BLOCKING_NO_LEAVES": "kMotionBlockingNoLeaves", "MOTION_BLOCKING": "kMotionBlocking"}

# The classes src/server/spawning.cpp and spawn_rules.cpp are ports of, whole: a digest of each (gen_mobs._digest).
PORTED = {
    "net.minecraft.world.level.NaturalSpawner": "e71c8a2da685",
    "net.minecraft.world.level.NaturalSpawner$SpawnState": "854e8eb16354",
    "net.minecraft.world.level.LocalMobCapCalculator": "a8b916a5721c",
    "net.minecraft.world.level.LocalMobCapCalculator$MobCounts": "132f71282630",
    "net.minecraft.world.entity.SpawnPlacementTypes": "5b680252ffbc",
    "net.minecraft.world.entity.SpawnPlacementTypes$1": "ec127880b7b0",
    "net.minecraft.world.entity.MobCategory": "0d073152b531",
    "net.minecraft.world.entity.AgeableMob$AgeableMobGroupData": "4fa8057f0fa4",
    "net.minecraft.world.entity.monster.spider.Spider$SpiderEffectsGroupData": "32dd1f86f162",
}

# Methods of classes that are not ported whole: (class, method) -> a digest of its lines as `pseudo` prints them.
METHODS = {
    ("net.minecraft.world.entity.SpawnPlacements", "isSpawnPositionOk"): "ad9bb5960289",
    ("net.minecraft.world.entity.SpawnPlacements", "checkSpawnRules"): "aff8f787889e",
    ("net.minecraft.world.entity.Mob", "checkSpawnRules"): "f58b7c3af621",
    ("net.minecraft.world.entity.Mob", "checkSpawnObstruction"): "1d24003068ad",
    ("net.minecraft.world.entity.Mob", "getMaxSpawnClusterSize"): "98a16856d12a",
    ("net.minecraft.world.entity.Mob", "isMaxGroupSizeReached"): "6be2e46a3d07",
    ("net.minecraft.world.entity.Mob", "checkMobSpawnRules"): "314f69db95cc",
    ("net.minecraft.world.entity.PathfinderMob", "checkSpawnRules"): "ab96f96ea226",
    ("net.minecraft.world.entity.AgeableMob", "finalizeSpawn"): "e1b3fc301958",
    ("net.minecraft.world.entity.animal.Animal", "isBrightEnoughToSpawn"): "fdd7f4502297",
    ("net.minecraft.world.entity.monster.Monster", "isDarkEnoughToSpawn"): "9cbdf025705c",
    ("net.minecraft.world.entity.EntityType", "isBlockDangerous"): "462e70ae24df",
    ("net.minecraft.world.entity.EntityType", "getSpawnAABB"): "51df1ba212fe",
    ("net.minecraft.world.level.pathfinder.NodeEvaluator", "isBurningBlock"): "72f283c9204f",
    ("net.minecraft.world.level.block.CampfireBlock", "isLitCampfire"): "e421c8728743",
    ("net.minecraft.world.level.block.TurtleEggBlock", "onSand"): "ab2f3b6767a7",
    ("net.minecraft.world.level.block.TurtleEggBlock", "isSand"): "7eeb1110f65f",
    ("net.minecraft.server.level.ServerChunkCache", "tickSpawningChunk"): "16e666f85610",
    ("net.minecraft.server.level.ChunkMap", "collectSpawningChunks"): "7ee205562141",
    ("net.minecraft.server.level.ChunkMap", "getPlayersCloseForSpawning"): "4181a23262fb",
    ("net.minecraft.server.level.ChunkMap", "playerIsCloseEnoughForSpawning"): "f5f9619a0518",
    ("net.minecraft.server.level.ServerLevel", "canSpawnEntitiesInChunk"): "9b813082c1c4",
    ("net.minecraft.server.level.ServerLevel", "isSpawningMonsters"): "c8bef6927ec7",
    ("net.minecraft.world.level.levelgen.NoiseBasedChunkGenerator", "spawnOriginalMobs"): "56f8672170b9",
    ("net.minecraft.world.level.levelgen.FlatLevelSource", "spawnOriginalMobs"): "e3b0c44298fc",
}

# ---- the rules SpawnPlacements registers, by the method: (kind, what it asks, a digest of the method's lines).
#   bright_on <block tag>   the block below is of the tag, and the light there is over eight (Animal.isBrightEnoughToSpawn)
#   polar_bear              where the biome is #polar_bears_spawn_on_alternate_blocks: bright, on that tag - else an animal's
#   turtle                  under four over the sea, on #sand, bright
#   monster                 dark enough (Monster.isDarkEnoughToSpawn: three draws), on a block that lets it spawn
#   surface_monster         ...and under the sky
#   mob                     on a block that lets it spawn (Mob.checkMobSpawnRules)
RULES = {
    "Animal.checkAnimalSpawnRules": ("bright_on", "animals_spawnable_on", "508c902d0c4c"),
    "MushroomCow.checkMushroomSpawnRules": ("bright_on", "mooshrooms_spawnable_on", "b16b30657f43"),
    "Armadillo.checkArmadilloSpawnRules": ("bright_on", "armadillo_spawnable_on", "6b5ef882705a"),
    "Camel.checkCamelSpawnRules": ("bright_on", "camels_spawnable_on", "0a439eb9a8a9"),
    "Fox.checkFoxSpawnRules": ("bright_on", "foxes_spawnable_on", "f5c93e2731ea"),
    "Frog.checkFrogSpawnRules": ("bright_on", "frogs_spawnable_on", "b2f02a299ecc"),
    "Goat.checkGoatSpawnRules": ("bright_on", "goats_spawnable_on", "262d52b5ee24"),
    "Parrot.checkParrotSpawnRules": ("bright_on", "parrots_spawnable_on", "39db55e1936d"),
    "Rabbit.checkRabbitSpawnRules": ("bright_on", "rabbits_spawnable_on", "d6e73d21971a"),
    "Wolf.checkWolfSpawnRules": ("bright_on", "wolves_spawnable_on", "a49a060bf6fd"),
    "PolarBear.checkPolarBearSpawnRules": ("polar_bear", "polar_bears_spawnable_on_alternate", "a6fb81493005"),
    "Turtle.checkTurtleSpawnRules": ("turtle", "sand", "9bdb9bf05d75"),
    "Monster.checkMonsterSpawnRules": ("monster", None, "30222ef5bb2d"),
    "Monster.checkSurfaceMonstersSpawnRules": ("surface_monster", None, "64cfa928d7e1"),
    "Monster.checkAnyLightMonsterSpawnRules": ("mob", None, "e82f4e25414f"),
    "Mob.checkMobSpawnRules": ("mob", None, "314f69db95cc"),
}
RULE_KINDS = ["none", "bright_on", "polar_bear", "turtle", "monster", "surface_monster", "mob", "unported"]

# ---- what a class answers of a place: getWalkTargetValue by the class that declares it (the nearest of a type's
# chain decides) -> a kind of spawn_rules.cpp, and a digest of the method's lines.
#   animal, mooshroom, monster   as gen_mobs.WALK_VALUES (Game::walk_target_value)
#   turtle                       water or sand below is ten, else the light (it is never "going home" where it spawns)
WALK = {
    "PathfinderMob": ("none", "c79af3738d5b"),
    "Animal": ("animal", "465c62106be2"),
    "MushroomCow": ("mooshroom", "6aca16a35992"),
    "Monster": ("monster", "69f8696abf9b"),
    "Turtle": ("turtle", "428fb231e362"),
}
WALK_KINDS = ["none", "animal", "mooshroom", "monster", "turtle", "unported"]
# The methods a class may have of its own that decide whether, and how many of, its type spawn: one that is
# declared below these classes and is not entered above takes the type out (kNatural).
OWN = ("getWalkTargetValue", "checkSpawnObstruction", "checkSpawnRules", "getMaxSpawnClusterSize", "isMaxGroupSizeReached")
BASE = {"getWalkTargetValue": "PathfinderMob", "checkSpawnObstruction": "Mob", "checkSpawnRules": "PathfinderMob",
        "getMaxSpawnClusterSize": "Mob", "isMaxGroupSizeReached": "Mob"}


def _methods(version: str, cls: str) -> dict[str, list[str]]:
    """{method: its lines} of a class as `pseudo` prints them, labels included (gen_mobs._methods stops at the
    first label); a name that is overloaded keeps all its bodies."""
    short = cls.rsplit(".", 1)[1]
    out: dict[str, list[str]] = {}
    name = None
    for line in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [cls]), None, fields=False).splitlines():
        m = re.match(r"^  (?! )(?:[\w.$<>\[\]?, ]+ )?([\w$<>]+)\(.*\)(?: \{|;)$", line)
        if m:
            name = m.group(1)
            if name != short:
                out.setdefault(name, [])
            continue
        if re.fullmatch(r"  L\d+:", line):
            if name and name != short:
                out[name].append(line.strip())
            continue
        if line.startswith("  ") and not line.startswith("   "):     # (a field, the static block, a closing brace)
            name = None
            continue
        if name and name != short and line.startswith("    "):
            out[name].append(line.strip())
    return out


def _lines_digest(lines: list[str]) -> str:
    return hashlib.sha256("\n".join(lines).encode()).hexdigest()[:12]


def _held(version: str, problems: list[str]) -> None:
    for cls, want in PORTED.items():
        got = gen_mobs._digest(version, cls)
        if got != want:
            problems.append(f'PORTED["{cls}"]: the class reads {got}')
    cache: dict[str, dict] = {}
    for (cls, method), want in METHODS.items():
        lines = cache.setdefault(cls, _methods(version, cls)).get(method)
        if lines is None:
            problems.append(f"METHODS: {cls} has no {method}")
        elif _lines_digest(lines) != want:
            problems.append(f'METHODS[("{cls}", "{method}")]: the method reads {_lines_digest(lines)}\n         ' + "\n         ".join(lines))


def _declared(version: str) -> dict[str, dict[str, list[str]]]:
    """{simple class name: {method: lines}} of every entity class that declares one of OWN."""
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        named = sorted(n[:-6].replace("/", ".") for n in z.namelist()
                       if n.startswith("net/minecraft/world/entity/") and n.endswith(".class")
                       and any(m.encode() in z.read(n) for m in OWN))
    out: dict[str, dict[str, list[str]]] = {}
    for fq in named:
        methods = _methods(version, fq)
        own = {m: methods[m] for m in OWN if m in methods}
        if own:
            out[fq.rsplit(".", 1)[1]] = own
    return out


def _registrations(version: str) -> dict[str, tuple[str, str, str]]:
    """{entity type: (placement, heightmap, 'Class.method')} of SpawnPlacements.<clinit>."""
    out = {}
    text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [ENTITY + "SpawnPlacements"]), None, fields=False)
    for line in text.splitlines():
        if "register(" not in line or "EntityTypes." not in line:
            continue
        m = re.fullmatch(r"\s*register\(EntityTypes\.(\w+), SpawnPlacementTypes\.(\w+), Heightmap\$Types\.(\w+), &(\w+)\.(\w+)\);", line)
        if not m:
            die(f"gen_spawning: SpawnPlacements registers a type in a way that is not read: {line.strip()}")
        out["minecraft:" + m.group(1).lower()] = (m.group(2), m.group(3), f"{m.group(4)}.{m.group(5)}")
    if len(out) < 50:
        die("gen_spawning: SpawnPlacements.<clinit> was not read (under fifty registrations)")
    return out


def emit(hdr: str, version: str, game: dict, static_regs: dict, block_tags: dict, biome_tags: dict, cfloat32, data) -> dict:
    """`block_tags`, `biome_tags`: flattened to ids (a biome's: its place among the names, sorted). `data`: gen.VanillaData."""
    problems: list[str] = []
    _held(version, problems)
    states = game["states"]
    cols = states["columns"]
    n = states["state_count"]
    types = sorted(game["entities"]["types"], key=lambda t: t["id"])
    type_ids = {t["name"]: t["id"] for t in types}
    fq_of = {fq.rsplit(".", 1)[1]: fq for fq in game["entities"]["classes"]}
    block_ids = {name: e["protocol_id"] for name, e in static_regs["minecraft:block"]["entries"].items()}
    blocks = game["blocks"]

    cats = game["entities"]["categories"]
    if [c["name"] for c in cats] != CATEGORIES:
        die(f"gen_spawning: MobCategory is {[c['name'] for c in cats]}, not gen_spawning.CATEGORIES")

    # ---- a state
    if "valid_spawn" not in cols or "valid_spawn" not in states["legend"]:
        die("gamedata has no states.valid_spawn - run: mcgen.py gamedata")
    legend = states["legend"]["valid_spawn"]
    if sorted(x for x in legend if isinstance(x, str)) != ["all", "none"]:
        die(f"gen_spawning: states.valid_spawn has a legend that is not read: {legend[:3]}")
    if len(legend) > 8:
        die("gen_spawning: more than eight sets of types a block lets spawn - spawning::kState has three bits for them")
    set_types: list[list[int]] = []
    for entry in legend:
        set_types.append([] if isinstance(entry, str) else sorted(type_ids[name] for name in entry))
    none_set, all_set = legend.index("none"), legend.index("all")

    def tag(name: str) -> list[int]:
        if f"minecraft:{name}" not in block_tags:
            die(f"gen_spawning: there is no block tag #{name}")
        return sorted(block_tags[f"minecraft:{name}"])

    def lit(state: int, block: dict) -> bool:
        for p in block["properties"]:
            if p["name"] == "lit":
                return p["values"][(state - block["first_state"]) // p["stride"] % len(p["values"])] == "true"
        return False

    block_of_id = sorted(blocks.values(), key=lambda b: b["id"])
    inside = set(tag("prevent_mob_spawning_inside"))
    fire, campfires = set(tag("fire")), set(tag("campfires"))
    burning_blocks = {block_ids["minecraft:lava"], block_ids["minecraft:magma_block"], block_ids["minecraft:lava_cauldron"]}
    hurting = {block_ids[f"minecraft:{b}"] for b in ("wither_rose", "sweet_berry_bush", "cactus", "powder_snow")}
    land = states["legend"]["pathfindable"].index("LAND")
    table = bytearray(n)
    for s in range(n):
        b = cols["block"][s]
        bits = cols["valid_spawn"][s]
        if not cols["collision_full_block"][s] and not cols["signal_source"][s] and cols["fluid_state"][s] == 0 and b not in inside:
            bits |= 8
        if b in fire or b in burning_blocks or (b in campfires and lit(s, block_of_id[b])):
            bits |= 16
        if b in hurting:
            bits |= 32
        if cols["pathfindable"][s] >> land & 1:
            bits |= 64
        if cols["redstone_conductor"][s]:
            bits |= 128
        table[s] = bits
    if game["fluids"]["states"][0]["fluid"] != "minecraft:empty":
        die("gen_spawning: fluid state 0 is not the empty one")

    # ---- an entity type
    registered = _registrations(version)
    declared = _declared(version)
    rule_lines = {}
    for name in sorted(set(r[2] for r in registered.values())):
        cls, method = name.split(".")
        if name in RULES:
            lines = _methods(version, fq_of[cls] if cls in fq_of else ENTITY + cls).get(method)
            rule_lines[name] = lines
            if lines is None or _lines_digest(lines) != RULES[name][2]:
                problems.append(f'RULES["{name}"]: the method reads {_lines_digest(lines or [])}\n         ' + "\n         ".join(lines or []))
    for cls, (_, want) in WALK.items():
        lines = declared.get(cls, {}).get("getWalkTargetValue")
        if lines is None or _lines_digest(lines) != want:
            problems.append(f'WALK["{cls}"]: getWalkTargetValue reads {_lines_digest(lines or [])}\n         ' + "\n         ".join(lines or []))

    lists: list[int] = []      # block ids, one list behind another
    spans: dict[tuple, tuple[int, int]] = {}

    def span(members: list[int]) -> tuple[int, int]:
        key = tuple(members)
        if key not in spans:
            spans[key] = (len(lists), len(members))
            lists.extend(members)
        return spans[key]

    rows, left_out = [], {}
    for t in types:
        name = t["name"]
        chain = t["class"]
        why = []
        placement, heightmap, rule = "NO_RESTRICTIONS", "MOTION_BLOCKING_NO_LEAVES", None
        if name in registered:
            placement, heightmap, rule = registered[name]
        if (placement, heightmap) != (t["spawn_placement"], t["spawn_heightmap"]):
            die(f"gen_spawning: {name} is registered {placement}/{heightmap}, gamedata says {t['spawn_placement']}/{t['spawn_heightmap']}")
        if heightmap not in HEIGHTMAPS:
            die(f"gen_spawning: {name} spawns by the heightmap {heightmap}, which a chunk does not keep (world/chunk.hpp)")
        kind, rule_tag = "none", None
        if rule is not None:
            if rule in RULES:
                kind, rule_tag, _ = RULES[rule]
            else:
                kind = "unported"
                why.append(rule)
        own = {m: next((c for c in chain if m in declared.get(c, {})), None) for m in OWN}
        walk = "none"
        if own["getWalkTargetValue"]:
            if own["getWalkTargetValue"] in WALK:
                walk = WALK[own["getWalkTargetValue"]][0]
            else:
                walk = "unported"
                why.append(f"{own['getWalkTargetValue']}.getWalkTargetValue")
        for m in ("checkSpawnObstruction", "checkSpawnRules", "isMaxGroupSizeReached"):
            if own[m] and own[m] != BASE[m] and own[m] != "Mob":
                why.append(f"{own[m]}.{m}")
        cluster = 4
        if own["getMaxSpawnClusterSize"]:
            body = declared[own["getMaxSpawnClusterSize"]]["getMaxSpawnClusterSize"]
            m = re.fullmatch(r"return (\d+);", body[0]) if len(body) == 1 else None
            if m:
                cluster = int(m.group(1))
            else:
                why.append(f"{own['getMaxSpawnClusterSize']}.getMaxSpawnClusterSize")
        is_mob = "Mob" in chain
        if not is_mob:
            why = ["no Mob"]
        immune = t["fields"].get("immuneTo") or ""
        if not immune.startswith("#minecraft:"):
            die(f"gen_spawning: {name} is immune to {immune!r}, which is no block tag")
        flags = []
        if t["spawn_far_from_player"]:
            flags.append("kFar")
        if t["allowed_in_peaceful"]:
            flags.append("kPeaceful")
        if t["fire_immune"]:
            flags.append("kFireImmune")
        if t["summon"]:
            flags.append("kSummon")
        if is_mob:
            flags.append("kMob")
        if "PathfinderMob" in chain:
            flags.append("kPathfinder")
        if not why:
            flags.append("kNatural")
        elif is_mob:
            left_out[name] = why
        first, count = span(tag(rule_tag)) if rule_tag else (0, 0)
        ifirst, icount = span(tag(immune[len("#minecraft:"):]))
        scale = t["fields"].get("spawnDimensionsScale")
        if scale is None:
            die(f"gen_spawning: {name} has no spawnDimensionsScale")
        rows.append(f"    {{{CATEGORIES.index(t['category'])}, {PLACEMENTS.index(placement)}, {HEIGHTMAPS[heightmap]}, "
                    f"kRule{''.join(w.capitalize() for w in kind.split('_'))}, kWalk{walk.capitalize()}, {cluster}, "
                    f"{' | '.join(flags) or '0'}, {first}, {count}, {ifirst}, {icount}, {cfloat32(t['width'])}, {cfloat32(t['height'])}, "
                    f"{cfloat32(scale)}}},  // {name.split(':', 1)[1]}")

    # ---- a biome
    biomes = data.entries("worldgen/biome")
    entries: list[str] = []
    biome_rows, chances = [], []
    spawned: dict[str, int] = {}
    for biome in biomes:
        path = f"data/minecraft/worldgen/biome/{biome.split(':', 1)[-1]}.json"
        attributes = json.loads(data.zip.read(path)).get("attributes", {})
        spawns = attributes.get("minecraft:gameplay/natural_mob_spawns", {"spawns_by_category": {}})
        if "modifier" in spawns:
            # (MobSpawnSettingsModifier.Overlay over the dimension's, which has none: the biome's own.)
            if spawns["modifier"] != "overlay":
                die(f"gen_spawning: {biome} changes natural_mob_spawns by '{spawns['modifier']}'")
            spawns = spawns["argument"]
        by_category = spawns.get("spawns_by_category", {})
        if set(by_category) - set(CATEGORIES):
            die(f"gen_spawning: {biome} spawns in categories that are not MobCategory's: {sorted(set(by_category) - set(CATEGORIES))}")
        row = []
        for category in CATEGORIES:
            first, total = len(entries), 0
            for e in by_category.get(category, []):
                c = e["count"]
                if isinstance(c, int):
                    lo = hi = c
                elif c.get("type") == "minecraft:uniform":
                    lo, hi = c["min_inclusive"], c["max_inclusive"]
                else:
                    die(f"gen_spawning: {biome} spawns {e['type']} by a count that is not read: {c}")
                if e["type"] not in type_ids or not 0 < e["weight"] < 65536 or not 0 <= lo <= hi < 256:
                    die(f"gen_spawning: {biome}: an entry that does not fit a row: {e}")
                entries.append(f"    {{{type_ids[e['type']]}, {e['weight']}, {lo}, {hi}}},  // {biome.split(':', 1)[1]}: {e['type'].split(':', 1)[1]}")
                total += e["weight"]
                spawned[e["type"]] = spawned.get(e["type"], 0) + 1
            row.append(f"{{{first}, {len(entries) - first}, {total}}}")
        biome_rows.append(f"    {{{', '.join(row)}}},  // {biome.split(':', 1)[1]}")
        chance = attributes.get("minecraft:gameplay/creature_world_gen_spawn_probability", 0.1)
        if not isinstance(chance, (int, float)):
            die(f"gen_spawning: {biome} has a creature_world_gen_spawn_probability that is no number: {chance}")
        chances.append(cfloat32(chance))
        # (spawn_costs - the nether's soul sand valley and warped forest - are not read: PotentialCalculator is
        # not built. A biome of the overworld that had them would spawn more than vanilla lets it.)
        if spawns.get("spawn_costs") and biome not in ("minecraft:soul_sand_valley", "minecraft:warped_forest"):
            die(f"gen_spawning: {biome} has spawn_costs - NaturalSpawner.SpawnState.canSpawn is to be built (PotentialCalculator)")

    def biome_bits(name: str) -> str:
        members = biome_tags.get(f"minecraft:{name}")
        if members is None:
            die(f"gen_spawning: there is no biome tag #{name}")
        words = [0] * ((len(biomes) + 63) // 64)
        for b in members:
            words[b // 64] |= 1 << (b % 64)
        return ", ".join(f"0x{w:016X}ull" for w in words)

    overworld = json.loads(data.zip.read("data/minecraft/dimension_type/overworld.json"))
    light = overworld["monster_spawn_light_level"]
    if isinstance(light, int):
        light = {"type": "minecraft:uniform", "min_inclusive": light, "max_inclusive": light}
    if light.get("type") != "minecraft:uniform":
        die(f"gen_spawning: the overworld's monster_spawn_light_level is not read: {light}")

    if problems:
        die("gen_spawning: what was ported is not what the jar has - read it again (mcgen.py pseudo), then enter the digest:\n       "
            + "\n       ".join(problems))

    o = [hdr, "#pragma once\n\n#include \"entities.hpp\"\n\n"]
    o.append("// What natural spawning reads (tools/mcgen/gen_spawning.py; docs/conventions/spawning.md).\n")
    o.append("namespace proto::gen::spawning {\n\n")
    o.append("// ---- net.minecraft.world.entity.MobCategory, by ordinal\n")
    for i, c in enumerate(CATEGORIES):
        o.append(f"inline constexpr unsigned k{''.join(w.capitalize() for w in c.split('_'))} = {i};\n")
    o.append(f"inline constexpr unsigned kCategories = {len(CATEGORIES)};\n")
    o.append("struct Category {\n    short max;                // getMaxInstancesPerChunk: of 289 chunks, and of one player\n"
             "    bool friendly, persistent;  // isFriendly; isPersistent: it spawns on one tick in four hundred\n"
             "    short despawn_distance, no_despawn_distance;\n};\n")
    o.append("inline constexpr Category kCategory[kCategories] = {\n")
    for c in cats:
        o.append(f"    {{{c['max_per_chunk']}, {str(c['friendly']).lower()}, {str(c['persistent']).lower()}, {c['despawn_distance']}, "
                 f"{c['no_despawn_distance']}}},  // {c['name']}\n")
    o.append("};\n\n")
    o.append("// ---- a block state: kState[state]\n"
             "//   kSpawnSet   which types may spawn on it (BlockBehaviour.Properties.isValidSpawn): a set of kSpawnSets\n"
             "//   kEmpty      a mob may be in it, by all but its type: NaturalSpawner.isValidEmptySpawnBlock - no whole block,\n"
             "//               no signal source, no fluid, not of #prevent_mob_spawning_inside\n"
             "//   kBurning    NodeEvaluator.isBurningBlock      kHurting    a wither rose, a berry bush, a cactus, powder snow\n"
             "//   kLandPath   BlockState.isPathfindable(LAND)   kConductor  BlockState.isRedstoneConductor\n")
    o.append("inline constexpr unsigned char kSpawnSet = 7, kEmpty = 8, kBurning = 16, kHurting = 32, kLandPath = 64, kConductor = 128;\n")
    o.append("inline constexpr unsigned char kState[] = {\n#embed \"state_spawn.bin\"\n};\n")
    o.append(f"inline constexpr unsigned kSetNone = {none_set}, kSetAll = {all_set};  // nothing spawns on it; everything does\n")
    flat: list[int] = []
    set_rows = []
    for members in set_types:
        set_rows.append(f"{{{len(flat)}, {len(members)}}}")
        flat.extend(members)
    o.append(f"inline constexpr unsigned short kSetTypes[{max(len(flat), 1)}] = {{{', '.join(map(str, flat)) or '0'}}};  // entity types\n")
    o.append("struct Span {\n    unsigned short first, count;\n};\n")
    o.append(f"inline constexpr Span kSpawnSets[{len(set_rows)}] = {{{', '.join(set_rows)}}};  // into kSetTypes\n\n")

    o.append("// ---- an entity type: kTypes[type]\n")
    o.append("// SpawnPlacementTypes, and the heightmap a type is put on where a chunk is made with it (world::kMotionBlocking...).\n")
    o.append("inline constexpr unsigned char kNoRestrictions = 0, kInWater = 1, kInLava = 2, kOnGround = 3;\n")
    o.append("inline constexpr unsigned char kMotionBlockingNoLeaves = 0, kMotionBlocking = 1;\n")
    o.append("// The rule SpawnPlacements registers for it (gen_spawning.RULES), and its classes' getWalkTargetValue (WALK).\n")
    o.append("inline constexpr unsigned char " + ", ".join(
        f"kRule{''.join(w.capitalize() for w in k.split('_'))} = {i}" for i, k in enumerate(RULE_KINDS)) + ";\n")
    o.append("inline constexpr unsigned char " + ", ".join(f"kWalk{k.capitalize()} = {i}" for i, k in enumerate(WALK_KINDS)) + ";\n")
    o.append("//   kFar         EntityType.canSpawnFarFromPlayer   kPeaceful  isAllowedInPeaceful   kFireImmune  fireImmune\n"
             "//   kSummon      canSummon     kMob  it is a Mob    kPathfinder  a PathfinderMob: its walk value says where it may be\n"
             "//   kNatural     its rule and every method of its classes that says where and how many spawn are entered\n")
    o.append("inline constexpr unsigned char kFar = 1, kPeaceful = 2, kFireImmune = 4, kSummon = 8, kMob = 16, kPathfinder = 32, kNatural = 64;\n")
    o.append("struct Type {\n    unsigned char category, placement, heightmap, rule, walk;\n"
             "    unsigned char cluster;             // Mob.getMaxSpawnClusterSize\n"
             "    unsigned char flags;\n"
             "    unsigned short on, on_count;       // the blocks its rule asks for below it: kBlocks[on .. on + on_count)\n"
             "    unsigned short immune, immune_count;  // EntityType.immuneTo, the same\n"
             "    float width, height, scale;        // EntityType.getWidth, getHeight, spawnDimensionsScale\n};\n")
    o.append("inline constexpr Type kTypes[entity_type::kCount] = {\n" + "\n".join(rows) + "\n};\n")
    animals = span(tag("animals_spawnable_on"))
    o.append(f"inline constexpr unsigned short kBlocks[{max(len(lists), 1)}] = {{{', '.join(map(str, lists)) or '0'}}};  // block ids\n")
    o.append(f"inline constexpr Span kAnimalsOn = {{{animals[0]}, {animals[1]}}};  // #animals_spawnable_on, which a polar bear's rule falls back on\n\n")

    o.append("// ---- a biome, by its id (its place among the names, sorted): what spawns there, a category at a time -\n"
             "// MobSpawnSettings.SpawnerData in the order of the biome's file, which is the order a draw walks them in.\n")
    o.append("struct Entry {\n    unsigned short type, weight;\n    unsigned char min, max;  // how many at a time: a number, or one drawn between the two\n};\n")
    o.append(f"inline constexpr Entry kEntries[{max(len(entries), 1)}] = {{\n" + "\n".join(entries) + "\n};\n")
    o.append("struct List {\n    unsigned short first, count;  // kEntries[first .. first + count)\n    unsigned total;               // of their weights\n};\n")
    o.append(f"inline constexpr unsigned kBiomes = {len(biomes)};\n")
    o.append("inline constexpr List kSpawns[kBiomes][kCategories] = {\n" + "\n".join(biome_rows) + "\n};\n")
    o.append("// EnvironmentAttributes.CREATURE_WORLD_GEN_SPAWN_PROBABILITY of the biome (a tenth where it says nothing).\n")
    o.append(f"inline constexpr float kCreatureChance[kBiomes] = {{{', '.join(chances)}}};\n")
    o.append("// Biome tags, a bit a biome.\n")
    words = (len(biomes) + 63) // 64
    o.append(f"inline constexpr unsigned long long kPolarBearAlternate[{words}] = {{{biome_bits('polar_bears_spawn_on_alternate_blocks')}}};\n")
    o.append(f"inline constexpr unsigned long long kReducedWaterAmbient[{words}] = {{{biome_bits('reduce_water_ambient_spawns')}}};\n\n")
    o.append("// ---- the overworld's dimension type: DimensionType.monsterSpawnBlockLightLimit, monsterSpawnLightTest (uniform).\n")
    o.append(f"inline constexpr int kMonsterBlockLightLimit = {overworld['monster_spawn_block_light_limit']};\n")
    o.append(f"inline constexpr int kMonsterLightMin = {light['min_inclusive']}, kMonsterLightMax = {light['max_inclusive']};\n\n")
    o.append("}  // namespace proto::gen::spawning\n")

    in_biomes = sorted(name for name in left_out if name in spawned)
    o.insert(-1, "// What stands between a type that a biome spawns and kNatural (gen_spawning.RULES, WALK):\n" + "".join(
        f"//   {name.split(':', 1)[1]}: {', '.join(left_out[name])}\n" for name in in_biomes) + "\n")
    return {"spawning.hpp": "".join(o), "state_spawn.bin": bytes(table),
            "_stats": {"spawning": f"{sum(1 for r in rows if 'kNatural' in r)} entity types with their spawn rules entered, "
                                   f"{len(in_biomes)} that biomes spawn without (spawning.hpp lists them)"}}
