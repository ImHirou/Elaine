# SPDX-License-Identifier: GPL-3.0-or-later
"""The piglin and the piglin brute: `compare.py mob_probe -k piglins`, `-k piglin_brute`. (`-k fight -k piglin` is the zombified one.)

A sensor has its first turn in a tick that is drawn, so what one knows is asked SETTLED ticks after it came, and what it does about
something new is said to be "within" so many; what is told by the tick is told from the tick it was handed something, was hurt, or
was given its speed. What it gives for an ingot, what it is made with, how long it flees: drawn, and of those it is said that they
are what they may be. Whether it dances is the game's time's, which is another on each server: it is said that it does as that has it."""
import math
import re
import struct

import mcproto as mc

PART_OF = {"piglin": "piglins", "piglin_brute": "piglin_brute"}
PARTS = set(PART_OF.values())
BRAINS = mc.DEBUG_SUBSCRIPTION["kBrains"]
SHOWS = mc._constants("entities.hpp", "piglin")
MOB_FLAGS = mc.MOB_DATA["kMobFlags"]
NAME = {number: name[1:] for name, number in mc.ITEM.items()}
HEARD = {number: name[len("kEntityPiglin"):] for name, number in mc.SOUND.items() if name.startswith("kEntityPiglin")}
STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
STAYS = ",OnGround:1b,IsImmuneToZombification:1b"        # (it is the overworld)
SETTLED = 40            # its own sensor reads the list that another makes, each once in twenty ticks
FLOOR = -60
SLOTS = ("mainhand", "offhand", "feet", "legs", "chest", "head", "body", "saddle")
KNOWS = ("attack_target", "angry_at", "avoid_target", "admiring_item", "admiring_disabled", "ate_recently", "celebrate_location", "dancing",
         "hunted_recently", "ride_target", "nearest_player_holding_wanted_item", "nearest_repellent", "nearest_targetable_player_not_wearing_gold",
         "nearest_visible_adult_piglins", "nearby_adult_piglins", "nearest_visible_baby_hoglin", "nearest_visible_huntable_hoglin",
         "nearest_visible_nemesis", "nearest_visible_player", "nearest_visible_wanted_item", "nearest_visible_zombified", "universal_anger",
         "visible_adult_hoglin_count", "visible_adult_piglin_count", "home")
# loot_table/gameplay/piglin_bartering.json: each thing with the least and the most of it
GIVES = {"EnchantedBook": (1, 1), "IronBoots": (1, 1), "Potion": (1, 1), "SplashPotion": (1, 1), "IronNugget": (10, 36), "EnderPearl": (2, 4),
         "DriedGhast": (1, 1), "String": (3, 9), "Quartz": (5, 12), "Obsidian": (1, 1), "CryingObsidian": (1, 3), "FireCharge": (1, 1),
         "Leather": (2, 4), "SoulSand": (2, 8), "NetherBrick": (2, 8), "SpectralArrow": (6, 12), "Gravel": (8, 16), "Blackstone": (8, 16)}


def dances_at(time: int) -> bool:
    """PiglinAi.wantsToDance: java.util.Random's first nextFloat() of the game's time, under 0.1f."""
    seed = ((time ^ 0x5DEECE66D) & (1 << 48) - 1) * 0x5DEECE66D + 0xB & (1 << 48) - 1
    return (seed >> 24) * 2.0 ** -24 < struct.unpack("f", struct.pack("f", 0.1))[0]


