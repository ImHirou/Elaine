# SPDX-License-Identifier: GPL-3.0-or-later
"""A spear in a mob's hand (src/server/mobs/goals_weapons.cpp, item_use.cpp): how a zombie, a husk and a zombified piglin come at B with
one, tick by tick up to the first hit, what each of the seven takes, whom one gets off what they sit on, from how far who only hits
with one reaches - and what one that B holds out does to who runs into it, a dragon too."""
import struct
import uuid

import mcproto as mc

PARTS = {"spear"}

USES = mc.DATA["kLivingEntityFlags"]
HEALTH = mc.DATA["kHealth"]
RELEASE_USE_ITEM = 6                            # ServerboundPlayerActionPacket.Action
FROM, TO = (2, 0, 8), (11, 0, 8)                # nine blocks: within the ten it holds its spear out from


def speed(base: float, *more: str) -> str:
    return ",attributes:[" + ",".join((f'{{id:"minecraft:movement_speed",base:{base}d}}', *more)) + "]"


def holding(item: str) -> str:
    return f',equipment:{{mainhand:{{id:"minecraft:{item}"}}}}'


def record(p) -> dict:
    lock, a, b, w, asked = p.lock, p.a, p.b, p.w, p.asked
    HURT = ",OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % struct.unpack(
        ">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))
    out = []
    ox, oy, oz = w((0, 0, 0))

    def begin(stands: tuple = TO, yaw: float = 90.0, mode: str = "survival", holds: str | None = None) -> None:
        """A plot with nothing on it, by night, and B on it, whole, turned west to who comes."""
        p.away()
        p.clear_plot()
        lock.console("time set 18000")
        lock.console("difficulty normal")
        lock.console("gamerule minecraft:natural_health_regeneration false")
        lock.console(f"gamemode creative {p.name_b}")
        bx, by, bz = w(stands)
        lock.console(f"tp {p.name_b} {bx + 0.5!r} {by} {bz + 0.5!r} {yaw!r} 0")
        lock.sync()
        b.give(36, holds)
        b.select(0)
        lock.sync()
        lock.console(f"gamemode {mode} {p.name_b}")
        lock.console(f"effect clear {p.name_b}")
        lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
        lock.sync()
        lock.run(24)            # (a MeleeAttackGoal looks for the first time in the game's twentieth tick; and what died is gone)
        a.absorb()
        b.absorb()

    def put(kind: str, more: str, place: tuple = FROM, dx: float = 0.5) -> tuple:
        x, y, z = w(place)
        return p.summon_even(kind, x + dx, float(y), z + 0.5, more)

    def uses(eid: int) -> int:
        return a.data.get(eid, {}).get(USES, 0)

    def seen(tag: str) -> tuple | None:
        st = asked(tag)
        return st and ([v - o for v, o in zip(st["pos"], (ox, oy, oz))], st["vel"], st["rot"])

    def until(what, ticks: int) -> int | None:
        for tick in range(1, ticks + 1):
            lock.run(1)
            a.absorb()
            b.absorb()
            if what():
                return tick
            if b.health <= 11.0:        # (it is hit as often as it takes, and is to live through all of it)
                lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
        return None

    def hit(ticks: int) -> int | None:
        """The tick in which B has less than it had the one before."""
        had = [b.health]

        def less() -> bool:
            before, had[0] = had[0], b.health
            return b.health < before
        return until(less, ticks)

    # ---- the way to the first hit: nothing of it is drawn
    for kind in ("zombie", "husk", "zombified_piglin"):
        begin()
        eid, tag = put(kind, holding("iron_spear") + HURT)
        facts, had = {}, b.health
        for tick in range(1, 81):
            lock.run(1)
            a.absorb()
            b.absorb()
            facts[f"tick {tick}"] = (seen(tag), uses(eid), sorted({"SpearUseGoal", "ZombieAttackGoal"} & set(p.running(eid))))
            if b.health < had:
                facts["it hits in tick"], facts["B has"] = tick, b.health
                facts["is told of"] = (eid, 2) in a.events
                break
        out.append((f"a {kind} comes with an iron spear", facts))
        # ...and then where it goes is: that it goes, comes again, and has its spear down at last is not
        x, y, z = w(TO)

        def off() -> float:
            st = asked(tag)
            return st and ((st["pos"][0] - x - 0.5) ** 2 + (st["pos"][2] - z - 0.5) ** 2) ** 0.5
        facts = {"goes off": until(lambda: off() > 4.0, 80) is not None}
        facts["comes again"] = hit(200) is not None
        facts["is through with it"] = until(lambda: not uses(eid), 260) is not None
        facts["is off by then"] = until(lambda: off() > 5.0, 100) is not None
        out.append((f"a {kind} that has hit once", facts))

    # ---- the seven of them
    facts = {}
    for spear in ("wooden_spear", "stone_spear", "copper_spear", "iron_spear", "golden_spear", "diamond_spear", "netherite_spear"):
        begin()
        put("zombie", holding(spear) + HURT)
        facts[spear] = (hit(80), b.health)
    out.append(("the first hit of each spear", facts))

    # ---- from further than ten blocks, after nobody, and in the other hand
    begin((14, 0, 8))
    eid, tag = put("zombie", holding("iron_spear") + HURT)
    out.append(("one from twelve blocks", {"holds it out in tick": until(lambda: uses(eid), 80), "is then at": seen(tag)}))
    begin(mode="creative")
    eid, tag = put("zombie", holding("iron_spear") + speed(0.0))
    out.append(("one that is after nobody", {"holds it out": until(lambda: uses(eid), 60)}))
    begin()
    eid, tag = put("zombie", ',equipment:{offhand:{id:"minecraft:iron_spear"}}' + HURT)
    out.append(("one in the other hand", {"hits in tick": hit(100), "B has": b.health, "uses": uses(eid)}))

    # ---- a cow on a pig, and how fast it takes to get it off
    TOUGH = ',NoAI:1b,Health:200f,attributes:[{id:"minecraft:max_health",base:200d}]'
    for base in (0.2, 0.3):
        begin((0, 0, 0), mode="creative")
        known = len(a.added)
        _, pigs = put("pig", f',NoAI:1b,OnGround:1b,Passengers:[{{id:"minecraft:cow",Tags:["mp"]{TOUGH}}}]', (8, 0, 8))
        # (The last of them: a pig of an odd id was put away with its own.)
        its = a.uuids[[eid for eid in a.added[known:] if a.mobs.get(eid, (None,))[0] == mc.ENTITY_TYPE["kCow"]][-1]]
        cow = str(uuid.UUID(bytes=its))
        after = ",OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % struct.unpack(">iiii", its)
        put("zombie", holding("iron_spear") + speed(base) + after)
        tick = until(lambda: p.query(cow, "Health") != "200.0f", 100)
        out.append((f"a cow on a pig, and a zombie of {base}", {"hit in tick": tick, "has": p.query(cow, "Health"),
                                                             "the pig carries": p.query(f"@e[tag={pigs},limit=1]", "Passengers[0].id")}))

    # ---- who hits with one as with a sword
    facts = {}
    for weapon in ("stone_sword", "iron_spear"):
        for off in (1.2, 1.6, 1.7, 2.4, 2.8, 3.0):
            begin()
            put("wither_skeleton", holding(weapon) + speed(0.0) + HURT, TO, 0.5 - off)
            facts[f"{weapon}, {off} off"] = hit(60) is not None
    out.append(("how far a wither skeleton reaches", facts))

    # ---- B holds one out, and stands
    for base in (0.3, 0.35, 0.4):
        begin(holds="kIronSpear")
        _, tag = put("zombie", speed(base, '{id:"minecraft:armor",base:0d}') + HURT)
        b.c.send("use_item", mc.varint(0) + mc.varint(1) + struct.pack(">ff", 90.0, 0.0))
        lock.sync()
        lock.run(22 if base == 0.4 else 30)       # (all at once: B's own ticks go on between two calls, and so does the spear's time)
        a.absorb()
        out.append((f"a zombie of {base} runs into B's spear", {"has": p.of_tag(tag, "Health")}))
        b.action(RELEASE_USE_ITEM)
        lock.sync()
    # ...in the air, and a dragon is flung at it: what it takes goes by the way it came in its last tick
    begin(holds="kIronSpear")
    bx, by, bz = w((0, 12, 8))
    lock.console(f"setblock {bx} {by - 1} {bz} minecraft:stone")
    lock.console(f"tp {p.name_b} {bx + 0.5!r} {by} {bz + 0.5!r} -90 0")
    lock.sync()
    b.c.send("use_item", mc.varint(0) + mc.varint(1) + struct.pack(">ff", -90.0, 0.0))
    for _ in range(16):         # (it is ready in twelve of B's ticks, which go on while the game stands)
        lock.sync()
    dragon = "00000000-0000-000d-0000-00000000000e"
    lock.console(f"summon minecraft:ender_dragon {bx + 15.0!r} {by - 1.5!r} {bz + 0.5!r} {{UUID:[I;0,13,0,14],Motion:[-1.2d,0.0d,0.0d]}}")
    lock.sync()
    facts = {}
    for tick in range(1, 13):
        lock.run(1)
        facts[f"tick {tick}"] = (float(p.query(dragon, "Pos[0]").rstrip("d")) - bx, p.query(dragon, "Health"))
        if facts[f"tick {tick}"][1] != "200.0f":
            break
    out.append(("a dragon flies into B's spear", facts))
    lock.console(f"kill {dragon}")
    b.action(RELEASE_USE_ITEM)
    begin((0, 0, 0), mode="creative")
    p.away()
    lock.console("difficulty peaceful")
    return {"spear": out}
