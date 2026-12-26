# SPDX-License-Identifier: GPL-3.0-or-later
"""The jar's own loot tables, conditions and numbers as they stand in its data pack, for whoever names one of them while the server
runs: `/loot ... loot minecraft:chests/simple_dungeon`, a table of a data pack that has one of the jar's in it, a pack that puts
another in the place of `minecraft:tool/can_silk_touch`.

They are read by the reader that reads a pack's (server/items/jar_loot.cpp), each when it is first asked for. What the game itself
draws from in a tick are the rows of gen_mining.LootCompiler, made of the same files; that the two come to the same is what
tests/unit/loot_table_test.cpp looks at.

    loot_data.bin   for each of REGISTRIES [varint n] and n x ([varint length][name][varint length][a nameless tag]), by name
    loot_data.hpp   the number of a block's table and of an entity type's among them
"""

from __future__ import annotations

import json

from mcgen import die

# The registries a pack fills (LootDataType) that the jar has anything of, each with the folder it is in.
REGISTRIES = ("loot_table", "predicate", "context_int_provider", "context_float_provider")
# ...and of those it has nothing of: read here as empty. If that changes, they join the ones above.
EMPTY = ("item_modifier", "slot_source")
NONE = 0xFFFF


def emit(hdr: str, vanilla, game: dict, static_regs: dict, varint, nbt_of_json) -> dict:
    blob = bytearray()
    tables: list[str] = []
    for kind in REGISTRIES:
        prefix = f"data/minecraft/{kind}/"
        names = sorted("minecraft:" + n[len(prefix):-5] for n in vanilla.names if n.startswith(prefix) and n.endswith(".json"))
        if not names:
            die(f"the jar has no {kind} any more: read LootDataType again")
        if kind == "loot_table":
            tables = names
        blob += varint(len(names))
        for name in names:
            tag = nbt_of_json(json.loads(vanilla.zip.read(prefix + name.split(":", 1)[1] + ".json")))
            blob += varint(len(name)) + name.encode() + varint(len(tag)) + tag
    for kind in EMPTY:
        if any(n.startswith(f"data/minecraft/{kind}/") and n.endswith(".json") for n in vanilla.names):
            die(f"the jar has files in {kind} now: enter it in gen_loot_data.REGISTRIES and in server/items/jar_loot.cpp")

    def numbers(kind: str, named) -> list[int]:
        ids = {n: e["protocol_id"] for n, e in static_regs[kind]["entries"].items()}
        out = []
        for name in sorted(ids, key=ids.get):
            table = named(name)
            if table and table not in tables:
                die(f"{name}: its loot table {table} is not in the jar")
            out.append(tables.index(table) if table else NONE)
        return out

    types = {t["name"]: t for t in game["entities"]["types"]}
    of_block = numbers("minecraft:block", lambda n: game["blocks"][n].get("loot_table"))
    of_type = numbers("minecraft:entity_type", lambda n: types[n].get("loot_table"))

    def array(comment: str, name: str, values: list[int]) -> str:
        rows = "".join("    " + ", ".join(map(str, values[k:k + 24])) + ",\n" for k in range(0, len(values), 24))
        return f"// {comment}\ninline constexpr unsigned short {name}[{len(values)}] = {{\n{rows}}};\n"

    text = [hdr, """
// The jar's loot tables, conditions and numbers as its data pack has them (loot_data.bin; tools/mcgen/gen_loot_data.py), and which
// of the tables a block's and an entity type's are.
namespace proto::gen::loot_data {

inline constexpr unsigned short kNone = 0xFFFF;
inline constexpr unsigned kTables = %d;
""" % len(tables),
            array("The place of a block's table (BlockBehaviour.getLootTable) among the tables, by block id; kNone: it has none.",
                  "kOfBlock", of_block),
            array("...of an entity type's (EntityType.getDefaultLootTable), by entity type id.", "kOfType", of_type),
            """inline constexpr unsigned char kBlob[] = {
#embed "loot_data.bin"
};

}  // namespace proto::gen::loot_data
"""]
    return {"loot_data.bin": bytes(blob), "loot_data.hpp": "".join(text)}
