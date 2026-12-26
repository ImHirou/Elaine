#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Where does a map out of a loot table lead, and what does it show? Asked of a vanilla server and of
ours in worlds of one seed, and compared.

    tools/vanilla/map_probe.py <elaine> [--seed=N] [-k word]... [--vanilla=<file>]   # both servers, one after the other

On each server an operator is taken to a few places, stands on a block high above each, and the
console sets a chest beside it that names a table which makes a map (`chests/shipwreck_map`, the
chests of an abandoned camp, an ocean ruin's) with a seed. The bot opens the chest - on vanilla
that is when the server looks for the structure, on ours the chest opens when a worker has found it -
and the record of a case is:

  * what the chest holds: every stack, a map with its number and the mark it carries (the place of
    the structure: ChunkGenerator.findNearestMapStructure, with the structures earlier maps were
    made to passed over);
  * what the map shows before anybody was there, to one who only carries it (the first
    `map_item_data`: MapItem.renderBiomePreviewMap), and its marks - the bot's own among them;
  * what it shows once the bot holds it for a while (MapItem.update: the world from above).

The bot is a creative player: it gives itself the stack it saw (set_creative_mode_slot), which is how
the map comes into its hands on either server without a click that needs a menu's state.

The last case (`-k nether`) has no chest: in the nether the bot uses an empty map and holds what it became. What is
drawn there is no block of the world but dirt and stone by a noise of the place (MapItem.update: hasCeiling), so it is
to be the same to the point; and each mark turns with the game's time (calculateRotation), which is another on each
server: how the bot's is turned is asked for a few times of a frozen game, and compared with what that time says.

The reference is the vanilla server, run under the rules in AGENTS.md (its world is written by
hand, as terrain_probe.py writes one: the seed, structures on).

Reading the result:
  * A case differs if the chest's stacks, the map's first picture or its marks do - or what is drawn in the nether, or
    a mark there is turned otherwise than the game's time says ("turned wrongly" is empty on both).
  * What the bot draws by holding the map depends on which chunks its server has loaded around it
    at which tick: the points drawn are counted, and those that both servers drew and drew
    differently are said - a handful of them where the two servers stood at different ticks of
    their fluids or leaves is no difference of the generator's.
"""
from __future__ import annotations

import json
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
import structure_probe as sp  # noqa: E402
from entity_probe import Bot  # noqa: E402
from terrain_probe import SEED, write_world  # noqa: E402
from world_probe import OUR_PORT, PORT, SERVER_DIR, Vanilla, fresh_name, raw_pump  # noqa: E402

WORLD = "map-probe"
ITEM_NAMES = {v: k for k, v in mc.ITEM.items()}
# (name, where the bot stands, the table, the chest's seed)
CASES = [
    ("a treasure map near where the world begins", (-271, 200, -15), "minecraft:chests/shipwreck_map", 5),
    ("a treasure map far out", (2600, 200, -3300), "minecraft:chests/shipwreck_map", 6),
    ("a second one from the same place: the same treasure", (2600, 200, -3300), "minecraft:chests/shipwreck_map", 7),
    ("an ocean ruin's chest", (2600, 200, -3300), "minecraft:chests/underwater_ruin_big", 3),
    ("a camp's chest", (-7100, 200, 5200), "minecraft:chests/abandoned_camp_common_chest", 1),
    ("a camp's chest, another seed", (-7100, 200, 5200), "minecraft:chests/abandoned_camp_common_chest", 2),
    ("a camp's chest, a third", (-7100, 200, 5200), "minecraft:chests/abandoned_camp_common_chest", 4),
    ("a camp's secret chest", (-7100, 200, 5200), "minecraft:chests/abandoned_camp_secret_chest", 1),
    ("a camp's secret chest, another seed", (-7100, 200, 5200), "minecraft:chests/abandoned_camp_secret_chest", 3),
    ("a map of the nether", (8, 200, 8), None, 0),      # (above its roof; the last: the bot stays there)
]


class Maps:
    """What map_item_data has said, kept as a client keeps it (mcproto.Client.apply_map_packet)."""

    def __init__(self):
        self.maps: dict = {}

    def take(self, data: bytes) -> None:
        mc.Client.apply_map_packet(self, mc.Reader(data))


def spin(game_time: int) -> int:
    """MapItemSavedData.calculateRotation in the nether: "s = (int)(level.getGameTime() / 10L)", ints that wrap."""
    s = game_time // 10
    return (s * s * 34187121 + s * 121) >> 15 & 15      # (the bits asked for are below the thirty-second)


def nether_map(bot: Bot, console, pump, have: set, at: tuple) -> dict:
    """The record of a map that is made and held in the nether (as a chest's: no stacks, one map)."""
    x, y, z = at
    console(f"execute in minecraft:the_nether run tp {bot.name} {x}.5 {y} {z}.5 0 0")
    end = time.time() + 120
    pump(0.5)                           # (with the respawn the chunks of the overworld are gone)
    while (x >> 4, z >> 4) not in have and time.time() < end:
        pump(0.2)
    if (x >> 4, z >> 4) not in have:
        raise SystemExit("the chunks of the nether did not come")
    bot.c.send("player_loaded")
    console(f"execute in minecraft:the_nether run setblock {x} {y - 1} {z} minecraft:stone")
    pump(0.5)
    seen = Maps()

    def look(seconds: float) -> list:
        got = pump(seconds)
        for kind, data in got:
            if kind == "map_item_data":
                seen.take(data)
        return got

    # Used, a creative player keeps the empty map; the other goes to the next place of the hotbar, and is carried.
    bot.c.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(mc.ITEM["kMap"], 1))
    bot.c.send("set_carried_item", struct.pack(">h", 0))
    bot.c.send("use_item", mc.varint(0) + mc.varint(1000) + struct.pack(">ff", 0.0, 0.0))
    look(1.0)
    if len(seen.maps) != 1:
        raise SystemExit(f"an empty map used in the nether: told of the maps {sorted(seen.maps)}")
    (number, told), = seen.maps.items()
    bot.c.send("set_creative_mode_slot", struct.pack(">h", 37) + mc.item_stack(mc.ITEM["kFilledMap"], 1, {"kMapId": mc.varint(number)}))
    bot.c.send("set_carried_item", struct.pack(">h", 1))
    look(4.0)                           # (a sixteenth of the columns a tick)

    console("tick freeze")
    look(1.0)
    wrong = []                          # [the game's time, how the mark was turned, how that time says]
    for _ in range(8):
        bot.c.send("chat_command", mc.mc_str("time query gametime"))
        said = [mc.Reader(data).nbt() for kind, data in look(1.0) if kind == "system_chat"]
        times = [m["with"][0] for m in said if isinstance(m, dict) and m.get("translate") == "commands.time.query.gametime"]
        if len(times) != 1:
            raise SystemExit(f"the game's time was asked for, and said was {said}")
        turned = [mark[3] for mark in told["marks"] or []]
        if turned != [spin(times[0])]:
            wrong.append([times[0], turned, spin(times[0])])
        console("tick step 10")
        look(1.5)                       # (half a second, and the marks are told every fifth tick)
    console("tick unfreeze")
    pump(0.3)
    return {"stacks": [], "took": 0.0, "maps": [{
        "number": number,
        "scale": told["scale"],
        "marks": [(kind, mx, my, name) for kind, mx, my, _, name in told["marks"] or []],
        "turned wrongly": wrong,
        "preview": bytes(told["colors"]).hex(),
        "drawn": None,
    }]}


def session(bot: Bot, console, cases: list, patience: float) -> dict:
    console(f"op {bot.name}")
    out = {}
    seq = 0
    have: set = set()   # the chunks the bot has been sent

    def pump(seconds: float) -> list:
        got = raw_pump(bot, seconds)
        for kind, data in got:
            if kind == "level_chunk_with_light":
                have.add(struct.unpack(">ii", data[:8]))
            elif kind == "forget_level_chunk":
                have.discard(tuple(reversed(struct.unpack(">ii", data[:8]))))   # (ChunkPos as a long: z, then x)
            elif kind == "respawn":
                have.clear()
        return got

    pump(1.0)   # (what joining brought: the chunks around where the world begins)
    bot.c.send("player_loaded")
    for name, (x, y, z), table, seed in cases:
        if table is None:
            out[name] = nether_map(bot, console, pump, have, (x, y, z))
            points = sum(map(bool, bytes.fromhex(out[name]["maps"][0]["preview"])))
            print(f"{name}: {points} points drawn", flush=True)
            continue
        # A block to stand on, the bot on it looking south, and the chest in front of its feet.
        console(f"tp {bot.name} {x}.5 {y} {z}.5 0 0")
        # ...once the chunks it stands in and looks at are there (a block is set in a chunk that is loaded:
        # vanilla's is by the time the command is read, ours a little after the bot arrived).
        want, end = {(x >> 4, z >> 4), (x >> 4, (z + 1) >> 4)}, time.time() + 120
        pump(0.5)
        while not want <= have and time.time() < end:
            pump(0.2)
        if not want <= have:
            raise SystemExit(f"{name}: the chunks at {x} {z} did not come")
        console(f"setblock {x} {y - 1} {z} minecraft:stone")
        console(f"tp {bot.name} {x}.5 {y} {z}.5 0 0")
        console(f"setblock {x} {y} {z + 1} minecraft:air")
        console(f'setblock {x} {y} {z + 1} minecraft:chest{{LootTable:"{table}",LootTableSeed:{seed}L}}')
        pump(1.0)
        seq += 1
        bot.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(x, y, z + 1) + mc.varint(2) + struct.pack(">fff", 0.5, 0.5, 0.0) +
                   b"\x00\x00" + mc.varint(seq))
        t0 = time.time()
        window, stacks = None, None
        while stacks is None:
            if time.time() - t0 > patience:
                raise SystemExit(f"{name}: the chest did not open within {patience:.0f} s")
            for kind, data in pump(0.25):
                r = mc.Reader(data)
                if kind == "open_screen":
                    window = r.varint()
                elif kind == "container_set_content" and window is not None and r.varint() == window:
                    r.varint()
                    stacks = [mc.read_item(r) for _ in range(r.varint())][:27]
        took = time.time() - t0
        bot.c.send("container_close", mc.varint(window))
        record = {"stacks": [(slot, ITEM_NAMES.get(s[0], s[0]), s[1], sorted((k, repr(v)) for k, v in s[2].items()))
                             for slot, s in enumerate(stacks) if s is not None], "took": took, "maps": []}
        # Every map of the chest in turn: carried, then held.
        for slot, stack in enumerate(stacks):
            if stack is None or "kMapId" not in stack[2]:
                continue
            item, _, components = stack
            number = components["kMapId"]
            marks = {key: {"type": m["type"], "x": mc.Double(m["x"]), "z": mc.Double(m["z"]), "rotation": mc.Float(m["rotation"])}
                     for key, m in components.get("kMapDecorations", {}).items()}
            given = mc.item_stack(item, 1, {"kMapId": mc.varint(number), "kMapDecorations": mc.nbt(marks)})
            bot.c.send("set_carried_item", struct.pack(">h", 0))
            bot.c.send("set_creative_mode_slot", struct.pack(">h", 37) + given)   # the second place of the hotbar: not in hand
            seen = Maps()
            for kind, data in pump(2.0):
                if kind == "map_item_data":
                    seen.take(data)
            carried = seen.maps.get(number)
            carried = carried and {"scale": carried["scale"], "marks": carried["marks"], "colors": bytes(carried["colors"])}
            bot.c.send("set_carried_item", struct.pack(">h", 1))                  # in hand: it is drawn on
            for kind, data in pump(6.0):
                if kind == "map_item_data":
                    seen.take(data)
            held = seen.maps.get(number)
            bot.c.send("set_creative_mode_slot", struct.pack(">h", 37) + mc.item_stack(0, 0))
            pump(0.3)
            record["maps"].append({
                "number": number,
                "scale": carried and carried["scale"],
                "marks": carried and carried["marks"],
                "preview": carried and bytes(carried["colors"]).hex(),
                "drawn": held and bytes(held["colors"]).hex(),
            })
        out[name] = record
        print(f"{name}: opened after {took:.1f} s, {len(record['stacks'])} stacks, {len(record['maps'])} maps", flush=True)
    return out


