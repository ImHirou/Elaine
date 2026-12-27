# SPDX-License-Identifier: GPL-3.0-or-later
"""Which of the jar's loot tables a block's and an entity type's are, by their place among all of them (loot_data.hpp).

The tables themselves, for whoever names one of them while the server runs - `/loot ... loot minecraft:chests/simple_dungeon`, a table
of a data pack that has one of the jar's in it, a pack that puts another in the place of `minecraft:tool/can_silk_touch` -, are read
out of the jar's files (gen_vanilla_pack.py) by the reader that reads a pack's (server/items/jar_loot.cpp), each when it is first
asked for. What the game itself draws from in a tick are the rows of gen_mining.LootCompiler, made of the same files; that the two
come to the same is what tests/unit/chest_loot_test.cpp looks at.
"""

from __future__ import annotations

from mcgen import die

# The registries a pack fills (LootDataType) that the jar has anything of, each called as its folder is...
REGISTRIES = ("loot_table", "predicate", "context_int_provider", "context_float_provider")
# ...and those it has nothing of: jar_loot.cpp does not ask it for one. If that changes, they join the ones above, and Kind there.
EMPTY = ("item_modifier", "slot_source")
NONE = 0xFFFF


def emit(hdr: str, vanilla, game: dict, static_regs: dict) -> dict:
    for kind in REGISTRIES:
        if not vanilla.entries(kind):
            die(f"the jar has no {kind} any more: read LootDataType again")
    for kind in EMPTY:
        if vanilla.entries(kind):
            die(f"the jar has files in {kind} now: enter it in gen_loot_data.REGISTRIES and in server/items/jar_loot.cpp")
    tables = vanilla.entries("loot_table")
    number = {name: i for i, name in enumerate(tables)}

    def numbers(kind: str, named) -> list[int]:
        ids = {n: e["protocol_id"] for n, e in static_regs[kind]["entries"].items()}
        out = []
        for name in sorted(ids, key=ids.get):
            table = named(name)
            if table and table not in number:
                die(f"{name}: its loot table {table} is not in the jar")
            out.append(number[table] if table else NONE)
        return out

    types = {t["name"]: t for t in game["entities"]["types"]}
    of_block = numbers("minecraft:block", lambda n: game["blocks"][n].get("loot_table"))
    of_type = numbers("minecraft:entity_type", lambda n: types[n].get("loot_table"))

    def array(comment: str, name: str, values: list[int]) -> str:
        rows = "".join("    " + ", ".join(map(str, values[k:k + 24])) + ",\n" for k in range(0, len(values), 24))
        return f"// {comment}\ninline constexpr unsigned short {name}[{len(values)}] = {{\n{rows}}};\n"

    text = [hdr, """
// Which of the jar's loot tables a block's and an entity type's are, by their place among all of them, sorted by name
// (tools/mcgen/gen_loot_data.py). The tables are files of the jar's data pack (server/packs/own.hpp).
namespace proto::gen::loot_data {

inline constexpr unsigned short kNone = 0xFFFF;
inline constexpr unsigned kTables = %d;
""" % len(tables),
            array("Of a block (BlockBehaviour.getLootTable), by block id; kNone: it has none.", "kOfBlock", of_block),
            array("...of an entity type (EntityType.getDefaultLootTable), by entity type id.", "kOfType", of_type),
            """
}  // namespace proto::gen::loot_data
"""]
    return {"loot_data.hpp": "".join(text)}
