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


def goes(p, c, line: str) -> None:
    """A line that sends this client into another dimension, and the client is there."""
    before = len(c.respawns)
    p.console(line)
    for _ in range(100):
        if len(c.respawns) > before:
            break
        p.sync()
    p.sync()
    p.lock.chunks(c)
    c.send("player_loaded")
    p.sync()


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

    def makes(name: str, *where: tuple) -> list:
        """What B, with a stick of that transformer in hand, makes of a block of dirt at each of these places: the states B's client is told of last."""
        p.console(f"clear {b.name}")
        p.console(f'give {b.name} stick[block_transformer="probe_trades:{name}"] 64')
        mark, told = len(b.log), {}
        for x, y, z in where:
            seq[0] += 1
            b.send("use_item_on", mc.varint(0) + mc.pack_block_pos(x, y, z) + mc.varint(1) + struct.pack(">fff", 0.5, 0.5, 0.5) + b"\x00\x00" + mc.varint(seq[0]))
        p.run(2)
        for what, data in b.log[mark:]:
            if what == "block_update":
                told.update([mc.parse_block_update(mc.Reader(bytes.fromhex(data)))])
            elif what == "section_blocks_update":
                told.update(mc.parse_section_blocks_update(mc.Reader(bytes.fromhex(data))))
        return [told.get(pos) for pos in where]

    # Which state a noise has where: by the place alone, and so the same on both. Dirt in a floor about B, out of everything's way.
    floor = [p.at(dx, -1, dz) for dx in range(-4, 2) for dz in range(-3, 4)]
    for name in ("noise_plain", "noise_octaves", "noise_legacy", "noise_as_it_is", "noise_threshold", "noise_dual"):
        p.console("fill %d %d %d %d %d %d dirt" % (*floor[0], *floor[-1]))
        p.run(1)
        got = makes(name, *floor)
        steps.append((name, {"kinds": len(set(got)), "is": got}))
    p.console("fill %d %d %d %d %d %d grass_block" % (*floor[0], *floor[-1]))

    # Who is in the way of a block that would stand there.
    for who in (None, "armor_stand", "pig", "item", "oak_boat", "marker", "tnt", "experience_orb", "falling_block"):
        p.console(f"setblock {place} dirt")
        if who:
            tag = {"item": ',Item:{id:"minecraft:stone"}', "falling_block": ",Time:1", "tnt": ",fuse:200s"}.get(who, "")
            p.console(f'summon {who} {at[0] + 0.9} {at[1] + 1.2} {at[2] + 0.5} {{NoAI:1b,NoGravity:1b,Tags:["way"]{tag}}}')
        p.run(1)
        steps.append((f"in the way: {who}", {"is": makes("free", at)}))
        p.console("kill @e[tag=way]")
        p.run(25)       # (a pig lies there for twenty)
    p.console(f"setblock {place} air")

    # A height is counted from what the dimension's generator fills. (B flies there, creative, wherever it is.)
    p.console(f"gamemode creative {b.name}")
    x, _, z = at
    for dimension, heights in (("overworld", (-64, -63, -1, 0, 1, 318, 319)), ("the_nether", (0, 1, 32, 126, 127, 128, 254, 255)), ("the_end", (0, 1, 127, 128, 255))):
        if dimension != "overworld":
            goes(p, b, f"execute in {dimension} run tp {b.name} {x + 0.5} 128 {z + 0.5}")
        for y in heights:
            p.console(f"execute in {dimension} run tp {b.name} {x + 0.5} {y + 1} {z + 0.5}")
            p.run(1)
            b.send("move_player_pos", struct.pack(">dddB", x + 0.5, y + 1, z + 0.5, False))
            p.console(f"execute in {dimension} run setblock {x} {y} {z} dirt")
            p.run(1)
            steps.append((f"{dimension}, at {y}", {"is": makes("heights", (x, y, z))}))
    home = p.at(-2, 0, 0)
    goes(p, b, "execute in overworld run tp %s %d.5 %d %d.5" % (b.name, *home))
    p.console(f"gamemode survival {b.name}")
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
