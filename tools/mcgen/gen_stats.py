# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the statistics there are, and the triggers of advancements (docs/conventions/records.md).

Emitted files:
  stats.hpp     Type: the kinds of statistic (minecraft:stat_type), Custom: those that count no block, item or entity
                (minecraft:custom_stat), each by its protocol id; their names, and how many values a kind has.
  triggers.hpp  Trigger: the criterion triggers (minecraft:trigger_type), by protocol id, and their names.
"""
from __future__ import annotations

from mcgen import die

# StatType.getRegistry, by kind: what its values are ids of ("BLOCK_MINED = makeRegistryStatType("mined", BuiltInRegistries.BLOCK)")
OVER = {"mined": "block", "crafted": "item", "used": "item", "broken": "item", "picked_up": "item", "dropped": "item",
        "killed": "entity_type", "killed_by": "entity_type", "custom": "custom_stat"}


def _k(name: str) -> str:
    return "k" + "".join(p.capitalize() for p in name.split("_"))


def _names(static_regs: dict, registry: str) -> list[str]:
    e = static_regs[f"minecraft:{registry}"]["entries"]
    out = sorted((v["protocol_id"], k.split(":", 1)[1]) for k, v in e.items())
    if [i for i, _ in out] != list(range(len(out))):
        die(f"minecraft:{registry}: its ids are not 0..n")
    return [n for _, n in out]


def emit(hdr: str, static_regs: dict) -> dict[str, str]:
    types, custom = _names(static_regs, "stat_type"), _names(static_regs, "custom_stat")
    if set(types) != set(OVER):
        die(f"minecraft:stat_type is {types}: read Stats, then gen_stats.OVER")
    o = [hdr, "\n// The statistics there are (tools/mcgen/gen_stats.py; docs/conventions/records.md). A statistic is a kind and a value of\n"
         "// it: a block, an item, an entity type - or, of kCustom, one of Custom.\n"
         "namespace proto::gen::stats {\n\n"
         "// minecraft:stat_type, by protocol id.\nenum Type : unsigned char {\n"]
    o += [f"    {_k(t)} = {i},  // of a minecraft:{OVER[t]}\n" for i, t in enumerate(types)]
    o.append(f"}};\ninline constexpr unsigned kTypeCount = {len(types)};\n"
             "inline constexpr const char* kTypeNames[kTypeCount] = {" + ", ".join(f'"{t}"' for t in types) + "};\n"
             "// ...and how many values each has: the size of its registry.\n"
             "inline constexpr unsigned short kTypeValues[kTypeCount] = {" +
             ", ".join(str(len(static_regs[f"minecraft:{OVER[t]}"]["entries"])) for t in types) + "};\n\n"
             "// minecraft:custom_stat, by protocol id.\nenum Custom : unsigned short {\n")
    o += [f"    {_k(c)} = {i},\n" for i, c in enumerate(custom)]
    o.append(f"}};\ninline constexpr unsigned kCustomCount = {len(custom)};\ninline constexpr const char* kCustomNames[kCustomCount] = {{\n")
    o += [f'    "{c}",\n' for c in custom]
    o.append("};\n\n}  // namespace proto::gen::stats\n")

    triggers = _names(static_regs, "trigger_type")
    if len(triggers) > 64:
        die(f"{len(triggers)} triggers: Player::listens is a word of 64 bits (server/records/criteria.hpp)")
    t = [hdr, "\n// The triggers of advancements (tools/mcgen/gen_stats.py; docs/conventions/records.md): minecraft:trigger_type, by protocol id.\n"
         "namespace proto::gen::triggers {\n\nenum Trigger : unsigned char {\n"]
    t += [f"    {_k(c)} = {i},\n" for i, c in enumerate(triggers)]
    t.append(f"}};\ninline constexpr unsigned kCount = {len(triggers)};\ninline constexpr const char* kNames[kCount] = {{\n")
    t += [f'    "{c}",\n' for c in triggers]
    t.append("};\n\n}  // namespace proto::gen::triggers\n")
    return {"stats.hpp": "".join(o), "triggers.hpp": "".join(t)}
