# SPDX-License-Identifier: GPL-3.0-or-later
"""What merchants sell where a data pack says it (docs/conventions/trading.md, "Trades of packs"): the pack tools/vanilla/packs/trades, which has to lie
in the world before the server starts, for trades are read once -

    compare.py records_probe -k pack_trades --pack tools/vanilla/packs/trades

Without it there is nothing to record. Every profession is asked at each of its levels, by a villager of the plains and at the first by one of the snow:
its offers as a client is told them and as its own tag has them - what they cost, what they give with all its components, how often, for how much experience -, in
no order, for that is drawn. One level has its set taken away by the pack's filter. Then the wandering trader, a purchase, and what a `/reload` changes of it: nothing. Behind them what else is read once: what an axe, a hoe and a stick make of
blocks, a trial spawner, and what an enderman carried.
(A pack with a mistake in a trade cannot be compared: vanilla does not start with it, and names each in its log. Nor what no stack can be, which here is not
offered: vanilla offers it and throws the client out.)"""
import json
import struct

import mcproto as mc

from . import packs

PARTS = {"pack_trades"}

PROFESSIONS = ("armorer", "butcher", "cartographer", "cleric", "farmer", "fisherman", "fletcher", "leatherworker", "librarian", "mason", "shepherd",
               "toolsmith", "weaponsmith")


def record(p) -> dict:
    steps = p.steps("pack_trades")
    lock, a, b = p.lock, p.a, p.b
    if '"file/trades"' not in json.dumps(p.said(a, "datapack list enabled")).replace("\\", ""):
        return {"pack_trades": []}
    at = p.w(2, 0, 0)

    def comes(kind: str, more: str) -> int:
        """One of them beside both clients, and its number."""
        p.console(f"kill @e[type={kind}]")
        p.run(25)
        before = set(b.entities)
        p.console(f"summon {kind} {at} {{NoAI:1b,Silent:1b{more}}}")
        p.run(3)
        number = mc.ENTITY_TYPE["k" + "".join(w.capitalize() for w in kind.split("_"))]
        (new,) = [e for e in set(b.entities) - before if b.entities[e].type == number]
        return new

    def click(who: int) -> dict:
        """What B's right button on it opens: what the screen is, and what its client is told of the offers - in no order, for that is drawn."""
        b.window = None
        b.send("interact", mc.interact(who))
        for _ in range(3):
            lock.sync()
        if not b.window:
            return {"screen": None}
        trades = dict(b.window.get("trades") or {})
        trades["offers"] = sorted((json.dumps(o, sort_keys=True, default=repr) for o in trades.pop("offers", [])))
        return {"screen": b.window["type"], **trades}

    def shut() -> None:
        if b.window:
            b.send("container_close", mc.varint(b.window["id"]))
            b.window = b.cursor = None
            lock.sync()

    def keeps(kind: str) -> list:
        """Its offers as its own tag has them."""
        return sorted((json.dumps(p.said(a, f"data get entity @e[type={kind},limit=1] Offers.Recipes[{i}]"), sort_keys=True) for i in range(4)))

    for profession in PROFESSIONS:
        for level, kind in [(n, "plains") for n in range(1, 6)] + [(1, "snow")]:
            told = click(comes("villager", f',VillagerData:{{type:"minecraft:{kind}",profession:"minecraft:{profession}",level:{level}}}'))
            shut()
            if level == 1:
                told["keeps"] = keeps("villager")
            steps.append((f"a {profession} of the {kind}, level {level}", told))

    told = click(comes("wandering_trader", ""))
    shut()
    steps.append(("the wandering trader", {**told, "keeps": keeps("wandering_trader")}))

    # A purchase: a librarian's book, for what its enchantment adds twice.
    who = comes("villager", ',VillagerData:{type:"minecraft:plains",profession:"minecraft:librarian",level:1}')
    p.console(f"clear {b.name}")
    p.console(f"give {b.name} emerald 64")
    told = click(who)
    if b.window:
        # (Chosen from the list, which lays the emeralds onto the counter; and what they buy, with shift.)
        b.send("select_trade", mc.varint(next(i for i, o in enumerate(b.window["trades"]["offers"]) if o["a"][1] == 60)))
        lock.sync()
        b.send("container_click", mc.varint(b.window["id"]) + mc.varint(12345) + struct.pack(">hb", 2, 0) + mc.varint(1) + mc.varint(0) + mc.hashed_stack(None))
        lock.sync()
    shut()
    steps.append(("a purchase", {**told, "has": p.said(a, f"data get entity {b.name} Inventory"), "keeps": keeps("villager"),
                                 "xp": p.said(a, "data get entity @e[type=villager,limit=1] Xp")}))

    # What was read once is what it was, whatever a reload reads.
    packs.anew(p)
    told = click(comes("villager", ',VillagerData:{type:"minecraft:plains",profession:"minecraft:farmer",level:2}'))
    shut()
    steps.append(("a farmer behind a reload", told))
    p.console("kill @e[type=villager]")
    p.console("kill @e[type=wandering_trader]")
    p.console(f"clear {b.name}")
    p.run(25)
    others(p, steps)
    return {"pack_trades": steps}


