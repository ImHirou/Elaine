# SPDX-License-Identifier: GPL-3.0-or-later
"""The slime and the magma cube: what a tag says of their size and what goes by it, the first hop of one - which nothing is drawn
for -, what it leaves of itself, whom it hurts, who sits on it, the slimes of who oozes (src/server/mobs/mob_cubes.cpp). Where one
hops, and when again, is drawn."""
import mcproto as mc

PARTS = {"cubes"}

SIZE = mc._constants("entities.hpp", "abstract_cube_mob")["kIdSize"]
STANDS = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
KINDS = {"slime": "kSlime", "magma_cube": "kMagmaCube"}
HEARD = {mc.SOUND[name]: name for name in mc.SOUND if name.startswith(("kEntitySlime", "kEntityMagmaCube"))}


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    out: list = []
    x, y, z = w((8, 0, 8))
    x, z = x + 0.5, z + 0.5

    def begin(mode: str = "creative") -> None:
        # (A cube that is killed, or falls out of the world, leaves others behind, and A is shown those too: peace just takes it.)
        lock.console("difficulty peaceful")
        lock.run(1)
        p.away()
        p.clear_plot()
        lock.console("difficulty normal")
        lock.console(f"gamemode {mode} {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        lock.sync()
        a.absorb()
        b.absorb()

    def cube(kind: str, more: str = "", up: float = 0.0) -> tuple:
        return p.summon_even(kind, x, y + up, z, more)

    def base(tag: str, *names: str) -> dict:
        return {name: p.of_tag(tag, f'attributes[{{id:"minecraft:{name}"}}].base') for name in names}

    def sizes(ids) -> list:
        return sorted(a.data.get(eid, {}).get(SIZE, 1) for eid in ids)

    # ---- what a tag says of its size, whatever number that is
    for kind in KINDS:
        for said in (None, "0", "1", "2b", "3", "126", "127", "128", "-1", "-9", "2147483647", "-2147483648", "2.9d", '"3"'):
            begin()
            eid, tag = cube(kind, ",NoAI:1b" + (f",Size:{said}" if said else ""))
            out.append((f"a {kind} of Size {said}", {
                "shown": a.data.get(eid, {}).get(SIZE, 1), "Size": p.of_tag(tag, "Size"), "Health": p.of_tag(tag, "Health"),
                "on the ground before": p.of_tag(tag, "wasOnGround"),
                **base(tag, "max_health", "movement_speed", "attack_damage", *(("armor",) if kind == "magma_cube" else ()))}))
        # ...and what else a tag says of its attributes and its health is over that
        begin()
        _, tag = cube(kind, ',NoAI:1b,Size:3,Health:7f,attributes:[{id:"minecraft:max_health",base:30d},{id:"minecraft:attack_damage",base:9d}]')
        out.append((f"a {kind} whose tag says its attributes too",
                    {"Health": p.of_tag(tag, "Health"), **base(tag, "max_health", "movement_speed", "attack_damage")}))

    # ---- its first hop: in its third or its fourth tick, and nothing of it is drawn but the pitches it is heard with
    for kind in KINDS:
        for size in (1, 2, 4):
            begin()
            _, tag = cube(kind, f",Size:{size - 1}{STANDS}")
            facts, heard = {}, []
            for tick in range(1, 31):
                mark = len(a.heard)
                lock.run(1)
                a.absorb()
                heard += [(tick, HEARD[s], source, volume) for s, source, _, volume, _ in a.heard[mark:] if s in HEARD]
                state = p.asked(tag)
                facts[f"tick {tick}"] = state and (state["pos"][1] - y, state["vel"][1])
            facts["heard"] = heard
            out.append((f"a {kind} of size {size} hops", facts))

    # ---- what it leaves of itself: how many is drawn, and where they are is not
    for kind in KINDS:
        for size in (1, 2, 3, 4, 7):
            begin()
            _, tag = cube(kind, f',NoAI:1b,Size:{size - 1},CustomName:"Blob",active_effects:[{{id:"minecraft:speed",duration:9000,amplifier:1b}}]')
            known = len(a.added)
            lock.console(f"kill @e[tag={tag}]")
            lock.run(19)
            a.absorb()
            early = p.new_of(KINDS[kind], known)
            lock.run(1)
            a.absorb()
            # (Of one that `summon_even` threw out of the world there are parts by now, too: down there.)
            parts = [eid for eid in p.new_of(KINDS[kind], known) if a.mobs[eid][1][1] > y - 8]
            spots = {(round(a.mobs[eid][1][0] - x, 4), round(a.mobs[eid][1][1] - y, 4), round(a.mobs[eid][1][2] - z, 4)) for eid in parts}
            # (Two at the least: those are north, west and east. Of the south either, or both, or neither.)
            north = sorted(spot for spot in spots if spot[2] < 0)
            named = [p.query(f'@e[type={kind},name=Blob,limit=1,sort=nearest]', path) for path in ("Health", "active_effects[0].amplifier")]
            out.append((f"a {kind} of size {size} dies", {
                "early": len(early), "some": 2 <= len(parts) <= 4 or len(parts), "sizes": sorted(set(sizes(parts))), "north": north,
                "south is the same further on": all((px, py, -pz) in north for px, py, pz in spots if pz > 0),
                "what one of them is": named if parts else None}))

    # ---- whom it hurts: B beside it, and again as soon as B may be hurt. (Who plays ticks in a game that stands still, too, and each
    # server comes to that as often as it does: so what a hit takes is told, and that another follows - and not when.)
    lock.console("gamerule minecraft:natural_health_regeneration false")
    lock.console(f"attribute {p.name_b} minecraft:max_health base set 200")
    for kind, size, more in (("slime", 4, STANDS), ("slime", 2, STANDS), ("slime", 1, STANDS), ("slime", 4, ",NoAI:1b"),
                             ("magma_cube", 1, STANDS), ("magma_cube", 3, STANDS)):
        begin("survival")
        lock.console(f"effect give {p.name_b} minecraft:instant_health 1 9")
        lock.console(f"tp {p.name_b} {x - 0.26 * size - 0.7!r} {y} {z!r}")
        lock.sync()
        lock.run(61)
        b.absorb()
        mark = len(b.healths)
        cube(kind, f",Size:{size - 1}{more}")
        lock.run(25)
        b.absorb()
        told = [200.0, *b.healths[mark:]]
        took = [was - now for was, now in zip(told, told[1:]) if now < was]
        out.append((f"a {kind} of size {size} beside B{more}", {"each hit takes": sorted(set(took)), "and another follows": len(took) > 1}))
    lock.console(f"attribute {p.name_b} minecraft:max_health base set 20")
    lock.console("gamerule minecraft:natural_health_regeneration true")

    # ---- a golem that is in it, and a cow
    for other in ("iron_golem", "cow"):
        begin()
        _, tag = p.summon_even(other, x + 0.5, y, z, STANDS)
        cube("slime", ',Size:3,attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:max_health",base:500d}],Health:500f')
        most = p.of_tag(tag, "Health")
        lock.run(8)
        a.absorb()
        out.append((f"a {other} in a slime", {"hurt": p.of_tag(tag, "Health") != most}))

    # ---- who sits on it
    for kind in KINDS:
        for size in (1, 2, 4):
            begin()
            _, tag = cube(kind, f",NoAI:1b,Size:{size - 1},Passengers:[{{id:\"minecraft:chicken\",NoAI:1b,Tags:[\"mp\",\"sits\"]}}]")
            lock.run(1)
            state = p.asked("sits")
            out.append((f"a chicken on a {kind} of size {size}", {"height": state and state["pos"][1] - y}))

    # ---- the slimes of who oozes, and how many there is room for
    for about in (0, 22, 23, 24):
        begin()
        for _ in range(about):
            lock.console(f'summon minecraft:slime {x!r} {y} {z + 1.6!r} {{Size:0,NoAI:1b,Tags:["mp"]}}')
        _, tag = p.summon_even("pig", x, y, z, ',NoAI:1b,active_effects:[{id:"minecraft:oozing",duration:9000}]')
        known = len(a.added)
        lock.console(f"kill @e[tag={tag}]")
        lock.run(20)
        a.absorb()
        came = p.new_of("kSlime", known)
        out.append((f"who oozes dies among {about} slimes", {
            "come": len(came), "sizes": sizes(came), "where": sorted(tuple(round(v - o, 4) for v, o in zip(a.mobs[eid][1], (x, y, z))) for eid in came)}))

    # ---- fire, and what a command makes with no tag
    for kind in KINDS:
        begin()
        eid, _ = cube(kind, ",NoAI:1b,Size:3,Fire:200s")
        lock.run(2)
        a.absorb()
        out.append((f"a {kind} on fire", {"shown to burn": bool(a.data.get(eid, {}).get(mc.DATA["kSharedFlags"], 0) & 1)}))
        begin()
        known = len(a.added)
        for i in range(60):
            lock.console(f"summon minecraft:{kind} {x - 7 + i % 8 * 2!r} {y} {z - 7 + i // 8 * 2!r}")
        lock.sync()
        a.absorb()
        out.append((f"sixty of a {kind}", {"sizes": sorted(set(sizes(p.new_of(KINDS[kind], known))))}))
    begin()
    return {"cubes": out}
