# SPDX-License-Identifier: GPL-3.0-or-later
"""A warden, step by step (docs/conventions/game-events.md): how it comes up and goes, what it makes of what it hears, bumps into,
smells and is hurt by; its roar, its shriek and its blow; and the way it takes over a hill.

What is drawn is no step: when its sensor has its first turn, the second in which it first looks for those its tag names
(AngerManagement.conversionDelay), where about a shrieker it comes up, and at which pitch most of what it says is said. So what is told by
the tick is told from the tick something came in - a stone was set, it begins to roar, to sniff -, and from where it was summoned only
where nothing before that is drawn. It has no speed, and is told not to sniff wherever that would decide."""
import re
import struct

import mcproto as mc

PARTS = {"warden"}
BRAINS, PATHS = mc.DEBUG_SUBSCRIPTION["kBrains"], mc.DEBUG_SUBSCRIPTION["kEntityPaths"]
POSES = {value: name[1:] for name, value in mc.POSE.items()}
HEARD = {value: name[len("kEntityWarden"):] for name, value in mc.SOUND.items() if name.startswith("kEntityWarden")}
BY_ITSELF = 4.0         # Warden.getSoundVolume: how loud is what it says when a draw has it say something - and nothing else is
STANDS = 'OnGround:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'
NOT_YET = '"minecraft:dig_cooldown":{value:{},ttl:1200L}'
NO_SNIFF = '"minecraft:sniff_cooldown":{value:{},ttl:100000L}'


def holds(*memories: str) -> str:
    return "Brain:{memories:{%s}}" % ",".join(memories)