def run_vanilla(exe: str, seed: int, cases: list) -> dict:
    world = SERVER_DIR / WORLD
    if world.exists():
        shutil.rmtree(world)
    try:
        # (a world with every structure this server makes: the pack takes away only what it does not)
        write_world(world, seed, pack=sp.isolation_pack(sp.ported_structures(exe)), pack_name="only-some-structures", structures=True)
        v = Vanilla(WORLD, Path(tempfile.gettempdir()) / "map_probe_vanilla.log")
        try:
            v.until(r"Done \(")
            bot = Bot(PORT, fresh_name("Mp"))
            bot.join()
            return session(bot, v.cmd, cases, 600)
        finally:
            v.stop()
    finally:
        shutil.rmtree(world, ignore_errors=True)


def run_ours(exe: str, seed: int, cases: list) -> dict:
    tmp = Path(tempfile.mkdtemp(prefix="map-probe-"))
    log = open(tmp / "server.log", "w")
    proc = subprocess.Popen([str(Path(exe).resolve()), "--server-ip=127.0.0.1", f"--server-port={OUR_PORT}", "--online-mode=false", "--white-list=false", "--spawn-mobs=false", "--respawn-radius=0", "--view-distance=10",
                             "--config=/nonexistent", f"--level-name={tmp / 'world'}", f"--level-seed={seed}", f"--ops-file={tmp / 'ops.json'}"],
                            stdin=subprocess.PIPE, stdout=log, stderr=log, cwd=tmp)
    try:
        end = time.time() + 120
        while "the world begins at" not in (tmp / "server.log").read_text():
            if proc.poll() is not None or time.time() > end:
                raise SystemExit("our server did not start:\n" + (tmp / "server.log").read_text())
            time.sleep(0.05)

        def console(line: str) -> None:
            proc.stdin.write((line + "\n").encode())
            proc.stdin.flush()
        bot = Bot(OUR_PORT, fresh_name("Mp"))
        bot.join()
        return session(bot, console, cases, 600)
    finally:
        plat.ask_stop(proc)
        proc.wait(timeout=60)
        log.close()
        if proc.returncode != 0:
            print((tmp / "server.log").read_text()[-3000:])
        shutil.rmtree(tmp, ignore_errors=True)


