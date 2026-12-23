# SPDX-License-Identifier: GPL-3.0-or-later
"""The wandering trader (src/server/mobs/mob_wandering_trader.cpp) and the screen of a merchant (docs/conventions/trading.md): what
merchant_offers says of offers a tag gave, byte by byte, and what a trade does; what ends one; its two drinks, tick by tick; where it
goes and whom it flees; when it and its llamas leave, and what they do for it. (What it sells of its own is drawn, and by a sequence
of the world's seed: how many, and that is all.)"""
import struct

import mcproto as mc

PARTS = {"trader"}

HEARD = ("kEntityWanderingTraderYes", "kEntityWanderingTraderNo", "kEntityWanderingTraderDrinkPotion", "kEntityWanderingTraderDrinkMilk",
         "kEntityWanderingTraderDisappeared", "kEntityWanderingTraderReappeared")
STILL = ",OnGround:1b,attributes:[{id:\"minecraft:movement_speed\",base:0d}]"
FLEES = ("zombie", "husk", "zombie_villager", "drowned", "zombified_piglin", "evoker", "vindicator", "vex", "pillager", "illusioner", "zoglin", "ravager",
         "witch", "skeleton")

OFFERS = ("{buy:{id:emerald,count:3},sell:{id:diamond,count:2},maxUses:2,xp:5,priceMultiplier:0.5f}",
          "{buy:{id:emerald,count:4},buyB:{id:stick,count:2},sell:{id:apple},rewardExp:0b,maxUses:9,uses:9}",
          "{buy:{id:potion,components:{potion_contents:{potion:water}}},sell:{id:emerald},specialPrice:-3,demand:7,priceMultiplier:0.2f}",
          "{buy:{id:emerald,count:100},sell:{id:iron_sword,count:5},demand:-2}",           # more than a stack, both
          "{buy:{id:emerald,count:0},buyB:{id:stick,count:0},sell:{id:bone}}",             # a price of nought: one, and none
          "{sell:{id:bone}}", "{buy:{id:emerald}}", "{buy:{id:emerald},sell:{id:nothing_of_it}}")      # no offers


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    out: list = []
    x, y, z = w((6, 0, 8))

    def begin(difficulty: str = "peaceful") -> None:
        p.away()
        p.clear_plot()
        lock.console(f"difficulty {difficulty}")
        lock.console("time set 6000")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, x + 2.5, y, z + 0.5))
        lock.console(f"clear {p.name_b}")
        lock.sync()
        a.absorb(), b.absorb()

    def heard(mark: int) -> list:
        return [name for sound in a.sounds[mark:] for name in HEARD if sound == mc.SOUND[name]]

    def click(eid: int) -> dict:
        """What B's right button on it opens: the screen's type and what its title says - that carries the trader's UUID, which is each
        server's own -, and its number apart; and what it is told that is sold, as it came."""
        mark = len(b.log)
        b.c.send("interact", mc.interact(eid))
        lock.sync()
        told = {}
        for name, data in b.log[mark:]:
            if name in ("open_screen", "merchant_offers"):
                r = mc.Reader(bytes.fromhex(data))
                told["window"] = r.varint()
                told[name] = [r.varint(), r.nbt()["translate"]] if name == "open_screen" else r.d[r.i:].hex()
        return told

    def shut(mark: int) -> bool:
        return any(name == "container_close" for name, _ in b.log[mark:])

    def menu_click(window: int, slot: int, how: int) -> None:
        # (A state id nobody has used: the server says all there is, and nothing here reads it.)
        b.c.send("container_click", mc.varint(window) + mc.varint(12345) + struct.pack(">hb", slot, 0) + mc.varint(how) + mc.varint(0) + mc.hashed_stack(None))

    # ---- what a tag's offers are told as, and what trades of them do
    goods = ",Offers:{Recipes:[" + ",".join(OFFERS) + "]}"
    begin()
    eid, tag = p.summon_even("wandering_trader", x + 0.5, float(y), z + 0.5, STILL + goods)
    lock.run(3)
    b.give(37, "kEmerald", 64)
    b.give(38, "kStick", 5)
    lock.sync()
    told = click(eid)
    facts = {"screen": told.get("open_screen"), "offers": told.get("merchant_offers"), "tag": p.of_tag(tag, "Offers")}
    out.append(("a trader with offers of a tag", facts))
    for choice in (0, 3, 4, 1, 2, -1, 77):
        known, mark = len(a.added), len(a.sounds)
        b.c.send("select_trade", mc.varint(choice))
        menu_click(told["window"], 2, 1)        # (QUICK_MOVE: as often as it can)
        lock.sync()
        lock.run(25)                            # (yes and no are said once a second)
        a.absorb()
        out.append((f"trade {choice}, all of it", {
            "uses": [p.of_tag(tag, f"Offers.Recipes[{i}].uses") for i in range(5)], "orbs": a.kinds[known:].count(mc.ENTITY_TYPE["kExperienceOrb"]),
            "has": p.query(p.name_b, "Inventory"), "heard": heard(mark)}))
        p.lock.console("kill @e[type=experience_orb]")
    b.c.send("container_close", mc.varint(told["window"]))
    lock.sync()
    out.append(("...and shut", {"has": p.query(p.name_b, "Inventory")}))

    # ---- what ends a trade: in which tick after it the screen is shut
    for name, what in (("nothing", None), ("a hit", "damage @e[tag={tag},limit=1] 1"), ("a teleport", "tp @e[tag={tag}] {x} {y} {z}"), ("its death", "kill @e[tag={tag}]"),
                       ("a trader of three points in the air", "tp @e[tag={tag}] {x} {up} {z}"),
                       ("whoever trades is five blocks off", "tp {name} {far} {y} {z}")):
        begin()
        eid, tag = p.summon_even("wandering_trader", x + 0.5, float(y), z + 0.5, STILL + goods)
        lock.run(4)
        opened = click(eid)
        lock.run(4)
        mark, tick = len(b.log), 0
        if what:
            lock.console(what.format(tag=tag, name=p.name_b, x=x + 0.5, y=y, z=z + 0.5, up=y + 3, far=x + 5.9))
            lock.sync()
        while tick < 12 and not shut(mark):
            lock.run(1)
            tick += 1
        out.append((f"a trade and {name}", {"opened": "open_screen" in opened, "shut after": tick if shut(mark) else None}))
        if shut(mark):
            lock.run(1)
            again = click(eid)
            out.append((f"a trade and {name}: the next", {"opened": "open_screen" in again}))

    # ---- one that was hit trades, and stands still for it only when that is ten ticks ago (wasHurtRecently): from which tick on
    for before in (4, 5):
        begin()
        eid, tag = p.summon_even("wandering_trader", x + 0.5, float(y), z + 0.5, STILL + goods)
        lock.run(before)
        lock.console(f"damage @e[tag={tag},limit=1] 1")
        lock.sync()
        opened, since = "open_screen" in click(eid), None
        for tick in range(1, 16):
            lock.run(1)
            a.absorb()
            if "TradeWithPlayerGoal" in p.running(eid):
                since = tick
                break
        out.append((f"a trade with one that was hit in its tick {before}", {"opened": opened, "stands still from": since}))

    # ---- what else a hand does to it
    for name, item, more in (("the egg of a villager", "kVillagerSpawnEgg", goods), ("its own egg", "kWanderingTraderSpawnEgg", goods), ("nothing to sell", None, ",Offers:{}"),
                             ("a lead", "kLead", goods), ("an age", None, goods + ",Age:-500")):
        begin()
        eid, tag = p.summon_even("wandering_trader", x + 0.5, float(y), z + 0.5, STILL + more)
        lock.run(3)
        known = len(a.added)
        b.give(36, item)
        b.select(0)
        lock.sync()
        opened = click(eid)
        a.absorb()
        out.append((f"a trader and {name}", {"opened": "open_screen" in opened, "traders": len(p.new_of("kWanderingTrader", known)), "age": p.of_tag(tag, "Age"),
                                            "Offers": p.of_tag(tag, "Offers") if more != goods else None}))

    begin()
    eid, tag = p.summon_even("wandering_trader", x + 0.5, float(y), z + 0.5, STILL)
    lock.run(3)
    facts = {"before": p.of_tag(tag, "Offers")}
    click(eid)
    facts["after"] = (p.of_tag(tag, "Offers") or "").count("buy: ")
    out.append(("a trader that nobody gave offers", facts))

    # ---- what it drinks: in its hand, using it, seen or not, heard - whenever one of them changes
    begin()
    eid, tag = p.summon_even("wandering_trader", x + 0.5, float(y), z + 0.5, STILL)
    lock.run(4)
    for time in (18000, 6000):
        lock.console(f"time set {time}")
        lock.sync()
        rows, had, mark = [], None, len(a.sounds)
        for tick in range(1, 91):
            lock.run(1)
            a.absorb()
            hand = a.worn.get(eid, {}).get(0)
            now = [p.ITEM_NAME[hand[0]] if hand else None, a.data.get(eid, {}).get(mc.DATA["kLivingEntityFlags"], 0) & 1,
                   a.data.get(eid, {}).get(mc.DATA["kSharedFlags"], 0) >> 5 & 1]
            if now != had or heard(mark):
                rows.append([tick, *now, heard(mark)])
            had, mark = now, len(a.sounds)
        out.append((f"a trader at {time}", {"tick, holds, uses, unseen, heard": rows, "effects": p.of_tag(tag, "active_effects[0].id")}))

    # ---- where it goes: tick by tick
    begin()
    far = w((13, 0, 11))
    eid, tag = p.summon_even("wandering_trader", x + 0.5 - 4.0, float(y), z + 0.5 - 3.0, f",wander_target:[I;{far[0]},{far[1]},{far[2]}]")
    rows = []
    for _ in range(90):
        lock.run(1)
        a.absorb()
        if "WanderToPositionGoal" not in p.running(eid) and rows:
            break
        state = p.asked(tag)
        rows.append([[round(v - o, 9) for v, o in zip(state["pos"], (x, y, z))], state["ground"]] if state else None)
    out.append(("a trader that was sent somewhere", {"its way": rows, "has it still": p.of_tag(tag, "wander_target") is not None}))

    # ---- whom it flees
    for mob in FLEES:
        begin("normal")
        eid, tag = p.summon_even("wandering_trader", x + 0.5, float(y), z + 0.5, ",OnGround:1b")
        lock.console(f'summon minecraft:{mob} {x + 5.5!r} {y} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,PersistenceRequired:1b}}')
        lock.sync()
        flees = False
        for _ in range(60):         # (where it would run to is drawn, and each time may be nowhere it can)
            lock.run(1)
            a.absorb()
            if flees := "AvoidEntityGoal" in p.running(eid):
                break
        out.append((f"a trader and a {mob}", {"flees": flees}))

    # ---- its time, and its llama's
    for stays in (0, 1, 6):
        begin()
        eid, tag = p.summon_even("wandering_trader", x + 0.5, float(y), z + 0.5, STILL + f",DespawnDelay:{stays}")
        llama, of_llama = p.summon_even("trader_llama", x + 0.5, float(y), z + 2.5, STILL + f",DespawnDelay:900,leash:{{UUID:{p.of_tag(tag, 'UUID')}}},PersistenceRequired:0b")
        lock.sync()
        known, gone = len(a.added), {}
        for tick in range(1, 13):
            lock.run(1)
            a.absorb()
            for name, who in (("trader", eid), ("llama", llama)):
                if who not in a.mobs:
                    gone.setdefault(name, tick)
        out.append((f"a trader that stays for {stays}, and its llama", {"gone after": gone, "left behind": p.items_of(known)}))

    # ---- who hurts it is spat at by the llama it leads
    for led in (True, False):
        begin()
        eid, tag = p.summon_even("wandering_trader", x + 0.5, float(y), z + 0.5, STILL)
        lead = f",leash:{{UUID:{p.of_tag(tag, 'UUID')}}}" if led else ""
        llama, of_llama = p.summon_even("trader_llama", x + 0.5, float(y), z + 2.5, STILL + lead)
        cow, of_cow = p.summon_even("cow", x + 3.5, float(y), z + 1.5, STILL)      # (within its home: five blocks about the trader)
        lock.run(4)
        a.absorb()
        lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:mob_attack by @e[tag={of_cow},limit=1]")
        lock.sync()
        # (Whom it is after no selector shows: it is seen by what it does about that.)
        known, since = len(a.added), {}
        for tick in range(1, 61):
            lock.run(1)
            a.absorb()
            if "RangedAttackGoal" in p.running(llama):
                since.setdefault("attacks", tick)
            if mc.ENTITY_TYPE["kLlamaSpit"] in a.kinds[known:]:
                since.setdefault("spits", tick)
        out.append((f"a trader that a cow hurts, and a llama {'on' if led else 'off'} its lead", {"in which tick it": since}))
    begin()
    lock.console("time set 6000")
    p.away()
    return {"trader": out}