def record(p) -> dict:
    lock, a, b = p.lock, p.a, p.b
    out: list = []
    made_so_far = [0]
    said_with: dict = {}        # entity id -> the number behind an add_entity's place and turns: the watcher does not keep it
    rings: list = []            # (where, how many) of each ring of a shriek, on the plot
    corner = p.w((0, 0, 0))

    def absorb() -> None:
        for name, told in a.log:
            if name not in ("add_entity", "level_particles"):
                continue
            r = mc.Reader(bytes.fromhex(told))
            if name == "add_entity":
                eid = r.varint()
                r.take(16), r.varint(), r.take(24), mc.read_lp_vec3(r), r.take(3)
                said_with[eid] = r.varint()
            elif r.varint() == mc.PARTICLE["kSonicBoom"]:
                r.take(2)
                where = tuple(round(r.f64() - o, 4) + 0.0 for o in corner)
                r.take(24)
                rings.append((where, r.varint()))
        a.absorb()
        b.absorb()

    def forget() -> None:
        for told_of in (a.sounds, a.heard, a.voices, a.events, a.thrown, b.thrown, b.effects, rings):
            del told_of[:]

    def begin(at: tuple | None = None, mode: str = "creative", difficulty: str = "easy", shield: bool = False, chest: str | None = None) -> None:
        """A plot with nothing on it, by night, and B whole, in the middle of a cell of it, looking along it (None: beside it)."""
        p.away()
        p.clear_plot()
        lock.console("time set 18000")
        lock.console(f"difficulty {difficulty}")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console(f"effect clear {p.name_b}")
        if at is None:
            lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        else:
            x, y, z = p.w(at)
            lock.console(f"tp {p.name_b} {x + 0.5!r} {y} {z + 0.5!r} -90 0")
        lock.sync()
        b.give(36, "kStone", 64)
        b.give(45, "kShield" if shield else None)
        b.give(6, chest)        # (InventoryMenu: what is on the chest)
        b.select(0)
        lock.sync()
        if mode == "survival":
            lock.console(f"gamemode survival {p.name_b}")
            lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
        lock.run(2)
        absorb()
        forget()

    def step() -> None:
        lock.run(1)
        absorb()

    def made(kind: str, place: tuple, more: str, along: float = 0.0) -> tuple:
        """One in the middle of a cell, or so far along from it: its id, and a tag of its own."""
        made_so_far[0] += 1
        tag = f"wa{made_so_far[0]}"
        x, y, z = p.w(place)
        known = len(a.added)
        lock.console(f'summon minecraft:{kind} {x + 0.5 + along!r} {y} {z + 0.5!r} {{Tags:["mp","{tag}"],{more}}}')
        lock.sync()
        absorb()
        return p.new_of("k" + "".join(part.capitalize() for part in kind.split("_")), known)[0], tag

    def warden(place: tuple, *memories: str, more: str = "", along: float = 0.0) -> tuple:
        return made("warden", place, f"{STANDS},{holds(*memories)}" + ("," + more if more else ""), along)

    def pose(eid: int) -> str:
        return POSES[a.data.get(eid, {}).get(mc.DATA["kPose"], mc.POSE["kStanding"])]

    def dump(eid: int) -> dict:
        return a.values.get((eid, BRAINS)) or {}

    def memory(eid: int, key: str) -> str | None:
        """What it holds of that, as it was last told: B as B, a place as one of the plot, and no word of how long it has it for."""
        for line in dump(eid).get("memories", []):
            if line.startswith(key + ": "):
                text = re.sub(r" \(ttl: \d+\)", " (ttl)", line[len(key) + 2:]).replace(p.name_b, "B")
                return re.sub(r"BlockPos\{x=(-?\d+), y=(-?\d+), z=(-?\d+)\}",
                              lambda m: str(tuple(int(v) - o for v, o in zip(m.groups(), corner))), text)
        return None

    def heard() -> list:
        """What was heard of a warden since the last time this was asked, but for what it says by itself: which, how loud, and at which
        pitch if that is not drawn."""
        got = [(HEARD[sound], volume, pitch if pitch == 1.0 else "drawn") for sound, _, _, volume, pitch in a.heard
               if sound in HEARD and volume != BY_ITSELF]
        del a.heard[:]
        return got

    def shown(eid: int) -> list:
        got = [event for who, event in a.events if who == eid]
        del a.events[:]
        return got

    def anger(tag: str) -> list:
        """How angry it is, at each it is angry at: the most first."""
        return sorted((int(much) for much in re.findall(r"anger: (-?\d+)", p.of_tag(tag, "anger.suspects") or "")), reverse=True)

    def listener(tag: str) -> dict:
        """What its `listener` says, whatever the order of its entries."""
        text = p.of_tag(tag, "listener") or ""
        facts = {key: re.findall(key + r": ([^,{}\[\]]+)", text) for key in ("game_event", "distance", "tick", "event_delay")}
        return {**facts, "pos": re.findall(r"pos: \[([^\]]*)\]", text), "of B": of_b().replace(",", ", ").replace("[I;", "[I; ") in text}

    def id_of(eid: int) -> str:
        return "[I;%d,%d,%d,%d]" % struct.unpack(">4i", a.uuids[eid])

    def of_b() -> str:
        return id_of(b.entity_id)

    def angry_at_b(much: int) -> str:
        return f"anger:{{suspects:[{{uuid:{of_b()},anger:{much}}}]}}"

    def ticks(eid: int, tag: str, count: int, *keys: str, does: dict | None = None) -> dict:
        """Tick by tick from now on, and only where something is another than the tick before: how it stands, how angry it is, what it
        holds of `keys`; and each tick in which it was heard or shown to do something. `does`: what is done ahead of a tick."""
        facts, was = {}, None
        for tick in range(1, count + 1):
            if does and tick in does:
                does[tick]()
                lock.sync()
                absorb()
            step()
            if eid not in a.mobs:
                facts[f"tick {tick}"] = ("gone", heard())
                break
            now = (pose(eid), anger(tag), *(memory(eid, key) for key in keys))
            said, did = heard(), shown(eid)
            if now != was or said or did:
                facts[f"tick {tick}"] = (*now, said, did)
            was = now
        return facts

    def where(tag: str) -> tuple | None:
        """Where on the plot it is, and how fast it goes."""
        st = p.asked(tag)
        return st and (tuple(round(v - o, 6) for v, o in zip(st["pos"], corner)), tuple(round(v, 6) for v in st["vel"]))

    def until(what, count: int) -> int:
        """The tick, of at most so many, in which it is so; 0: in none."""
        for tick in range(1, count + 1):
            step()
            if what():
                return tick
        return 0

    def sets(cell: tuple) -> None:
        """B sets a stone on the ground of a cell."""
        b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*p.w((cell[0], cell[1] - 1, cell[2]))) + mc.varint(1) +
                 struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" + mc.varint(1))

    def shields() -> None:
        b.c.send("use_item", mc.varint(1) + mc.varint(4300) + struct.pack(">ff", -90.0, 0.0))
        for _ in range(8):      # (it keeps nothing off for its first five ticks: B's own, which go on)
            lock.sync()

    def roars(place: tuple, more: str = "", along: float = 0.0) -> tuple:
        """One that knows that it is very angry at B, in the tick it is first seen to roar."""
        eid, tag = warden(place, NOT_YET, more=angry_at_b(150) + more, along=along)
        if not until(lambda: pose(eid) == "Roaring", 45):
            raise AssertionError(f"a warden that is to roar never does: {dump(eid)}")
        return eid, tag

    lock.console("gamerule minecraft:natural_health_regeneration false")
    # ---- one is called up
    begin()
    x, y, z = p.w((7, 0, 8))
    lock.console(f"setblock {x} {y} {z} minecraft:sculk_shrieker[can_summon=true,shrieking=true]{{warning_level:4}}")
    lock.sync()
    absorb()
    forget()
    known = len(a.added)
    lock.console(f"setblock {x} {y} {z} minecraft:air destroy")
    lock.sync()
    absorb()
    came = p.new_of("kWarden", known)
    if len(came) != 1:
        raise AssertionError(f"{len(came)} wardens come")
    eid, at = came[0], a.mobs[came[0]][1]
    ONE = "@e[type=minecraft:warden,limit=1]"
    facts = {"said with": said_with.get(eid), "pose": pose(eid), "heard": heard(), "near": abs(at[0] - x - 0.5) <= 5 and abs(at[2] - z - 0.5) <= 5,
             "on the ground": at[1] - y, "in the middle of a block": at[0] % 1 == at[2] % 1 == 0.5}
    was = pose(eid)
    for tick in range(1, 141):
        step()
        said = heard()
        if said or pose(eid) != was:
            facts[f"tick {tick}"] = (pose(eid), sorted(dump(eid).get("activities", [])), memory(eid, "is_emerging"), said)
        was = pose(eid)
        if tick in (4, 139):
            lock.console(f"damage {ONE} 100 minecraft:player_attack")
            lock.sync()
            facts[f"its health after a blow in tick {tick}"] = p.query(ONE, "Health")
    facts["digs in in a while"] = memory(eid, "dig_cooldown")
    out.append(("a shrieker calls a warden up", facts))
    # ---- it goes: at once where nothing has said that it is to wait, a minute after it was last kept, or never
    begin()
    eid, tag = warden((8, 0, 8))
    known = len(a.added)
    facts = ticks(eid, tag, 110)
    lock.run(2)
    absorb()
    facts["leaves"] = p.items_of(known)
    out.append(("a warden digs itself in", facts))
    # (When it begins to is drawn where it had time to set off for somewhere first: its brain is told, not its pose.)
    SOON = '"minecraft:dig_cooldown":{value:{},ttl:5L}'
    for name, more in (("a warden that is left alone", ""), ("a warden that is to stay", "PersistenceRequired:1b"), ("a warden with a name", 'CustomName:"W"'),
                       ("a warden on a pig", None)):
        begin()
        if more is None:
            known = len(a.added)
            x, y, z = p.w((8, 0, 8))
            lock.console(f'summon minecraft:pig {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,Silent:1b,Passengers:[{{id:"minecraft:warden",Tags:["mp"],{holds(SOON, NO_SNIFF)}}}]}}')
            lock.sync()
            absorb()
            (eid,) = p.new_of("kWarden", known)
        else:
            eid, _ = warden((8, 0, 8), SOON, NO_SNIFF, more=more)
        thinks = []
        for _ in range(12):
            step()
            thinks.append((memory(eid, "dig_cooldown"), sorted(dump(eid).get("activities", []))))
        out.append((name, {"tick by tick": thinks}))
    # (One that rides and is about to dig gets off first: ForceUnmount. When it digs then is drawn.)
    begin()
    known = len(a.added)
    x, y, z = p.w((8, 0, 8))
    lock.console(f'summon minecraft:pig {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp"],NoAI:1b,Silent:1b,Passengers:[{{id:"minecraft:warden",Tags:["mp","rider"],{STANDS},{holds(NO_SNIFF)}}}]}}')
    lock.sync()
    absorb()
    (eid,) = p.new_of("kWarden", known)
    ways = []
    for _ in range(8):
        step()
        ways.append((sorted(dump(eid).get("activities", [])), where("rider")))
    out.append(("a warden on a pig that nothing keeps", {"tick by tick": ways, "digs": until(lambda: pose(eid) == "Digging", 400) > 0}))
    # (...and who sits on one as it digs is as low as it is.)
    begin()
    lock.console(f'summon minecraft:warden {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp"],{STANDS},{holds()},Passengers:[{{id:"minecraft:chicken",Tags:["mp","rider"],NoAI:1b,Silent:1b}}]}}')
    lock.sync()
    absorb()
    highs = []
    for _ in range(7):
        step()
        at = where("rider")
        highs.append(at and at[0][1])
    out.append(("who sits on a warden that digs", {"how high": highs}))
    # (...and one that was saved as it came up stands for two ticks, and comes up once more)
    begin()
    eid, tag = warden((8, 0, 8), '"minecraft:is_emerging":{value:{},ttl:50L}', NOT_YET, NO_SNIFF)
    out.append(("a warden whose tag says that it comes up", ticks(eid, tag, 140, "is_emerging")))
    begin()
    lock.console(f"fill {p.at((5, 0, 5))} {p.at((11, 5, 11))} minecraft:stone")
    lock.console(f"fill {p.at((6, 0, 6))} {p.at((10, 4, 10))} minecraft:water")
    lock.run(2)
    absorb()
    forget()
    eid, tag = made("warden", (8, 2, 8), holds())
    poses = set()
    gone = until(lambda: poses.add(pose(eid)) or eid not in a.mobs, 300) > 0
    out.append(("a warden digs in as it swims", {"gone": gone, "poses": sorted(poses), "heard": heard()}))
    # ---- what bursts beside one that digs throws it nowhere, and one that stands it does
    for name, waits in (("digs", ()), ("stands", (NOT_YET, NO_SNIFF))):
        begin()
        eid, tag = warden((8, 0, 8), *waits)
        lock.run(5)
        x, y, z = p.w((9, 0, 8))
        lock.console(f'summon minecraft:wind_charge {x + 0.3!r} {y + 0.6!r} {z + 0.5!r} {{Tags:["mp"],Motion:[0.0d,-0.5d,0.0d],acceleration_power:0.0d}}')
        lock.sync()
        ways = []
        for _ in range(4):
            step()
            ways.append(where(tag))
        out.append((f"a wind charge bursts beside a warden that {name}", {"pose": pose(eid), "its way": ways, "has": p.of_tag(tag, "Health")}))
        # (...nor does a boat shove it)
        begin()
        eid, tag = warden((8, 0, 8), *waits)
        lock.run(5)
        _, boat = made("oak_boat", (8, 0, 8), "OnGround:1b", along=0.9)
        ways = []
        for _ in range(5):
            step()
            ways.append((where(tag), where(boat)))
        out.append((f"a boat beside a warden that {name}", {"pose": pose(eid), "their ways": ways}))
    # ---- it hears: a stone, another too soon, and as many as it takes; and then it roars, and is after B
    KEYS = ("disturbance_location", "roar_target", "attack_target")
    begin((2, 0, 8), "survival")
    eid, tag = warden((12, 0, 8), NOT_YET, NO_SNIFF)
    out.append(("a warden hears B set stones", ticks(eid, tag, 200, *KEYS, does={
        2: lambda: sets((4, 0, 8)), 20: lambda: sets((4, 0, 9)), 55: lambda: sets((4, 0, 7)), 100: lambda: sets((4, 0, 10))})))
    out.append(("...and shows", {"a client's anger": a.data.get(eid, {}).get(mc.WARDEN_DATA["kClientAngerLevel"]), "an operator's": dump(eid).get("anger"),
                                 "activities": sorted(dump(eid).get("activities", [])),
                                 "keys": [line.partition(": ")[0] for line in dump(eid).get("memories", [])]}))
    # (...of one who has everything it hears nothing)
    begin((2, 0, 8))
    eid, tag = warden((12, 0, 8), NOT_YET, NO_SNIFF)
    out.append(("a warden, and B sets a stone in creative mode", ticks(eid, tag, 14, *KEYS, does={2: lambda: sets((4, 0, 8))})))
    # ---- what of B's lands beside it: it is a little angrier at B for the first, and for the second as at anybody, and goes to where B is
    begin((2, 0, 8), "survival")
    eid, tag = warden((12, 0, 8), NOT_YET, NO_SNIFF)

    def falls() -> None:
        x, y, z = p.w((12, 0, 11))
        lock.console(f'summon minecraft:arrow {x + 0.5!r} {y + 1} {z + 0.5!r} {{Tags:["mp"],Motion:[0.0d,-0.5d,0.0d],HasBeenShot:1b,Owner:{of_b()},LeftOwner:1b}}')
    out.append(("arrows of B's land beside a warden", ticks(eid, tag, 80, *KEYS, "recent_projectile", does={2: falls, 60: falls})))
    # ---- its tag says of a place far off that something was there: it clicks, and goes to look if that is inside the border
    for name, far in (("in the last block of the world", 29999983.5), ("in the first block beyond the border", 29999984.0),
                      ("in the first block of the world", -29999984.0), ("before the first block of the world", -29999984.5),
                      ("far off", 2.0e9), ("further than there are blocks", -2.2e9)):
        begin()
        told = f'listener:{{event:{{game_event:"minecraft:step",distance:1.0f,pos:[{far}d,64.0d,{far}d]}},selector:{{tick:-1L}},event_delay:1}}'
        eid, tag = warden((8, 0, 8), NOT_YET, NO_SNIFF, more=told)
        thinks = []
        for _ in range(4):      # (whether it strolls somewhere meanwhile is drawn)
            step()
            thinks.append((memory(eid, "disturbance_location") not in (None, "-"), "investigate" in dump(eid).get("activities", []), heard()))
        out.append((f"a warden hears of a place {name}", {"tick by tick": thinks}))
    # ---- what is on its way to it is in its tag
    begin((2, 0, 8), "survival")
    eid, tag = warden((12, 0, 8), NOT_YET, NO_SNIFF)
    lock.run(2)
    sets((4, 0, 8))
    lock.sync()
    lock.run(3)
    facts = {"on its way": listener(tag), "anger": anger(tag)}
    lock.run(10)
    out.append(("a warden's tag, with a stone on its way to it", {**facts, "after": listener(tag), "and then": anger(tag)}))
    # ---- it runs into somebody
    for name, kind in (("a cow", "cow"), ("an armor stand", "armor_stand"), ("a warden", "warden")):
        begin()
        made(kind, (8, 0, 8), "NoAI:1b,Silent:1b" if kind != "armor_stand" else "Silent:1b")
        eid, tag = warden((8, 0, 8), NOT_YET, NO_SNIFF)
        out.append((f"a warden runs into {name}", ticks(eid, tag, 24, "touch_cooldown", "disturbance_location")))
    # ---- it sniffs for who is about (when is drawn; every twentieth tick takes a point off what it is angry, that tick's too)
    for name, at in (("three blocks off", (9, 0, 8)), ("nine blocks off", (3, 0, 8)), ("three blocks off, who has everything", (9, 0, 8))):
        begin(at, "creative" if "everything" in name else "survival")
        eid, tag = warden((12, 0, 8), NOT_YET)
        waits = until(lambda: pose(eid) == "Sniffing", 45)
        facts = {"sniffs": waits > 0}
        most, places, said = 0, [], []
        for tick in range(1, 90 if waits else 1):
            step()
            most = max([most, *(much + ((waits + tick) % 20 == 0) for much in anger(tag))])
            said += [(tick, *what) for what in heard()]
            if memory(eid, "disturbance_location") not in places:
                places.append(memory(eid, "disturbance_location"))
            if pose(eid) != "Sniffing" and "until tick" not in facts:
                facts["until tick"] = tick
        out.append((f"a warden, and B {name}", {**facts, "is angry": most, "goes to look": places, "heard": said, "knows of": memory(eid, "nearest_attackable")}))
    # ---- it is hurt: by hand, by something of B's from afar and from near; and B is somebody it lets be all at once
    for name, at, by in (("B hits a warden", (3, 0, 8), "minecraft:player_attack by {b}"), ("something of B's hits a warden", (3, 0, 8), "minecraft:arrow by {stand} from {b}"),
                         ("something of B's hits a warden, near B", (9, 0, 8), "minecraft:arrow by {stand} from {b}"),
                         ("nobody hits a warden", (3, 0, 8), "minecraft:player_attack")):
        begin(at, "survival")
        _, stand = made("armor_stand", (12, 0, 12), "Silent:1b")
        eid, tag = warden((12, 0, 8), NOT_YET, NO_SNIFF)
        lock.run(1)
        absorb()
        forget()
        lock.console(f"damage @e[tag={tag},limit=1] 5 " + by.format(b=p.name_b, stand=f"@e[tag={stand},limit=1]"))
        lock.sync()
        facts = {"at once": anger(tag), "has": p.of_tag(tag, "Health"), **ticks(eid, tag, 3, *KEYS)}
        lock.console(f"gamemode creative {p.name_b}")
        lock.sync()
        facts["B has everything"] = ticks(eid, tag, 3, *KEYS)
        out.append((name, facts))
    # ---- whom it is after is gone, and not dead: it roars at them once more, where they were, and has not forgotten them. (Whom an
    # operator is told that it roars at is not asked: here nobody has a name who is gone.)
    begin()
    cow, its = made("cow", (9, 0, 8), "NoAI:1b,Silent:1b")
    eid, tag = warden((5, 0, 8), NOT_YET, NO_SNIFF, more=f"anger:{{suspects:[{{uuid:{id_of(cow)},anger:150}}]}}")
    if not until(lambda: pose(eid) == "Roaring", 45) or not until(lambda: "fight" in dump(eid).get("activities", []), 95):
        raise AssertionError(f"a warden that is to be after a cow never is: {dump(eid)}")
    lock.run(3)
    absorb()
    forget()
    lock.console(f"execute in minecraft:the_nether run tp @e[tag={its},limit=1] 8 90 8")
    lock.sync()
    facts, was = {}, None
    for tick in range(1, 100):
        step()
        now = (pose(eid), anger(tag), sorted(dump(eid).get("activities", [])), a.data.get(eid, {}).get(mc.WARDEN_DATA["kClientAngerLevel"]))
        said = heard()
        if now != was or said:
            facts[f"tick {tick}"] = (*now, said)
        was = now
    out.append(("whom a warden is after goes to the nether", {**facts, "the cow is gone": cow not in a.mobs}))
    # ---- it roars, and is after B; who is behind a wall is no safer for it
    begin((2, 0, 8), "survival", shield=True, chest="kDiamondChestplate")
    lock.console(f"fill {p.at((7, 0, 3))} {p.at((7, 4, 13))} minecraft:stone")
    shields()
    eid, tag = roars((12, 0, 8))
    absorb()
    del a.heard[:], a.events[:]
    out.append(("a warden roars at B", ticks(eid, tag, 90, "roar_target", "attack_target", "roar_sound_delay", "roar_sound_cooldown")))
    had = b.health
    del a.sounds[:], a.thrown[:], b.thrown[:], rings[:]
    # (Of its anger, which a second takes a point off, nothing: when that is so is drawn. From its attack_target on, two hundred.)
    facts, was = {}, None
    for tick in range(1, 245):
        step()
        now = (b.health, len(rings), [memory(eid, "sonic_boom_" + key) for key in ("cooldown", "sound_delay", "sound_cooldown")], memory(eid, "attack_cooling_down"))
        said, did = heard(), shown(eid)
        if now != was or said or did:
            facts[f"tick {tick}"] = (*now, said, did)
        was = now
    out.append(("a warden shrieks at B behind a wall", {
        **facts, "B had": had, "rings": list(rings), "B's shield is heard": mc.SOUND["kItemShieldBlock"] in a.sounds,
        "B is told": next((tuple(round(v, 3) + 0.0 for v in how) for who, how in b.thrown if who == b.entity_id), None),
        "A is told": next((tuple(round(v, 3) + 0.0 for v in how) for who, how in a.thrown if who == b.entity_id), None)}))
    # ---- it strikes, and a shield is down for it
    begin((8, 0, 8), "survival", shield=True)
    shields()
    eid, tag = roars((8, 0, 8), along=1.3)
    until(lambda: pose(eid) == "Standing", 90)
    had = b.health
    del a.sounds[:], a.heard[:], a.events[:]
    facts, was = {}, None
    for tick in range(1, 26):
        step()
        said, did = heard(), shown(eid)
        if b.health != was or said or did:
            facts[f"tick {tick}"] = (b.health, said, did, memory(eid, "attack_cooling_down"))
        was = b.health
    out.append(("a warden strikes B behind a shield", {**facts, "B had": had, "B's shield takes one": a.sounds.count(mc.SOUND["kItemShieldBlock"]),
                                                       "and is down": mc.SOUND["kItemShieldBreak"] in a.sounds}))
    # ---- over a hill: a step up is as long to it as one on the level
    begin((12, 0, 8), "survival")
    for cell, high in ((6, 1), (7, 2), (8, 3), (9, 2), (10, 1)):
        lock.console(f"fill {p.at((cell, 0, 8))} {p.at((cell, high - 1, 8))} minecraft:stone")
    eid, tag = roars((4, 0, 8))
    until(lambda: memory(eid, "attack_target") == "B", 95)
    way = lambda: a.values.get((eid, PATHS))
    found = until(lambda: way() and tuple(way()["target"]) == p.w((12, 0, 8)), 5) > 0
    out.append(("a warden's way over a hill", {"found": found, "reached": found and way()["reached"],
                                               "its way": found and [tuple(v - o for v, o in zip(node["pos"], corner)) for node in way()["nodes"]]}))
    # ---- the dark about it: once in a hundred and twenty ticks, and which of them is its id's
    for name, at, mode in (("B near it", (2, 0, 8), "survival"), ("B near it, who has everything", (2, 0, 8), "creative")):
        begin(at, mode)
        eid, tag = warden((12, 0, 8), NOT_YET, NO_SNIFF)
        lock.run(240)
        absorb()
        out.append((f"it is dark about a warden, {name}", {"effects": [(effect == mc.EFFECT["kDarkness"], amplifier, duration)
                                                                      for who, effect, amplifier, duration in b.effects if who == b.entity_id]}))
    # ---- out of its egg; and what it leaves
    begin((6, 0, 8))
    b.give(36, "kWardenSpawnEgg")
    lock.sync()
    known = len(a.added)
    sets((8, 0, 8))
    lock.sync()
    absorb()
    came = p.new_of("kWarden", known)
    facts = {"how many": len(came), "said with": [said_with.get(one) for one in came], "heard": heard()}
    lock.run(3)
    absorb()
    facts.update({"pose": [pose(one) for one in came], "waits": [memory(one, "dig_cooldown") for one in came], "activities": [sorted(dump(one).get("activities", [])) for one in came]})
    known = len(a.added)
    lock.console("kill @e[type=minecraft:warden]")
    lock.run(22)
    absorb()
    facts["leaves"] = p.items_of(known)
    out.append(("a warden out of its egg", facts))
    for slot in (36, 45, 6):
        b.give(slot, None)
    lock.console(f"effect clear {p.name_b}")
    lock.console("gamerule minecraft:natural_health_regeneration true")
    lock.console(f"gamemode creative {p.name_b}")
    p.away()
    lock.sync()
    return {"warden": out}