def holding(item: str, slot: str = "mainhand") -> str:
    return f',equipment:{{{slot}:{{id:"minecraft:{item}"}}}}'


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    rows: dict[str, list] = {part: [] for part in sorted(PARTS)}
    made_so_far, sequence = [0], [900]
    wanted = lambda part: part in p.only or not p.only & PARTS      # noqa: E731

    def step(ticks: int = 1) -> None:
        for _ in range(ticks):
            lock.run(1)
            a.absorb()
            b.absorb()

    def wait(what, ticks: int) -> int | None:
        """The tick - of at most so many - in which `what` is so; None: it never was."""
        for tick in range(1, ticks + 1):
            step()
            if what():
                return tick
        return None

    def begin(cell: tuple | None = None, mode: str = "creative", gold: bool = True) -> None:
        """An empty plot by night, and B beside it or in the middle of a cell: whole, with golden boots on or none, and nothing in
        its hand."""
        p.away()
        p.clear_plot()
        for line in ("time set 18000", "difficulty normal", f"gamemode creative {p.name_b}"):
            lock.console(line)
        x, y, z = p.park if cell is None else (v + d for v, d in zip(w(cell), (0.5, 0, 0.5)))
        lock.console(f"tp {p.name_b} {x!r} {y!r} {z!r}")
        lock.sync()
        b.give(8, "kGoldenBoots" if gold else None)
        b.give(36, None)
        b.select(0)
        lock.sync()
        if mode == "survival":
            lock.console(f"gamemode survival {p.name_b}")
            lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
            lock.console(f"effect give {p.name_b} minecraft:saturation 1 20 true")      # (what mends B between two blows, whatever was before)
        step(2)
        forget()

    def forget() -> None:
        for told_of in (a.sounds, a.takes, a.sat):
            del told_of[:]

    def summon(kind: str, cell: tuple, more: str = "", off: float = 0.0) -> tuple:
        """One in the middle of a cell, or so much east of that: its id, and a tag of its own."""
        made_so_far[0] += 1
        tag, known = f"pg{made_so_far[0]}", len(a.added)
        x, y, z = w(cell)
        lock.console(f'summon minecraft:{kind} {x + 0.5 + off!r} {y} {z + 0.5!r} {{Tags:["mp","{tag}"],PersistenceRequired:1b{more}}}')
        lock.sync()
        a.absorb()
        return p.new_of("k" + "".join(part.capitalize() for part in kind.split("_")), known)[0], tag

    def lay(item: str, count: int, cell: tuple) -> None:
        """So many of an item eight tenths of a block east of who stands in a cell: within the block it reaches to its sides."""
        x, y, z = w(cell)
        lock.console(f'summon minecraft:item {x + 1.3!r} {y} {z + 0.5!r} {{Tags:["mp","lies"],Item:{{id:"minecraft:{item}",count:{count}}}}}')
        lock.sync()
        a.absorb()

    def dump(eid: int) -> dict:
        return a.values.get((eid, BRAINS)) or {}

    def does(eid: int) -> list | None:
        return dump(eid).get("activities")

    def left(who: str, *keys: str) -> dict:
        """How many ticks it remembers each of those for yet, by its tag. (What a brain's dump calls a ttl is the game's time:
        DebugBrainDump hands on its timestamp.)"""
        return {key: p.query(who, f'Brain.memories."minecraft:{key}".ttl') for key in keys}

    def memories(eid: int, keys=KNOWS, **who: int) -> dict:
        """What it holds of those: the players as A and B, the mobs a step knows by what they are to it, anybody else as somebody, a
        place as one of the plot - and that it is not for ever where it is not (how long yet: `left`)."""
        names = {p.name_a: "A", p.name_b: "B", **{dump(e).get("name"): label for label, e in who.items()}}
        found = {}
        for line in dump(eid).get("memories", []):
            key, _, text = line.partition(": ")
            if key not in keys:
                continue
            text = re.sub(r" \(ttl: \d+\)", " (ttl)", text)
            for name in sorted((n for n in names if n), key=len, reverse=True):
                text = text.replace(name, names[name])
            text = re.sub(r"BlockPos\{x=(-?\d+), y=(-?\d+), z=(-?\d+)\}",
                          lambda m: str(tuple(int(m[i + 1]) - v for i, v in enumerate(w((0, 0, 0))))), text)
            found[key] = re.sub(r"\b[A-Z][a-z]+[A-Z][a-z]+\b", "somebody", text)
        return found

    def shown(eid: int, what: str) -> bool:
        return bool(a.data.get(eid, {}).get(SHOWS[what]))

    def arms_up(eid: int) -> bool:
        return bool((a.data.get(eid, {}).get(MOB_FLAGS) or 0) & 4)

    def heard() -> list:
        """What was heard of piglins since this was last asked, each once. (What one says now and then is drawn, and is no news.)"""
        got = sorted({HEARD[s] for s in a.sounds if s in HEARD} - {"Ambient", "Jealous", "Step", "BruteAmbient", "BruteStep"})
        forget()
        return got

    def holds(eid: int) -> list:
        return [(SLOTS[slot], NAME[stack[0]], stack[1]) for slot, stack in sorted(a.worn.get(eid, {}).items())]

    def parts(text: str | None) -> list | None:
        """A compound as it is printed, whatever order its keys are printed in."""
        return None if text is None else sorted(part for part in re.split(r"[{},]\s*", text) if part)

    def lying(known: int) -> list:
        """(name, how many) of every item that is shown since then and is there still. (Of one a part was taken of, as it came.)"""
        out = []
        for eid in p.new_of("kItem", known):
            stack = a.data.get(eid, {}).get(mc.ITEM_DATA["kItem"])
            if a.mobs[eid][1][1] > FLOOR - 8 and stack:
                out.append((NAME[stack[0]], stack[1]))
        return sorted(out)

    def within(ticks: int, what) -> bool:
        return wait(what, ticks) is not None

    def gets_its_speed(tag: str) -> None:
        lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
        lock.sync()

    def comes(tag: str, ticks: int) -> dict:
        """One that stood, given its speed: where it is, how fast and how turned, tick by tick - until B is hurt."""
        whole, corner, facts = b.health, w((0, 0, 0)), {}
        gets_its_speed(tag)
        for tick in range(1, ticks + 1):
            step()
            st = p.asked(tag)
            facts[f"tick {tick:2d}"] = st and ([v - o for v, o in zip(st["pos"], corner)], tuple(st["vel"]), st["rot"][0], st["ground"])
            if b.health is not None and whole is not None and b.health < whole:
                facts["hits in"], facts["takes"] = tick, whole - b.health
                break
        return facts

    def hits(tag: str, other: str, kind: str = "mob_attack") -> None:
        by = other if other == p.name_b else f"@e[tag={other},limit=1]"
        lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:{kind} by {by}")
        lock.sync()

    def use(cell: tuple) -> None:
        """B's right button on a block."""
        sequence[0] += 1
        b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*w(cell)) + mc.varint(1) + struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" +
                 mc.varint(sequence[0]))
        lock.sync()

    def dig(cell: tuple) -> None:
        sequence[0] += 1
        b.c.send("player_action", mc.varint(0) + mc.pack_block_pos(*w(cell)) + b"\x01" + mc.varint(sequence[0]))
        lock.sync()

    def is_there(kind: str, known: int) -> list:
        """Those of a kind that came since then - but for those that were thrown out of the world, which live there for a while."""
        return [e for e in p.new_of(kind, known) if a.mobs[e][1][1] > FLOOR - 8]

    def about(eid: int, who: str, keys: tuple) -> dict:
        """All that is told of one and shown of it; `who`: a selector's word for it."""
        d = dump(eid)
        return {"activities": d.get("activities"), "health": (d.get("health"), d.get("max_health")),
                "remembers": [line.partition(": ")[0] for line in d.get("memories", [])], "knows": memories(eid), "holds": holds(eid),
                "arms up": arms_up(eid), "tag": {key: p.query(who, key) for key in keys},
                "speed": p.query(who, 'attributes[{id:"minecraft:movement_speed"}].base')}

    OF_ANY = ("CanPickUpLoot", "IsImmuneToZombification", "TimeInOverworld", "PersistenceRequired")

    def takes_up(kind: str, name: str, item: str, count: int = 1, more: str = "") -> None:
        """What it makes of so many of an item beside it: what it takes in three ticks, where that is then, and how much lies there yet -
        and, where it is in its other hand, where it is once that is over (six seconds)."""
        begin()
        eid, tag = summon(kind, START, STILL + STAYS + more)
        step(2)
        forget()
        known = len(a.added)
        lay(item, count, START)
        step(3)

        def now() -> dict:
            return {"holds": holds(eid), "carries": parts(p.of_tag(tag, "Inventory")), "lies there": lying(known), "of it": p.of_tag("lies", "Item.count")}

        facts = {"takes": [(NAME.get(it, it), who == eid, n) for it, who, n in a.takes], **now()}
        if 1 in a.worn.get(eid, {}):
            lock.console("tp @e[tag=lies] %d -300 %d" % (p.ox, p.oz))      # (or it takes the next one)
            lock.sync()
            facts["done with it in"] = wait(lambda: 1 not in a.worn.get(eid, {}), 130)
            if item == "gold_ingot" and "young" not in name:
                facts["has given something"] = [GIVES[what][0] <= n <= GIVES[what][1] for what, n in lying(known) if what in GIVES]
            else:
                facts["then"] = now()
        rows[PART_OF[kind]].append((f"{name}: {item}", facts))

    def turns(kind: str, more: str, sound: str) -> None:
        """Outside the nether: the tick it is a zombified piglin in, and what that has of it."""
        out = rows[PART_OF[kind]]
        begin()
        known = len(a.added)
        soon = STILL + ",OnGround:1b,TimeInOverworld:290"
        made = {"grown": summon(kind, (2, 0, 8), soon + ',CustomName:"Gus"' + more), "immune": summon(kind, (6, 0, 8), soon + ",IsImmuneToZombification:1b"),
                "no mind": summon(kind, (10, 0, 8), soon + ",NoAI:1b")}
        if kind == "piglin":
            made["young"] = summon(kind, (13, 0, 8), soon + ",IsBaby:1b")
        step(10)
        facts = {"counted": {name: p.of_tag(tag, "TimeInOverworld") for name, (_, tag) in made.items()}, "none yet": not is_there("kZombifiedPiglin", known)}
        forget()
        step(1)
        turned = is_there("kZombifiedPiglin", known)
        facts.update({"turned": sorted(a.mobs[e][1][0] - p.ox for e in turned), "heard": sound in heard(),
                      "small": sorted(bool(a.data.get(e, {}).get(mc.ZOMBIE_DATA["kBaby"])) for e in turned), "falls": lying(known)})
        tag = made["grown"][1]
        facts["the grown one"] = {key: p.of_tag(tag, key) for key in ("id", "CustomName", "IsBaby", "CanPickUpLoot", "PersistenceRequired", "active_effects",
                                                                      "Health", "equipment.mainhand.id", "equipment.offhand.id", "equipment.feet.id")}
        out.append((f"a {kind} outside the nether", facts))

    lock.console("gamerule minecraft:natural_health_regeneration false")
    START, NEAR, FAR = (2, 0, 8), (5, 0, 8), (14, 0, 8)
    SWORD = holding("golden_sword")

    if wanted("piglins"):
        out = rows["piglins"]
        begin()
        eid, tag = summon("piglin", START, STILL + STAYS)
        step(SETTLED)
        out.append(("a piglin", {**about(eid, f"@e[tag={tag},limit=1]", (*OF_ANY, "IsBaby", "CannotHunt", "Inventory")),
                                 "shows": [shown(eid, what) for what in sorted(SHOWS)]}))
        out.append(("what a piglin is said to carry", {"inventory": dump(eid).get("inventory")}))      # (DebugBrainDump: InventoryCarrier)

        # ---- /summon without a tag: as it is made (Piglin.finalizeSpawn), forty times
        begin()
        known, (x, y, z) = len(a.added), w((3, 0, 3))
        for i in range(40):
            lock.console(f"summon minecraft:piglin {x + i % 8 + 0.5!r} {y} {z + i // 8 + 0.5!r}")
        lock.sync()
        a.absorb()
        made = is_there("kPiglin", known)
        young, grown = [e for e in made if shown(e, "kBaby")], [e for e in made if not shown(e, "kBaby")]
        hands = {dict((slot, name) for slot, name, _ in holds(e)).get("mainhand") for e in grown}
        out.append(("forty piglins as they are made", {
            "forty": len(made), "some are young": bool(young), "and hold and wear nothing": not any(holds(e) for e in young),
            "the others hold": {"Crossbow", "GoldenSword"} <= hands <= {"Crossbow", "GoldenSword", "GoldenSpear"},
            "and wear gold": all(name.startswith("Golden") for e in grown for slot, name, _ in holds(e) if slot != "mainhand")}))
        waits = [left(f"@e[type=piglin,x={x + i % 8 + 0.5!r},y={y},z={z + i // 8 + 0.5!r},distance=..0.4,limit=1]", "hunted_recently")["hunted_recently"]
                 for i in range(40)]
        waits = [int(wait.rstrip("L")) if wait else None for wait in waits]
        out.append(("how long until they hunt", {"600 to 2400": all(wait is not None and 600 <= wait <= 2400 for wait in waits),
                                                 "each its own": len(set(waits)) > 10}))

        # ---- gold out of a hand: what is seen of it, and what comes of it by the tick
        begin(NEAR)
        eid, tag = summon("piglin", START, STILL + STAYS)
        young, _ = summon("piglin", (2, 0, 12), STILL + STAYS + ",IsBaby:1b")
        b.give(36, "kGoldIngot", 4)
        lock.sync()
        step(SETTLED)
        facts = {"sees gold": memories(eid, ("nearest_player_holding_wanted_item",))}
        forget()
        known = len(a.added)
        for e in (young, eid):
            b.c.send("interact", mc.interact(e))
        lock.sync()
        step(1)
        facts.update({"holds": [holds(e) for e in (eid, young)], "does": does(eid), "heard": heard(),
                      "for how long": left(f"@e[tag={tag},limit=1]", "admiring_item")})
        facts["gives in"] = wait(lambda: bool(lying(known)), 130)
        (x, y, z), given = a.mobs[eid][1], is_there("kItem", known)
        facts.update({"one thing": len(given), "of its table": [GIVES[n][0] <= c <= GIVES[n][1] for n, c in lying(known) if n in GIVES],
                      "from": [[round(v - o, 6) for v, o in zip(a.mobs[e][1], (x, y, z))] for e in given],
                      "so fast": [[round(v, 3) for v in a.motion[e]] for e in given]})
        step(1)
        facts["then"] = (holds(eid), does(eid))
        out.append(("a gold ingot out of a hand", facts))

        # ---- ...of a player who then hits it
        begin(NEAR)
        eid, tag = summon("piglin", START, STILL + STAYS)
        b.give(36, "kGoldIngot", 4)
        lock.sync()
        lock.console(f"gamemode survival {p.name_b}")
        lock.sync()
        step(SETTLED)
        known, facts = len(a.added), {}
        for name in ("before", "behind the blow"):
            b.slots.clear()
            b.c.send("interact", mc.interact(eid))
            lock.sync()
            b.absorb()
            facts[f"left in the hand {name}"] = (b.slots.get(36) or (None, None))[1]      # (None: nothing was told of it)
            if name == "before":
                step(5)
                hits(tag, p.name_b, "player_attack")
                step(1)
                ANGER = ("admiring_item", "admiring_disabled", "angry_at", "attack_target")
                facts["the tick behind it"] = (holds(eid), lying(known), does(eid), memories(eid, ANGER))
                facts["for how long"] = left(f"@e[tag={tag},limit=1]", "admiring_disabled", "angry_at")
                step(1)
                facts["and the next"] = (does(eid), memories(eid, ANGER), arms_up(eid), heard())
        out.append(("a blow while it admires", facts))

        # ---- what lies by it: of one that holds a golden sword - which falls for certain, if it takes another thing in its place
        # ("Math.max(random.nextFloat() - 0.1f, 0.0f) < dropChance") -, one that holds nothing, and a young one
        for item, count in (("gold_ingot", 3), ("gold_nugget", 5), ("porkchop", 2), ("golden_helmet", 1), ("clock", 2), ("golden_sword", 1), ("crossbow", 1),
                            ("iron_sword", 1), ("iron_helmet", 1), ("leather", 1), ("soul_torch", 1), ("stick", 1)):
            takes_up("piglin", "with a golden sword", item, count, SWORD + ",drop_chances:{mainhand:1.0f}")
        for item, count in (("gold_nugget", 5), ("golden_sword", 1), ("crossbow", 1), ("iron_sword", 1), ("stick", 2), ("cooked_porkchop", 1), ("shield", 1)):
            takes_up("piglin", "with nothing", item, count)
        for item, count in (("gold_ingot", 1), ("leather", 1), ("crossbow", 1), ("golden_boots", 1), ("stick", 1)):
            takes_up("piglin", "a young one", item, count, ",IsBaby:1b")

        # ---- gold on, and gold off; and the way it comes then, tick by tick (thirteen blocks: further than it strolls to)
        begin(FAR, "survival")
        eid, tag = summon("piglin", (1, 0, 8), STILL + STAYS + SWORD)
        step(SETTLED)
        SEES = ("attack_target", "nearest_targetable_player_not_wearing_gold", "nearest_visible_player")
        facts = {"lets be who wears gold": (does(eid), memories(eid, SEES))}
        forget()
        lock.console(f"clear {p.name_b} minecraft:golden_boots")
        lock.sync()
        facts["fights within 41"] = within(41, lambda: "fight" in (does(eid) or []))
        facts.update({"does": does(eid), "after": memories(eid, ("attack_target",)), "heard": heard(), "arms up": arms_up(eid)})
        out.append(("a player in gold, and out of it", facts))
        step(5)
        out.append(("a piglin comes, tick by tick", comes(tag, 90)))

        # ---- a crossbow: how long it loads, when it shoots, and that it keeps its distance
        begin((8, 0, 8), "survival", gold=False)
        eid, tag = summon("piglin", START, STILL + STAYS + holding("crossbow"))
        facts = {"loads within 45": within(45, lambda: shown(eid, "kIsChargingCrossbow"))}
        facts["for"] = wait(lambda: not shown(eid, "kIsChargingCrossbow"), 40)
        known = len(a.added)
        facts["shoots within 45"] = within(45, lambda: bool(is_there("kArrow", known)))
        facts["from"] = [[round(v - o, 6) for v, o in zip(a.mobs[e][1], a.mobs[eid][1])] for e in is_there("kArrow", known)]
        facts["loads again in"] = wait(lambda: shown(eid, "kIsChargingCrossbow"), 10)
        out.append(("a piglin with a crossbow", facts))
        begin((5, 0, 8), "survival", gold=False)
        eid, tag = summon("piglin", START, STILL + STAYS + holding("crossbow"))
        wait(lambda: "fight" in (does(eid) or []), SETTLED)
        gets_its_speed(tag)
        bx = w((5, 0, 8))[0] + 0.5

        def off() -> float:
            st = p.asked(tag)
            return abs(st["pos"][0] - bx) if st else 0.0

        out.append(("a piglin with a crossbow, three blocks off", {"backs off to 4.7 within 120": within(120, lambda: off() > 4.7)}))

        # ---- a golden spear: held out, run at B with, and past B; and gold it cannot come to, by the tick
        begin((11, 0, 8), "survival", gold=False)
        eid, tag = summon("piglin", START, STAYS + holding("golden_spear"))
        uses = lambda: bool((a.data.get(eid, {}).get(mc.DATA["kLivingEntityFlags"]) or 0) & 1)      # noqa: E731
        facts, whole = {"holds it out within 70": within(70, uses)}, b.health
        facts["hurts within 120"] = within(120, lambda: b.health is not None and whole is not None and b.health < whole)
        bx = w((11, 0, 8))[0] + 0.5

        def far() -> float:
            st = p.asked(tag)
            return math.hypot(st["pos"][0] - bx, st["pos"][2] - w((0, 0, 8))[2] - 0.5) if st else 0.0

        facts["is on past four blocks within 80"] = within(80, lambda: far() > 4.0)
        facts["holding it out yet"] = uses()
        out.append(("a piglin with a golden spear", facts))
        begin()
        eid, tag = summon("piglin", START, STILL + STAYS)
        step(2)
        x, y, z = w((6, 0, 8))
        lock.console(f'summon minecraft:item {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp"],Item:{{id:"minecraft:gold_ingot",count:1}}}}')
        lock.sync()
        about_it = lambda: "admire_item" in (does(eid) or [])       # noqa: E731
        WAY = ("admiring_item", "disable_walk_to_admire_item", "time_trying_to_reach_admire_item")
        facts = {"is about it within 21": within(21, about_it), "gives up in": wait(lambda: not about_it(), 215), "knows": memories(eid, WAY)}
        facts["is about it again in"] = wait(about_it, 215)
        lock.console("kill @e[type=item]")
        facts["lets be what is gone within 21"] = within(21, lambda: not about_it())
        out.append(("gold a piglin does not come to", facts))

        # ---- what is theirs: who sees B open it, and who is told of it broken
        lock.console(f"attribute {p.name_b} minecraft:block_break_speed base set 1000")
        CHEST = (7, 0, 8)
        for what, block in [("opened", kind) for kind in ("chest", "trapped_chest", "barrel", "ender_chest", "shulker_box", "copper_chest", "hopper", "furnace",
                                                          "dispenser", "crafting_table")] + \
                [("broken", kind) for kind in ("gold_block", "nether_gold_ore", "gilded_blackstone", "raw_gold_block", "chest", "barrel", "stone")]:
            begin((9, 0, 8), "survival")
            lock.console(f"fill {at((4, 0, 10))} {at((4, 4, 14))} minecraft:stone")
            lock.console(f"setblock {at(CHEST)} minecraft:{block}")
            them = [summon("piglin", cell, STILL + STAYS)[0] for cell in (START, (2, 0, 12))]
            step(SETTLED)
            facts = {"at ease": [does(e) for e in them]}
            (use if what == "opened" else dig)(CHEST)
            step(1)
            facts["angry"] = [memories(e, ("angry_at",)) for e in them]
            out.append((f"{block} {what}: one that sees B, and one behind a wall", facts))
        lock.console(f"attribute {p.name_b} minecraft:block_break_speed base reset")

        # ---- a hunt: two that hunt, a young one, and a hoglin nobody can get at; and the feast
        begin()
        cells = {"one": ((2, 0, 8), ""), "two": ((2, 0, 11), ""), "young": ((2, 0, 5), ",IsBaby:1b")}
        them = {name: summon("piglin", cell, STILL + STAYS + more)[0] for name, (cell, more) in cells.items()}
        hoglin, prey = summon("hoglin", (7, 0, 8), STILL + STAYS)
        who = {**them, "hoglin": hoglin}
        HUNT = ("attack_target", "angry_at", "hunted_recently", "nearest_visible_huntable_hoglin", "nearest_visible_adult_piglins", "nearby_adult_piglins",
                "visible_adult_hoglin_count", "visible_adult_piglin_count")
        forget()
        facts = {"after it within 42": within(42, lambda: all(memories(them[n], ("attack_target",)).get("attack_target", "-") != "-" for n in ("one", "two")))}
        step(SETTLED)   # (the young one's: the two may be after it in their second tick)
        facts.update({"know": {name: memories(e, HUNT, **who) for name, e in them.items()}, "do": [does(e) for e in them.values()], "heard": heard()})
        out.append(("piglins and a hoglin", facts))
        time = p.game_time() + 1
        lock.console(f"damage @e[tag={prey},limit=1] 1000 minecraft:generic")
        lock.sync()
        step(1)
        FEAST = ("attack_target", "angry_at", "celebrate_location")
        facts = {"know": {name: memories(e, FEAST, **who) for name, e in them.items()}, "do": [does(e) for e in them.values()], "heard": heard(),
                 "dance as the time has it": [shown(them[n], "kIsDancing") == dances_at(time) for n in ("one", "two")],
                 "the young one does": shown(them["young"], "kIsDancing")}
        facts["over in"] = wait(lambda: does(them["one"]) == ["core", "idle"], 310)
        out.append(("...and it is dead", facts))

        # ---- the zombified, within six blocks and without; a wither skeleton, to a young one and a grown one
        FLIGHT = ("avoid_target", "attack_target", "nearest_visible_zombified", "nearest_visible_nemesis")
        for kind, near, further in (("zombified_piglin", (6, 0, 8), (9, 0, 8)), ("wither_skeleton", (6, 0, 8), (6, 0, 11))):
            begin()
            _, tag = summon(kind, START, ",NoAI:1b")
            forget()
            first, _ = summon("piglin", near, STILL + STAYS + (",IsBaby:1b" if kind == "wither_skeleton" else ""))
            second, _ = summon("piglin", further, STILL + STAYS)
            step(SETTLED)
            facts = {"know": [memories(e, FLIGHT) for e in (first, second)], "do": [does(e) for e in (first, second)], "heard": heard()}
            if kind == "zombified_piglin":
                lock.console(f"tp @e[tag={tag}] {p.ox} -300 {p.oz}")
                lock.sync()
                facts["at ease within 42"] = within(42, lambda: does(first) == ["core", "idle"])
            out.append((f"piglins and a {kind}", facts))

        # ---- hurt by a hoglin, beside as many and beside more than they are
        for n in (2, 3):
            begin()
            (one, tag), (two, _) = (summon("piglin", (2, 0, z), STILL + STAYS + ",CannotHunt:1b") for z in (8, 11))
            herd = [summon("hoglin", (8, 0, 5 + 3 * i), STILL + STAYS) for i in range(n)]
            step(SETTLED)
            forget()
            hits(tag, herd[0][1])
            step(1)
            who = {"hoglin": herd[0][0]}
            FLEES = ("avoid_target", "attack_target", "angry_at", "hunted_recently", "visible_adult_hoglin_count", "visible_adult_piglin_count")
            facts = {"know": [memories(e, FLEES, **who) for e in (one, two)], "do": [does(e) for e in (one, two)], "heard": heard()}
            if n == 3:
                lock.console(f"tp @e[tag={herd[2][1]}] {p.ox} -300 {p.oz}")
                lock.sync()
                facts["at ease within 42"] = within(42, lambda: does(one) == ["core", "idle"])
            out.append((f"a piglin hurt beside {n} hoglins", facts))

        # ---- hurt by a player, by whom it hunts, by its own; a young one hurt, which flees and has the others angry
        for name, first, by in (("a player", "", None), ("a zombie", "", "zombie"), ("a brute", "", "piglin_brute"), ("another", "", "piglin"),
                                ("a player, a young one", ",IsBaby:1b", None)):
            begin((9, 0, 8), "survival")
            (one, tag), (two, _) = summon("piglin", START, STILL + STAYS + first), summon("piglin", (2, 0, 11), STILL + STAYS)
            other = summon(by, (6, 0, 5), ",NoAI:1b")[1] if by else p.name_b
            step(SETTLED)
            forget()
            hits(tag, other, "mob_attack" if by else "player_attack")
            step(1)
            facts = {"know": [memories(e, FLEES + ("admiring_disabled",)) for e in (one, two)]}
            step(1)
            facts.update({"do": [does(e) for e in (one, two)], "heard": heard()})
            out.append((f"a piglin hurt by {name}", facts))

        # ---- what repels it, and what does not
        begin()
        eid, tag = summon("piglin", START, STILL + STAYS)
        there, facts = (5, 0, 8), {}
        for block in ("soul_torch", "soul_lantern", "soul_campfire[lit=true]", "soul_campfire[lit=false]", "torch", "campfire[lit=true]", "soul_fire"):
            lock.console(f"setblock {at(there)} minecraft:air")
            lock.console(f"setblock {at((5, -1, 8))} minecraft:{'soul_soil' if block == 'soul_fire' else 'grass_block'}")
            lock.console(f"setblock {at(there)} minecraft:{block}")
            step(21)
            facts[block] = memories(eid, ("nearest_repellent",))
        out.append(("what repels a piglin", facts))

        # ---- a young one and a young hoglin, eight tenths of a block apart: it gets on, and off when it is hurt
        begin()
        hoglin, _ = summon("hoglin", (6, 0, 8), STILL + STAYS + ",Age:-24000")
        young, tag = summon("piglin", (6, 0, 8), STILL + STAYS + ",IsBaby:1b", off=0.8)
        riders = lambda: ([on for e, on in a.sat if e == hoglin] or [()])[-1]       # noqa: E731
        facts = {"gets on within 3000": within(3000, lambda: riders() == (young,))}       # (when is drawn: once in some runs not within 860)
        facts.update({"does": does(young), "rides": memories(young, ("ride_target",), hoglin=hoglin)})
        lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:generic")
        facts["off within 22"] = within(22, lambda: riders() == ())
        facts["then"] = memories(young, ("ride_target",), hoglin=hoglin)
        out.append(("a young piglin and a young hoglin", facts))

        # ---- outside the nether: what it admires and what it carries falls, what it wears it keeps
        turns("piglin", ',equipment:{mainhand:{id:"minecraft:golden_sword"},offhand:{id:"minecraft:gold_ingot"},feet:{id:"minecraft:golden_boots"}}'
              ',Inventory:[{id:"minecraft:gold_nugget",count:7}],Brain:{memories:{"minecraft:admiring_item":{value:1b,ttl:119L}}}',
              "ConvertedToZombified")

    if wanted("piglin_brute"):
        out = rows["piglin_brute"]
        # ---- /summon without a tag: with its axe, and where it keeps to
        begin()
        known, (x, y, z) = len(a.added), w(START)
        lock.console(f"summon minecraft:piglin_brute {x + 0.5!r} {y} {z + 0.5!r}")
        lock.sync()
        step(1)
        (eid,) = is_there("kPiglinBrute", known)
        facts = about(eid, "@e[type=piglin_brute,limit=1,sort=nearest,x=%d,y=%d,z=%d]" % (x, y, z), (*OF_ANY, "drop_chances"))
        del facts["knows"], facts["activities"]     # (its sensors have had no turn, or have)
        out.append(("a brute as it is made", {**facts, "home": memories(eid, ("home",))}))
        begin()
        eid, tag = summon("piglin_brute", START, STILL + STAYS)
        step(SETTLED)
        out.append(("a brute", about(eid, f"@e[tag={tag},limit=1]", OF_ANY)))

        # ---- gold is nothing to it: it comes, tick by tick, and hits
        begin(FAR, "survival")
        eid, tag = summon("piglin_brute", (3, 0, 8), STILL + STAYS + holding("golden_axe"))     # (eleven blocks: it sees twelve)
        facts = {"fights within 41": within(41, lambda: "fight" in (does(eid) or []))}
        facts.update({"after": memories(eid, ("attack_target", "nearest_visible_targetable_player")), "heard": heard(), "arms up": arms_up(eid)})
        out.append(("a brute and a player in gold", facts))
        step(5)
        out.append(("a brute comes, tick by tick", comes(tag, 90)))

        # ---- it goes home, twelve blocks: by a simulation half of them are there after some two hundred ticks, and next to none is
        # not after three thousand (tests/integration/scenarios/piglins.py, test_piglins_brutes_go_home)
        begin()
        x, y, z = w((14, 0, 8))
        home = f'"minecraft:home":{{value:{{dimension:"minecraft:overworld",pos:[I;{x},{y},{z}]}}}}'
        eid, tag = summon("piglin_brute", START, STAYS + ",Brain:{memories:{%s}}" % home)

        def from_home() -> float:
            st = p.asked(tag)
            return math.hypot(st["pos"][0] - x - 0.5, st["pos"][2] - z - 0.5) if st else 99.0

        step(1)
        facts = {"knows it": memories(eid, ("home",))}
        facts["is there within 3000"] = any(step(10) is None and from_home() < 3.0 for _ in range(300))
        out.append(("a brute away from home", facts))

        # ---- hurt: by a player, which it tells the others of; by a piglin, which is nothing to it
        for name, by in (("a player", None), ("a piglin", "piglin")):
            begin((9, 0, 8), "creative")
            (eid, tag), (other, theirs) = summon("piglin_brute", START, STILL + STAYS), summon("piglin", (2, 0, 11), STILL + STAYS)
            step(SETTLED)
            if by is None:
                lock.console(f"gamemode survival {p.name_b}")
                lock.sync()
            forget()
            hits(tag, theirs if by else p.name_b, "mob_attack" if by else "player_attack")
            step(1)
            out.append((f"a brute hurt by {name}", {"know": [memories(e, ("angry_at",)) for e in (eid, other)], "do": [does(e) for e in (eid, other)]}))

        for item in ("gold_ingot", "golden_axe", "golden_sword", "crossbow", "porkchop", "golden_helmet"):
            takes_up("piglin_brute", "with nothing", item)
        turns("piglin_brute", holding("golden_axe"), "BruteConvertedToZombified")

    begin(gold=False)
    lock.console("gamerule minecraft:natural_health_regeneration true")
    lock.console("difficulty peaceful")
    lock.sync()
    return {part: steps for part, steps in rows.items() if steps}
