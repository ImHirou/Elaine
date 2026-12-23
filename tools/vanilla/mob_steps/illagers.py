# SPDX-License-Identifier: GPL-3.0-or-later
"""The illagers that cast spells (src/server/mobs/mob_evoker.cpp, mob_illusioner.cpp) and an evoker's fangs (evoker_fangs.cpp): when
a spell begins, is done and is over, where its fangs come up and on what, whom they bite, what the three vexes are, which sheep is
dyed, what an illusioner does to itself and to whom it is after.

An evoker with eight vexes about it calls no more ("random.nextInt(8) + 1 > vexes"), so that what it casts is not drawn; it is after
whoever a tag says has hurt it, which nothing is drawn for either. Where a vex comes and how long it has is drawn: what is recorded
is whether it is within what may be.
"""
import re
import struct

import mcproto as mc

PARTS = {"evoker", "fangs", "illusioner"}

SPELL = mc._constants("entities.hpp", "spellcaster_illager")["kSpellCasting"]
STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
SPIKES = 4      # EntityEvent.START_ATTACKING


def _ints(uuid: bytes) -> str:
    return "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", uuid)


def record(p) -> dict:
    lock, a, w, at = p.lock, p.a, p.w, p.at
    x, y, z = w((9, 0, 8))
    x, z = x + 0.5, z + 0.5
    hurt = ",OnGround:1b,last_hurt_by_mob:" + _ints(bytes.fromhex(mc.offline_uuid(p.name_b))) + ",ticks_since_last_hurt_by_mob:1"
    fangs_type, vex_type = mc.ENTITY_TYPE["kEvokerFangs"], mc.ENTITY_TYPE["kVex"]
    bx, by, bz = w((9, 0, 8))
    out: dict[str, list] = {part: [] for part in PARTS}

    def begin(b_at: tuple | None = None, difficulty: str = "normal", stands_on: str | None = None) -> None:
        """An empty plot; B out of the way with everything, or a survivor at `b_at`, whom nothing hurts. `stands_on`: a block that is under
        them before they are there - who comes to stand on nothing floats, and is thrown off a vanilla server for it eighty ticks later."""
        p.away()
        p.clear_plot()
        lock.console(f"difficulty {difficulty}")
        lock.console("gamerule minecraft:mob_griefing true")
        lock.console(f"effect clear {p.name_b}")
        lock.console(f"gamemode {'survival' if b_at else 'creative'} {p.name_b}")
        if b_at:
            lock.console(f"effect give {p.name_b} minecraft:resistance infinite 4 true")
        if stands_on:
            lock.console("setblock %d %d %d minecraft:%s" % (b_at[0] // 1, b_at[1] - 1, b_at[2] // 1, stands_on))
        lock.console("tp %s %r %r %r" % (p.name_b, *(b_at or p.park)))
        lock.sync()
        a.absorb()

    def spell(eid: int) -> int:
        return a.data.get(eid, {}).get(SPELL, 0)

    def new(kind: int, known: int) -> list:
        return [eid for eid in a.added[known:] if a.mobs.get(eid, (None,))[0] == kind]

    def eight_vexes() -> None:
        for i in range(8):
            lock.console(f'summon minecraft:vex {x!r} {y + 7} {z - 4 + i!r} {{Tags:["mp"],NoAI:1b,PersistenceRequired:1b}}')
        lock.sync()
        a.absorb()

    def watch(eid: int, ticks: int, known: int, marks: tuple) -> dict:
        """Tick by tick: the spell it is seen to cast, as it changes; what was heard that is an evoker's; where the fangs came up, in
        the order they were made, and when each came out."""
        sounds, events = marks
        names = {v: k for k, v in mc.SOUND.items() if k.startswith(("kEntityEvoker", "kEntityIllusioner")) and "Ambient" not in k}
        shown, heard, came, fangs, places, last = [], [], [], [], [], None
        for tick in range(1, ticks + 1):
            lock.run(1)
            a.absorb()
            if spell(eid) != last:
                last = spell(eid)
                shown.append((tick, last))
            for sound in a.sounds[sounds:]:
                if sound in names:
                    heard.append((tick, names[sound]))
            sounds = len(a.sounds)
            for one in new(fangs_type, known):
                if one not in fangs:
                    fangs.append(one)
                    places.append((tick, *(round(c - o, 6) for c, o in zip(a.mobs[one][1], (x, y, z)))))
            for who, event in a.events[events:]:
                if who in fangs and event == SPIKES:
                    came.append((tick, fangs.index(who)))
            events = len(a.events)
        return {"spells": shown, "heard": heard, "at": places, "came out": came}

    def fangs() -> None:
        """Fangs of a tag: when they come out, bite and go; whom they bite."""
        for warmup in (None, 0, 1, 5, 20, -1, -7, -8, -30, 2147483647, -2147483648):
            begin()
            cow = p.summon_even("cow", x, float(y), z, ",NoAI:1b")[1]
            known, events = len(a.added), len(a.events)
            lock.console(f'summon minecraft:evoker_fangs {x!r} {y} {z!r} {{Tags:["mp","fg"]' + (f",Warmup:{warmup}" if warmup is not None else "") + "}")
            lock.sync()
            a.absorb()
            (eid,) = new(fangs_type, known)
            rows, gone = [], None
            for tick in range(1, 50):
                lock.run(1)
                a.absorb()
                if eid not in a.mobs:
                    gone = tick
                    break
                rows.append((p.of_tag("fg", "Warmup"), p.of_tag(cow, "Health"), (eid, SPIKES) in a.events[events:]))
            out["fangs"].append((f"fangs with a warmup of {warmup}", {"warmup": [r[0] for r in rows], "the cow's health": [r[1] for r in rows],
                                                                       "told": [r[2] for r in rows].index(True) if any(r[2] for r in rows) else None,
                                                                       "gone": gone}))
        for whose in ("evoker", "nobody", "cow", "zombie", "a uuid that is nobody's"):
            begin()
            tags, owner = {}, None
            # (What is on its head keeps the sun off the zombie, which sets it on fire by a draw.)
            for kind, more in (("evoker", ""), ("vindicator", ""), ("pillager", ""), ("witch", ""), ("cow", ""),
                               ("zombie", ',equipment:{head:{id:"minecraft:stone_button"}}'), ("vex", ""),
                               ("iron_golem", ",Invulnerable:1b"), ("armor_stand", "")):
                eid, tags[kind] = p.summon_even(kind, x, float(y), z, ",NoAI:1b" * (kind != "armor_stand") + more)
                if kind == whose:
                    owner = _ints(a.uuids[eid])
            if owner:
                _, tags["a vex of its"] = p.summon_even("vex", x, float(y), z, f",NoAI:1b,owner:{owner}")
            if whose.startswith("a uuid"):
                owner = "[I;1,2,3,4]"
            lock.console(f'summon minecraft:evoker_fangs {x!r} {y} {z!r} {{Tags:["mp","fg"]' + (f",Owner:{owner}" if owner else "") + "}")
            before = {kind: p.of_tag(tag, "Health") for kind, tag in tags.items()}
            lock.run(9)
            a.absorb()
            # (A UUID is each server's own.)
            kept = p.of_tag("fg", "Owner")
            out["fangs"].append((f"fangs of {whose}", {"health": {kind: (before[kind], p.of_tag(tag, "Health")) for kind, tag in tags.items()},
                                                       "keeps its owner": kept is not None and kept.replace(" ", "") == owner}))
        # How near it takes: "getBoundingBox().inflate(0.2, 0.0, 0.2)".
        for off in ((0.8, 0.0), (0.89, 0.0), (0.91, 0.0), (0.0, 0.79), (0.0, 0.81), (0.0, -1.39), (0.0, -1.41)):
            begin()
            cow = p.summon_even("cow", x + off[0], y + 2 + off[1], z, ",NoAI:1b")[1]
            lock.console(f'summon minecraft:evoker_fangs {x!r} {y + 2} {z!r} {{Tags:["mp"]}}')
            lock.run(9)
            out["fangs"].append((f"a cow {off} from its fangs", {"health": p.of_tag(cow, "Health")}))
        # What it is to what else there is: a blow, a blast, a piston, water, fire.
        begin()
        lock.console(f'summon minecraft:evoker_fangs {x!r} {y} {z!r} {{Tags:["mp","fg"],Warmup:1000}}')
        lock.console("damage @e[tag=fg,limit=1] 100 minecraft:out_of_world")
        lock.console(f'summon minecraft:tnt {x + 2!r} {y} {z!r} {{Tags:["mp"],fuse:1}}')
        lock.run(4)
        out["fangs"].append(("fangs that are hit and blown up", {"warmup": p.of_tag("fg", "Warmup"), "pos": (p.asked("fg") or {}).get("pos", [0, y, 0])[1] - y}))
        begin()
        lock.console(f"setblock {bx - 1} {by} {bz} minecraft:piston[facing=east]")
        lock.console(f'summon minecraft:evoker_fangs {x!r} {y} {z!r} {{Tags:["mp","fg"],Warmup:1000}}')
        lock.console(f"setblock {bx - 2} {by} {bz} minecraft:redstone_block")
        lock.run(6)
        state = p.asked("fg")
        out["fangs"].append(("fangs before a piston", {"moved": state and [state["pos"][0] - x, state["pos"][1] - y, state["pos"][2] - z]}))

    def evoker() -> None:
        """An evoker's: when, and where, by how far off B stands - and by what there is to stand on; its vexes; a sheep."""
        GROUND = {
            "": (), "a slab": (((5, 0, 8), "stone_slab"),), "a carpet": (((5, 0, 8), "white_carpet"),), "a wall": (((5, 0, 8), "stone"),),
            "a wall of two": (((5, 0, 8), "stone"), ((5, 1, 8), "stone")), "a hole": (((5, -1, 8), "air"), ((5, -2, 8), "air")),
            "a deep hole": tuple(((5, -d, 8), "air") for d in range(1, 5)), "a fence": (((5, 0, 8), "oak_fence"),),
            "stairs": (((5, 0, 8), "oak_stairs"),), "water": (((5, 0, 8), "water"),), "snow": (((5, 0, 8), "snow[layers=5]"),),
            "a chest": (((5, 0, 8), "chest"),), "glass": (((5, 0, 8), "glass"),), "a shulker box": (((5, 0, 8), "shulker_box"),),
        }
        for off in ((1.5, 0, 0.0), (2.0, 0, 1.0), (2.95, 0, 0.0), (3.05, 0, 0.0), (6.0, 0, 0.0), (6.0, 0, -4.25), (0.0, 0, 7.0), (2.5, 2, 0.0), (6.0, 3, 0.0)):
            begin((x - off[0], y + off[1], z - off[2]), stands_on="stone" if off[1] else None)
            eight_vexes()
            known, marks = len(a.added), (len(a.sounds), len(a.events))
            eid, _ = p.summon_even("evoker", x, float(y), z, STILL + hurt)
            out["evoker"].append((f"an evoker and who hurt it, {off} off", watch(eid, 52, known, marks)))
        for name, blocks in GROUND.items():
            begin((x - 6, y, z))
            for place, block in blocks:
                lock.console(f"setblock {at(place)} minecraft:{block}")
            eight_vexes()
            known = len(a.added)
            p.summon_even("evoker", x, float(y), z, STILL + hurt)
            for _ in range(30):
                lock.run(1)
                a.absorb()
                if new(fangs_type, known):
                    break
            out["evoker"].append((f"fangs over {name or 'the ground'}", {
                "at": sorted((round(a.mobs[e][1][0] - x, 6), round(a.mobs[e][1][1] - y, 6), round(a.mobs[e][1][2] - z, 6)) for e in new(fangs_type, known))}))

        # ---- its vexes
        begin((x - 6, y, z))
        known, marks = len(a.added), (len(a.sounds), len(a.events))
        eid, tag = p.summon_even("evoker", x, float(y), z, STILL + hurt)
        got = watch(eid, 24, known, marks)
        vexes = new(vex_type, known)
        said = []
        for e in vexes:
            who = a.uuids[e].hex()
            who = "-".join((who[:8], who[8:12], who[12:16], who[16:20], who[20:]))
            bound = [int(v) for v in re.findall(r"-?\d+", (p.query(who, "bound_pos") or "").replace("[I;", ""))]
            life = int(p.query(who, "life_ticks") or -1)
            said.append({"bound": len(bound) == 3 and abs(bound[0] - bx) <= 2 and bound[1] == y + 1 and abs(bound[2] - bz) <= 2,
                         "life": 20 * 30 - 6 <= life <= 20 * 119, "owner": (p.query(who, "owner") or "").replace(" ", "") == _ints(a.uuids[eid]),
                         "drops": p.query(who, "drop_chances"), "holds": p.query(who, "equipment.mainhand.id"), "gravity": p.query(who, "NoGravity"),
                         "stays": p.query(who, "PersistenceRequired")})
        out["evoker"].append(("an evoker with no vex about it", {**got, "vexes": len(vexes), "said": said, "ticks": p.of_tag(tag, "SpellTicks")}))

        # ---- a sheep
        for name, color, off, more in (("blue", 11, (0, 0, 5), ""), ("white", 0, (0, 0, 5), ""), ("red", 14, (0, 0, 5), ""), ("light blue", 3, (0, 0, 5), ""),
                                       ("shorn", 11, (0, 0, 5), ",Sheared:1b"), ("a lamb", 11, (0, 0, 5), ",Age:-9000"),
                                       ("over it", 11, (0, 5, 2), ""), ("too far over it", 11, (0, 7, 2), ""), ("no griefing", 11, (0, 0, 5), "")):
            begin()
            if name == "no griefing":
                lock.console("gamerule minecraft:mob_griefing false")
            sheep = p.summon_even("sheep", x + off[0], float(y + off[1]), z + off[2], f",NoAI:1b,Color:{color}b{more}")[1]
            known, marks = len(a.added), (len(a.sounds), len(a.events))
            eid, _ = p.summon_even("evoker", x, float(y), z, STILL)
            got = watch(eid, 64, known, marks)
            out["evoker"].append((f"an evoker and a sheep: {name}", {**got, "color": p.of_tag(sheep, "Color"), "sheared": p.of_tag(sheep, "Sheared")}))
        lock.console("gamerule minecraft:mob_griefing true")

        # ---- what a tag says of its spell
        for ticks in ("5", "0", "-3", "40", "2147483647", "3b"):
            begin()
            eid, tag = p.summon_even("evoker", x, float(y), z, STILL + f",SpellTicks:{ticks}")
            rows = []
            for _ in range(8):
                rows.append((p.of_tag(tag, "SpellTicks"), "EvokerCastingSpellGoal" in p.running(eid)))
                lock.run(1)
                a.absorb()
            out["evoker"].append((f"an evoker whose SpellTicks are {ticks}", {"tick by tick": rows}))

    def illusioner() -> None:
        for difficulty in ("normal", "hard"):
            begin((x - 6, y, z), difficulty)
            known, marks = len(a.added), (len(a.sounds), len(a.events))
            effects = len(a.effects)
            eid, tag = p.summon_even("illusioner", x, float(y), z, STILL + hurt)
            got = watch(eid, 60, known, marks)
            got["its effects"] = p.of_tag(tag, "active_effects")
            got["whom it hurt"] = sorted({(e, amp) for who, e, amp, _ in a.effects[effects:] if who != eid})
            out["illusioner"].append((f"an illusioner, {difficulty}", got))
        begin()
        lock.console(f'summon minecraft:illusioner {x!r} {y} {z!r}')
        lock.sync()
        a.absorb()
        out["illusioner"].append(("an illusioner without a tag", {
            "holds": p.query("@e[type=illusioner,limit=1]", "equipment.mainhand.id"), "raids": p.query("@e[type=illusioner,limit=1]", "CanJoinRaid")}))

    # (Those -k asked for, or all of them.)
    for part, play in (("fangs", fangs), ("evoker", evoker), ("illusioner", illusioner)):
        if part in p.only or not p.only & PARTS:
            play()
    begin()
    return out