def others(p, steps: list) -> None:
    """What else of a pack is read once: what an axe makes of a block, what a trial spawner makes, by what a mob's things are enchanted."""
    a, b = p.a, p.b
    seq = [900]
    at, beside = p.at(1, 0, 2), p.at(2, 0, 2)
    place = "%d %d %d" % at

    def lies() -> list:
        """What lies about, each stack as its tag has it."""
        return sorted(json.dumps(p.said(a, f"data get entity @e[type=item,limit=1,sort=nearest,nbt={{Item:{{id:\"minecraft:{what}\"}}}}] Item"), sort_keys=True)
                      for what in ("stick", "clay_ball", "dirt", "grass_block", "hanging_roots"))

    def is_now(*blocks: str) -> str | None:
        for block in blocks:
            if "commands.execute.conditional.pass" in json.dumps(p.said(a, f"execute if block {place} {block}")):
                return block
        return None

    def points(block: str, face: int, *may: str) -> dict:
        """B clicks this block with what is in hand: what it is then, what B holds then, and what lies there."""
        p.console("kill @e[type=item]")
        p.console(f"setblock {place} air")
        p.console(f"setblock {place} {block}")
        p.run(2)
        seq[0] += 1
        b.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*at) + mc.varint(face) + struct.pack(">fff", 0.5, 0.5, 0.5) + b"\x00\x00" + mc.varint(seq[0]))
        p.run(2)
        return {"is": is_now(*may, block), "holds": p.said(a, f"data get entity {b.name} SelectedItem"), "lies": lies()}

    p.console(f"gamemode survival {b.name}")
    b.send("set_carried_item", struct.pack(">h", 0))
    p.console("setblock %d %d %d gravel" % beside)
    for hand, clicks in (("iron_axe", (
            ("dirt", 1, ("oak_log[axis=x]", "clay")), ("dirt", 2, ("oak_log[axis=x]", "clay")), ("oak_log", 1, ("stripped_oak_log",)),
            ("oak_stairs[facing=east,half=top]", 1, ("stone_stairs[facing=east,half=top]", "stone_stairs")), ("furnace[facing=east]", 1, ("furnace[facing=north]",)),
            ("sand", 1, ("cactus[age=7]", "cactus")), ("gravel", 1, ("gold_block",)), ("stone", 1, ("iron_block",)), ("clay", 1, ()))),
            ("iron_hoe", (("dirt", 1, ("farmland",)), ("rooted_dirt", 1, ("dirt",)))),
            ('stick[block_transformer="probe_trades:turns"] 2', (("sand", 1, ("glass",)), ("glass", 1, ("sand",)), ("dirt", 1, ())))):
        p.console(f"clear {b.name}")
        p.console(f"give {b.name} {hand}")
        for block, face, may in clicks:
            steps.append((f"{hand} on {block}, face {face}", points(block, face, *may)))
    p.console("setblock %d %d %d air" % beside)
    p.console(f"clear {b.name}")
    p.console("kill @e[type=item]")

    # A trial spawner: whom it finds is asked with every twentieth tick of the world's time, which is not the same on both. So long as that takes nothing
    # is asked; it makes one, and no more.
    for rule in ("difficulty easy", "gamerule minecraft:spawn_monsters false", "gamerule minecraft:spawn_mobs true"):
        p.console(rule)
    p.console(f'setblock {place} trial_spawner{{normal_config:"probe_trades:one",target_cooldown_length:2000}}')
    p.run(90)
    pig = "@e[tag=probe_trades,limit=1]"
    steps.append(("a trial of a pack's", {"config": p.said(a, f"data get block {place} normal_config"), "made": p.said(a, f"data get entity {pig} Tags"),
                                          "many": p.said(a, f"data get block {place} total_mobs_spawned")}))
    p.console("kill @e[tag=probe_trades]")
    p.run(5)
    p.console("kill @e[type=item]")
    p.run(130)
    steps.append(("...is beaten", {"lies": lies()}))
    p.console(f"setblock {place} air")
    p.console("gamerule minecraft:spawn_mobs false")
    p.console("kill @e[type=item]")

    # The axe that an enderman's block is dropped by.
    p.console(f'summon enderman {place} {{NoAI:1b,Silent:1b,carriedBlockState:"minecraft:grass_block"}}')
    p.run(2)
    p.console("kill @e[type=enderman]")
    p.run(3)
    steps.append(("what an enderman carried", {"lies": lies()}))
    p.console("kill @e[type=item]")
    p.console(f"gamemode creative {b.name}")
    p.run(25)