def compare(theirs: dict, ours: dict) -> int:
    bad = 0
    for name, ref in theirs.items():
        got = ours.get(name)
        problems = []
        if got is None:
            problems.append("not recorded on ours")
        else:
            if ref["stacks"] != got["stacks"]:
                problems.append(f"the chest holds\n    vanilla: {ref['stacks']}\n    ours:    {got['stacks']}")
            for n, (a, b) in enumerate(zip(ref["maps"], got["maps"])):
                for key in ("number", "scale", "marks", "turned wrongly"):
                    if a.get(key) != b.get(key):
                        problems.append(f"map {n}: {key} is {a.get(key)} on vanilla, {b.get(key)} on ours")
                if a["preview"] != b["preview"]:
                    pa, pb = bytes.fromhex(a["preview"] or ""), bytes.fromhex(b["preview"] or "")
                    differ = sum(1 for x, y in zip(pa, pb) if x != y) if len(pa) == len(pb) else -1
                    when = "before anybody was there " if a["drawn"] else ""
                    problems.append(f"map {n}: what it shows {when}differs in {differ} points of {len(pa)}")
                da, db = bytes.fromhex(a["drawn"] or ""), bytes.fromhex(b["drawn"] or "")
                pa = bytes.fromhex(a["preview"] or "")
                if len(da) == len(db) == len(pa) and da:
                    by_a = sum(1 for x, p in zip(da, pa) if x != p)
                    by_b = sum(1 for x, p in zip(db, pa) if x != p)
                    both = [(x, y) for x, y, p in zip(da, db, pa) if x != p and y != p]
                    wrong = sum(1 for x, y in both if x != y)
                    print(f"    {name}, map {n}: held, vanilla drew {by_a} points and ours {by_b}; of the {len(both)} both drew, {wrong} differ")
                    if both and wrong * 50 > len(both):
                        problems.append(f"map {n}: of {len(both)} points both servers drew, {wrong} differ")
        if problems:
            bad += 1
            print(f"== {name}")
            for p in problems:
                print("  " + p)
    maps = sum(len(r["maps"]) for r in theirs.values())
    print(f"{len(theirs)} cases, {maps} maps on vanilla: " + (f"{bad} cases DIFFER" if bad else "every case the same"))
    return bad


