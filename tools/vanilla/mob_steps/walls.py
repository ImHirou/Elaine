# SPDX-License-Identifier: GPL-3.0-or-later
"""What stands on who is a wall (Entity.canBeCollidedWith), and what becomes of it as the wall goes: a pig, an armor stand, a boat, a cart and an item, on a
shulker that is killed or is elsewhere, on a boat that breaks, is elsewhere or is rowed away, and on a happy ghast that holds still no more, that is set a
little lower or higher then, and that dies; and of a cart that a shulker holds up on a slope. How high each is, tick by tick. Nothing of it is drawn."""
import struct

import mcproto as mc

PARTS = {"walls"}

# What stands there. (An item moves in one tick of four while it lies, and in which goes by its id: `falls`.)
STAND = (("pig", ',attributes:[{id:"minecraft:movement_speed",base:0d}]'), ("armor_stand", ""), ("oak_boat", ""), ("minecart", ""),
         ("item", ',Item:{id:"minecraft:stick",count:1},PickupDelay:32767s'))
SHUT = ",NoAI:1b,AttachFace:0b"
STAYS_STILL = mc._constants("entities.hpp", "happy_ghast")["kStaysStill"]


def record(p) -> dict:
    a, b, lock, w = p.a, p.b, p.lock, p.w
    X, Y, Z = w((0, 0, 0))

    def step(ticks: int = 1) -> None:
        for _ in range(ticks):
            lock.run(1)
            a.absorb()
            b.absorb()

    def put(kind: str, x: float, y: float, z: float, more: str = "") -> str:
        """One of a kind at a place of the plot: its tag."""
        p.summoned[0] += 1
        tag = f"mw{p.summoned[0]}"
        lock.console(f'summon minecraft:{kind} {X + x!r} {Y + y!r} {Z + z!r} {{Tags:["mp","{tag}"]{more}}}')
        lock.sync()
        return tag

    def place(tag: str) -> list | None:
        """Where it is, from the corner of the plot on."""
        at = p.of_tag(tag, "Pos")
        return at and [round(float(v.strip().rstrip("d")) - o, 6) for v, o in zip(at.strip("[]").split(","), (X, Y, Z))]

    def begin() -> None:
        p.away()
        p.clear_plot()
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        lock.sync()
        step(2)

    def falls(stand: dict, stood: dict, ticks: int) -> dict:
        """How high each of them is in the ticks to come. Of an item the first six heights that are not where it `stood`, wherever they begin - and that may
        be in the tick that is just over, in which its wall went."""
        lies = [place(stand["item"])[1]] if "item" in stand else []
        high: dict = {name: [] for name in stand}
        for _ in range(ticks):
            step()
            for name, tag in stand.items():
                high[name].append(place(tag)[1])
        if lies:
            high["item"] = [h for h in lies + high["item"] if h != stood["item"][1]][:6]
        return high

    def on_five(kind: str, more: str, goes) -> dict:
        """The five of them on five of a kind, for a second and a half, and then as `goes` has seen to those."""
        begin()
        walls = [put(kind, 1.5 + 3 * i, 0.0, 4.5, more) for i in range(len(STAND))]
        stand = {name: put(name, 1.5 + 3 * i, 2.25, 4.5, tag) for i, (name, tag) in enumerate(STAND)}
        step(30)
        stood = {name: place(tag) for name, tag in stand.items()}
        goes(walls)
        return {"stood": stood, "then": falls(stand, stood, 12)}

    def killed(walls: list) -> None:
        for tag in walls:
            lock.console(f"kill @e[tag={tag}]")
        lock.sync()

    def elsewhere(walls: list) -> None:
        for i, tag in enumerate(walls):
            lock.console(f"tp @e[tag={tag}] {X + 1.5 + 3 * i!r} {Y!r} {Z + 12.5!r}")
        lock.sync()

    def rowed_away(walls: list) -> None:
        for i, tag in enumerate(walls):
            lock.console(f"ride {p.name_b} mount @e[tag={tag},limit=1]")
            lock.sync()
            b.c.send("move_vehicle", struct.pack(">dddffB", X + 1.5 + 3 * i, float(Y), Z + 8.5, 0.0, 0.0, False))
            lock.sync()
            lock.console(f"ride {p.name_b} dismount")
            lock.sync()

    out = []
    for name, kind, more, goes in (("a shulker that is killed", "shulker", SHUT, killed), ("a shulker that is elsewhere", "shulker", SHUT, elsewhere),
                                   ("a boat that breaks", "oak_boat", "", killed), ("a boat that is elsewhere", "oak_boat", "", elsewhere),
                                   ("a boat that is rowed away", "oak_boat", "", rowed_away)):
        out.append((f"on {name}", on_five(kind, more, goes)))

    # ---- a cart on a slope, and a shulker in its way, a block up: that is how high a cart goes there before it is put on the rail.
    begin()
    for cell, what in (((3, 0, 8), "stone"), ((3, 1, 8), "rail[shape=east_west]"), ((2, 0, 8), "rail[shape=ascending_east]")):
        lock.console(f"setblock {p.at(cell)} minecraft:{what}")
    wall, cart = put("shulker", 1.5, 1.0, 8.5, SHUT), put("minecart", 2.5, 0.5, 8.5)
    step(30)
    leans = place(cart)
    killed([wall])
    way = []
    for _ in range(16):
        step()
        way.append(place(cart))
    out.append(("a cart that leans on a shulker, on a slope", {"stood": leans, "then": way}))

    # ---- a happy ghast that holds still for twenty ticks behind its first sixty: the pig over its very middle, from where it pushes nothing.
    for name, by in (("lower", -0.3), ("higher", 0.3)):
        begin()
        known = len(a.added)
        ghast = put("happy_ghast", 8.5, 3.0, 8.5, ',attributes:[{id:"minecraft:flying_speed",base:0d}],still_timeout:20,Rotation:[0f,0f]')
        a.absorb()
        (eid,) = p.new_of("kHappyGhast", known)
        stand = {name: put(name, 8.5 + dx, 7.5, 8.5 + dz, tag)
                 for (name, tag), (dx, dz) in zip(STAND, ((0.0, 0.0), (-1.6, 1.6), (-1.6, -1.6), (1.6, -1.6), (1.6, 1.6)))}
        step(60)
        still = lambda: a.data.get(eid, {}).get(STAYS_STILL, False)          # noqa: E731
        facts = {"holds still": still(), "stood": {name: place(tag) for name, tag in stand.items()}}
        in_ = None
        for tick in range(1, 41):
            step()
            if not still():
                in_ = tick
                break
        out.append((f"on a happy ghast (that will be {name})", facts | {"no more in": in_, "then": falls(stand, facts["stood"], 12), "it is": place(ghast)}))
        lock.console(f"tp @e[tag={ghast}] {X + 8.5!r} {Y + 3.0 + by!r} {Z + 8.5!r}")
        lock.sync()
        two = {name: stand[name] for name in ("oak_boat", "minecart")}
        out.append((f"on a happy ghast that is set {name}", {"then": falls(two, {}, 6)}))
        lock.console(f"kill @e[tag={ghast}]")
        lock.sync()
        out.append((f"on a happy ghast that was set {name} and is killed", {"then": falls(two, {}, 6)}))
    p.away()
    return {"walls": out}
