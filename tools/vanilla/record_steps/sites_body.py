# SPDX-License-Identifier: GPL-3.0-or-later
"""What a player's body, a fight and a death say to its statistics and advancements: a hit by hand and by a command, what resists, absorbs
and keeps it off; whom a death is credited to; a totem, effects; who gets on something, falls, sees lightning, shoots, picks up."""
import struct

import mcproto as mc

PARTS = {"hits", "deaths", "changes", "ways"}

# What counts ticks: how many loops there were is nobody's to say.
TICKS = {f"custom/minecraft:{name}" for name in ("play_time", "total_world_time", "time_since_death", "time_since_rest", "sneak_time")}
SOLID = 'attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:max_health",base:200d}],Health:200f'
POTIONS = ("fire_resistance", "infested", "invisibility", "jump_boost", "night_vision", "oozing", "poison", "regeneration", "resistance",
           "slow_falling", "slowness", "speed", "strength", "water_breathing", "weakness", "weaving", "wind_charged")


def done(c) -> set:
    return {name for name in c.advancements if c.advancement_done(name)}


def ints(hexes: str) -> str:
    return "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(hexes))


class Watch:
    """What is new of a client's statistics and advancements since it was asked last."""

    def __init__(self, p, *clients):
        self.p, self.clients = p, clients
        for c in clients:
            c.ask_stats()
        self.had = [(dict(c.stats), done(c)) for c in clients]

    def news(self) -> dict:
        self.p.sync()
        out = {}
        for i, c in enumerate(self.clients):
            stats, was = self.had[i]
            told = c.ask_stats()
            out[self.p.names[c.name]] = {
                "statistics": {k: v - stats.get(k, 0) for k, v in told.items() if k not in TICKS},     # (one that was given nought is there)
                "advancements": done(c) - was}
            self.had[i] = (dict(c.stats), done(c))
        return out


def of_type(c, kind: str) -> list:
    return [e for e in c.entities.values() if e.type == mc.ENTITY_TYPE[kind]]


def strike(p, c, kind: str) -> None:
    """Its arm has rested, and it hits the one of the kind there is."""
    p.run(30)
    (one,) = of_type(c, kind)
    c.send("attack", mc.varint(one.id))
    c.send("punch")
    p.run(2)


def clear(p) -> None:
    p.console("kill @e[type=!player]")
    p.run(22)


def hits(p) -> list:
    a, b = p.a, p.b
    out: list = []
    p.console(f"item replace entity {a.name} weapon.mainhand with minecraft:iron_sword")
    p.console(f"summon pig {p.w(0, 0, 0)} {{{SOLID}}}")
    p.console(f"tp {b.name} {p.w(0, 0, 6)} 180 0")
    p.run(2)
    w = Watch(p, a, b)
    strike(p, a, "kPig")
    out.append(("a pig, by a sword", w.news()))
    for effect in ("resistance", "absorption"):
        p.console(f"effect give @e[type=pig] minecraft:{effect} 1000 0")
        strike(p, a, "kPig")
        out.append((f"...with {effect}", w.news()))
        p.console("effect clear @e[type=pig]")
    p.console(f"damage @e[type=pig,limit=1] 5 minecraft:player_attack by {a.name}")
    out.append(("...by a command, by somebody", w.news()))
    clear(p)
    p.console(f"summon armor_stand {p.w(0, 0, 0)}")
    strike(p, a, "kArmorStand")
    out.append(("an armor stand, by a creative player", w.news()))
    clear(p)

    # ---- a player, who is a survivor for it
    def hurt(name: str, *lines: str) -> None:
        for line in lines:
            p.console(line)
        p.run(24)
        out.append((name, w.news()))
    p.console("difficulty normal")
    p.console(f"gamemode survival {b.name}")
    p.run(2)
    w.news()
    p.console(f"effect give {b.name} minecraft:resistance 1000 0")
    p.console(f"effect give {b.name} minecraft:absorption 1000 0")
    hurt("a player with both", f"damage {b.name} 10 minecraft:mob_attack by {a.name}")
    p.console(f"effect clear {b.name}")
    hurt("two, one and five at once", *(f"damage {b.name} {n} minecraft:generic" for n in (2, 1, 5)))
    p.console(f"item replace entity {b.name} weapon.mainhand with minecraft:shield")
    b.send("use_item", mc.varint(0) + mc.varint(1) + struct.pack(">ff", 180.0, 0.0))
    p.run(10)
    hurt("an arrow on a shield", f"damage {b.name} 4 minecraft:arrow by {a.name}")
    hurt("...and from nowhere", f"damage {b.name} 1 minecraft:arrow")
    p.console(f"clear {b.name}")
    p.console(f"clear {a.name}")
    p.console(f"gamemode creative {b.name}")
    return out