def main() -> int:
    argv = sys.argv[1:]
    words = [argv[i + 1] for i, a in enumerate(argv) if a == "-k" and i + 1 < len(argv)]
    skip = {i + 1 for i, a in enumerate(argv) if a == "-k"}
    args = [a for i, a in enumerate(argv) if not a.startswith("-") and i not in skip]
    seed = int(next((a.split("=", 1)[1] for a in argv if a.startswith("--seed=")), SEED))
    if len(args) != 1:
        print(__doc__)
        return 2
    cases = [c for c in CASES if not words or any(w in c[0] or w in (c[2] or "") for w in words)]
    # --vanilla=<file>: what the vanilla server answered is kept there, and taken from there if it is there
    # (the vanilla half is most of a run; `-k` and `--seed` must be what they were).
    kept = next((Path(a.split("=", 1)[1]) for a in argv if a.startswith("--vanilla=")), None)
    t0 = time.time()
    if kept and kept.exists():
        theirs = json.loads(kept.read_text())
    else:
        theirs = json.loads(json.dumps(run_vanilla(args[0], seed, cases)))
        if kept:
            kept.write_text(json.dumps(theirs))
    t1 = time.time()
    ours = json.loads(json.dumps(run_ours(args[0], seed, cases)))
    print(f"vanilla {t1 - t0:.0f} s, ours {time.time() - t1:.0f} s")
    return 1 if compare(theirs, ours) else 0


if __name__ == "__main__":
    sys.exit(main())
