# SPDX-License-Identifier: GPL-3.0-or-later
"""An axolotl, step by step (src/server/mobs/mob_axolotl.cpp): what its Brain holds, the way it swims to a cod and bites it, whom it lets
be, how it plays dead and mends, what a player has of it who kills what it is after, its bucket, its young. What is drawn - whether a
hit makes it play dead, when a sensor has its turn - is no step: it is waited for, or its tag says it."""
import re

import mcproto as mc

PARTS = {"axolotl"}

BRAINS, GOALS = mc.DEBUG_SUBSCRIPTION["kBrains"], mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
SATED = '"minecraft:has_hunting_cooldown":{value:1b,ttl:100000L}'
VARIANT, DEAD = mc.AXOLOTL_DATA["kVariant"], mc.AXOLOTL_DATA["kPlayingDead"]
KNOWS = {"attack_target", "breed_target", "has_hunting_cooldown", "hurt_by_entity", "is_panicking", "nearest_attackable", "play_dead_ticks",
         "temptation_cooldown_ticks", "tempting_player"}


def record(p) -> dict:
    a, b, lock, w, at = p.a, p.b, p.lock, p.w, p.at
    out: list = []

    def step(ticks: int = 1) -> None:
        for _ in range(ticks):
            lock.run(1)
            a.absorb()
            b.absorb()

    def wait(what, ticks: int) -> int | None:
        for tick in range(1, ticks + 1):
            step()
            if what():
                return tick
        return None

    def begin(*build, mode: str = "creative", stands: tuple | None = None) -> None:
        """A plot with nothing on it but `build`, by night; B with nothing in its hand, beside the plot or at `stands`."""
        p.away()
        p.clear_plot()
        for lo, hi, block in build:
            lock.console(f"fill {at(lo)} {at(hi)} minecraft:{block}")
        lock.console("difficulty normal")       # (in peace there is no drowned, and no zoglin)
        lock.console("time set 18000")
        lock.console(f"gamemode {mode} {p.name_b}")
        lock.console(f"clear {p.name_b}")
        lock.console(f"effect clear {p.name_b}")
        if stands is None:
            lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        else:
            x, y, z = w(stands)
            lock.console(f"tp {p.name_b} {x + 0.5!r} {y} {z + 0.5!r}")
        b.select(0)
        lock.sync()
        step(2)
        del a.sounds[:]

    # A tank in the plot: water three deep in glass, with two blocks of air under its lid.
    TANK = (((1, 0, 3), (13, 5, 13), "glass"), ((2, 3, 4), (12, 4, 12), "air"), ((2, 0, 4), (12, 2, 12), "water"))

    def axolotl(where: tuple, more: str = STILL, remembers: str = "") -> tuple:
        x, y, z = w(where)
        brain = f",Brain:{{memories:{{{remembers}}}}}" if remembers else ""
        return p.summon_even("axolotl", x + 0.5, float(y), z + 0.5, brain + more)

    def other(kind: str, where: tuple, more: str = "") -> None:
        """Somebody that does not think, and that is told of by what it is."""
        x, y, z = w(where)
        lock.console(f'summon minecraft:{kind} {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp","other","{kind}"],NoAI:1b,Silent:1b,'
                     f'PersistenceRequired:1b,CustomName:"the {kind}"{more}}}')
        lock.sync()
        a.absorb()

    def dump(eid: int) -> dict:
        return a.values.get((eid, BRAINS)) or {}

    def memories(eid: int) -> dict:
        found = {}
        for line in dump(eid).get("memories", []):
            key, _, text = line.partition(": ")
            if key in KNOWS:
                found[key] = re.sub(r" \(ttl: \d+\)", " (ttl)", text).replace(p.name_b, "B")
        return found

    def runs(eid: int, behavior: str) -> bool:
        return any(behavior in line for line in dump(eid).get("behaviors", []))

    def cooldown(tag: str) -> int | None:
        kept = re.search(r'has_hunting_cooldown"?: \{([^}]*)\}', p.of_tag(tag, "Brain") or "")
        ttl = kept and re.search(r"ttl: (\d+)", kept[1])
        return int(ttl[1]) if ttl else None

    # ---- with nobody about: all its Brain holds, what is shown of it, its tag
    begin(*TANK)
    eid, tag = axolotl((4, 1, 8), STILL + ",Variant:3")
    step(25)
    d = dump(eid)
    out.append(("an axolotl", {"health": (d.get("health"), d.get("max_health")), "activities": d.get("activities"),
                               "keys": [line.partition(": ")[0] for line in d.get("memories", [])], "memories": memories(eid),
                               "goals": a.values.get((eid, GOALS)), "shown": a.data.get(eid, {}).get(VARIANT),
                               "tag": {key: p.of_tag(tag, key) for key in ("Variant", "FromBucket", "Age", "ForcedAge", "AgeLocked", "InLove")}}))
    # ---- one a command makes with no tag: of a common kind, and grown
    begin(*TANK)
    lock.console("summon minecraft:axolotl %r %d %r" % (w((4, 1, 8))[0] + 0.5, w((4, 1, 8))[1], w((4, 1, 8))[2] + 0.5))
    lock.sync()
    new = "@e[type=axolotl,tag=!mp,limit=1]"
    out.append(("an axolotl with no tag", {"a common one": p.query(new, "Variant") in ("0", "1", "2", "3"), "Age": p.query(new, "Age")}))

    # ---- after a cod: once it is, and looks at it, it is let go; its way tick by tick, its bites, and what it is at then. (Where it
    # was off to before is drawn, and how fast: MoveToTargetSink takes a new walk target, and its speed, when that is over two blocks
    # from the last. So the cod is put elsewhere twice, further than that from wherever it was.)
    begin(*TANK)
    eid, tag = axolotl((3, 1, 8))
    other("cod", (8, 1, 4))
    after = wait(lambda: memories(eid).get("attack_target") == "the cod", 60)
    for where in ((8, 1, 12), (9, 1, 8)):
        x, y, z = w(where)
        lock.console(f"tp @e[tag=cod] {x + 0.5!r} {y} {z + 0.5!r}")
        lock.sync()
        step(3)
    step(20)
    facts = {"after it within 60": after is not None, "activities": dump(eid).get("activities"), "memories": memories(eid)}
    out.append(("an axolotl and a cod", facts))
    lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
    lock.sync()
    bite = mc.SOUND["kEntityAxolotlAttack"]
    facts, health = {}, p.of_tag("cod", "Health")
    for tick in range(1, 61):
        step()
        st = p.asked(tag)
        facts[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), tuple(st["rot"]))
        if (now := p.of_tag("cod", "Health")) != health:
            facts["bites in"], facts["leaves it"] = tick, now
            break
    out.append(("an axolotl swims to a cod, tick by tick", facts))
    facts = {"bites again in": wait(lambda: a.sounds.count(bite) == 2, 60), "leaves it": p.of_tag("cod", "Health")}
    facts["is done in"] = wait(lambda: "idle" in (dump(eid).get("activities") or []), 5)
    facts["hunts nobody for"] = cooldown(tag)
    out.append(("an axolotl kills a cod", facts))

    # ---- the same, of one on the bottom, behind it and below: a cell that touches the ground is a WATER_BORDER, and no path goes straight
    # down into one (AmphibiousNodeEvaluator.isVerticalNeighborValid) - it ends over the cod, and the axolotl swims rounds there. (In its
    # first hundred ticks, seventy of them until it is turned to where the cod was: then its navigation looks how far it has come,
    # calls that stuck, and how long it waits is drawn - PathNavigation.doStuckDetection, MoveToTargetSink.stop. And told by where it
    # ends: in the tick between two LookAtTargetSink, of 45 to 90 ticks each, its look does not add its one degree to the pitch.)
    begin(*TANK)
    eid, tag = axolotl((8, 2, 8))
    other("cod", (12, 0, 4))
    facts = {"after it": False}
    for _ in range(45):
        step()
        facts["after it"] |= memories(eid).get("attack_target") == "the cod"
    for where, ticks in (((12, 0, 12), 3), ((12, 0, 4), 22), ((5, 0, 7), 0)):
        x, y, z = w(where)
        lock.console(f"tp @e[tag=cod] {x + 0.5!r} {y} {z + 0.5!r}")
        lock.sync()
        if ticks:
            step(ticks)
    lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base reset")
    lock.sync()
    lowest = 9.0
    for _ in range(29):
        step()
        st = p.asked(tag)
        lowest = min(lowest, st["pos"][1] - w((0, 0, 0))[1])
    facts["comes down to"] = round(lowest, 1)
    facts["can reach it"] = "cant_reach_walk_target_since: -" in dump(eid).get("memories", [])
    facts["leaves it"] = p.of_tag("cod", "Health")
    out.append(("an axolotl over a cod on the bottom", facts))

    # ---- whom it is after, by where that one is and what it has eaten
    for name, kind, where, remembers in (
            ("a cod above the water", "cod", (8, 4, 8), ""), ("a cod eight blocks off", "cod", (11, 1, 8), ""), ("a cod nine blocks off", "cod", (12, 1, 8), ""),
            ("a cod", "cod", (8, 1, 8), SATED), ("a drowned", "drowned", (8, 1, 8), SATED), ("a guardian", "guardian", (8, 1, 8), SATED),
            ("a pig", "pig", (8, 1, 8), ""), ("a turtle", "turtle", (8, 1, 8), ""), ("a frog", "frog", (8, 1, 8), ""), ("a tadpole", "tadpole", (8, 1, 8), ""),
            ("a squid", "squid", (8, 1, 8), ""), ("a glow squid", "glow_squid", (8, 1, 8), ""), ("a pufferfish", "pufferfish", (8, 1, 8), "")):
        begin(*TANK)
        eid, tag = axolotl((3, 1, 8), remembers=remembers)
        other(kind, where)
        step(45)
        out.append((f"an axolotl{' that has hunted' if remembers else ''} and {name}",
                    {key: memories(eid).get(key) for key in ("nearest_attackable", "attack_target")}))

    # ---- it plays dead for as long as its tag says: B hurt it, by nothing (which no draw makes two hundred ticks of), and it mends
    begin(*TANK)
    eid, tag = axolotl((4, 1, 8), STILL + ",Health:8f", '"minecraft:play_dead_ticks":{value:100}')
    lock.console(f"damage @e[tag={tag},limit=1] 0 minecraft:mob_attack by {p.name_b}")
    lock.sync()
    known, lies = [], None
    for tick in range(1, 111):
        step()
        now = bool(a.data.get(eid, {}).get(DEAD, False))
        if now != lies:
            known.append((tick, now, dump(eid).get("activities"), memories(eid).get("play_dead_ticks")))
            lies = now
        if tick == 21:
            facts = {"mends": runs(eid, "PlayDead"), "memories": memories(eid), "effect": p.of_tag(tag, "active_effects[0].id")}
    facts["is seen to"] = known
    facts["then"] = memories(eid)
    step(130)
    facts["has"] = p.of_tag(tag, "Health")
    out.append(("an axolotl plays dead", facts))
    # ---- ...on land it does not lie there, however long it is to
    begin()
    eid, tag = axolotl((4, 0, 8), STILL + ",Health:8f", '"minecraft:play_dead_ticks":{value:100}')
    lock.console(f"damage @e[tag={tag},limit=1] 0 minecraft:mob_attack by {p.name_b}")
    step(25)
    out.append(("an axolotl on land with that to do", {"mends": runs(eid, "PlayDead"), "shown": a.data.get(eid, {}).get(DEAD), "activities": dump(eid).get("activities"),
                                                       "effect": p.of_tag(tag, "active_effects[0].id")}))
    # ---- a zoglin beside one that does, and beside one that does not
    for name, more in (("plays dead", '"minecraft:play_dead_ticks":{value:1000}'), ("does not", "")):
        begin(*TANK)
        eid, tag = axolotl((3, 1, 8), STILL + ',CustomName:"the axolotl"', more)
        x, y, z = w((10, 0, 8))
        zoglin, _ = p.summon_even("zoglin", x + 0.5, float(y), z + 0.5, STILL)
        step(45)
        told = [line for line in dump(zoglin).get("memories", []) if line.startswith("attack_target:")]
        out.append((f"a zoglin and an axolotl that {name}", {"is after": told}))

    # ---- what B has of it that kills what it is after: once, again, and by another way
    begin(*TANK, mode="survival", stands=(0, 0, 8))
    eid, tag = axolotl((3, 1, 8))
    for name, how in (("by itself", "minecraft:generic"), ("by B", f"minecraft:player_attack by {p.name_b}"), ("by B again", f"minecraft:player_attack by {p.name_b}")):
        lock.console(f"effect give {p.name_b} minecraft:mining_fatigue infinite")
        other("drowned", (8, 1, 8))
        found = wait(lambda: memories(eid).get("attack_target") == "the drowned", 60)
        lock.console(f"damage @e[tag=drowned,limit=1] 100 {how}")
        step(2)
        # (A player's effects run on while the game stands still: how much of the hundred ticks is gone is this probe's own pace. The
        # first is over long before the second.)
        left = p.query(p.name_b, "active_effects") or ""
        spans = [int(v) for v in re.findall(r"duration: (\d+)", left)]
        facts = {"after it": found is not None, "B has": re.findall(r'id: "([^"]+)"', left), "of its hundred ticks": bool(spans) and 0 < spans[0] <= 100,
                 "is after": memories(eid).get("attack_target")}
        out.append((f"what an axolotl is after dies {name}", facts))
        lock.console("tp @e[tag=other] %d -300 %d" % (p.ox, p.oz))
        step(30)

    # ---- on land, and water five blocks off: where it goes, asked in its first tick
    for name, pond in (("five blocks off", ((9, -1, 6), (12, -1, 10), "water")), ("seven blocks off", ((11, -1, 6), (14, -1, 10), "water"))):
        begin(pond)
        eid, tag = axolotl((4, 0, 8))
        step(1)
        told = [line for line in dump(eid).get("memories", []) if line.startswith("walk_target:")]
        m = re.search(r"x=(-?\d+), y=(-?\d+), z=(-?\d+)", told[0]) if told else None
        o = w((0, 0, 0))
        goes = m and [int(m[i + 1]) - o[i] for i in range(3)]
        out.append((f"an axolotl on land, water {name}", {"goes into it": goes if goes and goes[1] < 0 else "no"}))

    # ---- and the way there, over the edge and in: from before it, and from where its middle is over the water already and it still
    # stands on the edge. The column it is in is none it looks for (TryFindLiquid: "pos.differsHorizontally(bodyBlockPos)"), and its way
    # to another begins at the corner that it stands on (WalkNodeEvaluator.getStart): it goes back first. (Its way is
    # planned in its second tick, in which it stands only if it fell in the first: so it says. A walk may be given up after 150 ticks: that
    # is drawn.)
    for name, x, more in (("before the edge", 6, ""), ("on the edge", 6.7, ",OnGround:1b,Motion:[0.0d,-0.0784d,0.0d]")):
        begin(((7, -1, 6), (12, -1, 10), "water"))
        eid, tag = axolotl((x, 0, 8), more)
        facts = {}
        for tick in range(1, 141):
            step()
            st = p.asked(tag)
            facts[f"tick {tick}"] = st and (tuple(st["pos"]), tuple(st["vel"]), st["rot"][0], st["ground"])
            if st and st["pos"][1] < w((0, 0, 0))[1] - 0.3:
                break
        out.append((f"an axolotl {name} goes into the water, tick by tick", facts))

    # ---- a bucket: how long it hunts nobody goes into it, and comes out of it
    begin(stands=(1, 0, 8))
    eid, tag = axolotl((3, 0, 8), ",NoAI:1b,Variant:2", '"minecraft:has_hunting_cooldown":{value:1b,ttl:1000L}')
    lock.console(f"gamemode survival {p.name_b}")
    lock.console(f"give {p.name_b} minecraft:water_bucket")
    lock.sync()
    b.c.send("interact", mc.interact(eid))
    lock.sync()
    step()
    # (Sorted: in which order a HashMap has them is by how it came to be as large as it is.)
    out.append(("an axolotl that has hunted goes into a bucket",
                {"B has": sorted(re.findall(r'[\w:"/]+: [^,{}\[\]]+', p.query(p.name_b, "Inventory") or ""))}))
    for says in ("{HuntingCooldown:700L}", "{HuntingCooldown:-5L}", "{Age:-600}"):
        lock.console("kill @e[type=minecraft:axolotl]")     # (the last one has no tag to tell it from this one by)
        begin()
        step(25)
        del a.sounds[:]
        x, y, z = (4, 0, 8)
        lock.console(f'setblock {at((x - 1, y, z))} minecraft:dispenser[facing=east]{{Items:[{{Slot:0b,id:"minecraft:axolotl_bucket",count:1,'
                     f'components:{{"minecraft:bucket_entity_data":{says}}}}}]}}')
        lock.console(f"setblock {at((x - 1, y, z + 1))} minecraft:redstone_block")
        lock.sync()
        step(5)
        one = "@e[type=axolotl,limit=1]"
        kept = re.search(r'has_hunting_cooldown"?: \{([^}]*)\}', p.query(one, "Brain") or "")
        out.append((f"an axolotl out of a bucket that says {says}",
                    {"hunts nobody": sorted(kept[1].split(", ")) if kept else None, "FromBucket": p.query(one, "FromBucket"), "Age": p.query(one, "Age"),
                     "Variant": p.query(one, "Variant"), "heard": a.sounds.count(mc.SOUND["kEntityAxolotlIdleAir"])}))

    # ---- two that are fed, and their young one
    begin(((2, 0, 7), (6, 2, 10), "glass"), ((3, 0, 8), (5, 1, 9), "water"), mode="survival", stands=(1, 0, 8))
    pair = [axolotl((x, 0, 8), f",Variant:{variant}") for x, variant in ((3, 1), (4, 3))]
    facts = {}
    for i, (eid, tag) in enumerate(pair):
        for item in ("cod_bucket", "tropical_fish_bucket"):
            lock.console(f"clear {p.name_b}")
            lock.console(f"give {p.name_b} minecraft:{item}")
            lock.sync()
            b.c.send("interact", mc.interact(eid))
            lock.sync()
            facts[f"{i}, {item}"] = (p.query(p.name_b, "Inventory"), p.of_tag(tag, "InLove"))
    lock.console(f"clear {p.name_b}")
    known = len(a.added)
    facts["young within 200"] = wait(lambda: bool(p.new_of("kAxolotl", known)), 200) is not None
    young = "@e[type=axolotl,tag=!mp,limit=1]"
    facts["young"] = {"of theirs": p.query(young, "Variant") in ("1", "3", "4"), "Age": p.query(young, "Age"), "stays": p.query(young, "PersistenceRequired")}
    # (Which of the two it was that had it, and so whose tick was over, is drawn.)
    facts["theirs"] = [p.of_tag(tag, "Age") in ("5999", "6000") for _, tag in pair]
    out.append(("two axolotls that are fed", facts))
    begin()
    return {"axolotl": out}
