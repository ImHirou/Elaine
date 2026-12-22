# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what a trial spawner makes (docs/conventions/spawning.md, "The trial spawner") -> trials.hpp.

The registry `trial_spawner` of the jar (Registries.TRIAL_SPAWNER_CONFIG: how many mobs, how fast, which, what is thrown out
when they are beaten), each entry as the tag its codec would read. A trial spawner's own tag may name one of them or have one
written out in it, and both are read by one function (server/blocks/trial_config.cpp: read_trial_config), so nothing is
known here of what an entry means but this: that every field is one the reader knows, and that what an entry names - an entity,
a loot table - is there.

PORTED holds the classes server/blocks/trial_spawners.cpp, trial_config.cpp and server/entities/item_spawners.cpp are ports of to
the jar: a digest a class.
"""
from __future__ import annotations

import json
import struct

import gen_mobs
from mcgen import die

_TRIAL = "net.minecraft.world.level.block.entity.trialspawner."
PORTED = {
    _TRIAL + "TrialSpawner": "7162c9a1ddc7",
    _TRIAL + "TrialSpawner$FullConfig": "ef481cd1bb98",
    _TRIAL + "TrialSpawnerState": "7f33cb6a18df",
    _TRIAL + "TrialSpawnerStateData": "16b716f6664b",
    _TRIAL + "TrialSpawnerStateData$Packed": "d16de37eeb6e",
    _TRIAL + "TrialSpawnerConfig": "77f966f262db",
    _TRIAL + "TrialSpawnerConfig$Builder": "9b57529dea28",
    _TRIAL + "PlayerDetector": "4cfc2e186b2c",
    "net.minecraft.world.level.block.entity.TrialSpawnerBlockEntity": "2b63e30dd8f5",
    "net.minecraft.world.level.block.TrialSpawnerBlock": "41dd0e3c2d92",
    "net.minecraft.world.entity.OminousItemSpawner": "7549a951c520",
    "net.minecraft.world.entity.EquipmentTable": "f07175e13b31",
    "net.minecraft.world.entity.EquipmentUser": "79b6ed53049d",
}

# TrialSpawnerConfig.DIRECT_CODEC, SpawnData.CODEC, EquipmentTable.CODEC: the fields their readers know.
CONFIG = {"spawn_range", "total_mobs", "simultaneous_mobs", "total_mobs_added_per_player", "simultaneous_mobs_added_per_player",
          "ticks_between_spawn", "spawn_potentials", "loot_tables_to_eject", "items_to_drop_when_ominous"}
SPAWN_DATA = {"entity", "custom_spawn_rules", "equipment"}
EQUIPMENT = {"loot_table", "slot_drop_chances"}


def _text(s: str) -> bytes:
    b = s.encode()
    return struct.pack(">H", len(b)) + b


def _tag(v) -> tuple[int, bytes]:
    """A JSON value as the tag JsonOps.convertTo(NbtOps) makes of it: a whole number the smallest that holds it, any other a
    float if it is one, else a double; a boolean a byte. (A list of one kind.)"""
    if isinstance(v, bool):
        return 1, struct.pack(">b", v)
    if isinstance(v, (int, float)):
        if v == int(v):
            for kind, form in ((1, ">b"), (2, ">h"), (3, ">i"), (4, ">q")):
                n = 8 * struct.calcsize(form) - 1
                if -(1 << n) <= v < 1 << n:
                    return kind, struct.pack(form, int(v))
        single = struct.pack(">f", v)
        return (5, single) if struct.unpack(">f", single)[0] == v else (6, struct.pack(">d", v))
    if isinstance(v, str):
        return 8, _text(v)
    if isinstance(v, dict):
        out = b""
        for key, value in v.items():
            kind, payload = _tag(value)
            out += bytes([kind]) + _text(key) + payload
        return 10, out + b"\0"
    if isinstance(v, list):
        rows = [_tag(e) for e in v]
        if len({kind for kind, _ in rows}) > 1:
            die(f"gen_trials: a list of more than one kind of thing: {v}")
        return 9, bytes([rows[0][0] if rows else 0]) + struct.pack(">i", len(rows)) + b"".join(p for _, p in rows)
    die(f"gen_trials: {v!r} is no tag")


def emit(hdr: str, version: str, data, static_regs: dict) -> str:
    wrong = {cls: now for cls, want in PORTED.items() if (now := gen_mobs._digest(version, cls)) != want}
    if wrong:
        die("the trial spawner's classes are other than the port was written against - read them, change server/blocks/trial_spawners.cpp, "
            "trial_config.cpp or server/entities/item_spawners.cpp, then gen_trials.PORTED:\n" +
            "\n".join(f'    "{cls}": "{now}",' for cls, now in wrong.items()))
    entities = static_regs["minecraft:entity_type"]["entries"]
    prefix = "data/minecraft/loot_table/"
    kinds = {f"minecraft:{n[len(prefix):-5]}": json.loads(data.zip.read(n)).get("type") for n in data.names if n.startswith(prefix)}

    def known(what: dict, fields: set, where: str) -> None:
        if set(what) - fields:
            die(f"{where}: {sorted(set(what) - fields)}, which server/blocks/trial_config.cpp does not read")

    def table(name: str, kind: str, where: str) -> None:
        if kinds.get(name) != kind:
            die(f"{where}: the loot table {name} is of the type {kinds.get(name)}, not {kind}: Game::roll_table does not know it")

    rows, tags = [], bytearray()
    for name in data.entries("trial_spawner"):
        c = json.loads(data.zip.read(f"data/minecraft/trial_spawner/{name.split(':', 1)[1]}.json"))
        known(c, CONFIG, name)
        for p in c.get("spawn_potentials", []):
            known(p, {"data", "weight"}, name)
            known(p["data"], SPAWN_DATA, name)
            if p["data"]["entity"].get("id") not in entities:
                die(f"{name}: makes {p['data']['entity']}, which is no entity")
            if equipment := p["data"].get("equipment"):
                known(equipment, EQUIPMENT, name)
                table(equipment["loot_table"], "minecraft:equipment", name)
        for p in c.get("loot_tables_to_eject", []):
            known(p, {"data", "weight"}, name)
            table(p["data"], "minecraft:chest", name)
        if "items_to_drop_when_ominous" in c:
            table(c["items_to_drop_when_ominous"], "minecraft:chest", name)
        _, payload = _tag(c)
        tag = b"\x0a" + payload
        rows.append((name, len(tags), len(tag)))
        tags += tag
    if len(rows) < 2 or any(b"\0" in name.encode() for name, _, _ in rows):
        die("gen_trials: the jar has no trial_spawner configs any more")
    o = [hdr, """
#include <string_view>

// The trial spawners' configs (tools/mcgen/gen_trials.py): the registry minecraft:trial_spawner, each entry as the tag
// TrialSpawnerConfig.DIRECT_CODEC reads - `len` of kTags from `at`, a compound without a name -, sorted by name.
namespace proto::gen::trials {

struct Config {
    std::string_view name;
    unsigned short at, len;
};
"""]
    o.append(f"inline constexpr Config kConfigs[{len(rows)}] = {{\n")
    o.extend(f'    {{"{name}", {at}, {n}}},\n' for name, at, n in rows)
    o.append(f"}};\ninline constexpr unsigned char kTags[{len(tags)}] = {{\n")
    for k in range(0, len(tags), 24):
        o.append("    " + ", ".join(map(str, tags[k:k + 24])) + ",\n")
    o.append("};\n\n}  // namespace proto::gen::trials\n")
    if len(tags) > 0xFFFF:
        die("gen_trials: more configs than sixteen bits place")
    return "".join(o)
