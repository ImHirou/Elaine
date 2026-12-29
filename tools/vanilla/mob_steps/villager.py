# SPDX-License-Identifier: GPL-3.0-or-later
"""The villager itself (src/server/mobs/mob_villager.cpp): what a hand on it does; what it asks of whom it thinks how of, byte by byte
(merchant_offers); what a trade makes of it, tick by tick; whom it tells of a murder; how what it has heard fades; what it takes up;
what is read of a tag that says too much; its young of an egg; how one is shown that has become another; what becomes of one that has its
eyes in the ceiling. (What it sells of its own is drawn: how many, and that is all. A villager that a zombie kills, and its cure, are the
part `villager` of mob_probe.py itself, a bolt the part `lightning`.)"""
import struct

import mcproto as mc

PARTS = {"villager_own"}

STILL = ",OnGround:1b,attributes:[{id:\"minecraft:movement_speed\",base:0d}]"
IDLE = ",OnGround:1b,NoAI:1b"
HEARD = ("kEntityVillagerNo", "kEntityVillagerYes")
UNHAPPY = mc.VILLAGER_DATA["kUnhappyCounter"]
KINDS = ("major_negative", "minor_negative", "minor_positive", "major_positive", "trading")
GOODS = (",Offers:{Recipes:[{buy:{id:emerald,count:20},sell:{id:bone},priceMultiplier:0.05f,xp:1,maxUses:99},"
         "{buy:{id:emerald,count:1},sell:{id:stick},priceMultiplier:0.2f,xp:4,maxUses:99},"
         "{buy:{id:emerald,count:30},buyB:{id:stick},sell:{id:apple},priceMultiplier:0.05f,demand:12,maxUses:9,uses:9}]}")


def data(trade: str, level: int = 1, kind: str = "plains") -> str:
    return f',VillagerData:{{type:"minecraft:{kind}",profession:"minecraft:{trade}",level:{level}}}'


def said(*heard: tuple) -> str:
    return ",Gossips:[" + ",".join(f"{{Type:{kind},Value:{n},Target:{of}}}" for kind, n, of in heard) + "]"


