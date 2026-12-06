#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server put into a container that names a loot table? Record it, on vanilla and on
ours, and diff.

    tools/vanilla/compare.py loot_probe [-k tables] [-k seeds] [-k double] [-k barrel] [-k break]
    loot_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=section,...]
    loot_probe.py diff <vanilla.json> <ours.json>

`record` joins two bots (tests/integration/mcproto.py, offline mode, creative); the console sets a
chest two blocks ahead of B - `setblock ... chest{LootTable:"...",LootTableSeed:...L}` - B opens it,
and what its screen is told it holds is the record: the table's own draws, by that seed, in the slots
LootTable.fill put them into. The sections:

  tables   every table of the jar that fills a container (the type `chest`), a seed each
  seeds    three tables, a run of seeds each
  double   a double chest whose halves name two tables: each half is filled, the first one first
  barrel   a barrel
  break    a chest that is broken before anybody looked: what lies about is what the table made

The reference is the vanilla server, run under the rules in AGENTS.md; tools/vanilla/compare.py starts
it and ours and hands `record` the console of each (pace.py: the game stands still but for the ticks
of a step).

Reading the diff:
  * A stack is compared as its item, its count and its components - the enchantments of a stack as a
    set: vanilla holds them in a map by identity, and which comes first is the JVM's to say.
  * Both servers run a flat world of plains: a table that asks for the biome is asked there, and a
    map to a structure finds none on either (the table throws the stack away). What a table does
    elsewhere is not in this probe.
  * A container without a seed draws from the world's sequence, which is the world's seed's: two
    servers with two seeds have two sequences, and that is held to the jar by
    tests/unit/chest_loot_test.cpp instead.
  * What is broken spills in pieces of 10 to 30, by chance, and pieces that lie together become one
    (which a client is told of when the item is next due): the step waits for that, and what lies
    there at its end is added up by stack.
