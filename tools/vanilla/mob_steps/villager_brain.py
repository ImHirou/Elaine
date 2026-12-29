# SPDX-License-Identifier: GPL-3.0-or-later
"""What a villager does by itself (src/server/mobs/villager_{places,work,sleep,raid,social,senses}.cpp): what its day has for it, which
block makes it what, which of several it goes to, how it lies in a bed and where it stands behind it, whom it is afraid of, what it makes
of what it carries at a composter, on a field and with another, its child, what it shows and gives a player.

Nearly every "when" of it is drawn: a step waits for what must come, and says what it came to - in ticks only where none of them is
drawn (from a click on its bed to the next sleep, from the first offer it shows to the second, from a hero's first tick to the gift)."""
import re
import struct

import mcproto as mc

# (The first is all the others: a quarter of an hour. One that changed is asked for by its own name.)
PARTS = {"villager_brain", "villager_days", "villager_beds", "villager_fears", "villager_works", "villager_meets", "villager_shows"}

STILL = ",OnGround:1b,attributes:[{id:\"minecraft:movement_speed\",base:0d}]"
IDLE = ",OnGround:1b,NoAI:1b,Silent:1b"
BRAINS = mc.DEBUG_SUBSCRIPTION["kBrains"]
POSE, SLEEPS_AT, IS = mc.DATA["kPose"], mc.DATA["kSleepingPos"], mc.VILLAGER_DATA["kVillagerData"]
HAND = mc.EQUIPMENT_SLOT["kMainhand"]
DROP, SWAP = 4, 7                       # ServerboundPlayerActionPacket.Action: DROP_ALL_ITEMS, SWAP_ITEM_WITH_OFFHAND
# Every block that is a workplace (PoiTypes), and what it makes of one that has no trade.
WORKPLACES = ("blast_furnace", "smoker", "cartography_table", "brewing_stand", "composter", "barrel", "fletching_table", "cauldron", "lectern",
              "stonecutter", "loom", "smithing_table", "grindstone")
# VillagerHostilesSensor.ACCEPTABLE_DISTANCE_FROM_HOSTILES, and three it is not afraid of.
FEARS = {"drowned": 8, "evoker": 12, "husk": 8, "illusioner": 12, "pillager": 15, "ravager": 12, "vex": 8, "vindicator": 10, "zoglin": 10, "zombie": 8,
         "zombie_villager": 8, "skeleton": 8, "witch": 8, "enderman": 8}


def trade(what: str, xp: int = 1) -> str:
    return f',VillagerData:{{type:"minecraft:plains",profession:"minecraft:{what}",level:1}},Xp:{xp}'


def carries(*stacks: tuple) -> str:
    return ",Inventory:[" + ",".join(f'{{id:"minecraft:{item}",count:{n}}}' for item, n in stacks) + "]"


def carried(inventory: str | None) -> dict:
    """What an `Inventory`, as an operator is told it, has: how many of what."""
    has: dict = {}
    for stack in re.findall(r"\{[^{}]*\}", inventory or ""):
        item, count = re.search(r'id: "minecraft:(\w+)"', stack), re.search(r"count: (\d+)", stack)
        if item and count:
            has[item[1]] = has.get(item[1], 0) + int(count[1])
    return has