def record(p) -> dict:
    lock, a, b, w = p.lock, p.a, p.b, p.w
    out: list = []
    x, y, z = w((6, 0, 8))
    uuid_b = "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))

    def begin(difficulty: str = "peaceful") -> None:
        p.away()
        p.clear_plot()
        lock.console(f"difficulty {difficulty}")
        lock.console("time set 1000")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console(f"effect clear {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, x + 2.5, y, z + 0.5))
        lock.console(f"clear {p.name_b}")
        b.select(0)
        lock.sync()
        a.absorb(), b.absorb()

    def comes(more: str, spot: tuple = (x, y, z)) -> tuple:
        got = p.summon_even("villager", spot[0] + 0.5, float(spot[1]), spot[2] + 0.5, more)
        lock.run(3)
        a.absorb()
        return got

    def nameless(title: str) -> str:
        """A screen's type and title without whose they are: a name says its UUID twice, as it is inserted and as a hand on it is told."""
        at = title.find("insertion".encode().hex() + "0024") + 22
        if at < 22:
            return title
        text = title[at:at + 72]
        return title.replace(text, "(it)").replace(bytes.fromhex(text).decode().replace("-", ""), "(it)")

    def click(eid: int, hand: int = 0) -> dict:
        """What B's right button on it opens, and what is seen and heard of it."""
        mark, heard = len(b.log), len(a.sounds)
        b.c.send("interact", mc.interact(eid, hand))
        lock.sync()
        a.absorb()
        told = {}
        for name, packet in b.log[mark:]:
            if name in ("open_screen", "merchant_offers"):
                r = mc.Reader(bytes.fromhex(packet))
                told["window"] = r.varint()
                told[name] = nameless(r.d[r.i:].hex())
        told["heard"] = [name for sound in a.sounds[heard:] for name in HEARD if sound == mc.SOUND[name]]
        return told

    def shut(told: dict) -> None:
        if "window" in told:
            b.c.send("container_close", mc.varint(told["window"]))
            lock.sync()

    def buys(window: int) -> None:
        # (The result, moved by a click with shift: as often as it is paid for. A state id nobody has used: all there is is said.)
        b.c.send("container_click", mc.varint(window) + mc.varint(12345) + struct.pack(">hb", 2, 0) + mc.varint(1) + mc.varint(0) + mc.hashed_stack(None))
        lock.sync()

    def gossips(tag: str) -> list:
        """(A gossip container saves in no order.)"""
        rows = []
        for i in range(12):
            if p.of_tag(tag, f"Gossips[{i}]") is None:
                break
            of, kind, n = (p.of_tag(tag, f"Gossips[{i}].{key}") for key in ("Target", "Type", "Value"))
            rows.append(("B" if of.replace(" ", "") == uuid_b else of, kind, n))
        return sorted(rows)

    # ---- a hand on it
    for name, more, hand in (("one without a trade", data("none"), 0), ("...by the other hand", data("none"), 1), ("a nitwit", data("nitwit", 3), 0),
                             ("a child with something to sell", data("farmer") + GOODS + ",Age:-9000", 0), ("a child, by the other hand", ",Age:-9000", 1),
                             ("one of a level there is none of", data("farmer", 9), 0), ("one that sleeps", GOODS + f",sleeping_pos:[I;{x},{y},{z}]", 0),
                             ("one with something to sell", GOODS, 0), ("one with something to sell, by the other hand", GOODS, 1)):
        begin()
        eid, tag = comes(IDLE + more)
        told = click(eid, hand)
        rows = [a.data.get(eid, {}).get(UNHAPPY, 0)]
        for _ in range(42):
            lock.run(1)
            a.absorb()
            rows.append(a.data.get(eid, {}).get(UNHAPPY, 0))
        out.append((f"a click on {name}", {"screen": told.get("open_screen"), "offers": told.get("merchant_offers"), "heard": told["heard"],
                                           "shakes": rows, "Offers": p.of_tag(tag, "Offers")}))
        shut(told)
    for trade in ("farmer", "librarian", "mason"):
        begin()
        eid, tag = comes(IDLE + data(trade))
        told = click(eid)
        out.append((f"a {trade} that is asked for the first time", {"screen": told.get("open_screen"), "sells": (p.of_tag(tag, "Offers") or "").count("buy: ")}))
        shut(told)

    # ---- what it asks of whom it thinks how of
    for name, heard, effect in (("a stranger", (), None), ("somebody it likes", (("major_positive", 20, uuid_b), ("minor_positive", 25, uuid_b), ("trading", 25, uuid_b)), None),
                                ("somebody it minds", (("minor_negative", 75, uuid_b),), None), ("somebody it hates", (("major_negative", 100, uuid_b), ("minor_negative", 200, uuid_b)), None),
                                ("who is both", (("major_negative", 10, uuid_b), ("major_positive", 10, uuid_b)), None),
                                ("somebody another is hated for", (("major_negative", 100, "[I;1,2,3,4]"),), None),
                                ("who a tag says too much of", (("trading", 2000000000, uuid_b), ("major_positive", 2000000000, uuid_b)), None),
                                ("a hero", (), 0), ("a hero of the third degree", (), 2), ("a hero it likes", (("major_positive", 20, uuid_b),), 0),
                                ("a hero of the last degree", (), 255)):
        begin()
        if effect is not None:
            lock.console(f"effect give {p.name_b} minecraft:hero_of_the_village 1000 {effect}")
            lock.sync()
        eid, tag = comes(IDLE + GOODS + said(*heard))
        told = click(eid)
        out.append((f"what it asks of {name}", {"offers": told.get("merchant_offers")}))
        # ...and as it is hit by them, with the screen open
        mark = len(b.log)
        lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by {p.name_b}")
        lock.sync()
        out.append((f"...and when they hit it, {name}", {"offers": [packet for kind, packet in b.log[mark:] if kind == "merchant_offers"], "Gossips": gossips(tag)}))
        shut(told)

    # ---- what a trade makes of it
    for name, more, sticks in (("the first trade of one", data("farmer") + ",Xp:1", 1), ("the one that takes it to the second level", data("farmer") + ",Xp:9", 1),
                               ("three at once, over two levels", data("farmer") + ",Xp:68", 3), ("one that a tag gave all at once", data("farmer") + ",Xp:4000", 1),
                               ("one of the last level", data("farmer", 5) + ",Xp:9000", 1), ("one whose experience runs over", data("farmer") + ",Xp:2147483647", 1)):
        begin()
        eid, tag = comes(STILL + more + GOODS)
        b.give(37, "kEmerald", sticks)
        lock.sync()
        told = click(eid)
        b.c.send("select_trade", mc.varint(1))
        lock.sync()
        known, seen = len(a.added), len(a.events)
        buys(told["window"])
        a.absorb()
        facts = {"Xp": p.of_tag(tag, "Xp"), "level": p.of_tag(tag, "VillagerData.level"), "sells": (p.of_tag(tag, "Offers") or "").count("buy: "),
                 "effect": p.of_tag(tag, "active_effects[0]"), "orbs": len(p.new_of("kExperienceOrb", known)), "Gossips": gossips(tag)}
        rows = []
        for _ in range(3):
            lock.run(1)
            a.absorb()
            rows.append([[what for who, what in a.events[seen:] if who == eid], gossips(tag)])
        out.append((name, {**facts, "...tick by tick, seen of it so far and heard": rows}))
        shut(told)

    # ---- whom it tells of who killed it
    for name, how in (("by B", f"damage @e[tag={{tag}},limit=1] 100 minecraft:player_attack by {p.name_b}"), ("by nobody", "kill @e[tag={tag}]"),
                      ("by a blow of no one", "damage @e[tag={tag},limit=1] 100 minecraft:player_attack")):
        begin()
        cell = w((6, 0, 13))
        lock.console(f"fill {cell[0] - 1} {y - 1} {cell[2] - 1} {cell[0] + 1} {y + 2} {cell[2] + 1} stone hollow")
        dies, sees, walled = comes(STILL), comes(STILL, w((11, 0, 8))), comes(STILL, cell)
        lock.run(45)
        lock.console(how.format(tag=dies[1]))
        lock.sync()
        out.append((f"a villager killed {name}", {"one that sees it": gossips(sees[1]), "one in a cell": gossips(walled[1])}))
        lock.console(f"fill {cell[0] - 1} {y} {cell[2] - 1} {cell[0] + 1} {y + 2} {cell[2] + 1} air")

    # ---- how it fades: a day after it did last, by the clock of the world
    begin()
    comes_at = p.game_time()
    eid, tag = comes(IDLE + said(*((kind, 40, "[I;1,2,3,4]") for kind in KINDS), *((kind, 3, "[I;5,6,7,8]") for kind in KINDS)) + f",LastGossipDecay:{comes_at + 12 - 24000}L")
    rows, had = [], None
    for _ in range(24):
        lock.run(1)
        if (it := gossips(tag)) != had:
            rows.append([p.game_time() - comes_at if rows else "at first", it])
        had = it
    out.append(("what it has heard fades", {"in which tick, and to what": rows}))

    # ---- what it takes up
    for trade in ("none", "farmer"):
        for item in ("bread", "wheat", "beetroot", "carrot", "potato", "wheat_seeds", "beetroot_seeds", "torchflower_seeds", "pitcher_pod", "bone_meal", "apple",
                     "emerald", "melon_seeds"):
            begin()
            eid, tag = comes(IDLE + data(trade) + ",Xp:1,CanPickUpLoot:1b")
            known, seen = len(a.added), len(a.takes)
            lock.console(f'summon minecraft:item {x + 0.9!r} {y} {z + 0.5!r} {{Tags:["mp"],Item:{{id:"minecraft:{item}",count:5}}}}')
            lock.run(3)
            a.absorb()
            out.append((f"{item} beside one of the trade {trade}", {"Inventory": p.of_tag(tag, "Inventory"), "lies there": p.items_of(known),
                                                                     "seen to go": [(who == eid, count) for _, who, count in a.takes[seen:]]}))
    for name, more in (("one with room for four", ',CanPickUpLoot:1b,Inventory:[{id:bread,count:60}' + ",{id:stick,count:64}" * 7 + "]"),
                       ("one with no room", ",CanPickUpLoot:1b,Inventory:[" + ",".join(["{id:stick,count:64}"] * 8) + "]"),
                       ("one whose tag says nothing of it", ""), ("one that a tag gave nine stacks", ",CanPickUpLoot:1b,Inventory:[" + ",".join(["{id:stick,count:64}"] * 9) + "]")):
        begin()
        eid, tag = comes(IDLE + more)
        known = len(a.added)
        lock.console(f'summon minecraft:item {x + 0.9!r} {y} {z + 0.5!r} {{Tags:["mp","lies"],Item:{{id:"minecraft:bread",count:10}}}}')
        lock.run(3)
        a.absorb()
        out.append((f"ten loaves beside {name}", {"Inventory": p.of_tag(tag, "Inventory"), "left": p.of_tag("lies", "Item.count"), "CanPickUpLoot": p.of_tag(tag, "CanPickUpLoot")}))

    # ---- what is read of a tag, and kept
    KEYS = ("VillagerData", "VillagerDataFinalized", "FoodLevel", "Xp", "RestocksToday", "LastRestock", "Offers", "Inventory", "CanPickUpLoot")
    for name, more in (("nothing", ""), ("all of it", data("mason", 4, "jungle") + ",FoodLevel:7b,Xp:151,RestocksToday:1,LastRestock:77L,Offers:{},Inventory:[{id:bread,count:3}],CanPickUpLoot:1b"),
                       ("too much", data("mason", -4) + ",FoodLevel:200,Xp:2.9d,RestocksToday:5000000000L,LastRestock:-3s"),
                       ("what is none of it", ",VillagerData:{type:foo,profession:bar},FoodLevel:[1],Xp:\"2\",Offers:[],Inventory:{},Gossips:{}")):
        begin()
        eid, tag = p.summon_even("villager", x + 0.5, float(y), z + 0.5, IDLE + more)
        out.append((f"a tag that says {name}", {**{key: p.of_tag(tag, key) for key in KEYS}, "Gossips": gossips(tag), "told": a.data.get(eid, {}).get(mc.VILLAGER_DATA["kVillagerData"])}))
    begin()
    eid, tag = p.summon_even("villager", x + 0.5, float(y), z + 0.5, IDLE + said(("trading", 9, uuid_b), ("trading", 4, uuid_b), ("minor_negative", 0, uuid_b), ("minor_negative", -3, uuid_b),
                                                                                    ("rumour", 5, uuid_b), ("major_positive", 7, "[I;1,2]"), ("major_negative", 3000, "[I;1,2,3,4]")))
    out.append(("a tag whose gossips are of all kinds", {"Gossips": gossips(tag)}))

    # ---- its young, of an egg
    begin()
    eid, tag = comes(IDLE + data("mason", 4, "desert") + ",Xp:151")
    b.give(36, "kVillagerSpawnEgg", 1)
    lock.sync()
    known = len(a.added)
    told = click(eid)
    children = p.new_of("kVillager", known)
    facts = {"opened": "open_screen" in told, "heard": told["heard"], "children": len(children)}
    if children:
        for key in ("Age", "VillagerData.profession", "VillagerData.level", "VillagerDataFinalized", "CanPickUpLoot", "Xp", "FoodLevel", "Pos"):
            facts[key] = p.query("@e[type=villager,tag=!mp,limit=1]", key)
    out.append(("the egg of a villager on a mason", facts))
    lock.console("kill @e[type=villager,tag=!mp]")

    # ---- how one is shown that has become another: turned as who it was, and its head as it was made (Entity.copyPosition says nothing of it)
    def shown(kind: str) -> list:
        """Of each of a kind that was shown since the last look: its pitch, its yaw and its head's, a byte each - the head of one that nobody has turned
        is anywhere (26.4: "random.nextFloat() * 360.0f"), and all there is to say of it is that it is not turned as who it was, by a quarter: that
        comes once in 256 by itself. (Not of whom summon_even threw out of the world: they become others where they fall.)"""
        rows = []
        for name, packet in a.log:
            if name == "add_entity":
                r = mc.Reader(bytes.fromhex(packet))
                r.varint(), r.take(16)
                if r.varint() == mc.ENTITY_TYPE[kind] and (r.f64(), r.f64(), r.f64())[1] > y - 8:
                    mc.read_lp_vec3(r)
                    pitch, yaw, head = r.take(3)
                    rows.append((pitch, yaw, "as it was made" if head != 64 else head))
        a.absorb()
        return rows

    bolt = f"summon minecraft:lightning_bolt {x + 0.5!r} {y} {z + 0.5!r}"
    for name, kind, more, becomes, difficulty, how in (
            ("a villager by a bolt", "villager", "", "kWitch", "easy", bolt), ("a pig by a bolt", "pig", "", "kZombifiedPiglin", "easy", bolt),
            ("a villager that a zombie kills", "villager", "", "kZombieVillager", "hard",
             "damage @e[tag={tag},limit=1] 100 minecraft:mob_attack by @e[type=zombie,limit=1]"),
            ("a zombie villager that is cured", "zombie_villager", ",ConversionTime:4", "kVillager", "easy", ""),
            ("a tadpole that is grown", "tadpole", ",Age:23996", "kFrog", "easy", "")):
        begin(difficulty)
        if "zombie," in how:
            lock.console(f'summon minecraft:zombie {x + 0.5!r} {y} {z + 3.5!r} {{Tags:["mp"],NoAI:1b}}')
        eid, tag = p.summon_even(kind, x + 0.5, float(y), z + 0.5, ",NoAI:1b,Rotation:[90.0f,20.0f]" + more)
        if how:
            lock.console(how.format(tag=tag))
        rows = []
        for _ in range(6):
            lock.run(1)
            rows += shown(becomes)
        out.append((f"how it is shown what comes of {name}", {"pitch, yaw, head": rows}))

    # ---- in a room two blocks high, a fiftieth over the edge of what stands there: its eyes are in the ceiling, and no way leads from where it is.
    # (Not on a bed: that throws it up again as it comes down, and whether it finds one from the air is drawn. From the floor it walks off.)
    for name, block, stays in (("a slab", "smooth_stone_slab", True), ("a log", "spruce_log", True), ("nothing", "air", False)):
        begin()
        lock.console(f"fill {x - 4} {y + 2} {z - 4} {x + 5} {y + 2} {z + 4} stone")
        lock.console(f"setblock {x + 1} {y} {z} {block}")
        eid, tag = p.summon_even("villager", x + 0.72, y + 1.0, z + 0.5)
        rows = []
        for _ in range(24):
            lock.run(10)
            rows.append((p.of_tag(tag, "Health"), p.of_tag(tag, "Pos")))
        out.append((f"over the edge of {name} under a ceiling", {"every ten ticks": rows if stays else [health for health, _ in rows]}))
    begin()
    return {"villager_own": out}