"""
from __future__ import annotations

import json
import sys
import zipfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from container_probe import Prober  # noqa: E402
from pace import Lockstep, console_of  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
SECTIONS = ("tables", "seeds", "double", "barrel", "break")
SEEDS = (1, -1, 20261206, 8042975790144598951, -5642714830121843774, 77)
ITEM_NAMES = {v: k for k, v in mc.ITEM.items()}
MANY = ("minecraft:chests/simple_dungeon", "minecraft:chests/end_city_treasure", "minecraft:chests/trial_chambers/reward")


def chest_tables() -> list[str]:
    """The tables of the jar that fill a container: read out of the jar, not asked of either server."""
    jars = sorted((ROOT / ".cache" / "mc").glob("*/server-inner.jar"))
    if not jars:
        raise SystemExit("no .cache/mc/<version>/server-inner.jar: run tools/mcgen/mcgen.py fetch")
    out = []
    prefix = "data/minecraft/loot_table/"
    with zipfile.ZipFile(jars[-1]) as z:
        for name in sorted(z.namelist()):
            if name.startswith(prefix) and name.endswith(".json") and json.loads(z.read(name)).get("type") == "minecraft:chest":
                out.append("minecraft:" + name[len(prefix):-5])
    return out


def seed_of(table: str) -> int:
    """A seed that is the table's own, and never 0 (which is "none")."""
    return (zlib.crc32(table.encode()) << 20 | 1) * (-1 if len(table) % 2 else 1)


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: set | None = None) -> None:
    steps: list[dict] = []
    lock = Lockstep(console_of(console))
    a, b = Prober(port, name_a), Prober(port, name_b)
    for bot in (a, b):
        bot.begin(lock)
    lock.place((a, b), "loot " + name_a + name_b)
    ox, oy, oz = int(b.pos[0] // 1), int(b.pos[1]) - 1, int(b.pos[2] // 1)
    b.look(0.0, 0.0)  # south: +z
    x, y, z = ox, oy + 1, oz + 2

    def wanted(section: str) -> bool:
        return not only or any(word in section for word in only)

    def step(name: str, action=None, ticks: int = 3):
        mark = len(b.log)
        if action:
            action()
        lock.step(ticks)
        steps.append({"step": name, "B": b.log[mark:]})

    def put(at: tuple, block: str, table: str, seed: int) -> None:
        """The console sets a container there that names the table (and takes away what stood there, with all it held)."""
        lock.console(f"setblock {at[0]} {at[1]} {at[2]} minecraft:air")
        lock.console(f'setblock {at[0]} {at[1]} {at[2]} {block}{{LootTable:"{table}",LootTableSeed:{seed}L}}')
        lock.sync()

    def look_into(name: str, at: tuple) -> None:
        step(name, lambda: b.use(at))
        b.close()
        lock.step(1)

    step("settled", ticks=4)
    if wanted("tables"):
        for table in chest_tables():
            put((x, y, z), "minecraft:chest", table, seed_of(table))
            look_into(f"tables: {table} by {seed_of(table)}", (x, y, z))
    if wanted("seeds"):
        for table in MANY:
            for seed in SEEDS:
                put((x, y, z), "minecraft:chest", table, seed)
                look_into(f"seeds: {table} by {seed}", (x, y, z))
    if wanted("double"):
        # (facing south, the left half's other half stands to its west: ChestBlock.getConnectedDirection)
        lock.console(f"setblock {x} {y} {z} minecraft:air")
        put((x + 1, y, z), "minecraft:chest[facing=south,type=left]", "minecraft:chests/simple_dungeon", 5)
        put((x, y, z), "minecraft:chest[facing=south,type=right]", "minecraft:chests/village/village_weaponsmith", 6)
        look_into("double: a dungeon's and a weaponsmith's, the left half clicked", (x + 1, y, z))
        put((x + 1, y, z), "minecraft:chest[facing=south,type=left]", "minecraft:chests/simple_dungeon", 5)
        put((x, y, z), "minecraft:chest[facing=south,type=right]", "minecraft:chests/village/village_weaponsmith", 6)
        look_into("double: the same, the right half clicked", (x, y, z))
        lock.console(f"setblock {x + 1} {y} {z} minecraft:air")
        lock.sync()
    if wanted("barrel"):
        put((x, y, z), "minecraft:barrel", "minecraft:barrels/abandoned_camp_barrel", 9)
        look_into("barrel: a camp's barrel", (x, y, z))
    if wanted("break"):
        # (four blocks ahead: what spills does not slide as far as into the bots' hands)
        for table, seed in (("minecraft:chests/simple_dungeon", 11), ("minecraft:chests/stronghold_library", 12)):
            put((x, y, z + 2), "minecraft:chest", table, seed)
            step(f"break: {table} by {seed}, broken unopened", lambda: b.dig((x, y, z + 2)), ticks=45)
            lock.console("kill @e[type=minecraft:item]")
            lock.sync()
    lock.console(f"setblock {x} {y} {z} minecraft:air")
    lock.sync()
    lock.close()
    for bot in (a, b):
        bot.c.close()
    Path(out_path).write_text(json.dumps({"steps": steps}))
    print(f"wrote {out_path}: {len(steps)} steps")


# ----------------------------------------------------------------------------- diff

def _stack(stack):
    """A stack as what is compared of it: enchantments, which have no order, in one."""
    if stack is None:
        return None
    item, count, components = stack
    shown = {}
    for name, value in sorted(components.items()):
        if name in ("kEnchantments", "kStoredEnchantments") and isinstance(value, (list, tuple, dict)):
            value = sorted(value.items()) if isinstance(value, dict) else sorted(value)
        shown[name] = value
    return (ITEM_NAMES.get(item, item), count, shown)


def _normalise(rec: dict) -> dict[str, list]:
    out = {}
    for st in rec["steps"]:
        rows = []
        items: dict = {}
        on_ground: set = set()
        lying: dict = {}    # item entity -> what it is, and how many
        for name, hexdata in st["B"]:
            r = mc.Reader(bytes.fromhex(hexdata))
            if name == "open_screen":
                r.varint()
                rows.append((name, f"menu type {r.varint()}"))
            elif name == "container_set_content":
                window, _ = r.varint(), r.varint()
                if window == 0:
                    continue
                slots = [mc.read_item(r) for _ in range(r.varint())]
                held = slots[:len(slots) - 36]  # (the player's own 36 follow the container's)
                for slot, stack in enumerate(held):
                    if stack is not None:
                        rows.append((f"slot {slot}", repr(_stack(stack))))
            elif name == "container_set_slot":
                window, _, slot = r.varint(), r.varint(), r.i16()
                if window != 0:
                    rows.append((f"slot {slot} set", repr(_stack(mc.read_item(r)))))
            elif name == "add_entity":
                eid = r.varint()
                r.take(16)
                if r.varint() == mc.ENTITY_TYPE["kItem"]:
                    on_ground.add(eid)
            elif name == "set_entity_data":
                eid = r.varint()
                if eid not in on_ground:
                    continue
                data = mc.read_entity_data(r)
                if mc.ITEM_DATA["kItem"] in data:   # (again when it has taken another piece in: ItemEntity.merge)
                    item, count, components = data[mc.ITEM_DATA["kItem"]][1]
                    lying[eid] = (repr(_stack((item, 1, components))), count)
            elif name == "remove_entities":
                for eid in [r.varint() for _ in range(r.varint())]:
                    lying.pop(eid, None)
            elif name == "disconnect":
                rows.append((name, hexdata))
        for key, count in lying.values():
            items[key] = items.get(key, 0) + count
        for key in sorted(items):
            rows.append(("on the ground", f"{items[key]} of {key}"))
        out[st["step"]] = rows
    return out


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = _normalise(json.loads(Path(path_ref).read_text())), _normalise(json.loads(Path(path_ours).read_text()))
    bad = 0
    for step in ref:
        if step not in ours:
            print(f"== {step}: only on vanilla")
            bad += 1
            continue
        if ref[step] != ours[step]:
            bad += 1
            print(f"== {step}")
            left, right = set(ref[step]), set(ours[step])
            for row in ref[step]:
                if row not in right:
                    print(f"   vanilla  {row[0]}: {row[1]}")
            for row in ours[step]:
                if row not in left:
                    print(f"   ours     {row[0]}: {row[1]}")
    filled = sum(1 for rows in ref.values() if any(name.startswith("slot") or name == "on the ground" for name, _ in rows))
    print(f"{len(ref)} steps, {filled} with something in a container or on the ground, {bad} differ")
    return bad


def main() -> int:
    only = {word for arg in sys.argv if arg.startswith("--only=") for word in arg[len("--only="):].split(",") if word}
    argv = [arg for arg in sys.argv[1:] if arg != "-v" and not arg.startswith("--only=")]
    if len(argv) >= 6 and argv[0] == "record":
        if only and not any(word in name for name in SECTIONS for word in only):  # (a word may be another probe's)
            print(f"--only names no section; there are: {', '.join(SECTIONS)}")
            only = set()
        record(int(argv[1]), argv[2], argv[3], argv[4], argv[5], only or None)
        return 0
    if len(argv) >= 3 and argv[0] == "diff":
        return 1 if diff(argv[1], argv[2]) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
