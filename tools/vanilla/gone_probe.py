#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What becomes of a stack whose components name what is there no more? A world is made with a data pack whose tags the stacks go by, they are
put into what a player carries and into a chest, the server is stopped, the pack is taken out of the world, and it is started again.

    gone_probe.py vanilla <out.json> <nameA> <nameB>
    gone_probe.py ours <server> <out.json> <nameA> <nameB>
    gone_probe.py diff <vanilla.json> <ours.json> [-v]
    tools/vanilla/compare.py gone_probe                # both servers at once, and the diff

What is recorded is what `/data get` says of each stack before and behind that, in both places, and what an adventurer may do with it then - and
the same of a chest that a command makes of a tag with such names, which is read as a file is.

(2026-12-27: vanilla keeps what of each it can read - RecordCodecBuilder's partial result. So a `can_break` or a `can_place_on` whose blocks are
gone is one of ANY block: an adventurer breaks everything with it. That is so here too.)
(The rest of what a stack loses with a pack - enchantments, patterns - has its tests in tests/unit/packs/kept_test.cpp.)"""
import json
import shutil
import socket
import sys
import tempfile
from pathlib import Path

import compare
import mcproto as mc
import records_probe

FAST = {"tool": "{rules:[],default_mining_speed:10000}"}
SOFT = '"#gone:soft"'
# name -> its item, how many, and its components, the first nine in the hotbar. What a tag of the pack is asked for: blocks, damage types, entity
# types, effects.
STACKS = {
    "one that may break them": ("stick", 1, {**FAST, "can_break": f"{{blocks:{SOFT}}}"}),
    "...in a list": ("stick", 1, {**FAST, "can_break": f"[{{blocks:{SOFT}}}]"}),
    "...with others in the list": ("stick", 1, {**FAST, "can_break": f"[{{blocks:{SOFT}}},{{blocks:gold_block}}]"}),
    "...that lie so": ("stick", 1, {**FAST, "can_break": f"{{blocks:{SOFT},state:{{axis:x}}}}"}),
    "one that may break dirt": ("stick", 1, {**FAST, "can_break": "{blocks:dirt}"}),
    "one that may be put on them": ("torch", 64, {"can_place_on": f"{{blocks:{SOFT}}}"}),
    "a tool for them": ("stick", 1, {"tool": f"{{rules:[{{blocks:{SOFT},speed:5}},{{blocks:stone,speed:2}}]}}"}),
    "a shield that they go by": ("stick", 1, {"blocks_attacks": "{bypassed_by:'#gone:hurts',damage_reductions:[{type:'#gone:hurts',base:0,factor:1},{type:fall,base:1,factor:0}]}"}),
    "a hat for them": ("stick", 1, {"equippable": "{slot:head,allowed_entities:'#gone:mine'}"}),
    "a meal that takes them away": ("stick", 1, {"consumable": "{on_consume_effects:[{type:remove_effects,effects:'#gone:bad'},{type:clear_all_effects}]}"}),
    "one that they do not hurt": ("stick", 1, {"damage_resistant": "{types:'#gone:hurts'}"}),
}


def for_item(stack: tuple) -> str:
    """As /item takes it."""
    item, count, components = stack
    return f"{item}[{','.join(f'{k}={v}' for k, v in components.items())}] {count}"


def as_tag(slot: int, stack: tuple) -> str:
    """...and as it stands in what a chest has."""
    item, count, components = stack
    return f"{{Slot:{slot}b,id:{item},count:{count},components:{{{','.join(f'{k}:{v}' for k, v in components.items())}}}}}"


PACK = {"tags/block/soft": ["stone"], "tags/damage_type/hurts": ["lava"], "tags/entity_type/mine": ["player"], "tags/mob_effect/bad": ["poison"]}
CHEST = (12, -60, 12)       # by the spawn, where both stand as they join


def lay(world: Path) -> Path:
    root = world / "datapacks" / "gone"
    for path, values in PACK.items():
        at = root / "data" / "gone" / f"{path}.json"
        at.parent.mkdir(parents=True, exist_ok=True)
        at.write_text(json.dumps({"values": values}))
    (root / "pack.mcmeta").write_text(json.dumps({"pack": {"description": "goes", "min_format": 121, "max_format": 121}}))
    return root


class Side:
    """One of the two servers, in a world of its own that outlives a stop."""

    def __init__(self, exe: str | None, work: Path, name: str):
        self.exe, self.work = exe, work
        self.world = work / "world" if exe else compare.SERVER_DIR / f"gone-probe-{name}"
        with socket.socket() as free:
            free.bind(("127.0.0.1", 0))
            self.port = free.getsockname()[1]
        self.times = 0
        self.server = None

    def start(self) -> None:
        self.times += 1
        what = f"{'ours' if self.exe else 'vanilla'}{self.times}"
        if self.exe:
            line = [self.exe, "--server-ip=127.0.0.1", f"--server-port={self.port}", "--online-mode=false", "--white-list=false", "--spawn-mobs=false", "--respawn-radius=0",
                    "--view-distance=2", f"--ops-file={self.work / 'ops.json'}", f"--level-name={self.world}", "--random-tick-speed=0", "--level-type=minecraft:flat",
                    "--generate-structures=false", "--difficulty=peaceful", *compare.game_mode_options()]
            self.server = compare.Server(what, line, self.work, "listening on", self.work)
        else:
            jar = compare.ROOT / ".cache" / "mc" / mc.META["version"] / "server.jar"
            self.server = compare.Server(what, [compare.JAVA, *compare.host.java_flags(), "-Xmx1G", "-XX:+UseSerialGC", "-jar", str(jar), "--nogui", "--world", self.world.name,
                                                "--port", str(self.port)], compare.SERVER_DIR, "For help, type", self.work)
        self.server.wait_ready(600)
        self.server.type("setworldspawn 8 -60 8")
        self.server.type("gamerule minecraft:respawn_radius 0")

    def stop(self) -> None:
        server, self.server = self.server, None
        if server:
            code = server.stop(None if self.exe else "stop")
            assert code == 0, (code, server.log_path.read_text(errors="replace")[-1500:])


def kept(p, chest: tuple = CHEST) -> list:
    """Each stack as it is said to be, by who carries it and in the chest."""
    out = []
    for i, name in enumerate(STACKS):
        out.append((name, {"carried": p.said(p.a, f"data get entity {p.b.name} Inventory[{{Slot:{i}b}}].components"),
                           "in the chest": p.said(p.a, "data get block {} {} {} Items[{{Slot:{}b}}].components".format(*chest, i))}))
    return out


def put_in(p) -> None:
    p.console("setblock {} {} {} chest".format(*CHEST))
    for i, stack in enumerate(STACKS.values()):
        p.console(f"item replace entity {p.b.name} container.{i} with {for_item(stack)}")
        p.console("item replace block {} {} {} container.{} with {}".format(*CHEST, i, for_item(stack)))
    p.run(2)


def out_of_a_tag(p) -> list:
    """A chest is made of a tag that names what nobody has, and B carries what is in it: as what stands in a file it is read as far as it goes."""
    p.console(f"clear {p.b.name}")
    chest = p.at(4, 0, 0)
    p.console("setblock {} {} {} chest{{Items:[{}]}}".format(*chest, ",".join(as_tag(i, stack) for i, stack in enumerate(STACKS.values()))))
    for i in range(len(STACKS)):
        p.console("item replace entity {} container.{} from block {} {} {} container.{}".format(p.b.name, i, *chest, i))
    p.run(2)
    return kept(p, chest)


def may(p) -> list:
    """What an adventurer breaks with each that he carries, and where he puts the torches."""
    out = []
    p.begin("gone")                     # (away from the world's spawn, which vanilla keeps from whoever is no operator)
    at = p.at(0, 0, 1)
    p.console(f"gamemode adventure {p.b.name}")
    seq = 0
    for slot, (name, (_, _, what)) in enumerate(STACKS.items()):
        if "can_break" not in what and "can_place_on" not in what:
            continue
        p.b.send("set_carried_item", mc.struct.pack(">h", slot))
        p.run(2)
        facts = {}
        for block in ("stone", "dirt", "gold_block", "oak_log[axis=x]", "oak_log[axis=y]"):
            p.console("setblock {} {} {} {}".format(*at, block))
            seq += 1
            if "can_break" in what:
                p.b.send("player_action", mc.varint(0) + mc.pack_block_pos(*at) + b"\x01" + mc.varint(seq))
            else:
                p.b.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*at) + mc.varint(1) + mc.struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" + mc.varint(seq))
            p.run(3)
            there, now = (at, "air") if "can_break" in what else ((at[0], at[1] + 1, at[2]), "torch")
            facts[block] = p.said(p.a, "execute if block {} {} {} {}".format(*there, now))
            p.console("setblock {} {} {} air".format(at[0], at[1] + 1, at[2]))
        p.console("setblock {} {} {} air".format(*at))
        out.append((name, facts))
    p.console("kill @e[type=item]")
    return out


def record(exe: str | None, out: str, name_a: str, name_b: str) -> None:
    compare.vanilla_port()              # (may it be run, and is it nobody's but this machine's?)
    with tempfile.TemporaryDirectory(prefix="gone-") as where:
        side = Side(exe, Path(where), name_a)
        parts = {}
        try:
            pack = lay(side.world)
            side.start()
            p = records_probe.Probe(side.port, name_a, name_b, str(side.server.console), frozenset())
            put_in(p)
            parts["with the pack"] = kept(p)
            p.close()
            side.stop()
            shutil.rmtree(pack)
            side.start()
            p = records_probe.Probe(side.port, name_a, name_b, str(side.server.console), frozenset())
            parts["without it"] = kept(p)
            parts["an adventurer may"] = may(p)
            parts["out of a tag"] = out_of_a_tag(p)
            parts["an adventurer may, of those"] = may(p)
            p.close()
            side.stop()
        finally:
            if side.server:
                side.server.stop(None if exe else "stop")
            if not exe:
                shutil.rmtree(side.world, ignore_errors=True)
        plain = {part: [[name, records_probe.plain(facts, p.names)] for name, facts in rows] for part, rows in parts.items()}
        Path(out).write_text(json.dumps({"parts": plain}, indent=1))


def main() -> int:
    if len(sys.argv) >= 5 and sys.argv[1] == "vanilla":
        record(None, *sys.argv[2:5])
        return 0
    if len(sys.argv) >= 6 and sys.argv[1] == "ours":
        record(*sys.argv[2:6])
        return 0
    if len(sys.argv) >= 4 and sys.argv[1] == "diff":
        return 1 if records_probe.diff(sys.argv[2], sys.argv[3], "-v" in sys.argv[4:]) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