def knows(**places: tuple) -> str:
    return ",Brain:{memories:{" + ",".join(f'"minecraft:{key}":{{value:{{dimension:"minecraft:overworld",pos:[I;{x},{y},{z}]}}}}'
                                           for key, (x, y, z) in places.items()) + "}}"


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    out: list = []
    names = {i: name for name, i in mc.ITEM.items()}
    block_of = lambda name, more=0: mc.BLOCK["k" + "".join(part.capitalize() for part in name.split("_"))] + more       # noqa: E731

    def begin(time: int = 1000, difficulty: str = "peaceful") -> None:
        p.away()
        p.clear_plot()
        lock.console(f"difficulty {difficulty}")
        lock.console(f"time set {time}")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console(f"effect clear {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        b.give(36, None)
        b.select(0)
        lock.run(2)
        a.absorb(), b.absorb()
        del a.sounds[:], a.events[:], a.level_events[:]

    def put(place: tuple, block: str) -> tuple:
        lock.console(f"setblock {at(place)} minecraft:{block}")
        return w(place)

    def comes(more: str, place: tuple = (6, 0, 8), dx: float = 0.5, dz: float = 0.5, kind: str = "villager") -> tuple:
        x, y, z = w(place)
        got = p.summon_even(kind, x + dx, float(y), z + dz, more)
        lock.sync()
        a.absorb()
        a.heads.pop(got[0], None)           # (what was told of whoever had that number before it: this server hands them out again)
        return got

    def until(what, ticks: int, step: int = 1) -> int | None:
        """After how many ticks, of so many at the most, `what` is so."""
        for tick in range(step, ticks + 1, step):
            lock.run(step)
            a.absorb(), b.absorb()
            if what():
                return tick
        return None

    def dump(eid: int) -> dict:
        return a.values.get((eid, BRAINS)) or {}

    def memory(eid: int, key: str) -> str | None:
        """(That it is there, if it is the time of something: the two servers' are their own.)"""
        for line in dump(eid).get("memories", []):
            name, _, text = line.partition(": ")
            if name == key:
                return text.partition(" (ttl")[0]
        return None

    def told(place: tuple) -> str:
        """A place of the plot as a brain's dump names it."""
        return "BlockPos{x=%d, y=%d, z=%d}" % w(place)

    def now() -> int:
        """`/time query gametime`, as an operator is answered."""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str("time query gametime"))
        lock.sync()
        for kind, data in a.log[mark:]:
            said = mc.Reader(bytes.fromhex(data)).nbt() if kind == "system_chat" else None
            if isinstance(said, dict) and said.get("translate") == "commands.time.query.gametime":
                return int(said["with"][0])
        raise SystemExit("/time query gametime was not answered")

    def is_(eid: int) -> int:
        return (a.data.get(eid, {}).get(IS) or (0, 0, 1))[1]

    def lies(eid: int) -> bool:
        return a.data.get(eid, {}).get(SLEEPS_AT) is not None

    def stands(tag: str) -> tuple | None:
        st = p.asked(tag)
        return st and (tuple(st["pos"]), tuple(st["rot"]), st["ground"])

    def ground(known: int) -> dict:
        """What lies there that did not: how many of each."""
        found: dict = {}
        for eid in p.new_of("kItem", known):
            stack = a.data.get(eid, {}).get(mc.ITEM_DATA["kItem"])
            if stack and a.mobs[eid][1][1] > -70:
                item = names.get(stack[0], stack[0])
                found[item] = found.get(item, 0) + stack[1]
        return dict(sorted(found.items()))

    beds = {"south": (0, 1), "north": (0, -1), "east": (1, 0), "west": (-1, 0)}

    def bedded(facing: str, walls: list, more: str = "", bunk: bool = False, woken: bool = False) -> tuple:
        """It lies in a bed with these blocks about it - or will, if it was woken just now: its id, its tag, the two halves."""
        begin(18000, "easy")
        dx, dz = beds[facing]
        low, high = (8, 0, 8), (8 + dx, 0, 8 + dz)
        for place in walls:
            put(place, "stone")
        levels = (0, 1) if bunk else (0,)
        for y in levels:
            put((low[0], y, low[2]), f"red_bed[facing={facing}]")
            put((high[0], y, high[2]), f"red_bed[facing={facing},part=head]")
        its = knows(home=w((high[0], levels[-1], high[2])))
        if woken:
            its = its.removesuffix("}}") + f',"minecraft:last_woken":{{value:{now()}L}}}}}}'
        # (Behind the bed's head, where none of the walls is: in one it is hurt, and in a panic if its sensor looks before it lies.)
        eid, tag = comes(STILL + its + more, (high[0] + dx, levels[-1], high[2] + dz))
        return eid, tag, [(low[0], levels[-1], low[2]), (high[0], levels[-1], high[2])]

    def uses(place: tuple, face: int, z: float = 0.5) -> None:
        """B stands four blocks from it and uses its hand on the block."""
        x, y, dz = w(place)
        lock.console("tp %s %r %d %r" % (p.name_b, x + 3.5, y, dz + 2.5))
        lock.sync()
        b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(x, y, dz) + mc.varint(face) + struct.pack(">fff", 0.5, 0.5, z) + bytes(2) + mc.varint(1))
        lock.sync()

    def halves(both: list) -> list:
        return [a.block(*w(place)) - block_of("red_bed") for place in both]

    def days() -> None:
        # ---- its day
        job, foot, head, bell = (8, 0, 8), (4, 0, 8), (4, 0, 9), (6, 0, 5)
        hours = (100, 2100, 2900, 3100, 5900, 6100, 8900, 9100, 9900, 10100, 10900, 11100, 11900, 12100, 18000, 23900)
        for name, more in (("one that has a workplace, a bed and a bell", trade("farmer") + knows(job_site=w(job), home=w(head), meeting_point=w(bell))),
                           ("one that has nothing", ""), ("a nitwit", trade("nitwit", 0)), ("one that has a bell alone", knows(meeting_point=w(bell))),
                           ("a child", ",Age:-24000"), ("a child that has a workplace", ",Age:-24000" + trade("farmer") + knows(job_site=w(job)))):
            begin()
            put(job, "composter"), put(bell, "bell")
            put(foot, "red_bed[facing=south]"), put(head, "red_bed[facing=south,part=head]")
            eid, tag = comes(STILL + more, (6, 0, 10))
            rows = []
            for hour in hours:
                lock.console(f"time set {hour}")
                lock.run(45)                # (asked every twenty ticks, and what an activity asks for - a bell - may be found meanwhile)
                a.absorb()
                rows.append((hour, sorted(dump(eid).get("activities", []))))
            d = dump(eid)
            out.append((f"the day of {name}", {"at": rows, "keys": [line.partition(": ")[0] for line in d.get("memories", [])]}))

        # ---- which block makes it what
        for block in WORKPLACES:
            begin(2500)
            put((8, 0, 8), block)
            eid, tag = comes(STILL, (6, 0, 8), dx=1.2)
            came = until(lambda: is_(eid) != 0, 400)
            lock.run(1)
            a.absorb()
            out.append((f"a {block} beside one without a trade", {"it took it": came is not None, "is": is_(eid), "Xp": p.of_tag(tag, "Xp"),
                                                                  "stars": sum(e == (eid, 14) for e in a.events), "at": memory(eid, "job_site") == told((8, 0, 8))}))
            lock.console(f"setblock {at((8, 0, 8))} air")
            lost = until(lambda: is_(eid) == 0, 5)
            out.append((f"...and it is gone, the {block}", {"tick": lost, "is": is_(eid), "job_site": memory(eid, "job_site")}))
        for block in ("furnace", "chest", "bell", "red_bed[part=head]", "bee_nest", "nether_portal", "lodestone"):
            begin(2500)
            put((8, 0, 8), block)
            eid, tag = comes(STILL, (6, 0, 8), dx=1.2)
            lock.run(150)
            a.absorb()
            out.append((f"a {block} beside one without a trade", {"is": is_(eid), "job_site": memory(eid, "job_site"), "home": memory(eid, "home") != "-",
                                                                  "meeting_point": memory(eid, "meeting_point") != "-"}))
        for name, more in (("a nitwit", trade("nitwit", 0)), ("a child", ",Age:-24000"), ("a mason", trade("mason"))):
            begin(2500)
            put((8, 0, 8), "composter")
            eid, tag = comes(STILL + more, (6, 0, 8), dx=1.2)
            lock.run(150)
            a.absorb()
            out.append((f"a composter beside {name}", {"is": is_(eid), "potential_job_site": memory(eid, "potential_job_site")}))

        # ---- which of several it goes to: the shortest way, not the nearest
        wall = [((x, y, 6), "stone") for x in range(2, 11) for y in range(3)]
        box = lambda x, z: [((x + dx, y, z + dz), "stone") for dx in (-1, 0, 1) for dz in (-1, 0, 1) for y in (0, 1) if (dx or dz or y)]      # noqa: E731
        for name, sites, more in (("two as far off", ((3, 0, 8), (9, 0, 8)), []), ("two as far off, the other way about", ((9, 0, 8), (3, 0, 8)), []),
                                  ("four about it", ((6, 0, 5), (6, 0, 11), (9, 0, 8), (3, 0, 8)), []), ("two side by side", ((10, 0, 8), (10, 0, 9)), []),
                                  ("one behind a wall and one further off", ((6, 0, 4), (6, 0, 13)), wall),
                                  ("one in a box, and one", ((8, 0, 8), (12, 0, 12)), box(8, 8)), ("one in a box", ((8, 0, 8),), box(8, 8)),
                                  ("one on a pillar, and one", ((8, 4, 8), (13, 0, 8)), [((8, y, 8), "stone") for y in range(4)]),
                                  ("five on pillars, and one", ((8, 4, 8), (8, 4, 7), (8, 4, 9), (7, 4, 7), (7, 4, 9), (13, 0, 8)),
                                   [((x, y, z), "stone") for x, z in ((8, 8), (8, 7), (8, 9), (7, 7), (7, 9)) for y in range(4)])):
            begin(2500)
            eid, tag = comes(STILL, (6, 0, 8))
            lock.run(5)                     # (from where it does not stand yet no way leads anywhere, and it draws for each when it asks again)
            for place, block in more:
                put(place, block)
            for place in sites:
                put(place, "composter")
            until(lambda: memory(eid, "potential_job_site") not in (None, "-"), 400)
            out.append((f"which of these it goes to: {name}", {"potential_job_site": memory(eid, "potential_job_site")}))

        # ---- one workplace for two: who is further in the trade
        for old, new in ((9, 5), (5, 9), (300, 299), (-5, 5)):
            begin(2500)
            site = put((6, 0, 8), "composter")
            one, two = (comes(STILL + trade("farmer", xp) + knows(job_site=site), place)[0] for xp, place in ((old, (3, 0, 8)), (new, (9, 0, 8))))
            until(lambda: "-" in (memory(one, "job_site"), memory(two, "job_site")), 60)
            out.append((f"a workplace of two, with {old} and {new} of experience", {"keeps it": [memory(e, "job_site") != "-" for e in (one, two)]}))

    def beds_of() -> None:
        # ---- its bed
        for facing in beds:
            dx, dz = beds[facing]
            head = (8 + dx, 8 + dz)
            about = {"nothing": [], "a wall on one side": [(head[0] + dz * s, y, head[1] + dx * s) for s in (1,) for y in (0, 1)],
                     "a wall on the other": [(head[0] - dz * s, y, head[1] - dx * s) for s in (1,) for y in (0, 1)],
                     "walls on both": [(x + dz * s, y, z + dx * s) for s in (1, -1) for x, z in (head, (8, 8)) for y in (0, 1)]}
            for name, walls in about.items():
                if name != "nothing" and facing in ("north", "east"):
                    continue
                for how in ("a hand on the bed", "a blow", "the bed is gone", "the morning"):
                    if name != "nothing" and how != "a hand on the bed":
                        continue
                    eid, tag, both = bedded(facing, walls)
                    asleep = until(lambda: lies(eid), 60)
                    facts = {"asleep": asleep is not None, "lies": stands(tag), "pose": a.data.get(eid, {}).get(POSE), "in": a.data.get(eid, {}).get(SLEEPS_AT),
                             "bed": halves(both), "activities": sorted(dump(eid).get("activities", [])), "sleeping_pos": p.of_tag(tag, "sleeping_pos"),
                             "slept": memory(eid, "last_slept") != "-"}
                    if how == "a hand on the bed":
                        uses(both[1], 1)
                    elif how == "a blow":
                        lock.console(f"damage @e[tag={tag},limit=1] 1")
                    elif how == "the bed is gone":
                        lock.console(f"setblock {at(both[1])} air")
                        lock.run(1)
                    else:
                        lock.console("time set 1000")
                        until(lambda: not lies(eid), 25)
                    lock.sync()
                    a.absorb()
                    facts |= {"then it is": stands(tag), "still asleep": lies(eid), "the pose": a.data.get(eid, {}).get(POSE), "the bed": halves(both)}
                    if how == "the morning":        # (nobody is about it that it might have looked at as it lay there)
                        facts["its head, in the tick it is up"] = a.heads.get(eid)
                    if how == "a hand on the bed" and name == "nothing":
                        facts["asleep again, ticks later"] = until(lambda: lies(eid), 130)
                    out.append((f"a bed to the {facing} with {name} about it, and {how}", facts))
        for facing in ("south", "west"):
            eid, tag, both = bedded(facing, [], bunk=True)
            lock.console(f"tp @e[tag={tag}] {' '.join(str(v) for v in (w(both[1])[0] + 0.5, w(both[1])[1] + 1, w(both[1])[2] + 0.5))}")
            until(lambda: lies(eid), 60)
            facts = {"asleep": lies(eid), "lies": stands(tag)}
            lock.console(f"damage @e[tag={tag},limit=1] 1")
            lock.sync()
            a.absorb()
            out.append((f"the upper of two beds to the {facing}", {**facts, "then it is": stands(tag)}))
        for name, more, woken in (("a child", ",Age:-24000", False), ("one woken a moment ago", "", True), ("a nitwit", trade("nitwit", 0), False)):
            eid, tag, both = bedded("south", [], more, woken=woken)
            lain = until(lambda: lies(eid), 130)
            out.append((f"a bed and {name}", {"lies": stands(tag), "after": lain if woken else lain is not None}))
        eid, tag, both = bedded("south", [], ",Age:-60")
        until(lambda: lies(eid), 30)
        grown = until(lambda: not lies(eid), 70)
        out.append(("one that grows up in its bed", {"Age": p.of_tag(tag, "Age"), "it is up": grown is not None, "then it is": stands(tag),
                                                     "asleep again, ticks later": until(lambda: lies(eid), 130)}))
        # ...and what it has no more: a bed that somebody lies in - who is a villager, or nobody that is seen -, a workplace that another of the
        # trade wants, one it has not got to within a minute
        for name in ("nobody", "a villager"):
            begin(18000)
            put((8, 0, 8), "red_bed[facing=south]"), put((8, 0, 9), "red_bed[facing=south,part=head]")
            eid, tag = comes(STILL, (3, 0, 8))
            until(lambda: memory(eid, "home") not in (None, "-"), 400)
            if name != "nobody":
                other = comes(STILL + f",sleeping_pos:[I;{','.join(str(v) for v in w((8, 0, 9)))}]", (10, 0, 11))
                lock.run(3)
            put((8, 0, 9), "red_bed[facing=south,part=head,occupied=true]")
            gone = until(lambda: memory(eid, "home") == "-", 5)
            lock.run(50)
            a.absorb()
            facts = {"tick": gone, "fifty later": memory(eid, "home")}
            if name != "nobody":
                lock.console(f"kill @e[tag={other[1]}]")
            put((8, 0, 9), "red_bed[facing=south,part=head]")
            # (As long as it still walks where it was going to as it found the bed, a look for that bed gets the path of this walk, and is in vain:
            # PathNavigation.createPath, "targets.contains(this.targetPos)". 250 ticks at the most, and up to forty to the next look.)
            out.append((f"its bed is taken, by {name}", {**facts, "it has it again": until(lambda: memory(eid, "home") != "-", 300) is not None}))
        begin(2500)
        eid, tag = comes(STILL, (3, 0, 8))
        lock.run(5)
        put((6, 0, 8), "composter")
        until(lambda: memory(eid, "potential_job_site") not in (None, "-"), 100)
        farmer, _ = comes(STILL + trade("farmer"), (6, 0, 4))
        yields = until(lambda: memory(farmer, "potential_job_site") not in (None, "-"), 60)
        facts = {"within a look": yields is not None, "of the two": [memory(e, "potential_job_site") for e in (eid, farmer)], "job_site": memory(farmer, "job_site")}
        out.append(("a workplace in mind, and a farmer that has none", {**facts, "given up, ticks later": until(lambda: memory(farmer, "potential_job_site") == "-", 1300)}))
        for name, place, more in (("no bed", (8, 0, 8), ""), ("a bed", (8, 0, 9), "red_bed[facing=south,part=head]"), ("a chest", (8, 0, 9), "chest")):
            begin(18000)
            if more:
                put((8, 0, 9), more)
            eid, tag = comes(STILL + f",sleeping_pos:[I;{','.join(str(v) for v in w(place))}]", (5, 0, 5))
            rows = [stands(tag)]
            for _ in range(2):
                lock.run(1)
                rows.append(stands(tag))
            a.absorb()
            out.append((f"one that a tag has asleep where there is {name}", {"tick by tick": rows, "asleep": lies(eid), "pose": a.data.get(eid, {}).get(POSE)}))
        for kind in ("cow", "zombie"):
            begin(18000, "easy")
            put((8, 0, 8), "red_bed[facing=south]"), put((8, 0, 9), "red_bed[facing=south,part=head]")
            eid, tag = comes(STILL + f",sleeping_pos:[I;{','.join(str(v) for v in w((8, 0, 9)))}]", (5, 0, 5), kind=kind)
            lock.run(20)
            a.absorb()
            facts = {"asleep": lies(eid), "is": stands(tag)[0] if stands(tag) else None, "the bed": halves([(8, 0, 8), (8, 0, 9)])}
            lock.console(f"damage @e[tag={tag},limit=1] 1")
            lock.sync()
            a.absorb()
            out.append((f"a {kind} that a tag has in a bed", {**facts, "hit it is": stands(tag), "still asleep": lies(eid)}))

    def fears() -> None:
        # ---- whom it is afraid of
        for kind, far in FEARS.items():
            for off in (-0.4, 0.4):
                begin(18000, "easy")
                eid, tag = comes(STILL, (1, 0, 1))
                comes(IDLE, (1, 0, 1), dx=0.5 + far + off, kind=kind)
                lock.run(45)
                a.absorb()
                out.append((f"a {kind} {far + off} blocks off", {"nearest_hostile": memory(eid, "nearest_hostile") != "-", "activities": sorted(dump(eid).get("activities", []))}))

        # ---- a bell that is rung, and one in its first tick, which is at nothing else yet: whether it hears it, where it hides, and when that is
        # over; and one that sleeps
        for name, place, more, bed in (("a bed ten blocks off", (8, 0, 2), "", (8, 0, 12)), ("a bed beside it", (6, 0, 4), "", (6, 0, 5)), ("no bed", (8, 0, 2), "", None),
                                       ("the bell 31.5 blocks under it", (8, 32, 6), ",NoGravity:1b", None), ("the bell 32.5 blocks under it", (8, 33, 6), ",NoGravity:1b", None),
                                       ("its bed, in which it sleeps", None, "", None)):
            if place:
                begin(1000)
                if bed:
                    put(bed, "red_bed[facing=south]"), put((bed[0], 0, bed[2] + 1), "red_bed[facing=south,part=head]")
                put((8, 0, 6), "bell[attachment=floor,facing=north]")
                eid, tag = comes(STILL + more, place)
            else:
                eid, tag, _ = bedded("south", [])
                put((8, 0, 6), "bell[attachment=floor,facing=north]")
                until(lambda: lies(eid), 60)
            uses((8, 0, 6), 3, 1.0)
            rows = []
            for ticks in (1, 1, 1, 1, 294, 1, 1, 1, 1, 1):          # (the ring is an event of the first)
                lock.run(ticks)
                a.absorb()
                rows.append((sorted(dump(eid).get("activities", [])), memory(eid, "hiding_place"), memory(eid, "heard_bell_time") != "-", lies(eid)))
            out.append((f"a bell is rung, and there is {name}", {"tick by tick, and from the 298th on": rows}))

    def works() -> None:
        # ---- a farmer at its composter. (Of what goes into it a part does, drawn: the first always. Seven at the most fill it, or twenty go.)
        for level, *stacks in ((0, ("wheat", 2)), (0, ("wheat", 3)), (0, ("wheat", 8)), (0, ("wheat", 64)), (0, ("wheat", 9), ("bread", 36)), (0, ("wheat", 9), ("bread", 37)),
                               (0, ("bread", 60), ("wheat", 9)), (0, ("wheat_seeds", 10)), (0, ("wheat_seeds", 13)), (0, ("wheat_seeds", 6), ("wheat_seeds", 7)),
                               (0, ("beetroot_seeds", 12), ("wheat_seeds", 12)), (0, ("wheat_seeds", 64), ("wheat_seeds", 20)), (8, ("wheat_seeds", 11)), (8, ("potato", 40)),
                               (0, ("wheat", 9), *[("stick", 64)] * 7), (7, ("wheat_seeds", 40))):
            begin(2500)
            put((8, 0, 8), f"composter[level={level}]")
            if level == 7:
                lock.run(21)        # (it is ripe after twenty: whether the farmer comes to it before that is drawn)
            eid, tag = comes(STILL + trade("farmer") + knows(job_site=w((8, 0, 8))) + carries(*stacks), (6, 0, 8), dx=1.2)
            known, seen = len(a.added), len(a.sounds)
            until(lambda: mc.SOUND["kEntityVillagerWorkFarmer"] in a.sounds[seen:], 900)
            lock.run(1)
            a.absorb()
            now, inventory = a.block(*w((8, 0, 8))) - block_of("composter"), p.of_tag(tag, "Inventory")
            seeds = [item for item, _ in stacks if item.endswith("_seeds")]
            used = sum(n for item, n in stacks if item in seeds) - sum(n for item, n in carried(inventory).items() if item in seeds)
            # (Of so few that none of it can fill it what it uses is no draw's; of more it is twenty, or it was full before.)
            few = sum(n for item, n in stacks if item in seeds) <= 24
            out.append((f"a farmer with {' and '.join(f'{n} {item}' for item, n in stacks)} at a composter of level {level}", {
                "Inventory": inventory if few else None, "used": used if few else used == 20 or 0 <= used < 20 and now >= 7,
                "level": now in range(1, 9) if seeds else now, "lies there": ground(known), "emptied": mc.SOUND["kBlockComposterEmpty"] in a.sounds[seen:],
                "keeps when it worked": memory(eid, "last_worked_at_poi") is not None}))

        # ---- ...and on its field: the block it stands in
        for item, ripe in (("wheat_seeds", "wheat[age=7]"), ("potato", "wheat[age=7]"), ("carrot", "carrots[age=7]"), ("beetroot_seeds", "beetroots[age=3]"),
                           ("torchflower_seeds", "potatoes[age=7]"), ("pitcher_pod", "wheat[age=7]"), ("apple", "wheat[age=7]"), ("wheat_seeds", "air")):
            begin(2500)
            put((8, 0, 11), "composter"), put((8, -1, 8), "farmland[moisture=7]"), put((8, 0, 8), ripe)
            eid, tag = comes(STILL + trade("farmer") + knows(job_site=w((8, 0, 11))) + carries((item, 3)), (8, 0, 8))
            was = a.block(*w((8, 0, 8)))
            known = len(a.added)
            began = until(lambda: a.block(*w((8, 0, 8))) != was, 1500)
            rows = [a.block(*w((8, 0, 8)))]
            for _ in range(4):
                lock.run(1)
                a.absorb()
                rows.append(a.block(*w((8, 0, 8))))
            out.append((f"a farmer with {item} on {ripe}", {"it did something": began is not None, "tick by tick": rows, "Inventory": p.of_tag(tag, "Inventory"),
                                                            "something lies there": bool(ground(known))}))
        for block in ("wheat", "carrots[age=6]", "potatoes[age=7]", "torchflower_crop", "sweet_berry_bush"):
            begin(2500)
            put((8, 0, 11), "composter"), put((8, -1, 8), "farmland[moisture=7]"), put((8, 0, 8), block)
            eid, tag = comes(STILL + trade("farmer") + knows(job_site=w((8, 0, 11))) + carries(("bone_meal", 3)), (8, 0, 8))
            was = a.block(*w((8, 0, 8)))
            began = until(lambda: a.block(*w((8, 0, 8))) != was or any(kind == 1505 for kind, *_ in a.level_events), 900)
            out.append((f"a farmer with bone meal in {block}", {"it grew": began is not None, "holds": names.get((a.worn.get(eid, {}).get(HAND) or (0,))[0]),
                                                               "told": sorted({(kind, data) for kind, _, data in a.level_events if kind == 1505})}))

    def meets() -> None:
        # ---- two that meet: what the one throws the other, in the tick it is at that (TradeWithVillager); and what it is told, once a minute, if it
        # was the one that came
        for name, one, other in (
                ("a farmer with bread and one of no trade", trade("farmer") + carries(("bread", 64)), carries()),
                ("a farmer with a little bread and one that is full", trade("farmer") + carries(("bread", 25)), carries(("bread", 60))),
                ("a farmer with stacks of all kinds", trade("farmer") + carries(("wheat", 64), ("potato", 33), ("bread", 20), ("beetroot", 64)), ""),
                ("a mason with bread and one that is hungry", trade("mason") + carries(("bread", 40)), ""),
                ("a mason with bread and one that is full", trade("mason") + carries(("bread", 40)), carries(("bread", 60))),
                ("a mason with seeds and bone meal and a farmer", trade("mason") + carries(("bone_meal", 30), ("wheat_seeds", 64)), trade("farmer")),
                ("two farmers, one with seeds", trade("farmer") + carries(("wheat_seeds", 64)), trade("farmer")),
                ("one that has heard something and one that has not", "", "")):
            # (None of them is of an age to have a child: that would be three loaves of each, every time it comes to it.)
            begin(1000)
            eid, tag = comes(STILL + ",Age:24000" + one, (5, 0, 8))
            comes(STILL + ",Age:24000" + other + ",Gossips:[{Type:minor_negative,Value:100,Target:[I;1,2,3,4]}]", (7, 0, 8))
            known = len(a.added)
            if one or other:
                met = until(lambda: any("TradeWithVillager" in line for line in dump(eid).get("behaviors", [])), 4000)
                lock.run(2)
                a.absorb()
                out.append((name, {"they have met": met is not None, "it has": p.of_tag(tag, "Inventory"), "lies there": ground(known)}))
            else:
                spoke = until(lambda: p.of_tag(tag, "Gossips[0]") is not None, 10000, step=20)
                out.append((name, {"they have talked": spoke is not None, "heard": p.of_tag(tag, "Gossips[0].Value")}))

        # ---- a child
        for name, one, two, room in (("that have bread for one", carries(("bread", 3)), carries(("bread", 3)), True), ("that have more", carries(("bread", 9)), carries(("potato", 20)), True),
                                     ("of whom one has eaten", ",FoodLevel:5b" + carries(("bread", 5)), ",FoodLevel:12b", True), ("where no bed is free", carries(("bread", 3)), carries(("bread", 9)), False)):
            begin(1000)
            lock.console("kill @e[type=villager]")
            for i, x in enumerate((3, 6, 9)[:3 if room else 2]):
                put((x, 0, 4), "red_bed[facing=south]"), put((x, 0, 5), "red_bed[facing=south,part=head]")
            pair = [comes(STILL + more, (x, 0, 8)) for more, x in ((one, 5), (two, 7))]
            until(lambda: all(memory(e, "home") not in (None, "-") for e, _ in pair), 400)
            known, seen = len(a.added), len(a.events)
            ended = until(lambda: p.new_of("kVillager", known) or any(what == 13 for _, what in a.events[seen:]), 6000)
            lock.sync()
            a.absorb()
            out.append((f"two {name}", {"it ended": ended is not None, "children": len(p.new_of("kVillager", known)),
                                        "each": [(p.of_tag(tag, "Inventory"), p.of_tag(tag, "FoodLevel"), int(p.of_tag(tag, "Age") or 0) in range(5990, 6001),
                                                  [what for who, what in a.events[seen:] if who == e and what in (13, 18)].count(13)) for e, tag in pair],
                                        "its bed is the third": sorted(memory(e, "home") or "" for e in [e for e, _ in pair] + p.new_of("kVillager", known))
                                        == sorted("BlockPos{x=%d, y=%d, z=%d}" % w((x, 0, 5)) for x in (3, 6, 9)) if room else None}))
            lock.console("kill @e[type=villager]")
            lock.console("time set 1000")

    def shows() -> None:
        # ---- what it shows of its offers, tick by tick from the first on; and what it gives a hero, ticks after they are one
        offer = lambda buy, sell, more="": f'{{buy:{{id:"minecraft:{buy}",count:1}},sell:{{id:"minecraft:{sell}",count:1}},maxUses:9{more}}}'         # noqa: E731
        goods = ",Offers:{Recipes:[" + ",".join((offer("emerald", "diamond", ",uses:9"), offer("emerald", "bone"), offer("stick", "apple"),
                                                 offer("coal", "book", ',buyB:{id:"minecraft:emerald",count:2}'))) + "]}"
        hands = lambda what: b.c.send("player_action", mc.varint(what) + mc.pack_block_pos(0, 0, 0) + b"\x00" + mc.varint(0))       # noqa: E731
        begin(1000)
        x, y, z = w((6, 0, 8))
        lock.console("tp %s %r %d %r" % (p.name_b, x + 3.5, y, z + 0.5))
        b.give(36, "kEmerald", 1), b.give(37, "kStick", 1)
        b.select(0)
        lock.sync()
        eid, tag = comes(STILL + trade("librarian") + goods)
        until(lambda: a.worn.get(eid, {}).get(HAND), 60)
        rows, had = [], None
        # (An empty hand is another stack than the emerald that was moved out of it, and the same as one that was dropped.)
        does = {90: lambda: b.select(1), 130: lambda: b.select(2), 150: lambda: b.select(0), 165: lambda: hands(SWAP), 175: lambda: hands(SWAP), 185: lambda: hands(DROP)}
        for tick in range(195):
            if tick in does:
                does[tick]()
                lock.sync()
            now = names.get((a.worn.get(eid, {}).get(HAND) or (0,))[0])
            if now != had:
                rows.append((tick, now))
            had = now
            lock.run(1)
            a.absorb()
        out.append(("what it shows who holds an emerald, a stick from the ninetieth tick on, nothing from the 130th, an emerald from the 150th, which is in the other hand"
                    " from the 165th to the 175th and dropped in the 185th", {"in which tick, and what": rows}))
        lock.console("kill @e[type=item]")
        for what in ("armorer", "mason", "farmer", "none", "nitwit"):
            begin(1000)
            lock.console("tp %s %r %d %r" % (p.name_b, x + 3.5, y, z + 0.5))
            lock.sync()
            eid, tag = comes(STILL + trade(what))
            lock.run(60)
            a.absorb()
            known = len(a.added)
            lock.console(f"effect give {p.name_b} minecraft:hero_of_the_village 1000")
            lock.sync()
            gave = until(lambda: p.new_of("kItem", known), 700)
            out.append((f"what a villager gives a hero, of the trade {what}", {"after": gave, "one thing": len(p.new_of("kItem", known)),
                                                                              "turned to them": memory(eid, "look_target") == p.name_b}))
            lock.console(f"effect clear {p.name_b}")

    for part, steps in (("villager_days", days), ("villager_beds", beds_of), ("villager_fears", fears), ("villager_works", works), ("villager_meets", meets),
                        ("villager_shows", shows)):
        if part in p.only or "villager_brain" in p.only or not p.only & PARTS:
            steps()
    begin()
    return {"villager_brain": out}
