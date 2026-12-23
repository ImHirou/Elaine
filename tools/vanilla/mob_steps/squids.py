# SPDX-License-Identifier: GPL-3.0-or-later
"""The squid and the glow squid: how one falls and rises on land, what a blow is answered with and what is seen of it, how long a glow
squid is dark, that one goes by strokes and flees (src/server/mobs/mob_squid.cpp)."""
import math

import mcproto as mc

PARTS = {"squids"}
STROKE = 19         # EntityEvent.SQUID_ANIM_SYNCH


def record(p) -> dict:
    lock, a, w, at = p.lock, p.a, p.w, p.at
    out: list = []
    x, y, z = w((6, 0, 8))

    def begin(wet: bool) -> None:
        p.away()
        p.clear_plot()
        lock.console("difficulty normal")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        if wet:
            lock.console(f"fill {at((1, 0, 3))} {at((11, 5, 13))} minecraft:glass")
            lock.console(f"fill {at((2, 0, 4))} {at((10, 5, 12))} minecraft:water")
        lock.sync()
        a.absorb()

    def numbers(tag: str, key: str) -> list:
        return [float(v.strip().rstrip("df")) for v in p.of_tag(tag, key).strip("[]").split(",")]

    def said(line: str) -> str | None:
        """What an operator is answered: the key of it, a failure's too."""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(line))
        lock.sync()
        for kind, data in a.log[mark:]:
            if kind == "system_chat":
                told = mc.Reader(bytes.fromhex(data)).nbt()
                if isinstance(told, dict):
                    return told.get("translate") or (told.get("extra") or [{}])[0].get("translate")
        return None

    # ---- on land, tick by tick: where it is and how fast, thrown and not, lifted, slowed, with no gravity and with no mind
    for name, more in (("falls", ""), ("is thrown", ",Motion:[0.5d,0.25d,-0.125d]"), ("has no gravity", ",Motion:[0.5d,0.25d,-0.125d],NoGravity:1b"),
                       ("is lifted", ',active_effects:[{id:"minecraft:levitation",duration:200,amplifier:1b}]'),
                       ("falls slowly", ',active_effects:[{id:"minecraft:slow_falling",duration:200}]'),
                       ("has a drag of its own", ',attributes:[{id:"minecraft:air_drag_modifier",base:3.0d}]'),
                       ("has a gravity of its own", ',attributes:[{id:"minecraft:gravity",base:0.02d}]'),
                       ("does not think", ",Motion:[0.5d,0.25d,-0.125d],NoAI:1b")):
        for mob in ("squid", "glow_squid"):
            begin(False)
            _, tag = p.summon_even(mob, x + 0.5, y + 5.0, z + 0.5, more)
            rows = []
            for _ in range(24):
                lock.run(1)
                here = numbers(tag, "Pos")
                rows.append([here[0] - x, here[1] - y, here[2] - z, *numbers(tag, "Motion"), p.of_tag(tag, "OnGround")])
            out.append((f"a {mob} that {name}", {"where, how fast": rows, "Air": p.of_tag(tag, "Air")}))

    # ---- a blow: of nobody's, then of somebody's, then of nobody's again while who did is still known
    for mob, squirt, ink in (("squid", "kEntitySquidSquirt", "kSquidInk"), ("glow_squid", "kEntityGlowSquidSquirt", "kGlowSquidInk")):
        for more in ("", ",Age:-24000", ",NoAI:1b"):
            begin(True)
            _, tag = p.summon_even(mob, x + 0.5, y + 2.0, z + 0.5, more)
            facts = {}
            for name, line in (("nobody's", "cactus"), ("B's", f"player_attack by {p.name_b}"), ("nobody's, again", "cactus")):
                a.absorb()
                sounds, drops = len(a.sounds), len(a.particles)
                answer = said(f"damage @e[tag={tag},limit=1] 1 minecraft:{line}")
                a.absorb()
                facts[name] = {"answer": answer, "Health": p.of_tag(tag, "Health"), "squirts": a.sounds[sounds:].count(mc.SOUND[squirt]),
                               "drops": a.particles[drops:].count(mc.PARTICLE[ink]), "dark": p.of_tag(tag, "DarkTicksRemaining")}
                lock.run(11)
                facts[name]["dark, eleven ticks on"] = p.of_tag(tag, "DarkTicksRemaining")
            out.append((f"a {mob} and three blows{more}", facts))
    begin(True)
    _, tag = p.summon_even("glow_squid", x + 0.5, y + 2.0, z + 0.5, ",DarkTicksRemaining:-7")
    facts = {"at once": p.of_tag(tag, "DarkTicksRemaining")}
    lock.run(3)
    facts["three ticks on"] = p.of_tag(tag, "DarkTicksRemaining")
    out.append(("a glow squid that is dark for less than nothing", facts))

    # ---- strokes: how many begin in two hundred ticks is drawn - from three to six -, and whether it gets anywhere is not
    for more in ("", ",NoAI:1b"):
        begin(True)
        px, py, pz = x + 0.5, y + 2.0, z + 0.5
        eid, tag = p.summon_even("squid", px, py, pz, more)
        events, far = len(a.events), 0.0
        for _ in range(20):
            lock.run(10)
            far = max(far, math.dist((px, py, pz), numbers(tag, "Pos")))
        a.absorb()
        strokes = sum(1 for who, event in a.events[events:] if who == eid and event == STROKE)
        out.append((f"a squid in a tank{more}", {"strokes are three to six": 3 <= strokes <= 6, "it gets somewhere": far > 0.8, "runs": p.running(eid)}))

    # ---- it flees: from a cow two blocks west of it
    begin(True)
    cow = (x - 2.5, y + 2.0, z + 0.5)
    lock.console('summon minecraft:cow %r %r %r {Tags:["mp","by"],NoAI:1b,PersistenceRequired:1b}' % cow)
    eid, tag = p.summon_even("squid", x - 0.5, y + 2.0, z + 0.5)
    lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:mob_attack by @e[tag=by,limit=1]")
    lock.run(4)
    a.absorb()
    facts = {"runs": p.running(eid)}
    lock.run(64)
    facts["is further off"] = math.dist(cow, numbers(tag, "Pos")) > 3.5
    lock.run(60)
    a.absorb()
    facts["runs, once that is forgotten"] = p.running(eid)
    out.append(("a squid that a cow hurt", facts))
    p.away()
    return {"squids": out}
