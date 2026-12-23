# SPDX-License-Identifier: GPL-3.0-or-later
"""The wither: how it gathers its strength and blows up, how it flies at whom it is after and when its heads shoot, what hurts it,
what it breaks about it, its skulls, the rose of whom it killed, its star (src/server/mobs/mob_wither.cpp, wither_skulls.cpp).
(That it is built of three skulls is block_probe.py's, golems.) Drawn, and so said as what the draw may give: when the heads at its
sides shoot, where a blue skull of one that finds nobody goes, what a blast takes beside the block it is at."""
import mcproto as mc

PARTS = {"wither"}

STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:flying_speed",base:0d}]'
BUTT = (',attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:max_health",base:1000d},'
        '{id:"minecraft:explosion_knockback_resistance",base:1d},{id:"minecraft:knockback_resistance",base:1d}],Health:1000f')
DATA, SKULL = mc._constants("entities.hpp", "wither_boss"), mc._constants("entities.hpp", "wither_skull")
SHOWN = {1022: "it breaks blocks", 1023: "it is there", 1024: "it shoots"}


def record(p) -> dict:
    lock, a, w, at = p.lock, p.a, p.w, p.at
    out: list = []
    x, y, z = w((8, 0, 8))
    kept, absorb = a.logged, a.absorb
    a.logged = kept | {"boss_event", "explode"}
    bars: dict = {}         # what bars are on its screen
    seen: list = []         # ...and the blasts it saw, where in the plot and how wide

    def also() -> None:
        """What the watcher reads whenever it reads: these two as well."""
        for name, body in a.log:
            r = mc.Reader(bytes.fromhex(body))
            if name == "explode":
                (cx, cy, cz), radius = (r.f64(), r.f64(), r.f64()), r.f32()
                seen.append([cx - x, cy - y, cz - z, radius])
            elif name == "boss_event":
                bar, op = r.uuid(), r.varint()
                if op == 0:
                    bars[bar] = {"name": r.nbt().get("translate"), "progress": r.f32(), "color": r.varint(), "overlay": r.varint(), "flags": r.u8()}
                elif op == 1:
                    bars.pop(bar, None)
                elif op == 2:
                    bars[bar]["progress"] = r.f32()
        absorb()

    a.absorb = also

    def read() -> list:
        """What was read since the last time, into what the watcher knows; and the blasts among it."""
        a.absorb()
        blasts = seen[:]
        del seen[:]
        return blasts

    def begin(difficulty: str = "normal") -> None:
        # (Killed, not only sent out of the world: down there one shoots for a while yet, and its bar is on the screen.)
        for ticks in (21, 1):           # (...and then what it left)
            lock.console("kill @e[type=!player]")
            lock.sync()
            lock.run(ticks)
        read()
        p.away()
        p.clear_plot()
        lock.console(f"difficulty {difficulty}")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        lock.sync()
        read()

    def wither(x1: float, y1: float, z1: float, more: str = "") -> tuple:
        """One of an even id - and no other: what summon_even throws out of the world for its odd id lives on down there for a while, its
        bar on the screen, and shoots blue skulls for all that hurts it. So the ids are counted first, by what does nothing."""
        for _ in range(8):
            known = len(a.added)
            lock.console(f'summon minecraft:armor_stand {p.ox} -300 {p.oz} {{Tags:["mp"]}}')
            lock.sync()
            read()
            if a.added[known:] and a.added[-1] % 2:
                break
        return p.summon_even("wither", x1, y1, z1, more)

    def heads(eid: int) -> list:
        return [a.data.get(eid, {}).get(DATA[key], 0) for key in ("kTargetA", "kTargetB", "kTargetC")]

    def events(mark: int) -> list:
        return [SHOWN[kind] for kind, _, _ in a.level_events[mark:] if kind in SHOWN]

    def skulls(known: int) -> list:
        return [e for e, kind in zip(a.added[known:], a.kinds[known:]) if kind == mc.ENTITY_TYPE["kWitherSkull"]]

    # ---- it gathers its strength: tick by tick, in a box that keeps its blast in
    begin()
    lock.console(f"fill {at((0, -1, 0))} {at((15, 9, 15))} minecraft:obsidian hollow")
    eid, tag = wither( x + 0.5, float(y), z + 0.5, STILL + ",Invul:23,Health:100f")
    heard, rows, blasts = len(a.level_events), [], []
    for _ in range(26):
        lock.run(1)
        blasts += read()
        rows.append([p.of_tag(tag, "Invul"), p.of_tag(tag, "Health"), [bar["progress"] for bar in bars.values()]])
        read()
    out.append(("it gathers its strength", {
        "Invul, Health, its bar": rows, "blasts": blasts, "heard": events(heard), "running": p.running(eid),
        "bar": [{key: value for key, value in bar.items() if key != "progress"} for bar in bars.values()]}))

    # ---- it flies at whom it is after, whole and with half its health; and when it shoots
    # (...told tick by tick for as long as no blast of its own can have thrown it: one that has half its health is no higher than who
    # they are at.)
    for name, more, until in (("a wither", "", 30), ("a wither with half its health", ",Health:140f", 16), ("a wither without a speed", STILL, 30)):
        begin()
        px, py, pz = w((12, 0, 9))
        cow, _ = p.summon_even("cow", px + 0.5, float(py), pz + 0.5, BUTT)
        p.summon_even("zombie", *map(float, w((5, 0, 3))), ",NoAI:1b")
        wx, wy, wz = w((3, 0, 6))
        eid, tag = wither( wx + 0.5, float(wy), wz + 0.5, more)
        facts, middle, sides = {}, [], []
        for tick in range(1, 51):
            known, was = len(a.added), p.asked(tag)
            read()
            lock.run(1)
            read()
            for e in skulls(known):
                over = a.mobs.get(e, (0, (0, 0, 0)))[1][1] - was["pos"][1]
                (middle if abs(over - 3.0) < 1e-6 else sides).append(tick)
            st = p.asked(tag)
            read()
            if tick <= until:
                facts[f"tick {tick:02}"] = st and [[v - o for v, o in zip(st["pos"], (x, y, z))], st["vel"], st["rot"][0]]
            if tick in (1, 16):
                facts[f"after the cow in tick {tick}"] = [head == cow for head in heads(eid)]
        facts["its middle head shoots in ticks"] = middle
        facts["the others, by their twentieth tick"] = [len(sides[:2]), all(11 <= tick <= 20 for tick in sides[:2]), all(tick > 50 for tick in sides[2:])]
        lock.console("kill @e[type=cow]")
        lock.sync()
        lock.run(62)
        read()
        facts["once the cow is dead"] = heads(eid)
        out.append((f"{name} is after a cow", facts))

    # ---- nobody there: a blue skull of each of two heads, once it was hit often enough; and none on easy
    for difficulty in ("easy", "normal", "hard"):
        begin(difficulty)
        eid, tag = wither( x + 0.5, float(y), z + 0.5, STILL)
        for _ in range(6):
            lock.console(f"damage @e[tag={tag},limit=1] 1")
        lock.sync()
        known, heard = len(a.added), len(a.level_events)
        blue = []
        for _ in range(20):
            lock.run(1)
            read()
            blue += [a.data.get(e, {}).get(SKULL["kDangerous"], False) for e in skulls(known)]
            known = len(a.added)
        out.append((f"a wither that finds nobody, on {difficulty}", {"blue": blue, "heard": events(heard)}))

    # ---- what hurts it: its health after each, twenty-one ticks apart
    for name, more in (("whole", ""), ("with half its health", ",Health:140f")):
        begin("easy")
        _, zombie = p.summon_even("zombie", *map(float, w((1, 0, 1))), ",NoAI:1b")
        _, other = wither( *map(float, w((1, 0, 5))), ",NoAI:1b")
        _, tag = wither( x + 0.5, float(y), z + 0.5, STILL + more)
        facts = {}

        def hit(what: str, how: str) -> None:
            lock.console(f"damage @e[tag={tag},limit=1] {how}")
            lock.sync()
            facts[what] = p.of_tag(tag, "Health")
            lock.run(21)
            read()

        for how in ("generic", "drown", "magic", "in_fire", "fall", "freeze", "wither", "explosion", "mob_attack", "out_of_world"):
            hit(how, f"6 minecraft:{how}")
        hit("by a zombie", f"6 minecraft:mob_attack by @e[tag={zombie},limit=1]")
        hit("by a wither", f"6 minecraft:mob_attack by @e[tag={other},limit=1]")
        hit("by B", f"6 minecraft:player_attack by {p.name_b}")
        for kind, how in (("arrow", "arrow"), ("spectral_arrow", "arrow"), ("trident", "trident"), ("wind_charge", "wind_charge"),
                          ("breeze_wind_charge", "wind_charge"), ("snowball", "thrown")):
            lock.console(f'summon minecraft:{kind} {at((1, 9, 9))} {{Tags:["mp","it"],NoGravity:1b}}')
            lock.sync()
            hit(kind, f"6 minecraft:{how} by @e[tag=it,limit=1]")
            lock.console("kill @e[tag=it]")
            lock.sync()
        lock.console(f"effect give @e[tag={tag},limit=1] minecraft:slowness 10")
        lock.sync()
        facts["an effect"] = p.of_tag(tag, "active_effects")
        out.append((f"what hurts a wither {name}", facts))

    # ---- what it breaks about it, and when
    begin()
    eid, tag = wither( x + 0.5, float(y), z + 0.5, STILL + ",Health:200f")
    about = {(1, 0, 0): "obsidian", (-1, 0, 0): "bedrock", (0, 0, 1): "chest", (0, 0, -1): "end_portal_frame", (1, 1, 1): "reinforced_deepslate",
             (1, 2, -1): "crying_obsidian", (-1, 3, 1): "stone", (0, 4, 0): "stone", (2, 0, 0): "stone", (-1, 0, -1): "barrier", (1, 3, 0): "light",
             (0, 3, 1): "glass", (-1, 2, 0): "iron_bars"}
    for (dx, dy, dz), block in about.items():
        lock.console(f"setblock {x + dx} {y + dy} {z + dz} minecraft:{block}")
    lock.console(f"damage @e[tag={tag},limit=1] 1")
    lock.sync()
    read()
    known, heard, facts = len(a.added), len(a.level_events), {}
    for tick in range(1, 42):
        lock.run(1)
        read()
        left = sorted(block + str(list(where)) for where, block in about.items() if a.block(*(v + d for v, d in zip((x, y, z), where))))
        if tick == 1 or left != facts[max(facts)]:
            facts[f"tick {tick:02}"] = left
    facts["dropped"], facts["heard"], facts["health"] = p.items_of(known), events(heard), p.of_tag(tag, "Health")
    out.append(("what a wither breaks", facts))

    # ---- ...as somebody who breaks it: the bees of a nest come out, and layers of snow leave their balls
    begin()
    _, tag = wither( x + 0.5, float(y), z + 0.5, STILL)
    bee = '{entity_data:{id:"minecraft:bee",NoAI:1b},ticks_in_hive:0,min_ticks_in_hive:100000}'
    lock.console(f"setblock {x + 1} {y} {z} minecraft:bee_nest[facing=east]{{bees:[{bee},{bee}]}}")
    lock.console(f"setblock {x - 1} {y} {z} minecraft:snow[layers=3]")
    lock.console(f"damage @e[tag={tag},limit=1] 1")
    lock.sync()
    read()
    known = len(a.added)
    lock.run(20)
    read()
    balls = sum(a.data[e][mc.ITEM_DATA["kItem"]][1] for e in p.new_of("kItem", known) if a.data[e][mc.ITEM_DATA["kItem"]][0] == mc.ITEM["kSnowball"])
    out.append(("a wither breaks a nest and snow", {"bees": len(p.new_of("kBee", known)), "snowballs": balls, "dropped": p.items_of(known)}))

    # ---- after B, in survival; and who dies of a skull of its mends it, who wears thorns hurts it
    begin()
    lock.console(f"effect give {p.name_b} minecraft:resistance 1000 4 true")
    lock.console("tp %s %r %d %r" % (p.name_b, x + 6.5, y, z + 0.5))
    lock.console(f"gamemode survival {p.name_b}")
    eid, _ = wither( x - 3.5, float(y), z + 0.5, STILL)
    lock.sync()
    lock.run(1)
    read()
    after = heads(eid)
    lock.console(f"gamemode creative {p.name_b}")
    lock.sync()
    lock.run(20)
    read()
    out.append(("a wither is after B", {"all three after one": len(set(after)) == 1 and after[0] != 0, "once B is in creative": heads(eid)}))
    lock.console(f"effect clear {p.name_b}")
    for kind, more in (("cow", "Health:8f"), ("cow", BUTT[1:])):
        begin()
        _, tag = wither( *map(float, w((1, 0, 1))), ",NoAI:1b,Health:200f")
        owner = p.of_tag(tag, "UUID").replace(" ", "")
        lock.console(f'summon minecraft:{kind} {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp","hit"],NoAI:1b,{more}}}')
        lock.console(f'summon minecraft:wither_skull {x - 1.5!r} {y + 0.7!r} {z + 0.5!r} {{Tags:["mp"],Motion:[0.5d,0d,0d],Owner:{owner}}}')
        lock.sync()
        lock.run(5)
        read()
        out.append((f"its skull hits a cow of {'eight' if more == 'Health:8f' else 'a thousand'}", {"the wither has": p.of_tag(tag, "Health")}))

    # ---- its skull: how it flies, through air and through water, a black one and a blue one
    for blue in (0, 1):
        for wet in (False, True):
            begin()
            if wet:
                lock.console(f"fill {at((0, 0, 5))} {at((15, 4, 11))} minecraft:glass")
                lock.console(f"fill {at((1, 1, 6))} {at((14, 3, 10))} minecraft:water")
            sx, sy, sz = w((3, 2, 8))
            _, tag = p.summon_even("wither_skull", sx + 0.5, sy + 0.3, sz + 0.5, f",Motion:[0.3d,0.02d,0d],dangerous:{blue}b")
            rows = []
            for _ in range(7):
                lock.run(1)
                rows.append([p.of_tag(tag, "Pos[0]"), p.of_tag(tag, "Pos[1]"), p.of_tag(tag, "Motion")])
            rows = [[float(px.rstrip("d")) - x, float(py.rstrip("d")) - y, motion] for px, py, motion in rows if px]
            out.append((f"a {'blue' if blue else 'black'} skull {'in water' if wet else 'in the air'}",
                        {"where, how fast": rows, "dangerous": p.of_tag(tag, "dangerous")}))
            read()

    # ---- ...what becomes of the block it hits, and of whom it hits
    for blue in (0, 1):
        facts = {}
        for block in ("stone", "obsidian", "bedrock", "oak_leaves", "reinforced_deepslate", "ancient_debris"):
            begin()
            lock.console(f"setblock {at((8, 3, 8))} minecraft:{block}")
            lock.sync()
            lock.console(f'summon minecraft:wither_skull {x - 1.5!r} {y + 3.35!r} {z + 0.5!r} {{Tags:["mp"],Motion:[0.5d,0d,0d],dangerous:{blue}b}}')
            lock.sync()
            blasts = []
            for _ in range(8):
                lock.run(1)
                blasts += read()
            facts[block] = ["is there" if a.block(x, y + 3, z) else "is gone", blasts]
        out.append((f"what a {'blue' if blue else 'black'} skull hits", facts))
    for difficulty in ("easy", "normal", "hard"):
        begin(difficulty)
        _, tag = p.summon_even("cow", x + 0.5, float(y), z + 0.5, BUTT)
        lock.console(f'summon minecraft:wither_skull {x - 1.5!r} {y + 0.7!r} {z + 0.5!r} {{Tags:["mp"],Motion:[0.5d,0d,0d]}}')
        lock.sync()
        rows = []
        for _ in range(6):
            lock.run(1)
            read()
            rows.append([p.of_tag(tag, "active_effects[0]." + key) for key in ("id", "amplifier", "duration")])
        out.append((f"a cow that a skull hits, on {difficulty}", {"withers": rows}))

    # ---- whom it kills leaves a rose (a bat, which leaves nothing else)
    for floor, there in (("grass_block", "air"), ("stone", "air"), ("sand", "air"), ("soul_sand", "air"), ("netherrack", "air"), ("farmland", "air"),
                         ("grass_block", "short_grass"), ("grass_block", "water")):
        begin()
        _, killer = wither( *map(float, w((2, 0, 2))), ",NoAI:1b")
        lock.console(f"setblock {x} {y - 1} {z} minecraft:{floor}")
        lock.console(f"setblock {x} {y} {z} minecraft:{there}")
        _, tag = p.summon_even("bat", x + 0.5, float(y), z + 0.5, ",NoAI:1b")
        known = len(a.added)
        lock.console(f"damage @e[tag={tag},limit=1] 1000 minecraft:wither_skull by @e[tag={killer},limit=1]")
        lock.sync()
        lock.run(2)
        read()
        out.append((f"a wither kills on {floor}, in {there}", {"a rose stands": a.block(x, y, z) == mc.BLOCK["kWitherRose"], "about": p.items_of(known)}))
    begin()
    _, killer = wither( *map(float, w((2, 0, 2))), ",NoAI:1b")
    _, tag = p.summon_even("bat", x + 0.5, float(y), z + 0.5, ",NoAI:1b")
    known = len(a.added)
    lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by {p.name_b}")
    lock.console(f"damage @e[tag={tag},limit=1] 1000 minecraft:wither_skull by @e[tag={killer},limit=1]")
    lock.sync()
    lock.run(2)
    read()
    out.append(("a wither kills whom B had hit", {"a rose stands": a.block(x, y, z) == mc.BLOCK["kWitherRose"], "about": p.items_of(known)}))

    # ---- without the rules mob_griefing and mob_drops
    begin()
    for rule in ("mob_griefing", "mob_drops"):
        lock.console(f"gamerule minecraft:{rule} false")
    eid, tag = wither( x + 0.5, float(y), z + 0.5, STILL)
    lock.console(f"setblock {x + 1} {y} {z} minecraft:glass")
    _, bat = p.summon_even("bat", *map(float, w((3, 0, 3))), ",NoAI:1b")
    lock.console(f"damage @e[tag={tag},limit=1] 1")
    lock.sync()
    read()
    known, heard = len(a.added), len(a.level_events)
    lock.run(22)
    read()
    facts = {"the glass is there": a.block(x + 1, y, z) != 0, "heard": events(heard)}
    lock.console(f"damage @e[tag={bat},limit=1] 1000 minecraft:wither_skull by @e[tag={tag},limit=1]")
    lock.console(f"kill @e[tag={tag}]")
    lock.sync()
    lock.run(1)
    read()
    facts["a rose stands"], facts["about"] = a.block(*w((3, 0, 3))) == mc.BLOCK["kWitherRose"], p.items_of(known)
    out.append(("a wither without mob_griefing and mob_drops", facts))
    for rule in ("mob_griefing", "mob_drops"):
        lock.console(f"gamerule minecraft:{rule} true")
    lock.sync()

    # ---- it dies, and it is peaceful
    begin()
    eid, tag = wither( x + 0.5, float(y), z + 0.5, STILL)
    known = len(a.added)
    lock.console(f"kill @e[tag={tag}]")
    lock.sync()
    read()
    facts = {"dropped": p.items_of(known), "its star's age": p.query("@e[type=item,limit=1]", "Age"), "pickup delay": p.query("@e[type=item,limit=1]", "PickupDelay")}
    lock.run(19)
    read()
    facts["after nineteen ticks"] = [eid in a.mobs, len(bars)]
    lock.run(1)
    read()
    facts["after twenty"] = [eid in a.mobs, len(bars)]
    out.append(("a wither dies", facts))
    begin()
    eid, tag = wither( x + 0.5, float(y), z + 0.5, STILL)
    known = len(a.added)
    lock.console("difficulty peaceful")
    lock.sync()
    lock.run(1)
    read()
    out.append(("a wither in peace", {"is there": eid in a.mobs, "bars": len(bars), "dropped": p.items_of(known)}))
    begin()
    a.logged = kept
    del a.absorb
    return {"wither": out}