def deaths(p) -> list:
    a, b = p.a, p.b
    out: list = []
    p.console("difficulty normal")
    p.console(f"gamemode survival {b.name}")
    p.console(f"tp {b.name} {p.w(0, 0, 8)}")
    p.run(2)
    w = Watch(p, a, b)

    def dies(name: str, *lines: str) -> None:
        for line in lines:
            p.console(line)
        p.run(3)
        out.append((name, w.news() | {"lived for": b.stats.get("custom/minecraft:time_since_death")}))
        b.send("client_command", mc.varint(0))
        p.run(4)
        b.send("player_loaded")
        p.console(f"tp {b.name} {p.w(0, 0, 8)}")
        p.run(24)
        w.news()

    p.console(f"summon pig {p.w(0, 0, 0)} {{{SOLID}}}")
    strike(p, a, "kPig")
    p.console("damage @e[type=pig,limit=1] 1000 minecraft:out_of_world")
    out.append(("a pig that was hit, and then died of something else", w.news()))
    clear(p)
    p.console(f"summon pig {p.w(0, 0, 0)} {{{SOLID}}}")
    p.console(f"damage @e[type=pig,limit=1] 1000 minecraft:player_attack by {a.name}")
    out.append(("a pig by a blow", w.news()))
    clear(p)
    p.console(f"summon husk {p.w(0, 0, 5)} {{NoAI:1b}}")
    p.run(1)
    dies("a player, by a husk", f"damage {b.name} 100 minecraft:mob_attack by @e[type=husk,limit=1]")
    clear(p)
    dies("a player, by a player", f"damage {b.name} 100 minecraft:player_attack by {a.name}")
    dies("...by a player's hit, and then something else", f"damage {b.name} 1 minecraft:player_attack by {a.name}",
         f"damage {b.name} 100 minecraft:generic")
    dies("a player, by nothing", f"damage {b.name} 100 minecraft:generic")
    dies("a player, by /kill", f"kill {b.name}")
    p.console(f"gamemode creative {b.name}")
    return out


def changes(p) -> list:
    b = p.b
    out: list = []
    p.console(f"gamemode survival {b.name}")
    p.run(2)
    w = Watch(p, b)
    p.console(f"item replace entity {b.name} weapon.mainhand with minecraft:totem_of_undying")
    p.console(f"damage {b.name} 1000 minecraft:generic")
    out.append(("a totem", w.news()))
    p.console(f"gamemode creative {b.name}")
    p.console(f"effect clear {b.name}")
    for name in POTIONS[:-1]:
        p.console(f"effect give {b.name} minecraft:{name} 1000")
    out.append(("sixteen effects", w.news()))
    p.console(f"effect give {b.name} minecraft:{POTIONS[-1]} 1000")
    out.append(("...and one more", w.news()))
    p.console(f"effect clear {b.name}")
    return out


