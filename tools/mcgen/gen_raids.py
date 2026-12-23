# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what a raid is made of (docs/conventions/raids.md) -> raids.hpp.

Emitted, each read off the bytecode of the class that says it: how many waves a difficulty has (Raid.getNumGroups), how many of
each type a wave (Raid$RaiderType), and of each of those types whether it may lead (PatrollingMonster.canBeLeader) and what it is
heard to celebrate with (Raider.getCelebrateSound); where a raid can begin and a patrol come (the environment attributes
gameplay/can_start_raid and gameplay/can_pillager_patrol_spawn: dimension types, biomes, a timeline).

PORTED holds the classes server/mobs/raids.cpp, spawner_patrols.cpp, server/blocks/bells.cpp and the two omens of
server/entities/effects.cpp are ports of to the jar: a digest a class. (The goals of raiders are gen_mobs.GOALS'.)
"""
from __future__ import annotations

import json
import re

import gen_damage
import gen_mobs
import mcgen
import pseudo
from mcgen import die

_RAID = "net.minecraft.world.entity.raid."
PORTED = {
    _RAID + "Raid": "8e6d793af849",
    _RAID + "Raid$RaiderType": "584a2a202203",
    _RAID + "Raid$RaidStatus": "7adb6e51d501",
    _RAID + "Raids": "19f6f71630b6",
    _RAID + "Raids$RaidWithId": "a7276debea24",
    _RAID + "Raider": "bf5642e23183",
    "net.minecraft.world.entity.monster.PatrollingMonster": "6175cbe969c4",
    "net.minecraft.world.level.levelgen.PatrolSpawner": "73fea85ceac8",
    "net.minecraft.world.effect.BadOmenMobEffect": "ac6c2f802a74",
    "net.minecraft.world.effect.RaidOmenMobEffect": "eaf3134b78da",
    "net.minecraft.world.level.block.entity.BellBlockEntity": "ddb54c8b57ed",
}
# EntityTypes' names -> the classes, from the type's own up to Raider: where canBeLeader and getCelebrateSound are looked for.
_MONSTER = "net.minecraft.world.entity.monster."
RAIDERS = {
    "vindicator": ("illager.Vindicator", "illager.AbstractIllager"),
    "evoker": ("illager.Evoker", "illager.SpellcasterIllager", "illager.AbstractIllager"),
    "pillager": ("illager.Pillager", "illager.AbstractIllager"),
    "witch": ("Witch",),
    "ravager": ("Ravager",),
    "illusioner": ("illager.Illusioner", "illager.SpellcasterIllager", "illager.AbstractIllager"),     # (no wave has one)
}
DIFFICULTIES = ("PEACEFUL", "EASY", "NORMAL", "HARD")
CAN_START, CAN_PATROL = "minecraft:gameplay/can_start_raid", "minecraft:gameplay/can_pillager_patrol_spawn"


def emit(hdr: str, version: str, game: dict, data, static_regs: dict) -> str:
    wrong = {cls: now for cls, want in PORTED.items() if (now := gen_mobs._digest(version, cls)) != want}
    if wrong:
        die("the raids' classes are other than the port was written against - read them, change server/mobs/raids.cpp, "
            "spawner_patrols.cpp, server/blocks/bells.cpp or server/entities/effects.cpp, then gen_raids.PORTED:\n" +
            "\n".join(f'    "{cls}": "{now}",' for cls, now in wrong.items()))
    entities = {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs["minecraft:entity_type"]["entries"].items()}
    sounds = {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs["minecraft:sound_event"]["entries"].items()}
    fields = gen_damage.sound_fields(version)

    # ---- Raid$RaiderType: "NAME = new Raid$RaiderType("NAME", ordinal, EntityTypes.NAME, {a number a wave})"
    waves: list[tuple[str, list[int]]] = []
    row: list[int] = []
    for line in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [_RAID + "Raid$RaiderType"]), r"static \{\}", fields=False).splitlines():
        if m := re.fullmatch(r"\s+new int\[(\d+)\]\[(\d+)\] = (\d+);", line):
            if int(m.group(2)) != len(row):
                die(f"Raid$RaiderType: {line.strip()} is not the next number of its row")
            row.append(int(m.group(3)))
        elif m := re.fullmatch(r"\s+(\w+) = new Raid\$RaiderType\(\"\1\", (\d+), EntityTypes\.\1, new int\[(\d+)\]\);", line):
            if int(m.group(2)) != len(waves) or int(m.group(3)) != len(row):
                die(f"Raid$RaiderType.{m.group(1)}: its ordinal or its row is not as it is read")
            waves.append((m.group(1).lower(), row))
            row = []
    if len(waves) != 5 or len({len(r) for _, r in waves}) != 1:
        die(f"Raid$RaiderType: could not read it ({waves})")

    # ---- Raid.getNumGroups: a switch over the four difficulties, each a constant
    groups = [int(n) for n in re.findall(r"^\s+\d+: (?:iconst_|bipush\s+)(\d+)$", _body(version, "getNumGroups"), re.M)]
    if len(groups) != 4 or groups != sorted(groups) or max(groups) >= len(waves[0][1]):
        die(f"Raid.getNumGroups: not a number for each of the four difficulties ({groups})")

    def said(name: str, method: str) -> str:
        for cls in RAIDERS[name]:
            if (lines := gen_mobs._methods(version, _MONSTER + cls).get(method)) is not None:
                if len(lines) != 1:
                    die(f"{cls}.{method} is more than one line: {lines}")
                return lines[0]
        return ""

    raider_types = [t["name"].split(":", 1)[1] for t in game["entities"]["types"] if "Raider" in t["class"]]
    if set(raider_types) != set(RAIDERS) or not {name for name, _ in waves} <= set(RAIDERS):
        die(f"the raiders are {sorted(raider_types)}, gen_raids.RAIDERS has {sorted(RAIDERS)}")
    # (A bell asks for the tag: gen::mobs::kRaiders are the types of the class.)
    tagged = json.loads(data.zip.read("data/minecraft/tags/entity_type/raiders.json"))["values"]
    if sorted(tagged) != sorted("minecraft:" + n for n in RAIDERS):
        die(f"#minecraft:raiders is {tagged}, and not whoever is a Raider: read BellBlockEntity again, and server/blocks/bells.cpp")
    if gen_mobs._methods(version, "net.minecraft.world.entity.monster.PatrollingMonster").get("canBeLeader") != ["return 1;"]:
        die("PatrollingMonster.canBeLeader does not say yes")
    kinds = []
    for name in RAIDERS:
        lead = {"": True, "return 1;": True, "return 0;": False}.get(said(name, "canBeLeader"))
        m = re.fullmatch(r"return SoundEvents\.(\w+);", said(name, "getCelebrateSound"))
        if lead is None or not m or fields.get(m.group(1)) not in sounds:
            die(f"{name}: canBeLeader reads {said(name, 'canBeLeader')!r}, getCelebrateSound {said(name, 'getCelebrateSound')!r}")
        kinds.append((name, lead, sounds[fields[m.group(1)]]))

    # ---- the two attributes: what a dimension type, a biome and a timeline say of them (each is true where nobody does)
    start, patrol_biomes, patrol_types, patrol_from = [], [], [], None
    dimension_types = data.entries("dimension_type")
    timelines = {}
    for path in sorted(n for n in data.zip.namelist() if n.startswith(("data/minecraft/worldgen/biome/", "data/minecraft/timeline/"))
                       and n.endswith(".json")):
        j = json.loads(data.zip.read(path))
        text = json.dumps(j)
        if CAN_START in text:
            die(f"{path} says where a raid can start: that is a dimension's here (gen::raids::kCanStart)")
        if CAN_PATROL not in text:
            continue
        if "/biome/" in path:
            if j["attributes"][CAN_PATROL] is not False:
                die(f"{path}: {CAN_PATROL} is not plainly false")
            patrol_biomes.append(data.entries("worldgen/biome").index("minecraft:" + path.rsplit("/", 1)[1][:-5]))
        else:
            track = j["tracks"][CAN_PATROL]
            if j.get("clock") != "minecraft:overworld" or "period_ticks" in j or track.get("modifier") != "and" or \
                    [k["value"] for k in track["keyframes"]] != [False, True] or track["keyframes"][0]["ticks"] != 0 or patrol_from is not None:
                die(f"{path}: not a timeline of the overworld's clock that says no up to a tick and yes from there on")
            patrol_from = track["keyframes"][1]["ticks"]
            timelines["minecraft:" + path.rsplit("/", 1)[1][:-5]] = patrol_from
    if patrol_from is None:
        die(f"no timeline says anything of {CAN_PATROL}")
    import gen      # (which imports this)
    for name in dimension_types:
        j = json.loads(data.zip.read(f"data/minecraft/dimension_type/{name.split(':', 1)[1]}.json"))
        attributes = j.get("attributes", {})
        if CAN_PATROL in attributes or not isinstance(attributes.get(CAN_START, True), bool):
            die(f"dimension type {name}: it says something of {CAN_PATROL}, or more than yes or no of {CAN_START}")
        start.append(attributes.get(CAN_START, True))
        patrol_types.append(any(t in timelines for t in gen.timelines_of(j, data)))

    def flags(values: list[bool]) -> str:
        return ", ".join("true" if v else "false" for v in values)

    o = [hdr, f"""
// Raids and patrols (tools/mcgen/gen_raids.py).
namespace proto::gen::raids {{

// Raid.getNumGroups(difficulty): the waves of a raid, by Difficulty's id.
inline constexpr int kGroups[4] = {{{', '.join(map(str, groups))}}};

// Raid.RaiderType, in its order: which entity type, and spawnsPerWaveBeforeBonus - how many come with a wave, by its number.
inline constexpr unsigned kWaves = {len(waves[0][1])};
struct WaveRow {{
    unsigned short type;
    unsigned char spawns[kWaves];
}};
inline constexpr WaveRow kWaveRows[{len(waves)}] = {{
"""]
    o += [f"    {{{entities[name]}, {{{', '.join(map(str, spawns))}}}}},  // {name}\n" for name, spawns in waves]
    o.append(f"""}};

// Every type whose class is a Raider: whether it may lead (canBeLeader), and what it is heard to celebrate with (getCelebrateSound).
struct RaiderRow {{
    unsigned short type;
    bool may_lead;
    unsigned short celebrates;
}};
inline constexpr RaiderRow kRaiderRows[{len(kinds)}] = {{
""")
    o += [f"    {{{entities[name]}, {'true' if lead else 'false'}, {sound}}},  // {name}\n" for name, lead, sound in kinds]
    o.append(f"""}};

// EnvironmentAttributes.CAN_START_RAID, by dimension type (dimension::kTypes): no biome and no timeline says anything of it.
inline constexpr bool kCanStart[{len(start)}] = {{{flags(start)}}};
// EnvironmentAttributes.CAN_PILLAGER_PATROL_SPAWN: not in these biomes; and in a dimension type whose timelines have the one that
// says so (kPatrolsWait), not before the overworld's clock is at this many ticks.
inline constexpr unsigned short kNoPatrolBiomes[{len(patrol_biomes)}] = {{{', '.join(map(str, patrol_biomes))}}};
inline constexpr long long kPatrolsFrom = {patrol_from};
inline constexpr bool kPatrolsWait[{len(patrol_types)}] = {{{flags(patrol_types)}}};

}}  // namespace proto::gen::raids
""")
    return "".join(o)


def _body(version: str, method: str) -> str:
    """The instructions of a method of Raid's, as javap has them."""
    lines, on = [], False
    for line in mcgen.javap_text(version, ["-p", "-c", "-constants"], [_RAID + "Raid"]).splitlines():
        if re.match(r"^  \S.*\);$", line):
            on = f" {method}(" in line
        elif on:
            lines.append(line)
    return "\n".join(lines)