def ways(p) -> list:
    a = p.a
    out: list = []
    w = Watch(p, a)
    x, y, z = p.at(0, 0, 0)

    def step(name: str, *lines: str, ticks: int = 3) -> None:
        for line in lines:
            p.console(line)
        p.run(ticks)
        out.append((name, w.news()))

    # ---- who gets on
    step("a boat", f"summon oak_boat {p.w(0, 0, 0)}", f"ride {a.name} mount @e[type=oak_boat,limit=1]")
    step("...and a goat gets in", f"summon goat {p.w(0, 0, 4)} {{NoAI:1b}}", "ride @e[type=goat,limit=1] mount @e[type=oak_boat,limit=1]")
    p.console(f"ride {a.name} dismount")
    clear(p)
    p.console(f"tp {a.name} {p.w(-2, 0, 0)}")
    p.run(2)
    w.news()

    # ---- whose item (a client that stands on it)
    step("an item of nobody's", f'summon item {p.w(-2, 0, 0)} {{Item:{{id:"minecraft:cookie",count:1}},PickupDelay:0s}}')
    p.console(f"summon allay {p.w(3, 0, 0)} {{NoAI:1b}}")
    p.run(1)
    (allay,) = of_type(a, "kAllay")
    step("an item an allay threw",
         f'summon item {p.w(-2, 0, 0)} {{Item:{{id:"minecraft:cookie",count:1}},PickupDelay:0s,Thrower:{ints(allay.uuid)}}}')
    clear(p)

    # ---- an arrow of its own, through two phantoms (by night: they burn)
    p.console("time set 18000")
    shot = f'{{Motion:[1.5d,0.0d,0.0d],NoGravity:1b,Owner:{ints(mc.offline_uuid(a.name))},weapon:{{id:"minecraft:crossbow",count:1}}'
    for name, more in (("one arrow, one of two phantoms", ""), ("one that pierces, both", ",PierceLevel:3b")):
        for dx in (3, 7):
            p.console(f"summon phantom {x + dx} {y + 1} {z + 5} {{NoAI:1b,Health:1f}}")
        step(name, f"summon arrow {x} {y + 1.2} {z + 5} {shot}{more}}}", ticks=9)
        clear(p)

    # ---- lightning that lights nothing, and a villager beside it
    p.console("gamerule minecraft:fire_spread_radius_around_player 0")
    step("a bolt", f"summon lightning_bolt {p.w(12, 0, 8)}", ticks=60)
    p.console(f"summon villager {p.w(4, 0, 8)} {{NoAI:1b}}")
    step("a bolt, and a villager beside it", f"summon lightning_bolt {p.w(12, 0, 8)}", ticks=60)
    p.console("gamerule minecraft:fire_spread_radius_around_player 128")
    clear(p)

    # ---- up on nothing, and down (a client says where it is: a game that stands asks nobody how fast)
    def goes(dy: float, ground: int = 0) -> None:
        a.pos = [x - 1.5, y + dy, z + 0.5]
        a.send("move_player_pos", struct.pack(">dddB", *a.pos, ground))
        p.run(2)
    p.console(f"effect give {a.name} minecraft:levitation 1000 0")
    # (Of the statistics, which count each way as well: scenarios. Here only what is done.)
    for up in (45.0, 51.0):
        goes(up)
        out.append((f"{up:.0f} blocks up", {"advancements": w.news()["<A>"]["advancements"]}))
    p.console(f"effect clear {a.name}")
    goes(0.0, 1)
    for top in (300, 320):
        p.console(f"tp {a.name} {x - 1.5} {top} {z + 0.5}")
        p.run(2)
        goes(top - 0.5 - y)
        goes(0.0, 1)
        out.append((f"down from {top}", {"advancements": w.news()["<A>"]["advancements"]}))
    p.console(f"clear {a.name}")
    p.console(f"tp {a.name} {p.w(-2, 0, 0)}")
    p.run(2)
    return out


def record(p) -> dict:
    return {part: play(p) for part, play in (("hits", hits), ("deaths", deaths), ("changes", changes), ("ways", ways))
            if not p.only or part in p.only}
